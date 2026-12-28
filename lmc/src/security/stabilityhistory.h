// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <QDateTime>
#include <QJsonArray>
#include <QJsonObject>

// Only event times and types survive the detailed diagnostics retention limit.
class StabilityHistory {
public:
  explicit StabilityHistory(const QDateTime& at,const QJsonObject& saved={})
      : now(at.toMSecsSinceEpoch()), totals(saved.value("totals").toObject()),
        last(qint64(saved.value("last").toDouble())), since(qint64(saved.value("since").toDouble())) {
    for(const auto& e:saved.value("recent").toArray()) {
      const auto event=e.toArray();
      if(event.size()==2) recentEvent(qint64(event.at(0).toDouble()),event.at(1).toString());
    }
  }
  void add(const QJsonObject& run,const QJsonObject& observed,bool finished,bool current=false) {
    const auto start=time(run,"startUtc");
    if(start<=0 || start>now) { record(now,"partial"); return; }
    if(!since || start<since) since=start;
    if(run.value("automaticRestart").toBool()) record(start,"restarted");
    if(current) {
      if(!run.value("observerLaunched").toBool()) record(now,"partial");
      return;
    }
    const auto end=time(observed,"exitUtc");
    if(end<start || end>now) {
      if(!finished) record(start,"partial");
      return;
    }
    bool valid=false;
    const auto code=observed.value("exitCode").toString().toUInt(&valid,16);
    if(!valid && !finished) record(end,"partial");
    else if(code && !finished) record(end,"abnormal");
    const auto recovery=observed.value("recovery").toString();
    if(recovery=="자동 재실행 요청 성공" || recovery=="자동 재실행 요청 실패") record(end,"requested");
    if(recovery=="자동 재실행 요청 실패") record(end,"failed");
  }
  QJsonObject save() const {
    return {{"schema",1},{"totals",totals},{"recent",recent},{"last",double(last)},{"since",double(since)}};
  }
  QJsonObject periods() const {
    QJsonObject all;
    for(int days:{1,7,30,0}) {
      QJsonObject row=days?windows.value(QString::number(days)).toObject():totals;
      for(const auto& key:{"abnormal","restarted","requested","failed"})
        if(!row.contains(key)) row[key]=0;
      row["partial"]=row.value("partial").toInt()>0;
      all[QString::number(days)]=row;
    }
    return all;
  }
  QString lastExit() const { return iso(last); }
  QString firstStart() const { return iso(since); }
private:
  static QString iso(qint64 value) {
    return value?QDateTime::fromMSecsSinceEpoch(value).toUTC().toString(Qt::ISODateWithMs):QString();
  }
  static qint64 time(const QJsonObject& obj,const QString& key) {
    const auto dt=QDateTime::fromString(obj.value(key).toString(),Qt::ISODateWithMs);
    return dt.isValid()?dt.toMSecsSinceEpoch():0;
  }
  void record(qint64 at,const QString& kind) {
    totals[kind]=totals.value(kind).toInt()+1;
    if(kind=="abnormal") last=qMax(last,at);
    recentEvent(at,kind);
  }
  void recentEvent(qint64 at,const QString& kind) {
    if(at<now-30LL*86400000) return;
    recent.append(QJsonArray{double(at),kind});
    if(at>now) return;
    for(int days:{1,7,30}) {
      if(at<now-days*86400000LL) continue;
      const auto key=QString::number(days);
      auto row=windows.value(key).toObject();
      row[kind]=row.value(kind).toInt()+1;
      windows[key]=row;
    }
  }
  qint64 now;
  QJsonObject totals,windows;
  QJsonArray recent;
  qint64 last,since;
};
