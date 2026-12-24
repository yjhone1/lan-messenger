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


#ifndef LMC_H
#define LMC_H

#include <QObject>
#include <QTimer>
#include <QSysInfo>
#include <QPointer>
#include <QSet>
#include "core/shared.h"
#include "core/settings.h"
#include "messaging/messaging.h"
#include "gui/main/mainwindow.h"
#include "rosterrecovery.h"
#include <QTimer>
#include "gui/chat/chatwindow.h"
#include "messaging/history.h"
#include "core/stdlocation.h"
#include "gui/files/transferwindow.h"
#include "gui/history/historywindow.h"
#include "gui/main/settingsdialog.h"
#include "gui/contacts/userinfowindow.h"
#include "gui/main/helpwindow.h"
#include "gui/main/updatewindow.h"
#include "gui/chat/chatroomwindow.h"
#include "gui/contacts/userselectdialog.h"
#include "gui/main/aboutdialog.h"
#include "gui/chat/broadcastwindow.h"
#include "remote/remoteserver.h"
#include "remote/pendingremote.h"
#include "remote/remoteviewerwindow.h"
#include "security/aiagentblocker.h"
#include "security/adminauth.h"
#include "security/agentdailymonitor.h"
#include "security/agentmanagerdialog.h"
#include "security/managementdialog.h"
#include <QJsonArray>

class lmcCore : public QObject {
  Q_OBJECT

public:
  lmcCore(void);
  ~lmcCore(void);
  void init(const QString& szCommandArgs);
  bool start(void);

public slots:
  bool receiveAppMessage(const QString& szMessage);
  void aboutToExit(void);

private slots:
  void exitApp(void);
  void timer_timeout(void);
  void startChat(QString* lpszUserId);
  void startChatRoom(QString* lpszThreadId);
  void sendMessage(MessageType type, QString* lpszUserId, XmlMessage* pMessage);
  void receiveMessage(MessageType type, QString* lpszUserId, XmlMessage* pMessage);
  void connectionStateChanged(void);
  void showTransfers(void);
  void showManagement();
  void showPowerNotice(const QString& controller,const QString& operation,int seconds);
  void showHistory(void);
  void showSettings(void);
  void showHelp(QRect* pRect);
  void showUpdate(QRect* pRect);
  void showAbout(void);
  void showBroadcast(void);
  void showPublicChat();
  void historyCleared(void);
  void fileHistoryCleared(void);
  void showTrayMessage(TrayMessageType type, QString szMessage, QString szTitle = QString(), TrayMessageIcon icon = TMI_Info);
  void updateGroup(GroupOp op, QVariant value1, QVariant value2);
  void addContacts(QStringList* pExcludList);
  void chatWindow_closed(QString* lpszUserId);
  void chatRoomWindow_closed(QString* lpszThreadId);
  void startRemoteDesktop(QString* lpszUserId);
  void requestAdminDiagnostics(QString* lpszUserId);
  void requestInstalledPrograms(const QString& target, quint64 generation);
  void requestAgentManagement(QString* lpszUserId);
  void onViewerClosed(const QString& targetUserId);
  void onAgentProcessBlocked(const QString& agentKey,
                             const QString& agentName,
                             const QString& processName,
                             qint64 pid);

private:
  bool authenticateAdministrator(bool openConsole);
  bool adminViewCurrent(const QString& target,const QString& action,quint64 generation) const;
  void beginAdminAction(const QString& target, const QString& action, const QJsonObject& command = {});
  void agentManagementResult(const QString& target, const QJsonObject& result);
  void adminActionStatus(const QString& target, const QString& action, const QString& text, quint64 generation = 0);
  bool allowedRemotePeer(const QString& peer) const;
  void processAdminMessage(MessageType type, QString* peer, XmlMessage* message);
  QJsonObject adminSnapshot() const;
  void stop(void);
  void loadSettings(void);
  void settingsChanged(void);
  void processMessage(MessageType type, QString* lpszUserId, XmlMessage* pMessage);
  void processFile(MessageType type, QString* lpszUserId, XmlMessage* pMessage);
  void routeMessage(MessageType type, QString* lpszUserId, XmlMessage* pMessage);
  void routeGroupMessage(MessageType type, QString* lpszUserId, XmlMessage* pMessage);
  void processPublicMessage(MessageType type, QString* lpszUserId, XmlMessage* pMessage);
  void processRemoteMessage(MessageType type, QString* lpszUserId, XmlMessage* pMessage);
  void createTransferWindow(void);
  void showTransferWindow(bool show = false);
  void initFileTransfer(MessageType type, FileMode mode, QString* lpszUserId, XmlMessage* pMessage);
  void showUserInfo(XmlMessage* pMessage);
  void createChatWindow(QString* lpszUserId);
  void showChatWindow(lmcChatWindow* chatWindow, bool show, bool alert = false);
  void createChatRoomWindow(QString* lpszThreadId);
  void showChatRoomWindow(lmcChatRoomWindow* chatRoomWindow, bool show, bool alert = false, bool add = false);
  void showPublicChatWindow(bool show, bool alert = false, bool open = false);
  QStringList showSelectContacts(QWidget* parent, uint caps, QStringList* excludeList);

  lmcSettings* pSettings;
  QTimer* pTimer;
  lmcMessaging* pMessaging;
  lmcMainWindow* pMainWindow;
  QTimer m_rosterTimer;
  RosterRecovery m_rosterRecovery;
  void rebuildRoster();
  QList<lmcChatWindow*> chatWindows;
  QList<lmcChatRoomWindow*> chatRoomWindows;
  lmcTransferWindow* pTransferWindow;
  QPointer<lmcHistoryWindow> pHistoryWindow;
  QPointer<lmcSettingsDialog> pSettingsDialog;
  QPointer<lmcUserInfoWindow> pUserInfoWindow;
  QPointer<lmcHelpWindow> pHelpWindow;
  lmcUpdateWindow* pUpdateWindow;
  QPointer<lmcChatRoomWindow> pPublicChatWindow;
  QPointer<lmcUserSelectDialog> pUserSelectDialog;
  QPointer<lmcAboutDialog> pAboutDialog;
  QPointer<lmcBroadcastWindow> pBroadcastWindow;
  QPointer<RemoteServer> pRemoteServer;
  QPointer<QDialog> m_remoteConsent;
  QString m_consentPeer;
  void startApprovedRemote(const RemoteConsent& approval, QString peer, const QString& local, const QString& nonce, const QByteArray& adminKey);
  QString remoteHostPeer, remoteCheckNonce;
  QString m_remoteController;
  AdminAuth m_adminAuth;
  QString m_consolePassword;
  QMap<QString,QString> m_targetPasswords;

  AgentDailyMonitor* m_agentDaily = nullptr;
  QDateTime m_dailyNextSend;
  void flushAgentDailyReports();
  void processAgentDailyMessage(MessageType type, QString* peer, XmlMessage* message);
  struct AdminRequest { QString password, action, nonce; QByteArray key; quint64 serial; QJsonObject command; };
  QPointer<AgentManagerDialog> m_agentManager;
  QMap<QString, AdminRequest> m_adminRequests;
  void clearAdminCredentials();
  quint64 m_adminSerial = 0;
  bool m_programQueryRunning = false;
  PeerHistory m_peerHistory;
  void recordRoster();
  void showAllContacts();
  QPointer<ManagementDialog> m_management;
  bool m_managementBusy = false;
  QJsonArray m_receivedInstallers;
  QString m_powerController;
  bool m_updateLaunching = false;
  QDateTime m_powerUntil;
  void handleManagement(const QString& peer,const QString& action,const QString& nonce,const QByteArray& proof,const QByteArray& payload,quint64 generation,bool self);
  bool allowedAdminRequester(const QString& peer) const;
  bool controllerAuthorized(const QString& peer,const QString& action,const QString& nonce,const QByteArray& key,const QByteArray& controllerPacket,const QByteArray& commandPayload = {}, QString* controller = nullptr);
  void collectInstalledPrograms(const QString& peer, const QByteArray& key, const QString& nonce, quint64 generation, bool local, const QString& controller = {});
  PendingRemote pendingRemoteRequests;
  QMap<QString, QPointer<RemoteViewerWindow>> remoteViewerWindows;
  bool messageTop;
  bool pubMessagePop;
  QString lang;
  bool adaptiveRefresh;
  int refreshTime;
  XmlMessage* pInitParams;
};

#endif // LMC_H
