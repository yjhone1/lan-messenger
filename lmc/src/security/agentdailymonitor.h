// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <QObject>
#include <QDateTime>
#include <QJsonArray>
#include <QHostAddress>
#include <functional>
#include "aiagentblocker.h"
class QTimer;
class AgentDailyMonitor : public QObject {
  Q_OBJECT
public:
  using Clock = std::function<QDateTime()>;
  using Collector = std::function<QJsonObject(const QList<AiAgentSpec>&)>;
  explicit AgentDailyMonitor(QObject* parent = nullptr, Clock clock = {}, Collector collector = {});
  void start();
  void stop();
  bool running() const { return m_running; }
  void tick();
  static QString dueDay(const QDateTime& now, const QString& lastDay);
  static QList<AiAgentSpec> specsForScan(const QList<AiAgentSpec>& specs, bool manual);
  static QJsonObject collect(const QList<AiAgentSpec>& specs);
  static QJsonObject matchProcesses(const QList<AiAgentSpec>& specs, const QStringList& executables);
  static QString detectionLabel(const QJsonObject& match);
  static QString reportSummary(const QJsonObject& report);
  static bool hasNonReferenceMatches(const QJsonObject& report);
  static QJsonObject inspectNow(const QList<AiAgentSpec>& specs, Collector collector = {});
  static bool validReport(const QJsonObject& report);
  static bool allowedRoute(const QHostAddress& local, const QHostAddress& peer, bool receivingAtAdmin);
  static QJsonArray pending();
  static bool acknowledge(const QString& reportId);
  static QJsonArray received();
  // 1=new report, 0=already recorded, -1=invalid or storage failure. Never runs a command.
  static int receive(const QString& peer, const QString& name, const QString& address, const QJsonObject& report);
signals:
  void reportReady();
private:
  Clock m_clock;
  Collector m_collector;
  QTimer* m_timer;
  bool m_running = false, m_busy = false;
};
