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


#include "messaging.h"
#include "core/stdlocation.h"
#include "rosterfile.h"
#include <QSet>
#include "core/trace.h"
#include "security/aiagentblocker.h"

lmcMessaging::lmcMessaging(QObject* parent)
    : QObject(parent) {
  pNetwork = new lmcNetwork(this);
  connect(pNetwork, &lmcNetwork::broadcastReceived, this, &lmcMessaging::receiveBroadcast);
  connect(pNetwork, &lmcNetwork::messageReceived, this, &lmcMessaging::receiveMessage);
  connect(pNetwork, &lmcNetwork::webMessageReceived, this, &lmcMessaging::receiveWebMessage);
  connect(pNetwork, &lmcNetwork::newConnection, this, &lmcMessaging::newConnection);
  connect(pNetwork, &lmcNetwork::connectionLost, this, &lmcMessaging::connectionLost);
  connect(pNetwork, &lmcNetwork::progressReceived, this, &lmcMessaging::receiveProgress);
  connect(pNetwork, &lmcNetwork::portNotice, this, &lmcMessaging::portNotice);
  connect(pNetwork, &lmcNetwork::connectionStateChanged, this, &lmcMessaging::network_connectionStateChanged);
  localUser = NULL;
  userList.clear();
  groupList.clear();
  userGroupMap.clear();
  receivedList.clear();
  pendingList.clear();
  fileList.clear();
  folderList.clear();
  loopback = false;
}

lmcMessaging::~lmcMessaging(void) {
}

void lmcMessaging::init(XmlMessage* pInitParams) {
  lmcTrace::write("Messaging initialized");

  pNetwork->init(pInitParams);

  QString logonName = Helper::getLogonName();
  QString szAddress = pNetwork->physicalAddress();
  QString userId = createUserId(&szAddress, &logonName);

  pNetwork->setLocalId(&userId);

  pSettings = new lmcSettings();
  QString userStatus = pSettings->value(IDS_STATUS, IDS_STATUS_VAL).toString();
  int sIndex = Helper::statusIndexFromCode(userStatus);
  //	if status not recognized, default to available
  if(sIndex < 0)
    userStatus = statusCode[0];
  QString userName = getUserName();

  int nAvatar = pSettings->value(IDS_AVATAR, IDS_AVATAR_VAL).toInt();
  QString userNote = pSettings->value(IDS_NOTE, IDS_NOTE_VAL).toString();
  uint userCaps = UC_File | UC_GroupMessage | UC_Folder;
  localUser = new User(userId, Helper::getAppVersion(), pNetwork->ipAddress, userName, userStatus,
                       QString(), nAvatar, userNote, StdLocation::avatarFile(),
                       QString::number(userCaps));

  loadGroups();
  rosterFlush.setSingleShot(true);
  connect(&rosterFlush,&QTimer::timeout,this,&lmcMessaging::saveGroups);

  nTimeout = pSettings->value(IDS_TIMEOUT, IDS_TIMEOUT_VAL).toInt() * 1000;
  nMaxRetry = pSettings->value(IDS_MAXRETRIES, IDS_MAXRETRIES_VAL).toInt();

  pTimer = new QTimer(this);
  connect(pTimer, &QTimer::timeout, this, &lmcMessaging::timer_timeout);
  pTimer->start(1000);

  msgId = 1;
}

void lmcMessaging::start(void) {
  lmcTrace::write("Messaging started");
  discoveryClock.start();
  partialDiscovery=PartialDiscovery{};
  nextPartialCheck=2000;
  pNetwork->start();
  bootNetwork=isConnected() && canReceive()?"시작 시 통신 준비 완료":"시작 시 연결 대기 · 자동 재시도 중";

  if(isConnected()) {
    sendBroadcast(MT_Depart, NULL);
    sendBroadcast(MT_Announce, NULL);
  }
  // Retry discovery after multicast/interface readiness.
  QTimer::singleShot(1500, this, [this]() {
    if(isConnected())
      announceAndRequestMissing();
  });
}

void lmcMessaging::announceAndRequestMissing() {
  if(!isConnected()) return;
  sendBroadcast(MT_Announce,nullptr);
  // An established stream ignores duplicate announces. Request the missing
  // user data on that session instead of tearing down other active streams.
  const auto peers=pNetwork->peerIds();
  for(auto id:peers) {
    if(id==localUser->id || !pNetwork->canSendTo(&id)) continue;
    if(auto* user=getUser(&id)) {
      const int status=Helper::statusIndexFromCode(user->status);
      if(status<0 || statusType[status]!=StatusTypeOffline) continue;
    }
    auto address=pNetwork->connectedPeerAddress(id).toString();
    sendUserData(MT_UserData,QO_Get,&id,&address);
  }
}

void lmcMessaging::rediscoverContacts() {
  if(m_searchPending) return;
  m_searchPending=true;
  if(!isConnected()) pNetwork->requestRecovery("목록 복구 · 네트워크 연결 재확인");
  else update();
  for(int delay:{1500,4500}) QTimer::singleShot(delay,this,[this,delay] {
    if(delay==4500) m_searchPending=false;
    if(isConnected() && visibleContacts().isEmpty()) announceAndRequestMissing();
  });
}

void lmcMessaging::update(void) {
  lmcTrace::write("Refreshing contacts list...");
  announceAndRequestMissing();

  for(int index = 0; index < userList.count(); index++)
    sendMessage(MT_Ping, &userList[index].id, NULL);
}

void lmcMessaging::stop(void) {
  discoveryClock.invalidate();
  sendBroadcast(MT_Depart, NULL);
  pNetwork->stop();

  pSettings->setValue(IDS_STATUS, localUser->status);
  pSettings->setValue(IDS_AVATAR, localUser->avatar);

  saveGroups();

  lmcTrace::write("Messaging stopped");
}

bool lmcMessaging::isConnected(void) {
  return pNetwork->isConnected;
}

bool lmcMessaging::canReceive(void) {
  return pNetwork->canReceive;
}

void lmcMessaging::setLoopback(bool on) {
  loopback = on;
}

User* lmcMessaging::getUser(QString* id) {
  for(int index = 0; index < userList.count(); index++)
    if(userList[index].id.compare(*id) == 0)
      return &userList[index];

  return NULL;
}

//	A visible contact alone is not send-ready (first send on a fresh
//	connection can vanish silently); the message plane must be up too.
bool lmcMessaging::isPeerReady(QString* id) {
  if(!getUser(id))
    return false;
  return pNetwork->canSendTo(id);
}

void lmcMessaging::settingsChanged(void) {
  nTimeout = pSettings->value(IDS_TIMEOUT, IDS_TIMEOUT_VAL).toInt() * 1000;
  nMaxRetry = pSettings->value(IDS_MAXRETRIES, IDS_MAXRETRIES_VAL).toInt();
  pNetwork->settingsChanged();

  QString userName = getUserName();
  if(localUser->name.compare(userName) != 0) {
    localUser->name = userName;
    XmlMessage xmlMessage;
    xmlMessage.addData(XN_NAME, userName);
    sendMessage(MT_UserName, NULL, &xmlMessage);
  }
}

void lmcMessaging::updateGroup(GroupOp op, QVariant value1, QVariant value2) {
  switch(op) {
  case GO_New:
    groupList.append(Group(value1.toString(), value2.toString()));
    break;
  case GO_Rename:
    for(int index = 0; index < groupList.count(); index++) {
      if(groupList[index].id.compare(value1.toString()) == 0) {
        groupList[index].name = value2.toString();
        break;
      }
    }
    break;
  case GO_Move:
    for(int index = 0; index < groupList.count(); index++) {
      if(groupList[index].id.compare(value1.toString()) == 0) {
        if(value2.toInt()>=0 && value2.toInt()<groupList.size()) groupList.move(index, value2.toInt());
        break;
      }
    }
    break;
  case GO_Delete:
    if(value1.toString()==GRP_DEFAULT_ID) return;
    updateGroupMap(value1.toString(),GRP_DEFAULT_ID);
    for(int index = 0; index < groupList.count(); index++) {
      if(groupList[index].id.compare(value1.toString()) == 0) {
        groupList.removeAt(index);
        break;
      }
    }
    break;
  default:
    break;
  }

  saveGroups();
}

void lmcMessaging::updateGroupMap(QString oldGroup, QString newGroup) {
  for(auto it=userGroupMap.begin();it!=userGroupMap.end();++it)
    if(it.value()==oldGroup) it.value()=newGroup;
  for(auto& user:userList) if(user.group==oldGroup) user.group=newGroup;
}

//	save groups and group mapping
void lmcMessaging::saveGroups(void) {
  rosterFlush.stop();
  if(forgetOnExit) return;
  const auto path=StdLocation::groupFile();
  QDir().mkpath(QFileInfo(path).absolutePath());
  rosterSave=RosterFile{groupList,userGroupMap,rememberedNames}.save(path);
  if(rosterSave.contains("실패")) emit portNotice(rosterSave,false);

  // make sure the correct version is set in the preferences file
  // so the group settings will not be wrongly migrated next time
  // application starts
  pSettings->setValue(IDS_VERSION, Helper::getAppVersion());
}

int lmcMessaging::userCount(void) {
  return userList.count();
}

void lmcMessaging::network_connectionStateChanged(void) {
  if(isConnected()) {
    if(canReceive() && bootNetwork.startsWith("시작 시 연결 대기")) bootNetwork="시작 시 연결 대기 후 통신 복구 완료";
    localUser->address = pNetwork->ipAddress;
    if(localUser->id.isEmpty()) {
      QString logonName = Helper::getLogonName();
      QString szAddress = pNetwork->physicalAddress();
      QString userId = createUserId(&szAddress, &logonName);
      localUser->id = userId;
      pNetwork->setLocalId(&userId);
    }
  }
  emit connectionStateChanged();
  if(isConnected()) {
    update();
    for(int delay : {1500, 5000}) QTimer::singleShot(delay, this, [this] { if(isConnected()) update(); });
  }
}

void lmcMessaging::timer_timeout(void) {
  //	check if any pending message has timed out
  checkPendingMsg();
  if(discoveryClock.isValid() && discoveryClock.elapsed()>=nextPartialCheck) {
    nextPartialCheck=discoveryClock.elapsed()+1800;
    recoverPartialContacts();
  }
}

void lmcMessaging::recoverPartialContacts() {
  if(!isConnected() || m_searchPending) return;
  QSet<QString> visible;
  for(const auto& user:visibleContacts()) visible.insert(user.id);
  if(visible.isEmpty()) {
    // Empty rosters already have a separate network-readiness and retry policy.
    partialDiscovery.poll(discoveryClock.elapsed(),{},{});
    return;
  }
  // Firewall consent can change without an adapter event. Send only the
  // discovery handshake, without pinging or replacing healthy sessions.
  const auto now=discoveryClock.elapsed();
  const bool refresh=canReceive() && partialDiscovery.refreshDue(now);
  QSet<QString> missing,connected;
  for(auto it=rememberedNames.cbegin();it!=rememberedNames.cend();++it)
    if(it.key()!=localUser->id && !visible.contains(it.key())) missing.insert(it.key());
  for(auto id:pNetwork->peerIds()) {
    if(id==localUser->id || visible.contains(id) || !pNetwork->canSendTo(&id)) continue;
    missing.insert(id);
    connected.insert(id);
  }
  const auto requests=partialDiscovery.poll(now,missing,connected);
  if(refresh) {
    announceAndRequestMissing();
    return;
  }
  for(auto id:requests.direct) {
    if(!pNetwork->canSendTo(&id)) continue;
    auto address=pNetwork->connectedPeerAddress(id).toString();
    sendUserData(MT_UserData,QO_Get,&id,&address);
  }
  if(requests.announce) sendBroadcast(MT_Announce,nullptr);
}

QString lmcMessaging::createUserId(QString* lpszAddress, QString* lpszUserName) {
  QString userId = *lpszAddress;
  if(!userId.isNull()) {
    userId.append(*lpszUserName);
    userId.remove(":");
  }
  return userId;
}

QString lmcMessaging::getUserName(void) {
  QString userName = pSettings->value(IDS_USERNAME, IDS_USERNAME_VAL).toString();
  if(userName.isEmpty())
    userName = Helper::getLogonName();
  return userName;
}

void lmcMessaging::loadGroups(void) {
  RosterFile saved;
  saved.load(StdLocation::groupFile(),rosterLoad);
  groupList=saved.groups;
  userGroupMap=saved.assignments;
  rememberedNames=saved.names;
  repairGroups();
}

void lmcMessaging::forgetRoster() {
  forgetOnExit=true;
  rosterFlush.stop();
  rememberedNames.clear();
  QFile::remove(StdLocation::groupFile());
  QFile::remove(StdLocation::groupFile()+".bak");
}

void lmcMessaging::rememberOnline(const User& user) {
  if(forgetOnExit || user.id.isEmpty() || user.id==localUser->id || user.name.trimmed().isEmpty()) return;
  const int index=Helper::statusIndexFromCode(user.status);
  if(index>=0 && statusType[index]==StatusTypeOffline) return;
  partialDiscovery.found(user.id);
  if(rememberedNames.value(user.id)==user.name) return;
  rememberedNames[user.id]=user.name;
  if(!rosterFlush.isActive()) rosterFlush.start(500);
}

QList<User> lmcMessaging::offlineContacts() const {
  QSet<QString> online;
  for(const auto& user:visibleContacts()) online.insert(user.id);
  QList<User> result;
  for(auto it=rememberedNames.cbegin();it!=rememberedNames.cend();++it) {
    if(online.contains(it.key()) || (localUser && it.key()==localUser->id)) continue;
    result.append(User(it.key(),"","",it.value(),statusCode[ST_COUNT-1],
                       userGroupMap.value(it.key(),GRP_DEFAULT_ID),-1,"","","0"));
  }
  return result;
}

void lmcMessaging::repairGroups() {
  QSet<QString> ids;
  QList<Group> valid;
  for(const auto& group:groupList) {
    if(group.id.trimmed().isEmpty() || group.name.trimmed().isEmpty() || ids.contains(group.id)) {
      ++m_groupRepairs;
      continue;
    }
    ids.insert(group.id);
    valid.append(group);
  }
  if(!ids.contains(GRP_DEFAULT_ID)) {
    valid.append(Group(GRP_DEFAULT_ID,GRP_DEFAULT));
    ids.insert(GRP_DEFAULT_ID);
    if(!groupList.isEmpty() || !userGroupMap.isEmpty()) ++m_groupRepairs;
  }
  groupList=valid;
  for(auto it=userGroupMap.begin();it!=userGroupMap.end();++it) {
    if(ids.contains(it.value())) continue;
    it.value()=GRP_DEFAULT_ID;
    ++m_groupRepairs;
  }
  for(auto& user:userList) {
    user.group=userGroupMap.value(user.id,ids.contains(user.group)?user.group:QString(GRP_DEFAULT_ID));
    userGroupMap[user.id]=user.group;
  }
}

QList<User> lmcMessaging::visibleContacts() const {
  QList<User> contacts;
  for(const auto& user:userList) {
    const int index=Helper::statusIndexFromCode(user.status);
    if(index<0 || statusType[index]!=StatusTypeOffline) contacts.append(user);
  }
  return contacts;
}

void lmcMessaging::getUserInfo(XmlMessage* pMessage) {
  QString firstName = pSettings->value(IDS_USERFIRSTNAME, IDS_USERFIRSTNAME_VAL).toString();
  QString lastName = pSettings->value(IDS_USERLASTNAME, IDS_USERLASTNAME_VAL).toString();
  QString about = pSettings->value(IDS_USERABOUT, IDS_USERABOUT_VAL).toString();
  firstName = firstName.isEmpty() ? "N/A" : firstName;
  lastName = lastName.isEmpty() ? "N/A" : lastName;
  about = about.isEmpty() ? "N/A" : about;

  QString macAddress = pNetwork ? pNetwork->physicalAddress() : QString();
  if(macAddress.isEmpty())
    macAddress = Helper::getMacAddress();

  localUser->version = Helper::getAppVersion();
  pMessage->addData(XN_USERID, localUser->id);
  pMessage->addData(XN_NAME, localUser->name);
  pMessage->addData(XN_ADDRESS, localUser->address);
  pMessage->addData(XN_MACADDRESS, macAddress);
  pMessage->addData(XN_VERSION, localUser->version);
  pMessage->addData(XN_STATUS, localUser->status);
  pMessage->addData(XN_NOTE, localUser->note);
  pMessage->addData(XN_LOGON, Helper::getLogonName());
  pMessage->addData(XN_HOST, Helper::getHostName());
  pMessage->addData(XN_OS, Helper::getOSName());
  pMessage->addData(XN_CPU, Helper::getCpuInfo());
  pMessage->addData(XN_MEMORY, Helper::getMemoryInfo());
  pMessage->addData(XN_GPU, Helper::getGpuInfo());
  pMessage->addData(XN_FIRSTNAME, firstName);
  pMessage->addData(XN_LASTNAME, lastName);
  pMessage->addData(XN_ABOUT, about);
}

bool lmcMessaging::addUser(QString szUserId, QString szVersion, QString szAddress, QString szName, QString szStatus,
                           QString szAvatar, QString szNote, QString szCaps) {
  if(getUser(&szUserId)) {
    if(!szStatus.isEmpty() && Helper::statusIndexFromCode(szStatus)>=0)
      updateUser(MT_Status,szUserId,szStatus);
    return false;
  }

  lmcTrace::write("Adding new user: " + szUserId + ", " + szVersion + ", " + szAddress);

  if(!userGroupMap.contains(szUserId) || !groupList.contains(Group(userGroupMap.value(szUserId))))
    userGroupMap.insert(szUserId, GRP_DEFAULT_ID);

  int nAvatar = szAvatar.isNull() ? -1 : szAvatar.toInt();

  userList.append(User(szUserId, szVersion, szAddress, szName, szStatus, userGroupMap[szUserId],
                       nAvatar, szNote, QString(), szCaps));
  rememberOnline(userList.last());
  if(!szStatus.isNull()) {
    XmlMessage xmlMessage;
    xmlMessage.addHeader(XN_FROM, szUserId);
    xmlMessage.addData(XN_STATUS, szStatus);
    //	send a status message to app layer, this is different from announce message
    emit messageReceived(MT_Status, &szUserId, &xmlMessage);
    int statusIndex = Helper::statusIndexFromCode(szStatus);
    if(statusIndex>=0 && statusType[statusIndex] == StatusTypeOffline) // offline status
      return false;                                  //	no need to send a new user message to app layer
  }

  emit messageReceived(MT_Announce, &szUserId, NULL);
  return true;
}

void lmcMessaging::updateUser(MessageType type, QString szUserId, QString szUserData) {
  User* pUser = getUser(&szUserId);
  if(!pUser)
    return;

  XmlMessage updateMsg;
  switch(type) {
  case MT_Status:
    if(pUser->status.compare(szUserData) != 0) {
      QString oldStatus = pUser->status;
      pUser->status = szUserData;
      rememberOnline(*pUser);

      int statusIndex = Helper::statusIndexFromCode(oldStatus);
      if(statusIndex>=0 && statusType[statusIndex] == StatusTypeOffline) // old status is offline
        emit messageReceived(MT_Announce, &szUserId, NULL);

      updateMsg.addData(XN_STATUS, pUser->status);
      emit messageReceived(MT_Status, &szUserId, &updateMsg);

      statusIndex = Helper::statusIndexFromCode(pUser->status);
      if(statusIndex>=0 && statusType[statusIndex] == StatusTypeOffline) { // new status is offline
        // Send a dummy xml message. A non null xml message implies that the
        // user is only in offline status, and not actually offline.
        XmlMessage xmlMessage;
        emit messageReceived(MT_Depart, &szUserId, &xmlMessage);
      }
    }
    break;
  case MT_UserName:
    if(pUser->name.compare(szUserData) != 0) {
      pUser->name = szUserData;
      rememberOnline(*pUser);
      updateMsg.addData(XN_NAME, pUser->name);
      emit messageReceived(MT_UserName, &szUserId, &updateMsg);
    }
    break;
  case MT_Note:
    if(pUser->note.compare(szUserData) != 0) {
      pUser->note = szUserData;
      updateMsg.addData(XN_NOTE, pUser->note);
      emit messageReceived(MT_Note, &szUserId, &updateMsg);
    }
    break;
  case MT_Group:
    pUser->group = groupList.contains(Group(szUserData)) ? szUserData : QString(GRP_DEFAULT_ID);
    userGroupMap.insert(pUser->id, pUser->group);
    saveGroups();
    break;
  case MT_Avatar:
    pUser->avatarPath = szUserData;
    break;
  default:
    break;
  }
}

void lmcMessaging::removeUser(QString szUserId) {
  for(int index = 0; index < userList.count(); index++)
    if(userList.value(index).id.compare(szUserId) == 0) {
      userList.removeAt(index);
      for(int i=pendingList.size()-1;i>=0;--i)
        if(pendingList.at(i).type==MT_Ping && pendingList.at(i).userId==szUserId) pendingList.removeAt(i);
      XmlMessage statusMsg;
      statusMsg.addData(XN_STATUS, statusCode[ST_COUNT - 1]);
      emit messageReceived(MT_Status, &szUserId, &statusMsg);
      if(!getUser(&szUserId)) emit messageReceived(MT_Depart, &szUserId, NULL);
      return;
    }
}

bool lmcMessaging::addReceivedMsg(qint64 msgId, QString userId) {
  ReceivedMsg received(msgId, userId);

  if(receivedList.contains(received))
    return false;

  // Duplicate detection only needs a recent window, even in an always-on client.
  if(receivedList.size()>=4096) receivedList.removeFirst();
  receivedList.append(received);
  return true;
}

void lmcMessaging::addPendingMsg(qint64 msgId, MessageType type, QString* lpszUserId, XmlMessage* pMessage) {
  XmlMessage xmlMessage;
  if(pMessage)
    xmlMessage = pMessage->clone();
  pendingList.append(PendingMsg(msgId, true, QDateTime::currentDateTime(), type, *lpszUserId, xmlMessage, 0));
}

void lmcMessaging::removePendingMsg(qint64 msgId) {
  for(int index = 0; index < pendingList.count(); index++) {
    if(pendingList[index].msgId == msgId) {
      pendingList[index].active = false;
      pendingList.removeAt(index);
      return;
    }
  }
}

void lmcMessaging::removeAllPendingMsg(QString* lpszUserId) {
  for(int index = 0; index < pendingList.count(); index++) {
    if(pendingList[index].userId.compare(*lpszUserId) == 0) {
      pendingList.removeAt(index);
      index--;
    }
  }
}

void lmcMessaging::checkPendingMsg(void) {
  // Callbacks can disconnect a peer or acknowledge another message. Never
  // keep an index or pointer into pendingList across a signal or socket write.
  const auto now=QDateTime::currentDateTime();
  QList<qint64> due;
  for(const auto& item:pendingList)
    if(item.active && item.timeStamp.msecsTo(now)>nTimeout) due.append(item.msgId);

  for(const auto id:due) {
    int index=0;
    while(index<pendingList.size() && pendingList.at(index).msgId!=id) ++index;
    if(index==pendingList.size()) continue;
    if(pendingList.at(index).retry<nMaxRetry) {
      ++pendingList[index].retry;
      pendingList[index].timeStamp=now;
      auto retry=pendingList.at(index);
      retry.xmlMessage=retry.xmlMessage.clone();
      resendMessage(retry.type,id,&retry.userId,&retry.xmlMessage);
      continue;
    }
    auto expired=pendingList.takeAt(index);
    if(expired.type==MT_Message)
      emit messageReceived(MT_Failed,&expired.userId,&expired.xmlMessage);
    else if(expired.type==MT_Ping)
      removeUser(expired.userId);
  }
}

void lmcMessaging::resendMessage(MessageType type, qint64 msgId, QString* lpszUserId, XmlMessage* pMessage) {
  if(lpszUserId && !getUser(lpszUserId))
    return;

  prepareMessage(type, msgId, true, lpszUserId, pMessage);
}

QJsonObject lmcMessaging::connectionDiagnostics() const {
  auto result = pNetwork->diagnostics();
  result["시작 통신 상태"]=bootNetwork;
  result["그룹 불러오기"]=rosterLoad;
  result["그룹 저장 및 백업"]=rosterSave.isEmpty()?QStringLiteral("이번 실행 중 저장 전"):rosterSave;
  result["그룹 설정 복구 건수"] = m_groupRepairs;
  result["인식한사용자수"] = int(userList.size());
  return result;
}
