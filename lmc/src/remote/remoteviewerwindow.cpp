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
#include <QEvent>
#include <QMouseEvent>
#include <QKeyEvent>
#include <QWheelEvent>
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QMessageBox>

RemoteCanvasWidget::RemoteCanvasWidget(QWidget* parent)
  : QWidget(parent),
    m_fitToWindow(true),
    m_controlEnabled(false)
{
  setMouseTracking(true);
  setFocusPolicy(Qt::StrongFocus);
  setStyleSheet("background-color: #202020;");
}

void RemoteCanvasWidget::showMessage(const QString& message) {
  m_message = message;
  m_pixmap = {};
  setFitToWindow(true);
}

void RemoteCanvasWidget::setPixmap(const QPixmap& pixmap) {
  m_pixmap = pixmap;
  if(m_remoteScreenSize.isEmpty()) {
    m_remoteScreenSize = pixmap.size();
  }
  if(!m_fitToWindow && !m_pixmap.isNull()) {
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
    setMinimumSize(0, 0);
    setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
  } else if(!m_pixmap.isNull()) {
    setFixedSize(m_pixmap.size());
  }
  update();
}

void RemoteCanvasWidget::setControlEnabled(bool enabled) {
  if (m_controlEnabled && !enabled) emit releaseInputs();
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

  const QSize image = m_fitToWindow ? m_pixmap.size().scaled(size(), Qt::KeepAspectRatio) : m_pixmap.size();
  const QPoint origin = m_fitToWindow ? QPoint((width() - image.width()) / 2, (height() - image.height()) / 2) : QPoint();
  if (image.isEmpty() || !QRect(origin, image).contains(localPos)) return false;
  const auto p = localPos - origin;
  hostPos = QPoint(int(qint64(p.x()) * m_remoteScreenSize.width() / image.width()),
                   int(qint64(p.y()) * m_remoteScreenSize.height() / image.height()));
  return true;
}

void RemoteCanvasWidget::paintEvent(QPaintEvent* event) {
  Q_UNUSED(event);
  QPainter painter(this);
  painter.fillRect(rect(), QColor(32, 32, 32));

  if(m_pixmap.isNull()) {
    painter.setPen(Qt::white);
    painter.drawText(rect().adjusted(16,16,-16,-16), Qt::AlignCenter | Qt::TextWordWrap,
                     m_message.isEmpty() ? tr("원격 화면을 기다리는 중…") : m_message);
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
  } else emit releaseInputs();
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

void RemoteCanvasWidget::focusOutEvent(QFocusEvent* event) {
  if (m_controlEnabled) emit releaseInputs();
  QWidget::focusOutEvent(event);
}

bool RemoteCanvasWidget::event(QEvent* event) {
  if (m_controlEnabled && event->type() == QEvent::KeyPress) {
    auto* key = static_cast<QKeyEvent*>(event);
    if (key->key() == Qt::Key_Tab || key->key() == Qt::Key_Backtab) {
      keyPressEvent(key);
      return true;
    }
  }
  return QWidget::event(event);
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

  if (event->isAutoRepeat()) return;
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

  auto* central = new QWidget(this);
  auto* layout = new QVBoxLayout(central);
  layout->setContentsMargins(0,0,0,0);
  auto* controls = new QHBoxLayout;
  controls->setContentsMargins(8,4,8,0);
  layout->addLayout(controls);

  m_chkControl = new QCheckBox(tr("마우스·키보드 제어"), this);
  m_chkControl->setChecked(false);
  m_chkControl->setObjectName("desktopInput");
  controls->addWidget(m_chkControl);

  m_chkFit = new QCheckBox(tr("창에 맞추기"), this);
  m_chkFit->setChecked(true);
  m_chkFit->setObjectName("fitRemoteScreen");
  controls->addWidget(m_chkFit);

  m_lblStatus = new QLabel(tr("연결 중…"), this);
  m_lblStatus->setTextFormat(Qt::PlainText);
  m_lblStatus->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
  controls->addWidget(m_lblStatus,1);
  m_frames = new QLabel(this);
  m_frames->setObjectName("remoteFrames");
  controls->addWidget(m_frames);

  m_retry = new QPushButton(tr("다시 승인 요청"), this);
  m_retry->setObjectName("remoteRetry");
  m_retry->hide();
  controls->addWidget(m_retry);
  connect(m_retry,&QPushButton::clicked,this,[this] {
    if(!m_ended || m_closing) return;
    m_retry->setEnabled(false);
    emit retryRequested(m_targetUserId);
  });
  m_btnDisconnect = new QPushButton(tr("연결 끊기"), this);
  controls->addWidget(m_btnDisconnect);

  // Setup canvas in scroll area
  m_scrollArea->setWidget(m_canvas);
  m_scrollArea->setWidgetResizable(true);
  m_scrollArea->setAlignment(Qt::AlignCenter);
  layout->addWidget(m_scrollArea,1);
  setCentralWidget(central);
  m_frameTimeout.setObjectName("remoteFrameTimeout");
  m_lblStatus->setObjectName("remoteStatus");
  m_frameTimeout.setSingleShot(true);
  m_frameTimeout.setTimerType(Qt::PreciseTimer);
  m_frameTimeout.setInterval(10000);
  connect(&m_frameTimeout,&QTimer::timeout,this,&RemoteViewerWindow::onFrameTimeout);

  // Connect UI controls
  connect(m_chkControl, &QCheckBox::toggled, this, &RemoteViewerWindow::onControlToggled);
  connect(m_chkFit, &QCheckBox::toggled, this, &RemoteViewerWindow::onFitToggled);
  connect(m_btnDisconnect, &QPushButton::clicked, this, &RemoteViewerWindow::onDisconnectClicked);

  // Connect canvas inputs to client
  connect(m_canvas, &RemoteCanvasWidget::releaseInputs, m_client, &RemoteClient::releaseInputs);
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
  connect(m_client, &RemoteClient::desktopPaused, this, &RemoteViewerWindow::onDesktopPaused);
  connect(m_client, &RemoteClient::frameReceived, this, &RemoteViewerWindow::onFrameReceived);

  resetControl();
  m_canvas->setFitToWindow(true);
}

RemoteViewerWindow::~RemoteViewerWindow() {
  if(m_client) {
    m_client->disconnect(this);
    resetControl();
    m_client->disconnectFromHost();
  }
}

void RemoteViewerWindow::connectToHost(const QString& host, quint16 port, const QByteArray& token, const QByteArray& fingerprint) {
  m_frameTimeout.start();
  m_lblStatus->setText(tr("%1:%2에 연결 중…").arg(host).arg(port));
  m_client->connectToHost(host, port, token, fingerprint);
}

void RemoteViewerWindow::changeEvent(QEvent* event) {
  QMainWindow::changeEvent(event);
  if(event->type()==QEvent::WindowStateChange && isMaximized() && m_chkFit)
    m_chkFit->setChecked(true);
}

void RemoteViewerWindow::closeEvent(QCloseEvent* event) {
  if(m_closing) {
    event->accept();
    return;
  }
  m_closing = true;
  finishCheck("interrupted");
  resetControl();
  m_client->disconnectFromHost();
  emit viewerClosed(m_targetUserId);
  QMainWindow::closeEvent(event);
}

void RemoteViewerWindow::onConnected() {
  if(m_ended || m_closing) return;
  resetControl();
  m_frameTimeout.start();
  m_lblStatus->setText(tr("연결됨 · 화면 정보 확인 중"));
}

void RemoteViewerWindow::finishCheck(const QString& result) {
  if(!m_checkId) return;
  const auto id = m_checkId;
  m_checkId = 0;
  emit desktopCheck(id,result);
}

void RemoteViewerWindow::onDesktopPaused() {
  if(!m_initialized || m_ended || m_closing) return;
  m_checkId = m_client->pauseNumber();
  if(m_checkId) emit desktopCheck(m_checkId,"paused");
  if(m_paused) return;
  m_paused = true;
  m_restoreControl = m_mode==DesktopInput && m_chkControl->isChecked();
  m_restoreFit = m_chkFit->isChecked();
  m_chkControl->setChecked(false);
  m_chkControl->setEnabled(false);
  m_chkFit->setChecked(true);
  m_chkFit->setEnabled(false);
  m_lblStatus->setText(tr("화면 및 입력 일시 정지 · 최대 3분"));
  m_canvas->showMessage(tr("대상 PC의 일반 화면으로 돌아오기를 기다리고 있습니다.\n"
                           "권한 확인 창이 표시되면 대상 PC에서 직접 선택하세요.\n"
                           "3분 이내에 일반 화면으로 돌아오면 자동으로 재개됩니다."));
  m_frameTimeout.start(REMOTE_DESKTOP_WAIT_MS);
}

void RemoteViewerWindow::onFrameTimeout() {
  if(m_closing || m_ended) return;
  if(m_paused) finishCheck("timeout");
  finishSession(m_paused ? tr("대상 PC의 권한 확인 대기 시간 3분이 지났습니다.") :
                !m_initialized ? tr("10초 동안 화면 정보를 받지 못했습니다.") :
                m_frameCount == 0 ? tr("10초 동안 첫 화면을 받지 못했습니다.") :
                tr("10초 동안 새 화면이 도착하지 않아 공유를 종료했습니다."));
  m_client->disconnectFromHost();
}

void RemoteViewerWindow::finishSession(const QString& reason) {
  if(m_closing || m_ended) return;
  m_ended = true;
  finishCheck("interrupted");
  resetControl();
  m_chkFit->setChecked(true);
  m_chkFit->setEnabled(false);
  m_btnDisconnect->setText(tr("닫기"));
  m_retry->show();
  m_lblStatus->setText(reason);
  m_canvas->showMessage(reason + tr("\n\n권한 확인 창이 떴다면 대상 PC에서 직접 처리하고 일반 바탕화면으로 돌아오세요.\n이후 ‘다시 승인 요청’을 누르세요."));
}

void RemoteViewerWindow::onDisconnected() {
  finishSession(m_frameCount ? tr("화면 공유 중 연결이 종료되었습니다.") :
                               tr("첫 화면을 받기 전에 연결이 종료되었습니다."));
}

void RemoteViewerWindow::onConnectionError(const QString& errorMsg) {
  finishSession(tr("원격 연결 오류 · %1").arg(errorMsg));
}

void RemoteViewerWindow::resetControl() {
  m_mode = ViewOnly;
  m_chkControl->setChecked(false);
  m_frameTimeout.stop();
  m_chkControl->setEnabled(false);
  m_canvas->setControlEnabled(false);
}

void RemoteViewerWindow::onInitInfoReceived(quint32 screenWidth, quint32 screenHeight, quint8 mode) {
  if(m_ended || m_closing || m_paused) return;
  const bool lostInput = m_initialized && m_mode==DesktopInput && mode==ViewOnly;
  resetControl();
  if(!screenWidth || !screenHeight) {
    finishSession(tr("대상 PC의 화면 크기 정보가 올바르지 않습니다."));
    m_client->disconnectFromHost();
    return;
  }
  m_initialized = true;
  m_canvas->setRemoteScreenSize(QSize(screenWidth, screenHeight));
  m_mode = mode;
  m_frameTimeout.start();
  m_chkControl->setEnabled(mode == DesktopInput);
  if (mode == DesktopInput) {
    m_chkControl->setChecked(true);
  } else {
    m_lblStatus->setText(lostInput ? tr("보기 전용 · 대상 PC에서 입력을 거부했습니다.") :
                                   tr("화면 보기 전용 · 양쪽 메신저의 입력 지원 여부를 확인하십시오."));
  }
}

void RemoteViewerWindow::onFrameReceived(const QPixmap& pixmap) {
  if(!m_initialized || m_ended || m_closing || !m_frameTimeout.isActive() || pixmap.isNull()) return;
  if(m_paused) {
    m_paused = false;
    m_chkFit->setEnabled(true);
    m_chkFit->setChecked(m_restoreFit || isMaximized());
    m_chkControl->setEnabled(m_mode==DesktopInput);
    m_chkControl->setChecked(m_restoreControl && m_mode==DesktopInput);
    if(!m_chkControl->isChecked()) m_lblStatus->setText(tr("화면 보기 전용"));
  }
  m_frameTimeout.start(10000);
  m_frames->setText(tr("수신 %1장").arg(++m_frameCount));
  m_canvas->setPixmap(pixmap);
  if(m_checkId) finishCheck(m_canvas->isControlEnabled() ? "displayed" : "view-only");
}

void RemoteViewerWindow::onControlToggled(bool checked) {
  const bool active = checked && m_mode == DesktopInput && !m_paused && !m_ended && !m_closing;
  m_canvas->setControlEnabled(active);
  if (active) m_canvas->setFocus();
  if (m_mode == DesktopInput) m_lblStatus->setText(active ? tr("제어 중") : tr("화면 보기 전용"));
}

void RemoteViewerWindow::onFitToggled(bool checked) {
  m_scrollArea->setWidgetResizable(checked);
  m_canvas->setFitToWindow(checked);
  if(checked) m_canvas->resize(m_scrollArea->viewport()->size());
}

void RemoteViewerWindow::onDisconnectClicked() {
  m_client->disconnectFromHost();
  close();
}
