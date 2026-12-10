// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "adminviewsession.h"
#include <QWidget>
#include <QJsonObject>
class QTableWidget;
class QLabel;
class QPushButton;
class InstalledProgramsView : public QWidget {
  Q_OBJECT
public:
  explicit InstalledProgramsView(QWidget* parent = nullptr, AdminViewSession::AddressProvider addresses = {});
  bool pending(const QString& target,quint64 generation) const { return m_waiting && target==m_target && generation==m_generation && m_session->designated(); }
  void setTarget(const QString& target);
  void result(const QString& target, quint64 generation, const QJsonObject& snapshot);
  void status(const QString& target, quint64 generation, const QString& text);
signals:
  void queryRequested(const QString& target, quint64 generation);
private:
  void clear();
  AdminViewSession* m_session;
  QTableWidget* m_table;
  QTableWidget* m_changes;
  QPushButton* m_baseline;
  QPushButton* m_compare;
  QLabel* m_status;
  QPushButton* m_refresh;
  QPushButton* m_save;
  QString m_target;
  quint64 m_generation = 0;
  bool m_waiting = false;
  QJsonObject m_snapshot;
};
