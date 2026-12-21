/****************************************************************************
**
** This file is part of LAN Messenger.
** 
** Copyright (c) 2010 - 2012 Qualia Digital Solutions.
** 
** Contact:  qualiatech@gmail.com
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

#include "remoteviewerwindow.h"
#include <QPainter>
#include <QAction>
#include <QMouseEvent>
#include <QKeyEvent>
#include <QWheelEvent>
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QMessageBox>
#include <QFileInfo>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

RemoteCanvasWidget::RemoteCanvasWidget(QWidget* parent)
  : QWidget(parent),
    m_fitToWindow(true),
    m_controlEnabled(false)
{
  setMouseTracking(true);
  setFocusPolicy(Qt::StrongFocus);
  setStyleSheet("background-color: #202020;");
}

void RemoteCanvasWidget::setPixmap(const QPixmap& pixmap) {
  m_pixmap = pixmap;
  if(m_remoteScreenSize.isEmpty()) {
    m_remoteScreenSize = pixmap.size();
  }
  if(!m_fitToWindow) {
    setFixedSize(m_pixmap.size());
  }
  update();
}

void RemoteCanvasWidget::setRemoteScreenSize(const QSize& size) {
  m_remoteScreenSize = size;
  update();
}

void RemoteCanvasWidget::setFitToWindow(bool fit) {
  m_fitToWindow = fit;
  if(m_fitToWindow) {
    setMinimumSize(320, 240);
    setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
  } else if(!m_pixmap.isNull()) {
    setFixedSize(m_pixmap.size());
  }
  update();
}

void RemoteCanvasWidget::setControlEnabled(bool enabled) {
  m_controlEnabled = enabled;
  if(m_controlEnabled) {
    setCursor(Qt::ArrowCursor);
  } else {
    setCursor(Qt::ForbiddenCursor);
  }
}

bool RemoteCanvasWidget::translateCoordinates(const QPoint& localPos, QPoint& hostPos) {
  if(m_pixmap.isNull() || m_remoteScreenSize.isEmpty())
    return false;

  if(m_fitToWindow) {
    QSize scaledSize = m_pixmap.size().scaled(size(), Qt::KeepAspectRatio);
    int offsetX = (width() - scaledSize.width()) / 2;
    int offsetY = (height() - scaledSize.height()) / 2;

    if(localPos.x() < offsetX || localPos.x() > offsetX + scaledSize.width() ||
       localPos.y() < offsetY || localPos.y() > offsetY + scaledSize.height()) {
      return false;
    }

    int hostX = (localPos.x() - offsetX) * m_remoteScreenSize.width() / scaledSize.width();
    int hostY = (localPos.y() - offsetY) * m_remoteScreenSize.height() / scaledSize.height();
    hostPos = QPoint(hostX, hostY);
    return true;
  } else {
    hostPos = localPos;
    return (hostPos.x() >= 0 && hostPos.x() < m_remoteScreenSize.width() &&
            hostPos.y() >= 0 && hostPos.y() < m_remoteScreenSize.height());
  }
}

void RemoteCanvasWidget::paintEvent(QPaintEvent* event) {
  Q_UNUSED(event);
  QPainter painter(this);
  painter.fillRect(rect(), QColor(32, 32, 32));

  if(m_pixmap.isNull()) {
    painter.setPen(Qt::white);
    painter.drawText(rect(), Qt::AlignCenter, tr("원격 화면을 기다리는 중…"));
    return;
  }

  if(m_fitToWindow) {
    QSize scaledSize = m_pixmap.size().scaled(size(), Qt::KeepAspectRatio);
    int offsetX = (width() - scaledSize.width()) / 2;
    int offsetY = (height() - scaledSize.height()) / 2;
    QRect targetRect(offsetX, offsetY, scaledSize.width(), scaledSize.height());
    painter.drawPixmap(targetRect, m_pixmap);
  } else {
    painter.drawPixmap(0, 0, m_pixmap);
  }
}

void RemoteCanvasWidget::mouseMoveEvent(QMouseEvent* event) {
  if(!m_controlEnabled)
    return;

  QPoint hostPos;
  if(translateCoordinates(event->pos(), hostPos)) {
    emit mouseMoved(hostPos.x(), hostPos.y());
  }
}

void RemoteCanvasWidget::mousePressEvent(QMouseEvent* event) {
  setFocus();
  if(!m_controlEnabled)
    return;

  QPoint hostPos;
  if(translateCoordinates(event->pos(), hostPos)) {
    emit mouseButtonPressed(REMOTE_MOUSE_PRESS, event->button(), hostPos.x(), hostPos.y());
  }
}

void RemoteCanvasWidget::mouseReleaseEvent(QMouseEvent* event) {
  if(!m_controlEnabled)
    return;

  QPoint hostPos;
  if(translateCoordinates(event->pos(), hostPos)) {
    emit mouseButtonReleased(REMOTE_MOUSE_RELEASE, event->button(), hostPos.x(), hostPos.y());
  }
}

void RemoteCanvasWidget::wheelEvent(QWheelEvent* event) {
  if(!m_controlEnabled)
    return;

  QPoint hostPos;
#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
  if(translateCoordinates(event->position().toPoint(), hostPos)) {
#else
  if(translateCoordinates(event->pos(), hostPos)) {
#endif
    emit mouseWheeled(event->angleDelta().y(), hostPos.x(), hostPos.y());
  }
}

void RemoteCanvasWidget::keyPressEvent(QKeyEvent* event) {
  if(!m_controlEnabled)
    return;

  emit keyPressed(REMOTE_KEY_PRESS, event->key(), event->modifiers());
  event->accept();
}

void RemoteCanvasWidget::keyReleaseEvent(QKeyEvent* event) {
  if(!m_controlEnabled)
    return;

  emit keyReleased(REMOTE_KEY_RELEASE, event->key(), event->modifiers());
  event->accept();
}

// --------------------------------------------------------------------------
// RemoteViewerWindow Implementation
// --------------------------------------------------------------------------

RemoteViewerWindow::RemoteViewerWindow(const QString& targetUserId, const QString& targetUserName, QWidget* parent)
  : QMainWindow(parent),
    m_targetUserId(targetUserId),
    m_targetUserName(targetUserName),
    m_client(new RemoteClient(this)),
    m_canvas(new RemoteCanvasWidget(this)),
    m_scrollArea(new QScrollArea(this)),
    m_frameCount(0)
{
  setWindowTitle(tr("원격 화면 - %1").arg(m_targetUserName.isEmpty() ? m_targetUserId : m_targetUserName));
  resize(1024, 768);

  // Setup toolbar
  QToolBar* toolBar = addToolBar(tr("원격 제어"));
  toolBar->setMovable(false);

  m_chkControl = new QCheckBox(tr("마우스·키보드 제어"), this);
  m_chkControl->setChecked(false);
  m_chkControl->setObjectName("desktopInput");
  m_controlAction = toolBar->addWidget(m_chkControl);
  m_assistance = new QPushButton(tr("Windows 원격 지원 요청"), this);
  m_assistance->setObjectName("windowsAssistance");
  m_assistanceAction = toolBar->addWidget(m_assistance);
  m_assistanceAction->setVisible(false);
  m_assistanceProcess = new QProcess(this);
  connect(m_assistance, &QPushButton::clicked, this, &RemoteViewerWindow::requestAssistance);
  connect(m_assistanceProcess, &QProcess::errorOccurred, this, [this](QProcess::ProcessError) {
    if (m_mode != WindowsAssistance) return;
    m_lblStatus->setText(tr("Windows 원격 지원 실행 실패"));
    m_assistanceAction->setEnabled(true);
  });
  connect(m_assistanceProcess, QOverload<int,QProcess::ExitStatus>::of(&QProcess::finished),
          this, [this](int, QProcess::ExitStatus) {
    if (m_mode != WindowsAssistance) return;
    m_assistanceAction->setEnabled(true);
    m_lblStatus->setText(tr("화면 보기 중 · Windows 원격 지원 종료"));
  });
  toolBar->addSeparator();

  m_chkFit = new QCheckBox(tr("창에 맞추기"), this);
  m_chkFit->setChecked(true);
  toolBar->addWidget(m_chkFit);
  toolBar->addSeparator();

  m_lblStatus = new QLabel(tr("연결 중…"), this);
  toolBar->addWidget(m_lblStatus);

  QWidget* spacer = new QWidget(this);
  spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
  toolBar->addWidget(spacer);

  m_btnDisconnect = new QPushButton(tr("연결 끊기"), this);
  toolBar->addWidget(m_btnDisconnect);

  // Setup canvas in scroll area
  m_scrollArea->setWidget(m_canvas);
  m_scrollArea->setWidgetResizable(true);
  m_scrollArea->setAlignment(Qt::AlignCenter);
  setCentralWidget(m_scrollArea);

  // Connect UI controls
  connect(m_chkControl, &QCheckBox::toggled, this, &RemoteViewerWindow::onControlToggled);
  connect(m_chkFit, &QCheckBox::toggled, this, &RemoteViewerWindow::onFitToggled);
  connect(m_btnDisconnect, &QPushButton::clicked, this, &RemoteViewerWindow::onDisconnectClicked);

  // Connect canvas inputs to client
  connect(m_canvas, &RemoteCanvasWidget::mouseMoved, m_client, &RemoteClient::sendMouseMove);
  connect(m_canvas, &RemoteCanvasWidget::mouseButtonPressed, m_client, &RemoteClient::sendMouseButton);
  connect(m_canvas, &RemoteCanvasWidget::mouseButtonReleased, m_client, &RemoteClient::sendMouseButton);
  connect(m_canvas, &RemoteCanvasWidget::mouseWheeled, m_client, &RemoteClient::sendMouseWheel);
  connect(m_canvas, &RemoteCanvasWidget::keyPressed, m_client, &RemoteClient::sendKeyEvent);
  connect(m_canvas, &RemoteCanvasWidget::keyReleased, m_client, &RemoteClient::sendKeyEvent);

  // Connect client events
  connect(m_client, &RemoteClient::connected, this, &RemoteViewerWindow::onConnected);
  connect(m_client, &RemoteClient::disconnected, this, &RemoteViewerWindow::onDisconnected);
  connect(m_client, &RemoteClient::connectionError, this, &RemoteViewerWindow::onConnectionError);
  connect(m_client, &RemoteClient::initInfoReceived, this, &RemoteViewerWindow::onInitInfoReceived);
  connect(m_client, &RemoteClient::frameReceived, this, &RemoteViewerWindow::onFrameReceived);

  resetControl();
  m_canvas->setFitToWindow(true);
}

RemoteViewerWindow::~RemoteViewerWindow() {
  if(m_client) {
    m_client->disconnect(this);
    m_assistanceProcess->disconnect(this);
    resetControl();
    m_client->disconnectFromHost();
  }
}

void RemoteViewerWindow::connectToHost(const QString& host, quint16 port, const QByteArray& token, const QByteArray& fingerprint) {
  m_lblStatus->setText(tr("%1:%2에 연결 중…").arg(host).arg(port));
  m_client->connectToHost(host, port, token, fingerprint);
}

void RemoteViewerWindow::closeEvent(QCloseEvent* event) {
  if(m_closing) {
    event->accept();
    return;
  }
  m_closing = true;
  resetControl();
  m_client->disconnectFromHost();
  emit viewerClosed(m_targetUserId);
  QMainWindow::closeEvent(event);
}

void RemoteViewerWindow::onConnected() {
  resetControl();
  m_lblStatus->setText(tr("연결됨 · 화면 정보 확인 중"));
}

void RemoteViewerWindow::onDisconnected() {
  resetControl();
  m_lblStatus->setText(tr("원격 연결이 종료되었습니다."));
}

void RemoteViewerWindow::onConnectionError(const QString& errorMsg) {
  resetControl();
  m_lblStatus->setText(tr("연결 실패: %1").arg(errorMsg));
}

void RemoteViewerWindow::resetControl() {
  m_mode = ViewOnly;
  m_chkControl->setChecked(false);
  m_controlAction->setEnabled(false);
  m_canvas->setControlEnabled(false);
  m_assistanceAction->setEnabled(false);
  m_controlAction->setVisible(false);
  m_assistanceAction->setVisible(false);
  if (m_assistanceProcess->state() != QProcess::NotRunning) m_assistanceProcess->terminate();
}

void RemoteViewerWindow::onInitInfoReceived(quint32 screenWidth, quint32 screenHeight, quint8 mode) {
  resetControl();
  if (m_closing || !screenWidth || !screenHeight) return;
  m_canvas->setRemoteScreenSize(QSize(screenWidth, screenHeight));
  m_mode = mode;
  m_controlAction->setVisible(mode == DesktopInput);
  m_controlAction->setEnabled(mode == DesktopInput);
  m_assistanceAction->setVisible(mode == WindowsAssistance || mode == WindowsPolicyBlocked);
  m_assistanceAction->setEnabled(false);
  if (mode == DesktopInput) {
    m_chkControl->setChecked(true);
  } else if (mode == WindowsPolicyBlocked) {
    m_lblStatus->setText(tr("화면 보기 전용 · 대상 PC의 Windows 원격 지원 정책 확인 필요"));
    m_assistance->setToolTip(tr("대상 PC에서 원격 지원 제공과 도우미의 제어 권한을 확인하십시오."));
  } else if (mode == WindowsAssistance) {
#ifdef Q_OS_WIN
    m_assistanceAction->setEnabled(!m_client->assistanceTarget().isNull());
    m_lblStatus->setText(m_assistance->isEnabled() ? tr("화면 보기 중 · 제어는 Windows에서 별도 승인") :
                         tr("화면 보기 전용 · 관리자 PC의 연결 주소를 확인하십시오."));
#else
    m_lblStatus->setText(tr("Windows 관리자 PC에서 원격 지원을 요청하십시오."));
#endif
  } else {
    m_lblStatus->setText(tr("화면 보기 전용 · 대상 PC의 입력 지원 여부를 확인할 수 없습니다."));
  }
}

void RemoteViewerWindow::requestAssistance() {
#ifdef Q_OS_WIN
  if (m_mode != WindowsAssistance || m_closing || m_assistanceProcess->state() != QProcess::NotRunning) return;
  const auto target = m_client->assistanceTarget();
  if (target.isNull()) return;
  wchar_t path[MAX_PATH];
  const auto length = GetSystemDirectoryW(path, MAX_PATH);
  const auto program = length && length < MAX_PATH
      ? QString::fromWCharArray(path, int(length)) + QStringLiteral("/msra.exe") : QString();
  if (!QFileInfo(program).isFile()) {
    m_lblStatus->setText(tr("관리자 PC에 Windows 원격 지원이 설치되어 있지 않습니다."));
    return;
  }
  m_assistanceAction->setEnabled(false);
  m_lblStatus->setText(tr("Windows 원격 지원 창에서 제어를 요청하십시오."));
  m_assistanceProcess->start(program, QStringList{QStringLiteral("/offerra"), target.toString()});
#endif
}

void RemoteViewerWindow::onFrameReceived(const QPixmap& pixmap) {
  m_frameCount++;
  m_canvas->setPixmap(pixmap);
}

void RemoteViewerWindow::onControlToggled(bool checked) {
  const bool active = checked && m_mode == DesktopInput && !m_closing;
  m_canvas->setControlEnabled(active);
  if (active) m_canvas->setFocus();
  if (m_mode == DesktopInput) m_lblStatus->setText(active ? tr("제어 중") : tr("화면 보기 전용"));
}

void RemoteViewerWindow::onFitToggled(bool checked) {
  m_canvas->setFitToWindow(checked);
}

void RemoteViewerWindow::onDisconnectClicked() {
  m_client->disconnectFromHost();
  close();
}
