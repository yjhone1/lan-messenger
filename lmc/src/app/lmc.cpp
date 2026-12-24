#include "security/remoteaccess.h"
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


#include <QInputDialog>
#include <QListWidget>
#include <QScrollBar>
#include <QPushButton>
#include <QJsonDocument>
#include <QJsonArray>
#include "security/adminaudit.h"
#include <QCryptographicHash>
#include <QDialogButtonBox>
#include <QVBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QSet>
#include <QUuid>
#include <QFileInfo>
#include <QTranslator>
#include "security/terminationdiagnostics.h"
#include "core/trace.h"
#include "lmc.h"
#include "remote/remoteconsent.h"
#include "security/managedpc.h"
#include "security/managementaccess.h"

lmcCore::lmcCore(void) {
  pMessaging = new lmcMessaging();
  m_agentDaily = new AgentDailyMonitor(this);
  connect(m_agentDaily,&AgentDailyMonitor::reportReady,this,&lmcCore::flushAgentDailyReports);
  auto* dailyDelivery=new QTimer(this);
  dailyDelivery->setInterval(60000);
  connect(dailyDelivery,&QTimer::timeout,this,&lmcCore::flushAgentDailyReports);
  dailyDelivery->start();
  connect(pMessaging, &lmcMessaging::messageReceived, this, &lmcCore::receiveMessage);
  connect(pMessaging, &lmcMessaging::portNotice, this, [this](const QString& message, bool recovered) {
    showTrayMessage(TM_Connection,message,tr("LAN Messenger 포트 점검"),recovered ? TMI_Info : TMI_Warning);
  }, Qt::QueuedConnection);
  connect(pMessaging, &lmcMessaging::connectionStateChanged, this, &lmcCore::connectionStateChanged);
  connect(pMessaging,&lmcMessaging::receivedFileComplete,this,[this](const QString& sender,const QString& path,const QString& name){
    if(!allowedRemotePeer(sender) || !ManagedPc::validInstallerName(name))return;
    m_receivedInstallers.append(QJsonObject{{"sender",sender},{"token",QUuid::createUuid().toString(QUuid::WithoutBraces)},{"path",path},{"name",name},{"bytes",double(QFileInfo(path).size())},{"receivedUtc",QDateTime::currentDateTimeUtc().toString(Qt::ISODate)}});
    while(m_receivedInstallers.size()>20)m_receivedInstallers.removeFirst();
  });
  auto* accessPolicy=new QTimer(this);accessPolicy->setInterval(1000);
  connect(accessPolicy, &QTimer::timeout, this, [this] {
    if(!remoteViewerWindows.isEmpty() && !AdminViewSession::isDesignatedPc())
      closeRemoteViewers(remoteViewerWindows);
    if (m_remoteConsent && !allowedAdminRequester(m_consentPeer)) m_remoteConsent->reject();
    if(pRemoteServer&&!m_remoteController.isEmpty()&&!allowedAdminRequester(remoteHostPeer))pRemoteServer->stopServer();
  });
  accessPolicy->start();
  pMainWindow = new lmcMainWindow();
  connect(pMainWindow, &lmcMainWindow::appExiting, this, &lmcCore::exitApp);
  connect(pMainWindow, &lmcMainWindow::chatStarting, this, &lmcCore::startChat);
  connect(pMainWindow, &lmcMainWindow::chatRoomStarting, this, &lmcCore::startChatRoom);
  connect(pMainWindow, &lmcMainWindow::messageSent, this, &lmcCore::sendMessage);
  connect(pMainWindow, &lmcMainWindow::showManagement, this, &lmcCore::showManagement);
  connect(pMainWindow, &lmcMainWindow::showTransfers, this, &lmcCore::showTransfers);
  connect(pMainWindow, &lmcMainWindow::showHistory, this, &lmcCore::showHistory);
  connect(pMainWindow, &lmcMainWindow::showSettings, this, &lmcCore::showSettings);
  connect(pMainWindow, &lmcMainWindow::showHelp, this, &lmcCore::showHelp);
  connect(pMainWindow, &lmcMainWindow::showUpdate, this, &lmcCore::showUpdate);
  connect(pMainWindow, &lmcMainWindow::showAbout, this, &lmcCore::showAbout);
  connect(pMainWindow, &lmcMainWindow::showBroadcast, this, &lmcCore::showBroadcast);
  connect(pMainWindow, &lmcMainWindow::showPublicChat, this, &lmcCore::showPublicChat);
  auto* credentialPolicy=new QTimer(this);
  connect(credentialPolicy,&QTimer::timeout,this,[]{
    lmcSettings settings;
    if(AdminViewSession::isDesignatedPc()){settings.setValue("Security/DesignatedAdminProfile",true);return;}
    if(!settings.value("Security/DesignatedAdminProfile",false).toBool() && RemoteAccess::hasLocalNetwork())AdminAuth::initializeManagedPassword(true);
  });credentialPolicy->start(2000);
  connect(pMainWindow, &lmcMainWindow::remoteStarting, this, &lmcCore::startRemoteDesktop);
  connect(pMainWindow,&lmcMainWindow::recoverContacts,this,&lmcCore::rebuildRoster);
  connect(&m_rosterTimer,&QTimer::timeout,this,[this] {
    // Do not invalidate tree items during a drag or a nested group editor.
    if(QApplication::mouseButtons()!=Qt::NoButton || QApplication::activePopupWidget() ||
       QApplication::activeModalWidget()) return;
    const auto stats=pMainWindow->rosterDiagnostics(pMessaging->visibleContacts());
    const bool empty=stats.value("표시 대상 인원").toInt()==0 && stats.value("그룹 배치 인원").toInt()==0;
    if(empty || stats.value("표시 대상 인원").toInt()>0)
      m_rosterRecovery.monitorEmpty(empty,empty?pMessaging->connectionDiagnostics():QJsonObject{},[this] {
        if(pMessaging->isConnected()) pMessaging->update();
      });
    m_rosterRecovery.check(stats,pMessaging->isConnected(),[this]{ rebuildRoster(); });
  });
  connect(pMainWindow,&lmcMainWindow::showAllContacts,this,&lmcCore::showAllContacts);
  connect(pMainWindow, &lmcMainWindow::groupUpdated, this, &lmcCore::updateGroup);
  pPublicChatWindow = new lmcChatRoomWindow();
  connect(pPublicChatWindow, &lmcChatRoomWindow::messageSent, this, &lmcCore::sendMessage);
  connect(pPublicChatWindow, &lmcChatRoomWindow::chatStarting, this, &lmcCore::startChat);
  chatWindows.clear();
  chatRoomWindows.clear();
  pTransferWindow = nullptr;
  pHistoryWindow = nullptr;
  pSettingsDialog = nullptr;
  pUserInfoWindow = nullptr;
  pHelpWindow = nullptr;
  pUpdateWindow = nullptr;
  pUserSelectDialog = nullptr;
  pAboutDialog = nullptr;
  pBroadcastWindow = nullptr;
  pTimer = nullptr;
  lmcSettings pendingSettings;const auto pending=QJsonDocument::fromJson(pendingSettings.value("Management/PendingPower").toByteArray()).object();
  m_powerUntil=QDateTime::fromString(pending.value("until").toString(),Qt::ISODateWithMs);
  if(m_powerUntil>QDateTime::currentDateTimeUtc()&&m_powerUntil<QDateTime::currentDateTimeUtc().addSecs(3601)){m_powerController=pending.value("controller").toString();const auto operation=pending.value("op").toString();QTimer::singleShot(1000,this,[this,operation]{if(!m_powerController.isEmpty())showPowerNotice(m_powerController,operation,int(QDateTime::currentDateTimeUtc().secsTo(m_powerUntil)));});}
}

lmcCore::~lmcCore(void) {
}

void lmcCore::init(const QString& szCommandArgs) {
  //	prevent auto app exit when last visible window is closed
  qApp->setQuitOnLastWindowClosed(false);

  QStringList arguments = szCommandArgs.split("\n", Qt::SkipEmptyParts);
  //	remove duplicates
  arguments = QSet<QString>(arguments.begin(), arguments.end()).values();

  pInitParams = new XmlMessage();
  if(arguments.contains("/silent", Qt::CaseInsensitive))
    pInitParams->addData(XN_ARGSILENTMODE, LMC_TRUE);
  for(int index = 0; index < arguments.count(); index++) {
    if(arguments.at(index).startsWith("/udpport=", Qt::CaseInsensitive)) {
      QString port = arguments.at(index).mid(QString("/udpport=").length());
      pInitParams->addData(XN_ARGUDPPORT, port);
      continue;
    }
    if(arguments.at(index).startsWith("/config=", Qt::CaseInsensitive)) {
      QString configFile = arguments.at(index).mid(QString("/config=").length());
      pInitParams->addData(XN_ARGCONFIG, configFile);
      continue;
    }
  }

  lmcTrace::write("Application initialized");

  loadSettings();

  lmcTrace::write("Settings loaded");

  pMessaging->init(pInitParams);
  pMainWindow->init(pMessaging->localUser, &pMessaging->groupList, pMessaging->isConnected());
  pPublicChatWindow->init(pMessaging->localUser, pMessaging->isConnected());
}

bool lmcCore::start(void) {
  lmcTrace::write("Application started");
  pMessaging->start();
  pMainWindow->start();
  m_rosterTimer.start(2000);
  auto* rememberPeers=new QTimer(this);
  connect(rememberPeers,&QTimer::timeout,this,&lmcCore::recordRoster);
  rememberPeers->start(30000);
  if(!pMessaging->isConnected()) pMainWindow->connectionStateChanged(false);

  pTimer = new QTimer(this);
  connect(pTimer, &QTimer::timeout, this, &lmcCore::timer_timeout);
  //	Set the timer to trigger 10 seconds after the application starts. After the
  //	first trigger, the timeout period will be decided by user settings.
  adaptiveRefresh = false;
  pTimer->start(10000);
  bool autoStart = pSettings->value(IDS_AUTOSTART, IDS_AUTOSTART_VAL).toBool();
  lmcSettings::setAutoStart(autoStart);

  connect(AiAgentBlocker::instance(), &AiAgentBlocker::agentProcessBlocked,
          this, &lmcCore::onAgentProcessBlocked, Qt::UniqueConnection);
  AiAgentBlocker::instance()->start();
  m_agentDaily->start();

  return true;
}

//	This is the initial point where settings are used in the application
void lmcCore::loadSettings(void) {
  pSettings = new lmcSettings();
  bool silent = Helper::stringToBool(pInitParams->data(XN_ARGSILENTMODE));
  if(!pSettings->migrateSettings() && !silent) {
    // settings were reset. Show an alert if not in silent mode
    QString message = tr("Your preferences file is corrupt or invalid.\n\n%1 is unable to recover your settings.");
    QMessageBox::warning(NULL, lmcStrings::appName(), message.arg(lmcStrings::appName()));
  }
  if(pInitParams->dataExists(XN_ARGCONFIG)) {
    QString configFile = pInitParams->data(XN_ARGCONFIG);
    if(!pSettings->loadFromConfig(configFile) && !silent) {
      QString message = tr("Preferences could not be imported from '%1'.\n\n"
                           "File may not exist, or may not be compatible with this version of %2.");
      QMessageBox::warning(NULL, lmcStrings::appName(), message.arg(configFile, lmcStrings::appName()));
    }
  }
  lang = pSettings->value(IDS_LANGUAGE, IDS_LANGUAGE_VAL).toString();
  Application::setLanguage(lang);
  Application::setLayoutDirection(tr("LAYOUT_DIRECTION") == RTL_LAYOUT ? Qt::RightToLeft : Qt::LeftToRight);
  messageTop = pSettings->value(IDS_MESSAGETOP, IDS_MESSAGETOP_VAL).toBool();
  pubMessagePop = pSettings->value(IDS_PUBMESSAGEPOP, IDS_PUBMESSAGEPOP_VAL).toBool();
  refreshTime = pSettings->value(IDS_REFRESHTIME, IDS_REFRESHTIME_VAL).toInt() * 1000;
}

void lmcCore::settingsChanged(void) {
  pSettings->sync();
  QString appLang = pSettings->value(IDS_LANGUAGE, IDS_LANGUAGE_VAL).toString();
  if(appLang.compare(lang) != 0) {
    lang = appLang;
    Application::setLanguage(lang);
    Application::setLayoutDirection(tr("LAYOUT_DIRECTION") == RTL_LAYOUT ? Qt::RightToLeft : Qt::LeftToRight);
    lmcStrings::retranslate();
  }

  pMessaging->settingsChanged();
  pMainWindow->settingsChanged();
  if(pPublicChatWindow)
    pPublicChatWindow->settingsChanged();
  for(int index = 0; index < chatWindows.count(); index++)
    chatWindows[index]->settingsChanged();
  for(int index = 0; index < chatRoomWindows.count(); index++)
    chatRoomWindows[index]->settingsChanged();
  if(pTransferWindow)
    pTransferWindow->settingsChanged();
  if(pUserInfoWindow)
    pUserInfoWindow->settingsChanged();
  if(pHistoryWindow)
    pHistoryWindow->settingsChanged();
  if(pSettingsDialog)
    pSettingsDialog->settingsChanged();
  if(pHelpWindow)
    pHelpWindow->settingsChanged();
  if(pAboutDialog)
    pAboutDialog->settingsChanged();
  if(pBroadcastWindow)
    pBroadcastWindow->settingsChanged();

  messageTop = pSettings->value(IDS_MESSAGETOP, IDS_MESSAGETOP_VAL).toBool();
  pubMessagePop = pSettings->value(IDS_PUBMESSAGEPOP, IDS_PUBMESSAGEPOP_VAL).toBool();
  refreshTime = pSettings->value(IDS_REFRESHTIME, IDS_REFRESHTIME_VAL).toInt() * 1000;
  if(pTimer)
    pTimer->setInterval(refreshTime);
  bool autoStart = pSettings->value(IDS_AUTOSTART, IDS_AUTOSTART_VAL).toBool();
  lmcSettings::setAutoStart(autoStart);
}

void lmcCore::stop(void) {
  m_rosterTimer.stop();
  m_rosterRecovery.interrupt();
  recordRoster();
  if (m_remoteConsent) {
    m_remoteConsent->disconnect(this);
    m_remoteConsent->reject();
    m_remoteConsent.clear();
    m_consentPeer.clear();
  }
  for(int index = 0; index < chatWindows.count(); index++) {
    chatWindows[index]->stop();
    chatWindows[index]->deleteLater();
  }

  for(int index = 0; index < chatRoomWindows.count(); index++) {
    chatRoomWindows[index]->stop();
    chatRoomWindows[index]->deleteLater();
  }

  if(pTransferWindow) {
    pTransferWindow->stop();
    pTransferWindow->deleteLater();
  }

  if(pHistoryWindow) {
    pHistoryWindow->stop();
    pHistoryWindow->deleteLater();
  }

  if(pUserInfoWindow)
    pUserInfoWindow->deleteLater();

  if(pHelpWindow) {
    pHelpWindow->stop();
    pHelpWindow->deleteLater();
  }

  if(pUpdateWindow) {
    pUpdateWindow->stop();
    pUpdateWindow->deleteLater();
  }

  if(pBroadcastWindow) {
    pBroadcastWindow->stop();
    pBroadcastWindow->deleteLater();
  }

  if(pPublicChatWindow) {
    pPublicChatWindow->stop();
    pPublicChatWindow->deleteLater();
  }

  if(pRemoteServer) {
    pRemoteServer->stopServer();
    delete pRemoteServer;
    pRemoteServer = nullptr;
  }
  pendingRemoteRequests.clear();
  closeRemoteViewers(remoteViewerWindows);

  if(pTimer)
    pTimer->stop();

  AiAgentBlocker::instance()->stop();
  if(m_agentDaily)m_agentDaily->stop();

  pMessaging->stop();
  pMainWindow->stop();

  lmcTrace::write("Application stopped");
}

//	This slot handles the exit signal emitted by main window when the user
//	selects quit from the menu.
void lmcCore::exitApp(void) {
  qApp->quit();
}

//	This slot handles the signal emitted by QApplication when the application
//	quits either by user interaction or from operating system signal.
void lmcCore::aboutToExit(void) {
  stop();
  pSettings->setValue(IDS_VERSION, IDA_VERSION);

  lmcTrace::write("Application exit");

  pSettings->sync();
}

void lmcCore::timer_timeout(void) {
  //	Refresh the contacts list whenever the timer triggers
  pMessaging->update();
  if(adaptiveRefresh) {
    //	The refresh interval is doubled until the refresh time defined by user is reached.
    //	Then keep refreshing at that interval.
    int nextInterval = pTimer->interval() * 2;
    int maxInterval = pSettings->value(IDS_REFRESHTIME, IDS_REFRESHTIME_VAL).toInt() * 1000;
    int interval = qMin(nextInterval, maxInterval);
    adaptiveRefresh = (nextInterval >= maxInterval) ? false : true;
    pTimer->setInterval(interval);
  } else if(refreshTime > pTimer->interval()) {
    pTimer->setInterval(refreshTime);
  }
}

void lmcCore::startChat(QString* lpszUserId) {
  //	return if a chat window is already open for this user
  for(int index = 0; index < chatWindows.count(); index++)
    if(!chatWindows[index]->groupMode && chatWindows[index]->peerIds.contains(*lpszUserId)) {
      showChatWindow(chatWindows[index], true);
      return;
    }

  createChatWindow(lpszUserId);
  showChatWindow(chatWindows.last(), true);
}

void lmcCore::startChatRoom(QString* lpszThreadId) {
  createChatRoomWindow(lpszThreadId);
  showChatRoomWindow(chatRoomWindows.last(), true, false, true);
}

void lmcCore::sendMessage(MessageType type, QString* lpszUserId, XmlMessage* pMessage) {
  if(type == MT_Message || type == MT_Broadcast || type == MT_GroupMessage)
    TerminationDiagnostics::activity("메시지 전송 처리 (내용은 수집하지 않음)");
  else if(type == MT_File || type == MT_Folder)
    TerminationDiagnostics::activity("파일 전송 처리 (파일명·내용은 수집하지 않음)");
  else if(type == MT_RemoteRequest || type == MT_RemoteAccept || type == MT_RemoteClose)
    TerminationDiagnostics::activity("원격 제어 연결 처리");
  QString data;

  switch(type) {
  case MT_Broadcast:
  case MT_UserName:
  case MT_Message:
  case MT_PublicMessage:
  case MT_GroupMessage:
  case MT_Query:
  case MT_Group:
  case MT_ChatState:
  case MT_Version:
  case MT_File:
  case MT_Avatar:
  case MT_Folder:
  case MT_AgentDailyAlert:
  case MT_AgentDailyAck:
  case MT_AdminChallenge:
  case MT_AdminChallengeReply:
  case MT_AdminDiagnostics:
  case MT_AdminDiagnosticsReply:
  case MT_RemoteRequest:
  case MT_RemoteAccept:
  case MT_RemoteReject:
  case MT_RemoteClose:
    pMessaging->sendMessage(type, lpszUserId, pMessage);
    break;
  case MT_Status:
  case MT_Note:
    pMessaging->sendMessage(type, lpszUserId, pMessage);
    processPublicMessage(type, lpszUserId, pMessage);
    routeGroupMessage(type, lpszUserId, pMessage);
    break;
  case MT_Refresh:
    pMessaging->update();
    break;
  default:
    break;
  }
}

void lmcCore::receiveMessage(MessageType type, QString* lpszUserId, XmlMessage* pMessage) {
  processMessage(type, lpszUserId, pMessage);
}

bool lmcCore::receiveAppMessage(const QString& szMessage) {
  bool doNotExit = true;

  if(szMessage.isEmpty()) {
    pMainWindow->restore();
    return doNotExit;
  }

  QStringList messageList = szMessage.split("\n", Qt::SkipEmptyParts);
  //	remove duplicates
  messageList = QSet<QString>(messageList.begin(), messageList.end()).values();

  if(messageList.contains("/new", Qt::CaseInsensitive)) {
    if(messageList.contains("/loopback", Qt::CaseInsensitive))
      pMessaging->setLoopback(true);
  }
  if(messageList.contains("/nohistory", Qt::CaseInsensitive)) {
    QFile::remove(History::historyFile());
    if(pHistoryWindow)
      pHistoryWindow->updateList();
  }
  if(messageList.contains("/nofilehistory", Qt::CaseInsensitive)) {
    QFile::remove(StdLocation::transferHistory());
    if(pTransferWindow)
      pTransferWindow->updateList();
  }
  if(messageList.contains("/noconfig", Qt::CaseInsensitive)) {
    QFile::remove(StdLocation::avatarFile());
    QFile::remove(pSettings->fileName());
    pSettings->sync();
    settingsChanged();
  }
  if(messageList.contains("/sync", Qt::CaseInsensitive)) {
    bool autoStart = pSettings->value(IDS_AUTOSTART, IDS_AUTOSTART_VAL).toBool();
    lmcSettings::setAutoStart(autoStart);
  }
  if(messageList.contains("/agents-allow-all", Qt::CaseInsensitive)) {
    AiAgentBlocker::instance()->setAllAllowed(true);
  }
  for(const QString& arg : messageList) {
    const QString prefix = QStringLiteral("/agent-policy=");
    if(!arg.startsWith(prefix, Qt::CaseInsensitive))
      continue;
    const QStringList parts = arg.mid(prefix.size()).split(QLatin1Char('='));
    if(parts.size() == 2 && (parts[1] == "allow" || parts[1] == "block"))
      { AiAgentBlocker::instance()->setAgentAllowed(parts[0], parts[1] == "allow"); if(parts[1]=="block")AiAgentBlocker::instance()->setEnforcementEnabled(true); }
  }
  if(messageList.contains("/agent-status", Qt::CaseInsensitive)) {
    QStringList status;
    status << AiAgentBlocker::enforcementStatus(AiAgentBlocker::instance()->managementSnapshot());
    status << tr("일일 검사: 매일 오전 9시 (한국시간), 발견 알림은 212번으로 전송");
    const auto policy = AiAgentBlocker::instance()->policy();
    for(auto it = policy.constBegin(); it != policy.constEnd(); ++it)
      status << it.key() + "=" + (it.value() ? "allow" : "block");
    QMessageBox::information(pMainWindow, tr("Local AI Agent Policy"), status.join("\n"));
  }
  if(messageList.contains("/unsync", Qt::CaseInsensitive)) {
    AiAgentBlocker::instance()->setAllAllowed(true);
    AiAgentBlocker::instance()->stop();
    if(m_agentDaily)m_agentDaily->stop();
    lmcSettings::setAutoStart(false);
  }
  if(messageList.contains("/term", Qt::CaseInsensitive)) {
    doNotExit = false;
    exitApp();
  }
  if(messageList.contains("/quit", Qt::CaseInsensitive)) {
    doNotExit = false;
  }

  return doNotExit;
}

void lmcCore::connectionStateChanged(void) {
  bool connected = pMessaging->isConnected();
  if(!connected) m_rosterRecovery.interrupt();
  if (!connected) {
    pendingRemoteRequests.clear();
    if (m_remoteConsent) m_remoteConsent->reject();
  }
  AdminAudit::record("network", "state", connected ? "Connected" : "Disconnected");

  pMainWindow->connectionStateChanged(connected);
  if(pPublicChatWindow)
    pPublicChatWindow->connectionStateChanged(connected);
  for(int index = 0; index < chatWindows.count(); index++)
    chatWindows[index]->connectionStateChanged(connected);
  for(int index = 0; index < chatRoomWindows.count(); index++)
    chatRoomWindows[index]->connectionStateChanged(connected);
  if(pBroadcastWindow)
    pBroadcastWindow->connectionStateChanged(connected);

}

void lmcCore::showTransfers(void) {
  createTransferWindow();
  showTransferWindow(true);
}

void lmcCore::showHistory(void) {
  if(!pHistoryWindow) {
    pHistoryWindow = new lmcHistoryWindow();
    pHistoryWindow->init();
    lmcTrace::write("History window created");
  } else {
    lmcTrace::write("History window reshown");
  }

  //	if window is minimized it, restore it to previous state
  if(pHistoryWindow->windowState().testFlag(Qt::WindowMinimized))
    pHistoryWindow->setWindowState(pHistoryWindow->windowState() & ~Qt::WindowMinimized);
  pHistoryWindow->setWindowState(pHistoryWindow->windowState() | Qt::WindowActive);
  pHistoryWindow->raise(); // make window the top most window of the application
  pHistoryWindow->show();
  pHistoryWindow->activateWindow(); // bring window to foreground
}

void lmcCore::showSettings(void) {
  if(!pSettingsDialog) {
    pSettingsDialog = new lmcSettingsDialog(pMainWindow);
    connect(pSettingsDialog, &lmcSettingsDialog::historyCleared, this, &lmcCore::historyCleared);
    connect(pSettingsDialog, &lmcSettingsDialog::fileHistoryCleared, this, &lmcCore::fileHistoryCleared);
    pSettingsDialog->init();
  }

  if(pSettingsDialog->exec())
    settingsChanged();
}

void lmcCore::showHelp(QRect* pRect) {
  if(!pHelpWindow) {
    pHelpWindow = new lmcHelpWindow(pRect);
    pHelpWindow->init();
  }

  //	if window is minimized it, restore it to previous state
  if(pHelpWindow->windowState().testFlag(Qt::WindowMinimized))
    pHelpWindow->setWindowState(pHelpWindow->windowState() & ~Qt::WindowMinimized);
  pHelpWindow->setWindowState(pHelpWindow->windowState() | Qt::WindowActive);
  pHelpWindow->raise(); // make window the top most window of the application
  pHelpWindow->show();
  pHelpWindow->activateWindow(); // bring window to foreground
}

void lmcCore::showUpdate(QRect* pRect) {
  if(!pUpdateWindow) {
    pUpdateWindow = new lmcUpdateWindow(pRect);
    connect(pUpdateWindow, &lmcUpdateWindow::messageSent, this, &lmcCore::sendMessage);
    pUpdateWindow->init();
  } else {
    pUpdateWindow->init();
  }

  //	if window is minimized it, restore it to previous state
  if(pUpdateWindow->windowState().testFlag(Qt::WindowMinimized))
    pUpdateWindow->setWindowState(pUpdateWindow->windowState() & ~Qt::WindowMinimized);
  pUpdateWindow->setWindowState(pUpdateWindow->windowState() | Qt::WindowActive);
  pUpdateWindow->raise(); // make window the top most window of the application
  pUpdateWindow->show();
  pUpdateWindow->activateWindow(); // bring window to foreground
}

void lmcCore::showAbout(void) {
  if(!pAboutDialog) {
    pAboutDialog = new lmcAboutDialog(pMainWindow);
    pAboutDialog->init();
  }

  pAboutDialog->exec();
}

void lmcCore::showBroadcast(void) {
  if(!pBroadcastWindow) {
    pBroadcastWindow = new lmcBroadcastWindow();
    connect(pBroadcastWindow, &lmcBroadcastWindow::messageSent, this, &lmcCore::sendMessage);
    pBroadcastWindow->init(pMessaging->isConnected());
  }

  if(pBroadcastWindow->isHidden()) {
    QList<QTreeWidgetItem*> contactsList = pMainWindow->getContactsList();
    pBroadcastWindow->show(&contactsList);
  } else {
    pBroadcastWindow->show();
  }
}

void lmcCore::showPublicChat() {
  //	Show public chat window
  showPublicChatWindow(true);
}

void lmcCore::historyCleared(void) {
  if(pHistoryWindow)
    pHistoryWindow->updateList();
}

void lmcCore::fileHistoryCleared(void) {
  if(pTransferWindow)
    pTransferWindow->updateList();
}

void lmcCore::showTrayMessage(TrayMessageType type, QString szMessage, QString szTitle, TrayMessageIcon icon) {
  pMainWindow->showTrayMessage(type, szMessage, szTitle, icon);
}

void lmcCore::rebuildRoster() {
  pMessaging->repairGroups();
  pMessaging->saveGroups();
  pMainWindow->rebuildContacts(pMessaging->groupList,pMessaging->visibleContacts());
  pMessaging->update();
}

void lmcCore::showAllContacts() {
  auto* dialog=new QDialog(pMainWindow);
  dialog->setAttribute(Qt::WA_DeleteOnClose);
  dialog->setWindowTitle(tr("전체 사용자 보기 · 목록 점검"));
  dialog->resize(460,520);
  auto* layout=new QVBoxLayout(dialog);
  auto* summary=new QLabel(dialog);
  summary->setWordWrap(true);
  layout->addWidget(summary);
  auto* search=new QLineEdit(dialog);
  search->setPlaceholderText(tr("이름 또는 IP 검색"));
  layout->addWidget(search);
  auto* list=new QListWidget(dialog);
  layout->addWidget(list);
  auto* repair=new QPushButton(tr("목록 복구 및 다시 검색"),dialog);
  layout->addWidget(repair);
  const auto refresh=[this,summary,list,search] {
    const auto contacts=pMessaging->visibleContacts();
    const auto stats=pMainWindow->rosterDiagnostics(contacts);
    summary->setText(tr("발견 %1명 · 그룹 배치 %2명 · 펼친 목록 %3명\n%4")
        .arg(contacts.size()).arg(stats.value("그룹 배치 인원").toInt())
        .arg(stats.value("현재 펼친 목록 인원").toInt()).arg(stats.value("목록 점검").toString()));
    const auto selected=list->currentItem()?list->currentItem()->data(Qt::UserRole).toString():QString();
    const int scroll=list->verticalScrollBar()->value();
    list->clear();
    for(const auto& user:contacts) {
      const auto text=user.name+"    "+user.address;
      if(!text.contains(search->text(),Qt::CaseInsensitive)) continue;
      auto* row=new QListWidgetItem(text,list);
      row->setData(Qt::UserRole,user.id);
      if(user.id==selected) list->setCurrentItem(row);
    }
    list->verticalScrollBar()->setValue(scroll);
  };
  connect(list,&QListWidget::itemActivated,dialog,[this](QListWidgetItem* row) {
    QString id=row->data(Qt::UserRole).toString();
    if(pMessaging->getUser(&id)) emit pMainWindow->chatStarting(&id);
  });
  connect(repair,&QPushButton::clicked,dialog,[this,refresh]{ emit pMainWindow->recoverContacts(); refresh(); });
  connect(search,&QLineEdit::textChanged,dialog,refresh);
  auto* timer=new QTimer(dialog);
  connect(timer,&QTimer::timeout,dialog,refresh);
  timer->start(2000);
  refresh();
  dialog->show();
}

void lmcCore::updateGroup(GroupOp op, QVariant value1, QVariant value2) {
  pMessaging->updateGroup(op, value1, value2);
}

void lmcCore::addContacts(QStringList* pExcludList) {
  lmcChatRoomWindow* chatRoomWindow = static_cast<lmcChatRoomWindow*>(sender());
  QStringList selectedContacts = showSelectContacts(chatRoomWindow, UC_GroupMessage, pExcludList);
  chatRoomWindow->selectContacts(&selectedContacts);
}

void lmcCore::chatWindow_closed(QString* lpszUserId) {
  for(int index = 0; index < chatWindows.count(); index++) {
    if(chatWindows[index]->peerIds.contains(*lpszUserId)) {
      chatWindows.removeAt(index);
      break;
    }
  }
}

void lmcCore::chatRoomWindow_closed(QString* lpszThreadId) {
  for(int index = 0; index < chatRoomWindows.count(); index++) {
    if(chatRoomWindows[index]->threadId.compare(*lpszThreadId) == 0) {
      chatRoomWindows.removeAt(index);
      break;
    }
  }
}

void lmcCore::processMessage(MessageType type, QString* lpszUserId, XmlMessage* pMessage) {
  switch(type) {
  case MT_Announce:
    pMainWindow->addUser(pMessaging->getUser(lpszUserId));
    if(AdminViewSession::isDesignatedPc()) {
      m_peerHistory.load(StdLocation::logDir()+"/management-peers.json");
      if(auto* user=pMessaging->getUser(lpszUserId)) m_peerHistory.remember(*user);
    }
    processPublicMessage(type, lpszUserId, pMessage);
    break;
  case MT_Depart:
    if(AdminViewSession::isDesignatedPc() && !m_peerHistory.rows().isEmpty()) m_peerHistory.save();
    pMainWindow->removeUser(lpszUserId);
    processPublicMessage(type, lpszUserId, pMessage);
    routeMessage(type, lpszUserId, pMessage);
    routeGroupMessage(type, lpszUserId, pMessage);
    break;
  case MT_Status:
  case MT_UserName:
  case MT_Note:
    pMainWindow->updateUser(pMessaging->getUser(lpszUserId));
    processPublicMessage(type, lpszUserId, pMessage);
    routeMessage(type, lpszUserId, pMessage);
    routeGroupMessage(type, lpszUserId, pMessage);
    break;
  case MT_Avatar:
    pMainWindow->receiveMessage(type, lpszUserId, pMessage);
    processPublicMessage(type, lpszUserId, pMessage);
    routeMessage(type, lpszUserId, pMessage);
    routeGroupMessage(type, lpszUserId, pMessage);
    break;
  case MT_Message:
    routeMessage(type, lpszUserId, pMessage);
    break;
  case MT_GroupMessage:
    routeGroupMessage(type, lpszUserId, pMessage);
    break;
  case MT_PublicMessage:
    processPublicMessage(type, lpszUserId, pMessage);
    break;
  case MT_Broadcast:
    routeMessage(type, lpszUserId, pMessage);
    break;
  case MT_Failed:
    routeMessage(type, lpszUserId, pMessage);
    break;
  case MT_Error:
    break;
  case MT_Query:
    showUserInfo(pMessage);
    break;
  case MT_ChatState:
    routeMessage(type, lpszUserId, pMessage);
    break;
  case MT_File:
  case MT_Folder:
    processFile(type, lpszUserId, pMessage);
    break;
  case MT_Version:
  case MT_WebFailed:
    pUpdateWindow->receiveMessage(type, lpszUserId, pMessage);
    break;
  case MT_AgentDailyAlert:
  case MT_AgentDailyAck:
    processAgentDailyMessage(type,lpszUserId,pMessage);
    break;
  case MT_AdminChallenge:
  case MT_AdminChallengeReply:
  case MT_AdminDiagnostics:
  case MT_AdminDiagnosticsReply:
    if(lpszUserId && pMessage){QString peer=*lpszUserId;XmlMessage message=pMessage->clone();QTimer::singleShot(0,this,[this,type,peer,message]() mutable {processAdminMessage(type,&peer,&message);});}
    break;
  case MT_RemoteRequest:
  case MT_RemoteAccept:
  case MT_RemoteReject:
  case MT_RemoteClose:
    if(lpszUserId && pMessage){QString peer=*lpszUserId;XmlMessage message=pMessage->clone();QTimer::singleShot(0,this,[this,type,peer,message]() mutable {processRemoteMessage(type,&peer,&message);});}
    break;
  case MT_UtilityPolicy:
    lmcTrace::write("Ignored remote utility policy: local settings only");
    break;
  default:
    break;
  }
}

void lmcCore::processFile(MessageType type, QString* lpszUserId, XmlMessage* pMessage) {
  int fileOp = Helper::indexOf(FileOpNames, FO_Max, pMessage->data(XN_FILEOP));
  int fileMode = Helper::indexOf(FileModeNames, FM_Max, pMessage->data(XN_MODE));
  switch(fileOp) {
  case FO_Accept:
    initFileTransfer(type, (FileMode)fileMode, lpszUserId, pMessage);
    showTransferWindow();
    break;
  default:
    break;
  }
  if(fileOp != FO_Request && pTransferWindow)
    pTransferWindow->receiveMessage(type, lpszUserId, pMessage);

  routeMessage(type, lpszUserId, pMessage);
}

void lmcCore::routeMessage(MessageType type, QString* lpszUserId, XmlMessage* pMessage) {
  bool windowExists = false;
  bool needsNotice = (type == MT_Message || type == MT_Broadcast || type == MT_Failed || (type == MT_File && pMessage->data(XN_FILEOP) == FileOpNames[FO_Request]) || (type == MT_Folder && pMessage->data(XN_FILEOP) == FileOpNames[FO_Request]) || type == MT_GroupMessage);

  //	If no specific user is specified, send this message to all windows
  if(!lpszUserId) {
    for(int index = 0; index < chatWindows.count(); index++) {
      chatWindows[index]->receiveMessage(type, lpszUserId, pMessage);
    }
  } else {
    QString threadId = pMessage ? pMessage->data(XN_THREAD) : QString();

    switch(type) {
    case MT_Avatar:
    case MT_Status:
    case MT_UserName:
      for(int index = 0; index < chatWindows.count(); index++)
        if(chatWindows[index]->peerIds.contains(*lpszUserId) || chatWindows[index]->localId.compare(*lpszUserId) == 0)
          chatWindows[index]->receiveMessage(type, lpszUserId, pMessage);
      break;
    default:
      for(int index = 0; index < chatWindows.count(); index++) {
        if(chatWindows[index]->peerIds.contains(*lpszUserId) && chatWindows[index]->threadId == threadId) {
          chatWindows[index]->receiveMessage(type, lpszUserId, pMessage);
          if(needsNotice)
            showChatWindow(chatWindows[index], messageTop, needsNotice);
          windowExists = true;
          break;
        }
      }
      break;
    }
  }

  //	create a new window if no chat window with this user exists and the
  //	incoming message is of type that needs notice
  if(!windowExists && needsNotice) {
    createChatWindow(lpszUserId);
    chatWindows.last()->receiveMessage(type, lpszUserId, pMessage);
    if(needsNotice)
      showChatWindow(chatWindows.last(), messageTop, needsNotice);
  }
}

void lmcCore::routeGroupMessage(MessageType type, QString* lpszUserId, XmlMessage* pMessage) {
  if(!lpszUserId) {
    for(int index = 0; index < chatRoomWindows.count(); index++) {
      if(type == MT_Status || type == MT_Note)
        chatRoomWindows[index]->updateUser(pMessaging->localUser);
      chatRoomWindows[index]->receiveMessage(type, lpszUserId, pMessage);
    }
  } else {
    QString threadId;
    int op;
    bool windowExists = false;

    switch(type) {
    case MT_Depart:
      // If pMessage is NULL, the user is actually offline. Remove user
      // from all chat rooms.
      if(!pMessage) {
        for(int index = 0; index < chatRoomWindows.count(); index++)
          if(chatRoomWindows[index]->peerIds.contains(*lpszUserId))
            chatRoomWindows[index]->removeUser(lpszUserId);
      }
      break;
    case MT_Status:
    case MT_UserName:
    case MT_Note:
      for(int index = 0; index < chatRoomWindows.count(); index++)
        if(chatRoomWindows[index]->peerIds.contains(*lpszUserId)) {
          chatRoomWindows[index]->updateUser(pMessaging->getUser(lpszUserId));
          chatRoomWindows[index]->receiveMessage(type, lpszUserId, pMessage);
        }
      break;
    case MT_Avatar:
      for(int index = 0; index < chatRoomWindows.count(); index++)
        if(chatRoomWindows[index]->peerIds.contains(*lpszUserId))
          chatRoomWindows[index]->receiveMessage(type, lpszUserId, pMessage);
      break;
    default:
      threadId = pMessage->data(XN_THREAD);
      op = Helper::indexOf(GroupMsgOpNames, GMO_Max, pMessage->data(XN_GROUPMSGOP));

      if(op == GMO_Request) {
        //	Check if a chat room with the thread id already exists
        for(int index = 0; index < chatRoomWindows.count(); index++) {
          if(chatRoomWindows[index]->threadId.compare(threadId) == 0) {
            chatRoomWindows[index]->addUser(pMessaging->localUser);
            windowExists = true;
            break;
          }
        }
        if(!windowExists) {
          createChatRoomWindow(&threadId);
          showChatRoomWindow(chatRoomWindows.last(), messageTop, true);
        }
      }
      for(int index = 0; index < chatRoomWindows.count(); index++) {
        if(chatRoomWindows[index]->threadId.compare(threadId) == 0) {
          switch(op) {
          case GMO_Request:
          case GMO_Join:
            chatRoomWindows[index]->addUser(pMessaging->getUser(lpszUserId));
            break;
          case GMO_Message:
            chatRoomWindows[index]->receiveMessage(type, lpszUserId, pMessage);
            showChatRoomWindow(chatRoomWindows[index], messageTop, true);
            break;
          case GMO_Leave:
            chatRoomWindows[index]->removeUser(lpszUserId);
            break;
          default:
            break;
          }
          break;
        }
      }
      break;
    }
  }
}

void lmcCore::processPublicMessage(MessageType type, QString* lpszUserId, XmlMessage* pMessage) {
  if(!pPublicChatWindow)
    return;

  switch(type) {
  case MT_Announce:
    pPublicChatWindow->addUser(pMessaging->getUser(lpszUserId));
    break;
  case MT_Depart:
    pPublicChatWindow->removeUser(lpszUserId);
    break;
  case MT_Status:
  case MT_UserName:
  case MT_Note:
    // lpszUserId can be NULL if sent by local user
    if(lpszUserId)
      pPublicChatWindow->updateUser(pMessaging->getUser(lpszUserId));
    else
      pPublicChatWindow->updateUser(pMessaging->localUser);
    break;
  case MT_PublicMessage:
    pPublicChatWindow->receiveMessage(type, lpszUserId, pMessage);
    showPublicChatWindow((pubMessagePop && messageTop), true, pubMessagePop);
    break;
  case MT_Avatar:
    pPublicChatWindow->receiveMessage(type, lpszUserId, pMessage);
    break;
  default:
    break;
  }
}

void lmcCore::createTransferWindow(void) {
  if(!pTransferWindow) {
    pTransferWindow = new lmcTransferWindow();
    connect(pTransferWindow, &lmcTransferWindow::messageSent, this, &lmcCore::sendMessage);
    connect(pTransferWindow, &lmcTransferWindow::showTrayMessage, this, &lmcCore::showTrayMessage);
    pTransferWindow->init();
  }
}

void lmcCore::showTransferWindow(bool show) {
  bool autoShow = pSettings->value(IDS_AUTOSHOWFILE, IDS_AUTOSHOWFILE_VAL).toBool();
  bool bringToForeground = pSettings->value(IDS_FILETOP, IDS_FILETOP_VAL).toBool();

  if((autoShow && bringToForeground) || show) {
    //	if window is minimized it, restore it to previous state
    if(pTransferWindow->windowState().testFlag(Qt::WindowMinimized))
      pTransferWindow->setWindowState(pTransferWindow->windowState() & ~Qt::WindowMinimized);
    pTransferWindow->setWindowState(pTransferWindow->windowState() | Qt::WindowActive);
    pTransferWindow->raise(); // make main window the top most window of the application
    pTransferWindow->show();
    pTransferWindow->activateWindow(); // bring window to foreground
  } else if(autoShow && !bringToForeground) {
    if(pTransferWindow->isHidden())
      pTransferWindow->setWindowState(pTransferWindow->windowState() | Qt::WindowMinimized);
    pTransferWindow->setWindowState(pTransferWindow->windowState() | Qt::WindowActive);
    pTransferWindow->show();
    qApp->alert(pTransferWindow);
  }
}

void lmcCore::initFileTransfer(MessageType type, FileMode mode, QString* lpszUserId, XmlMessage* pMessage) {
  createTransferWindow();

  User* pUser = pMessaging->getUser(lpszUserId);
  pTransferWindow->createTransfer(type, mode, lpszUserId, &pUser->name, pMessage);
}

void lmcCore::showUserInfo(XmlMessage* pMessage) {
  if(!pUserInfoWindow) {
    pUserInfoWindow = new lmcUserInfoWindow();
    pUserInfoWindow->init();
  }

  connect(pUserInfoWindow, &lmcUserInfoWindow::installedProgramsRequested, this, &lmcCore::requestInstalledPrograms, Qt::UniqueConnection);
  connect(pUserInfoWindow, &lmcUserInfoWindow::adminDiagnosticsRequested,
          this, &lmcCore::requestAdminDiagnostics, Qt::UniqueConnection);
  connect(pUserInfoWindow, &lmcUserInfoWindow::agentManagementRequested,
          this, &lmcCore::requestAgentManagement, Qt::UniqueConnection);
  connect(pUserInfoWindow, &lmcUserInfoWindow::remoteDesktopRequested,
          this, &lmcCore::startRemoteDesktop, Qt::UniqueConnection);

  const QString localId = pMessaging->localUser ? pMessaging->localUser->id : QString();
  pUserInfoWindow->setInfo(pMessage, localId);

  //	if window is minimized it, restore it to previous state
  if(pUserInfoWindow->windowState().testFlag(Qt::WindowMinimized))
    pUserInfoWindow->setWindowState(pUserInfoWindow->windowState() & ~Qt::WindowMinimized);
  pUserInfoWindow->setWindowState(pUserInfoWindow->windowState() | Qt::WindowActive);
  pUserInfoWindow->raise(); // make window the top most window of the application
  pUserInfoWindow->show();
  pUserInfoWindow->activateWindow(); // bring window to foreground
}

void lmcCore::createChatWindow(QString* lpszUserId) {
  //	create new chat window for this user
  lmcChatWindow* pChatWindow = new lmcChatWindow();
  chatWindows.append(pChatWindow);
  User* pLocalUser = pMessaging->localUser;
  User* pRemoteUser = pMessaging->getUser(lpszUserId);
  connect(pChatWindow, &lmcChatWindow::messageSent, this, &lmcCore::sendMessage);
  connect(pChatWindow, &lmcChatWindow::showHistory, this, &lmcCore::showHistory);
  connect(pChatWindow, &lmcChatWindow::showTransfers, this, &lmcCore::showTransfers);
  connect(pChatWindow, &lmcChatWindow::remoteStarting, this, &lmcCore::startRemoteDesktop);
  connect(pChatWindow, &lmcChatWindow::protocolModeChanged, this, &lmcCore::settingsChanged);
  connect(pChatWindow, &lmcChatWindow::closed, this, &lmcCore::chatWindow_closed);
  pChatWindow->init(pLocalUser, pRemoteUser, pMessaging->isConnected());
}

void lmcCore::showChatWindow(lmcChatWindow* chatWindow, bool show, bool alert) {
  if(show) {
    if(chatWindow->windowState().testFlag(Qt::WindowMinimized))
      chatWindow->setWindowState(chatWindow->windowState() & ~Qt::WindowMinimized);
    chatWindow->show();
    chatWindow->activateWindow();
  } else {
    if(chatWindow->isHidden())
      chatWindow->setWindowState(chatWindow->windowState() | Qt::WindowMinimized);
    chatWindow->show();
    if(alert)
      qApp->alert(chatWindow);
  }
}

void lmcCore::createChatRoomWindow(QString* lpszThreadId) {
  //	create a new chat room with the specified thread id
  lmcChatRoomWindow* pChatRoomWindow = new lmcChatRoomWindow();
  chatRoomWindows.append(pChatRoomWindow);
  User* pLocalUser = pMessaging->localUser;
  connect(pChatRoomWindow, &lmcChatRoomWindow::messageSent, this, &lmcCore::sendMessage);
  connect(pChatRoomWindow, &lmcChatRoomWindow::contactsAdding, this, &lmcCore::addContacts);
  connect(pChatRoomWindow, &lmcChatRoomWindow::chatStarting, this, &lmcCore::startChat);
  connect(pChatRoomWindow, &lmcChatRoomWindow::closed, this, &lmcCore::chatRoomWindow_closed);
  pChatRoomWindow->init(pLocalUser, pMessaging->isConnected(), *lpszThreadId);
}

void lmcCore::showChatRoomWindow(lmcChatRoomWindow* chatRoomWindow, bool show, bool alert, bool add) {
  // if show or add is specified, bring to top
  if(show || add) {
    if(chatRoomWindow->windowState().testFlag(Qt::WindowMinimized))
      chatRoomWindow->setWindowState(chatRoomWindow->windowState() & ~Qt::WindowMinimized);
    chatRoomWindow->show();
    chatRoomWindow->activateWindow();
  } else {
    if(chatRoomWindow->isHidden())
      chatRoomWindow->setWindowState(chatRoomWindow->windowState() | Qt::WindowMinimized);
    chatRoomWindow->show();
    if(alert)
      qApp->alert(chatRoomWindow);
  }

  // if add is specified, show Add Contact dialog
  // add should be specified only when the local user is creating a new chat room
  if(add) {
    QStringList excludeList(pMessaging->localUser->id);
    QStringList selectedContacts = showSelectContacts(chatRoomWindow, UC_GroupMessage, &excludeList);

    // if no contacts were selected, close the chat room window
    if(selectedContacts.count() == 0) {
      chatRoomWindows.removeOne(chatRoomWindow);
      chatRoomWindow->close();
    } else
      chatRoomWindow->selectContacts(&selectedContacts);
  }
}

void lmcCore::showPublicChatWindow(bool show, bool alert, bool open) {
  if(show) {
    if(pPublicChatWindow->windowState().testFlag(Qt::WindowMinimized))
      pPublicChatWindow->setWindowState(pPublicChatWindow->windowState() & ~Qt::WindowMinimized);
    pPublicChatWindow->show();
    pPublicChatWindow->activateWindow();
  } else {
    if(open) {
      if(pPublicChatWindow->isHidden())
        pPublicChatWindow->setWindowState(pPublicChatWindow->windowState() | Qt::WindowMinimized);
      pPublicChatWindow->show();
    }
    if(alert)
      qApp->alert(pPublicChatWindow);
  }
}

QStringList lmcCore::showSelectContacts(QWidget* parent, uint caps, QStringList* excludeList) {
  QStringList selectedContacts;
  pUserSelectDialog = new lmcUserSelectDialog(parent);

  QList<QTreeWidgetItem*> contactsList = pMainWindow->getContactsList();
  for(int index = 0; index < contactsList.count(); index++) {
    QTreeWidgetItem* pItem = contactsList.value(index);
    for(int childIndex = 0; childIndex < pItem->childCount(); childIndex++) {
      QTreeWidgetItem* pChildItem = pItem->child(childIndex);
      QString userId = pChildItem->data(0, IdRole).toString();
      User* pUser = pMessaging->getUser(&userId);
      if((pUser->caps & caps) != caps) {
        pItem->removeChild(pChildItem);
        childIndex--;
        continue;
      }
      if(excludeList->contains(userId)) {
        pItem->removeChild(pChildItem);
        childIndex--;
        continue;
      }
    }
  }

  pUserSelectDialog->init(&contactsList);
  if(pUserSelectDialog->exec())
    selectedContacts = pUserSelectDialog->selectedContacts;
  pUserSelectDialog->deleteLater();

  return selectedContacts;
}


void lmcCore::startRemoteDesktop(QString* id) {
  if(!id || id->isEmpty())return;
  const QString target=*id;
  const auto previous = remoteViewerWindows.value(target);
  if(previous && previous->sessionEnded()) previous->close();
  if(auto* viewer = remoteViewerWindows.value(target).data()) {
    if(viewer->isMinimized()) viewer->showNormal();
    viewer->raise();
    viewer->activateWindow();
    return;
  }
  beginAdminAction(target,"remote");
}
void lmcCore::requestAdminDiagnostics(QString* id) {
  if(id && !id->isEmpty()) beginAdminAction(*id, "diagnostics");
}

void lmcCore::onAgentProcessBlocked(const QString& agentKey,
                                    const QString& agentName,
                                    const QString& processName,
                                    qint64 pid) {
  Q_UNUSED(agentKey);
  Q_UNUSED(pid);
  if(!AdminViewSession::isDesignatedPc()) return; // Target endpoint records the result without a local popup.
  showTrayMessage(
      TM_Connection,
      tr("Blocked AI Agent process: %1 (%2)").arg(agentName, processName),
      tr("AI Agent Process Guard"),
      TMI_Warning);
}

void lmcCore::startApprovedRemote(const RemoteConsent& approval, QString peer, const QString& local, const QString& nonce, const QByteArray& adminKey) {
  if(!pRemoteServer){
    pRemoteServer=new RemoteServer(this);
    connect(pRemoteServer,&RemoteServer::clientConnected,this,[this] {
      TerminationDiagnostics::remoteEvent(remoteHostPeer,remoteCheckNonce,"connected");
    });
    connect(pRemoteServer,&RemoteServer::desktopCheck,this,[this](quint64 id,const QString& result) {
      TerminationDiagnostics::remoteEvent(remoteHostPeer,remoteCheckNonce,result,id);
    });
    connect(pRemoteServer,&RemoteServer::inputOutcome,this,[this](const QString& event) {
      TerminationDiagnostics::remoteEvent(remoteHostPeer,remoteCheckNonce,event);
    });
    connect(pRemoteServer,&RemoteServer::serverStopped,this,[this] {
      TerminationDiagnostics::remoteEvent(remoteHostPeer,remoteCheckNonce,"ended");
      remoteCheckNonce.clear();
      remoteHostPeer.clear();
      m_remoteController.clear();
    });
  }
  if(!pRemoteServer->startServer(0)){XmlMessage denied;denied.addData("adminnonce",nonce);sendMessage(MT_RemoteReject,&peer,&denied);return;}
  pRemoteServer->bindApproval(approval);
  remoteHostPeer=peer;
  remoteCheckNonce=nonce;
  const auto fingerprint=pRemoteServer->fingerprint();
  QTimer::singleShot(30000,pRemoteServer,[this,fingerprint]{if(pRemoteServer && pRemoteServer->fingerprint()==fingerprint && !pRemoteServer->isClientConnected())pRemoteServer->stopServer();});
  const QJsonObject endpoint{{"port",int(pRemoteServer->serverPort())},{"token",QString::fromLatin1(pRemoteServer->sessionToken().toBase64())},{"fingerprint",QString::fromLatin1(fingerprint)}};
  XmlMessage accept;accept.addData("remotesecure","4");accept.addData("adminnonce",nonce);
  accept.addData("remotesealed",QString::fromLatin1(AdminAuth::seal(adminKey,AdminAuth::context(peer,local,"remote/reply",nonce),QJsonDocument(endpoint).toJson(QJsonDocument::Compact)).toBase64()));
  sendMessage(MT_RemoteAccept,&peer,&accept);
  AdminAudit::record("remote","authorized","Local user approved remote connection");
}

void lmcCore::processRemoteMessage(MessageType type, QString* lpszUserId, XmlMessage* pMessage) {
  if(!lpszUserId || lpszUserId->isEmpty() || !pMessage || !pMessaging->localUser)
    return;

  const auto nonce = pMessage->data("adminnonce");
  if(!allowedRemotePeer(*lpszUserId)) {
    pendingRemoteRequests.finish(*lpszUserId, nonce);
    AdminAudit::record("remote", "denied", "Remote control blocked: endpoints must be active 192.168.0.0/16 addresses");
    return;
  }
  User* pUser = pMessaging->getUser(lpszUserId);
  QString peerName = pUser ? pUser->name : *lpszUserId;

  switch(type) {
  case MT_RemoteRequest: {
    if (nonce.size() != 48) break;
    auto rejectRequest = [&] {
      XmlMessage denied;
      denied.addData("adminnonce", nonce);
      sendMessage(MT_RemoteReject, lpszUserId, &denied);
    };
    if (!pUser || m_remoteConsent || !remoteHostPeer.isEmpty()) {
      rejectRequest();
      break;
    }
    if(pMessage->data("adminpayload").size()>16000)break;
    QByteArray adminKey;
    if(!m_adminAuth.authorize(*lpszUserId, pMessaging->localUser->id, "remote",
        pMessage->data("adminnonce"), QByteArray::fromHex(pMessage->data("adminproof").toLatin1()),&adminKey) || pMessage->data("admincontroller").size()>32000 ||
        !controllerAuthorized(*lpszUserId,"remote",pMessage->data("adminnonce"),adminKey,QByteArray::fromBase64(pMessage->data("admincontroller").toLatin1()),QByteArray::fromBase64(pMessage->data("adminpayload").toLatin1()))) {
      AdminAudit::record("admin", "denied", "Unauthenticated remote request rejected");
      rejectRequest();
      break;
    }
    const auto payload=QByteArray::fromBase64(pMessage->data("adminpayload").toLatin1());
    const auto local=pMessaging->localUser->id;
    const auto protocol=QJsonDocument::fromJson(AdminAuth::open(adminKey,AdminAuth::context(*lpszUserId,local,"remote/request",nonce),payload)).object();
    if(protocol.value("protocol").toInt()!=4 || !allowedAdminRequester(*lpszUserId)){
      rejectRequest();
      break;
    }
    const QString peer = *lpszUserId;
    TerminationDiagnostics::remoteEvent(peer,nonce,"request");
    auto* prompt = new RemoteConsent(pMessaging->connectedPeerAddress(peer).toString());
    prompt->setAttribute(Qt::WA_DeleteOnClose);
    m_remoteConsent = prompt;
    m_consentPeer = peer;
    connect(prompt, &QDialog::finished, this, [this, prompt, peer, local, nonce, adminKey](int) mutable {
      if (m_remoteConsent != prompt) return;
      m_remoteConsent.clear();
      m_consentPeer.clear();
      if (prompt->approved() && remoteHostPeer.isEmpty() && pMessaging->localUser &&
          pMessaging->localUser->id == local && allowedAdminRequester(peer) &&
          AdminAuth::currentVerifier(adminKey)) {
        TerminationDiagnostics::remoteEvent(peer,nonce,"approved");
        startApprovedRemote(*prompt, peer, local, nonce, adminKey);
      } else {
        const QString reason = prompt->expired() ? "timeout" : prompt->declined() ? "declined" : "cancelled";
        TerminationDiagnostics::remoteEvent(peer,nonce,reason);
        TerminationDiagnostics::activity(prompt->expired() ? "원격제어 승인 시간 초과" : "원격제어 요청 거부 처리");
        AdminAudit::record("remote", "denied", reason);
        if (allowedAdminRequester(peer)) {
          XmlMessage denied;
          denied.addData("adminnonce", nonce);
          denied.addData("remotereason", reason);
          QString recipient = peer;
          sendMessage(MT_RemoteReject, &recipient, &denied);
        }
      }
      adminKey.fill(0);
    });
    TerminationDiagnostics::activity("원격제어 승인 요청 표시");
    prompt->show();
    prompt->raise();
    prompt->activateWindow();
    break;
  }

  case MT_RemoteAccept: {
    auto key = pendingRemoteRequests.take(*lpszUserId, nonce);
    if (key.isEmpty()) break;
    const auto local=pMessaging->localUser->id;
    const auto packet=QByteArray::fromBase64(pMessage->data("remotesealed").toLatin1());
    const auto endpoint=QJsonDocument::fromJson(AdminAuth::open(key,AdminAuth::context(local,*lpszUserId,"remote/reply",nonce),packet)).object();
    key.fill(0);
    const auto fingerprint=endpoint.value("fingerprint").toString().toLatin1();
    const auto token=QByteArray::fromBase64(endpoint.value("token").toString().toLatin1());
    const int port=endpoint.value("port").toInt();
    if(pMessage->data("remotesecure")!="4" || fingerprint.size()!=64 || QByteArray::fromHex(fingerprint).size()!=32 || token.size()!=32 || port<1 || port>65535){adminActionStatus(*lpszUserId,"remote",tr("원격 연결 응답의 인증 검증에 실패했습니다."));break;}
    const auto peerIp=pMessaging->connectedPeerAddress(*lpszUserId).toString();
    if(peerIp.isEmpty() || !allowedRemotePeer(*lpszUserId))break;
    if(remoteViewerWindows.value(*lpszUserId)){remoteViewerWindows.value(*lpszUserId)->activateWindow();break;}
    TerminationDiagnostics::remoteEvent(*lpszUserId,nonce,"approved");
    if(m_management) m_management->scheduleRemoteCheck(*lpszUserId);
    RemoteViewerWindow* viewer = new RemoteViewerWindow(*lpszUserId, peerName);
    viewer->setAttribute(Qt::WA_DeleteOnClose);
    connect(viewer,&RemoteViewerWindow::desktopCheck,this,[this,peer=*lpszUserId,nonce](quint64 id,const QString& result) {
      TerminationDiagnostics::remoteEvent(peer,nonce,result,id);
      if(m_management) m_management->scheduleRemoteCheck(peer);
    });
    connect(viewer, &RemoteViewerWindow::viewerClosed, this, &lmcCore::onViewerClosed);
    connect(viewer,&RemoteViewerWindow::retryRequested,this,[this,viewer](QString peer) {
      if(remoteViewerWindows.value(peer)!=viewer || !viewer->sessionEnded()) return;
      viewer->close();
      QTimer::singleShot(0,this,[this,peer]() mutable { startRemoteDesktop(&peer); });
    });
    remoteViewerWindows.insert(*lpszUserId, viewer);
    QTimer::singleShot(12000,viewer,[this,peer=*lpszUserId,viewer] {
      if(m_management && remoteViewerWindows.value(peer)==viewer)
        m_management->scheduleRemoteCheck(peer);
    });
    viewer->show();
    viewer->connectToHost(peerIp, port, token, fingerprint);
    break;
  }

  case MT_RemoteReject: {
    if (!pendingRemoteRequests.finish(*lpszUserId, nonce)) break;
    TerminationDiagnostics::activity("원격제어 거부 응답 수신");
    const auto reason = pMessage->data("remotereason");
    TerminationDiagnostics::remoteEvent(*lpszUserId,nonce,
        reason=="timeout" || reason=="declined" || reason=="cancelled" ? reason : QString("unavailable"));
    if(m_management) m_management->scheduleRemoteCheck(*lpszUserId);
    adminActionStatus(*lpszUserId, "remote", reason == "timeout" ? tr("대상 PC의 승인 시간이 초과되었습니다.") :
        reason == "declined" ? tr("대상 PC에서 원격제어 요청을 거부했습니다.") : tr("원격 연결 요청이 거절되었습니다."));
    break;
  }

  case MT_RemoteClose: {
    // A viewer close belongs to an established session, never a new pending request.
    if(remoteViewerWindows.contains(*lpszUserId) && remoteViewerWindows.value(*lpszUserId)) {
      remoteViewerWindows.value(*lpszUserId)->close();
    }
    if(pRemoteServer && remoteHostPeer == *lpszUserId) {
      pRemoteServer->stopServer();
    }
    break;
  }

  default:
    break;
  }
}

void lmcCore::onViewerClosed(const QString& targetUserId) {
  QString userId = targetUserId;
  XmlMessage closeMsg;
  sendMessage(MT_RemoteClose, &userId, &closeMsg);
  if(m_management) m_management->scheduleRemoteCheck(userId);
  remoteViewerWindows.remove(targetUserId);
}
