// SPDX-License-Identifier: GPL-3.0-or-later
#include "security/terminationdiagnostics.h"
#include "lmc.h"
#include "messaging/rosterfile.h"
#include "core/stdlocation.h"
#include "security/managementaccess.h"
#include "security/dashboardlauncher.h"
#include "security/managedpc.h"
#include "security/installedprograms.h"
#include "security/agentdailymonitor.h"
#include "security/admincredentials.h"
#include "security/adminaudit.h"
#include "security/remoteaccess.h"
#include <QInputDialog>
#include <QLineEdit>
#include <QMessageBox>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QJsonArray>
#include <QCryptographicHash>
#include <QFile>
#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>
#include <QFileInfo>
#include <QDialogButtonBox>
#include <QVBoxLayout>
#include <QLabel>
#include <QProcess>
#include <QApplication>
#include <QUuid>
#include <QScopedValueRollback>
#ifdef Q_OS_WIN
#include <windows.h>
#include <shellapi.h>
#endif

namespace {
QMessageBox::StandardButton plainQuestion(QWidget* parent, const QString& title, const QString& text, QMessageBox::StandardButtons buttons = QMessageBox::Yes | QMessageBox::No, QMessageBox::StandardButton defaultButton = QMessageBox::No) {
  QMessageBox prompt(QMessageBox::Question, title, text, buttons, parent);
  prompt.setTextFormat(Qt::PlainText);
  prompt.setDefaultButton(defaultButton);
  return static_cast<QMessageBox::StandardButton>(prompt.exec());
}
} // namespace
bool lmcCore::authenticateAdministrator(bool openConsole) {
  if(!AdminViewSession::isDesignatedPc()) {
    QMessageBox::warning(pMainWindow, tr("관리자 PC 관리"), tr("192.168.10.212 관리자 PC에서만 관리 창을 열 수 있습니다."));
    return false;
  }
  static QElapsedTimer failed;
  if(failed.isValid() && failed.elapsed() < 30000) {
    QMessageBox::warning(pMainWindow, tr("관리자 인증"), tr("인증 실패 후 30초 뒤 다시 시도하십시오."));
    return false;
  }
  bool ok = false;
  auto password = QInputDialog::getText(pMainWindow, openConsole ? tr("관리자 PC 관리") : tr("원격제어 관리자 인증"), tr("이 PC에 설정된 관리자 비밀번호를 입력하십시오."), QLineEdit::Password, {}, &ok);
  if(!ok)
    return false;
  const bool authorized = AdminAuth::verifyLocalPassword(password);
  if(authorized && openConsole) m_consolePassword=password;
  password.fill(QChar(0));
  if(!authorized) {
    failed.start();
    QMessageBox::warning(pMainWindow, tr("관리자 인증"), tr("이 PC의 관리자 비밀번호를 설정하고 올바른 비밀번호를 입력하십시오."));
    return false;
  }
  failed.invalidate();
  return true;
}

void lmcCore::recordRoster() {
  if(!AdminViewSession::isDesignatedPc()) return;
  m_peerHistory.load(StdLocation::logDir()+"/management-peers.json");
  if(!pMessaging->isConnected() || pMessaging->userList.isEmpty()) return;
  for(const auto& user:pMessaging->userList) m_peerHistory.remember(user);
  if(!m_peerHistory.save()) qWarning("Could not save management roster");
}

void lmcCore::showManagement(quint32 pid) {
  // The launcher stays alive until ACK. Resolve and lock its image before releasing it.
  DashboardLauncher launcher;
  const bool verified=AdminViewSession::isDesignatedPc() && launcher.verify(pid);
#ifdef Q_OS_WIN
  const auto name=QStringLiteral("Local\\LmcDashboardStartedV2-%1").arg(pid).toStdWString();
  if(HANDLE event=OpenEventW(EVENT_MODIFY_STATE,FALSE,name.c_str())) {
    SetEvent(event);
    CloseHandle(event);
  }
#endif
  static bool opening=false;
  if(opening) return;
  QScopedValueRollback<bool> guard(opening,true);
  if(m_management) {
    QMessageBox::information(pMainWindow,tr("M Dashboard"),tr("이미 실행 중입니다. 작업 표시줄에서 M Dashboard를 선택하세요."));
    return;
  }
  if(!AdminViewSession::isDesignatedPc()) return;
  if(!verified) {
    QMessageBox::warning(pMainWindow,tr("M Dashboard"),tr("대시보드를 확인할 수 없습니다. 호환되는 MDashboard.exe를 로컬 디스크에서 실행하세요."));
    return;
  }
  if(!authenticateAdministrator(true)) return;
  auto* dialog = new ManagementDialog(pMainWindow);
  m_management = dialog;
  recordRoster();
  dialog->restorePeers(m_peerHistory);
  connect(dialog,&QObject::destroyed,this,&lmcCore::clearAdminCredentials);
  connect(dialog,&ManagementDialog::connectionPasswordChanged,this,[this](const QString& peer,const QString& secret){m_targetPasswords[peer]=secret;});
  connect(dialog,&ManagementDialog::credentialVerified,this,[this](const QString& peer,const QString& secret){if(pMessaging->localUser && peer==pMessaging->localUser->id)m_consolePassword=secret;else{m_targetPasswords[peer]=secret;AdminCredentials::remember(peer,secret);}});
  connect(dialog,&ManagementDialog::cancelInspection,this,[this](const QString& peer,quint64 generation){if(m_adminRequests.contains(peer) && QStringList{"agent-scan","stability"}.contains(m_adminRequests[peer].command.value("op").toString()) && m_adminRequests[peer].command.value("viewGeneration").toString().toULongLong()==generation)m_adminRequests.remove(peer);});
  auto refresh = [this, dialog] {
    auto peers=pMessaging->isConnected()?pMessaging->userList:QList<User>{};
    if(pMessaging->localUser) peers.append(*pMessaging->localUser);
    dialog->setPeers(peers);
  };
  refresh();
  auto* roster = new QTimer(dialog);
  roster->setInterval(2000);
  connect(roster, &QTimer::timeout, dialog, refresh);
  roster->start(); // Existing in-memory contact list only; no remote collection.
  connect(dialog, &ManagementDialog::operationRequested, this, [this](const QString& target, quint64 generation, QJsonObject command) {command["viewGeneration"]=QString::number(generation);beginAdminAction(target,ManagementAccess::readOperation(command.value("op").toString())?"management-read":"management-write",command); });
  connect(dialog,&ManagementDialog::manualScanNotification,this,[this](const QString& text,bool found){showTrayMessage(TM_Connection,text,tr("AI 지금 검사 결과"),found?TMI_Warning:TMI_Info);});
  connect(dialog, &ManagementDialog::installedProgramsRequested, this, &lmcCore::requestInstalledPrograms);
  connect(dialog, &ManagementDialog::remoteRequested, this, [this](QString target) { startRemoteDesktop(&target); });
  connect(dialog, &ManagementDialog::agentOperationRequested, this, [this](const QString& target, quint64 generation, QJsonObject command) {command["viewGeneration"]=QString::number(generation);beginAdminAction(target,command.value("op").toString().isEmpty()?"agents-read":"agents-write",command);});
  connect(dialog, &ManagementDialog::diagnosticsRequested, this, [this](const QString& target, quint64 generation) {beginAdminAction(target,"diagnostics",{{"viewGeneration",QString::number(generation)}});});
  connect(dialog, &ManagementDialog::installerTransferRequested, this, [this](QString target, const QString& path) {if(!pMessaging->localUser || (target!=pMessaging->localUser->id && !allowedRemotePeer(target)))return;XmlMessage message;message.addData(XN_MODE,FileModeNames[FM_Send]);message.addData(XN_FILETYPE,FileTypeNames[FT_Normal]);message.addData(XN_FILEOP,FileOpNames[FO_Request]);message.addData(XN_FILEPATH,path);sendMessage(MT_File,&target,&message); });
  dialog->attachDashboard();
  auto* child=new QProcess(dialog);
  auto publish=[this,child,dialog] {
    const auto rows=dialog->dashboardRows(pMessaging->groupList,pMessaging->localUser?pMessaging->localUser->id:QString());
    if(rows.isEmpty()) {
      child->closeWriteChannel();
      dialog->endDashboard();
    } else if(child->bytesToWrite()==0) {
      child->write(rows);
    }
  };
  connect(child,&QProcess::started,dialog,publish);
  connect(roster,&QTimer::timeout,dialog,publish);
  connect(child,&QProcess::readyReadStandardOutput,dialog,[child,dialog,refresh] {
    while(child->canReadLine()) {
      const auto line=child->readLine(128).trimmed();
      if(line.startsWith("ready ")) continue;
      auto parts=line.split(' ');
      if(parts.size()!=3 || parts[0]!="open") continue;
      if(QApplication::activeModalWidget()) {child->write("busy\n");continue;}
      bool keyOk=false,pageOk=false;
      auto key=parts[1].toULongLong(&keyOk);
      auto page=parts[2].toInt(&pageOk);
      refresh();
      if(!keyOk || !pageOk || !dialog->openPanel(key,page)) child->write("stale\n");
    }
  });
  connect(child,&QProcess::errorOccurred,dialog,[dialog](QProcess::ProcessError){dialog->endDashboard();});
  connect(child,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),dialog,[dialog](int,QProcess::ExitStatus) {dialog->endDashboard();});
  connect(dialog,&QObject::destroyed,child,[child] {
    child->closeWriteChannel();
    if(child->state()!=QProcess::NotRunning && !child->waitForFinished(800)) child->kill();
  });
  child->start(launcher.executable(),QStringList{"--linked"});
  if(!child->waitForStarted(5000)) {
    dialog->endDashboard();
    QMessageBox::warning(pMainWindow,tr("M Dashboard"),tr("대시보드를 시작하지 못했습니다."));
  }
}
void lmcCore::handleManagement(const QString& peer, const QString& action, const QString& nonce, const QByteArray& proof, const QByteArray& payload, quint64 generation, bool self) {
  if(!pMessaging->localUser || (action != "management-read" && action != "management-write"))
    return;
  const auto local = pMessaging->localUser->id;
  QByteArray key;
  auto reply = [this, peer, local, action, nonce, generation, self](const QByteArray& key, const QJsonObject& result) {if(self){auto localResult=result;localResult["transport"]="local";if(m_management)m_management->result(peer,generation,localResult);return;}if(!allowedRemotePeer(peer))return;XmlMessage response;response.addData("adminnonce",nonce);response.addData("adminsnapshot",QString::fromLatin1(AdminAuth::seal(key,AdminAuth::context(peer,local,action+"/reply",nonce),QJsonDocument(result).toJson(QJsonDocument::Compact)).toBase64()));QString target=peer;sendMessage(MT_AdminDiagnosticsReply,&target,&response); };
  if(!m_adminAuth.authorize(peer, local, action, nonce, proof, &key)) {
    reply({}, {{"ok", false}, {"message", tr("대상 PC 관리자 인증 실패")}});
    return;
  }
  QJsonObject command;
  QString controller;
  const auto context = AdminAuth::context(peer, local, action + "/request", nonce);
  if(payload.size() > 24000 || !ManagementAccess::verify(context, AdminAuth::open(key, context, payload), &command, &controller)) {
    reply(key, {{"ok", false}, {"message", tr("요청 서명 또는 암호화 검증 실패")}});
    return;
  }
  const auto op = command.value("op").toString();
  if((action == "management-read") != ManagementAccess::readOperation(op)) {
    reply(key, {{"ok", false}, {"message", tr("조회·변경 목적 불일치")}});
    return;
  }
  if(m_managementBusy) {
    reply(key, {{"ok", false}, {"message", tr("대상 PC에서 다른 관리 작업이 진행 중입니다.")}});
    return;
  }
  if(op == "enroll" || !ManagementAccess::permitted("write", op) || (!self && !allowedAdminRequester(peer))) {
    reply(key, {{"ok", false}, {"message", tr("허용되지 않은 관리 요청입니다. 등록 승인 없이 212 관리자 PC의 비밀번호 인증을 사용합니다.")}});
    return;
  }
  QJsonObject workerContext;
  if(op == "stability") {
    const auto connection=pMessaging->connectionDiagnostics();
    auto report=TerminationDiagnostics::stability();
    report["load"]=connection.value("그룹 불러오기");
    report["save"]=connection.value("그룹 저장 및 백업");
    const auto path=StdLocation::groupFile();
    RosterFile check;
    const bool original=check.read(path,true);
    const bool backup=check.read(path+".bak",false);
    report["primaryOk"]=original;
    report["backupOk"]=backup;
    report["same"]=original && backup && RosterFile::bytes(path)==RosterFile::bytes(path+".bak");
    if(!command.value("probe").toBool()) {
      AdminAudit::record("management","read","stability");
      reply(key,{{"ok",true},{"op",op},{"report",report}});
      return;
    }
    workerContext["report"]=report;
    workerContext["session"]=TerminationDiagnostics::observerSession();
    AdminAudit::record("management","read","stability-probe");
  }
  if(op == "remote-health") {
    reply(key, {{"ok", true}, {"op", op}, {"report", TerminationDiagnostics::remoteReport(peer)}});
    return;
  }
  // Cancellation can affect only the pending shutdown scheduled by this controller in this app run.
  if(op == "cancel-power" && ((!self && m_powerController != controller) || m_powerController.isEmpty() || m_powerUntil < QDateTime::currentDateTimeUtc())) {
    reply(key, {{"ok", false}, {"message", tr("이 관리 PC가 등록한 유효한 예약이 없습니다.")}});
    return;
  }
  if((op == "restart" || op == "shutdown") && !m_powerController.isEmpty() && m_powerUntil > QDateTime::currentDateTimeUtc()) {
    reply(key, {{"ok", false}, {"message", tr("이 메신저의 기존 예약을 먼저 취소하십시오.")}});
    return;
  }
  if(op == "update" && m_updateLaunching) {
    reply(key, {{"ok", false}, {"message", tr("설치 실행 또는 설치 프로세스가 진행 중입니다.")}});
    return;
  }
  if(op=="credential-read"){const auto secret=AdminAuth::managedPassword();reply(key,{{"ok",!secret.isEmpty()},{"op",op},{"password",secret},{"message",secret.isEmpty()?tr("기존 비밀번호는 검증값만 있어 원문 조회가 불가능합니다. 새 비밀번호로 변경하십시오."):tr("대상 PC 비밀번호를 조회했습니다.")}});return;}
  if(op=="credential-write"){const auto secret=command.value("newPassword").toString();const bool saved=AdminAuth::replaceManagedPassword(secret);AdminAudit::record("admin-credential",saved?"changed":"failure","Administrator credential rotation requested by actual 212 endpoint");reply(key,{{"ok",saved},{"op",op},{"password",saved?secret:QString()},{"message",saved?tr("대상 PC 비밀번호를 변경했습니다."):tr("비밀번호 변경 실패: 12자 이상 및 설정 저장 권한을 확인하십시오.")}});return;}
  if(op == "audit")
    workerContext["audit"] = AdminAudit::recent();
  if(op == "updates" || op == "update") {
    QJsonArray candidates;
    for(const auto& value : m_receivedInstallers) {
      const auto entry = value.toObject();
      if(entry.value("sender").toString() != peer)
        continue;
      auto safe = entry;
      safe.remove("sender");
      candidates.append(safe);
      if(entry.value("token") == command.value("candidate"))
        workerContext["installer"] = entry;
    }
    workerContext["updates"] = candidates;
    if(op == "update" && workerContext.value("installer").toObject().isEmpty()) {
      reply(key, {{"ok", false}, {"message", tr("이 요청 PC가 전송 완료한 설치 파일이 아닙니다.")}});
      return;
    }
  }
  m_managementBusy = true;
  const auto localAddress = pMessaging->connectedLocalAddress(peer), peerAddress = pMessaging->connectedPeerAddress(peer);
  auto* watcher = new QFutureWatcher<QJsonObject>(this);
  connect(watcher, &QFutureWatcher<QJsonObject>::finished, this, [this, watcher, peer, local, controller, command, op, reply, key, self, peerAddress, commandSession=workerContext.value("session").toString()] {
    m_managementBusy = false;
    QScopedValueRollback<bool> busy(m_managementBusy, true);
    auto data = watcher->result();
    if(op=="agent-scan" && data.value("ok").toBool())data["state"]=AiAgentBlocker::instance()->managementSnapshot();
    watcher->deleteLater();
    if(!pMessaging->localUser || pMessaging->localUser->id != local)
      return;
    // Recheck the actual administrator socket after asynchronous collection.
    if(!self && !allowedAdminRequester(peer)) {
      AdminAudit::record("management", "revoked-during-work", "actor=" + controller.left(16) + " op=" + op + " result=" + data.value("message").toString());
      reply(key, {{"ok", false}, {"message", tr("처리 중 관리 PC의 내부망 연결 조건이 변경되었습니다. 작업이 이미 실행되었을 수 있으므로 대상 PC 이력을 확인하십시오.")}});
      return;
    }
    if(op=="stability" && data.value("ok").toBool()) {
      auto report=data.value("report").toObject();
      report["pidAfter"]=double(QCoreApplication::applicationPid());
      report["sameSession"]=TerminationDiagnostics::observerSession()==commandSession;
      data["report"]=report;
      if(!self) data["echoToken"]=pMessaging->armStabilityEcho(peer);
    }
    const auto staged = data.take("stagedPath").toString();
    QString launch;
    if(!staged.isEmpty()) {
      if(!self && !allowedRemotePeer(peer))
        return;
      const bool consent = plainQuestion(pMainWindow, tr("메신저 업데이트 설치 승인"), tr("관리 PC %1에서 전달한 %2 파일을 설치하시겠습니까?\nSHA-256: %3\nWindows 권한 승인이 필요하며 메신저가 종료될 수 있습니다.").arg(peer, QFileInfo(staged).fileName(), command.value("sha256").toString()), QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes;
      if(consent && (self || allowedRemotePeer(peer)) && (self || allowedAdminRequester(peer))) {
        launch = staged;
        data["message"] = tr("대상 사용자가 설치 요청을 승인했습니다. 실행을 예약했으며 설치 완료는 재접속 후 버전으로 확인하십시오.");
      } else {
        data["ok"] = false;
        data["message"] = tr("대상 사용자가 설치를 취소했습니다.");
        QFile::remove(staged);
      }
    }
    if(data.value("ok").toBool() && (op == "restart" || op == "shutdown")) {
      m_powerController = controller;
      m_powerUntil = QDateTime::currentDateTimeUtc().addSecs(command.value("delay").toInt());
      lmcSettings settings;
      settings.setValue("Management/PendingPower", QJsonDocument(QJsonObject{{"controller", controller}, {"op", op}, {"until", m_powerUntil.toString(Qt::ISODateWithMs)}}).toJson(QJsonDocument::Compact));
      settings.sync();
      showPowerNotice(controller, op, command.value("delay").toInt());
    } else if(data.value("ok").toBool() && op == "cancel-power") {
      m_powerController.clear();
      lmcSettings settings;
      settings.remove("Management/PendingPower");
      settings.sync();
    }
    AdminAudit::record("management", data.value("ok").toBool() ? "accepted" : "failed", "actor=" + controller.left(16) + " peer=" + peer.left(24) + " ip=" + peerAddress.toString() + " op=" + op + " " + data.value("message").toString());
    while(QJsonDocument(data).toJson(QJsonDocument::Compact).size() > 190 * 1024) {
      auto rows = data.value("rows").toArray();
      if(rows.isEmpty()) {
        data = {{"ok", false}, {"op", op}, {"message", tr("응답 크기 제한 초과")}};
        break;
      }
      rows.removeLast();
      data["rows"] = rows;
      data["truncated"] = true;
    }
    reply(key, data);
    if(!launch.isEmpty()) {
      m_updateLaunching = true;
      const auto expected = command.value("sha256").toString();
      QTimer::singleShot(1500, this, [this, launch, expected, peer, controller, self] {
        if((!self && (!allowedRemotePeer(peer) || !allowedAdminRequester(peer))) || ManagedPc::installerHash(launch) != expected || !ManagedPc::verifiedInstallerProduct(launch)) {
          m_updateLaunching = false;
          QFile::remove(launch);
          AdminAudit::record("management-update", "cancelled", "Installer launch cancelled: access, network or approved file changed");
          return;
        }
#ifdef Q_OS_WIN
        SHELLEXECUTEINFOW execute{};
        execute.cbSize = sizeof(execute);
        execute.fMask = SEE_MASK_NOCLOSEPROCESS;
        execute.lpVerb = L"runas";
        execute.lpFile = reinterpret_cast<LPCWSTR>(launch.utf16());
        execute.nShow = SW_SHOWNORMAL;
        const bool started = ShellExecuteExW(&execute) != FALSE;
        const DWORD launchError = GetLastError();
        if(started && execute.hProcess) {
          auto* observer = new QTimer(this);
          observer->setInterval(1000);
          connect(observer, &QTimer::timeout, this, [this, observer, process = execute.hProcess] {DWORD code=0;const bool observed=GetExitCodeProcess(process,&code)!=FALSE;const DWORD error=GetLastError();if(observed&&code==STILL_ACTIVE)return;CloseHandle(process);observer->stop();observer->deleteLater();m_updateLaunching=false;AdminAudit::record("management-update",observed?"installer-exited":"observation-failed",observed?QString("Installer exit code %1; verify version after reconnect").arg(code):QString("Installer exit observation failed, Windows error %1").arg(error)); });
          observer->start();
        } else {
          if(execute.hProcess)
            CloseHandle(execute.hProcess);
          m_updateLaunching = false;
        }
        AdminAudit::record("management-update", started ? "started" : "failed", started ? "Approved installer process started; completion unverified" : QString("Installer launch error %1").arg(launchError));
#else
      m_updateLaunching=false;AdminAudit::record("management-update","failed","Installer launch is Windows only");
#endif
      });
    }
  });
  const auto agentSpecs=op=="agent-scan"?AiAgentBlocker::specs():QList<AiAgentSpec>();
  watcher->setFuture(QtConcurrent::run([command, workerContext, self, localAddress, peerAddress, agentSpecs] {
    if(!self && (!RemoteAccess::allowedConnection(localAddress,peerAddress)||!RemoteAccess::activeLocalAddress(localAddress)))
      return QJsonObject{{"ok",false},{"message","내부망 연결 조건이 변경되어 작업을 중단했습니다."}};
    if(!self && !InstalledPrograms::allowedRequester(peerAddress))
      return QJsonObject{{"ok",false},{"message","관리 권한이 변경되어 작업을 중단했습니다."}};
    if(command.value("op")=="stability") {
      const auto probe=TerminationDiagnostics::checkObserver(workerContext.value("session").toString());
      return QJsonObject{{"ok",true},{"op","stability"},{"report",workerContext.value("report")},
                         {"probe",probe},{"message",probe.value("detail")}};
    }
    if(command.value("op").toString()=="agent-scan") return AgentDailyMonitor::inspectNow(agentSpecs);
    return ManagedPc::execute(command,workerContext);
  }));
}
bool lmcCore::controllerAuthorized(const QString& peer, const QString& action, const QString& nonce, const QByteArray& key, const QByteArray& packet, const QByteArray& payload, QString* matchedController) {
  if(!pMessaging->localUser || packet.size() > 24000)
    return false;
  const auto context = AdminAuth::context(peer, pMessaging->localUser->id, action + "/controller", nonce);
  QJsonObject command;
  QString controller;
  const bool verified = ManagementAccess::verify(context, AdminAuth::open(key, context, packet), &command, &controller) && command.value("op").toString() == action &&
                        command.value("payloadHash").toString() == QString::fromLatin1(QCryptographicHash::hash(payload, QCryptographicHash::Sha256).toHex());
  const bool allowed = verified && allowedAdminRequester(peer) && ManagementAccess::permittedAction("write", action);
  AdminAudit::record("management-access", allowed ? "authorized" : "denied", "actor=" + controller.left(16) + " peer=" + peer.left(24) + " action=" + action);
  if(verified && allowed && action == "remote")
    m_remoteController = controller;
  if(verified && allowed && matchedController)
    *matchedController = controller;
  return verified && allowed;
}
void lmcCore::showPowerNotice(const QString& controller, const QString& operation, int seconds) {
  const auto until = m_powerUntil;
  auto* notice = new QMessageBox(QMessageBox::Warning, tr("관리자가 예약한 PC 작업"), tr("메신저에 %1 예약이 기록되어 있습니다 (예정 시각까지 약 %2초). 작업을 저장하십시오. 메신저를 닫아도 Windows 예약은 계속될 수 있습니다.\n취소 버튼은 이 메신저가 등록한 예약만 취소합니다.").arg(operation == "restart" ? tr("재부팅") : tr("종료")).arg(qMax(0, seconds)), QMessageBox::Cancel | QMessageBox::Ok, pMainWindow);
  notice->setAttribute(Qt::WA_DeleteOnClose);
  notice->setModal(false);
  connect(notice, &QMessageBox::finished, this, [this, controller, until](int button) {
    if(button != QMessageBox::Cancel || m_powerController != controller || m_powerUntil != until || m_powerUntil <= QDateTime::currentDateTimeUtc())
      return;
    const auto result = ManagedPc::execute({{"op", "cancel-power"}});
    if(result.value("ok").toBool()) {
      m_powerController.clear();
      lmcSettings settings;
      settings.remove("Management/PendingPower");
      settings.sync();
    }
    AdminAudit::record("management-power", "local-cancel", result.value("message").toString());
    QMessageBox::information(pMainWindow, tr("예약 취소 결과"), result.value("message").toString());
  });
  notice->show();
}

bool lmcCore::adminViewCurrent(const QString& target, const QString& action, quint64 generation) const {
  if(action=="diagnostics" || action.startsWith("agents-"))
    return m_management && m_management->auxiliaryCurrent(target,generation);
  if(action.startsWith("management-"))
    return m_management && m_management->pending(target, generation);
  if(action == "installed-programs")
    return m_management && m_management->programsView()->pending(target, generation);
  return true;
}

void lmcCore::clearAdminCredentials() {
  m_consolePassword.fill(QChar(0));m_consolePassword.clear();
  for(auto it=m_targetPasswords.begin();it!=m_targetPasswords.end();++it)it.value().fill(QChar(0));m_targetPasswords.clear();
  for(auto it=m_adminRequests.begin();it!=m_adminRequests.end();++it){it->password.fill(QChar(0));it->key.fill(0);}m_adminRequests.clear();
  pendingRemoteRequests.clear();
  closeRemoteViewers(remoteViewerWindows);
}
