// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef ADMINVIEWSESSION_H
#define ADMINVIEWSESSION_H
#include <QObject>
#include <QStringList>
#include <QJsonObject>
#include <QPointer>
#include <functional>
class QTimer;
class QWidget;

class AdminViewSession : public QObject {
  Q_OBJECT
public:
  using AddressProvider = std::function<QStringList()>;
  using Clock = std::function<qint64()>;
  explicit AdminViewSession(QObject* parent = nullptr, AddressProvider addresses = {}, Clock clock = {});
  static bool designatedAddress(const QStringList& addresses);
  bool designated() const;
  static bool isDesignatedPc();
  bool canSave() const;
  void setParentSession(AdminViewSession* session){if(session!=this){m_parentSession=session;m_hasParentSession=session!=nullptr;}}
  quint64 generation() const { return m_generation; }
  void begin();
  void setMaximumDuration(int milliseconds){m_maximumDuration=milliseconds;}
  void clear();
  void refresh();
signals:
  void availabilityChanged();
  void expired();
private:
  AddressProvider m_addresses;
  QTimer* m_expiry;
  Clock m_clock;
  qint64 m_started = 0;
  int m_maximumDuration = 0;
  QPointer<AdminViewSession> m_parentSession;
  bool m_hasParentSession=false;
  bool m_active = false;
  quint64 m_generation = 0;
  bool m_designated = false;
};
void saveAdminView(QWidget* parent, AdminViewSession* session, const QString& html, QJsonObject data);
#endif
