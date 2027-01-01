// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QFile>
#ifdef Q_OS_WIN
#include <windows.h>
#endif

// Accept a process identifier only. No executable path is taken from a local message.
class DashboardLauncher {
public:
  DashboardLauncher() = default;
  Q_DISABLE_COPY(DashboardLauncher)
  ~DashboardLauncher() {
#ifdef Q_OS_WIN
    if(lock!=INVALID_HANDLE_VALUE) CloseHandle(lock);
#endif
  }
  bool verify(quint32 pid) {
#ifdef Q_OS_WIN
    if(!pid || lock!=INVALID_HANDLE_VALUE) return false;
    HANDLE proc=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
    if(!proc) return false;
    wchar_t buffer[32768];
    DWORD size=32768;
    const bool found=QueryFullProcessImageNameW(proc,0,buffer,&size);
    CloseHandle(proc);
    if(!found) return false;
    const auto original=QString::fromWCharArray(buffer,int(size));
    if(original.size()<4 || original.at(1)!=':' ||
       GetDriveTypeW(original.left(3).toStdWString().c_str())!=DRIVE_FIXED) return false;
    const auto path=QFileInfo(original).canonicalFilePath();
    if(path.isEmpty() || !path.endsWith(".exe",Qt::CaseInsensitive)) return false;
    lock=CreateFileW(QDir::toNativeSeparators(path).toStdWString().c_str(),GENERIC_READ,
                     FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(lock==INVALID_HANDLE_VALUE) return false;
    // Keep the approved image read-locked through authentication and CreateProcess.
    LARGE_INTEGER bytes{};
    if(!GetFileSizeEx(lock,&bytes) || bytes.QuadPart!=3299840) return false;
    QCryptographicHash hash(QCryptographicHash::Sha256);
    char block[32768];
    DWORD count=0;
    do {
      if(!ReadFile(lock,block,sizeof block,&count,nullptr)) return false;
      if(count) hash.addData(block,int(count));
    } while(count);
    if(hash.result().toHex()!="fe7bab75e5ad6f723eef0aa9177bf6b36b7ed1c51f257c46f0c942ef58229ca3") return false;
    program=path;
    return true;
#else
    Q_UNUSED(pid);
    return false;
#endif
  }
  QString executable() const { return program; }
private:
  QString program;
#ifdef Q_OS_WIN
  HANDLE lock=INVALID_HANDLE_VALUE;
#endif
};
