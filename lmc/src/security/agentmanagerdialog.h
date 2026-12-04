// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef AGENTMANAGERDIALOG_H
#define AGENTMANAGERDIALOG_H
#include <QDialog>
#include <QJsonObject>
class QTableWidget;
class QLabel;
class QPushButton;

class AgentManagerDialog : public QDialog {
  Q_OBJECT
public:
  AgentManagerDialog(const QString& target, const QString& name, QWidget* parent = nullptr);
  QString target() const { return m_target; }
  void setResult(const QJsonObject& result);
  void setStatus(const QString& text);
signals:
  void operationRequested(const QJsonObject& command);
private:
  void submit(QJsonObject command);
  void edit(bool existing);
  void updateControls();
  QString m_target;
  QJsonObject m_state;
  QTableWidget* m_table;
  QLabel* m_status;
  QPushButton *m_refresh, *m_add, *m_edit, *m_remove, *m_allow, *m_block;
  bool m_busy = false;
};
#endif
