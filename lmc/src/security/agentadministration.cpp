// SPDX-License-Identifier: GPL-3.0-or-later
#include "agentadministration.h"
#include "aiagentblocker.h"
#include "adminaudit.h"
#include <QJsonDocument>

QByteArray administerAgents(AdminAuth& auth, const QString& requester, const QString& target,
    const QString& action, const QString& nonce, const QByteArray& proof, const QByteArray& payload, const std::function<bool(const QByteArray&)>& gate) {
  if(action != "agents-read" && action != "agents-write") return {};
  QByteArray key;
  if(!auth.authorize(requester, target, action, nonce, proof, &key)) {
    AdminAudit::record("admin", "denied", "AI agent management authentication failed");
    return {};
  }
  if(gate && !gate(key)) return {};
  auto* blocker = AiAgentBlocker::instance();
  QJsonObject result;
  if(action == "agents-read") {
    result = {{"ok", true}, {"state", blocker->managementSnapshot()}, {"message", QStringLiteral("대상 PC의 현재 설정을 조회했습니다.")}};
    AdminAudit::record("agents", "read", "Authenticated AI agent settings query");
  } else {
    const auto body = payload.size() <= 16384 ? AdminAuth::open(key,
        AdminAuth::context(requester, target, action + "/request", nonce), payload) : QByteArray();
    const auto command = QJsonDocument::fromJson(body).object();
    if(command.isEmpty()) {
      result = {{"ok", false}, {"state", blocker->managementSnapshot()}, {"message", QStringLiteral("요청 검증 실패: 변경하지 않았습니다.")}};
    } else result = blocker->applyManagementCommand(command);
    AdminAudit::record("agents", result.value("ok").toBool() ? "configuration" : "failure",
        "Authenticated AI agent change by " + requester.left(128) + " op=" + command.value("op").toString().left(16) +
        " key=" + command.value("key").toString().left(64) +
        (command.value("allowed").isBool() ? (command.value("allowed").toBool() ? " allowed=true" : " allowed=false") : "") + ": " +
        result.value("message").toString().left(300));
  }
  return AdminAuth::seal(key, AdminAuth::context(requester, target, action + "/reply", nonce),
      QJsonDocument(result).toJson(QJsonDocument::Compact));
}
