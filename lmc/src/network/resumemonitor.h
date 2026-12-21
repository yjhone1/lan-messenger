// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef RESUMEMONITOR_H
#define RESUMEMONITOR_H
#include <QObject>
#include <QTimer>
#include <QAbstractNativeEventFilter>
class QWindow;
class ResumeMonitor : public QObject, public QAbstractNativeEventFilter {
  Q_OBJECT
public:
  explicit ResumeMonitor(QObject* parent = nullptr);
  ~ResumeMonitor() override;
  void start(bool nativeNotifications = true);
  void stop();
  bool sessionNotificationsActive() const { return m_registered; }
  void observe(qint64 nowMs, bool saverKnown, bool saverRunning);
  void resumed();
  void unlocked();
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
  bool nativeEventFilter(const QByteArray&, void*, qintptr*) override;
#else
  bool nativeEventFilter(const QByteArray&, void*, long*) override;
#endif
signals:
  void sessionInterrupted();
  void recoveryRequested(const QString& reason);
private:
  void poll();
  void registerSessionNotifications();
  QTimer m_timer;
  QWindow* m_window = nullptr;
  qint64 m_lastPoll = 0;
  bool m_active = false, m_saverKnown = false, m_saverRunning = false;
  bool m_native = false, m_registered = false;
};
#endif
