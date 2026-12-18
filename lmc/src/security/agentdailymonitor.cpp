// SPDX-License-Identifier: GPL-3.0-or-later
#include "agentdailymonitor.h"
#include "adminaudit.h"
#include "managementaccess.h"
#include "remoteaccess.h"
#include "core/settings.h"
#include <QJsonDocument>
#include <QTimer>
#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>
#include <QDir>
#include <QFile>
#include <QRegularExpression>
#include <QUuid>
#include <QMap>
#include <QSet>
#ifdef Q_OS_WIN
#include <windows.h>
#include <tlhelp32.h>
#endif

namespace {
constexpr int MaxReportBytes = 16 * 1024;
QJsonArray readArray(const char* key, int limit) {
  lmcSettings settings;
  const auto bytes = settings.value(QLatin1String(key)).toByteArray();
  return bytes.size() <= limit ? QJsonDocument::fromJson(bytes).array() : QJsonArray();
}
bool writeArray(const char* key, const QJsonArray& rows) {
  lmcSettings settings;
  settings.setValue(QLatin1String(key), QJsonDocument(rows).toJson(QJsonDocument::Compact));
  settings.sync();
  return settings.status() == QSettings::NoError;
}
}
AgentDailyMonitor::AgentDailyMonitor(QObject* parent, Clock clock, Collector collector)
    : QObject(parent), m_clock(clock ? std::move(clock) : Clock([] { return QDateTime::currentDateTimeUtc(); })),
      m_collector(collector ? std::move(collector) : Collector(collect)), m_timer(new QTimer(this)) {
  m_timer->setInterval(60000); // Clock check only; does not enumerate processes.
  connect(m_timer, &QTimer::timeout, this, &AgentDailyMonitor::tick);
}
void AgentDailyMonitor::start() {
  m_running = true;
  m_timer->start();
  QTimer::singleShot(1000, this, [this] { if(m_running) tick(); });
}
void AgentDailyMonitor::stop() { m_running = false; m_timer->stop(); }
QString AgentDailyMonitor::dueDay(const QDateTime& now, const QString& lastDay) {
  if(!now.isValid()) return {};
  const auto korea = now.toOffsetFromUtc(9 * 3600);
  if(korea.time() < QTime(9, 0)) return {};
  const auto last = QDate::fromString(lastDay, Qt::ISODate);
  if(last.isValid() && last >= korea.date()) return {};
  return korea.date().toString(Qt::ISODate);
}
void AgentDailyMonitor::tick() {
  if(!m_running || m_busy) return;
  lmcSettings settings;
  const auto startedAt=m_clock();
  const auto day = dueDay(startedAt, settings.value("Security/AgentDailyLastDay").toString());
  if(day.isEmpty()) return;
  // Record the attempt before starting, so a restart cannot scan repeatedly on the same date.
  settings.setValue("Security/AgentDailyLastDay", day);
  settings.sync();
  if(settings.status() != QSettings::NoError) {
    AdminAudit::record("agent-daily", "failure", "Daily scan schedule could not be saved");
    return;
  }
  m_busy = true;
  const auto specs = specsForScan(AiAgentBlocker::specs(),false); // Daily scans exclude group 4.
  const auto collector = m_collector;
  auto* watcher = new QFutureWatcher<QJsonObject>(this);
  connect(watcher, &QFutureWatcher<QJsonObject>::finished, this, [this, watcher, day, startedAt] {
    const auto data = watcher->result(); watcher->deleteLater(); m_busy = false;
    if(!m_running) return;
    auto result = data;
    result["day"] = day;
    result["time"] = startedAt.toUTC().toString(Qt::ISODateWithMs);
    lmcSettings settings;
    settings.setValue("Security/AgentDailyLastResult", QJsonDocument(result).toJson(QJsonDocument::Compact));
    settings.sync();
    if(!data.value("ok").toBool()) {
      AdminAudit::record("agent-daily", "failure", data.value("error").toString().left(160));
      return;
    }
    const auto matches = data.value("matches").toArray();
    AdminAudit::record("agent-daily", "checked", QString("Daily process check completed; matching entries=%1").arg(matches.size()));
    if(matches.isEmpty()) return;
    result["id"] = QUuid::createUuid().toString(QUuid::WithoutBraces);
    result["deviceId"] = ManagementAccess::deviceId();
    result["protocol"] = 1;
    if(!validReport(result)) { AdminAudit::record("agent-daily", "failure", "Daily report exceeded validation limits"); return; }
    auto outbox = pending();
    outbox.append(result);
    while(outbox.size() > 7) outbox.removeFirst();
    if(writeArray("Security/AgentDailyOutbox", outbox)) emit reportReady();
    else AdminAudit::record("agent-daily", "failure", "Daily report outbox could not be saved");
  });
  watcher->setFuture(QtConcurrent::run([collector, specs] { return collector(specs); }));
}
QList<AiAgentSpec> AgentDailyMonitor::specsForScan(const QList<AiAgentSpec>& specs,bool manual) {
  QList<AiAgentSpec> selected;for(const auto& spec:specs)if(manual || AiAgentBlocker::controlGroup(spec)<=3)selected.append(spec);
  return selected;
}
QJsonObject AgentDailyMonitor::collect(const QList<AiAgentSpec>& specs) {
  QStringList executables;
#ifdef Q_OS_WIN
  const auto snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if(snapshot == INVALID_HANDLE_VALUE) return {{"ok", false}, {"error", QString("Process snapshot failed: %1").arg(GetLastError())}};
  PROCESSENTRY32W entry{}; entry.dwSize = sizeof(entry);
  if(!Process32FirstW(snapshot, &entry)) { const auto error=GetLastError(); CloseHandle(snapshot); return {{"ok", false}, {"error", QString("Process enumeration failed: %1").arg(error)}}; }
  do { executables.append(QString::fromWCharArray(entry.szExeFile)); } while(Process32NextW(snapshot, &entry));
  const auto error = GetLastError(); CloseHandle(snapshot);
  if(error != ERROR_NO_MORE_FILES) return {{"ok", false}, {"error", QString("Process enumeration incomplete: %1").arg(error)}};
#elif defined(Q_OS_LINUX)
  const QDir proc("/proc");
  if(!proc.exists()) return {{"ok", false}, {"error", "Process enumeration unavailable"}};
  for(const auto& entry : proc.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
    bool ok = false; entry.toLongLong(&ok); if(!ok) continue;
    QFile file(proc.filePath(entry + "/comm"));
    if(file.open(QIODevice::ReadOnly)) executables.append(QString::fromUtf8(file.read(256)).trimmed());
  }
#else
  return {{"ok", false}, {"error", "Daily process check is unsupported on this OS"}};
#endif
  return matchProcesses(specs,executables);
}
QJsonObject AgentDailyMonitor::matchProcesses(const QList<AiAgentSpec>& specs,const QStringList& executables) {
  QMap<QString,int> counts;for(const auto& executable:executables){const auto name=executable.toLower();counts[name]=qMin(100000,counts.value(name)+1);}
  QJsonArray matches;QSet<QString> seen;bool truncated=false;
  // Dedicated entries take precedence when the bounded report fills up.
  for(const bool dedicated:{true,false})for(const auto& spec:specs){
    if(spec.processControl!=dedicated)continue;
    auto names=spec.matchExecutables;
    if(!dedicated && !spec.processBinary.trimmed().isEmpty())names.append(spec.processBinary.trimmed());
    for(const auto& expected:names){const auto name=expected.toLower();
      if(!counts.contains(name) || seen.contains(name))continue;seen.insert(name);
      if(matches.size()>=32){truncated=true;continue;}
      matches.append(QJsonObject{{"key",spec.key.left(64)},{"name",spec.name.left(100)},{"executable",name.left(128)},{"count",counts.value(name)},
        {"detection",dedicated?"dedicated":"reference"},{"controlGroup",AiAgentBlocker::controlGroup(spec)}});
    }
  }
  return {{"ok",true},{"matches",matches},{"truncated",truncated},{"scope","Running process executable names only; reference matches do not confirm AI use; not installed-software inventory"}};
}
QString AgentDailyMonitor::detectionLabel(const QJsonObject& match) {
  const auto kind=match.value("detection").toString();
  auto label=kind=="reference"?tr("참고용 감지 · 자동 차단 제외"):kind=="dedicated"?tr("전용 실행 파일 감지"):tr("기존 보고 · 구분 없음");
  if(match.contains("controlGroup"))label=AiAgentBlocker::controlGroupLabel(match.value("controlGroup").toInt())+" · "+label;
  return label;
}
QString AgentDailyMonitor::reportSummary(const QJsonObject& report) {
  const auto matches=report.value("matches").toArray();if(matches.isEmpty())return tr("발견 없음");
  int dedicated=0,reference=0,legacy=0;
  for(const auto& value:matches){const auto kind=value.toObject().value("detection").toString();if(kind=="reference")++reference;else if(kind=="dedicated")++dedicated;else ++legacy;}
  auto summary=tr("전용 실행 파일 %1개 / 참고용 %2개").arg(dedicated).arg(reference);
  if(legacy)summary+=tr(" / 기존 구분 없음 %1개").arg(legacy);
  return summary;
}
bool AgentDailyMonitor::hasNonReferenceMatches(const QJsonObject& report) {
  for(const auto& value:report.value("matches").toArray())if(value.toObject().value("detection").toString()!="reference")return true;
  return false;
}
bool AgentDailyMonitor::validReport(const QJsonObject& report) {
  if(QJsonDocument(report).toJson(QJsonDocument::Compact).size() > MaxReportBytes || report.value("protocol").toInt() != 1 ||
     !report.value("ok").toBool() || QUuid(report.value("id").toString()).isNull() ||
     QUuid(report.value("deviceId").toString()).isNull() || !QDate::fromString(report.value("day").toString(), Qt::ISODate).isValid() ||
     !QDateTime::fromString(report.value("time").toString(), Qt::ISODateWithMs).isValid() || !report.value("matches").isArray()) return false;
  const QStringList fields{"ok","matches","truncated","scope","day","time","id","deviceId","protocol","kind"};
  for(const auto& key:report.keys())if(!fields.contains(key))return false;
  const auto timestamp=QDateTime::fromString(report.value("time").toString(),Qt::ISODateWithMs);
  if(timestamp.toOffsetFromUtc(9*3600).date()!=QDate::fromString(report.value("day").toString(),Qt::ISODate))return false;
  if(report.contains("scope") && (!report.value("scope").isString() || report.value("scope").toString().size()>256))return false;
  const auto rows = report.value("matches").toArray();
  if(report.contains("kind") && !report.value("kind").isString())return false;
  const auto kind=report.value("kind").toString("daily");
  if(kind!="daily" && kind!="manual")return false;
  if((rows.isEmpty() && kind!="manual") || rows.size() > 32) return false;
  for(const auto& value : rows) {
    const auto row = value.toObject();
    for(const auto& field : {QStringLiteral("key"), QStringLiteral("name"), QStringLiteral("executable")}) {
      const auto text = row.value(field).toString();
      if(text.isEmpty() || text.size() > (field == "key" ? 64 : field == "name" ? 100 : 128)) return false;
      for(const auto c : text) if(c.category() == QChar::Other_Control) return false;
    }
    if(row.contains("controlGroup")){
      const auto group=row.value("controlGroup");
      if(!group.isDouble() || group.toDouble()!=group.toInt() || group.toInt()<1 || group.toInt()>4)return false;
      if(row.contains("detection") && row.value("detection").toString()!=(group.toInt()<=2?"dedicated":"reference"))return false;
    }
    if(row.contains("detection") && (!row.value("detection").isString() || (row.value("detection").toString()!="dedicated" && row.value("detection").toString()!="reference")))return false;
    if(row.value("count").toInt() < 1 || row.value("count").toInt() > 100000) return false;
  }
  return true;
}
bool AgentDailyMonitor::allowedRoute(const QHostAddress& local, const QHostAddress& peer, bool receivingAtAdmin) {
  return receivingAtAdmin ? RemoteAccess::allowedAdministratorConnection(peer, local) : RemoteAccess::allowedAdministratorConnection(local, peer);
}
QJsonArray AgentDailyMonitor::pending() { return readArray("Security/AgentDailyOutbox", 128 * 1024); }
bool AgentDailyMonitor::acknowledge(const QString& id) {
  auto rows = pending();
  if(rows.isEmpty() || rows.first().toObject().value("id").toString() != id) return false;
  rows.removeFirst(); return writeArray("Security/AgentDailyOutbox", rows);
}
QJsonArray AgentDailyMonitor::received() { return readArray("Management/AgentDailyReports", 512 * 1024); }
int AgentDailyMonitor::receive(const QString& peer, const QString& name, const QString& address, const QJsonObject& report) {
  if(peer.isEmpty() || peer.size() > 128 || !validReport(report)) return -1;
  auto rows = received();
  for(int i = rows.size()-1; i >= 0; --i) {
    const auto old = rows[i].toObject();
    if(old.value("peer").toString() != peer || old.value("kind").toString("daily")!=report.value("kind").toString("daily")) continue;
    if(old.value("id") == report.value("id") || (report.value("kind").toString("daily")=="daily" && old.value("day").toString() >= report.value("day").toString())) return 0;
    rows.removeAt(i);
  }
  auto row = report; row["peer"] = peer; row["peerName"] = name.left(100); row["address"] = address;
  rows.append(row);
  while(rows.size() > 100 || QJsonDocument(rows).toJson(QJsonDocument::Compact).size() > 512 * 1024) rows.removeFirst();
  return writeArray("Management/AgentDailyReports", rows) ? 1 : -1;
}

QJsonObject AgentDailyMonitor::inspectNow(const QList<AiAgentSpec>& specs, Collector collector) {
  const auto now=QDateTime::currentDateTimeUtc();
  const auto selected=specsForScan(specs,true);
  auto report=collector?collector(selected):collect(selected);
  if(!report.value("ok").toBool())return {{"ok",false},{"op","agent-scan"},{"message",QObject::tr("지금 검사 실패: %1").arg(report.value("error").toString())}};
  report["kind"]="manual";report["protocol"]=1;
  report["id"]=QUuid::createUuid().toString(QUuid::WithoutBraces);
  report["deviceId"]=ManagementAccess::deviceId();
  report["time"]=now.toString(Qt::ISODateWithMs);
  report["day"]=now.toOffsetFromUtc(9*3600).date().toString(Qt::ISODate);
  if(!validReport(report))return {{"ok",false},{"op","agent-scan"},{"message",QObject::tr("지금 검사 결과 검증 실패")}};
  return {{"ok",true},{"op","agent-scan"},{"report",report},{"message",QObject::tr("지금 검사 완료: %1. 일일 검사 일정과 차단 설정은 변경하지 않았습니다.").arg(reportSummary(report))}};
}
