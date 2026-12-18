// SPDX-License-Identifier: GPL-3.0-or-later
#include "lmc.h"
#include "security/agentdailymonitor.h"
#include "security/adminaudit.h"
#include "security/remoteaccess.h"
#include <QJsonDocument>

void lmcCore::flushAgentDailyReports() {
  if(!m_agentDaily || !m_agentDaily->running() || !pMessaging->localUser || QDateTime::currentDateTimeUtc() < m_dailyNextSend) return;
  const auto queue = AgentDailyMonitor::pending();
  if(queue.isEmpty()) return;
  const auto report = queue.first().toObject();
  const auto id = report.value("id").toString();
  const auto day=QDate::fromString(report.value("day").toString(),Qt::ISODate);
  if(!AgentDailyMonitor::validReport(report) || day<QDateTime::currentDateTimeUtc().toOffsetFromUtc(9*3600).date().addDays(-30)) { AgentDailyMonitor::acknowledge(id); QTimer::singleShot(1000,this,&lmcCore::flushAgentDailyReports); return; }
  if(AdminViewSession::isDesignatedPc()) {
    const auto local = *pMessaging->localUser;
    const int saved = AgentDailyMonitor::receive(local.id, local.name, "192.168.10.212", report);
    if(saved >= 0) {
      AgentDailyMonitor::acknowledge(id);
      if(saved == 1) showTrayMessage(TM_Connection, tr("이 PC의 일일 검사: %1. 관리자 PC 관리 → AI 검사 알림에서 확인하십시오. 참고용 감지는 AI 사용 확정이나 자동 차단을 뜻하지 않습니다.").arg(AgentDailyMonitor::reportSummary(report)), tr("AI 일일 검사 결과"), AgentDailyMonitor::hasNonReferenceMatches(report)?TMI_Warning:TMI_Info);
    }
    return;
  }
  for(const auto& user : pMessaging->userList) {
    const auto local = pMessaging->connectedLocalAddress(user.id), peer = pMessaging->connectedPeerAddress(user.id);
    if(!RemoteAccess::activeLocalAddress(local) || !AgentDailyMonitor::allowedRoute(local, peer, false)) continue;
    XmlMessage message;
    message.addData("agentdaily", QString::fromUtf8(QJsonDocument(report).toJson(QJsonDocument::Compact)));
    QString target = user.id;
    sendMessage(MT_AgentDailyAlert, &target, &message);
    m_dailyNextSend = QDateTime::currentDateTimeUtc().addSecs(60);
    return; // The outbox remains until the actual 212 endpoint acknowledges this report ID.
  }
}
void lmcCore::processAgentDailyMessage(MessageType type, QString* peer, XmlMessage* message) {
  if(!peer || !message || !pMessaging->localUser) return;
  auto* user = pMessaging->getUser(peer);
  if(!user) return;
  const auto localAddress = pMessaging->connectedLocalAddress(*peer), peerAddress = pMessaging->connectedPeerAddress(*peer);
  if(!RemoteAccess::activeLocalAddress(localAddress)) return;
  if(type == MT_AgentDailyAck) {
    if(!AgentDailyMonitor::allowedRoute(localAddress, peerAddress, false)) return;
    if(AgentDailyMonitor::acknowledge(message->data("agentdailyid"))) {
      AdminAudit::record("agent-daily", "delivered", "Daily discovery report acknowledged by 192.168.10.212");
      m_dailyNextSend = {};
      QTimer::singleShot(1000, this, &lmcCore::flushAgentDailyReports);
    }
    return;
  }
  if(type != MT_AgentDailyAlert || !AdminViewSession::isDesignatedPc() ||
     !AgentDailyMonitor::allowedRoute(localAddress, peerAddress, true) || message->data("agentdaily").size() > 16 * 1024) return;
  const auto report = QJsonDocument::fromJson(message->data("agentdaily").toUtf8()).object();
  if(report.value("kind").toString("daily")!="daily")return; // Manual reports are accepted only as authenticated query replies.
  const auto when = QDate::fromString(report.value("day").toString(), Qt::ISODate);
  const auto today = QDateTime::currentDateTimeUtc().toOffsetFromUtc(9 * 3600).date();
  if(!when.isValid() || when > today || when < today.addDays(-30)) return;
  const int saved = AgentDailyMonitor::receive(*peer, user->name, peerAddress.toString(), report);
  if(saved < 0) return;
  XmlMessage ack; ack.addData("agentdailyid", report.value("id").toString());
  sendMessage(MT_AgentDailyAck, peer, &ack);
  if(saved == 0) return;
  AdminAudit::record("agent-daily", "received", "Daily discovery report from " + peerAddress.toString());
  if(m_management) m_management->refreshDailyReports();
  showTrayMessage(TM_Connection,tr("%1 (%2)의 일일 검사: %3.\n관리자 PC 관리 → AI 검사 알림에서 확인하십시오. 참고용 감지는 AI 사용 확정이나 자동 차단을 뜻하지 않습니다.").arg(user->name.left(60),peerAddress.toString(),AgentDailyMonitor::reportSummary(report)),tr("AI 일일 검사 결과 (대상 PC 보고)"),AgentDailyMonitor::hasNonReferenceMatches(report)?TMI_Warning:TMI_Info);
}
