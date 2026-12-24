// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/shared.h"
#include "remoteaccess.h"
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>

// Display-only discovery history. Never resolve a management request from this file.
class PeerHistory {
public:
  static bool visible(const User& user) {
    const int index = Helper::statusIndexFromCode(user.status);
    return !user.id.isEmpty() && user.id.size()<=256 &&
        (index<0 || statusType[index]!=StatusTypeOffline) &&
        RemoteAccess::allowedAddress(QHostAddress(user.address));
  }
  void load(const QString& path) {
    if(m_path==path) return;
    m_path=path;
    m_rows={};
    QFile file(path);
    if(!file.open(QIODevice::ReadOnly) || file.size()>8*1024*1024) return;
    const auto rows=QJsonDocument::fromJson(file.readAll()).object();
    for(auto it=rows.begin();it!=rows.end();++it) {
      const auto row=it.value().toObject();
      User user;
      user.id=it.key();
      user.name=row.value("name").toString();
      user.address=row.value("ip").toString();
      user.version=row.value("version").toString();
      const auto seen=QDateTime::fromString(row.value("seen").toString(),Qt::ISODate);
      if(seen.isValid()) remember(user,seen);
    }
  }
  void remember(const User& user,const QDateTime& seen=QDateTime::currentDateTimeUtc()) {
    if(!visible(user)) return;
    m_rows[user.id]=QJsonObject{{"name",user.name.left(128)},{"ip",user.address},
        {"version",user.version.left(48)},{"seen",seen.toUTC().toString(Qt::ISODate)}};
  }
  bool save() const {
    if(m_path.isEmpty()) return false;
    QDir().mkpath(QFileInfo(m_path).absolutePath());
    QSaveFile file(m_path);
    if(!file.open(QIODevice::WriteOnly)) return false;
    file.setPermissions(QFile::ReadOwner|QFile::WriteOwner);
    auto bytes=QJsonDocument(m_rows).toJson(QJsonDocument::Compact);
    return bytes.size()<=8*1024*1024 && file.write(bytes)==bytes.size() && file.commit();
  }
  QJsonObject rows() const { return m_rows; }
private:
  QString m_path;
  QJsonObject m_rows;
};
