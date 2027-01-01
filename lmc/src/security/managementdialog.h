// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <QDialog>
#include <QJsonObject>
#include <QMap>
#include <QSet>
#include "core/shared.h"
#include "adminviewsession.h"
#include "peerhistory.h"
class QTableWidget;
class QCheckBox;
class QComboBox;
class QLabel;
class QTextBrowser;
class QTabWidget;
class QSpinBox;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class InstalledProgramsView;
class lmcUserInfoWindow;
class AgentManagerDialog;
class ManagementDialog : public QDialog {
  Q_OBJECT
public:
  explicit ManagementDialog(QWidget* parent = nullptr, AdminViewSession::AddressProvider addresses = {});
  bool pending(const QString& target,quint64 generation) const { return !m_expired && ((m_waiting && target==m_target && generation==m_generation) || batchPending(target,generation)); }
  lmcUserInfoWindow* diagnosticsView() const { return m_diagnostics; }
  AgentManagerDialog* agentsView() const { return m_agents; }
  bool auxiliaryCurrent(const QString& target, quint64 generation) const { return !m_expired && target==m_target && generation==m_auxGeneration; }
  void authenticationProgress(const QString& target, const QString& text);
  void refreshDailyReports();
  void scheduleRemoteCheck(const QString& peer);
  void remotePending(const QString& peer);
  QByteArray dashboardRows(const QList<Group>& groups, const QString& self) const;
  bool openPanel(quint64 key, int page);
  void attachDashboard();
  void endDashboard() { expireConsole(); }
  void invalidatePeer(const QString& id);
  void setPeers(const QList<User>& peers);
  void restorePeers(const PeerHistory& history) { m_history=history; }
  void showDiagnostics(const QString& target,const QJsonObject& snapshot);
  void result(const QString& target, quint64 generation, const QJsonObject& data);
  void status(const QString& target, quint64 generation, const QString& text);
  InstalledProgramsView* programsView() const {
    return m_programs;
  }
signals:
  void operationRequested(const QString& target, quint64 generation, const QJsonObject& command);
  void installedProgramsRequested(const QString& target, quint64 generation);
  void diagnosticsRequested(const QString& target, quint64 generation);
  void agentOperationRequested(const QString& target, quint64 generation, const QJsonObject& command);
  void remoteRequested(const QString& target);
  void manualScanNotification(const QString& message, bool found);
  void cancelInspection(const QString& peer,quint64 generation);
  void connectionPasswordChanged(const QString& peer,const QString& password);
  void credentialVerified(const QString& peer,const QString& password);
  void installerTransferRequested(const QString& target, const QString& path);

private:
  bool batchPending(const QString& id,quint64 token) const {
    return token && m_batch.value(id)==token;
  }
  void startBatch(bool live=false);
  bool m_liveBatch=false;
  QPushButton* m_liveButton;
  void advanceBatch();
  void stopBatch();
  void finishRow(const QString& id,const QJsonObject& data);
  void updateBatch();
  void saveBatch();
  QMap<QString,quint64> m_batch;
  QMap<QString,int> m_batchRows;
  QStringList m_queue;
  void renderStability(int row,const QJsonObject& data);
  QComboBox* m_period;
  QMap<int,QJsonObject> m_reports;
  QTableWidget* m_stability;
  QPushButton *m_runBatch,*m_cancelBatch,*m_saveBatch;
  QCheckBox* m_errorsOnly;
  QLabel* m_progress;
  void renderPeers();
  void filterPeers();
  void choose();
  void selectTarget(const QString& target);
  bool submit(QJsonObject command, bool confirm = false);
  void refreshAuxiliary();
  void clearResults();
  void expireConsole();
  void updateCatalogControls();
  QJsonObject selected(QTableWidget* table) const;
  AdminViewSession* m_consoleSession;
  AdminViewSession* m_resultSession;
  QTableWidget *m_peers, *m_processes, *m_services, *m_updates, *m_dailyReports;
  QTextBrowser* m_health;
  QTextBrowser* m_remoteReport;
  void checkRemote();
  void showRemoteReport(const QJsonObject& report);
  lmcUserInfoWindow* m_diagnostics;
  AgentManagerDialog* m_agents = nullptr;
  QWidget* m_agentPage;
  QWidget* m_catalogPage;
  QTableWidget* m_catalogTable;
  QPlainTextEdit* m_catalogDetails;
  QPushButton* m_catalogImport;
  AdminViewSession::AddressProvider m_addresses;
  quint64 m_auxGeneration = 0;
  InstalledProgramsView* m_programs;
  QLabel* m_status;
  QLabel* m_authStatus;
  QLineEdit* m_targetPassword;
  QLabel* m_credentialStatus;
  QTabWidget* m_tabs;
  QSpinBox* m_delay;
  PeerHistory m_history;
  QLineEdit* m_search;
  QSet<QString> m_returned;
  QMap<QString, User> m_online;
  QJsonObject m_observations; // Per-window authenticated results; never used to populate the roster.
  QString m_target, m_approvedHash, m_approvedName;
  quint64 m_generation = 0;
  bool m_waiting = false;
  bool m_expired = false;
  bool m_attached = false;
  quint64 m_nextKey = 0;
  QMap<QString,quint64> m_keys, m_checkedKeys;
  QJsonObject m_result;
  QString m_operation;
};
