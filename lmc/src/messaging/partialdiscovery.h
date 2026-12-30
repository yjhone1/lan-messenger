// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <QHash>
#include <QSet>
#include <QString>

// Additional retries only. Normal periodic discovery continues independently.
class PartialDiscovery {
public:
  struct Requests {
    QSet<QString> direct;
    bool announce=false;
  };

  void found(const QString& id) { pending.remove(id); }
  void announced(qint64 now) { nextAnnouncement=now+30000; }

  Requests poll(qint64 now,const QSet<QString>& missing,const QSet<QString>& connected) {
    Requests requests;
    for(auto it=pending.begin();it!=pending.end();) {
      if(!missing.contains(it.key())) it=pending.erase(it);
      else ++it;
    }
    for(const auto& id:missing) {
      const bool direct=connected.contains(id);
      auto& retry=pending[id];
      if(retry.due<0 || retry.direct!=direct)
        retry=Retry{direct,0,now+(direct?2000:15000)};
      if(retry.sent>=2 || now<retry.due) continue;
      if(direct) requests.direct.insert(id);
      else if(now>=nextAnnouncement) requests.announce=true;
      else continue;
      ++retry.sent;
      retry.due=now+(direct?10000:60000);
    }
    if(requests.announce) announced(now);
    return requests;
  }
private:
  struct Retry { bool direct=false; int sent=0; qint64 due=-1; };
  QHash<QString,Retry> pending;
  qint64 nextAnnouncement=0;
};
