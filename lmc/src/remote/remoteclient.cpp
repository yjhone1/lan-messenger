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

#include "remoteclient.h"
#include "security/adminaudit.h"
#include "security/remoteaccess.h"
#include <QDebug>
#include <QTimer>
#include <QCryptographicHash>

RemoteClient::RemoteClient(QObject* parent)
  : QObject(parent),
    m_socket(new QSslSocket(this))
{
  connect(m_socket, &QTcpSocket::connected, this, [this] { if(!allowedSocket()) { emit connectionError(tr("허용된 내부망 연결이 아닙니다.")); m_socket->abort(); } });
  auto* policyTimer = new QTimer(this); policyTimer->setInterval(1000);
  connect(policyTimer, &QTimer::timeout, this, [this] { if(m_socket->state() == QAbstractSocket::ConnectedState && !allowedSocket()) m_socket->abort(); });
  policyTimer->start();
  connect(m_socket, &QSslSocket::encrypted, this, &RemoteClient::onConnected);
  connect(m_socket, &QTcpSocket::disconnected, this, &RemoteClient::onDisconnected);
  connect(m_socket, &QTcpSocket::readyRead, this, &RemoteClient::onReadyRead);
  connect(m_socket, &QTcpSocket::errorOccurred, this, &RemoteClient::onErrorOccurred);
  m_socket->setReadBufferSize(16 * 1024 * 1024 + 9);
  m_socket->setProtocol(QSsl::TlsV1_2OrLater);
  connect(m_socket, QOverload<const QList<QSslError>&>::of(&QSslSocket::sslErrors), this,
      [this](const QList<QSslError>& errors) {
    if(!m_fingerprint.isEmpty() && m_socket->peerCertificate().digest(QCryptographicHash::Sha256).toHex() == m_fingerprint)
      m_socket->ignoreSslErrors(errors); // Pinned certificate only, never unconditional bypass.
    else m_socket->abort();
  });
}

RemoteClient::~RemoteClient() {
  disconnectFromHost();
}

void RemoteClient::connectToHost(const QString& host, quint16 port, const QByteArray& token, const QByteArray& fingerprint) {
  disconnectFromHost();
  m_receiveBuffer.clear();
  const QHostAddress address(host);
  if(address.isNull() || !allowedEndpoint(address, address)) { emit connectionError(tr("원격 작업은 192.168.x.x 내부 IP 주소만 허용됩니다.")); return; }
  if(token.size() != 32 || fingerprint.size() != 64) { emit connectionError(tr("Missing secure session credentials")); return; }
  m_token = token;
  m_fingerprint = fingerprint;
  m_socket->connectToHostEncrypted(host, port);
  QTimer::singleShot(5000, m_socket, [this] { if(!m_socket->isEncrypted()) m_socket->abort(); });
}

void RemoteClient::disconnectFromHost() {
  if(m_socket && m_socket->state() != QAbstractSocket::UnconnectedState) {
    sendPacket(REMOTE_PKT_CLOSE, QByteArray());
    m_socket->disconnectFromHost();
  }
}

bool RemoteClient::isConnected() const {
  return (m_socket && m_socket->isEncrypted() && allowedSocket());
}

void RemoteClient::onConnected() {
  if(!allowedSocket()) { m_socket->abort(); return; }
  AdminAudit::record("remote", "connected", "TLS remote connection established; certificate pin verification follows");
  if(m_socket->peerCertificate().digest(QCryptographicHash::Sha256).toHex() != m_fingerprint) { m_socket->abort(); return; }
  sendPacket(REMOTE_PKT_AUTH, m_token);
  m_token.clear();
  emit connected();
}

void RemoteClient::onDisconnected() {
  AdminAudit::record("remote", "disconnected", "Remote viewer connection closed");
  m_receiveBuffer.clear();
  emit disconnected();
}

void RemoteClient::onErrorOccurred(QAbstractSocket::SocketError socketError) {
  AdminAudit::record("remote", "error", m_socket->errorString());
  Q_UNUSED(socketError);
  emit connectionError(m_socket->errorString());
}

void RemoteClient::sendMouseMove(quint32 x, quint32 y) {
  RemoteMousePayload mouse;
  mouse.eventType = REMOTE_MOUSE_MOVE;
  mouse.button = 0;
  mouse.x = x;
  mouse.y = y;
  mouse.delta = 0;

  QByteArray payload(reinterpret_cast<const char*>(&mouse), sizeof(mouse));
  sendPacket(REMOTE_PKT_MOUSE, payload);
}

void RemoteClient::sendMouseButton(RemoteMouseEventType eventType, Qt::MouseButton button, quint32 x, quint32 y) {
  RemoteMousePayload mouse;
  mouse.eventType = eventType;
  mouse.button = static_cast<quint8>(button);
  mouse.x = x;
  mouse.y = y;
  mouse.delta = 0;

  QByteArray payload(reinterpret_cast<const char*>(&mouse), sizeof(mouse));
  sendPacket(REMOTE_PKT_MOUSE, payload);
}

void RemoteClient::sendMouseWheel(qint32 delta, quint32 x, quint32 y) {
  RemoteMousePayload mouse;
  mouse.eventType = REMOTE_MOUSE_WHEEL;
  mouse.button = 0;
  mouse.x = x;
  mouse.y = y;
  mouse.delta = delta;

  QByteArray payload(reinterpret_cast<const char*>(&mouse), sizeof(mouse));
  sendPacket(REMOTE_PKT_MOUSE, payload);
}

void RemoteClient::sendKeyEvent(RemoteKeyEventType eventType, quint32 key, Qt::KeyboardModifiers modifiers) {
  RemoteKeyPayload keyPayload;
  keyPayload.eventType = eventType;
  keyPayload.key = key;
  keyPayload.modifiers = static_cast<quint32>(modifiers);

  QByteArray payload(reinterpret_cast<const char*>(&keyPayload), sizeof(keyPayload));
  sendPacket(REMOTE_PKT_KEY, payload);
}

void RemoteClient::sendPacket(quint8 type, const QByteArray& payload) {
  if(!allowedSocket()) { if(m_socket) m_socket->abort(); return; }
  if(!isConnected())
    return;

  RemotePacketHeader header;
  header.magic = REMOTE_MAGIC;
  header.type = type;
  header.payloadSize = payload.size();

  m_socket->write(reinterpret_cast<const char*>(&header), sizeof(header));
  if(!payload.isEmpty()) {
    m_socket->write(payload);
  }
}

void RemoteClient::onReadyRead() {
  if(!allowedSocket()) { m_socket->abort(); return; }
  m_receiveBuffer.append(m_socket->readAll());
  if(m_receiveBuffer.size() > REMOTE_MAX_PAYLOAD + sizeof(RemotePacketHeader)) { m_socket->abort(); return; }

  while(m_receiveBuffer.size() >= (int)sizeof(RemotePacketHeader)) {
    const RemotePacketHeader* pHeader = reinterpret_cast<const RemotePacketHeader*>(m_receiveBuffer.constData());
    if(pHeader->magic != REMOTE_MAGIC) {
      // Find magic
      int idx = m_receiveBuffer.indexOf("\x54\x4D\x45\x52"); // little endian "REMT"
      if(idx > 0) {
        m_receiveBuffer.remove(0, idx);
      } else {
        m_receiveBuffer.remove(0, 1);
      }
      continue;
    }

    if(pHeader->payloadSize > REMOTE_MAX_PAYLOAD) { m_socket->abort(); return; }
    int totalSize = sizeof(RemotePacketHeader) + pHeader->payloadSize;
    if(m_receiveBuffer.size() < totalSize) {
      // Waiting for remaining bytes
      break;
    }

    quint8 type = pHeader->type;
    QByteArray payload = m_receiveBuffer.mid(sizeof(RemotePacketHeader), pHeader->payloadSize);
    m_receiveBuffer.remove(0, totalSize);

    processPacket(type, payload);
  }
}

void RemoteClient::processPacket(quint8 type, const QByteArray& payload) {
  switch(type) {
  case REMOTE_PKT_INIT:
    if(payload.size() == 8 || payload.size() == sizeof(RemoteInitPayload)) {
      // Old hosts only supplied the dimensions. Never infer control from video.
      RemoteInitPayload init{};
      memcpy(&init, payload.constData(), payload.size());
      emit initInfoReceived(init.screenWidth, init.screenHeight, init.supportMode);
    }
    break;

  case REMOTE_PKT_FRAME:
    if(payload.size() >= (int)sizeof(RemoteFrameHeader)) {
      const RemoteFrameHeader* fHeader = reinterpret_cast<const RemoteFrameHeader*>(payload.constData());
      const char* imgBytes = payload.constData() + sizeof(RemoteFrameHeader);
      if(fHeader->imageSize > REMOTE_MAX_PAYLOAD - sizeof(RemoteFrameHeader)) { m_socket->abort(); return; }
      int imgSize = int(fHeader->imageSize);

      if(payload.size() >= (int)(sizeof(RemoteFrameHeader) + imgSize)) {
        QPixmap pixmap;
        if(pixmap.loadFromData(reinterpret_cast<const uchar*>(imgBytes), imgSize, "JPG")) {
          emit frameReceived(pixmap);
        }
      }
    }
    break;

  case REMOTE_PKT_CLOSE:
    disconnectFromHost();
    break;

  default:
    break;
  }
}

bool RemoteClient::allowedEndpoint(const QHostAddress& local, const QHostAddress& peer) const {
  return RemoteAccess::allowedConnection(local, peer);
}
QHostAddress RemoteClient::assistanceTarget() const {
  if (!isConnected() ||
      !RemoteAccess::allowedAdministratorConnection(m_socket->peerAddress(), m_socket->localAddress()))
    return {};
  return QHostAddress(m_socket->peerAddress().toIPv4Address());
}
bool RemoteClient::allowedSocket() const {
  return m_socket && m_socket->state() == QAbstractSocket::ConnectedState &&
      allowedEndpoint(m_socket->localAddress(), m_socket->peerAddress()) &&
      RemoteAccess::activeLocalAddress(m_socket->localAddress());
}
