// SPDX-License-Identifier: GPL-3.0-or-later
#include "lmc.h"
#include "security/managementaccess.h"
#include "security/managedpc.h"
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
void lmcCore::showManagement() {
  if(m_management) {
    m_management->show();
    m_management->raise();
    m_management->activateWindow();
    return;
  }
  if(!RemoteAccess::hasLocalNetwork()) {
    QMessageBox::warning(pMainWindow, tr("관리자 PC 관리"), tr("192.168.x.x 내부망에서만 관리 창을 열 수 있습니다."));
    return;
  }
  static QElapsedTimer failed;
  if(failed.isValid() && failed.elapsed() < 30000) {
    QMessageBox::warning(pMainWindow, tr("관리자 인증"), tr("인증 실패 후 30초 뒤 다시 시도하십시오."));
    return;
  }
  bool ok = false;
  auto password = QInputDialog::getText(pMainWindow, tr("관리자 PC 관리"), tr("이 PC에 설정된 관리자 비밀번호를 입력하십시오."), QLineEdit::Password, {}, &ok);
  if(!ok)
    return;
  const bool authorized = AdminAuth::verifyLocalPassword(password);
  password.fill(QChar(0));
  if(!authorized) {
    failed.start();
    QMessageBox::warning(pMainWindow, tr("관리자 인증"), tr("이 PC의 관리자 비밀번호를 설정하고 올바른 비밀번호를 입력하십시오."));
    return;
  }
  failed.invalidate();
  auto* dialog = new ManagementDialog(pMainWindow);
  m_management = dialog;
  auto refresh = [this, dialog] {auto peers=pMessaging->userList;if(pMessaging->localUser)peers.append(*pMessaging->localUser);dialog->setPeers(peers); };
  refresh();
  auto* roster = new QTimer(dialog);
  roster->setInterval(2000);
  connect(roster, &QTimer::timeout, dialog, refresh);
  roster->start(); // Existing in-memory contact list only; no remote collection.
  connect(dialog, &ManagementDialog::operationRequested, this, [this](const QString& target, quint64 generation, QJsonObject command) {command["viewGeneration"]=QString::number(generation);beginAdminAction(target,ManagementAccess::readOperation(command.value("op").toString())?"management-read":"management-write",command); });
  connect(dialog, &ManagementDialog::installedProgramsRequested, this, &lmcCore::requestInstalledPrograms);
  connect(dialog, &ManagementDialog::remoteRequested, this, [this](QString target) { startRemoteDesktop(&target); });
  connect(dialog, &ManagementDialog::agentsRequested, this, [this](QString target) { requestAgentManagement(&target); });
  connect(dialog, &ManagementDialog::diagnosticsRequested, this, [this](QString target) {XmlMessage request;request.addData(XN_QUERYOP,QueryOpNames[QO_Get]);sendMessage(MT_Query,&target,&request); });
  connect(dialog, &ManagementDialog::installerTransferRequested, this, [this](QString target, const QString& path) {if(!pMessaging->localUser || (target!=pMessaging->localUser->id && !allowedRemotePeer(target)))return;XmlMessage message;message.addData(XN_MODE,FileModeNames[FM_Send]);message.addData(XN_FILETYPE,FileTypeNames[FT_Normal]);message.addData(XN_FILEOP,FileOpNames[FO_Request]);message.addData(XN_FILEPATH,path);sendMessage(MT_File,&target,&message); });
  dialog->show();
}
void lmcCore::handleManagement(const QString& peer, const QString& action, const QString& nonce, const QByteArray& proof, const QByteArray& payload, quint64 generation, bool self) {
  if(!pMessaging->localUser || (action != "management-read" && action != "management-write"))
    return;
  const auto local = pMessaging->localUser->id;
  QByteArray key;
  auto reply = [this, peer, local, action, nonce, generation, self](const QByteArray& key, const QJsonObject& result) {if(self){if(m_management)m_management->result(peer,generation,result);return;}if(!allowedRemotePeer(peer))return;XmlMessage response;response.addData("adminnonce",nonce);response.addData("adminsnapshot",QString::fromLatin1(AdminAuth::seal(key,AdminAuth::context(peer,local,action+"/reply",nonce),QJsonDocument(result).toJson(QJsonDocument::Compact)).toBase64()));QString target=peer;sendMessage(MT_AdminDiagnosticsReply,&target,&response); };
  if(!m_adminAuth.authorize(peer, local, action, nonce, proof, &key)) {
    reply({}, {{"ok", false}, {"message", tr("대상 PC 관리자 인증 실패")}});
    return;
  }
  QJsonObject command;
  QString controller;
  const auto context = AdminAuth::context(peer, local, action + "/request", nonce);
  if(payload.size() > 24000 || !ManagementAccess::verify(context, AdminAuth::open(key, context, payload), &command, &controller)) {
    reply(key, {{"ok", false}, {"message", tr("관리 키 서명 또는 요청 검증 실패")}});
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
  if(op == "enroll") {
    m_managementBusy = true;
    const auto title = tr("관리 PC 등록 승인");
    const bool consent = plainQuestion(pMainWindow, title, tr("요청 PC 사용자 ID: %1\n관리 키 지문: %2\n이 PC에 대한 관리 키 등록을 승인하시겠습니까? 지문을 관리자와 대조하십시오.").arg(peer, controller), QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes;
    bool accepted = false;
    QString password;
    if(consent)
      password = QInputDialog::getText(pMainWindow, title, tr("승인을 위해 이 PC의 관리자 비밀번호를 직접 입력하십시오."), QLineEdit::Password, {}, &accepted);
    const bool valid = accepted && AdminAuth::verifyLocalPassword(password);
    password.fill(QChar(0));
    QString selected;
    if(valid)
      selected = QInputDialog::getItem(pMainWindow, title, tr("이 관리 키에 부여할 권한"), {tr("조회만 허용"), tr("조회·변경 허용")}, 0, false, &accepted);
    const bool ok = valid && accepted && (self || allowedRemotePeer(peer)) && ManagementAccess::setRole(controller, selected == tr("조회·변경 허용") ? "write" : "read");
    m_managementBusy = false;
    AdminAudit::record("management-access", ok ? "enrolled" : "denied", "Controller " + controller + " requester=" + peer.left(32));
    reply(key, {{"ok", ok}, {"op", op}, {"message", ok ? tr("대상 PC에서 관리 키와 권한을 등록했습니다.") : tr("대상 PC의 등록 승인이 취소되었거나 실패했습니다.")}});
    return;
  }
  if(!self && !ManagementAccess::permitted(ManagementAccess::role(controller), op)) {
    AdminAudit::record("management", "denied", "Controller " + controller.left(16) + " op=" + op.left(24));
    reply(key, {{"ok", false}, {"message", tr("등록되지 않은 관리 키 또는 권한 부족입니다. 대상 PC에 관리 키 등록을 신청하십시오.")}});
    return;
  }
  // Cancellation can affect only the pending shutdown scheduled by this controller in this app run.
  if(op == "cancel-power" && ((!self && m_powerController != controller) || m_powerController.isEmpty() || m_powerUntil < QDateTime::currentDateTimeUtc())) {
    reply(key, {{"ok", false}, {"message", tr("이 관리 키가 등록한 유효한 예약이 없습니다.")}});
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
  QJsonObject workerContext;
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
  connect(watcher, &QFutureWatcher<QJsonObject>::finished, this, [this, watcher, peer, local, controller, command, op, reply, key, self, peerAddress] {
    m_managementBusy = false;
    QScopedValueRollback<bool> busy(m_managementBusy, true);
    auto data = watcher->result();
    watcher->deleteLater();
    if(!pMessaging->localUser || pMessaging->localUser->id != local)
      return;
    // Revoke access immediately if the target administrator removed or downgraded the key during collection.
    if(!self && !ManagementAccess::permitted(ManagementAccess::role(controller), op)) {
      AdminAudit::record("management", "revoked-during-work", "actor=" + controller.left(16) + " op=" + op + " result=" + data.value("message").toString());
      reply(key, {{"ok", false}, {"message", tr("처리 중 관리 권한이 변경되었습니다. 작업이 이미 실행되었을 수 있으므로 대상 PC 이력을 확인하십시오.")}});
      return;
    }
    const auto staged = data.take("stagedPath").toString();
    QString launch;
    if(!staged.isEmpty()) {
      if(!self && !allowedRemotePeer(peer))
        return;
      const bool consent = plainQuestion(pMainWindow, tr("메신저 업데이트 설치 승인"), tr("관리 PC %1에서 전달한 %2 파일을 설치하시겠습니까?\nSHA-256: %3\nWindows 권한 승인이 필요하며 메신저가 종료될 수 있습니다.").arg(peer, QFileInfo(staged).fileName(), command.value("sha256").toString()), QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes;
      if(consent && (self || allowedRemotePeer(peer)) && (self || ManagementAccess::permitted(ManagementAccess::role(controller), "update"))) {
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
        if((!self && (!allowedRemotePeer(peer) || !ManagementAccess::permitted(ManagementAccess::role(controller), "update"))) || ManagedPc::installerHash(launch) != expected || !ManagedPc::verifiedInstallerProduct(launch)) {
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
  watcher->setFuture(QtConcurrent::run([command, workerContext, self, localAddress, peerAddress, controller] {if(!self && (!RemoteAccess::allowedConnection(localAddress,peerAddress)||!RemoteAccess::activeLocalAddress(localAddress)))return QJsonObject{{"ok",false},{"message","내부망 연결 조건이 변경되어 작업을 중단했습니다."}};if(!self && !ManagementAccess::permitted(ManagementAccess::role(controller),command.value("op").toString()))return QJsonObject{{"ok",false},{"message","관리 권한이 변경되어 작업을 중단했습니다."}};return ManagedPc::execute(command,workerContext); }));
}
bool lmcCore::controllerAuthorized(const QString& peer, const QString& action, const QString& nonce, const QByteArray& key, const QByteArray& packet, const QByteArray& payload, QString* matchedController) {
  if(!pMessaging->localUser || packet.size() > 24000)
    return false;
  const auto context = AdminAuth::context(peer, pMessaging->localUser->id, action + "/controller", nonce);
  QJsonObject command;
  QString controller;
  const bool verified = ManagementAccess::verify(context, AdminAuth::open(key, context, packet), &command, &controller) && command.value("op").toString() == action &&
                        command.value("payloadHash").toString() == QString::fromLatin1(QCryptographicHash::hash(payload, QCryptographicHash::Sha256).toHex());
  const auto role = verified ? ManagementAccess::role(controller) : QString();
  const bool allowed = ManagementAccess::permittedAction(role, action);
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
  if(action.startsWith("management-"))
    return m_management && m_management->pending(target, generation);
  if(action == "installed-programs")
    return (pUserInfoWindow && pUserInfoWindow->programsView()->pending(target, generation)) || (m_management && m_management->programsView()->pending(target, generation));
  return true;
}
