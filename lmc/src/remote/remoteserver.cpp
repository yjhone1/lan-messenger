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

#include "remoteserver.h"
#include "security/adminaudit.h"
#include "security/remoteaccess.h"
#include <QGuiApplication>
#include <QScreen>
#include <QPixmap>
#include <QBuffer>
#include <QCursor>
#include "remoteconsent.h"
#include "network/resumemonitor.h"
#include <QApplication>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif
#include <QDebug>
#include <QCryptographicHash>
#include <openssl/rand.h>
#include <openssl/crypto.h>

#ifdef Q_OS_LINUX
typedef void* (*pfn_XOpenDisplay)(const char*);
typedef int (*pfn_XCloseDisplay)(void*);
typedef int (*pfn_XFlush)(void*);
typedef int (*pfn_XTestFakeMotionEvent)(void*, int, int, int, unsigned long);
typedef int (*pfn_XTestFakeButtonEvent)(void*, unsigned int, int, unsigned long);
typedef int (*pfn_XTestFakeKeyEvent)(void*, unsigned int, int, unsigned long);
typedef unsigned int (*pfn_XKeysymToKeycode)(void*, unsigned long);

static pfn_XOpenDisplay s_XOpenDisplay = nullptr;
static pfn_XCloseDisplay s_XCloseDisplay = nullptr;
static pfn_XFlush s_XFlush = nullptr;
static pfn_XTestFakeMotionEvent s_XTestFakeMotionEvent = nullptr;
static pfn_XTestFakeButtonEvent s_XTestFakeButtonEvent = nullptr;
static pfn_XTestFakeKeyEvent s_XTestFakeKeyEvent = nullptr;
static pfn_XKeysymToKeycode s_XKeysymToKeycode = nullptr;
#endif

RemoteServer::RemoteServer(QObject* parent) : RemoteServer(new RemoteTlsListener(nullptr), parent) {}

RemoteServer::RemoteServer(RemoteTlsListener* listener, QObject* parent)
  : QObject(parent),
    m_server(listener),
    m_clientSocket(nullptr),
    m_frameTimer(new QTimer(this)),
    m_jpegQuality(65),
    m_frameIntervalMs(66) // ~15 FPS
#ifdef Q_OS_LINUX
    , m_display(nullptr),
    m_x11Available(false)
#endif
{
  m_server->setParent(this);
  auto* policyTimer = new QTimer(this);
  policyTimer->setInterval(1000);
  connect(policyTimer, &QTimer::timeout, this, [this] { if(m_clientSocket && !allowedSocket()) stopServer(); });
  policyTimer->start();
  connect(m_server, &QTcpServer::newConnection, this, &RemoteServer::onNewConnection);
  connect(m_frameTimer, &QTimer::timeout, this, &RemoteServer::captureAndSendFrame);

  m_monitor = new ResumeMonitor(this);
  connect(m_monitor, &ResumeMonitor::sessionInterrupted, this, &RemoteServer::stopServer);
  m_monitor->start();
  initInputSimulator();
}

RemoteServer::~RemoteServer() {
  stopServer();
  cleanupInputSimulator();
}

void RemoteServer::initInputSimulator() {
#ifdef Q_OS_LINUX
  m_x11Lib.setFileName("X11");
  m_xtstLib.setFileName("Xtst");

  if(m_x11Lib.load() && m_xtstLib.load()) {
    s_XOpenDisplay = (pfn_XOpenDisplay)m_x11Lib.resolve("XOpenDisplay");
    s_XCloseDisplay = (pfn_XCloseDisplay)m_x11Lib.resolve("XCloseDisplay");
    s_XFlush = (pfn_XFlush)m_x11Lib.resolve("XFlush");
    s_XKeysymToKeycode = (pfn_XKeysymToKeycode)m_x11Lib.resolve("XKeysymToKeycode");

    s_XTestFakeMotionEvent = (pfn_XTestFakeMotionEvent)m_xtstLib.resolve("XTestFakeMotionEvent");
    s_XTestFakeButtonEvent = (pfn_XTestFakeButtonEvent)m_xtstLib.resolve("XTestFakeButtonEvent");
    s_XTestFakeKeyEvent = (pfn_XTestFakeKeyEvent)m_xtstLib.resolve("XTestFakeKeyEvent");

    if(s_XOpenDisplay && s_XCloseDisplay && s_XFlush && s_XTestFakeMotionEvent && s_XTestFakeButtonEvent) {
      m_display = s_XOpenDisplay(nullptr);
      if(m_display) {
        m_x11Available = true;
      }
    }
  }
#endif
}

void RemoteServer::cleanupInputSimulator() {
#ifdef Q_OS_LINUX
  if(m_display && s_XCloseDisplay) {
    s_XCloseDisplay(m_display);
    m_display = nullptr;
  }
  m_x11Available = false;
#endif
}

bool RemoteServer::startServer(quint16 port) {
  stopServer();
  clickReported = keyReported = false;
  m_returnedToDesktop = m_inputBlocked = false;
  QByteArray secret(32, 0);
  if(RAND_bytes(reinterpret_cast<unsigned char*>(secret.data()), secret.size()) != 1 ||
     !m_server->createIdentity()) return false;
  m_accessCode = secret.toHex();
  m_token = QCryptographicHash::hash(m_accessCode + fingerprint(), QCryptographicHash::Sha256);
  if(!m_server->listen(QHostAddress::Any, port)) {
    qWarning() << "RemoteServer: Failed to listen on port" << port << m_server->errorString();
    return false;
  }
  return true;
}

void RemoteServer::bindApproval(const RemoteConsent& approval) {
  m_approved = approval.approved() && m_server->isListening() && !m_authenticated;
}

bool RemoteServer::controlAllowed() const {
  return !m_inputBlocked && m_pauseId.isEmpty() && approvalActive();
}

// Query only our own GUI thread's desktop. Never open or switch to a protected desktop.
bool RemoteServer::desktopReady() {
#ifdef Q_OS_WIN
  BOOL active = FALSE;
  DWORD size = 0;
  if(!GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()), UOI_IO,
                                &active, sizeof(active), &size) ||
     (!active && !m_monitor->sessionNotificationsActive())) {
    stopServer();
    return false;
  }
  return updateDesktop(active != FALSE);
#else
  return true;
#endif
}

bool RemoteServer::updateDesktop(bool active) {
  if(!m_pauseId.isEmpty() && m_desktopDeadline.hasExpired()) {
    m_closeReason = "desktop-timeout";
    stopServer();
    return false;
  }
  if(!active) {
    if(m_pauseId.isEmpty() || m_resuming) {
      if(m_pauseId.isEmpty()) m_desktopDeadline = QDeadlineTimer(REMOTE_DESKTOP_WAIT_MS, Qt::PreciseTimer);
      m_pauseId = QByteArray::number(++m_pauseNumber);
      m_resuming = false;
      // Discard prior presses. Never replay an input across desktop boundaries.
      m_pressedButtons.clear();
      m_pressedKeys.clear();
      sendPacket(REMOTE_PKT_PAUSE,m_pauseId);
      emit desktopCheck(m_pauseNumber,"paused");
    }
    return false;
  }
  return true;
}

bool RemoteServer::approvalActive() const {
  return m_approved && m_authenticated && m_clientSocket && m_indicator &&
         m_indicator->isVisible() && !m_indicator->isMinimized() &&
         RemoteAccess::allowedAdministratorConnection(m_clientSocket->localAddress(), m_clientSocket->peerAddress());
}

void RemoteServer::endControl() {
  m_approved = false;
  releaseInputs();
  if (m_indicator) {
    auto* panel = m_indicator.data();
    m_indicator.clear();
    panel->disconnect(this);
    panel->close();
  }
}

void RemoteServer::stopServer() {
  const bool wasActive = m_server->isListening() || m_clientSocket || !m_token.isEmpty();
  m_frameTimer->stop();
  if(!m_pauseId.isEmpty())
    emit desktopCheck(m_pauseNumber,m_closeReason=="desktop-timeout" || m_desktopDeadline.hasExpired() ? "timeout" : "interrupted");
  m_pauseId.clear();
  m_resuming = false;
  endControl();
  m_authenticated = false;
  m_token.clear();
  m_accessCode.clear();
  if(m_clientSocket) {
    if(m_clientSocket->state()==QAbstractSocket::ConnectedState)
      sendPacket(REMOTE_PKT_CLOSE, m_closeReason);
    QTcpSocket* oldSocket = m_clientSocket;
    m_clientSocket = nullptr;
    disconnect(oldSocket, nullptr, this, nullptr);
    if(oldSocket->state()==QAbstractSocket::UnconnectedState) oldSocket->deleteLater();
    else {
      connect(oldSocket,&QTcpSocket::disconnected,oldSocket,&QObject::deleteLater);
      QTimer::singleShot(2000,oldSocket,&QObject::deleteLater);
      oldSocket->disconnectFromHost();
    }
  }
  if(m_server->isListening()) {
    m_server->close();
  }
  m_closeReason.clear();
  if(wasActive) emit serverStopped();
}

quint16 RemoteServer::serverPort() const {
  return m_server->serverPort();
}

bool RemoteServer::isClientConnected() const {
  return (m_authenticated && allowedSocket());
}

void RemoteServer::onNewConnection() {
  QTcpSocket* newSocket = m_server->nextPendingConnection();
  if(!newSocket)
    return;

  if(!m_server->allowedEndpoint(newSocket->localAddress(), newSocket->peerAddress()) || !RemoteAccess::activeLocalAddress(newSocket->localAddress())) {
    newSocket->abort(); newSocket->deleteLater(); return;
  }
  if(m_clientSocket) {
    // Only allow one viewer at a time
    newSocket->disconnectFromHost();
    newSocket->deleteLater();
    return;
  }

  m_clientSocket = newSocket;
  m_receiveBuffer.clear();
  m_authenticated = false;
  QTcpSocket* pending = m_clientSocket;
  QTimer::singleShot(5000, pending, [this, pending] {
    if(m_clientSocket == pending && !m_authenticated) pending->abort();
  });

  connect(m_clientSocket, &QTcpSocket::disconnected, this, &RemoteServer::onClientDisconnected);
  connect(m_clientSocket, &QTcpSocket::readyRead, this, &RemoteServer::onReadyRead);

  // No pixels or input are accepted before TLS and the one-time secret are verified.
}

void RemoteServer::onClientDisconnected() {
  if(!m_clientSocket || sender() != m_clientSocket) return;
  // An authenticated one-use listener is already closed and its token consumed.
  // Finish before dropping the last socket so serverStopped clears the host peer.
  if(m_authenticated) {
    stopServer();
    emit clientDisconnected();
    return;
  }
  m_frameTimer->stop();
  endControl();
  m_authenticated = false;
  m_receiveBuffer.clear();
  if(m_clientSocket) {
    m_clientSocket->deleteLater();
    m_clientSocket = nullptr;
  }
  emit clientDisconnected();
  if(!m_server->isListening()) stopServer();
}

void RemoteServer::captureAndSendFrame() {
  if(!isClientConnected())
    return;

  if (m_approved && (!approvalActive() || !QGuiApplication::primaryScreen() ||
                     QGuiApplication::primaryScreen()->size() != m_screenSize)) {
    stopServer();
    return;
  }
  if(m_approved && !desktopReady()) return;
  // Avoid piling up write buffers if network is slow
  if(m_clientSocket->bytesToWrite() > 1024 * 512)
    return;

  QScreen* screen = QGuiApplication::primaryScreen();
  if(!screen)
    return;

  QPixmap pixmap = screen->grabWindow(0);
  if((m_approved && !desktopReady()) || pixmap.isNull())
    return;

  QByteArray jpegData;
  QBuffer buffer(&jpegData);
  buffer.open(QIODevice::WriteOnly);
  if(!pixmap.save(&buffer, "JPG", m_jpegQuality) || jpegData.isEmpty() ||
     jpegData.size() > int(REMOTE_MAX_PAYLOAD - sizeof(RemoteFrameHeader))) {
    m_closeReason = "encoding-failed";
    AdminAudit::record("remote","error","Screen frame encoding failed or exceeded the transfer limit");
    stopServer();
    return;
  }

  RemoteFrameHeader frameHeader;
  frameHeader.width = pixmap.width();
  frameHeader.height = pixmap.height();
  frameHeader.imageSize = jpegData.size();

  QByteArray payload;
  payload.resize(sizeof(RemoteFrameHeader) + jpegData.size());
  memcpy(payload.data(), &frameHeader, sizeof(RemoteFrameHeader));
  memcpy(payload.data() + sizeof(RemoteFrameHeader), jpegData.constData(), jpegData.size());

  if(m_approved && !desktopReady()) return;
  if(!m_pauseId.isEmpty() && !m_resuming) {
    m_resuming = true;
    sendPacket(REMOTE_PKT_RESUME,m_pauseId);
  }
  sendPacket(REMOTE_PKT_FRAME, payload);
}

void RemoteServer::sendPacket(quint8 type, const QByteArray& payload) {
  if(!allowedSocket()) return;

  RemotePacketHeader header;
  header.magic = REMOTE_MAGIC;
  header.type = type;
  header.payloadSize = payload.size();

  m_clientSocket->write(reinterpret_cast<const char*>(&header), sizeof(header));
  if(!payload.isEmpty()) {
    m_clientSocket->write(payload);
  }
}

void RemoteServer::onReadyRead() {
  if(!allowedSocket()) { if(m_clientSocket) m_clientSocket->abort(); return; }

  auto* tls = qobject_cast<QSslSocket*>(m_clientSocket);
  if(!tls || !tls->isEncrypted()) return;
  m_receiveBuffer.append(m_clientSocket->readAll());
  if(m_receiveBuffer.size() > REMOTE_MAX_PAYLOAD + sizeof(RemotePacketHeader)) { m_clientSocket->abort(); return; }

  while(m_receiveBuffer.size() >= (int)sizeof(RemotePacketHeader)) {
    const RemotePacketHeader* pHeader = reinterpret_cast<const RemotePacketHeader*>(m_receiveBuffer.constData());
    if(pHeader->magic != REMOTE_MAGIC) {
      // Out of sync; drop one byte and continue
      m_receiveBuffer.remove(0, 1);
      continue;
    }

    if(pHeader->payloadSize > REMOTE_MAX_PAYLOAD) { m_clientSocket->abort(); return; }
    int totalSize = sizeof(RemotePacketHeader) + pHeader->payloadSize;
    if(m_receiveBuffer.size() < totalSize) {
      // Need more data
      break;
    }

    quint8 type = pHeader->type;
    QByteArray payload = m_receiveBuffer.mid(sizeof(RemotePacketHeader), pHeader->payloadSize);
    m_receiveBuffer.remove(0, totalSize);

    processPacket(type, payload);
    if(!m_clientSocket || m_clientSocket->state() != QAbstractSocket::ConnectedState) return;
  }
}

void RemoteServer::processPacket(quint8 type, const QByteArray& payload) {
  if(!m_authenticated) {
    if(type != REMOTE_PKT_AUTH || m_token.size() != 32 || payload.size() != m_token.size() ||
       CRYPTO_memcmp(payload.constData(), m_token.constData(), size_t(m_token.size())) != 0) {
      m_clientSocket->abort();
      return;
    }
    m_authenticated = true;
    AdminAudit::record("remote", "authorized", "Remote TLS token verified; screen sharing started");
    m_token.clear();
    m_accessCode.clear(); // One-use capability. Stop accepting further connections for this approval.
    m_server->close();
    QScreen* screen = QGuiApplication::primaryScreen();
    if(screen) {
      RemoteInitPayload init{quint32(screen->size().width()), quint32(screen->size().height()), ViewOnly};
      m_screenSize = screen->size();
      if (m_approved) {
        auto* panel = new QDialog(nullptr, Qt::Dialog | Qt::WindowStaysOnTopHint);
        m_indicator = panel;
        panel->setAttribute(Qt::WA_DeleteOnClose);
        panel->setAttribute(Qt::WA_QuitOnClose, false);
        panel->setAttribute(Qt::WA_ShowWithoutActivating);
        panel->setWindowTitle(tr("원격제어 연결 중"));
        auto* layout = new QVBoxLayout(panel);
        layout->addWidget(new QLabel(tr("관리자 PC (%1)와 화면 및 입력 공유 중").arg(m_clientSocket->peerAddress().toString()), panel));
        auto* stop = new QPushButton(tr("원격제어 즉시 중지"), panel);
        layout->addWidget(stop);
        connect(stop, &QPushButton::clicked, panel, &QDialog::reject);
        connect(panel, &QDialog::finished, this, [this, panel] {
          if (m_indicator == panel) { m_indicator.clear(); stopServer(); }
        });
        panel->move(screen->availableGeometry().topLeft() + QPoint(12, 12));
        panel->show();
        if (!controlAllowed()) { stopServer(); return; }
#ifdef Q_OS_WIN
        init.supportMode = DesktopInput;
#elif defined(Q_OS_LINUX)
        if (m_x11Available && s_XTestFakeKeyEvent && s_XKeysymToKeycode) init.supportMode = DesktopInput;
#endif
      }
      sendPacket(REMOTE_PKT_INIT, QByteArray(reinterpret_cast<const char*>(&init), sizeof(init)));
    } else { stopServer(); return; }
    m_frameTimer->start(m_frameIntervalMs);
    emit clientConnected(m_clientSocket->peerAddress().toString());
    return;
  }
  if(m_approved && type!=REMOTE_PKT_CLOSE) {
    if(!approvalActive()) { stopServer(); return; }
    if(!desktopReady()) return;
  }
  if(!m_pauseId.isEmpty() && type!=REMOTE_PKT_CLOSE) {
    if(m_resuming && type==REMOTE_PKT_DISPLAYED && payload==m_pauseId && !m_desktopDeadline.hasExpired()) {
      m_pauseId.clear();
      m_resuming = false;
      m_returnedToDesktop = true;
      emit desktopCheck(m_pauseNumber,"confirmed");
    }
    return;
  }
  switch(type) {
  case REMOTE_PKT_RELEASE_INPUTS:
    if (controlAllowed()) releaseInputs();
    break;
  case REMOTE_PKT_MOUSE:
    if(controlAllowed() && payload.size() == (int)sizeof(RemoteMousePayload)) {
      const RemoteMousePayload* mouse = reinterpret_cast<const RemoteMousePayload*>(payload.constData());
      handleMousePacket(*mouse);
    }
    break;

  case REMOTE_PKT_KEY:
    if(controlAllowed() && payload.size() == (int)sizeof(RemoteKeyPayload)) {
      const RemoteKeyPayload* key = reinterpret_cast<const RemoteKeyPayload*>(payload.constData());
      handleKeyPacket(*key);
    }
    break;

  case REMOTE_PKT_CLOSE:
    if(m_clientSocket) {
      m_clientSocket->disconnectFromHost();
    }
    break;

  default:
    break;
  }
}

#ifdef Q_OS_WIN
namespace {
// Translate Qt's logical keys. Never treat a network value as a native key code.
WORD desktopKey(quint32 key) {
  if ((key >= Qt::Key_A && key <= Qt::Key_Z) || (key >= Qt::Key_0 && key <= Qt::Key_9))
    return WORD(key);
  if (key >= Qt::Key_F1 && key <= Qt::Key_F12) return WORD(VK_F1 + key - Qt::Key_F1);
  switch (key) {
    case Qt::Key_Escape: return VK_ESCAPE;
    case Qt::Key_Tab: case Qt::Key_Backtab: return VK_TAB;
    case Qt::Key_Backspace: return VK_BACK;
    case Qt::Key_Return: case Qt::Key_Enter: return VK_RETURN;
    case Qt::Key_Space: return VK_SPACE;
    case Qt::Key_Delete: return VK_DELETE;
    case Qt::Key_Insert: return VK_INSERT;
    case Qt::Key_Home: return VK_HOME;
    case Qt::Key_End: return VK_END;
    case Qt::Key_Left: return VK_LEFT;
    case Qt::Key_Right: return VK_RIGHT;
    case Qt::Key_Up: return VK_UP;
    case Qt::Key_Down: return VK_DOWN;
    case Qt::Key_PageUp: return VK_PRIOR;
    case Qt::Key_PageDown: return VK_NEXT;
    case Qt::Key_Control: return VK_CONTROL;
    case Qt::Key_Shift: return VK_SHIFT;
    case Qt::Key_Alt: return VK_MENU;
    case Qt::Key_Hangul: return VK_HANGUL;
    case Qt::Key_Hangul_Hanja: return VK_HANJA;
    default:
      if (key >= 33 && key <= 126) {
        const SHORT mapped = VkKeyScanW(WCHAR(key));
        if (mapped != -1) return LOBYTE(mapped);
      }
      return 0;
  }
}

INPUT keyboardEvent(WORD key, bool down) {
  INPUT input{};
  input.type = INPUT_KEYBOARD;
  input.ki.wVk = key;
  input.ki.dwFlags = down ? 0 : KEYEVENTF_KEYUP;
  if ((key >= VK_PRIOR && key <= VK_DOWN) || key == VK_INSERT || key == VK_DELETE)
    input.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
  return input;
}

DWORD buttonFlag(quint8 button, bool down) {
  switch (button) {
    case Qt::LeftButton: return down ? MOUSEEVENTF_LEFTDOWN : MOUSEEVENTF_LEFTUP;
    case Qt::RightButton: return down ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_RIGHTUP;
    case Qt::MiddleButton: return down ? MOUSEEVENTF_MIDDLEDOWN : MOUSEEVENTF_MIDDLEUP;
    default: return 0;
  }
}
}
#endif

void RemoteServer::releaseInputs() {
#ifdef Q_OS_WIN
  for (auto button : m_pressedButtons) {
    INPUT up{};
    up.type = INPUT_MOUSE;
    up.mi.dwFlags = buttonFlag(button, false);
    SendInput(1, &up, sizeof(INPUT));
  }
  for (auto key : m_pressedKeys) {
    auto up = keyboardEvent(WORD(key), false);
    SendInput(1, &up, sizeof(INPUT));
  }
#endif
  m_pressedButtons.clear();
  m_pressedKeys.clear();
}

void RemoteServer::inputFailed(const QString& outcome) {
  emit inputOutcome(outcome);
  if(!m_returnedToDesktop) {
    m_closeReason = "input-failed";
    stopServer();
    return;
  }
  // An elevated application may still reject input on the normal desktop.
  // Keep the approved video session only. Do not retry or elevate.
  m_inputBlocked = true;
  releaseInputs();
  RemoteInitPayload view{quint32(m_screenSize.width()),quint32(m_screenSize.height()),ViewOnly};
  sendPacket(REMOTE_PKT_INIT,QByteArray(reinterpret_cast<const char*>(&view),sizeof(view)));
}

void RemoteServer::handleMousePacket(const RemoteMousePayload& mouse) {
  if (!controlAllowed() || m_screenSize.isEmpty() ||
      mouse.x >= quint32(m_screenSize.width()) || mouse.y >= quint32(m_screenSize.height())) return;
#ifdef Q_OS_WIN
  INPUT input{};
  input.type = INPUT_MOUSE;
  input.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE;
  input.mi.dx = LONG(quint64(mouse.x) * 65535 / qMax(1, m_screenSize.width() - 1));
  input.mi.dy = LONG(quint64(mouse.y) * 65535 / qMax(1, m_screenSize.height() - 1));
  const bool down = mouse.eventType == REMOTE_MOUSE_PRESS;
  const bool up = mouse.eventType == REMOTE_MOUSE_RELEASE;
  if (down || up) {
    const auto flag = buttonFlag(mouse.button, down);
    if (!flag || (up && !m_pressedButtons.contains(mouse.button))) return;
    input.mi.dwFlags |= flag;
  } else if (mouse.eventType == REMOTE_MOUSE_WHEEL) {
    input.mi.dwFlags |= MOUSEEVENTF_WHEEL;
    input.mi.mouseData = DWORD(qBound(-1200, int(mouse.delta), 1200));
  } else if (mouse.eventType != REMOTE_MOUSE_MOVE) return;
  if (SendInput(1, &input, sizeof(INPUT)) != 1) {
    if(desktopReady()) inputFailed("mouse-failed");
    return;
  }
  if (up && !clickReported) { clickReported = true; emit inputOutcome("mouse-ok"); }
  if (down) m_pressedButtons.insert(mouse.button);
  if (up) m_pressedButtons.remove(mouse.button);
#endif
#ifdef Q_OS_LINUX
  if(m_x11Available && m_display) {
    if(mouse.eventType == REMOTE_MOUSE_MOVE) {
      s_XTestFakeMotionEvent(m_display, -1, mouse.x, mouse.y, 0);
      s_XFlush(m_display);
    } else if(mouse.eventType == REMOTE_MOUSE_PRESS || mouse.eventType == REMOTE_MOUSE_RELEASE) {
      unsigned int button = 1;
      if(mouse.button == 2) // RightButton
        button = 3;
      else if(mouse.button == 4) // MiddleButton
        button = 2;

      s_XTestFakeButtonEvent(m_display, button, (mouse.eventType == REMOTE_MOUSE_PRESS), 0);
      s_XFlush(m_display);
    } else if(mouse.eventType == REMOTE_MOUSE_WHEEL) {
      unsigned int wheelButton = (mouse.delta > 0) ? 4 : 5;
      s_XTestFakeButtonEvent(m_display, wheelButton, 1, 0);
      s_XTestFakeButtonEvent(m_display, wheelButton, 0, 0);
      s_XFlush(m_display);
    }
    return;
  }
#endif

  Q_UNUSED(mouse);
}

void RemoteServer::handleKeyPacket(const RemoteKeyPayload& key) {
  if (!controlAllowed()) return;
#ifdef Q_OS_WIN
  const WORD vk = desktopKey(key.key);
  const bool down = key.eventType == REMOTE_KEY_PRESS;
  if (!vk || (!down && (key.eventType != REMOTE_KEY_RELEASE || !m_pressedKeys.contains(vk)))) return;
  auto input = keyboardEvent(vk, down);
  if (SendInput(1, &input, sizeof(INPUT)) != 1) {
    if(desktopReady()) inputFailed("key-failed");
    return;
  }
  if (!down && !keyReported) { keyReported = true; emit inputOutcome("key-ok"); }
  if (down) m_pressedKeys.insert(vk);
  else m_pressedKeys.remove(vk);
#endif
#ifdef Q_OS_LINUX
  if(m_x11Available && m_display && s_XTestFakeKeyEvent && s_XKeysymToKeycode) {
    unsigned long keysym = 0;
    // Map common Qt keys to X11 keysym
    if(key.key >= Qt::Key_A && key.key <= Qt::Key_Z) {
      keysym = (key.modifiers & Qt::ShiftModifier) ? (key.key) : (key.key + 0x20);
    } else if(key.key >= Qt::Key_0 && key.key <= Qt::Key_9) {
      keysym = key.key;
    } else if(key.key == Qt::Key_Return || key.key == Qt::Key_Enter) {
      keysym = 0xFF0D; // XK_Return
    } else if(key.key == Qt::Key_Backspace) {
      keysym = 0xFF08; // XK_BackSpace
    } else if(key.key == Qt::Key_Tab) {
      keysym = 0xFF09; // XK_Tab
    } else if(key.key == Qt::Key_Escape) {
      keysym = 0xFF1B; // XK_Escape
    } else if(key.key == Qt::Key_Space) {
      keysym = 0x0020; // XK_space
    } else if(key.key == Qt::Key_Left) {
      keysym = 0xFF51;
    } else if(key.key == Qt::Key_Up) {
      keysym = 0xFF52;
    } else if(key.key == Qt::Key_Right) {
      keysym = 0xFF53;
    } else if(key.key == Qt::Key_Down) {
      keysym = 0xFF54;
    }

    if(keysym != 0) {
      unsigned int keycode = s_XKeysymToKeycode(m_display, keysym);
      if(keycode != 0) {
        s_XTestFakeKeyEvent(m_display, keycode, (key.eventType == REMOTE_KEY_PRESS), 0);
        s_XFlush(m_display);
      }
    }
  }
#endif
}

bool RemoteServer::allowedSocket() const {
  return m_clientSocket && m_clientSocket->state() == QAbstractSocket::ConnectedState &&
      m_server->allowedEndpoint(m_clientSocket->localAddress(), m_clientSocket->peerAddress()) &&
      RemoteAccess::activeLocalAddress(m_clientSocket->localAddress());
}
