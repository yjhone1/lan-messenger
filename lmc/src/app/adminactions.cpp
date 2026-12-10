// SPDX-License-Identifier: GPL-3.0-or-later
#include "lmc.h"
#include "security/adminaudit.h"
#include "security/terminationdiagnostics.h"
#include "security/agentadministration.h"
#include "security/cryptodiagnostics.h"
#include <QDateTime>
#include <QInputDialog>
#include <QJsonDocument>
#include <QJsonArray>
#include <QCryptographicHash>
#include <QLineEdit>
#include <QMessageBox>
#include <QtConcurrent/QtConcurrentRun>
#include <QFutureWatcher>
#include "security/installedprograms.h"
#include "security/remoteaccess.h"
#include "security/managementaccess.h"

void lmcCore::beginAdminAction(const QString& target, const QString& action, const QJsonObject& command) {
  TerminationDiagnostics::activity(action == "diagnostics" ? "관리자 상태 조회 요청" : "관리자 인증 작업 요청");
  const quint64 generation = command.value("viewGeneration").toString().toULongLong();
  if(action == "installed-programs" && !AdminViewSession::isDesignatedPc()) {
    adminActionStatus(target, action, tr("192.168.10.212 관리자 PC에서만 조회할 수 있습니다."), generation); return;
  }
  if(!pMessaging->localUser) return;
  if(m_adminRequests.contains(target)) {
    adminActionStatus(target, action, tr("진행 중인 관리자 요청이 있습니다. 완료 후 다시 시도하십시오."), generation);
    return;
  }
  const QString local = pMessaging->localUser->id;
  if(target != local) {
    const auto* user = pMessaging->getUser(const_cast<QString*>(&target));
    if(!RemoteAccess::hasLocalNetwork() || !user || !RemoteAccess::allowedAddress(QHostAddress(user->address))) {
      adminActionStatus(target, action, tr("원격 작업은 192.168.x.x 내부망 PC 사이에서만 허용됩니다."), generation);
      if(action == "remote") QMessageBox::warning(pMainWindow, tr("원격 작업 차단"), tr("원격 작업은 192.168.x.x 내부망에서만 가능합니다."));
      return;
    }
  }
  bool ok = false;
  QString password = QInputDialog::getText(pUserInfoWindow ? static_cast<QWidget*>(pUserInfoWindow.data()) : pMainWindow,
      tr("관리자 인증"), tr("대상 PC에 설정된 관리자 비밀번호를 입력하십시오:"), QLineEdit::Password, {}, &ok);
  if(!ok || password.isEmpty()) {
    adminActionStatus(target, action, tr("인증이 취소되었습니다."), generation);
    return;
  }
  if(!adminViewCurrent(target,action,generation)){password.fill(QChar(0));return;}
  if(target == local) {
    const auto challenge = m_adminAuth.challenge(local, local, action);
    QByteArray key = AdminAuth::derive(password, QByteArray::fromHex(challenge.value("salt").toString().toLatin1()));
    const QString nonce = challenge.value("nonce").toString();
    if(action.startsWith("management-")) {
      const auto context=AdminAuth::context(local,local,action+"/request",nonce);
      handleManagement(local,action,nonce,AdminAuth::proof(key,AdminAuth::context(local,local,action,nonce)),AdminAuth::seal(key,context,ManagementAccess::envelope(context,command)),generation,true);
    } else if(action == "installed-programs") {
      const auto authorized = InstalledPrograms::authorize(m_adminAuth, local, local, nonce,
          AdminAuth::proof(key, AdminAuth::context(local, local, action, nonce)),
          AdminViewSession::isDesignatedPc() ? QHostAddress("192.168.10.212") : QHostAddress());
      if(authorized.isEmpty()) adminActionStatus(target, action, tr("대상 PC 관리자 인증 실패"), generation);
      else collectInstalledPrograms(local, authorized, nonce, generation, true);
    } else if(action.startsWith("agents-")) {
      const auto payload = action == "agents-write" ? AdminAuth::seal(key,
          AdminAuth::context(local, local, action + "/request", nonce), QJsonDocument(command).toJson(QJsonDocument::Compact)) : QByteArray();
      const auto sealed = administerAgents(m_adminAuth, local, local, action, nonce,
          AdminAuth::proof(key, AdminAuth::context(local, local, action, nonce)), payload);
      const auto result = QJsonDocument::fromJson(AdminAuth::open(key,
          AdminAuth::context(local, local, action + "/reply", nonce), sealed)).object();
      if(result.isEmpty()) adminActionStatus(target, action, tr("인증 실패 또는 응답 검증 실패"), generation);
      else agentManagementResult(target, result);
    } else if(m_adminAuth.authorize(local, local, action, nonce,
        AdminAuth::proof(key, AdminAuth::context(local, local, action, nonce)))) {
      if(pUserInfoWindow && action == "diagnostics") pUserInfoWindow->showAdminDiagnostics(target, adminSnapshot());
    } else if(pUserInfoWindow) {
      pUserInfoWindow->adminDiagnosticsStatus(target, tr("인증 실패: 로컬 관리자 비밀번호 설정을 확인하십시오."));
    }
    password.fill(QChar(0));
    return;
  }
  if(!pMessaging->getUser(const_cast<QString*>(&target))) {
    password.fill(QChar(0));
    adminActionStatus(target, action, tr("대상 PC의 연결이 끊어졌습니다."), generation); return;
  }
  const quint64 serial = ++m_adminSerial;
  m_adminRequests[target] = {password, action, {}, {}, serial, command};
  password.fill(QChar(0));
  XmlMessage request;
  request.addData("adminaction", action);
  QString peer = target;
  sendMessage(MT_AdminChallenge, &peer, &request);
  QTimer::singleShot(action.startsWith("management-") ? 90000 : (action == "installed-programs" ? 30000 : 15000), this, [this, target, serial, action, generation] {
    if(!m_adminRequests.contains(target) || m_adminRequests.value(target).serial != serial) return;
    m_adminRequests.remove(target);
    adminActionStatus(target, action, tr("응답 시간 초과: 대상 PC의 연결·앱 버전을 확인하십시오. 변경 결과는 다시 조회해 확인하십시오."), generation);
  });
}

QJsonObject lmcCore::adminSnapshot() const {
  QJsonObject policy;
  const auto map = AiAgentBlocker::instance()->policy();
  for(auto it = map.constBegin(); it != map.constEnd(); ++it)
    policy[it.key()] = it.value() ? "허용" : "차단";
  return {{"조회시각_UTC", QDateTime::currentDateTimeUtc().toString(Qt::ISODate)},
      {"메신저연결", pMessaging->isConnected()}, {"수신가능", pMessaging->canReceive()},
      {"에이전트감시동작", AiAgentBlocker::instance()->monitoring()},
      {"현재에이전트정책_종료성공과는별개", policy},
      {"최근운영기록_최대200개", AdminAudit::recent()},
      {"종료원인점검", TerminationDiagnostics::snapshot()},
      {"목록연결설정점검", pMessaging->connectionDiagnostics()},
      {"암호화라이브러리점검", cryptoDiagnostics()},
      {"안내", "읽기 전용입니다. 차단 성공/실패와 오류는 category/result/detail을 확인하십시오. Linux의 차단 성공은 SIGTERM 전달 성공이며 실제 종료와는 다를 수 있습니다."}};
}

void lmcCore::processAdminMessage(MessageType type, QString* peer, XmlMessage* message) {
  if(!peer || !message || !pMessaging->localUser || !pMessaging->getUser(peer)) return;
  const QString local = pMessaging->localUser->id;
  if(!allowedRemotePeer(*peer)) {
    AdminAudit::record("admin", "denied", "Remote administrative message blocked: outside 192.168.0.0/16 or inactive local interface");
    const auto pending = m_adminRequests.take(*peer);
    if(!pending.action.isEmpty()) adminActionStatus(*peer, pending.action, tr("허용된 내부망 연결이 아니므로 원격 작업을 차단했습니다."), pending.command.value("viewGeneration").toString().toULongLong());
    return;
  }
  if(type == MT_AdminChallenge) {
    const QString action = message->data("adminaction");
    const auto challenge = action == "installed-programs" && !InstalledPrograms::allowedRequester(pMessaging->connectedPeerAddress(*peer))
        ? QJsonObject() : m_adminAuth.challenge(*peer, local, action);
    XmlMessage response;
    response.addData("adminchallenge", QString::fromUtf8(QJsonDocument(challenge).toJson(QJsonDocument::Compact)));
    sendMessage(MT_AdminChallengeReply, peer, &response);
    return;
  }
  if(type == MT_AdminChallengeReply) {
    if(!m_adminRequests.contains(*peer) || !m_adminRequests[*peer].key.isEmpty()) return;
    if(message->data("adminchallenge").size() > 2048) return;
    const auto challenge = QJsonDocument::fromJson(message->data("adminchallenge").toUtf8()).object();
    auto& pending = m_adminRequests[*peer];
    if(pending.action == "installed-programs" && !AdminViewSession::isDesignatedPc()) {
      const auto generation = pending.command.value("viewGeneration").toString().toULongLong();
      m_adminRequests.remove(*peer);
      adminActionStatus(*peer, "installed-programs", tr("관리자 PC 주소가 변경되었습니다."), generation); return;
    }
    if(!adminViewCurrent(*peer,pending.action,pending.command.value("viewGeneration").toString().toULongLong())){m_adminRequests.remove(*peer);return;}
    const QByteArray saltHex = challenge.value("salt").toString().toLatin1();
    const QByteArray nonceHex = challenge.value("nonce").toString().toLatin1();
    if(saltHex.size() != 32 || QByteArray::fromHex(saltHex).toHex() != saltHex || nonceHex.size() != 48 ||
       QByteArray::fromHex(nonceHex).toHex() != nonceHex || challenge.value("action").toString() != pending.action) {
      const QString action = pending.action;
      const auto generation = pending.command.value("viewGeneration").toString().toULongLong();
      m_adminRequests.remove(*peer);
      adminActionStatus(*peer, action,
          tr("인증 불가: 대상 PC의 관리자 비밀번호·앱 버전·요청 PC 주소를 확인하십시오. 관리 키 등록도 필요합니다."), generation);
      QMessageBox::warning(pMainWindow, tr("관리자 인증"), tr("상대방의 관리자 인증이 준비되지 않았거나 재시도 대기 중입니다."));
      return;
    }
    pending.key = AdminAuth::derive(pending.password, QByteArray::fromHex(saltHex));
    pending.password.fill(QChar(0)); pending.password.clear();
    pending.nonce = QString::fromLatin1(nonceHex);
    const QByteArray aad = AdminAuth::context(local, *peer, pending.action, pending.nonce);
    XmlMessage request;
    request.addData("adminnonce", pending.nonce);
    request.addData("adminproof", QString::fromLatin1(AdminAuth::proof(pending.key, aad).toHex()));
    request.addData("adminaction", pending.action);
    if(pending.action == "agents-write") request.addData("adminpayload", QString::fromLatin1(AdminAuth::seal(pending.key,
        AdminAuth::context(local, *peer, pending.action + "/request", pending.nonce),
        QJsonDocument(pending.command).toJson(QJsonDocument::Compact)).toBase64()));
    if(pending.action.startsWith("management-")) {
      const auto context=AdminAuth::context(local,*peer,pending.action+"/request",pending.nonce);
      request.addData("adminpayload",QString::fromLatin1(AdminAuth::seal(pending.key,context,ManagementAccess::envelope(context,pending.command)).toBase64()));
    } else {
      const auto context=AdminAuth::context(local,*peer,pending.action+"/controller",pending.nonce);
      const auto payload=QByteArray::fromBase64(request.data("adminpayload").toLatin1());
      const QJsonObject command{{"op",pending.action},{"payloadHash",QString::fromLatin1(QCryptographicHash::hash(payload,QCryptographicHash::Sha256).toHex())}};
      request.addData("admincontroller",QString::fromLatin1(AdminAuth::seal(pending.key,context,ManagementAccess::envelope(context,command)).toBase64()));
    }
    if(pending.action == "remote") {
      const quint64 serial = ++remoteRequestSerial;
      pendingRemoteRequests[*peer] = serial;
      QTimer::singleShot(30000, this, [this, target = *peer, serial] {
        if(pendingRemoteRequests.value(target) == serial) pendingRemoteRequests.remove(target);
      });
      m_adminRequests.remove(*peer);
      sendMessage(MT_RemoteRequest, peer, &request);
    } else sendMessage(MT_AdminDiagnostics, peer, &request);
    return;
  }
  if(type == MT_AdminDiagnostics) {
    const QString action = message->data("adminaction");
    if(action.startsWith("management-")) {
      if(message->data("adminpayload").size()>32000)return;
      handleManagement(*peer,action,message->data("adminnonce"),QByteArray::fromHex(message->data("adminproof").toLatin1()),QByteArray::fromBase64(message->data("adminpayload").toLatin1()),0,false);return;
    }
    if(message->data("admincontroller").size()>32000)return;
    if(action == "installed-programs") {
      const QString nonce = message->data("adminnonce");
      const auto key = InstalledPrograms::authorize(m_adminAuth, *peer, local, nonce,
          QByteArray::fromHex(message->data("adminproof").toLatin1()), pMessaging->connectedPeerAddress(*peer));
      QString controller;
      if(key.isEmpty() || !controllerAuthorized(*peer,action,nonce,key,QByteArray::fromBase64(message->data("admincontroller").toLatin1()),{},&controller)) {
        XmlMessage response; response.addData("adminnonce", nonce);
        sendMessage(MT_AdminDiagnosticsReply, peer, &response);
      } else collectInstalledPrograms(*peer, key, nonce, 0, false, controller);
      return;
    }
    if(action == "agents-read" || action == "agents-write") {
      if(message->data("adminpayload").size() > 22000) return;
      const QString nonce = message->data("adminnonce");
      const auto sealed = administerAgents(m_adminAuth, *peer, local, action, nonce,
          QByteArray::fromHex(message->data("adminproof").toLatin1()),
          QByteArray::fromBase64(message->data("adminpayload").toLatin1()),
          [this,peer,message,nonce,action](const QByteArray& key){return controllerAuthorized(*peer,action,nonce,key,QByteArray::fromBase64(message->data("admincontroller").toLatin1()),QByteArray::fromBase64(message->data("adminpayload").toLatin1()));});
      XmlMessage response;
      response.addData("adminnonce", nonce);
      response.addData("adminsnapshot", QString::fromLatin1(sealed.toBase64()));
      sendMessage(MT_AdminDiagnosticsReply, peer, &response);
      return;
    }
    if(!action.isEmpty() && action != "diagnostics") return;
    QByteArray key;
    const QString nonce = message->data("adminnonce");
    XmlMessage response;
    response.addData("adminnonce", nonce);
    if(!m_adminAuth.authorize(*peer, local, "diagnostics", nonce,
        QByteArray::fromHex(message->data("adminproof").toLatin1()), &key) || !controllerAuthorized(*peer,"diagnostics",nonce,key,QByteArray::fromBase64(message->data("admincontroller").toLatin1()))) {
      AdminAudit::record("admin", "denied", "Administrator diagnostics authentication failed");
      response.addData("adminerror", "denied");
    } else {
      AdminAudit::record("admin", "read", "Authenticated read-only diagnostics query");
      const auto body = QJsonDocument(adminSnapshot()).toJson(QJsonDocument::Compact);
      const auto sealed = AdminAuth::seal(key, AdminAuth::context(*peer, local, "diagnostics", nonce), body);
      response.addData("adminsnapshot", QString::fromLatin1(sealed.toBase64()));
    }
    sendMessage(MT_AdminDiagnosticsReply, peer, &response);
    return;
  }
  if(type == MT_AdminDiagnosticsReply) {
    if(!m_adminRequests.contains(*peer)) return;
    const auto pending = m_adminRequests.value(*peer);
    if((pending.action != "diagnostics" && pending.action != "agents-read" && pending.action != "agents-write" && pending.action != "installed-programs" && pending.action != "management-read" && pending.action != "management-write") || pending.key.isEmpty() || message->data("adminnonce") != pending.nonce) return;
    m_adminRequests.remove(*peer);
    const auto generation = pending.command.value("viewGeneration").toString().toULongLong();
    if(message->data("adminsnapshot").size() > 400000) {
      adminActionStatus(*peer, pending.action, tr("응답 크기 제한 초과. 변경 결과를 다시 조회하십시오."), generation); return;
    }
    const QString purpose = pending.action == "diagnostics" ? pending.action : pending.action + "/reply";
    const auto body = AdminAuth::open(pending.key, AdminAuth::context(local, *peer, purpose, pending.nonce),
        QByteArray::fromBase64(message->data("adminsnapshot").toLatin1()));
    const auto snapshot = QJsonDocument::fromJson(body).object();
    if(pending.action.startsWith("management-")) {
      if(snapshot.isEmpty())adminActionStatus(*peer,pending.action,tr("관리 인증 또는 응답 검증 실패"),generation);
      else if(m_management)m_management->result(*peer,generation,snapshot);return;
    }
    if(pending.action == "installed-programs") {
      if(snapshot.isEmpty() || !AdminViewSession::isDesignatedPc())
        adminActionStatus(*peer, pending.action, tr("조회 실패: 인증·주소·연결·상대방 버전을 확인하십시오."), generation);
      else { if(pUserInfoWindow)pUserInfoWindow->programsView()->result(*peer,generation,snapshot);if(m_management)m_management->programsView()->result(*peer,generation,snapshot); }
      return;
    }
    if(pending.action.startsWith("agents-")) {
      if(snapshot.isEmpty()) adminActionStatus(*peer, pending.action, tr("인증 실패 또는 응답 검증 실패. 대상 PC의 비밀번호를 확인하십시오."));
      else agentManagementResult(*peer, snapshot);
      return;
    }
    if(pUserInfoWindow) {
      if(snapshot.isEmpty()) pUserInfoWindow->adminDiagnosticsStatus(*peer,
          tr("인증 실패 또는 응답 검증 실패: 관리자 비밀번호·관리 키 등록·권한 및 상대방 설정을 확인하십시오."));
      else pUserInfoWindow->showAdminDiagnostics(*peer, snapshot);
    }
  }
}

void lmcCore::adminActionStatus(const QString& target, const QString& action, const QString& text, quint64 generation) {
  if(action == "installed-programs") {
    if(pUserInfoWindow) pUserInfoWindow->programsView()->status(target, generation, text);
    if(m_management)m_management->programsView()->status(target,generation,text);
  } else if(action.startsWith("management-")) {
    if(m_management)m_management->status(target,generation,text);
  } else if(action.startsWith("agents-")) {
    if(m_agentManager && m_agentManager->target() == target) m_agentManager->setStatus(text);
  } else if(pUserInfoWindow) pUserInfoWindow->adminDiagnosticsStatus(target, text);
}

void lmcCore::agentManagementResult(const QString& target, const QJsonObject& result) {
  if(m_agentManager && m_agentManager->target() == target) m_agentManager->setResult(result);
}

void lmcCore::requestAgentManagement(QString* id) {
  if(!id || id->isEmpty()) return;
  if(m_agentManager) { m_agentManager->close(); }
  const QString target = *id;
  const auto* user = pMessaging->getUser(id);
  const QString name = user ? user->name + " (" + target + ")" : target;
  auto* dialog = new AgentManagerDialog(target, name, pUserInfoWindow);
  m_agentManager = dialog;
  connect(dialog, &AgentManagerDialog::operationRequested, this, [this, target](const QJsonObject& command) {
    beginAdminAction(target, command.isEmpty() ? "agents-read" : "agents-write", command);
  });
  dialog->show();
}

void lmcCore::requestInstalledPrograms(const QString& target, quint64 generation) {
  beginAdminAction(target, "installed-programs", {{"viewGeneration", QString::number(generation)}});
}
void lmcCore::collectInstalledPrograms(const QString& peer, const QByteArray& key, const QString& nonce, quint64 generation, bool self, const QString& controller) {
  if(!pMessaging->localUser) return;
  const QString local = pMessaging->localUser->id;
  if(m_programQueryRunning) {
    if(self) adminActionStatus(peer, "installed-programs", tr("다른 설치 프로그램 조회가 진행 중입니다."), generation);
    else { XmlMessage response; response.addData("adminnonce", nonce); QString target = peer; sendMessage(MT_AdminDiagnosticsReply, &target, &response); }
    return;
  }
  m_programQueryRunning = true;
  auto* watcher = new QFutureWatcher<QJsonObject>(this);
  connect(watcher, &QFutureWatcher<QJsonObject>::finished, this, [this, watcher, peer, key, nonce, generation, self, local, controller] {
    m_programQueryRunning = false;
    const auto snapshot = watcher->result(); watcher->deleteLater();
    if(!pMessaging->localUser || pMessaging->localUser->id != local) return;
    if(self) {
      if(AdminViewSession::isDesignatedPc()){if(pUserInfoWindow)pUserInfoWindow->programsView()->result(peer,generation,snapshot);if(m_management)m_management->programsView()->result(peer,generation,snapshot);}
      return;
    }
    // Recheck the actual connected socket after collection; advertised user addresses are never trusted.
    if(!allowedRemotePeer(peer) || !InstalledPrograms::allowedRequester(pMessaging->connectedPeerAddress(peer))) return;
    if(!ManagementAccess::permittedAction(ManagementAccess::role(controller),"installed-programs")){XmlMessage response;response.addData("adminnonce",nonce);QString target=peer;sendMessage(MT_AdminDiagnosticsReply,&target,&response);return;}
    const auto sealed = AdminAuth::seal(key, AdminAuth::context(peer, local, "installed-programs/reply", nonce), QJsonDocument(snapshot).toJson(QJsonDocument::Compact));
    XmlMessage response; response.addData("adminnonce", nonce); response.addData("adminsnapshot", QString::fromLatin1(sealed.toBase64()));
    QString target = peer; sendMessage(MT_AdminDiagnosticsReply, &target, &response);
    AdminAudit::record("admin", "read", "Authenticated one-shot installed-program query completed");
  });
  watcher->setFuture(QtConcurrent::run([] { return InstalledPrograms::collect(); }));
}

bool lmcCore::allowedRemotePeer(const QString& peer) const {
  const auto local = pMessaging->connectedLocalAddress(peer);
  return RemoteAccess::allowedConnection(local, pMessaging->connectedPeerAddress(peer)) && RemoteAccess::activeLocalAddress(local);
}
