// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <QElapsedTimer>
#include <QJsonObject>
#include <functional>

class RosterRecovery {
public:
  RosterRecovery();
  void check(const QJsonObject& stats, bool connected, const std::function<void()>& repair);
  QJsonObject report() const { return m_last; }
  void interrupt();
private:
  void save();
  void finish(const QString& result, const QJsonObject& stats);
  QJsonObject m_last;
  QElapsedTimer m_cooldown;
  bool m_suspect=false;
  bool m_verifying=false;
};
