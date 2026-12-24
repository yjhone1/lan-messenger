// SPDX-License-Identifier: GPL-3.0-or-later
#include "portdiagnostics.h"
#include "core/stdlocation.h"
#include "security/adminaudit.h"
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#ifdef Q_OS_WIN
#include <QProcess>
#include <QTimer>
#include <QtEndian>
#include <winsock2.h>
#include <windows.h>
#include <iphlpapi.h>
#endif

namespace {
QString pathFor(const QString& protocol) {
  return StdLocation::logDir()+"/port-"+protocol+".json";
}
QString now() { return QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs); }

#ifdef Q_OS_WIN
QString describeOwner(DWORD pid) {
  QString name;
  HANDLE handle=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
  if(handle) {
    wchar_t image[1024];
    DWORD length=1024;
    if(QueryFullProcessImageNameW(handle,0,image,&length))
      name=QFileInfo(QString::fromWCharArray(image,int(length))).fileName();
    CloseHandle(handle);
  }
  QString label=name.isEmpty() ? QStringLiteral("이름 미확인") : name.left(80);
  if(pid==GetCurrentProcessId()) label+=" (현재 프로세스)";
  else if(name.compare("lmc.exe",Qt::CaseInsensitive)==0) label+=" (다른 lmc.exe · 중복 실행 확인)";
  return QString("%1 [PID %2]").arg(label).arg(pid);
}

template<typename Table, typename Query>
QString owners(int port, Query query) {
  DWORD size=0;
  const auto status=query(nullptr,&size);
  if(status!=ERROR_INSUFFICIENT_BUFFER || !size || size>16*1024*1024) return "조회 불가";
  QByteArray buffer(int(size),0);
  if(query(buffer.data(),&size)!=NO_ERROR) return "조회 불가";
  const auto* table=reinterpret_cast<const Table*>(buffer.constData());
  QStringList result;
  for(DWORD i=0;i<table->dwNumEntries && result.size()<4;++i) {
    const auto& row=table->table[i];
    if(qFromBigEndian(quint16(row.dwLocalPort))!=port) continue;
    const auto label=describeOwner(row.dwOwningPid);
    if(!result.contains(label)) result.append(label);
  }
  return result.isEmpty() ? QStringLiteral("조회 시점에 확인되지 않음") : result.join(", ");
}
QString ownerList(const QString& protocol,int port) {
  if(protocol=="UDP")
    return owners<MIB_UDPTABLE_OWNER_PID>(port,[](void* p,DWORD* n){
      return GetExtendedUdpTable(p,n,FALSE,AF_INET,UDP_TABLE_OWNER_PID,0);
    });
  return owners<MIB_TCPTABLE_OWNER_PID>(port,[](void* p,DWORD* n){
    return GetExtendedTcpTable(p,n,FALSE,AF_INET,TCP_TABLE_OWNER_PID_LISTENER,0);
  });
}
#endif
}

PortDiagnostics::PortDiagnostics(const QString& protocol) : m_protocol(protocol) {
  QFile f(pathFor(protocol));
  if(f.open(QIODevice::ReadOnly) && f.size()<=8192) {
    const auto saved=QJsonDocument::fromJson(f.readAll()).object();
    for(const char* key : {"오류 포트","최초 실패 UTC","오류 구분","오류 상세","사용 프로그램","Windows 제외 범위","복구 UTC","재시도 횟수"})
      if(saved.value(key).isString() || saved.value(key).isDouble()) m_last[key]=saved.value(key);
  }
}

void PortDiagnostics::save() const {
  QDir().mkpath(StdLocation::logDir());
  QSaveFile f(pathFor(m_protocol));
  if(!f.open(QIODevice::WriteOnly)) return;
  f.setPermissions(QFile::ReadOwner|QFile::WriteOwner);
  const auto bytes=QJsonDocument(m_last).toJson(QJsonDocument::Compact);
  if(f.write(bytes)==bytes.size()) f.commit();
}

QString PortDiagnostics::excludedRange(const QString& output, int port) {
  static const QRegularExpression range(R"(^\s*(\d{1,5})\s+(\d{1,5})\s*\*?\s*$)");
  bool parsed=false;
  for(const auto& line:output.split('\n')) {
    const auto match=range.match(line);
    if(!match.hasMatch()) continue;
    const int first=match.captured(1).toInt(), last=match.captured(2).toInt();
    if(first>last || last>65535) continue;
    parsed=true;
    if(port>=first && port<=last) return QString("%1–%2").arg(first).arg(last);
  }
  return parsed ? "해당 없음" : "확인 불가";
}

void PortDiagnostics::checkReservation(int port) {
#ifdef Q_OS_WIN
  wchar_t dir[MAX_PATH];
  const auto len=GetSystemDirectoryW(dir,MAX_PATH);
  if(!len || len>=MAX_PATH) return;
  auto* tool=new QProcess(this);
  tool->setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* args){
    args->flags |= CREATE_NO_WINDOW;
  });
  tool->setWorkingDirectory(QString::fromWCharArray(dir));
  const auto done=[this,tool,port,generation=m_generation](bool ok) {
    if(generation==m_generation) {
      const auto range=ok ? excludedRange(QString::fromLocal8Bit(tool->readAllStandardOutput()),port) : QStringLiteral("조회 불가");
      m_last["Windows 제외 범위"]=range;
      save();
    }
    tool->deleteLater();
  };
  connect(tool,QOverload<int,QProcess::ExitStatus>::of(&QProcess::finished),this,
          [done](int code,QProcess::ExitStatus status){ done(status==QProcess::NormalExit && code==0); });
  connect(tool,&QProcess::errorOccurred,this,[done](QProcess::ProcessError e){if(e==QProcess::FailedToStart) done(false);});
  QTimer::singleShot(5000,tool,[tool]{if(tool->state()!=QProcess::NotRunning) tool->kill();});
  tool->start(QString::fromWCharArray(dir)+"/netsh.exe",
              QStringList{"interface","ipv4","show","excludedportrange","protocol="+m_protocol.toLower()});
#else
  Q_UNUSED(port);
#endif
}

QString PortDiagnostics::failure(int port,QAbstractSocket::SocketError error,const QString& detail) {
  QString reason="수신 소켓 열기 실패";
  if(error==QAbstractSocket::AddressInUseError) reason="이미 사용 중인 주소 또는 포트";
  else if(error==QAbstractSocket::SocketAccessError) reason="접근 거부 · 포트 예약 또는 권한 확인";
  else if(error==QAbstractSocket::SocketAddressNotAvailableError) reason="사용할 수 없는 주소";
  if(m_pending && m_last.value("오류 구분")==reason && m_last.value("오류 포트").toInt()==port) {
    ++m_attempts;
    return {};
  }
  ++m_generation;
  m_pending=true;
  m_attempts=0;
  m_last={{"오류 포트",port},{"최초 실패 UTC",now()},{"오류 구분",reason},
          {"오류 상세",detail.left(240)},{"사용 프로그램","확인 불가"},{"Windows 제외 범위","확인 불가"}};
#ifdef Q_OS_WIN
  m_last["사용 프로그램"]=ownerList(m_protocol,port);
#endif
  save();
  checkReservation(port);
  const auto message=QString("%1 %2번 수신 실패 · %3. 자동 재시도합니다.").arg(m_protocol).arg(port).arg(reason);
  AdminAudit::record("network","port-error",message+" "+m_last.value("사용 프로그램").toString());
  return message+"\n포트 사용 확인 · "+m_last.value("사용 프로그램").toString();
}

QString PortDiagnostics::recovered(int port) {
  if(!m_pending && (m_last.isEmpty() || m_last.contains("복구 UTC") || m_last.value("오류 포트").toInt()!=port)) return {};
  if(m_pending) m_last["재시도 횟수"]=++m_attempts;
  m_pending=false;
  m_last["복구 UTC"]=now();
  save();
  const auto message=QString("%1 %2번 수신이 복구되었습니다.").arg(m_protocol).arg(port);
  AdminAudit::record("network","port-recovered",message);
  return message;
}

QJsonObject PortDiagnostics::report(int actualPort,bool ready) const {
  auto data=m_last;
  data["현재 상태"]=!ready ? "네트워크 대기" : actualPort>0 ? "수신 중" : "자동 재시도 중";
  if(actualPort>0) data["현재 수신 포트"]=actualPort;
  if(m_pending) data["재시도 횟수"]=m_attempts;
  return data;
}
