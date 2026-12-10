// SPDX-License-Identifier: GPL-3.0-or-later
#include "managedpc.h"
#include "managementaccess.h"
#include "core/definitions.h"
#include <QCoreApplication>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSysInfo>
#include <QThread>
#include <QElapsedTimer>
#include <QFile>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>
#include <QSaveFile>
#include <QCryptographicHash>
#include <QRegularExpression>
#include <QXmlStreamReader>
#include <QUuid>
#include <QSet>
#ifdef Q_OS_WIN
#include <windows.h>
#include <tlhelp32.h>
#include <psapi.h>
#include <winevt.h>
#include <reason.h>
#endif
namespace {
QJsonObject result(bool ok, const QString& text) {
  return {{"ok", ok}, {"message", text}, {"collectedUtc", QDateTime::currentDateTimeUtc().toString(Qt::ISODate)}};
}
#ifdef Q_OS_WIN
QString error(DWORD value = GetLastError()) {
  return QString("Windows 오류 %1").arg(value);
}
quint64 ticks(const FILETIME& value) {
  return (quint64(value.dwHighDateTime) << 32) | value.dwLowDateTime;
}
QString creation(HANDLE process) {
  FILETIME c, e, k, u;
  return GetProcessTimes(process, &c, &e, &k, &u) ? QString::number(ticks(c)) : QString();
}

bool protectedProcess(const QString& name, DWORD pid) {
  return pid <= 4 || pid == GetCurrentProcessId() || QStringList{"lmc.exe", "system", "registry", "smss.exe", "csrss.exe", "wininit.exe", "winlogon.exe", "services.exe", "lsass.exe", "svchost.exe", "sihost.exe", "dwm.exe", "msmpeng.exe", "securityhealthservice.exe", "senseir.exe", "sense.exe"}.contains(name.toLower());
}
QJsonArray recentEvents(QJsonArray& coverage) {
  QJsonArray events;
  QElapsedTimer budget;
  budget.start();
  for(const auto* channel : {L"Application", L"System"}) {
    EVT_HANDLE query = EvtQuery(nullptr, channel, L"*[System[(Level=1 or Level=2) and TimeCreated[timediff(@SystemTime) <= 86400000]]]", EvtQueryChannelPath | EvtQueryReverseDirection);
    if(!query) {
      coverage.append(QString::fromWCharArray(channel) + ": " + error());
      continue;
    }
    int count = 0;
    QString status = "최근 24시간 오류·심각 최대 10건";
    while(count < 10 && budget.elapsed() < 2500) {
      EVT_HANDLE entry = nullptr;
      DWORD returned = 0;
      if(!EvtNext(query, 1, &entry, 0, 0, &returned)) {
        const auto code = GetLastError();
        if(code != ERROR_NO_MORE_ITEMS)
          status += " / " + error(code);
        break;
      }
      DWORD needed = 0, properties = 0;
      EvtRender(nullptr, entry, EvtRenderEventXml, 0, nullptr, &needed, &properties);
      if(needed > 0 && needed <= 64 * 1024) {
        QVector<wchar_t> buffer(int(needed / sizeof(wchar_t) + 1));
        if(EvtRender(nullptr, entry, EvtRenderEventXml, needed, buffer.data(), &needed, &properties)) {
          const auto item = ManagedPc::parseEvent(QString::fromWCharArray(buffer.constData()));
          if(!item.isEmpty())
            events.append(item);
        }
      }
      EvtClose(entry);
      ++count;
    }
    EvtClose(query);
    if(budget.elapsed() >= 2500)
      status += " / 시간 제한";
    coverage.append(QString::fromWCharArray(channel) + ": " + status);
  }
  return events;
}
QJsonObject health() {
  auto data = result(true, "조회 시점의 PC 상태입니다. 오류 기록만으로 고장 원인을 확정하지 않습니다.");
  FILETIME idle1, kernel1, user1, idle2, kernel2, user2;
  const bool first = GetSystemTimes(&idle1, &kernel1, &user1);
  QThread::msleep(250);
  if(first && GetSystemTimes(&idle2, &kernel2, &user2)) {
    const quint64 total = ticks(kernel2) - ticks(kernel1) + ticks(user2) - ticks(user1), idle = ticks(idle2) - ticks(idle1);
    if(total && idle <= total)
      data["cpuPercent"] = 100.0 * double(total - idle) / double(total);
  }
  MEMORYSTATUSEX memory{};
  memory.dwLength = sizeof(memory);
  if(GlobalMemoryStatusEx(&memory)) {
    data["memoryTotal"] = double(memory.ullTotalPhys);
    data["memoryAvailable"] = double(memory.ullAvailPhys);
    data["memoryPercent"] = int(memory.dwMemoryLoad);
  }
  data["uptimeSeconds"] = double(GetTickCount64() / 1000);
  QJsonArray disks;
  const DWORD drives = GetLogicalDrives();
  for(int n = 0; n < 26; ++n)
    if(drives & (1u << n)) {
      const QString path = QString(QChar('A' + n)) + ":\\";
      if(GetDriveTypeW(reinterpret_cast<LPCWSTR>(path.utf16())) != DRIVE_FIXED)
        continue;
      ULARGE_INTEGER free, total, available;
      if(GetDiskFreeSpaceExW(reinterpret_cast<LPCWSTR>(path.utf16()), &available, &total, &free))
        disks.append(QJsonObject{{"drive", path}, {"total", double(total.QuadPart)}, {"free", double(available.QuadPart)}});
      else
        disks.append(QJsonObject{{"drive", path}, {"error", error()}});
    }
  data["disks"] = disks;
  bool pending = false, denied = false;
  for(const auto* path : {L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Component Based Servicing\\RebootPending", L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\WindowsUpdate\\Auto Update\\RebootRequired"}) {
    HKEY key = nullptr;
    LONG code = RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_READ | KEY_WOW64_64KEY, &key);
    if(code == ERROR_INVALID_PARAMETER)
      code = RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_READ, &key);
    if(code == ERROR_SUCCESS) {
      pending = true;
      RegCloseKey(key);
    } else if(code != ERROR_FILE_NOT_FOUND && code != ERROR_PATH_NOT_FOUND)
      denied = true;
  }
  data["reboot"] = pending ? "업데이트 관련 재부팅 요청 등록 있음" : (denied ? "일부 등록 경로 조회 불가" : "확인한 업데이트 등록 경로에 요청 없음 (모든 재부팅 사유를 보증하지 않음)");
  QJsonArray coverage;
  data["events"] = recentEvents(coverage);
  data["eventCoverage"] = coverage;
  return data;
}
QJsonObject processes() {
  auto data = result(true, "현재 프로세스 최대 300개입니다. 권한이 없는 항목의 상세 정보는 비어 있을 수 있습니다.");
  QJsonArray rows;
  HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if(snapshot == INVALID_HANDLE_VALUE)
    return result(false, error());
  PROCESSENTRY32W entry{};
  entry.dwSize = sizeof(entry);
  if(Process32FirstW(snapshot, &entry))
    do {
      const auto name = QString::fromWCharArray(entry.szExeFile);
      QJsonObject row{{"name", name}, {"pid", double(entry.th32ProcessID)}, {"protected", protectedProcess(name, entry.th32ProcessID)}};
      HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ, FALSE, entry.th32ProcessID);
      if(!process)
        process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID);
      if(process) {
        row["started"] = creation(process);
        PROCESS_MEMORY_COUNTERS memory{};
        if(GetProcessMemoryInfo(process, &memory, sizeof(memory)))
          row["memory"] = double(memory.WorkingSetSize);
        CloseHandle(process);
      }
      rows.append(row);
      if(rows.size() >= 300) {
        data["truncated"] = true;
        break;
      }
    } while(Process32NextW(snapshot, &entry));
  CloseHandle(snapshot);
  data["rows"] = rows;
  return data;
}
QJsonObject services() {
  SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_ENUMERATE_SERVICE);
  if(!manager)
    return result(false, error());
  QByteArray bytes(256 * 1024, 0);
  DWORD needed = 0, count = 0, resume = 0;
  const BOOL ok = EnumServicesStatusExW(manager, SC_ENUM_PROCESS_INFO, SERVICE_WIN32, SERVICE_STATE_ALL, reinterpret_cast<BYTE*>(bytes.data()), DWORD(bytes.size()), &needed, &count, &resume, nullptr);
  const DWORD code = GetLastError();
  CloseServiceHandle(manager);
  if(!ok && code != ERROR_MORE_DATA)
    return result(false, error(code));
  auto data = result(true, "Windows 서비스 최대 300개입니다. 권한상 조회할 수 없는 서비스는 누락될 수 있습니다. 핵심 서비스와 보안 서비스의 변경은 차단합니다.");
  QJsonArray rows;
  const auto* entries = reinterpret_cast<const ENUM_SERVICE_STATUS_PROCESSW*>(bytes.constData());
  for(DWORD i = 0; i < count && i < 300; ++i) {
    const auto& entry = entries[i];
    const auto name = QString::fromWCharArray(entry.lpServiceName);
    rows.append(QJsonObject{{"name", name}, {"display", QString::fromWCharArray(entry.lpDisplayName)}, {"state", int(entry.ServiceStatusProcess.dwCurrentState)}, {"pid", double(entry.ServiceStatusProcess.dwProcessId)}, {"protected", ManagedPc::protectedServiceName(name)}});
  }
  data["rows"] = rows;
  data["truncated"] = !ok || count > 300;
  return data;
}
QJsonObject kill(const QJsonObject& command) {
  const double requested = command.value("pid").toDouble();
  if(requested < 5 || requested > 4294967295.0 || requested != double(DWORD(requested)))
    return result(false, "잘못된 PID");
  const DWORD pid = DWORD(requested);
  const auto name = command.value("name").toString();
  if(protectedProcess(name, pid) || command.value("started").toString().isEmpty())
    return result(false, "보호 프로세스 또는 식별 정보 누락으로 종료를 거부했습니다.");
  HANDLE process = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_TERMINATE, FALSE, pid);
  if(!process)
    return result(false, error());
  wchar_t path[32768];
  DWORD length = 32768;
  bool ok = QueryFullProcessImageNameW(process, 0, path, &length) && QFileInfo(QString::fromWCharArray(path, int(length))).fileName().compare(name, Qt::CaseInsensitive) == 0 && creation(process) == command.value("started").toString();
  using QueryInfo = LONG(WINAPI*)(HANDLE, ULONG, PVOID, ULONG, PULONG);
  const auto query = reinterpret_cast<QueryInfo>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationProcess"));
  ULONG critical = 1;
  ok = ok && query && query(process, 29, &critical, sizeof(critical), nullptr) >= 0 && !critical;
  if(ok)
    ok = TerminateProcess(process, 1) != FALSE;
  const DWORD code = GetLastError();
  CloseHandle(process);
  return result(ok, ok ? "종료 요청을 전달했습니다. 재조회하여 실제 종료를 확인하십시오." : "PID 재사용·핵심 프로세스·권한 또는 종료 오류로 거부했습니다. " + error(code));
}
QJsonObject serviceChange(const QJsonObject& command) {
  const auto name = command.value("name").toString(), op = command.value("op").toString();
  if(name.isEmpty() || name.size() > 256 || ManagedPc::protectedServiceName(name))
    return result(false, "보호 서비스 또는 잘못된 서비스 이름입니다.");
  SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
  if(!manager)
    return result(false, error());
  SC_HANDLE service = OpenServiceW(manager, reinterpret_cast<LPCWSTR>(name.utf16()), SERVICE_QUERY_STATUS | SERVICE_START | SERVICE_STOP);
  CloseServiceHandle(manager);
  if(!service)
    return result(false, error());
  SERVICE_STATUS_PROCESS state{};
  DWORD needed = 0;
  bool ok = QueryServiceStatusEx(service, SC_STATUS_PROCESS_INFO, reinterpret_cast<BYTE*>(&state), sizeof(state), &needed) != FALSE;
  ok = ok && (state.dwServiceType & SERVICE_WIN32) && int(state.dwCurrentState) == command.value("state").toInt(-1);
  if(!ok) {
    CloseServiceHandle(service);
    return result(false, "서비스 상태가 바뀌었거나 변경할 수 없습니다. 다시 조회하십시오.");
  }
  if(op != "service-start") {
    SERVICE_STATUS stopped{};
    ok = ControlService(service, SERVICE_CONTROL_STOP, &stopped) != FALSE;
    if(ok && op == "service-restart") {
      QElapsedTimer wait;
      wait.start();
      do {
        QThread::msleep(200);
        ok = QueryServiceStatusEx(service, SC_STATUS_PROCESS_INFO, reinterpret_cast<BYTE*>(&state), sizeof(state), &needed) != FALSE;
      } while(ok && state.dwCurrentState != SERVICE_STOPPED && wait.elapsed() < 8000);
      ok = ok && state.dwCurrentState == SERVICE_STOPPED;
    }
  }
  if(ok && op != "service-stop")
    ok = StartServiceW(service, 0, nullptr) != FALSE;
  const auto code = GetLastError();
  CloseServiceHandle(service);
  return result(ok, ok ? "서비스 변경 요청을 전달했습니다. 재조회하여 실제 상태를 확인하십시오." : "서비스 요청 실패 또는 정지 대기 시간 초과. 실제 상태를 다시 조회하십시오. " + error(code));
}
QJsonObject power(const QJsonObject& command) {
  const auto op = command.value("op").toString();
  if(op == "lock") {
    const bool ok = LockWorkStation() != FALSE;
    return result(ok, ok ? "화면 잠금 요청을 전달했습니다." : error());
  }
  HANDLE token = nullptr;
  if(!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token))
    return result(false, error());
  TOKEN_PRIVILEGES privileges{}, previous{};
  privileges.PrivilegeCount = 1;
  privileges.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
  DWORD size = sizeof(previous);
  bool ok = LookupPrivilegeValueW(nullptr, SE_SHUTDOWN_NAME, &privileges.Privileges[0].Luid) != FALSE;
  SetLastError(ERROR_SUCCESS);
  ok = ok && AdjustTokenPrivileges(token, FALSE, &privileges, sizeof(previous), &previous, &size) && GetLastError() == ERROR_SUCCESS;
  if(ok) {
    if(op == "cancel-power")
      ok = AbortSystemShutdownW(nullptr) != FALSE;
    else {
      const int delay = command.value("delay").toInt();
      if(delay < 60 || delay > 3600)
        ok = false;
      else {
        QString message = "LAN Messenger 관리자가 요청한 " + QString(op == "restart" ? "재부팅" : "종료") + "입니다. 작업을 저장하십시오. 메신저의 예약 취소 창에서 취소할 수 있습니다.";
        ok = InitiateSystemShutdownExW(nullptr, reinterpret_cast<LPWSTR>(message.data()), DWORD(delay), FALSE, op == "restart", SHTDN_REASON_MAJOR_APPLICATION | SHTDN_REASON_FLAG_PLANNED) != FALSE;
      }
    }
  }
  const auto code = GetLastError();
  AdjustTokenPrivileges(token, FALSE, &previous, 0, nullptr, nullptr);
  CloseHandle(token);
  return result(ok, ok ? (op == "cancel-power" ? "이 관리 작업의 예약을 취소했습니다." : "Windows에 예약을 등록했습니다. 실행 완료를 의미하지 않습니다.") : error(code));
}
#endif
} // namespace
bool ManagedPc::protectedServiceName(const QString& name) {
  return QStringList{"rpcss", "dcomlaunch", "rpceptmapper", "eventlog", "plugplay", "power", "winmgmt", "mpssvc", "bfe", "samss", "dhcp", "dnscache", "nsi", "lanmanworkstation", "lanmanserver", "windefend", "securityhealthservice", "wscsvc", "sense"}.contains(name.toLower());
}
QJsonObject ManagedPc::parseEvent(const QString& xml) {
  if(xml.size() > 32768)
    return {};
  QXmlStreamReader reader(xml);
  QJsonObject event;
  bool system = false;
  while(!reader.atEnd()) {
    reader.readNext();
    if(reader.isStartElement()) {
      const auto name = reader.name().toString();
      if(name == "System")
        system = true;
      if(!system)
        continue;
      if(name == "Provider")
        event["provider"] = reader.attributes().value("Name").toString().left(160);
      else if(name == "TimeCreated")
        event["time"] = reader.attributes().value("SystemTime").toString().left(80);
      else if(QStringList{"EventID", "Level", "Channel", "EventRecordID"}.contains(name))
        event[name] = reader.readElementText().left(160);
    } else if(reader.isEndElement() && reader.name() == QStringLiteral("System"))
      system = false;
  }
  if(reader.hasError() || event.value("EventID").toString().isEmpty())
    return {};
  return event;
}
bool ManagedPc::verifiedInstallerProduct(const QString& path) {
#ifdef Q_OS_WIN
  DWORD ignored = 0;
  const DWORD size = GetFileVersionInfoSizeW(reinterpret_cast<LPCWSTR>(path.utf16()), &ignored);
  if(!size || size > 1024 * 1024)
    return false;
  QByteArray bytes(int(size), 0);
  if(!GetFileVersionInfoW(reinterpret_cast<LPCWSTR>(path.utf16()), 0, size, bytes.data()))
    return false;
  struct Translation {
    WORD language, codepage;
  };
  Translation* translations = nullptr;
  UINT length = 0;
  if(!VerQueryValueW(bytes.data(), L"\\VarFileInfo\\Translation", reinterpret_cast<LPVOID*>(&translations), &length) || length < sizeof(Translation))
    return false;
  const auto key = QString("\\StringFileInfo\\%1%2\\ProductName").arg(translations[0].language, 4, 16, QChar('0')).arg(translations[0].codepage, 4, 16, QChar('0'));
  wchar_t* value = nullptr;
  if(!VerQueryValueW(bytes.data(), reinterpret_cast<LPCWSTR>(key.utf16()), reinterpret_cast<LPVOID*>(&value), &length) || !value || length > 1024)
    return false;
  return QString::fromWCharArray(value, int(length)).remove(QChar(0)).simplified().compare("LAN Messenger", Qt::CaseInsensitive) == 0;
#else
  Q_UNUSED(path);
  return false;
#endif
}
bool ManagedPc::validInstallerName(const QString& name) {
  return QRegularExpression("^lmc-[0-9]+\\.[0-9]+\\.[0-9]+\\.[0-9]+-win(?:-setup|32|64)\\.exe$").match(name).hasMatch();
}
QString ManagedPc::installerHash(const QString& path) {
  QFile file(path);
  if(!file.open(QIODevice::ReadOnly) || file.size() < 1024 || file.size() > 256 * 1024 * 1024)
    return {};
  QCryptographicHash hash(QCryptographicHash::Sha256);
  return hash.addData(&file) ? QString::fromLatin1(hash.result().toHex()) : QString();
}
QString ManagedPc::validate(const QJsonObject& command) {
  const auto op = command.value("op").toString();
  if(ManagementAccess::readOperation(op) || op == "lock" || op == "cancel-power")
    return {};
  if(op == "restart" || op == "shutdown")
    return command.value("delay").isDouble() && command.value("delay").toInt() >= 60 && command.value("delay").toInt() <= 3600 ? QString() : QStringLiteral("예약 시간은 60~3600초여야 합니다.");
  if(op == "kill") {
    const double pid = command.value("pid").toDouble();
    if(pid < 5 || pid > 4294967295.0 || pid != double(quint32(pid)) || command.value("name").toString().isEmpty() || command.value("name").toString().size() > 260 || !QRegularExpression("^[0-9]{1,20}$").match(command.value("started").toString()).hasMatch())
      return QStringLiteral("잘못된 프로세스 식별 정보입니다.");
    return {};
  }
  if(QStringList{"service-start", "service-stop", "service-restart"}.contains(op)) {
    const auto name = command.value("name").toString();
    if(name.isEmpty() || name.size() > 256 || name.contains(QRegularExpression("[\\\\/\\x00-\\x1f]")) || command.value("state").toInt() < 1 || command.value("state").toInt() > 7)
      return QStringLiteral("잘못된 서비스 식별 정보입니다.");
    return {};
  }
  if(op == "update")
    return !QUuid(command.value("candidate").toString()).isNull() && QRegularExpression("^[a-f0-9]{64}$").match(command.value("sha256").toString()).hasMatch() ? QString() : QStringLiteral("수신 파일 식별자와 SHA-256이 필요합니다.");
  return QStringLiteral("지원하지 않는 작업입니다.");
}
QJsonObject ManagedPc::execute(const QJsonObject& command, const QJsonObject& context) {
  const auto invalid = validate(command);
  if(!invalid.isEmpty())
    return result(false, invalid);
  const auto op = command.value("op").toString();
  QJsonObject data;
#ifdef Q_OS_WIN
  if(op == "health")
    data = health();
  else if(op == "processes")
    data = processes();
  else if(op == "services")
    data = services();
  else if(op == "kill")
    data = kill(command);
  else if(QStringList{"service-start", "service-stop", "service-restart"}.contains(op))
    data = serviceChange(command);
  else if(QStringList{"lock", "restart", "shutdown", "cancel-power"}.contains(op))
    data = power(command);
#else
  if(op == "health")
    data = result(true, "이 운영체제에서는 기본 정보만 제공하며 Windows 전용 상태·조치는 지원하지 않습니다.");
#endif
  if(op == "audit") {
    data = result(true, "최근 관리자 운영 기록 최대 200개입니다.");
    data["rows"] = context.value("audit");
  }
  if(op == "updates") {
    data = result(true, "이 메신저 실행 중 요청 PC로부터 수신 완료된 설치 파일입니다.");
    QJsonArray rows;
    for(const auto& value : context.value("updates").toArray()) {
      auto row = value.toObject();
      const auto path = row.take("path").toString();
      row["sha256"] = installerHash(path);
      rows.append(row);
    }
    data["rows"] = rows;
  }
  if(op == "update") {
    const auto entry = context.value("installer").toObject();
    const auto source = entry.value("path").toString(), expected = command.value("sha256").toString(), name = entry.value("name").toString();
    if(!validInstallerName(name) || QFileInfo(source).isSymLink() || !QRegularExpression("^[a-f0-9]{64}$").match(expected).hasMatch())
      data = result(false, "수신 완료된 설치 파일과 승인 해시가 필요합니다.");
    else {
      const auto directory = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/management/staging/" + QUuid::createUuid().toString(QUuid::WithoutBraces);
      QDir().mkpath(directory);
      QFile::setPermissions(directory, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
      const auto staged = directory + "/" + name;
      QFile input(source);
      QSaveFile output(staged);
      QCryptographicHash hash(QCryptographicHash::Sha256);
      qint64 count = 0;
      bool ok = input.open(QIODevice::ReadOnly) && input.size() >= 1024 && input.size() <= 256 * 1024 * 1024 && output.open(QIODevice::WriteOnly);
      while(ok && !input.atEnd()) {
        const auto bytes = input.read(1024 * 1024);
        if(bytes.isEmpty() && !input.atEnd()) {
          ok = false;
          break;
        }
        count += bytes.size();
        if(count > 256 * 1024 * 1024) {
          ok = false;
          break;
        }
        hash.addData(bytes);
        ok = output.write(bytes) == bytes.size();
      }
      ok = ok && input.error() == QFile::NoError && QString::fromLatin1(hash.result().toHex()) == expected && output.commit();
      if(ok && !verifiedInstallerProduct(staged)) {
        ok = false;
        QFile::remove(staged);
        QDir().rmdir(directory);
      }
      data = result(ok, ok ? "승인한 SHA-256과 복사본이 일치합니다. 대상 PC의 설치 승인이 필요합니다." : "설치 파일 복사·크기·SHA-256 검증 실패");
      if(ok)
        data["stagedPath"] = staged;
      else {
        QFile::remove(staged);
        QDir().rmdir(directory);
      }
    }
  }
  if(data.isEmpty())
    data = result(false, "지원하지 않는 작업입니다.");
  data["op"] = op;
  data["deviceId"] = ManagementAccess::deviceId();
  data["host"] = QSysInfo::machineHostName();
  data["os"] = QSysInfo::prettyProductName();
  data["architecture"] = QSysInfo::currentCpuArchitecture();
  data["version"] = IDA_VERSION;
  return data;
}
QJsonObject ManagedPc::comparePrograms(const QJsonObject& before, const QJsonObject& after) {
  if(before.value("deviceId").toString().isEmpty() || before.value("deviceId") != after.value("deviceId"))
    return {{"ok", false}, {"message", "같은 PC 식별자의 기준 목록이 필요합니다."}};
  QMap<QString, QJsonObject> left, right;
  QSet<QString> duplicates;
  auto index = [&duplicates](const QJsonArray& rows, QMap<QString, QJsonObject>& map) { for(const auto& value:rows) { const auto item=value.toObject(); const auto key=item.value("name").toString().toCaseFolded()+QChar(31)+item.value("publisher").toString().toCaseFolded()+QChar(31)+item.value("scope").toString()+QChar(31)+item.value("view").toString()+QChar(31)+item.value("source").toString(); if(map.contains(key)) duplicates.insert(key); map[key]=item; } };
  index(before.value("entries").toArray(), left);
  index(after.value("entries").toArray(), right);
  QJsonArray changes;
  for(auto it = right.constBegin(); it != right.constEnd(); ++it) {
    if(duplicates.contains(it.key()))
      continue;
    if(!left.contains(it.key()))
      changes.append(QJsonObject{{"change", "새로 확인"}, {"name", it.value().value("name")}, {"after", it.value().value("version")}});
    else if(left.value(it.key()).value("version") != it.value().value("version"))
      changes.append(QJsonObject{{"change", "버전 변경"}, {"name", it.value().value("name")}, {"before", left.value(it.key()).value("version")}, {"after", it.value().value("version")}});
  }
  const bool partial = before.value("truncated").toBool() || after.value("truncated").toBool();
  for(auto it = left.constBegin(); it != left.constEnd(); ++it)
    if(!right.contains(it.key()) && !duplicates.contains(it.key()))
      changes.append(QJsonObject{{"change", partial ? "현재 목록에 없음 (부분 수집)" : "현재 목록에 없음"}, {"name", it.value().value("name")}, {"before", it.value().value("version")}});
  return {{"ok", true}, {"rows", changes}, {"ambiguous", duplicates.size()}, {"message", "등록 목록의 차이입니다. 조회 범위·권한·수집 오류에 따른 누락일 수 있어 삭제나 불법 소프트웨어 여부를 확정하지 않습니다."}};
}
