// SPDX-License-Identifier: GPL-3.0-or-later
#include "remoteaccess.h"
#include <QNetworkInterface>
bool RemoteAccess::allowedAddress(const QHostAddress& address) {
  bool ok = false;
  const quint32 value = address.toIPv4Address(&ok);
  // IPv4-mapped IPv6 sockets represent the same IPv4 endpoint, not an IPv6 exemption.
  return ok && (value & 0xffff0000u) == 0xc0a80000u && value != 0xc0a80000u && value != 0xc0a8ffffu;
}
bool RemoteAccess::allowedConnection(const QHostAddress& local, const QHostAddress& peer) {
  return allowedAddress(local) && allowedAddress(peer);
}
bool RemoteAccess::activeLocalAddress(const QHostAddress& address) {
  bool valid = false;
  const auto expected = address.toIPv4Address(&valid);
  if(!valid) return false;
  for(const auto& adapter : QNetworkInterface::allInterfaces()) {
    if(!(adapter.flags() & QNetworkInterface::IsUp) || !(adapter.flags() & QNetworkInterface::IsRunning)) continue;
    for(const auto& entry : adapter.addressEntries()) {
      bool ipv4 = false; const auto value = entry.ip().toIPv4Address(&ipv4);
      if(ipv4 && value == expected) return true;
    }
  }
  return false;
}
bool RemoteAccess::hasLocalNetwork() {
  for(const auto& adapter : QNetworkInterface::allInterfaces()) {
    if(!(adapter.flags() & QNetworkInterface::IsUp) || !(adapter.flags() & QNetworkInterface::IsRunning)) continue;
    for(const auto& entry : adapter.addressEntries()) if(allowedAddress(entry.ip())) return true;
  }
  return false;
}

bool RemoteAccess::allowedAdministratorConnection(const QHostAddress& local, const QHostAddress& peer) {
  bool ok=false;
  return allowedConnection(local,peer) && peer.toIPv4Address(&ok)==0xc0a80ad4u && ok;
}
