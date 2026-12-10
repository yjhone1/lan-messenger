// SPDX-License-Identifier: GPL-3.0-or-later
#include "installedprograms.h"
#include "adminaudit.h"
#include "managementaccess.h"
#include <QDateTime>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QOperatingSystemVersion>
#include <QProcess>
#include <QDir>
#include <algorithm>
#ifdef Q_OS_WIN
#include <windows.h>
#endif

bool InstalledPrograms::allowedRequester(const QHostAddress& address) {
  bool ipv4 = false;
  const auto value = address.toIPv4Address(&ipv4);
  return ipv4 && value == QHostAddress("192.168.10.212").toIPv4Address();
}
QByteArray InstalledPrograms::authorize(AdminAuth& auth, const QString& requester, const QString& target,
    const QString& nonce, const QByteArray& proof, const QHostAddress& address) {
  QByteArray key;
  if(!auth.authorize(requester, target, "installed-programs", nonce, proof, &key) || !allowedRequester(address)) {
    AdminAudit::record("admin", "denied", "Installed programs query denied: authentication or actual source address");
    return {};
  }
  return key;
}

QJsonObject InstalledPrograms::boundedSnapshot(const QJsonArray& entries, const QJsonArray& sources, bool truncated) {
  QList<QJsonObject> sorted;
  for(const auto& value : entries) {
    const auto item = value.toObject();
    if(item.value("name").toString().trimmed().isEmpty()) continue;
    QJsonObject safe;
    // Only installation metadata, never uninstall commands, license keys or document paths.
    for(const auto& field : {"name", "version", "publisher", "date", "scope", "view", "source"}) {
      QString text = item.value(field).toString().left(field == QString("version") ? 80 : 256);
      if(!text.isEmpty() && text.at(text.size() - 1).isHighSurrogate()) text.chop(1);
      safe[field] = text;
    }
    sorted.append(safe);
  }
  std::stable_sort(sorted.begin(), sorted.end(), [](const QJsonObject& a, const QJsonObject& b) {
    return a.value("name").toString().compare(b.value("name").toString(), Qt::CaseInsensitive) < 0;
  });
  QJsonArray output;
  int bytes = 0;
  for(const auto& item : sorted) {
    const int size = QJsonDocument(item).toJson(QJsonDocument::Compact).size() + 1;
    if(output.size() >= 1000 || bytes + size > 180 * 1024) { truncated = true; break; }
    output.append(item); bytes += size;
  }
  return {{"collectedUtc", QDateTime::currentDateTimeUtc().toString(Qt::ISODate)},
      {"entries", output}, {"sources", sources}, {"truncated", truncated}, {"count", output.size()},
      {"notice", QStringLiteral("조회 버튼을 누른 건에 대해서만 수집한 설치 등록 목록입니다. 일반 프로그램은 전체 PC 및 메신저 실행 사용자 등록을 조회합니다. 다른 사용자별 등록, 무등록 포터블 프로그램·숨김 구성 요소는 누락될 수 있습니다. Store 앱의 실제 조회 범위·오류는 수집 결과를 확인하십시오. 날짜는 등록값으로 업데이트·복구 날짜일 수 있습니다. 등록 보기(32/64비트)는 프로그램 실행 파일의 비트 수를 보증하지 않습니다. 최대 1000개·응답 크기 제한이 있으며 생략 시 표시합니다.")}};
}

#ifdef Q_OS_WIN
namespace {
QString regString(HKEY key, const wchar_t* name) {
  DWORD type = 0, size = 0;
  if(RegQueryValueExW(key, name, nullptr, &type, nullptr, &size) != ERROR_SUCCESS ||
      (type != REG_SZ && type != REG_EXPAND_SZ) || size > 64 * 1024) return {};
  QVector<wchar_t> text(int(size / sizeof(wchar_t) + 1), 0);
  if(RegQueryValueExW(key, name, nullptr, &type, reinterpret_cast<BYTE*>(text.data()), &size) != ERROR_SUCCESS) return {};
  return QString::fromWCharArray(text.constData()).left(256);
}
void readView(HKEY hive, REGSAM view, const QString& scope, const QString& label,
    QJsonArray& entries, QJsonArray& sources, QElapsedTimer& budget, bool& truncated) {
  HKEY root = nullptr;
  const LONG opened = RegOpenKeyExW(hive, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall", 0,
      KEY_ENUMERATE_SUB_KEYS | KEY_QUERY_VALUE | view, &root);
  QJsonObject status{{"source", scope + " / " + label}};
  if(opened != ERROR_SUCCESS) {
    status["status"] = opened == ERROR_FILE_NOT_FOUND ? QStringLiteral("등록 경로 없음") : QString("조회 실패 (Windows 오류 %1)").arg(opened);
    sources.append(status); return;
  }
  int found = 0, denied = 0;
  for(DWORD i = 0; ; ++i) {
    if(budget.elapsed() > 3500 || entries.size() >= 3000) { truncated = true; break; }
    wchar_t name[256]; DWORD length = 256;
    const LONG code = RegEnumKeyExW(root, i, name, &length, nullptr, nullptr, nullptr, nullptr);
    if(code == ERROR_NO_MORE_ITEMS) break;
    if(code != ERROR_SUCCESS) { ++denied; continue; }
    HKEY key = nullptr;
    if(RegOpenKeyExW(root, name, 0, KEY_QUERY_VALUE | view, &key) != ERROR_SUCCESS) { ++denied; continue; }
    DWORD hidden = 0, type = 0, size = sizeof(hidden);
    RegQueryValueExW(key, L"SystemComponent", nullptr, &type, reinterpret_cast<BYTE*>(&hidden), &size);
    const QString display = regString(key, L"DisplayName");
    if(!display.trimmed().isEmpty() && !(type == REG_DWORD && hidden == 1)) {
      entries.append(QJsonObject{{"name", display}, {"version", regString(key, L"DisplayVersion")},
          {"publisher", regString(key, L"Publisher")}, {"date", regString(key, L"InstallDate")},
          {"scope", scope}, {"view", label}, {"source", "Windows 설치 등록"}});
      ++found;
    }
    RegCloseKey(key);
  }
  RegCloseKey(root);
  status["status"] = QString("조회 항목 %1개 / 접근·열거 오류 %2개").arg(found).arg(denied);
  if(truncated) status["status"] = status.value("status").toString() + " / 수집 제한 도달";
  sources.append(status);
}
void readStore(QJsonArray& entries, QJsonArray& sources, bool& truncated) {
  QJsonObject status{{"source", "Windows Store 앱"}};
  const auto os = QOperatingSystemVersion::current();
  if(os.majorVersion() < 6 || (os.majorVersion() == 6 && os.minorVersion() < 2)) {
    status["status"] = "이 Windows 버전에서 지원하지 않음"; sources.append(status); return;
  }
  const QDir windows(qEnvironmentVariable("WINDIR"));
  QString executable = windows.filePath("Sysnative/WindowsPowerShell/v1.0/powershell.exe");
  if(!QFileInfo::exists(executable)) executable = windows.filePath("System32/WindowsPowerShell/v1.0/powershell.exe");
  const QString script = QStringLiteral(
      "$ErrorActionPreference='Stop'; [Console]::OutputEncoding=New-Object System.Text.UTF8Encoding($false); "
      "Import-Module (Join-Path $PSHOME 'Modules/Appx/Appx.psd1') -ErrorAction Stop; "
      "try {$p=Get-AppxPackage -AllUsers -ErrorAction Stop; $s='all-users'} "
      "catch {$p=Get-AppxPackage -ErrorAction Stop; $s='current-user'}; "
      "@{scope=$s;entries=@($p | Where-Object {-not $_.IsFramework -and -not $_.IsResourcePackage} | "
      "Select-Object Name,@{n='Version';e={$_.Version.ToString()}},Publisher)} | ConvertTo-Json -Depth 4 -Compress");
  QByteArray utf16;
  for(const QChar ch : script) { utf16.append(char(ch.unicode() & 255)); utf16.append(char(ch.unicode() >> 8)); }
  QProcess process;
  process.setProgram(executable);
  process.setArguments({"-NoLogo", "-NoProfile", "-NonInteractive", "-EncodedCommand", QString::fromLatin1(utf16.toBase64())});
  process.start();
  if(!process.waitForStarted(1000)) { status["status"] = "PowerShell 실행 불가"; sources.append(status); return; }
  QElapsedTimer timer; timer.start(); QByteArray bytes;
  while(process.state() != QProcess::NotRunning && timer.elapsed() < 5000 && bytes.size() < 2 * 1024 * 1024) {
    process.waitForReadyRead(100); bytes += process.readAllStandardOutput(); process.readAllStandardError();
  }
  bytes += process.readAllStandardOutput();
  if(process.state() != QProcess::NotRunning || bytes.size() > 2 * 1024 * 1024) {
    process.kill(); process.waitForFinished(1000); truncated = true;
    status["status"] = "조회 시간·크기 제한 초과 (Store 목록 미수집)"; sources.append(status); return;
  }
  const auto object = QJsonDocument::fromJson(bytes).object();
  if(process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0 || !object.value("entries").isArray()) {
    status["status"] = QString("조회 불가 (종료 코드 %1)").arg(process.exitCode()); sources.append(status); return;
  }
  const QString scope = object.value("scope").toString() == "all-users" ? "모든 사용자" : "메신저 실행 사용자";
  for(const auto& value : object.value("entries").toArray()) {
    if(entries.size() >= 3000) { truncated = true; break; }
    const auto item = value.toObject();
    entries.append(QJsonObject{{"name", item.value("Name")}, {"version", item.value("Version")},
        {"publisher", item.value("Publisher")}, {"scope", scope}, {"source", "Windows Store 앱"}});
  }
  status["status"] = "조회 완료 / " + scope; sources.append(status);
}
}
#endif

QJsonObject InstalledPrograms::collect() {
  QJsonArray entries, sources; bool truncated = false;
#ifdef Q_OS_WIN
  QElapsedTimer budget; budget.start();
  BOOL wow64 = FALSE; IsWow64Process(GetCurrentProcess(), &wow64);
  const bool os64 = sizeof(void*) == 8 || wow64;
  if(os64) readView(HKEY_LOCAL_MACHINE, KEY_WOW64_64KEY, "전체 PC", "64비트 등록 보기", entries, sources, budget, truncated);
  readView(HKEY_LOCAL_MACHINE, KEY_WOW64_32KEY, "전체 PC", "32비트 등록 보기", entries, sources, budget, truncated);
  if(os64) readView(HKEY_CURRENT_USER, KEY_WOW64_64KEY, "메신저 실행 사용자", "64비트 등록 보기", entries, sources, budget, truncated);
  readView(HKEY_CURRENT_USER, KEY_WOW64_32KEY, "메신저 실행 사용자", "32비트 등록 보기", entries, sources, budget, truncated);
  readStore(entries, sources, truncated);
#else
  sources.append(QJsonObject{{"source", "운영체제"}, {"status", "현재 설치 프로그램 수집은 Windows에서 지원합니다."}});
#endif
  auto snapshot = boundedSnapshot(entries, sources, truncated);
  snapshot["deviceId"] = ManagementAccess::deviceId();
  return snapshot;
}
