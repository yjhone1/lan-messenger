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

#ifndef REMOTECLIENT_H
#define REMOTECLIENT_H

#include <QObject>
#include <QSslSocket>
#include <QHostAddress>
#include <QPixmap>
#include <QByteArray>
#include "remotedefinitions.h"

class RemoteClient : public QObject {
  Q_OBJECT

public:
  explicit RemoteClient(QObject* parent = nullptr);
  ~RemoteClient();

  void connectToHost(const QString& host, quint16 port, const QByteArray& token, const QByteArray& fingerprint);
  void disconnectFromHost();
  bool isConnected() const;
  quint64 pauseNumber() const { return m_pauseId.toULongLong(); }
  void releaseInputs();

  void sendMouseMove(quint32 x, quint32 y);
  void sendMouseButton(RemoteMouseEventType eventType, Qt::MouseButton button, quint32 x, quint32 y);
  void sendMouseWheel(qint32 delta, quint32 x, quint32 y);
  void sendKeyEvent(RemoteKeyEventType eventType, quint32 key, Qt::KeyboardModifiers modifiers);

signals:
  void connected();
  void disconnected();
  void connectionError(const QString& errorMessage);
  void initInfoReceived(quint32 screenWidth, quint32 screenHeight, quint8 supportMode);
  void desktopPaused();
  void frameReceived(const QPixmap& pixmap);

protected:
  virtual bool allowedEndpoint(const QHostAddress& local, const QHostAddress& peer) const;
private slots:
  void onConnected();
  void onDisconnected();
  void onReadyRead();
  void onErrorOccurred(QAbstractSocket::SocketError socketError);

private:
  bool allowedSocket() const;
  void sendPacket(quint8 type, const QByteArray& payload);
  void processPacket(quint8 type, const QByteArray& payload);

  QSslSocket* m_socket;
  QByteArray m_token;
  QByteArray m_fingerprint;
  QByteArray m_receiveBuffer;
  QByteArray m_nextJpeg, m_pauseId;
  bool m_resuming = false;
  bool m_decoding = false;
  quint64 m_stream = 0;
  void decodeLatest();
};

#endif // REMOTECLIENT_H
