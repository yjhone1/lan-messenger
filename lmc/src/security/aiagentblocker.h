/****************************************************************************
**
** This file is part of LAN Messenger.
**
** Copyright (c) 2010 - 2026 LAN Messenger Contributors.
**
** LAN Messenger is free software: you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation, either version 3 of the License, or
** (at your option) any later version.
**
** LAN Messenger is distributed in the hope that it will be useful,
** but WITHOUT ANY WARRANTY; without even the implied warranty of
** MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
** GNU General Public License for more details.
**
** You should have received a copy of the GNU General Public License
** along with LAN Messenger.  If not, see <http://www.gnu.org/licenses/>.
**
****************************************************************************/

#ifndef AIAGENTBLOCKER_H
#define AIAGENTBLOCKER_H

#include <QList>
#include <QJsonObject>
#include <QMap>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>

struct AiAgentSpec {
  QString key;
  QString name;
  QString processBinary;
  QString category;
  QString riskLevel;
  QString description;
  QStringList matchExecutables;
  QStringList matchCmdSignatures;
  bool processControl = true;
};

class AiAgentBlocker : public QObject {
  Q_OBJECT

public:

  static AiAgentBlocker* instance();

  static const QList<AiAgentSpec>& specs();
  static QMap<QString, bool> defaultPolicy();
  static QString serializePolicy(const QMap<QString, bool>& policyMap);
  static QMap<QString, bool> deserializePolicy(const QString& serialized);

  // Pure helper for matching an OS process/command line against blocked AI agents.
  // Normal web browsers (LLM web usage) and unrelated system binaries are never matched.
  static QString matchBlockedAgentKey(const QString& processName,
                                      const QString& commandLine,
                                      const QMap<QString, bool>& policyMap);

  QMap<QString, bool> policy() const;
  bool isAllowed(const QString& key) const;
  void setAgentAllowed(const QString& key, bool allowed);
  void setPolicy(const QMap<QString, bool>& newPolicy);
  void setAllAllowed(bool allowed);
  // Custom entries match exact executable names only; new/edited entries start allowed.
  bool saveCustomAgent(const QString& key, const QString& name, const QStringList& executables, QString* error = nullptr);
  bool removeCustomAgent(const QString& key);
  static bool isCustomAgent(const QString& key);
  static bool validateCustomAgent(AiAgentSpec& spec, QString* error);
  static int controlGroup(const AiAgentSpec& spec);
  static QString controlGroupLabel(int group);
  static QString controlLabel(const QJsonObject& entry);

  QString serializedPolicy() const;
  void applySerializedPolicy(const QString& serialized);

  void start(int intervalMs = 3000);
  void stop();
  void setEnforcementEnabled(bool enabled);
  bool enforcementEnabled() const { return m_enforcementEnabled; }
  bool monitoring() const { return m_scanTimer->isActive(); }
  QJsonObject managementSnapshot() const;
  static int blockedCount(const QJsonObject& state);
  static QString enforcementStatus(const QJsonObject& state);
  // Caller must authenticate the target administrator before accepting a command.
  QJsonObject applyManagementCommand(const QJsonObject& command);

public slots:
  int enforceNow();

signals:
  void specsChanged();
  void agentProcessBlockFailed(const QString& processName, qint64 pid, const QString& reason);
  void policyChanged(const QMap<QString, bool>& policyMap);
  void agentProcessBlocked(const QString& agentKey,
                           const QString& agentName,
                           const QString& processName,
                           qint64 pid);

private:
  explicit AiAgentBlocker(QObject* parent = nullptr);
  ~AiAgentBlocker() override;

  void loadFromSettings();
  void saveToSettings() const;
  static const QList<AiAgentSpec>& builtInSpecs();
  static QList<AiAgentSpec>& registry();
  static void saveCustomSpecs();

  void updateEnforcementTimer();
  bool m_enforcementEnabled = false, m_started = false;
  int m_interval = 3000;
  QMap<QString, bool> m_policy;
  QTimer* m_scanTimer;
};

#endif // AIAGENTBLOCKER_H
