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
#include <QFutureWatcher>
#include <QImage>
#include <QtConcurrent/QtConcurrentRun>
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
  // Batch TLS fragments before checking the adapter and parsing the frame.
  auto* readTimer = new QTimer(this);
  readTimer->setSingleShot(true);
  readTimer->setInterval(8);
  connect(m_socket, &QTcpSocket::readyRead, this, [this,readTimer] {
    // Tiny standalone control packets can be followed immediately by a TLS close.
    if(m_receiveBuffer.isEmpty() && m_socket->bytesAvailable()<=256) {
      readTimer->stop();
      onReadyRead();
    } else if(!readTimer->isActive()) readTimer->start();
  });
  connect(m_socket, &QTcpSocket::disconnected, readTimer, &QTimer::stop);
  connect(readTimer, &QTimer::timeout, this, &RemoteClient::onReadyRead);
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
  ++m_stream;
  m_pauseId.clear();
  m_resuming = false;
  m_nextJpeg.clear();
  m_receiveBuffer.clear();
  emit disconnected();
}

void RemoteClient::onErrorOccurred(QAbstractSocket::SocketError socketError) {
  AdminAudit::record("remote", "error", m_socket->errorString());
  if(socketError==QAbstractSocket::RemoteHostClosedError) {
    // The TLS peer may close before the batched read timer handles its last packet.
    if(m_socket->bytesAvailable() && allowedSocket()) onReadyRead();
    return;
  }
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
  if(!m_pauseId.isEmpty() && type!=REMOTE_PKT_CLOSE && type!=REMOTE_PKT_DISPLAYED) return;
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
  const int limit = int(REMOTE_MAX_PAYLOAD + sizeof(RemotePacketHeader));
  // A read can straddle two valid packets. Bound each packet separately.
  while(m_socket->bytesAvailable()>0) {
    auto bytes = m_socket->read(limit-int(m_receiveBuffer.size()));
    if(bytes.isEmpty()) break;
    m_receiveBuffer.append(bytes);
    while(m_receiveBuffer.size() >= int(sizeof(RemotePacketHeader))) {
      RemotePacketHeader header{};
      memcpy(&header,m_receiveBuffer.constData(),sizeof(header));
      if(header.magic!=REMOTE_MAGIC || header.payloadSize>REMOTE_MAX_PAYLOAD) {
        m_socket->abort();
        return;
      }
      const int total = int(sizeof(header)+header.payloadSize);
      if(m_receiveBuffer.size()<total) break;
      auto payload = m_receiveBuffer.mid(sizeof(header),header.payloadSize);
      m_receiveBuffer.remove(0,total);
      processPacket(header.type,payload);
      if(m_socket->state()!=QAbstractSocket::ConnectedState) return;
    }
  }
  decodeLatest();
}

void RemoteClient::processPacket(quint8 type, const QByteArray& payload) {
  switch(type) {
  case REMOTE_PKT_PAUSE:
    if(payload.isEmpty() || payload.size()>20) { m_socket->abort(); return; }
    ++m_stream;
    m_nextJpeg.clear();
    m_pauseId = payload;
    m_resuming = false;
    emit desktopPaused();
    break;
  case REMOTE_PKT_RESUME:
    if(!m_pauseId.isEmpty() && payload==m_pauseId) m_resuming = true;
    break;
  case REMOTE_PKT_INIT:
    if(!m_pauseId.isEmpty()) return;
    if(payload.size() == 8 || payload.size() == sizeof(RemoteInitPayload)) {
      // Old hosts only supplied the dimensions. Never infer control from video.
      RemoteInitPayload init{};
      memcpy(&init, payload.constData(), payload.size());
      emit initInfoReceived(init.screenWidth, init.screenHeight, init.supportMode);
    }
    break;

  case REMOTE_PKT_FRAME:
    if(!m_pauseId.isEmpty() && !m_resuming) return;
    if(payload.size() >= (int)sizeof(RemoteFrameHeader)) {
      const RemoteFrameHeader* fHeader = reinterpret_cast<const RemoteFrameHeader*>(payload.constData());
      const char* imgBytes = payload.constData() + sizeof(RemoteFrameHeader);
      if(fHeader->imageSize > REMOTE_MAX_PAYLOAD - sizeof(RemoteFrameHeader)) { m_socket->abort(); return; }
      int imgSize = int(fHeader->imageSize);

      if(payload.size() >= (int)(sizeof(RemoteFrameHeader) + imgSize)) {
        m_nextJpeg = QByteArray(imgBytes,imgSize);
      }
    }
    break;

  case REMOTE_PKT_CLOSE:
    if(payload=="desktop-timeout")
      emit connectionError(tr("대상 PC의 권한 확인 대기 시간 3분이 지났습니다."));
    else if(payload=="input-failed")
      emit connectionError(tr("대상 PC에서 입력을 처리하지 못해 화면 공유가 종료되었습니다."));
    else if(payload=="encoding-failed")
      emit connectionError(tr("대상 PC에서 화면을 전송 형식으로 변환하지 못했습니다."));
    if(m_socket->state()==QAbstractSocket::ConnectedState) m_socket->disconnectFromHost();
    break;

  default:
    break;
  }
}

void RemoteClient::decodeLatest() {
  if(m_decoding || m_nextJpeg.isEmpty()) return;
  m_decoding = true;
  QByteArray jpeg;
  jpeg.swap(m_nextJpeg);
  auto* watcher = new QFutureWatcher<QImage>(this);
  connect(watcher,&QFutureWatcher<QImage>::finished,this,[this,watcher,stream=m_stream] {
    watcher->deleteLater();
    m_decoding = false;
    if(stream==m_stream && isConnected()) {
      const auto image = watcher->result();
      if(!image.isNull()) {
        const auto pixmap = QPixmap::fromImage(image);
        if(!pixmap.isNull()) {
          emit frameReceived(pixmap);
          if(stream==m_stream && m_resuming && isConnected()) {
            sendPacket(REMOTE_PKT_DISPLAYED,m_pauseId);
            m_pauseId.clear();
            m_resuming = false;
          }
        }
      }
    }
    decodeLatest();
  });
  // Only the worker's frame and the newest waiting frame are retained.
  watcher->setFuture(QtConcurrent::run([jpeg] { return QImage::fromData(jpeg,"JPG"); }));
}

bool RemoteClient::allowedEndpoint(const QHostAddress& local, const QHostAddress& peer) const {
  return RemoteAccess::allowedConnection(local, peer);
}
void RemoteClient::releaseInputs() {
  if (isConnected()) sendPacket(REMOTE_PKT_RELEASE_INPUTS, {});
}
bool RemoteClient::allowedSocket() const {
  return m_socket && m_socket->state() == QAbstractSocket::ConnectedState &&
      allowedEndpoint(m_socket->localAddress(), m_socket->peerAddress()) &&
      RemoteAccess::activeLocalAddress(m_socket->localAddress());
}
