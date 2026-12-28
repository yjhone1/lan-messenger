// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/settings.h"
#include "core/shared.h"
#include <QCryptographicHash>
#include <QFile>
#include <QSaveFile>
#include <QTemporaryDir>

// Names are for display only. Never restore addresses, capabilities or sessions.
struct RosterFile {
  QList<Group> groups;
  QMap<QString,QString> assignments,names;
  static QByteArray bytes(const QString& path) {
    QFile f(path);
    if(!f.open(QIODevice::ReadOnly) || f.size()>16*1024*1024) return {};
    return f.readAll();
  }
  static bool replace(const QString& path,const QByteArray& data) {
    QSaveFile f(path);
    return !data.isEmpty() && f.open(QIODevice::WriteOnly) && f.write(data)==data.size() &&
           f.commit() && bytes(path)==data;
  }
  static QByteArray checksum(const QByteArray& body) {
    return QCryptographicHash::hash(body,QCryptographicHash::Sha256).toHex();
  }
  bool read(const QString& path,bool legacy) {
    auto data=bytes(path);
    if(data.isEmpty()) return false;
    const QByteArray marker=";lmc-roster-v1 ";
    if(data.startsWith(marker)) {
      const int newline=data.indexOf('\n');
      if(newline!=marker.size()+64 || data.mid(marker.size(),64)!=checksum(data.mid(newline+1))) return false;
    } else if(!legacy) return false;
    QSettings cfg(path,QSettings::IniFormat);
    RosterFile result;
    int n=cfg.beginReadArray(IDS_GROUPHDR);
    if(n<1 || n>10000) return false;
    for(int i=0;i<n;++i) {
      cfg.setArrayIndex(i);
      result.groups.append(Group(cfg.value(IDS_GROUP).toString(),cfg.value(IDS_GROUPNAME).toString()));
    }
    cfg.endArray();
    n=cfg.beginReadArray(IDS_GROUPMAPHDR);
    if(n<0 || n>100000) return false;
    for(int i=0;i<n;++i) {
      cfg.setArrayIndex(i);
      const auto id=cfg.value(IDS_USER).toString();
      if(id.isEmpty()) continue;
      result.assignments[id]=cfg.value(IDS_GROUP).toString();
      const auto name=cfg.value("LastNameShown").toString();
      if(!name.isEmpty()) result.names[id]=name;
    }
    cfg.endArray();
    if(cfg.status()!=QSettings::NoError) return false;
    *this=result;
    return true;
  }
  bool load(const QString& path,QString& status) {
    const auto backup=path+".bak";
    if(read(path,!QFile::exists(backup))) { status="정상"; return true; }
    if(read(backup,false)) {
      status=replace(path,bytes(backup))?"백업에서 복원 완료":"백업 사용 중 · 원본 복원 실패";
      return true;
    }
    if(read(path,true)) { status="기존 그룹 파일 사용"; return true; }
    status=(QFile::exists(path)||QFile::exists(backup))?"그룹 파일 및 백업 읽기 실패":"첫 실행 · 저장된 그룹 없음";
    return false;
  }
  QString save(const QString& path) const {
    QTemporaryDir temp;
    if(!temp.isValid()) return "그룹 저장 실패 · 임시 폴더";
    const auto staged=temp.filePath("groups.ini");
    {
      QSettings cfg(staged,QSettings::IniFormat);
      cfg.beginWriteArray(IDS_GROUPHDR,groups.size());
      for(int i=0;i<groups.size();++i) {
        cfg.setArrayIndex(i);
        cfg.setValue(IDS_GROUP,groups[i].id);
        cfg.setValue(IDS_GROUPNAME,groups[i].name);
      }
      cfg.endArray();
      cfg.beginWriteArray(IDS_GROUPMAPHDR,assignments.size());
      int index=0;
      for(auto it=assignments.cbegin();it!=assignments.cend();++it) {
        cfg.setArrayIndex(index++);
        cfg.setValue(IDS_USER,it.key());
        cfg.setValue(IDS_GROUP,it.value());
        if(names.contains(it.key())) cfg.setValue("LastNameShown",names.value(it.key()));
      }
      cfg.endArray();
      cfg.sync();
      if(cfg.status()!=QSettings::NoError) return "그룹 저장 실패 · 임시 파일";
    }
    RosterFile check;
    if(!check.read(staged,true) || check.groups!=groups || check.assignments!=assignments || check.names!=names)
      return "그룹 저장 실패 · 내용 검증";
    for(int i=0;i<groups.size();++i)
      if(groups[i].name!=check.groups[i].name) return "그룹 저장 실패 · 이름 검증";
    const auto body=bytes(staged);
    const auto data=";lmc-roster-v1 "+checksum(body)+"\n"+body;
    if(!replace(path,data)) return "그룹 저장 실패 · 원본 기록 또는 검증";
    if(!replace(path+".bak",data)) return "그룹 저장 완료 · 백업 실패";
    return "그룹 저장 및 백업 검증 완료";
  }
};
