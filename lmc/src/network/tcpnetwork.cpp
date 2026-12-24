/****************************************************************************
**
** This file is part of LAN Messenger.
** 
** Copyright (c) 2010 - 2012 Qualia Digital Solutions.
** 
** Contact:  qualiatech@gmail.com
** 
** LAN Messenger is free software: you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation, either version 3 of the License, or
** (at your option) any later version.
**
** LAN Messenger is distributed in the hope that it will be useful,
** but WITHOUT ANY WARRANTY; without even the implied warranty of
** MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
** GNU General Public License for more details.
**
** You should have received a copy of the GNU General Public License
** along with LAN Messenger.  If not, see <http://www.gnu.org/licenses/>.
**
****************************************************************************/


#include "core/trace.h"
#include "tcpnetwork.h"
#include "datagram.h"
#include "core/settings.h"
#include <memory>
#include <QtEndian>

namespace {
bool peerIdIsText(const QString& id) {
  if(id.isEmpty() || id.size() > 512) return false;
  for(const auto c : id)
    if(c.category() == QChar::Other_Control || c == QChar::ReplacementCharacter) return false;
  return true;
}
bool decodePeerId(const QByteArray& bytes, bool legacy, QString& id) {
  if(bytes.isEmpty() || bytes.size() > 512) return false;
  // Qt 5's QByteArray convenience overload can stop at NUL. Validate the entire
  // wire ID, not a silently shortened prefix that looks like a valid account.
  if(bytes.contains('\0')) return false;
  id = QString::fromUtf8(bytes.constData(), bytes.size());
  if(legacy && id.contains(QChar::ReplacementCharacter))
    id = QString::fromLocal8Bit(bytes.constData(), bytes.size());
  return peerIdIsText(id);
}
// Legacy IDs have no delimiter. A following framed message starts with a binary
// length (at most 16 MiB), never a printable ID character. Do not consume it.
// 0 means a partial frame prefix; -1 means invalid input.
int legacyIdentifierLength(const QByteArray& raw) {
  int length = int(raw.size());
  bool framed = false;
  for(int i = 3; i < raw.size(); ++i) {
    const auto byte = static_cast<unsigned char>(raw.at(i));
    if(byte < 0x20 || byte == 0x7f) { length = i; framed = true; break; }
    if(i >= 515) return -1;
  }
  if(length < 4 || length > 515) return -1;
  if(framed) {
    if(raw.size() < length + 10) return 0;
    const quint32 size = qFromBigEndian<quint32>(reinterpret_cast<const uchar*>(raw.constData() + length));
    const QByteArray type = raw.mid(length + 4, 6);
    if(size < 6 || size > 16 * 1024 * 1024 ||
        (type != "PUBKEY" && type != "HNDSHK" && type != "MESSAG" &&
         type != "PUBKv3" && type != "HNDv30" && type != "MSGv30")) return -1;
  }
  return length;
}
}

lmcTcpNetwork::lmcTcpNetwork(QObject* parent)
    : QObject(parent) {
  sendList.clear();
  receiveList.clear();
  messageMap.clear();
  locMsgStream = NULL;
  crypto = NULL;
  isRunning = false;
  ipAddress = QHostAddress::Null;
  server = new QTcpServer(this);
  connect(server, &QTcpServer::newConnection, this, &lmcTcpNetwork::server_newConnection);
}

void lmcTcpNetwork::init(int nPort) {
  tcpPort = nPort;
}

void lmcTcpNetwork::start(void) {
  lmcTrace::write("Starting TCP server");
  if(server->isListening()) return;
  int targetPort = requestedPort();
  // A successful IPv6 bind cannot recover an occupied IPv4 listener.
  const auto address = ipAddress.protocol() == QAbstractSocket::IPv6Protocol
      ? QHostAddress::Any : QHostAddress::AnyIPv4;
  isRunning = server->listen(address, targetPort);
  if(!isRunning && tcpPort == 0 && server->serverError() == QAbstractSocket::AddressInUseError)
    isRunning = server->listen(address, 0);
  if(isRunning) {
    int actualPort = server->serverPort();
    lmcTrace::write("TCP server listening on port " + QString::number(actualPort));
  }
  // PortDiagnostics records failures once per incident.
}

void lmcTcpNetwork::stop(void) {
  isRunning = false;
  ++m_generation;
  server->close();
  // Closing a stream emits connectionLost synchronously: detach the map first.
  const auto closing = messageMap;
  messageMap.clear();
  auto* local = locMsgStream; locMsgStream = nullptr;
  for(auto it = closing.begin(); it != closing.end(); ++it) {
    auto* stream = it.value();
    if(stream) { disconnect(stream, nullptr, this, nullptr); stream->stop(); stream->deleteLater(); }
    if(crypto) crypto->removeSession(it.key());
    QString id = it.key(); emit connectionLost(&id);
  }
  if(local && !closing.values().contains(local)) { disconnect(local, nullptr, this, nullptr); local->stop(); local->deleteLater(); }
  if(crypto) crypto->removeSession(localId);
  for(auto* socket : server->findChildren<QTcpSocket*>()) {
    disconnect(socket, nullptr, this, nullptr); socket->abort(); socket->deleteLater();
  }
  const auto abortTransfers = [this](auto& list, FileMode mode) {
    const auto transfers = list; list.clear();
    for(auto* transfer : transfers) {
      disconnect(transfer, nullptr, this, nullptr); transfer->stop();
      XmlMessage message;
      message.addHeader(XN_FROM, transfer->peerId); message.addHeader(XN_TO, localId);
      message.addData(XN_MODE, FileModeNames[mode]); message.addData(XN_FILETYPE, FileTypeNames[transfer->type]);
      message.addData(XN_FILEOP, FileOpNames[FO_Error]); message.addData(XN_FILEID, transfer->id);
      QString id = transfer->peerId, text = message.toString(); emit progressReceived(&id, &text);
      transfer->deleteLater();
    }
  };
  abortTransfers(sendList, FM_Send); abortTransfers(receiveList, FM_Receive);
}

void lmcTcpNetwork::setLocalId(QString* lpszLocalId) {
  localId = *lpszLocalId;
}

void lmcTcpNetwork::setCrypto(lmcCrypto* pCrypto) {
  crypto = pCrypto;
}

void lmcTcpNetwork::addConnection(QString* lpszUserId, QString* lpszAddress, int nPort) {
  if(!peerIdIsText(*lpszUserId)) {
    lmcTrace::write("Error: Invalid peer identifier rejected");
    return;
  }
  if(!isRunning) {
    lmcTrace::write("Warning: TCP server not running. Unable to connect");
    return;
  }
  if(*lpszUserId == localId && locMsgStream) return;

  // Avoid overwriting an already active or handshaking stream for the same remote peer
  if(lpszUserId->compare(localId) != 0 && messageMap.contains(*lpszUserId)) {
    MsgStream* existing = messageMap.value(*lpszUserId, NULL);
    if(existing)
      return;
  }

  int peerPort = nPort > 0 ? nPort : IDS_TCPPORT_LEGACY_VAL;
  lmcTrace::write("Connecting to user " + *lpszUserId + " at " + *lpszAddress + ":" + QString::number(peerPort));

  MsgStream* msgStream = new MsgStream(localId, *lpszUserId, *lpszAddress, peerPort);
  msgStream->setParent(this);
  msgStream->setProperty("outgoing", true);
  msgStream->setProperty("targetPort", peerPort);
  connect(msgStream, &MsgStream::connectionLost, this, &lmcTcpNetwork::msgStream_connectionLost);
  connect(msgStream, &MsgStream::messageReceived, this, &lmcTcpNetwork::receiveMessage);

  //	if connecting to own machine, this stream will be stored in local message stream, else in list
  if(lpszUserId->compare(localId) == 0)
    locMsgStream = msgStream;
  else
    messageMap.insert(*lpszUserId, msgStream);
  msgStream->setProperty("strictProtocol", crypto && !crypto->isLegacyCompatibility());
  msgStream->init();
  QTimer::singleShot(10000, msgStream, [this, msgStream, id = *lpszUserId] {
    QString peer = id;
    if((messageMap.value(id) == msgStream || locMsgStream == msgStream) && (!crypto || !crypto->hasSession(&peer))) msgStream->stop();
  });
}

void lmcTcpNetwork::sendMessage(QString* lpszReceiverId, QString* lpszData) {
  if(!isRunning) {
    lmcTrace::write("Warning: TCP server not running. Message not sent");
    return;
  }

  MsgStream* msgStream;

  if(lpszReceiverId->compare(localId) == 0)
    msgStream = locMsgStream;
  else
    msgStream = messageMap.value(*lpszReceiverId, NULL);

  if(msgStream && msgStream->isConnected()) {
    bool legacyCompat = crypto ? crypto->isLegacySession(*lpszReceiverId) : true;
    lmcTrace::write("Sending TCP data stream to user " + *lpszReceiverId +
                    " [" + (legacyCompat ? "Legacy v1.0" : "Strict v3.0") + "]");
    QByteArray clearData = lpszData->toUtf8();
    QByteArray cipherData = crypto->encrypt(lpszReceiverId, clearData);
    if(cipherData.isEmpty()) {
      lmcTrace::write("Warning: Message could not be sent");
      return;
    }
    //	cipherData should now contain encrypted content
    Datagram::addHeader(DT_Message, cipherData, legacyCompat);
    msgStream->sendMessage(cipherData);
    return;
  }

  lmcTrace::write("Warning: Socket not found. Message sending failed");
}

//	Point-in-time: a dead connection flips this back via removeUser.
bool lmcTcpNetwork::canSendTo(QString* lpszUserId) {
  if(!isRunning)
    return false;
  if(lpszUserId->compare(localId) == 0)
    return locMsgStream && locMsgStream->isConnected() && crypto && crypto->hasSession(lpszUserId);
  if(!messageMap.contains(*lpszUserId))
    return false;
  return messageMap.value(*lpszUserId) && messageMap.value(*lpszUserId)->isConnected() && crypto && crypto->hasSession(lpszUserId);
}

void lmcTcpNetwork::initSendFile(QString* lpszReceiverId, QString* lpszAddress, QString* lpszData, int nPort) {
  XmlMessage xmlMessage(*lpszData);
  int type = Helper::indexOf(FileTypeNames, FT_Max, xmlMessage.data(XN_FILETYPE));
  if(type < 0 || type >= FT_Max) return;

  int peerPort = nPort > 0 ? nPort : IDS_TCPPORT_LEGACY_VAL;
  lmcTrace::write("Sending file " + xmlMessage.data(XN_FILEID) + " to user " + *lpszReceiverId + " at " +
                  *lpszAddress + ":" + QString::number(peerPort));

  FileSender* sender = new FileSender(xmlMessage.data(XN_FILEID), localId, *lpszReceiverId, xmlMessage.data(XN_FILEPATH),
                                      xmlMessage.data(XN_FILENAME), xmlMessage.data(XN_FILESIZE).toLongLong(), *lpszAddress, peerPort, (FileType)type);
  sender->setParent(this);
  connect(sender, &FileSender::progressUpdated, this, &lmcTcpNetwork::update);
  sendList.prepend(sender);
  sender->init();
}

void lmcTcpNetwork::initReceiveFile(QString* lpszSenderId, QString* lpszAddress, QString* lpszData) {
  XmlMessage xmlMessage(*lpszData);
  int type = Helper::indexOf(FileTypeNames, FT_Max, xmlMessage.data(XN_FILETYPE));
  if(type < 0 || type >= FT_Max) return;

  FileReceiver* receiver = new FileReceiver(xmlMessage.data(XN_FILEID), *lpszSenderId, xmlMessage.data(XN_FILEPATH),
                                            xmlMessage.data(XN_FILENAME), xmlMessage.data(XN_FILESIZE).toLongLong(), *lpszAddress, tcpPort, (FileType)type);
  receiver->setParent(this);
  connect(receiver, &FileReceiver::progressUpdated, this, &lmcTcpNetwork::update);
  receiveList.prepend(receiver);
}

void lmcTcpNetwork::fileOperation(FileMode mode, QString* lpszUserId, QString* lpszData) {
  Q_UNUSED(lpszUserId);

  XmlMessage xmlMessage(*lpszData);

  int fileOp = Helper::indexOf(FileOpNames, FO_Max, xmlMessage.data(XN_FILEOP));
  QString id = xmlMessage.data(XN_FILEID);

  if(mode == FM_Send) {
    FileSender* sender = getSender(id, *lpszUserId);
    if(!sender)
      return;

    switch(fileOp) {
    case FO_Cancel:
    case FO_Abort:
      sender->stop();
      removeSender(sender);
      break;
    }
  } else {
    FileReceiver* receiver = getReceiver(id, *lpszUserId);
    if(!receiver)
      return;

    switch(fileOp) {
    case FO_Cancel:
    case FO_Abort:
      receiver->stop();
      removeReceiver(receiver);
      break;
    }
  }
}

void lmcTcpNetwork::settingsChanged(void) {
  lmcSettings settings;
  QString modeStr = settings.value(IDS_PROTOCOLMODE, IDS_PROTOCOLMODE_VAL).toString();
  bool legacyCompat = settings.value(IDS_LEGACYCOMPAT, IDS_LEGACYCOMPAT_VAL).toBool();
  if(modeStr == "Strict v3.0")
    legacyCompat = false;
  else if(modeStr == "Legacy v1.0")
    legacyCompat = true;
  if(crypto)
    crypto->setLegacyCompatibility(legacyCompat);
}

void lmcTcpNetwork::setIPAddress(const QString& szAddress) {
  ipAddress = QHostAddress(szAddress);
}

int lmcTcpNetwork::serverPort(void) const {
  if(!isRunning || !server->isListening())
    return 0;
  int actualPort = server->serverPort();
  return actualPort > 0 ? actualPort : tcpPort;
}

void lmcTcpNetwork::server_newConnection(void) {
  lmcTrace::write("New connection received");
  QTcpSocket* socket = server->nextPendingConnection();
  if(!socket) return;
  socket->setProperty("networkGeneration", QVariant::fromValue(m_generation));
  connect(socket, &QIODevice::readyRead, this, &lmcTcpNetwork::socket_readyRead);
  connect(socket, &QAbstractSocket::disconnected, socket, &QObject::deleteLater);
  QTimer::singleShot(5000, socket, [socket] { if(!socket->property("identified").toBool()) socket->abort(); });
  // Qt 5/Windows may already have buffered the preface before readyRead is connected.
  if(socket->bytesAvailable() > 0)
    QTimer::singleShot(0, socket, [this, socket] { processIncomingSocket(socket); });
}

void lmcTcpNetwork::socket_readyRead(void) {
  processIncomingSocket(qobject_cast<QTcpSocket*>(sender()));
}

void lmcTcpNetwork::processIncomingSocket(QTcpSocket* socket) {
  if(!socket || socket->property("identified").toBool()) return;
  if(!isRunning || socket->property("networkGeneration").toULongLong() != m_generation) { socket->abort(); return; }
  // Match a complete known ID without consuming partial identifiers or the next frame.
  const QByteArray pending = socket->peek(65536);
  QStringList ids = messageMap.keys();
  ids << localId;
  for(const auto* receiver : receiveList) ids << receiver->peerId;
  for(const QString& knownId : ids) {
    if(!peerIdIsText(knownId)) continue;
    const QByteArray id = knownId.toLocal8Bit();
    const QByteArray msg = QByteArray("MSG") + id;
    if(pending == msg || (pending.startsWith(msg) && pending.size() > msg.size() &&
        static_cast<unsigned char>(pending.at(msg.size())) < 0x20)) {
      socket->read(msg.size());
      socket->setProperty("identified", true);
      disconnect(socket, &QIODevice::readyRead, this, &lmcTcpNetwork::socket_readyRead);
      QString userId = knownId;
      addMsgSocket(&userId, socket);
      return;
    }
    if(pending.startsWith("FILE") && pending.size() >= 36 + id.size() && pending.mid(36, id.size()) == id) {
      socket->read(36 + id.size());
      socket->setProperty("identified", true);
      disconnect(socket, &QIODevice::readyRead, this, &lmcTcpNetwork::socket_readyRead);
      QString transferId = QString::fromLatin1(pending.mid(4, 32));
      QString userId = knownId;
      addFileSocket(&transferId, &userId, socket);
      return;
    }
  }
  // New incoming peers are not in messageMap yet; their complete IDs are variable length.
  // A short idle interval is only a legacy fallback. New peers use a terminated UTF-8 ID below.
  if(pending.startsWith("MSG2\n")) {
    const int end = pending.indexOf('\n', 5);
    if(end < 0) { if(pending.size() > 1024) socket->abort(); return; }
    const QByteArray id = pending.mid(5, end - 5);
    if(id.isEmpty() || id.size() > 512) { socket->abort(); return; }
    QString userId;
    if(!decodePeerId(id, false, userId)) {
      lmcTrace::write("Error: Invalid peer identifier rejected");
      socket->abort(); return;
    }
    socket->read(end + 1);
    socket->setProperty("identified", true);
    disconnect(socket, &QIODevice::readyRead, this, &lmcTcpNetwork::socket_readyRead);
    addMsgSocket(&userId, socket);
    return;
  }
  if(!pending.startsWith("MSG") && !QByteArray("MSG2\n").startsWith(pending) && !pending.startsWith("FILE") && !QByteArray("FILE").startsWith(pending)) { socket->abort(); return; }
  if(pending.size() < 3 || QByteArray("MSG2\n").startsWith(pending)) return;
  if(!pending.startsWith("MSG2\n") && pending.startsWith("MSG")) {
    // Legacy clients send no delimiter. Wait for a bounded quiet period; this fallback remains best effort.
    if(!socket->property("legacyScheduled").toBool()) {
      socket->setProperty("legacyScheduled", true);
      QTimer::singleShot(150, socket, [this, socket] {
        if(!isRunning || socket->property("networkGeneration").toULongLong() != m_generation) { socket->abort(); return; }
        socket->setProperty("legacyScheduled", false);
        if(socket->property("identified").toBool()) return;
        QByteArray raw = socket->peek(1025);
        if(!raw.startsWith("MSG")) { socket->abort(); return; }
        const int length = legacyIdentifierLength(raw);
        if(length == 0) return;
        QString id;
        if(length < 0 || !decodePeerId(raw.mid(3, length - 3), true, id)) {
          lmcTrace::write("Error: Invalid peer identifier rejected");
          socket->abort(); return;
        }
        socket->read(length);
        socket->setProperty("identified", true);
        disconnect(socket, &QIODevice::readyRead, this, &lmcTcpNetwork::socket_readyRead);
        addMsgSocket(&id, socket);
      });
    }
  }
  return;
}

void lmcTcpNetwork::msgStream_connectionLost(QString* lpszUserId) {
  MsgStream* closingStream = qobject_cast<MsgStream*>(sender());
  if(!closingStream || !lpszUserId) return;
  if(closingStream == locMsgStream) locMsgStream = nullptr;
  else if(messageMap.value(*lpszUserId) == closingStream) messageMap.remove(*lpszUserId);
  else return; // A superseded stream must not remove the current peer or its keys.
  if(crypto) crypto->removeSession(*lpszUserId);
  emit connectionLost(lpszUserId);
}

void lmcTcpNetwork::update(FileMode mode, FileOp op, FileType type, QString* lpszId, QString* lpszUserId, QString* lpszData) {
  XmlMessage xmlMessage;
  xmlMessage.addHeader(XN_FROM, *lpszUserId);
  xmlMessage.addHeader(XN_TO, localId);
  xmlMessage.addData(XN_MODE, FileModeNames[mode]);
  xmlMessage.addData(XN_FILETYPE, FileTypeNames[type]);
  xmlMessage.addData(XN_FILEOP, FileOpNames[op]);
  xmlMessage.addData(XN_FILEID, *lpszId);

  switch(op) {
  case FO_Complete:
  case FO_Error:
    xmlMessage.addData(XN_FILEPATH, *lpszData);
    if(mode == FM_Send)
      removeSender(static_cast<FileSender*>(sender()));
    else
      removeReceiver(static_cast<FileReceiver*>(sender()));
    break;
  case FO_Progress:
    xmlMessage.addData(XN_FILESIZE, *lpszData);
    break;
  default:
    break;
  }

  QString szMessage = xmlMessage.toString();
  emit progressReceived(lpszUserId, &szMessage);
}

void lmcTcpNetwork::receiveMessage(QString* lpszUserId, QString* lpszAddress, QByteArray& datagram) {
  DatagramHeader* pHeader = NULL;
  if(!Datagram::getHeader(datagram, &pHeader))
    return;
  std::unique_ptr<DatagramHeader> ownedHeader(pHeader);

  pHeader->userId = *lpszUserId;
  pHeader->address = *lpszAddress;
  QByteArray cipherData = Datagram::getData(datagram);
  QByteArray clearData;
  QString szMessage;

  lmcTrace::write("TCP stream type " + QString::number(pHeader->type) +
                  " received from user " + *lpszUserId + " at " + *lpszAddress);

  const bool legacyFrame = !datagram.startsWith("PUBKv3") && !datagram.startsWith("HNDv30") && !datagram.startsWith("MSGv30");
  if(crypto && legacyFrame != crypto->isLegacyCompatibility() && pHeader->type != DT_Message) return;
  if(crypto && pHeader->type == DT_Message && legacyFrame != crypto->isLegacySession(*lpszUserId)) return;
  switch(pHeader->type) {
  case DT_PublicKey:
    //	send a session key back
    sendSessionKey(lpszUserId, cipherData);
    //	Also trigger MT_UserData exchange from client side if session is ready,
    //	ensuring both OpenSSL 1.x and 3.x peers mutually add each other to the contact list.
    if(crypto && crypto->hasSession(lpszUserId))
      emit newConnection(&pHeader->userId, &pHeader->address);
    break;
  case DT_Handshake:
    // decrypt aes key and iv with private key
    crypto->retreiveAES(&pHeader->userId, cipherData);
    if(crypto && crypto->hasSession(&pHeader->userId))
      emit newConnection(&pHeader->userId, &pHeader->address);
    break;
  case DT_Message:
    // decrypt message with aes
    clearData = crypto->decrypt(&pHeader->userId, cipherData);
    if(clearData.isEmpty()) {
      lmcTrace::write("Warning: Message could not be retrieved");
      break;
    }
    szMessage = QString::fromUtf8(clearData.data(), clearData.length());
    emit messageReceived(pHeader, &szMessage);
    break;
  default:
    break;
  }
}

void lmcTcpNetwork::addFileSocket(QString* lpszId, QString* lpszUserId, QTcpSocket* pSocket) {
  FileReceiver* receiver = getReceiver(*lpszId, *lpszUserId);
  if(receiver)
    receiver->init(pSocket);
}

void lmcTcpNetwork::addMsgSocket(QString* lpszUserId, QTcpSocket* pSocket) {
  if(!isRunning) { pSocket->abort(); return; }
  auto* existing = messageMap.value(*lpszUserId);
  if(existing) {
    if(existing->property("outgoing").toBool() && localId < *lpszUserId) {
      const bool established = crypto && crypto->hasSession(lpszUserId);
      QString id = *lpszUserId, address = pSocket->peerAddress().toString();
      const int port = existing->property("targetPort").toInt();
      const auto generation = m_generation;
      pSocket->abort();
      if(established) {
        // A peer may have resumed while our old socket still looks connected.
        existing->stop();
        QTimer::singleShot(0, this, [this, id, address, port, generation]() mutable {
          if(generation == m_generation) addConnection(&id, &address, port);
        });
      }
      return; // Both peers retain the same dialing direction.
    }
    disconnect(existing, nullptr, this, nullptr); existing->stop(); existing->deleteLater();
  }
  if(crypto) crypto->removeSession(*lpszUserId);
  lmcTrace::write("Accepted connection from user " + *lpszUserId);
  bool ok = false;
  quint32 ipv4 = pSocket->peerAddress().toIPv4Address(&ok);
  QString address = ok ? QHostAddress(ipv4).toString() : pSocket->peerAddress().toString();
  MsgStream* msgStream = new MsgStream(localId, *lpszUserId, address, tcpPort);
  msgStream->setParent(this);
  connect(msgStream, &MsgStream::connectionLost, this, &lmcTcpNetwork::msgStream_connectionLost);
  connect(msgStream, &MsgStream::messageReceived, this, &lmcTcpNetwork::receiveMessage);
  messageMap.insert(*lpszUserId, msgStream);
  msgStream->init(pSocket);

  sendPublicKey(lpszUserId);
  QTimer::singleShot(10000, msgStream, [this, msgStream, id = *lpszUserId] {
    QString peer = id;
    if(messageMap.value(id) == msgStream && (!crypto || !crypto->hasSession(&peer))) msgStream->stop();
  });
}

//	Once a new incoming connection is established, the server sends a public key to client
void lmcTcpNetwork::sendPublicKey(QString* lpszUserId) {
  bool legacyCompat = crypto ? crypto->isLegacyCompatibility() : true;
  lmcTrace::write("Sending public key to user " + *lpszUserId +
                  " [" + (legacyCompat ? "Legacy v1.0" : "Strict v3.0") + "]");
  MsgStream* msgStream = messageMap.value(*lpszUserId);
  if(msgStream && crypto) {
    QByteArray publicKey = crypto->getPublicKeyForMode();
    Datagram::addHeader(DT_PublicKey, publicKey, legacyCompat);
    msgStream->sendMessage(publicKey);
  }
}

//	Once the public key from server is received, the client sends a session key which is
//	encrypted with the public key of the server
void lmcTcpNetwork::sendSessionKey(QString* lpszUserId, QByteArray& publicKey) {
  MsgStream* msgStream;

  if(lpszUserId->compare(localId) == 0)
    msgStream = locMsgStream;
  else
    msgStream = messageMap.value(*lpszUserId);

  if(msgStream && crypto) {
    bool legacyCompat = crypto->isLegacyCompatibility();
    lmcTrace::write("Sending session key to user " + *lpszUserId +
                    " [" + (legacyCompat ? "Legacy v1.0" : "Strict v3.0") + "]");
    QByteArray sessionKey = crypto->generateAES(lpszUserId, publicKey);
    if(sessionKey.isEmpty()) {
      lmcTrace::write("Warning: Session key generation failed for " + *lpszUserId);
      return;
    }
    Datagram::addHeader(DT_Handshake, sessionKey, legacyCompat);
    msgStream->sendMessage(sessionKey);
  }
}

FileSender* lmcTcpNetwork::getSender(QString id, QString userId) {
  for(int index = 0; index < sendList.count(); index++)
    if(sendList[index]->id.compare(id) == 0 && sendList[index]->peerId.compare(userId) == 0)
      return sendList[index];

  return NULL;
}

FileReceiver* lmcTcpNetwork::getReceiver(QString id, QString userId) {
  for(int index = 0; index < receiveList.count(); index++)
    if(receiveList[index]->id.compare(id) == 0 && receiveList[index]->peerId.compare(userId) == 0)
      return receiveList[index];

  return NULL;
}

void lmcTcpNetwork::removeSender(FileSender* pSender) {
  int index = sendList.indexOf(pSender);
  FileSender* sender = sendList.takeAt(index);
  sender->deleteLater(); // deleting later is generally safer
}

void lmcTcpNetwork::removeReceiver(FileReceiver* pReceiver) {
  int index = receiveList.indexOf(pReceiver);
  FileReceiver* receiver = receiveList.takeAt(index);
  receiver->deleteLater(); // deleting later is generally safer
}

QHostAddress lmcTcpNetwork::connectedPeerAddress(const QString& peer) const {
  const auto* stream = peer == localId ? locMsgStream : messageMap.value(peer, nullptr);
  return stream ? stream->peerHostAddress() : QHostAddress();
}

QHostAddress lmcTcpNetwork::connectedLocalAddress(const QString& peer) const {
  const auto* stream = peer == localId ? locMsgStream : messageMap.value(peer, nullptr);
  return stream ? stream->localHostAddress() : QHostAddress();
}
