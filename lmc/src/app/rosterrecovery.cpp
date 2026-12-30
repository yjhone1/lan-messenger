// SPDX-License-Identifier: GPL-3.0-or-later
#include "rosterrecovery.h"
#include "core/settings.h"
#include "security/adminaudit.h"
#include <QDateTime>
#include <QJsonDocument>
#include <QTemporaryDir>

namespace {
QString nowUtc() { return QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs); }
QString counts(const QJsonObject& stats) {
  return QString("발견 %1명 · 그룹 배치 %2명 · 미배정 %3명")
      .arg(stats.value("표시 대상 인원").toInt()).arg(stats.value("그룹 배치 인원").toInt())
      .arg(stats.value("그룹에 없는 인원").toInt());
}
}

RosterRecovery::RosterRecovery(Mode mode):m_mode(mode) {
  if(mode==Mode::Simulation) return;
  lmcSettings settings;
  readStatistics(settings);
  settings.beginGroup("EmptyRoster");
  for(const char* key:{"점검 UTC","진단","재검색 UTC","재발견 UTC"})
    if(settings.contains(key)) m_empty[key]=settings.value(key).toString().left(160);
  settings.endGroup();
  if(m_last.value("결과").toString()=="재검색 후 확인 중")
    finish("확인 중단 · 메신저 재시작",{});
}

QJsonObject RosterRecovery::diagnostics() const {
  return {{"성공",m_success},{"실패",m_failure},{"중단",m_interrupted},
          {"이력",m_history},{"최근 0명 점검",m_empty}};
}

QString RosterRecovery::listStatus(const QJsonObject& snapshot) {
  const int found=snapshot.value("표시 대상 인원").toInt(-1);
  const int placed=snapshot.value("그룹 배치 인원").toInt(-1);
  if(found<0 || placed<0) return "미확인 · 목록 자료 없음";
  if(found!=placed || snapshot.value("목록 불일치").toBool()) {
    const int missing=snapshot.value("그룹에 없는 인원").toInt(qMax(0,found-placed));
    return missing>0 ? QString("비정상 · 그룹에서 %1명 누락 · 목록 복구 필요").arg(missing)
                     : QStringLiteral("비정상 · 그룹 배치 불일치 · 목록 복구 필요");
  }
  const auto detail=snapshot.value("목록 점검").toString();
  if(!found) {
    const bool blocked=detail.contains("수신 불가");
    return (blocked ? QStringLiteral("비정상 · ") : QStringLiteral("미확인 · "))+
        QStringLiteral("발견 0명 · ")+(detail.isEmpty()?QStringLiteral("통신 상태 확인"):detail);
  }
  if(!snapshot.value("목록 불일치").isBool()) return "미확인 · 그룹 일치 여부 확인 필요";
  const int shown=snapshot.value("현재 펼친 목록 인원").toInt(placed);
  if(shown>=0 && shown<placed) return QString("확인 필요 · %1명 숨김 · 접힌 그룹 확인").arg(placed-shown);
  return QString("정상 · 발견 %1명 모두 그룹에 배치").arg(found);
}

QString RosterRecovery::emptyStatus(const QJsonObject& network) {
  if(network.value("현재IP").toString().isEmpty() || network.value("현재어댑터").toString().isEmpty())
    return "통신 이상 · 어댑터 또는 IP 미확인";
  const bool udp=network.value("실제UDP").toObject().value("수신소켓바인딩").toBool();
  const bool tcp=network.value("실제TCP수신포트").toInt()>0;
  if(!udp && !tcp) return "통신 이상 · UDP 및 TCP 수신 불가";
  if(!udp) return "통신 이상 · UDP 수신 불가";
  if(!tcp) return "통신 이상 · TCP 수신 불가";
  if(network.value("인식한사용자수").toInt()>0) return "표시 대상 없음 · 오프라인 상태 사용자 확인";
  const auto last=QDateTime::fromString(network.value("마지막검색신호_UTC").toString(),Qt::ISODate);
  const auto age=last.secsTo(QDateTime::currentDateTimeUtc());
  return last.isValid() && age>=0 && age<=60
      ? "수신 포트 열림 · 최근 검색 신호 수신, 대화 상대 미발견"
      : "수신 포트 열림 · 최근 1분 검색 신호 없음, 상대 실행 및 네트워크 확인";
}

QString RosterRecovery::emptyDetails(const QJsonObject& network) {
  const auto adapter=network.value("현재어댑터").toString();
  const auto ip=network.value("현재IP").toString();
  const auto udp=network.value("실제UDP").toObject();
  const int tcp=network.value("실제TCP수신포트").toInt();
  const bool bound=udp.value("수신소켓바인딩").toBool();
  const auto last=QDateTime::fromString(network.value("마지막검색신호_UTC").toString(),Qt::ISODate);
  QStringList lines;
  lines << "통신 점검" << emptyStatus(network) << "";
  lines << "네트워크 어댑터 · "+(adapter.isEmpty()?QStringLiteral("미확인"):adapter)
        << "IP 주소 · "+(ip.isEmpty()?QStringLiteral("미확인"):ip);
  for(const auto& protocol:QStringList{"UDP","TCP"}) {
    const bool listening=protocol=="UDP"?bound:tcp>0;
    const auto info=network.value(protocol+"포트점검").toObject();
    if(listening) {
      const int port=protocol=="UDP"?udp.value("수신소켓포트").toInt():tcp;
      lines << protocol+" · 수신 중"+(port>0?QString(" (%1)").arg(port):QString());
    } else {
      lines << protocol+" · "+info.value("현재 상태").toString("수신 불가");
      if(info.value("현재 상태").toString()=="자동 재시도 중" && !info.contains("복구 UTC") && info.contains("오류 구분"))
        lines << QString("  %1번 · %2").arg(info.value("오류 포트").toInt()).arg(info.value("오류 구분").toString());
    }
  }
  lines << "마지막 검색 신호 · "+(last.isValid()?last.toLocalTime().toString("yyyy-MM-dd HH:mm:ss"):QStringLiteral("이번 실행 중 수신 기록 없음")) << "";
  if(adapter.isEmpty() || ip.isEmpty()) lines << "유선 또는 Wi-Fi 연결과 IP 할당 상태를 확인하세요.";
  else if(!bound || !tcp) lines << "수신 포트 상태를 확인하세요. 메신저가 자동으로 다시 연결을 시도합니다.";
  else if(network.value("인식한사용자수").toInt()>0) lines << "오프라인 상태의 사용자는 이 목록에 표시되지 않습니다.";
  else lines << "정확한 미발견 원인은 확인되지 않았습니다. 상대 PC의 메신저 실행 여부와 양쪽의 네트워크 및 UDP 포트 설정을 확인하세요.";
  return lines.join('\n');
}

void RosterRecovery::saveEmpty() {
  if(m_mode==Mode::Simulation) return;
  lmcSettings settings;
  settings.beginGroup("EmptyRoster");
  settings.remove("");
  for(auto it=m_empty.begin();it!=m_empty.end();++it) settings.setValue(it.key(),it.value().toString());
  settings.endGroup();
  settings.sync();
}

void RosterRecovery::monitorEmpty(bool empty,const QJsonObject& network,const std::function<void()>& rediscover) {
  if(!empty) {
    m_emptyDelay.invalidate();
    if(!m_empty.isEmpty() && !m_empty.contains("재발견 UTC")) {
      m_empty["재발견 UTC"]=nowUtc();
      saveEmpty();
    }
    return;
  }
  // Let normal startup discovery finish before recording an empty roster.
  if(!m_emptyDelay.isValid()) m_emptyDelay.start();
  const bool ready=network.value("실제TCP수신포트").toInt()>0 &&
      network.value("실제UDP").toObject().value("수신소켓바인딩").toBool() &&
      !network.value("현재IP").toString().isEmpty() && !network.value("현재어댑터").toString().isEmpty();
  if(ready && m_emptyDelay.elapsed()<10000) return;
  const auto status=emptyStatus(network);
  const bool changed=m_empty.contains("재발견 UTC") || m_empty.value("진단").toString()!=status;
  // The caller already checked visible contacts. Cached offline users still count in userList.
  const bool search=ready &&
      (!m_lastSearch.isValid() || m_lastSearch.elapsed()>=60000);
  if(!changed && !search) return;
  if(m_empty.contains("재발견 UTC")) m_empty={};
  m_empty["점검 UTC"]=nowUtc();
  m_empty["진단"]=status;
  if(search) {
    m_lastSearch.start();
    m_empty["재검색 UTC"]=nowUtc();
    rediscover();
  }
  saveEmpty();
}

void RosterRecovery::save() {
  if(m_mode==Mode::Simulation) return;
  lmcSettings settings;
  writeStatistics(settings);
}

void RosterRecovery::readStatistics(QSettings& settings) {
  settings.beginGroup("RosterRecovery");
  for(const char* key:{"오류 UTC","오류 구분","복구 전","복구 후","결과","점검 UTC"}) {
    if(settings.contains(key)) m_last[key]=settings.value(key).toString().left(120);
  }
  m_success=qMax(0,settings.value("success").toInt());
  m_failure=qMax(0,settings.value("failure").toInt());
  m_interrupted=qMax(0,settings.value("interrupted").toInt());
  const auto history=QJsonDocument::fromJson(settings.value("history").toByteArray()).array();
  for(const auto& entry:history) {
    QJsonObject row;
    for(const char* key:{"오류 UTC","오류 구분","복구 전","복구 후","결과","점검 UTC"})
      if(entry.toObject().contains(key)) row[key]=entry.toObject().value(key).toString().left(120);
    if(!row.isEmpty()) m_history.append(row);
    if(m_history.size()==20) break;
  }
  settings.endGroup();
}

void RosterRecovery::writeStatistics(QSettings& settings) const {
  settings.beginGroup("RosterRecovery");
  settings.remove("");
  settings.setValue("success",m_success);
  settings.setValue("failure",m_failure);
  settings.setValue("interrupted",m_interrupted);
  settings.setValue("history",QJsonDocument(m_history).toJson(QJsonDocument::Compact));
  for(auto it=m_last.begin();it!=m_last.end();++it) settings.setValue(it.key(),it.value().toString());
  settings.endGroup();
  settings.sync();
}

bool RosterRecovery::verifyStatisticsStorage() {
  QTemporaryDir dir;
  if(!dir.isValid()) return false;
  const auto path=dir.filePath("trial.ini");
  RosterRecovery source(Mode::Simulation);
  const QJsonObject missing{{"표시 대상 인원",3},{"그룹 배치 인원",2},{"목록 불일치",true}};
  const QJsonObject complete{{"표시 대상 인원",3},{"그룹 배치 인원",3},{"목록 불일치",false}};
  // Keep failure last because it starts the real recovery cooldown.
  for(int i=0;i<4;++i) {
    source.check(missing,true,[]{});
    source.check(missing,true,[]{});
    if(i==2) source.interrupt();
    else source.check(i==3?missing:complete,true,[]{});
  }
  {
    QSettings output(path,QSettings::IniFormat);
    source.writeStatistics(output);
    if(output.status()!=QSettings::NoError) return false;
  }
  QSettings input(path,QSettings::IniFormat);
  RosterRecovery restored(Mode::Simulation);
  restored.readStatistics(input);
  return input.status()==QSettings::NoError && restored.m_success==2 &&
      restored.m_failure==1 && restored.m_interrupted==1 && restored.m_history.size()==4 &&
      restored.diagnostics()==source.diagnostics() && restored.report()==source.report();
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
  const bool failed=stats.value("목록 불일치").toBool();
  if(stats.isEmpty()) ++m_interrupted;
  else if(failed) ++m_failure;
  else ++m_success;
  m_history.prepend(m_last);
  if(m_history.size()>20) m_history.removeLast();
  save();
  if(failed) m_cooldown.start();
  if(m_mode==Mode::Live) AdminAudit::record("roster",stats.isEmpty()?"interrupted":failed?"failure":"success",
                     result+" · "+m_last.value("복구 후").toString());
}

void RosterRecovery::check(const QJsonObject& stats,bool connected,const std::function<void()>& repair) {
  if(!connected) { interrupt(); return; }
  const bool mismatch=stats.value("목록 불일치").toBool();
  if(m_verifying) {
    if(stats.value("표시 대상 인원").toInt(-1)==0 && stats.value("그룹 배치 인원").toInt(-1)==0) {
      finish("확인 중단 · 재검색 후 표시 대상 없음",{});
      return;
    }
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
  if(m_mode==Mode::Live) AdminAudit::record("roster","error",reason+" · "+counts(stats)+" · 자동 복구 및 다시 검색");
  repair();
}
