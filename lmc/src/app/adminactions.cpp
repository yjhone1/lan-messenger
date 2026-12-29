// SPDX-License-Identifier: GPL-3.0-or-later
#include "lmc.h"
#include "security/adminaudit.h"
#include "security/terminationdiagnostics.h"
#include "security/agentadministration.h"
#include "security/cryptodiagnostics.h"
#include <QDateTime>
#include <QElapsedTimer>
#include <QRegularExpression>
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
#include "security/admincredentials.h"

void lmcCore::beginAdminAction(const QString& target, const QString& action, const QJsonObject& command) {
  TerminationDiagnostics::activity(action == "diagnostics" ? "관리자 상태 조회 요청" : "관리자 인증 작업 요청");
  const quint64 generation = command.value("viewGeneration").toString().toULongLong();
  if(!AdminViewSession::isDesignatedPc()) {
    adminActionStatus(target, action, tr("192.168.10.212 관리자 PC에서만 조회할 수 있습니다."), generation); return;
  }
  if(!pMessaging->localUser) return;
  if(m_adminRequests.contains(target) || (action == "remote" && pendingRemoteRequests.contains(target))) {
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
  if(!m_management || m_consolePassword.isEmpty()) {
    if(action!="remote" || target==local) {
      adminActionStatus(target,action,tr("212 관리자 PC 관리 창에서 먼저 로그인하십시오."),generation);
      return;
    }
    // A standalone request authorizes only this attempt. No console or cached login.
    if(!authenticateAdministrator(false)) return;
    // Re-check discovery after the modal prompt. The challenge can establish
    // the transport, whose actual endpoints are checked on receipt.
    QString id=target;
    const auto* user=pMessaging->getUser(&id);
    if(!pMessaging->localUser || pMessaging->localUser->id!=local ||
       !AdminViewSession::isDesignatedPc() || !RemoteAccess::hasLocalNetwork() ||
       !user || !RemoteAccess::allowedAddress(QHostAddress(user->address)) ||
       m_adminRequests.contains(target) || pendingRemoteRequests.contains(target)) {
      adminActionStatus(target,action,tr("연결 상태가 변경되었거나 요청이 진행 중입니다. 다시 확인하세요."));
      return;
    }
  }
  QString password=target==local?m_consolePassword:m_targetPasswords.value(target);
  if(password.isEmpty() && target!=local)password=AdminCredentials::recall(target);
  if(password.isEmpty() && target!=local)password=AdminAuth::defaultManagedPassword();
  if(password.isEmpty()){adminActionStatus(target,action,tr("관리자 PC 관리의 대상 비밀번호에서 연결 비밀번호를 등록하십시오."),generation);return;}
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
      if(m_management && action == "diagnostics") m_management->showDiagnostics(target, adminSnapshot());
    } else if(m_management) {
      m_management->diagnosticsView()->adminDiagnosticsStatus(target, tr("인증 실패: 로컬 관리자 비밀번호 설정을 확인하십시오."));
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
  if(m_management)m_management->authenticationProgress(target,tr("인증 준비 요청 중: 대상 PC의 연결과 비밀번호 설정 확인"));
  XmlMessage request;
  request.addData("adminaction", action);
  QString peer = target;
  sendMessage(MT_AdminChallenge, &peer, &request);
  const bool live=command.value("op")=="stability" && command.value("probe").toBool();
  QTimer::singleShot(live ? 32000 : (command.value("op")=="stability" || command.value("op")=="agent-scan" || command.value("op")=="remote-health") ? 15000 : (action.startsWith("management-") ? 90000 : (action == "installed-programs" ? 30000 : 15000)), this, [this, target, serial, action, generation] {
    if(!m_adminRequests.contains(target) || m_adminRequests.value(target).serial != serial) return;
    m_adminRequests.remove(target);
    adminActionStatus(target, action, tr("응답 시간 초과: 대상 PC의 연결·버전·저장된 연결 비밀번호를 확인한 뒤 다시 시도하십시오."), generation);
  });
}

QJsonObject lmcCore::adminSnapshot() const {
  QJsonObject policy;
  const auto map = AiAgentBlocker::instance()->policy();
  for(auto it = map.constBegin(); it != map.constEnd(); ++it)
    policy[it.key()] = it.value() ? "허용" : "차단";
  auto connection=pMessaging->connectionDiagnostics();
  connection["목록 자동 복구"]=m_rosterRecovery.report();
  const auto roster=pMainWindow->rosterDiagnostics(pMessaging->visibleContacts());
  for(auto it=roster.begin();it!=roster.end();++it) connection.insert(it.key(),it.value());
  connection["목록 복구 통계"]=m_rosterRecovery.diagnostics();
  if(roster.value("표시 대상 인원").toInt()==0 && roster.value("그룹 배치 인원").toInt()==0)
    connection["목록 점검"]=RosterRecovery::emptyStatus(connection);
  return {{"조회시각_UTC", QDateTime::currentDateTimeUtc().toString(Qt::ISODate)},
      {"메신저연결", pMessaging->isConnected()}, {"수신가능", pMessaging->canReceive()},
      {"에이전트감시동작", AiAgentBlocker::instance()->monitoring()},
      {"에이전트3초차단설정",AiAgentBlocker::instance()->enforcementEnabled()},
      {"에이전트차단대상수",AiAgentBlocker::blockedCount(AiAgentBlocker::instance()->managementSnapshot())},
      {"에이전트일일검사",AiAgentBlocker::instance()->managementSnapshot().value("dailyLastResult")},
      {"현재에이전트정책_종료성공과는별개", policy},
      {"최근운영기록_최대200개", AdminAudit::recent()},
      {"종료원인점검", TerminationDiagnostics::snapshot()},
      {"목록연결설정점검", connection},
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
  if((type == MT_AdminChallenge || type == MT_AdminDiagnostics) && !allowedAdminRequester(*peer)) {
    AdminAudit::record("admin-auth", "source-denied", "Only actual socket source 192.168.10.212 may request administration");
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
    if(!AdminViewSession::isDesignatedPc()) {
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
      const bool batch=pending.command.value("op")=="stability";
      const auto generation = pending.command.value("viewGeneration").toString().toULongLong();
      m_adminRequests.remove(*peer);
      const auto error = challenge.value("error").toString();
      QString reason = tr("인증 준비 실패: 응답 형식이 잘못되었거나 구버전의 빈 응답입니다. 양쪽 메신저를 업데이트하십시오.");
      if(error == "password-not-configured") reason = tr("인증 준비 실패: 대상 PC의 메신저 관리자 비밀번호가 설정되지 않았습니다. 대상 PC의 도구 → 유틸리티(현재 PC) → 관리자 비밀번호에서 설정하십시오.");
      else if(error == "retry-wait") reason = tr("인증 준비 대기: 약 %1초 후 다시 조회하십시오. 비밀번호 검증은 아직 진행하지 않았습니다.").arg(qMax(1, (challenge.value("retryAfterMs").toInt()+999)/1000));
      else if(error == "busy") reason = tr("인증 준비 실패: 대상 PC의 인증 요청이 많습니다. 잠시 후 다시 조회하십시오.");
      else if(error == "unsupported-request") reason = tr("인증 준비 실패: 대상 PC가 이 요청을 지원하지 않습니다. 양쪽 버전을 확인하십시오.");
      else if(error == "random-failed") reason = tr("인증 준비 실패: 대상 PC에서 보안 난수 생성에 실패했습니다.");
      adminActionStatus(*peer, action, reason, generation);
      AdminAudit::record("admin-auth", "challenge-failed", error.isEmpty() ? "invalid-or-legacy-reply" : error);
      if(!batch && (action!="remote" || m_management)) QMessageBox::warning(m_management ? static_cast<QWidget*>(m_management.data()) : pMainWindow, tr("관리자 인증"), reason);
      return;
    }
    if(challenge.value("authorization").toString() != "password-source212-v1") {
      const auto action=pending.action;
      const auto generation=pending.command.value("viewGeneration").toString().toULongLong();
      m_adminRequests.remove(*peer);
      adminActionStatus(*peer,action,tr("대상 PC의 인증 방식이 호환되지 않습니다. 양쪽 메신저를 같은 설치본으로 업데이트하십시오."),generation);
      return;
    }
    if(m_management)m_management->authenticationProgress(*peer,tr("인증 준비 완료 → 비밀번호 증명 검증 및 조회 응답 대기 중"));
    const auto feature=pending.command.value("probe").toBool()?"stability-echo-v1":"stability-v1";
    if(pending.command.value("op")=="stability" && !challenge.value("features").toArray().contains(feature)) {
      const auto action=pending.action;
      const auto generation=pending.command.value("viewGeneration").toString().toULongLong();
      m_adminRequests.remove(*peer);
      adminActionStatus(*peer,action,tr("안정성 점검 미지원 · 대상 PC 업데이트 필요"),generation);
      return;
    }
    if(pending.command.value("op").toString()=="agent-scan" && !challenge.value("features").toArray().contains("agent-scan-v1")) {
      const auto action=pending.action;
      const auto generation=pending.command.value("viewGeneration").toString().toULongLong();
      m_adminRequests.remove(*peer);
      adminActionStatus(*peer,action,tr("대상 PC는 지금 검사를 지원하지 않습니다. 양쪽 메신저를 새 버전으로 업데이트하십시오."),generation);
      return;
    }
    if((pending.command.value("op").toString().startsWith("credential-") || pending.action=="remote") && !challenge.value("features").toArray().contains(pending.action=="remote"?"remote-consent-v1":"managed-credentials-v1")){const auto action=pending.action;const auto gen=pending.command.value("viewGeneration").toString().toULongLong();m_adminRequests.remove(*peer);adminActionStatus(*peer,action,action == "remote" ? tr("대상 PC에 원격제어 승인 기능이 있는 설치본을 설치하십시오.") : tr("대상 PC를 새 버전으로 업데이트해야 이 관리 기능을 사용할 수 있습니다."),gen);return;}
    if(m_management) m_targetPasswords[*peer]=pending.password;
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
    if(pending.action=="remote")request.addData("adminpayload",QString::fromLatin1(AdminAuth::seal(pending.key,AdminAuth::context(local,*peer,"remote/request",pending.nonce),QJsonDocument(QJsonObject{{"protocol",4}}).toJson(QJsonDocument::Compact)).toBase64()));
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
      const QString nonce = pending.nonce;
      const bool started = pendingRemoteRequests.begin(*peer, nonce, pending.key);
      m_adminRequests.remove(*peer);
      if (!started) return;
      QTimer::singleShot(45000, this, [this, target = *peer, nonce] {
        if (pendingRemoteRequests.finish(target, nonce)) {
          TerminationDiagnostics::remoteEvent(target,nonce,"noresponse");
          if(m_management) m_management->scheduleRemoteCheck(target);
          adminActionStatus(target, "remote", tr("원격 연결 응답 시간이 초과되었습니다."));
        }
      });
      if (m_management) m_management->authenticationProgress(*peer, tr("대상 PC의 원격제어 승인을 기다리고 있습니다."));
      TerminationDiagnostics::remoteEvent(*peer,nonce,"request");
      if(m_management) m_management->remotePending(*peer);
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
    if(!adminViewCurrent(*peer,pending.action,pending.command.value("viewGeneration").toString().toULongLong()))return;
    const auto generation = pending.command.value("viewGeneration").toString().toULongLong();
    if(message->data("adminsnapshot").size() > 400000) {
      adminActionStatus(*peer, pending.action, tr("응답 크기 제한 초과. 변경 결과를 다시 조회하십시오."), generation); return;
    }
    const QString purpose = pending.action == "diagnostics" ? pending.action : pending.action + "/reply";
    const auto body = AdminAuth::open(pending.key, AdminAuth::context(local, *peer, purpose, pending.nonce),
        QByteArray::fromBase64(message->data("adminsnapshot").toLatin1()));
    const auto snapshot = QJsonDocument::fromJson(body).object();
    if(snapshot.isEmpty()){m_targetPasswords.remove(*peer);AdminCredentials::forget(*peer);}else if(!snapshot.contains("ok") || snapshot.value("ok").toBool()){const auto secret=m_targetPasswords.value(*peer);if(!secret.isEmpty())AdminCredentials::remember(*peer,secret);}
    if(m_management)m_management->authenticationProgress(*peer,snapshot.isEmpty()?tr("실패: 대상 PC 인증 거부 또는 암호화 응답 검증 실패. 비밀번호·요청 만료·대상 PC 기록을 확인하십시오."):tr("성공: 대상 PC 비밀번호 인증 및 응답 무결성 검증 완료"));
    if(pending.action.startsWith("management-")) {
      if(snapshot.isEmpty())adminActionStatus(*peer,pending.action,tr("관리 인증 또는 응답 검증 실패"),generation);
      else if(m_management) {
        auto result=snapshot;
        if(pending.command.value("op")=="stability") result["transport"]="verified";
        // Measure only chat send -> acknowledgement, excluding login and the observer delay.
        const auto token=result.take("echoToken").toString();
        if(pending.command.value("op")=="stability" && pending.command.value("probe").toBool() &&
           result.value("ok").toBool() && QRegularExpression("^[a-f0-9]{32}$").match(token).hasMatch() &&
           allowedRemotePeer(*peer) && AdminViewSession::isDesignatedPc()) {
          const auto target=*peer;
          auto* timeout=new QTimer(m_management.data());
          timeout->setSingleShot(true);
          const auto id=pMessaging->nextMessageId();
          QElapsedTimer elapsed;
          elapsed.start();
          auto complete=[this,timeout,target,generation,result](int ms) mutable {
            timeout->stop();
            timeout->deleteLater();
            if(!m_management || !m_management->pending(target,generation) ||
               !AdminViewSession::isDesignatedPc()) return;
            result["rttMs"]=ms;
            m_management->result(target,generation,result);
          };
          connect(timeout,&QTimer::timeout,timeout,[complete]() mutable { complete(-1); });
          connect(pMessaging,&lmcMessaging::stabilityAck,timeout,
              [this,complete,timeout,elapsed,target,token,id](const QString& from,const QString& echo,qint64 number) mutable {
            if(timeout->isActive() && from==target && token==echo && number==id && allowedRemotePeer(from))
              complete(elapsed.elapsed()<4000?int(elapsed.elapsed()):-1);
          });
          timeout->start(4000);
          XmlMessage probe;
          probe.addData("stabilityecho",token);
          probe.addData(XN_MESSAGE,"LMC-STABILITY-1");
          QString recipient=target;
          pMessaging->sendMessage(MT_Message,&recipient,&probe);
          return;
        }
        m_management->result(*peer,generation,result);
      }
      return;
    }
    if(pending.action == "installed-programs") {
      if(snapshot.isEmpty() || !AdminViewSession::isDesignatedPc())
        adminActionStatus(*peer, pending.action, tr("조회 실패: 인증·주소·연결·상대방 버전을 확인하십시오."), generation);
      else { if(m_management)m_management->programsView()->result(*peer,generation,snapshot); }
      return;
    }
    if(pending.action.startsWith("agents-")) {
      if(snapshot.isEmpty()) adminActionStatus(*peer, pending.action, tr("인증 실패 또는 응답 검증 실패. 대상 PC의 비밀번호를 확인하십시오."));
      else agentManagementResult(*peer, snapshot);
      return;
    }
    if(m_management && adminViewCurrent(*peer,pending.action,generation)) {
      if(snapshot.isEmpty()) m_management->diagnosticsView()->adminDiagnosticsStatus(*peer,
          tr("인증 실패 또는 응답 검증 실패: 대상 PC의 관리자 비밀번호 및 상대방 설정을 확인하십시오."));
      else m_management->showDiagnostics(*peer, snapshot);
    }
  }
}

void lmcCore::adminActionStatus(const QString& target, const QString& action, const QString& text, quint64 generation) {
  if(generation && (action=="diagnostics" || action.startsWith("agents-")) && !adminViewCurrent(target,action,generation))return;
  if(m_management)m_management->authenticationProgress(target,text);
  // A remote denial is not a diagnostics refresh or a report-session reset.
  if(action == "remote") {
    if(!m_management) showTrayMessage(TM_Connection,text,tr("원격제어"),TMI_Warning);
    return;
  }
  if(action == "installed-programs") {
    if(m_management)m_management->programsView()->status(target,generation,text);
  } else if(action.startsWith("management-")) {
    if(m_management)m_management->status(target,generation,text);
  } else if(action.startsWith("agents-")) {
    if(m_management && m_management->agentsView() && m_management->agentsView()->target()==target) m_management->agentsView()->setStatus(text);
  } else if(m_management) m_management->diagnosticsView()->adminDiagnosticsStatus(target, text);
}

void lmcCore::agentManagementResult(const QString& target, const QJsonObject& result) {
  if(m_management && m_management->agentsView() && m_management->agentsView()->target()==target) m_management->agentsView()->setResult(result);
}

void lmcCore::requestAgentManagement(QString* id) {
  Q_UNUSED(id);
  showManagement();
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
      if(AdminViewSession::isDesignatedPc()){if(m_management)m_management->programsView()->result(peer,generation,snapshot);}
      return;
    }
    // Recheck the actual connected socket after collection; advertised user addresses are never trusted.
    if(!allowedRemotePeer(peer) || !InstalledPrograms::allowedRequester(pMessaging->connectedPeerAddress(peer))) return;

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

bool lmcCore::allowedAdminRequester(const QString& peer) const {
  return allowedRemotePeer(peer) && RemoteAccess::allowedAdministratorConnection(pMessaging->connectedLocalAddress(peer),pMessaging->connectedPeerAddress(peer));
}
