// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <QAbstractSocket>
#include <QJsonObject>

class PortDiagnostics : public QObject {
public:
  explicit PortDiagnostics(const QString& protocol);
  QString failure(int port, QAbstractSocket::SocketError error, const QString& detail);
  QString recovered(int port);
  QJsonObject report(int actualPort, bool ready) const;
  static QString excludedRange(const QString& output, int port);
private:
  void save() const;
  void checkReservation(int port);
  QString m_protocol;
  QJsonObject m_last;
  bool m_pending = false;
  int m_attempts = 0;
  quint64 m_generation = 0;
};
