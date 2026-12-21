// SPDX-License-Identifier: GPL-3.0-or-later
#include <QtTest>
#include <QSignalSpy>
#include <QBuffer>
#include <QSslSocket>
#include "remote/remoteserver.h"
#include "remote/remoteconsent.h"
#include "remote/pendingremote.h"
#include "messaging/xmlmessage.h"
#include "remote/remoteclient.h"
#include "remote/remoteviewerwindow.h"
#include <QApplication>
#include "network/tcpnetwork.h"
#include "security/remoteaccess.h"

// TLS/protocol fixtures use only loopback; production constructors retain the strict subnet policy.
class LoopbackTlsListener : public RemoteTlsListener {
public:
  LoopbackTlsListener() : RemoteTlsListener(nullptr) {}
protected:
  bool allowedEndpoint(const QHostAddress& local, const QHostAddress& peer) const override { return local.isLoopback() && peer.isLoopback(); }
};
class LoopbackRemoteClient : public RemoteClient {
protected:
  bool allowedEndpoint(const QHostAddress& local, const QHostAddress& peer) const override { return local.isLoopback() && peer.isLoopback(); }
};

class TstRemote : public QObject {
  Q_OBJECT
private slots:
  void initTestCase();
  void subnetPolicyFailsClosed();
  void explicitConsentRequired();
  void viewerControlModes();
  void desktopPauseRestoresOnlyPreviousMode();
  void desktopPauseTimeoutAndDisconnect();
  void desktopPauseRoundTrip();
  void endedViewerRequiresExplicitRetry();
  void authenticatedDisconnectReleasesSession();
  void remoteInputFailureNotice();
  void viewerUpdatesAndFitsOnMaximize();
  void successiveJpegsOverTls();
  void canvasInputRequiresControl();
  void consecutiveDeclinesWithDelayedReplies();
  void closeViewersWhileCallbacksRemoveEntries();
  void productionClientAndListenerRejectLoopback();
  void authenticatedTlsConnection();
  void repeatedFailureAndCloseHaveNoModalDialog();
  void incorrectTokenCannotAccessDesktop();
  void incorrectCertificatePinFailsClosed();
  void plaintextConnectionCannotAccessDesktop();
  void oversizedAuthenticatedPacketDisconnects();
  void fragmentedMessengerIdentificationAndOversizedFrame();
};

void TstRemote::initTestCase() {
  const bool available = QSslSocket::supportsSsl();
  qInfo().noquote() << "Qt TLS build:" << QSslSocket::sslLibraryBuildVersionString()
                   << "| runtime:" << QSslSocket::sslLibraryVersionString()
                   << "| available:" << available;
  QVERIFY2(available, "Qt TLS backend unavailable. Qt 5.15.2 needs matching x86 OpenSSL 1.1 DLLs; OpenSSL 3 DLLs are not substitutes.");
}

void TstRemote::closeViewersWhileCallbacksRemoveEntries() {
  QMap<QString, QPointer<RemoteViewerWindow>> sessions;
  int closed = 0;
  for (const QString& peer : QStringList{"one", "two"}) {
    auto* viewer = new RemoteViewerWindow(peer, peer);
    viewer->setAttribute(Qt::WA_DeleteOnClose);
    sessions.insert(peer, viewer);
    connect(viewer, &RemoteViewerWindow::viewerClosed, this, [&](const QString& id) {
      sessions.remove(id);
      ++closed;
    });
  }
  const auto windows = sessions.values();
  closeRemoteViewers(sessions);
  closeRemoteViewers(sessions);
  QCOMPARE(closed, 2);
  QVERIFY(sessions.isEmpty());
  for (const auto& window : windows) QTRY_VERIFY(window.isNull());
}

void TstRemote::consecutiveDeclinesWithDelayedReplies() {
  PendingRemote pending;
  const QString peer = "target";
  const QByteArray key(32, 'k');
  QSignalSpy quit(qApp, &QCoreApplication::aboutToQuit);
  QSignalSpy lastClosed(qApp, &QGuiApplication::lastWindowClosed);
  QString previous;
  int replies = 0;
  for (int i = 0; i < 2; ++i) {
    const QString nonce(48, QChar('a' + i));
    QVERIFY(pending.begin(peer, nonce, key));
    QVERIFY(!pending.begin(peer, nonce, key));
    QVERIFY(!pending.finish(peer, previous)); // Missing ID or previous timer.
    QVERIFY(!pending.finish("other", nonce));
    QVERIFY(pending.contains(peer));

    QPointer<RemoteConsent> dialog = new RemoteConsent("192.168.10.212");
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    QSignalSpy finished(dialog.data(), &QDialog::finished);
    connect(dialog.data(), &QDialog::finished, this, [&, nonce](int result) {
      QCOMPARE(result, int(QDialog::Rejected));
      QVERIFY(!dialog->approved());
      QVERIFY(dialog->declined());
      XmlMessage reply;
      reply.addData("adminnonce", nonce);
      reply.addData("remotereason", "declined");
      QTimer::singleShot(0, this, [&, message = reply.clone()]() mutable {
        QCOMPARE(message.data("remotereason"), QString("declined"));
        QVERIFY(pending.finish(peer, message.data("adminnonce")));
        ++replies;
      });
    });
    dialog->show();
    auto* box = dialog->findChild<QDialogButtonBox*>();
    QVERIFY(box);
    for (auto* button : box->buttons()) {
      if (box->buttonRole(button) == QDialogButtonBox::RejectRole) button->click();
    }
    QCOMPARE(finished.count(), 1);
    if (dialog) dialog->reject(); // Disconnect before deferred widget deletion.
    QCOMPARE(finished.count(), 1);
    QTRY_VERIFY(dialog.isNull());
    QTRY_COMPARE(replies, i + 1);
    QVERIFY(!pending.contains(peer));
    QVERIFY(!pending.finish(peer, nonce));
    previous = nonce;
  }
  QVERIFY(pending.begin(peer, "next", key));
  QVERIFY(!pending.finish(peer, previous));
  QCOMPARE(pending.take(peer, "next"), key);
  QVERIFY(!pending.contains(peer));
  QCOMPARE(quit.count(), 0);
  QCOMPARE(lastClosed.count(), 0);
}

void TstRemote::canvasInputRequiresControl() {
  RemoteCanvasWidget canvas;
  canvas.resize(800, 600);
  canvas.setRemoteScreenSize(QSize(1600, 900));
  canvas.setPixmap(QPixmap(3200, 1800));
  QPoint press;
  int clicks = 0, keys = 0;
  connect(&canvas, &RemoteCanvasWidget::mouseButtonPressed, &canvas,
          [&](RemoteMouseEventType, Qt::MouseButton, quint32 x, quint32 y) { ++clicks; press = QPoint(x, y); });
  connect(&canvas, &RemoteCanvasWidget::keyPressed, &canvas,
          [&](RemoteKeyEventType, quint32, Qt::KeyboardModifiers) { ++keys; });
  QSignalSpy release(&canvas, &RemoteCanvasWidget::releaseInputs);
  QTest::mouseClick(&canvas, Qt::LeftButton, {}, QPoint(400, 300));
  QTest::keyClick(&canvas, Qt::Key_A);
  QCOMPARE(clicks, 0);
  QCOMPARE(keys, 0);
  canvas.setControlEnabled(true);
  QTest::mouseClick(&canvas, Qt::LeftButton, {}, QPoint(400, 300));
  QCOMPARE(press, QPoint(800, 450));
  QTest::mouseClick(&canvas, Qt::LeftButton, {}, QPoint(400, 525));
  QCOMPARE(clicks, 1);
  QTest::keyClick(&canvas, Qt::Key_A);
  QTest::keyClick(&canvas, Qt::Key_Tab);
  QCOMPARE(keys, 2);
  canvas.setFitToWindow(false);
  QTest::mouseClick(&canvas, Qt::RightButton, {}, QPoint(800, 600));
  QCOMPARE(press, QPoint(400, 300));
  canvas.setControlEnabled(false);
  QVERIFY(release.count() >= 1);
}

void TstRemote::endedViewerRequiresExplicitRetry() {
  for(int phase=0;phase<4;++phase) {
    RemoteViewerWindow viewer("target","Fixture");
    viewer.show();
    auto* retry = viewer.findChild<QPushButton*>("remoteRetry");
    auto* status = viewer.findChild<QLabel*>("remoteStatus");
    auto* input = viewer.findChild<QCheckBox*>("desktopInput");
    QVERIFY(retry && status && input && retry->isHidden());
    QSignalSpy requests(&viewer,&RemoteViewerWindow::retryRequested);
    QVERIFY(QMetaObject::invokeMethod(&viewer,"onConnected",Qt::DirectConnection));
    if(phase>0) {
      QVERIFY(QMetaObject::invokeMethod(&viewer,"onInitInfoReceived",Qt::DirectConnection,
        Q_ARG(quint32,800),Q_ARG(quint32,600),Q_ARG(quint8,DesktopInput)));
    }
    if(phase>1) {
      QPixmap pixels(800,600);
      pixels.fill(Qt::blue);
      QVERIFY(QMetaObject::invokeMethod(&viewer,"onFrameReceived",Qt::DirectConnection,Q_ARG(QPixmap,pixels)));
    }
    if(phase==3) {
      QVERIFY(QMetaObject::invokeMethod(&viewer,"onConnectionError",Qt::DirectConnection,Q_ARG(QString,QString("입력 실패"))));
    } else QVERIFY(QMetaObject::invokeMethod(&viewer,"onFrameTimeout",Qt::DirectConnection));
    const auto reason=status->text();
    QVERIFY(reason.contains(QStringList{"화면 정보","첫 화면","새 화면","입력 실패"}.at(phase)));
    QVERIFY(QMetaObject::invokeMethod(&viewer,"onDisconnected",Qt::DirectConnection));
    QCOMPARE(status->text(),reason);
    QVERIFY(viewer.sessionEnded() && !input->isEnabled() && !retry->isHidden());
    QCOMPARE(requests.count(),0);
    retry->click();
    retry->click();
    QCOMPARE(requests.count(),1);
    QCOMPARE(requests.first().first().toString(),QString("target"));
  }
}

void TstRemote::remoteInputFailureNotice() {
  RemoteServer server(new LoopbackTlsListener,nullptr);
  QVERIFY(server.startServer());
  LoopbackRemoteClient client;
  QSignalSpy init(&client,&RemoteClient::initInfoReceived);
  QSignalSpy errors(&client,&RemoteClient::connectionError);
  client.connectToHost("127.0.0.1",server.serverPort(),server.sessionToken(),server.fingerprint());
  QTRY_COMPARE(init.count(),1);
  server.m_closeReason = "input-failed";
  server.stopServer();
  QTRY_VERIFY(!client.isConnected());
  QTRY_VERIFY(!errors.isEmpty());
  QVERIFY(errors.first().first().toString().contains("입력"));
}

void TstRemote::authenticatedDisconnectReleasesSession() {
  RemoteServer server(new LoopbackTlsListener,nullptr);
  QSignalSpy stopped(&server,&RemoteServer::serverStopped);
  for(int i=0;i<2;++i) {
    QVERIFY(server.startServer());
    LoopbackRemoteClient client;
    QSignalSpy init(&client,&RemoteClient::initInfoReceived);
    client.connectToHost("127.0.0.1",server.serverPort(),server.sessionToken(),server.fingerprint());
    QTRY_COMPARE(init.count(),1);
    client.disconnectFromHost();
    QTRY_COMPARE(stopped.count(),i+1);
    QVERIFY(!server.isClientConnected());
    server.stopServer();
    QCOMPARE(stopped.count(),i+1);
  }
}

void TstRemote::desktopPauseRestoresOnlyPreviousMode() {
  QCOMPARE(REMOTE_DESKTOP_WAIT_MS,180000);
  for(int scenario=0;scenario<3;++scenario) {
    RemoteViewerWindow viewer("peer","Test");
    auto* control=viewer.findChild<QCheckBox*>("desktopInput");
    auto* canvas=viewer.findChild<RemoteCanvasWidget*>();
    auto* status=viewer.findChild<QLabel*>("remoteStatus");
    QVERIFY(control && canvas && status);
    const quint8 mode=scenario==2 ? ViewOnly : DesktopInput;
    QVERIFY(QMetaObject::invokeMethod(&viewer,"onInitInfoReceived",Qt::DirectConnection,
        Q_ARG(quint32,800),Q_ARG(quint32,600),Q_ARG(quint8,mode)));
    if(scenario==1) control->click();
    QSignalSpy requests(&viewer,&RemoteViewerWindow::retryRequested);
    for(int i=0;i<2;++i) {
      QVERIFY(QMetaObject::invokeMethod(&viewer,"onDesktopPaused",Qt::DirectConnection));
      QVERIFY(!canvas->isControlEnabled() && !control->isEnabled());
      QVERIFY(status->text().contains("3분"));
      QPixmap frame(320,180);
      frame.fill(Qt::green);
      QVERIFY(QMetaObject::invokeMethod(&viewer,"onFrameReceived",Qt::DirectConnection,Q_ARG(QPixmap,frame)));
      QCOMPARE(canvas->isControlEnabled(),scenario==0);
      QCOMPARE(control->isEnabled(),mode==DesktopInput);
      QVERIFY(!viewer.sessionEnded());
      QCOMPARE(requests.count(),0);
    }
  }
}

void TstRemote::desktopPauseTimeoutAndDisconnect() {
  for(int i=0;i<2;++i) {
    RemoteViewerWindow viewer("peer","Test");
    QVERIFY(QMetaObject::invokeMethod(&viewer,"onInitInfoReceived",Qt::DirectConnection,
        Q_ARG(quint32,800),Q_ARG(quint32,600),Q_ARG(quint8,DesktopInput)));
    QVERIFY(QMetaObject::invokeMethod(&viewer,"onDesktopPaused",Qt::DirectConnection));
    QVERIFY(QMetaObject::invokeMethod(&viewer,i ? "onDisconnected":"onFrameTimeout",Qt::DirectConnection));
    QPixmap late(40,40);
    late.fill(Qt::blue);
    QVERIFY(QMetaObject::invokeMethod(&viewer,"onFrameReceived",Qt::DirectConnection,Q_ARG(QPixmap,late)));
    QVERIFY(viewer.sessionEnded());
    QVERIFY(!viewer.findChild<RemoteCanvasWidget*>()->isControlEnabled());
    if(!i) QVERIFY(viewer.findChild<QLabel*>("remoteStatus")->text().contains("3분"));
  }
}

void TstRemote::desktopPauseRoundTrip() {
  RemoteServer server(new LoopbackTlsListener,nullptr);
  QVERIFY(server.startServer());
  connect(&server,&RemoteServer::clientConnected,&server,[&server]{server.m_frameTimer->stop();});
  LoopbackRemoteClient client;
  QSignalSpy init(&client,&RemoteClient::initInfoReceived);
  QSignalSpy paused(&client,&RemoteClient::desktopPaused);
  QSignalSpy transitions(&server,&RemoteServer::desktopCheck);
  QSignalSpy frames(&client,&RemoteClient::frameReceived);
  QSignalSpy stopped(&server,&RemoteServer::serverStopped);
  client.connectToHost("127.0.0.1",server.serverPort(),server.sessionToken(),server.fingerprint());
  QTRY_COMPARE(init.count(),1);
  QImage image(64,64,QImage::Format_RGB32);
  image.fill(Qt::green);
  QByteArray jpeg;
  QBuffer buffer(&jpeg);
  QVERIFY(buffer.open(QIODevice::WriteOnly));
  QVERIFY(image.save(&buffer,"JPG"));
  RemoteFrameHeader header{64,64,quint32(jpeg.size())};
  auto frame=QByteArray(reinterpret_cast<const char*>(&header),sizeof(header))+jpeg;
  QVERIFY(!server.updateDesktop(false));
  const auto deadline=server.m_desktopDeadline.deadline();
  QVERIFY(!server.updateDesktop(false));
  QCOMPARE(server.m_desktopDeadline.deadline(),deadline);
  QTRY_COMPARE(paused.count(),1);
  QCOMPARE(transitions.count(),1);
  QCOMPARE(transitions.first()[0].toULongLong(),client.pauseNumber());
  QCOMPARE(transitions.first()[1].toString(),QString("paused"));
  server.sendPacket(REMOTE_PKT_FRAME,frame);
  server.sendPacket(REMOTE_PKT_RESUME,"wrong");
  server.sendPacket(REMOTE_PKT_FRAME,frame);
  QTest::qWait(100);
  QCOMPARE(frames.count(),0);
  QVERIFY(server.updateDesktop(true));
  server.m_resuming=true;
  server.sendPacket(REMOTE_PKT_RESUME,server.m_pauseId);
  server.sendPacket(REMOTE_PKT_FRAME,frame);
  QTRY_COMPARE(frames.count(),1);
  QTRY_VERIFY(server.m_pauseId.isEmpty());
  QCOMPARE(transitions.count(),2);
  QCOMPARE(transitions.last()[0],transitions.first()[0]);
  QCOMPARE(transitions.last()[1].toString(),QString("confirmed"));
  QCOMPARE(init.count(),1);
  QCOMPARE(stopped.count(),0);
  QVERIFY(client.isConnected());
  QVERIFY(server.m_returnedToDesktop);
  server.inputFailed("mouse-failed");
  QTRY_COMPARE(init.count(),2);
  QCOMPARE(init.last().at(2).toUInt(),quint32(ViewOnly));
  QVERIFY(server.m_inputBlocked && client.isConnected());
  QVERIFY(!server.updateDesktop(false));
  QTRY_COMPARE(paused.count(),2);
  server.m_desktopDeadline=QDeadlineTimer(0);
  QVERIFY(!server.updateDesktop(true));
  QCOMPARE(transitions.count(),4);
  QCOMPARE(transitions.last()[1].toString(),QString("timeout"));
  QCOMPARE(transitions.last()[0],transitions.at(2)[0]);
  QVERIFY(transitions.last()[0]!=transitions.first()[0]);
  QCOMPARE(stopped.count(),1);
  QVERIFY(!server.isClientConnected());
}

void TstRemote::viewerControlModes() {
  RemoteViewerWindow viewer("fixture", "Fixture");
  auto* input = viewer.findChild<QCheckBox*>("desktopInput");
  QVERIFY(!viewer.findChild<QPushButton*>("windowsAssistance"));
  auto* canvas = viewer.findChild<RemoteCanvasWidget*>();
  QVERIFY(input && canvas);
  auto initMode = [&](quint8 mode) {
    return QMetaObject::invokeMethod(&viewer, "onInitInfoReceived", Qt::DirectConnection,
                                    Q_ARG(quint32, 1024), Q_ARG(quint32, 768), Q_ARG(quint8, mode));
  };
  QVERIFY(!input->isEnabled());
  QVERIFY(initMode(DesktopInput));
  QVERIFY(input->isChecked() && canvas->isControlEnabled());
  input->click();
  QVERIFY(!canvas->isControlEnabled());
  input->click();
  QVERIFY(canvas->isControlEnabled());
  QSignalSpy released(canvas, &RemoteCanvasWidget::releaseInputs);
  QVERIFY(initMode(ViewOnly));
  QCOMPARE(released.count(), 1);
  QVERIFY(!input->isChecked() && !canvas->isControlEnabled());
  QVERIFY(initMode(DesktopInput));
  QVERIFY(QMetaObject::invokeMethod(&viewer, "onDisconnected", Qt::DirectConnection));
  QVERIFY(!input->isEnabled() && !canvas->isControlEnabled());
}

void TstRemote::viewerUpdatesAndFitsOnMaximize() {
  RemoteViewerWindow viewer("fixture","Test");
  viewer.resize(660,380);
  viewer.show();
  auto* canvas = viewer.findChild<RemoteCanvasWidget*>();
  auto* fit = viewer.findChild<QCheckBox*>("fitRemoteScreen");
  auto* control = viewer.findChild<QCheckBox*>("desktopInput");
  auto* frames = viewer.findChild<QLabel*>("remoteFrames");
  auto* scroll = viewer.findChild<QScrollArea*>();
  QVERIFY(canvas && fit && control && frames && scroll);
  QVERIFY(QMetaObject::invokeMethod(&viewer,"onInitInfoReceived",Qt::DirectConnection,
      Q_ARG(quint32,320),Q_ARG(quint32,180),Q_ARG(quint8,DesktopInput)));
  QPixmap pixmap(320,180);
  for(const auto color : {Qt::red,Qt::green,Qt::blue}) {
    pixmap.fill(color);
    QVERIFY(QMetaObject::invokeMethod(&viewer,"onFrameReceived",Qt::DirectConnection,Q_ARG(QPixmap,pixmap)));
    auto image = canvas->grab().toImage();
    QCOMPARE(image.pixelColor(image.rect().center()),QColor(color));
  }
  QVERIFY(frames->text().contains("3"));
  QTest::mouseClick(control,Qt::LeftButton);
  QVERIFY(!canvas->isControlEnabled());
  QTest::mouseClick(control,Qt::LeftButton);
  QVERIFY(canvas->isControlEnabled());
  QTest::mouseClick(fit,Qt::LeftButton);
  QTRY_COMPARE(canvas->size(),pixmap.size());
  viewer.showMaximized();
  QTRY_VERIFY(fit->isChecked() && canvas->isFitToWindow());
  QTRY_COMPARE(canvas->size(),scroll->viewport()->size());
  QVERIFY(canvas->width()>pixmap.width());
  auto image = canvas->grab().toImage();
  QCOMPARE(image.pixelColor(image.width()/2+image.width()/8,image.height()/2),QColor(Qt::blue));
  QVERIFY(QMetaObject::invokeMethod(&viewer,"onDisconnected",Qt::DirectConnection));
  QVERIFY(!control->isEnabled() && !canvas->isControlEnabled());
  QVERIFY(QMetaObject::invokeMethod(&viewer,"onFrameReceived",Qt::DirectConnection,Q_ARG(QPixmap,pixmap)));
  QVERIFY(frames->text().contains("3"));
}

void TstRemote::successiveJpegsOverTls() {
  RemoteServer server(new LoopbackTlsListener,nullptr);
  QVERIFY(server.startServer());
  connect(&server,&RemoteServer::clientConnected,&server,[&server]{server.m_frameTimer->stop();});
  LoopbackRemoteClient client;
  QSignalSpy init(&client,&RemoteClient::initInfoReceived);
  QSignalSpy frames(&client,&RemoteClient::frameReceived);
  client.connectToHost("127.0.0.1",server.serverPort(),server.sessionToken(),server.fingerprint());
  QTRY_COMPARE(init.count(),1);
  for(int i=0;i<3;++i) {
    QImage image(320,180,QImage::Format_RGB32);
    image.fill(QColor(20+i*90,50,50));
    QByteArray jpeg;
    QBuffer buffer(&jpeg);
    QVERIFY(buffer.open(QIODevice::WriteOnly));
    QVERIFY(image.save(&buffer,"JPG"));
    RemoteFrameHeader header{320,180,quint32(jpeg.size())};
    server.sendPacket(REMOTE_PKT_FRAME,QByteArray(reinterpret_cast<const char*>(&header),sizeof(header))+jpeg);
    QTRY_COMPARE(frames.count(),i+1);
    const auto received=frames.last().first().value<QPixmap>().toImage();
    QCOMPARE(received.size(),image.size());
    QVERIFY(qAbs(received.pixelColor(10,10).red()-(20+i*90))<6);
  }
  client.disconnectFromHost();
}

void TstRemote::explicitConsentRequired() {
  for (int i = 0; i < 7; ++i) {
    RemoteConsent dialog("192.168.10.212", i == 5 ? 10 : 30000);
    QSignalSpy finished(&dialog, &QDialog::finished);
    dialog.show();
    QVERIFY(!dialog.approved());
    QVERIFY(!dialog.testAttribute(Qt::WA_QuitOnClose));
    auto* buttons = dialog.findChild<QDialogButtonBox*>();
    QVERIFY(buttons);
    QPushButton *yes = nullptr, *no = nullptr;
    for (auto* button : buttons->findChildren<QPushButton*>()) {
      if (buttons->buttonRole(button) == QDialogButtonBox::AcceptRole) yes = button;
      if (buttons->buttonRole(button) == QDialogButtonBox::RejectRole) no = button;
    }
    QVERIFY(yes && no && no->isDefault() && !yes->isDefault());
    switch (i) {
      case 0: case 1: no->click(); break;
      case 2: dialog.close(); break;
      case 3: QTest::keyClick(&dialog, Qt::Key_Escape); break;
      case 4: dialog.accept(); break; // A generic accept is not explicit approval.
      case 5: QTRY_COMPARE(finished.count(), 1); QVERIFY(dialog.expired()); break;
      case 6: yes->click(); break;
    }
    QCOMPARE(finished.count(), 1);
    QCOMPARE(dialog.approved(), i == 6);
  }
}

void TstRemote::subnetPolicyFailsClosed() {
  for(quint32 host=1;host<65535;++host) QVERIFY(RemoteAccess::allowedAddress(QHostAddress(0xc0a80000u + host)));
  QVERIFY(RemoteAccess::allowedConnection(QHostAddress("192.168.1.212"),QHostAddress("192.168.200.10")));
  QVERIFY(RemoteAccess::allowedConnection(QHostAddress("192.168.10.212"),QHostAddress("::ffff:192.168.10.1")));
  for(const auto& text : {"192.168.0.0","192.168.255.255","192.167.255.254","192.169.0.1","10.0.0.1","172.16.1.1","8.8.8.8","127.0.0.1","0.0.0.0","255.255.255.255","::1","fe80::1","2001:db8::1","::ffff:8.8.8.8"}) {
    const QHostAddress address(text); QVERIFY(!RemoteAccess::allowedAddress(address));
    QVERIFY(!RemoteAccess::allowedConnection(QHostAddress("192.168.10.212"),address));
    QVERIFY(!RemoteAccess::allowedConnection(address,QHostAddress("192.168.10.212")));
  }
  QVERIFY(!RemoteAccess::allowedAddress(QHostAddress()));
}
void TstRemote::productionClientAndListenerRejectLoopback() {
  RemoteServer server; QVERIFY(server.startServer());
  QSignalSpy accepted(&server,&RemoteServer::clientConnected);
  RemoteClient client; QSignalSpy errors(&client,&RemoteClient::connectionError);
  client.connectToHost("127.0.0.1",server.serverPort(),server.sessionToken(),server.fingerprint());
  QCOMPARE(errors.count(),1); QVERIFY(!client.isConnected());
  client.connectToHost("localhost",server.serverPort(),server.sessionToken(),server.fingerprint());
  QCOMPARE(errors.count(),2); // No hostname resolution can bypass numeric address checks.
  for(const auto& host : {"8.8.8.8","10.0.0.1","192.169.0.1","192.168.0.0","192.168.255.255","::1","fe80::1"}) {
    const int before = errors.count();
    client.connectToHost(host,server.serverPort(),server.sessionToken(),server.fingerprint());
    QCOMPARE(errors.count(),before+1); QVERIFY(!client.isConnected());
  }
  QTcpSocket socket; socket.connectToHost(QHostAddress::LocalHost,server.serverPort());
  QVERIFY(socket.waitForConnected()); QTRY_COMPARE(socket.state(),QAbstractSocket::UnconnectedState);
  QCOMPARE(accepted.count(),0); QVERIFY(!server.isClientConnected());
}

void TstRemote::repeatedFailureAndCloseHaveNoModalDialog() {
  RemoteViewerWindow viewer("fixture","Fixture");
  QSignalSpy closed(&viewer,&RemoteViewerWindow::viewerClosed);
  for(int i=0;i<2;++i){QVERIFY(QMetaObject::invokeMethod(&viewer,"onDisconnected",Qt::DirectConnection));QVERIFY(QMetaObject::invokeMethod(&viewer,"onConnectionError",Qt::DirectConnection,Q_ARG(QString,QString("test rejection"))));QVERIFY(!QApplication::activeModalWidget());}
  viewer.close();viewer.close();QVERIFY(closed.size()<=1);
  RemoteServer server(new LoopbackTlsListener,nullptr);
  for(int i=0;i<2;++i){QVERIFY(server.startServer());QCOMPARE(server.sessionToken().size(),32);server.stopServer();server.stopServer();QVERIFY(!server.isClientConnected());}
}

void TstRemote::authenticatedTlsConnection() {
  RemoteServer server(new LoopbackTlsListener, nullptr);
  QVERIFY(server.startServer());
  QSignalSpy accepted(&server, &RemoteServer::clientConnected);
  LoopbackRemoteClient client;
  QSignalSpy init(&client, &RemoteClient::initInfoReceived);
  client.connectToHost("127.0.0.1", server.serverPort(), server.sessionToken(), server.fingerprint());
  QTRY_COMPARE(accepted.count(), 1);
  QTRY_COMPARE(init.count(), 1);
  QCOMPARE(init.at(0).at(2).toUInt(), quint32(ViewOnly));
  QVERIFY(!server.controlAllowed());
  client.sendKeyEvent(REMOTE_KEY_PRESS, Qt::Key_A, Qt::NoModifier);
  client.sendMouseButton(REMOTE_MOUSE_PRESS, Qt::LeftButton, 10, 10);
  QTest::qWait(30);
  QVERIFY(server.m_pressedKeys.isEmpty());
  QVERIFY(server.m_pressedButtons.isEmpty());
  QVERIFY(server.isClientConnected());
  QVERIFY(client.isConnected());
  client.disconnectFromHost();
  QTRY_VERIFY(!server.isClientConnected());
}

void TstRemote::incorrectTokenCannotAccessDesktop() {
  RemoteServer server(new LoopbackTlsListener, nullptr);
  QVERIFY(server.startServer());
  QSignalSpy accepted(&server, &RemoteServer::clientConnected);
  LoopbackRemoteClient client;
  QSignalSpy ended(&client, &RemoteClient::disconnected);
  client.connectToHost("127.0.0.1", server.serverPort(), QByteArray(32, 'x'), server.fingerprint());
  QTRY_VERIFY(ended.count() > 0);
  QCOMPARE(accepted.count(), 0);
  QVERIFY(!server.isClientConnected());
}

void TstRemote::incorrectCertificatePinFailsClosed() {
  RemoteServer server(new LoopbackTlsListener, nullptr);
  QVERIFY(server.startServer());
  QSignalSpy accepted(&server, &RemoteServer::clientConnected);
  LoopbackRemoteClient client;
  QSignalSpy ended(&client, &RemoteClient::disconnected);
  client.connectToHost("127.0.0.1", server.serverPort(), server.sessionToken(), QByteArray(64, '0'));
  QTRY_VERIFY(ended.count() > 0);
  QCOMPARE(accepted.count(), 0);
}

void TstRemote::plaintextConnectionCannotAccessDesktop() {
  RemoteServer server(new LoopbackTlsListener, nullptr);
  QVERIFY(server.startServer());
  QSignalSpy accepted(&server, &RemoteServer::clientConnected);
  QTcpSocket socket;
  socket.connectToHost("127.0.0.1", server.serverPort());
  QVERIFY(socket.waitForConnected());
  socket.write("plaintext unauthenticated client\n");
  QTRY_COMPARE(socket.state(), QAbstractSocket::UnconnectedState);
  QCOMPARE(accepted.count(), 0);
}

void TstRemote::oversizedAuthenticatedPacketDisconnects() {
  RemoteServer server(new LoopbackTlsListener, nullptr);
  QVERIFY(server.startServer());
  QSignalSpy accepted(&server, &RemoteServer::clientConnected);
  QSslSocket socket;
  socket.setPeerVerifyMode(QSslSocket::VerifyNone); // Test-only oracle client.
  socket.connectToHostEncrypted("127.0.0.1", server.serverPort());
  QTRY_VERIFY(socket.isEncrypted());
  auto send = [&socket](quint8 type, quint32 size, const QByteArray& data = {}) {
    RemotePacketHeader header{REMOTE_MAGIC, type, size};
    socket.write(reinterpret_cast<const char*>(&header), sizeof(header));
    socket.write(data);
  };
  const QByteArray token = server.sessionToken();
  send(REMOTE_PKT_AUTH, token.size(), token);
  QTRY_COMPARE(accepted.count(), 1);
  send(REMOTE_PKT_KEY, REMOTE_MAX_PAYLOAD + 1);
  QTRY_COMPARE(socket.state(), QAbstractSocket::UnconnectedState);
}

void TstRemote::fragmentedMessengerIdentificationAndOversizedFrame() {
  lmcCrypto crypto;
  crypto.setLegacyCompatibility(false);
  QVERIFY(!crypto.generateRSA().isEmpty());
  lmcTcpNetwork network;
  QString localId("local-test");
  network.setLocalId(&localId);
  network.setCrypto(&crypto);
  network.init(0);
  network.start();
  QVERIFY(network.serverPort() > 0);
  QTcpSocket client;
  client.connectToHost("127.0.0.1", network.serverPort());
  QVERIFY(client.waitForConnected());
  client.write("MSG");
  client.flush();
  QTest::qWait(250); // A strict header split here must not be mistaken for a legacy ID.
  QCOMPARE(client.bytesAvailable(), qint64(0));
  client.write("2\nremote-test\n");
  QTRY_VERIFY(client.bytesAvailable() > 0);
  client.readAll();
  client.write(QByteArray::fromHex("ffffffff"));
  QTRY_COMPARE(client.state(), QAbstractSocket::UnconnectedState);
  network.stop();
}

QTEST_MAIN(TstRemote)
#include "tst_remote.moc"
