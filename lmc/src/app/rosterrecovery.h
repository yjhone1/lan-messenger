// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <QElapsedTimer>
#include <QJsonObject>
#include <QJsonArray>
#include <functional>

class QSettings;

class RosterRecovery {
public:
  enum class Mode { Live, Simulation };
  explicit RosterRecovery(Mode mode=Mode::Live);
  static QString emptyStatus(const QJsonObject& network);
  static QString listStatus(const QJsonObject& snapshot);
  static QString emptyDetails(const QJsonObject& network);
  void monitorEmpty(bool empty,const QJsonObject& network,const std::function<void()>& rediscover);
  QJsonObject diagnostics() const;
  void check(const QJsonObject& stats, bool connected, const std::function<void()>& repair);
  QJsonObject report() const { return m_last; }
  void interrupt();
  static bool verifyStatisticsStorage();
private:
  void readStatistics(QSettings& settings);
  void writeStatistics(QSettings& settings) const;
  void save();
  void finish(const QString& result, const QJsonObject& stats);
  void saveEmpty();
  Mode m_mode;
  QJsonObject m_empty;
  QElapsedTimer m_emptyDelay;
  QElapsedTimer m_lastSearch;
  QJsonArray m_history;
  int m_success=0, m_failure=0, m_interrupted=0;
  QJsonObject m_last;
  QElapsedTimer m_cooldown;
  bool m_suspect=false;
  bool m_verifying=false;
};
