// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef AGENTMANAGERDIALOG_H
#define AGENTMANAGERDIALOG_H
#include <QDialog>
#include <QJsonObject>
#include <QJsonArray>
#include "adminviewsession.h"
class QTableWidget;
class QLabel;
class QPushButton;
class QPlainTextEdit;

class AgentManagerDialog : public QDialog {
  Q_OBJECT
public:
  AgentManagerDialog(const QString& target, const QString& name, QWidget* parent = nullptr, AdminViewSession::AddressProvider addresses = {});
  void reject() override;
  QString target() const { return m_target; }
  void setResult(const QJsonObject& result);
  void setStatus(const QString& text);
  void setScanResult(const QJsonObject& result);
  void setScanStatus(const QString& text);
  void importCatalogEntry(const QJsonObject& entry);
  void importCatalogEntries(const QJsonArray& entries, bool block);
signals:
  void catalogRequested();
  void scanRequested();
  void scanCancelled();
  void operationRequested(const QJsonObject& command);
private:
  void submit(QJsonObject command);
  void advanceBatch();
  QJsonArray selectedAgents() const;
  void setSelectedPolicy(bool allowed);
  void confirmBatch(const QJsonArray& commands, const QStringList& summary, const QString& title, const QString& notice);
  void edit(bool existing, const QJsonObject& initial = {});
  void updateControls();
  QString m_target;
  QJsonObject m_state;
  QJsonObject m_pendingCatalog;
  QJsonArray m_pendingBatch, m_batchCommands;
  bool m_pendingBatchBlock = false, m_batchActive = false;
  int m_batchCompleted = 0;
  QString m_receivedUtc;
  QTableWidget* m_table;
  QLabel* m_status;
  QLabel* m_modeStatus;
  QPushButton* m_scan;
  QPushButton* m_cancelScan;
  bool m_scanPending=false;
  QPlainTextEdit* m_scanDetails;
  AdminViewSession* m_scanSession;
  QJsonObject m_lastScan;
  QPushButton *m_enableEnforcement, *m_disableEnforcement;
  QPushButton *m_refresh, *m_add, *m_edit, *m_remove, *m_allow, *m_block;
  bool m_busy = false;
  AdminViewSession* m_session;
};
#endif
