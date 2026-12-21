// SPDX-License-Identifier: GPL-3.0-or-later
#include "resumemonitor.h"
#include <QCoreApplication>
#include <QDateTime>
#include <QGuiApplication>
#include <QWindow>
#ifdef Q_OS_WIN
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wtsapi32.h>
#endif

ResumeMonitor::ResumeMonitor(QObject* parent) : QObject(parent) {
  m_timer.setInterval(2000);
  connect(&m_timer, &QTimer::timeout, this, &ResumeMonitor::poll);
}
ResumeMonitor::~ResumeMonitor() { stop(); }
void ResumeMonitor::start(bool nativeNotifications) {
  stop();
  m_active = true; m_native = nativeNotifications;
  m_lastPoll = QDateTime::currentMSecsSinceEpoch();
  m_saverKnown = false;
#ifdef Q_OS_WIN
  if(m_native && qobject_cast<QGuiApplication*>(QCoreApplication::instance())) {
    m_window = new QWindow();
    m_window->setFlags(Qt::Tool | Qt::FramelessWindowHint);
    m_window->create(); // Hidden top-level window receives power/session messages.
    QCoreApplication::instance()->installNativeEventFilter(this);
    registerSessionNotifications();
  }
#endif
  poll(); m_timer.start();
}
void ResumeMonitor::stop() {
  m_active = false; m_timer.stop();
#ifdef Q_OS_WIN
  if(m_registered && m_window) WTSUnRegisterSessionNotification(reinterpret_cast<HWND>(m_window->winId()));
  if(QCoreApplication::instance()) QCoreApplication::instance()->removeNativeEventFilter(this);
#endif
  m_registered = false;
  delete m_window; m_window = nullptr;
}
void ResumeMonitor::registerSessionNotifications() {
#ifdef Q_OS_WIN
  if(m_window && !m_registered)
    m_registered = WTSRegisterSessionNotification(reinterpret_cast<HWND>(m_window->winId()), NOTIFY_FOR_THIS_SESSION);
#endif
}
void ResumeMonitor::observe(qint64 nowMs, bool saverKnown, bool saverRunning) {
  if(!m_active) return;
  if(m_lastPoll && nowMs - m_lastPoll > 15000) emit recoveryRequested(QStringLiteral("긴 타이머 공백 또는 시스템 시각 변화 감지"));
  m_lastPoll = nowMs;
  if(saverKnown) {
    if(m_saverKnown && m_saverRunning && !saverRunning) emit recoveryRequested(QStringLiteral("화면보호기 해제"));
    m_saverKnown = true; m_saverRunning = saverRunning;
  }
}
void ResumeMonitor::poll() {
  bool known = false, running = false;
#ifdef Q_OS_WIN
  if(m_native) {
    registerSessionNotifications();
    BOOL value = FALSE;
    known = SystemParametersInfoW(SPI_GETSCREENSAVERRUNNING, 0, &value, 0);
    running = value != FALSE;
  }
#endif
  observe(QDateTime::currentMSecsSinceEpoch(), known, running);
}
void ResumeMonitor::resumed() { if(m_active) emit recoveryRequested(QStringLiteral("Windows 절전 복귀")); }
void ResumeMonitor::locked(){if(m_active)emit sessionLocked();}
void ResumeMonitor::unlocked() { if(m_active) emit recoveryRequested(QStringLiteral("Windows 잠금 해제 / 세션 재연결")); }
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
bool ResumeMonitor::nativeEventFilter(const QByteArray&, void* raw, qintptr*) {
#else
bool ResumeMonitor::nativeEventFilter(const QByteArray&, void* raw, long*) {
#endif
#ifdef Q_OS_WIN
  const auto* message = static_cast<MSG*>(raw);
  if(!m_active || !m_window || message->hwnd != reinterpret_cast<HWND>(m_window->winId())) return false;
  if(message->message == WM_POWERBROADCAST && (message->wParam == PBT_APMRESUMEAUTOMATIC || message->wParam == PBT_APMRESUMESUSPEND || message->wParam == PBT_APMRESUMECRITICAL)) resumed();
  if(message->message==WM_POWERBROADCAST && message->wParam==PBT_APMSUSPEND)locked();
  if(message->message==WM_WTSSESSION_CHANGE && (message->wParam==WTS_SESSION_LOCK || message->wParam==WTS_SESSION_LOGOFF || message->wParam==WTS_CONSOLE_DISCONNECT || message->wParam==WTS_REMOTE_DISCONNECT))locked();
  if(message->message == WM_WTSSESSION_CHANGE && (message->wParam == WTS_SESSION_UNLOCK || message->wParam == WTS_CONSOLE_CONNECT || message->wParam == WTS_REMOTE_CONNECT)) unlocked();
#else
  Q_UNUSED(raw);
#endif
  return false;
}
