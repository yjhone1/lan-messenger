// SPDX-License-Identifier: GPL-3.0-or-later
#include "crashdump.h"
#include <QDir>
#include <QDateTime>
#include <QUuid>
#include <QRegularExpression>
#ifdef Q_OS_WIN
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dbghelp.h>
#endif

namespace {
bool installed=false;
QFileInfoList dumps(const QString& base) {
  QDir dir(base+"/crashes");
  QFileInfoList result;
  const QRegularExpression pattern("^lmc-[0-9a-f]{32}\\.dmp$");
  for(const auto& f:dir.entryInfoList({"lmc-*.dmp"},QDir::Files|QDir::NoSymLinks,QDir::Time))
    if(pattern.match(f.fileName()).hasMatch() && f.size()>0) result.append(f);
  return result;
}
#ifdef Q_OS_WIN
// Process lifetime resources. No Qt calls, DLL loading or heap allocation
// in the exception filter. The worker only dumps its own process.
HANDLE requested=nullptr,done=nullptr;
volatile LONG handling=0;
MINIDUMP_EXCEPTION_INFORMATION exceptionInfo{};
LPTOP_LEVEL_EXCEPTION_FILTER previous=nullptr;
decltype(&MiniDumpWriteDump) dumpWriter=nullptr;
wchar_t filename[MAX_PATH]{};
DWORD WINAPI writer(void*) {
  if(WaitForSingleObject(requested,INFINITE)!=WAIT_OBJECT_0) return 1;
  HANDLE output=CreateFileW(filename,GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
  if(output!=INVALID_HANDLE_VALUE) {
    const BOOL ok=dumpWriter(GetCurrentProcess(),GetCurrentProcessId(),output,MiniDumpNormal,
                             &exceptionInfo,nullptr,nullptr);
    CloseHandle(output);
    if(!ok) DeleteFileW(filename);
  }
  SetEvent(done);
  return 0;
}
LONG WINAPI capture(EXCEPTION_POINTERS* info) {
  if(InterlockedCompareExchange(&handling,1,0)==0) {
    exceptionInfo.ThreadId=GetCurrentThreadId();
    exceptionInfo.ExceptionPointers=info;
    exceptionInfo.ClientPointers=FALSE;
    if(SetEvent(requested)) WaitForSingleObject(done,8000);
  }
  return previous?previous(info):EXCEPTION_CONTINUE_SEARCH;
}
#endif
}

void CrashDump::install(const QString& diagnostics) {
#ifdef Q_OS_WIN
  if(installed || !QDir().mkpath(diagnostics+"/crashes")) return;
  const auto existing=dumps(diagnostics);
  for(int i=3;i<existing.size();++i) QFile::remove(existing.at(i).absoluteFilePath());
  const auto name=QDir::toNativeSeparators(diagnostics+"/crashes/lmc-"+QUuid::createUuid().toString(QUuid::Id128)+".dmp");
  if(name.size()>=MAX_PATH) return;
  filename[name.toWCharArray(filename)]=0;
  wchar_t system[MAX_PATH]{};
  const auto length=GetSystemDirectoryW(system,MAX_PATH);
  if(!length || length>=MAX_PATH) return;
  const auto dll=QString::fromWCharArray(system)+"\\dbghelp.dll";
  const auto module=LoadLibraryW(reinterpret_cast<LPCWSTR>(dll.utf16()));
  if(!module) return;
  dumpWriter=reinterpret_cast<decltype(dumpWriter)>(GetProcAddress(module,"MiniDumpWriteDump"));
  if(!dumpWriter) { FreeLibrary(module); return; }
  requested=CreateEventW(nullptr,TRUE,FALSE,nullptr);
  done=CreateEventW(nullptr,TRUE,FALSE,nullptr);
  HANDLE worker=requested && done?CreateThread(nullptr,0,writer,nullptr,0,nullptr):nullptr;
  if(!worker) {
    if(requested) CloseHandle(requested);
    if(done) CloseHandle(done);
    FreeLibrary(module);
    return;
  }
  CloseHandle(worker);
  previous=SetUnhandledExceptionFilter(capture);
  installed=true;
#else
  Q_UNUSED(diagnostics);
#endif
}

QJsonObject CrashDump::status(const QString& diagnostics) {
  const auto existing=dumps(diagnostics);
  return {{"enabled",installed},{"count",int(existing.size())},
          {"latest",existing.isEmpty()?QString():existing.first().lastModified().toUTC().toString(Qt::ISODateWithMs)}};
}
