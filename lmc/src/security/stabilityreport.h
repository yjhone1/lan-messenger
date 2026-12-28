// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <QDateTime>
#include <QJsonObject>
#include <QStringList>

namespace StabilityReport {
inline QStringList headers() {
  return {"PC명","IP","상태","비정상 종료","자동 재실행","목록 복원","그룹 저장","백업",
          "현재 실행 시작","실행 시간","재실행 요청","요청 실패","점검 시각","상세"};
}
inline QString localTime(const QDateTime& time) {
  return time.toLocalTime().toString("yyyy-MM-dd HH:mm:ss");
}
inline QStringList cells(const QJsonObject& data,bool& error) {
  const auto r=data.value("report").toObject();
  const auto start=QDateTime::fromString(r.value("start").toString(),Qt::ISODateWithMs);
  const auto load=r.value("load").toString();
  const auto save=r.value("save").toString();
  error=true;
  bool valid=data.value("ok").toBool() && data.value("op")=="stability" && !load.isEmpty() && !save.isEmpty();
  for(const auto& k:{"abnormal","restarted","requested","failed"})
    valid=valid && r.value(k).toInt(-1)>=0;
  for(const auto& k:{"storageError","partial","primaryOk","backupOk","same"})
    valid=valid && r.value(k).isBool();
  const auto now=localTime(QDateTime::currentDateTime());
  if(!valid)
    return {"조회 실패","—","—","—","—","—","—","—","—","—",now,
            data.value("message").toString("응답 자료 없음 · 양쪽 버전 확인").left(300)};
  const bool missing=!start.isValid() || r.value("storageError").toBool();
  const bool partial=r.value("partial").toBool();
  const bool same=r.value("same").toBool();
  const bool primary=r.value("primaryOk").toBool();
  const bool backup=r.value("backupOk").toBool();
  QStringList notes;
  if(missing) notes<<"실행 기록 확인 실패";
  if(partial) notes<<"일부 기록 · 횟수는 확인된 기록 기준";
  if(!primary) notes<<"원본 없음 또는 검증 실패";
  if(!backup) notes<<"백업 없음 또는 검증 실패";
  else if(!same) notes<<"원본과 백업 불일치";
  if(load.contains("실패") || save.contains("실패")) notes<<"그룹 처리 실패";
  if(r.value("abnormal").toInt()) notes<<"비정상 종료 관측";
  if(r.value("failed").toInt()) notes<<"재실행 요청 실패";
  error=missing || !primary || !backup || !same || load.contains("실패") || save.contains("실패")
      || r.value("abnormal").toInt() || r.value("failed").toInt();
  const bool attention=partial || r.value("restarted").toInt() || load.contains("백업");
  auto count=[&](const char* key) {
    const int n=r.value(key).toInt();
    return missing && !n ? QString("—") : QString::number(n);
  };
  const int seconds=r.value("uptime").toInt(-1);
  const auto duration=seconds<0?QString("—"):QString("%1시간 %2분").arg(seconds/3600).arg(seconds/60%60);
  return {error?"오류":attention?"주의":"정상",count("abnormal"),count("restarted"),load,save,
          !backup?"검증 실패":same?"일치":"불일치",start.isValid()?localTime(start):QString("—"),
          duration,count("requested"),count("failed"),now,notes.join(" · ")};
}
inline QByteArray csvLine(const QStringList& values) {
  QStringList fields;
  for(auto value:values) {
    value.replace('\r',' ').replace('\n',' ').replace('\t',' ');
    const auto trimmed=value.trimmed();
    if(!trimmed.isEmpty() && QString("=+-@").contains(trimmed.front())) value.prepend('\'');
    fields.append("\"" + value.replace("\"","\"\"") + "\"");
  }
  return (fields.join(',')+"\r\n").toUtf8();
}
}
