// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <QByteArray>
#include <QMap>
#include <QString>

// A reply or timer may only finish the exact request that created it.
class PendingRemote {
  struct Entry { QString nonce; QByteArray key; };
  QMap<QString, Entry> requests;
public:
  bool contains(const QString& peer) const { return requests.contains(peer); }
  bool begin(const QString& peer, const QString& nonce, const QByteArray& key) {
    if (peer.isEmpty() || nonce.isEmpty() || key.isEmpty() || contains(peer)) return false;
    requests.insert(peer, Entry{nonce, key});
    return true;
  }
  QByteArray take(const QString& peer, const QString& nonce) {
    auto it = requests.find(peer);
    if (it == requests.end() || nonce.isEmpty() || it->nonce != nonce) return {};
    QByteArray key;
    key.swap(it->key);
    requests.erase(it);
    return key;
  }
  bool finish(const QString& peer, const QString& nonce) {
    auto key = take(peer, nonce);
    if (key.isEmpty()) return false;
    key.fill(0);
    return true;
  }
  void clear() {
    for (auto& entry : requests) entry.key.fill(0);
    requests.clear();
  }
};
