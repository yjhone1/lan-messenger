// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <QDialog>
#include <QJsonObject>
#include <QMap>
#include "core/shared.h"
#include "adminviewsession.h"
class QTableWidget;
class QLabel;
class QTextBrowser;
class QTabWidget;
class QSpinBox;
class InstalledProgramsView;
class ManagementDialog : public QDialog {
  Q_OBJECT
public:
  explicit ManagementDialog(QWidget* parent = nullptr, AdminViewSession::AddressProvider addresses = {});
  bool pending(const QString& target,quint64 generation) const { return !m_expired && m_waiting && target==m_target && generation==m_generation; }
  void setPeers(const QList<User>& peers);
  void result(const QString& target, quint64 generation, const QJsonObject& data);
  void status(const QString& target, quint64 generation, const QString& text);
  InstalledProgramsView* programsView() const {
    return m_programs;
  }
signals:
  void operationRequested(const QString& target, quint64 generation, const QJsonObject& command);
  void installedProgramsRequested(const QString& target, quint64 generation);
  void diagnosticsRequested(const QString& target);
  void remoteRequested(const QString& target);
  void agentsRequested(const QString& target);
  void installerTransferRequested(const QString& target, const QString& path);

private:
  void renderPeers();
  void choose();
  void submit(QJsonObject command, bool confirm = false);
  void saveRegistry();
  void editAsset();
  void refreshControllers();
  void editRole(const QString& role);
  void clearResults();
  void expireConsole();
  QJsonObject selected(QTableWidget* table) const;
  AdminViewSession* m_consoleSession;
  AdminViewSession* m_resultSession;
  QTableWidget *m_peers, *m_processes, *m_services, *m_audit, *m_updates, *m_controllers;
  QTextBrowser* m_health;
  InstalledProgramsView* m_programs;
  QLabel* m_status;
  QTabWidget* m_tabs;
  QSpinBox* m_delay;
  QMap<QString, User> m_online;
  QJsonObject m_assets;
  QString m_target, m_approvedHash, m_approvedName;
  quint64 m_generation = 0;
  bool m_waiting = false;
  bool m_expired = false;
  QJsonObject m_result;
};
