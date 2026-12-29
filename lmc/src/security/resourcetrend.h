// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <QJsonObject>
#include <QList>

class ResourceTrend {
  struct Point { qint64 time, bytes, handles; };
  QList<Point> samples;
public:
  void add(qint64 time,qint64 bytes,qint64 handles) {
    if(bytes<0 || handles<0) return;
    if(!samples.isEmpty() && (time<samples.last().time || time-samples.last().time>60000))
      samples.clear();
    while(!samples.isEmpty() && (time-samples.first().time>3600000 || samples.size()>=361))
      samples.removeFirst();
    samples.append(Point{time,bytes,handles});
  }
  QJsonObject report(qint64 now) const {
    if(samples.isEmpty() || now<samples.last().time || now-samples.last().time>60000) return {};
    const auto a=samples.first(),b=samples.last();
    const auto bytes=b.bytes-a.bytes,handles=b.handles-a.handles;
    const bool enough=samples.size()>=20 && b.time-a.time>=300000;
    return {{"bytes",double(b.bytes)},{"handles",double(b.handles)},
            {"seconds",int((b.time-a.time)/1000)},{"samples",int(samples.size())},
            {"bytesDelta",double(bytes)},{"handlesDelta",double(handles)},{"enough",enough},
            {"memoryGrowth",enough && bytes>=32*1024*1024 && bytes>=a.bytes/5},
            {"handleGrowth",enough && handles>=100 && handles>=a.handles/5}};
  }
};
