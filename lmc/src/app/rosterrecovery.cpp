// SPDX-License-Identifier: GPL-3.0-or-later
#include "rosterrecovery.h"
#include "core/settings.h"
#include "security/adminaudit.h"
#include <QDateTime>

namespace {
QString nowUtc() { return QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs); }
QString counts(const QJsonObject& stats) {
  return QString("발견 %1명 · 그룹 배치 %2명 · 미배정 %3명")
      .arg(stats.value("표시 대상 인원").toInt()).arg(stats.value("그룹 배치 인원").toInt())
      .arg(stats.value("그룹에 없는 인원").toInt());
}
}

RosterRecovery::RosterRecovery() {
  lmcSettings settings;
  settings.beginGroup("RosterRecovery");
  for(const char* key:{"오류 UTC","오류 구분","복구 전","복구 후","결과","점검 UTC"}) {
    if(settings.contains(key)) m_last[key]=settings.value(key).toString().left(120);
  }
  if(m_last.value("결과").toString()=="재검색 후 확인 중")
    finish("확인 중단 · 메신저 재시작",{});
}

void RosterRecovery::save() {
  lmcSettings settings;
  settings.beginGroup("RosterRecovery");
  settings.remove("");
  for(auto it=m_last.begin();it!=m_last.end();++it) settings.setValue(it.key(),it.value().toString());
  settings.endGroup();
  settings.sync();
}

void RosterRecovery::interrupt() {
  m_suspect=false;
  if(m_verifying) finish("확인 중단 · 연결 해제 또는 종료",{});
}

void RosterRecovery::finish(const QString& result,const QJsonObject& stats) {
  m_verifying=false;
  m_last["점검 UTC"]=nowUtc();
  m_last["결과"]=result;
  if(!stats.isEmpty()) m_last["복구 후"]=counts(stats);
  save();
  const bool failed=stats.value("목록 불일치").toBool();
  if(failed) m_cooldown.start();
  AdminAudit::record("roster",stats.isEmpty()?"interrupted":failed?"failure":"success",
                     result+" · "+m_last.value("복구 후").toString());
}

void RosterRecovery::check(const QJsonObject& stats,bool connected,const std::function<void()>& repair) {
  if(!connected) { interrupt(); return; }
  const bool mismatch=stats.value("목록 불일치").toBool();
  if(m_verifying) {
    finish(mismatch ? "자동 복구 실패 · 불일치 지속" : "자동 복구 성공 · 목록 일치",stats);
    return;
  }
  if(!mismatch) { m_suspect=false; return; }
  if(!m_suspect) { m_suspect=true; return; }
  if(m_cooldown.isValid() && m_cooldown.elapsed()<60000) return;
  m_suspect=false;
  m_verifying=true;
  const auto reason=stats.value("표시 대상 인원")!=stats.value("그룹 배치 인원")
      ? QStringLiteral("발견 인원과 그룹 배치 인원 불일치") : QStringLiteral("사용자 누락 또는 중복 배치");
  m_last={{"오류 UTC",nowUtc()},{"오류 구분",reason},{"복구 전",counts(stats)},{"결과","재검색 후 확인 중"}};
  save();
  AdminAudit::record("roster","error",reason+" · "+counts(stats)+" · 자동 복구 및 다시 검색");
  repair();
}
