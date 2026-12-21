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

#ifndef REMOTESERVER_H
#define REMOTESERVER_H

#include <QObject>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QDeadlineTimer>
class ResumeMonitor;
#include <QByteArray>
#include <QLibrary>
#include <QPointer>
#include <QDialog>
#include <QSet>
class RemoteConsent;
#include "remotedefinitions.h"
#include "remotetls.h"

class RemoteServer : public QObject {
  Q_OBJECT

public:
  explicit RemoteServer(QObject* parent = nullptr);
  ~RemoteServer();

  bool startServer(quint16 port = 0);
  void stopServer();
  QByteArray verificationCode() const { return fingerprint().left(16) + m_accessCode; }
  QByteArray sessionToken() const { return m_token; }
  QByteArray fingerprint() const { return m_server->fingerprint(); }
  quint16 serverPort() const;
  bool isClientConnected() const;

signals:
  void clientConnected(const QString& peerAddress);
  void clientDisconnected();
  void serverStopped();
  void desktopCheck(quint64 id, const QString& result);
  void inputOutcome(const QString& outcome);

private:
  QByteArray m_closeReason;
  bool clickReported = false, keyReported = false;

private slots:
  void onNewConnection();
  void onClientDisconnected();
  void onReadyRead();
  void captureAndSendFrame();

private:
  friend class TstRemote;
  friend class lmcCore;
  void bindApproval(const RemoteConsent& approval);
  bool controlAllowed() const;
  bool approvalActive() const;
  bool desktopReady();
  bool updateDesktop(bool active);
  ResumeMonitor* m_monitor = nullptr;
  QDeadlineTimer m_desktopDeadline;
  QByteArray m_pauseId;
  bool m_resuming = false;
  bool m_returnedToDesktop = false;
  bool m_inputBlocked = false;
  void inputFailed(const QString& outcome);
  quint64 m_pauseNumber = 0;
  void endControl();
  void releaseInputs();
  bool m_approved = false;
  QPointer<QDialog> m_indicator;
  QSet<quint32> m_pressedKeys;
  QSet<quint8> m_pressedButtons;
  QSize m_screenSize;
  // Private listener injection keeps loopback TLS fixtures out of the production constructor.
  RemoteServer(RemoteTlsListener* listener, QObject* parent);
  bool allowedSocket() const;
  void processPacket(quint8 type, const QByteArray& payload);
  void handleMousePacket(const RemoteMousePayload& mouse);
  void handleKeyPacket(const RemoteKeyPayload& key);
  void sendPacket(quint8 type, const QByteArray& payload);

  void initInputSimulator();
  void cleanupInputSimulator();

  RemoteTlsListener* m_server;
  QByteArray m_token;
  QByteArray m_accessCode;
  bool m_authenticated = false;
  QTcpSocket* m_clientSocket;
  QTimer* m_frameTimer;
  QByteArray m_receiveBuffer;
  int m_jpegQuality;
  int m_frameIntervalMs;

  // Dynamic X11 input simulation on Linux
#ifdef Q_OS_LINUX
  QLibrary m_x11Lib;
  QLibrary m_xtstLib;
  void* m_display;
  bool m_x11Available;
#endif
};

#endif // REMOTESERVER_H
