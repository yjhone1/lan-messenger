// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <QDateTime>
#include <QJsonObject>
#include <QStringList>
#include <QSaveFile>
#include <QTableWidget>

namespace StabilityReport {
inline QStringList headers() {
  return {"PC명","IP","상태","비정상 종료","자동 재실행","목록 복원","그룹 저장","백업",
          "현재 실행 시작","실행 시간","재실행 요청","요청 실패","점검 시각","상세","마지막 비정상 종료(전체)","집계 시작","통계 기간"};
}
inline QStringList liveHeaders() {
  return headers()+QStringList{"관리 통신","실행 중 감시","시험 종료 감지","시험 재실행","운영 자동 복구 조건","실동작 점검 상세",
    "PID 전후 · 세션","메시지 왕복","응답(ms)","전용 메모리 MiB (변화)","핸들 (변화)","관측 구간 · 표본","자원 추세","로컬 덤프","최근 덤프"};
}
inline QString signedDelta(double value,int decimals) {
  return (value>0?QString("+"):QString())+QString::number(value,'f',decimals);
}
inline QStringList liveCells(const QJsonObject& data,bool& error) {
  const auto transport=data.value("transport").toString();
  const bool local=transport=="local";
  const bool received=local || transport=="verified";
  const auto p=data.value("probe").toObject();
  const auto r=data.value("report").toObject();
  const bool valid=received && data.value("ok").toBool() && data.value("op")=="stability" && !p.isEmpty();
  const bool watching=valid && p.value("observer").toBool();
  const bool detected=watching && p.value("detected").toBool();
  const bool restarted=detected && p.value("restarted").toBool();
  const bool eligible=valid && p.value("eligible").toBool();
  const auto before=qint64(r.value("pid").toDouble()),after=qint64(r.value("pidAfter").toDouble());
  const bool known=valid && before>0 && after>0 && r.value("sameSession").isBool();
  const bool stable=known && before==after && r.value("sameSession").toBool();
  const int ms=data.value("rttMs").toInt(-2);
  const bool ack=!local && received && ms>=0;
  const auto resource=r.value("resources").toObject(),dump=r.value("dump").toObject();
  const bool sampled=!resource.isEmpty(), enough=resource.value("enough").toBool();
  const bool growth=resource.value("memoryGrowth").toBool() || resource.value("handleGrowth").toBool();
  const bool enabled=dump.value("enabled").toBool();
  const auto latest=QDateTime::fromString(dump.value("latest").toString(),Qt::ISODateWithMs);
  QStringList detail;
  detail<< (valid?p.value("detail").toString().left(160):data.value("message").toString("실동작 결과 미수신").left(160));
  if(valid && !stable) detail<<(known?"PID 또는 실행 세션 변경":"PID 비교 불가");
  if(valid && !local && !ack) detail<<(ms==-1?"메시지 응답 시간 초과":"메시지 왕복 미확인");
  if(valid && !enough) detail<<(sampled?"추세 표본 수집 중":"자원 측정 미확인");
  if(growth) detail<<"자원 증가 · 누수 여부 추가 확인";
  if(valid && !enabled) detail<<"덤프 수집 준비 미확인";
  error=!restarted || !eligible || !stable || (!local && !ack);
  const auto memory=sampled?QString("%1 (%2)").arg(resource.value("bytes").toDouble()/1048576,0,'f',1)
      .arg(signedDelta(resource.value("bytesDelta").toDouble()/1048576,1)):QString("—");
  const auto handles=sampled?QString("%1 (%2)").arg(resource.value("handles").toInt())
      .arg(signedDelta(resource.value("handlesDelta").toDouble(),0)):QString("—");
  return {local?"로컬 · 통신 제외":received?"인증 왕복 성공":"미확인",
          !valid?"미확인":watching?"응답 확인":"응답 없음",
          !watching?"미확인":detected?"통과":"실패",
          !detected?"미확인":restarted?"통과":"실패",
          !valid || !p.contains("eligible")?"미확인":eligible?"충족":"제한",
          detail.join(" · "),known?QString("%1 → %2 · %3").arg(before).arg(after).arg(stable?"유지":"변경"):QString("미확인"),
          local?"로컬 제외":ack?"수신 확인":ms==-1?"시간 초과":"미확인",ack?QString::number(ms):QString("—"),
          memory,handles,sampled?QString("%1초 · %2개").arg(resource.value("seconds").toInt()).arg(resource.value("samples").toInt()):QString("—"),
          !sampled?"미확인":!enough?"수집 중":growth?"증가 주의":"기준 이내",
          dump.isEmpty()?QString("미확인"):QString("%1 · %2건").arg(enabled?"준비":"사용 불가").arg(dump.value("count").toInt()),
          latest.isValid()?latest.toLocalTime().toString("yyyy-MM-dd HH:mm:ss"):QString("—")};
}
inline QString localTime(const QDateTime& time) {
  return time.toLocalTime().toString("yyyy-MM-dd HH:mm:ss");
}
inline QStringList periods() { return {"최근 24시간","최근 7일","최근 30일","전체 누적"}; }
inline QString periodKey(int index) { return QStringList{"1","7","30","0"}.value(index,"1"); }
inline QString displayTime(const QJsonValue& value) {
  const auto date=QDateTime::fromString(value.toString(),Qt::ISODateWithMs);
  return date.isValid()?localTime(date):QString("—");
}
inline QJsonObject timeoutResult() { return {{"message","응답 시간 초과"}}; }
inline bool hidden(bool errorsOnly,bool error) { return errorsOnly && !error; }
inline QStringList cells(const QJsonObject& data,bool& error,int period=0) {
  auto r=data.value("report").toObject();
  const auto stats=r.value("periods").toObject().value(periodKey(period)).toObject();
  const bool unsupported=period!=0 && stats.isEmpty() && data.value("ok").toBool();
  if(!stats.isEmpty()) {
    for(const auto& key:{"abnormal","restarted","requested","failed","partial"}) r[key]=stats.value(key);
  }
  const auto last=displayTime(r.value("lastExit"));
  const auto since=displayTime(r.value("since"));
  const auto label=periods().value(period);
  const auto start=QDateTime::fromString(r.value("start").toString(),Qt::ISODateWithMs);
  const auto load=r.value("load").toString();
  const auto save=r.value("save").toString();
  error=true;
  bool valid=data.value("ok").toBool() && data.value("op")=="stability" && !load.isEmpty() && !save.isEmpty();
  for(const auto& k:{"abnormal","restarted","requested","failed"})
    valid=valid && r.value(k).toInt(-1)>=0;
  for(const auto& k:{"storageError","partial","primaryOk","backupOk","same"})
    valid=valid && r.value(k).isBool();
  const auto now=data.value("checkedAt").toString(localTime(QDateTime::currentDateTime()));
  if(!valid || unsupported)
    return {"조회 실패","—","—","—","—","—","—","—","—","—",now,
            unsupported?QString("기간 통계 미지원 · 대상 PC 업데이트 필요"):data.value("message").toString("응답 자료 없음 · 양쪽 버전 확인").left(300),last,since,label};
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
          duration,count("requested"),count("failed"),now,notes.join(" · "),last,since,label};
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
inline bool saveCsv(const QString& path,const QTableWidget* table) {
  QByteArray data("\xef\xbb\xbf");
  data+=csvLine(table->columnCount()==liveHeaders().size()?liveHeaders():headers());
  for(int row=0;row<table->rowCount();++row) {
    if(table->isRowHidden(row)) continue;
    QStringList values;
    for(int c=0;c<table->columnCount();++c)
      values.append(table->item(row,c)?table->item(row,c)->text():QString("—"));
    data+=csvLine(values);
  }
  QSaveFile file(path);
  return file.open(QIODevice::WriteOnly) && file.write(data)==data.size() && file.commit();
}
}
