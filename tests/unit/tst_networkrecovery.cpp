// SPDX-License-Identifier: GPL-3.0-or-later
#include <QtTest>
#include <QTemporaryDir>
#include <QJsonDocument>
#include "network/resumemonitor.h"
#include "network/tcpnetwork.h"
#include "network/network.h"
#include "messaging/messaging.h"
#include "messaging/message.h"
#include "security/adminaudit.h"

static quint16 freePort() {
  QTcpServer server;
  if(!server.listen(QHostAddress::LocalHost,0)) return 0;
  return server.serverPort();
}
class TstNetworkRecovery : public QObject {
  Q_OBJECT
  QTemporaryDir settings;
private slots:
  void initTestCase() {
    QVERIFY(settings.isValid());
    QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,settings.path());
    QStandardPaths::setTestModeEnabled(true);
    qRegisterMetaType<QString*>("QString*");
  }
  void diagnosticsDistinguishDefaultsAndExcludeSecrets() {
    lmcSettings saved;
    saved.remove(IDS_PROTOCOLMODE);
    saved.setValue("Security/TestCredential", "diagnostic-secret-sentinel");
    saved.setValue("History/TestMessage", "private-chat-sentinel");
    saved.sync();
    lmcNetwork network;
    XmlMessage init;
    network.init(&init);
    auto snapshot = network.diagnostics();
    QCOMPARE(snapshot.value("저장설정").toObject().value(IDS_PROTOCOLMODE).toObject().value("출처").toString(), QString("기본값"));
    const auto json = QJsonDocument(snapshot).toJson();
    QVERIFY(!json.contains("diagnostic-secret-sentinel"));
    QVERIFY(!json.contains("private-chat-sentinel"));
    saved.setValue(IDS_PROTOCOLMODE, "Strict v3.0"); saved.sync();
    lmcNetwork strict; strict.init(&init);
    snapshot = strict.diagnostics();
    QCOMPARE(snapshot.value("실제프로토콜").toString(), QString("Strict v3.0"));
    QCOMPARE(snapshot.value("저장설정").toObject().value(IDS_PROTOCOLMODE).toObject().value("출처").toString(), QString("저장된 설정"));
    QCOMPARE(snapshot.value("검색신호수신횟수").toInt(), 0);
    QCOMPARE(snapshot.value("실제TCP수신포트").toInt(), 0);
    saved.remove("Security/TestCredential"); saved.remove("History/TestMessage");
    saved.remove(IDS_PROTOCOLMODE); saved.sync();
  }
  void saverDoesNotDisconnectAndResumeSignalsAreObservable() {
    ResumeMonitor monitor;
    QSignalSpy recovery(&monitor,&ResumeMonitor::recoveryRequested);
    monitor.start(false);
    const auto now=QDateTime::currentMSecsSinceEpoch();
    monitor.observe(now,true,false);
    monitor.observe(now+2000,true,true);
    monitor.observe(now+4000,true,true);
    QCOMPARE(recovery.count(),0); // Saver active: keep the transport running.
    monitor.observe(now+6000,true,false);
    QCOMPARE(recovery.count(),1);
    monitor.resumed(); monitor.unlocked();
    QCOMPARE(recovery.count(),3);
    monitor.observe(now+23000,false,false);
    QCOMPARE(recovery.count(),4); // Missed notifications still recover after a long timer gap.
    monitor.stop(); monitor.resumed(); monitor.unlocked(); monitor.observe(now+90000,true,false);
    QCOMPARE(recovery.count(),4);
  }
  void legacyIdentifierDoesNotConsumeCoalescedHandshake_data() {
    QTest::addColumn<QString>("peer");
    QTest::addColumn<int>("split");
    QTest::newRow("coalesced") << QString("remote-peer") << -1;
    QTest::newRow("partial-frame-length") << QString("remote-peer") << 2;
    QTest::newRow("partial-frame-header") << QString("remote-peer") << 6;
    QTest::newRow("known-local-id") << QString("local-peer") << -1;
    QTest::newRow("id-prefix-collision") << QString("local-peer-extended") << -1;
    QTest::newRow("unicode-id") << QString::fromUtf8("한글 사용자") << -1;
    QTest::newRow("packet-name-is-valid-id-text") << QString("remote-HNDSHK") << -1;
  }
  void legacyIdentifierDoesNotConsumeCoalescedHandshake() {
    QFETCH(QString, peer); QFETCH(int, split);
    lmcCrypto serverCrypto, clientCrypto;
    serverCrypto.setLegacyCompatibility(true); clientCrypto.setLegacyCompatibility(true);
    QVERIFY(!serverCrypto.generateRSA().isEmpty());
    QString local("local-peer");
    QByteArray publicKey = serverCrypto.publicKey;
    QByteArray handshake = clientCrypto.generateAES(&local, publicKey);
    QVERIFY(!handshake.isEmpty());
    handshake.prepend("HNDSHK");
    QByteArray frame;
    QDataStream stream(&frame, QIODevice::WriteOnly);
    stream << quint32(handshake.size());
    frame.append(handshake);
    lmcTcpNetwork network;
    network.setCrypto(&serverCrypto); network.setLocalId(&local);
    network.init(freePort()); network.start(); QVERIFY(network.serverPort() > 0);
    QString observed;
    connect(&network, &lmcTcpNetwork::newConnection, this, [&](QString* id, QString*) { observed = *id; });
    QTcpSocket socket;
    socket.connectToHost(QHostAddress::LocalHost, network.serverPort());
    QVERIFY(socket.waitForConnected(3000));
    const QByteArray id = QByteArray("MSG") + peer.toUtf8();
    socket.write(id + (split < 0 ? frame : frame.left(split))); socket.flush();
    if(split >= 0) {
      QTest::qWait(225); // Longer than the legacy identifier quiet-period timer.
      socket.write(frame.mid(split)); socket.flush();
    }
    QTRY_VERIFY_WITH_TIMEOUT(serverCrypto.hasSession(&peer), 3000);
    QCOMPARE(observed, peer);
    network.stop();
  }
  void binaryIdentifiersAreRejectedWithoutLoggingTheirContents() {
    lmcTcpNetwork network;
    QString local("local"), host("127.0.0.1");
    network.setLocalId(&local); network.init(freePort()); network.start();
    QString invalid = QString("peer") + QChar(0) + "private-packet-sentinel";
    network.addConnection(&invalid, &host, network.serverPort());
    QVERIFY(network.findChildren<MsgStream*>().isEmpty());
    QCOMPARE(AdminAudit::recent().last().toObject().value("detail").toString(), QString("Error: Invalid peer identifier rejected"));
    QTcpSocket socket;
    socket.connectToHost(QHostAddress::LocalHost, network.serverPort());
    QVERIFY(socket.waitForConnected(3000));
    socket.write(QByteArray("MSG2\npeer") + char(0) + "private-packet-sentinel\n"); socket.flush();
    QTRY_COMPARE(socket.state(), QAbstractSocket::UnconnectedState);
    QVERIFY(network.findChildren<MsgStream*>().isEmpty());
    network.stop();
  }
  void closesMultipleIncomingConnectionsWithoutInvalidatingIteration() {
    lmcTcpNetwork network;
    QString id("local"); network.setLocalId(&id);
    network.init(freePort()); network.start();
    QVERIFY(network.serverPort()>0);
    QSignalSpy lost(&network,&lmcTcpNetwork::connectionLost);
    QList<QTcpSocket*> clients;
    for(int i=0;i<4;++i) {
      auto* socket=new QTcpSocket(this); clients.append(socket);
      socket->connectToHost(QHostAddress::LocalHost,network.serverPort());
      QVERIFY(socket->waitForConnected(3000));
      socket->write("MSG2\npeer-"+QByteArray::number(i)+"\n"); socket->flush();
    }
    QTRY_COMPARE(network.findChildren<MsgStream*>().size(),4);
    network.stop();
    QCOMPARE(lost.count(),4);
    QCOMPARE(network.serverPort(),0);
    for(auto* socket:clients) QTRY_COMPARE(socket->state(),QAbstractSocket::UnconnectedState);
    QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);
    QCOMPARE(network.findChildren<MsgStream*>().size(),0);
    network.start(); QVERIFY(network.serverPort()>0); network.stop();
    qDeleteAll(clients);
  }
  void freshAuthenticatedMessagingWorksAfterTransportRestart_data() {
    QTest::addColumn<bool>("legacy");
    QTest::newRow("strict") << false;
    QTest::newRow("legacy") << true;
  }
  void freshAuthenticatedMessagingWorksAfterTransportRestart() {
    QFETCH(bool,legacy);
    lmcCrypto ca,cb; ca.setLegacyCompatibility(legacy); cb.setLegacyCompatibility(legacy);
    QVERIFY(!ca.generateRSA().isEmpty()); QVERIFY(!cb.generateRSA().isEmpty());
    lmcTcpNetwork a,b;
    QString aid("a-peer"),bid("b-peer"),host("127.0.0.1");
    a.setLocalId(&aid); b.setLocalId(&bid); a.setCrypto(&ca); b.setCrypto(&cb);
    a.init(freePort()); a.start(); b.init(freePort()); b.start();
    QVERIFY(a.serverPort()>0 && b.serverPort()>0);
    QStringList atA,atB;
    connect(&a,&lmcTcpNetwork::messageReceived,this,[&](DatagramHeader*,QString* text){atA.append(*text);});
    connect(&b,&lmcTcpNetwork::messageReceived,this,[&](DatagramHeader*,QString* text){atB.append(*text);});
    a.addConnection(&bid,&host,b.serverPort());
    a.addConnection(&bid,&host,b.serverPort()); // Duplicate discovery while handshaking is ignored.
    b.addConnection(&aid,&host,a.serverPort()); // Both peers may wake/discover simultaneously.
    QTRY_VERIFY_WITH_TIMEOUT(a.canSendTo(&bid)&&b.canSendTo(&aid),15000);
    QString before("before sleep"); a.sendMessage(&bid,&before);
    QTRY_VERIFY(atB.contains(before));
    a.stop();
    QVERIFY(!ca.hasSession(&bid));
    QTRY_VERIFY(!cb.hasSession(&aid));
    a.start(); a.addConnection(&bid,&host,b.serverPort());
    QTRY_VERIFY_WITH_TIMEOUT(a.canSendTo(&bid)&&b.canSendTo(&aid),15000);
    QString after("after resume"); a.sendMessage(&bid,&after); b.sendMessage(&aid,&after);
    QTRY_VERIFY(atA.contains(after)&&atB.contains(after));
    a.stop(); b.stop();
  }
  void refusedConnectionsDoNotLeaveAnUnusableStream() {
    lmcTcpNetwork network;
    QString id("local"),peer("missing"),host("127.0.0.1");
    network.setLocalId(&id); network.init(freePort()); network.start();
    QSignalSpy lost(&network,&lmcTcpNetwork::connectionLost);
    network.addConnection(&peer,&host,freePort());
    QTRY_COMPARE(lost.count(),1);
    QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);
    QCOMPARE(network.findChildren<MsgStream*>().size(),0);
    network.stop();
  }
  void recoveryRequestsAreCoalescedAndStoppedNetworksStayStopped() {
    lmcSettings local;
    QUdpSocket reservation;
    QVERIFY(reservation.bind(QHostAddress(QHostAddress::LocalHost),quint16(0)));
    const auto udpPort=reservation.localPort(); reservation.close();
    local.setValue(IDS_TCPPORT,QString::number(freePort()));
    local.setValue(IDS_UDPPORT,int(udpPort)); local.sync();
    XmlMessage init;
    lmcNetwork network; network.init(&init); network.start();
    if(!network.isConnected || !network.canReceive || !network.tcpServerPort()) {
      network.stop(); QSKIP("No suitable local network interface for a bind-only recovery check");
    }
    QSignalSpy changes(&network,&lmcNetwork::connectionStateChanged);
    network.requestRecovery("resume"); network.requestRecovery("unlock"); network.requestRecovery("saver");
    QTRY_COMPARE_WITH_TIMEOUT(changes.count(),2,6000);
    QVERIFY(network.isConnected && network.canReceive && network.tcpServerPort()>0);
    network.stop(); network.requestRecovery("must not restart after shutdown");
    QTest::qWait(900);
    QCOMPARE(network.tcpServerPort(),0);
    QCOMPARE(changes.count(),2);
  }
  void recoveryAbortsPendingFileTransfersWithAnError() {
    lmcTcpNetwork network;
    QString id("local"),peer("receiver"),host("127.0.0.1");
    network.setLocalId(&id); network.init(freePort()); network.start();
    QTcpServer receiver; QVERIFY(receiver.listen(QHostAddress::LocalHost,0));
    XmlMessage request;
    request.addData(XN_FILEID,QString(32,'a'));
    request.addData(XN_FILETYPE,FileTypeNames[0]);
    request.addData(XN_FILESIZE,"10"); request.addData(XN_FILENAME,"fixture");
    QString data=request.toString();
    int errors=0;
    connect(&network,&lmcTcpNetwork::progressReceived,this,[&](QString*,QString* text){
      XmlMessage message(*text); if(message.data(XN_FILEOP)==FileOpNames[FO_Error]) ++errors;
    });
    network.initSendFile(&peer,&host,&data,receiver.serverPort());
    network.stop();
    QCOMPARE(errors,1);
    QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);
    QCOMPARE(network.findChildren<FileSender*>().size(),0);
  }
  void contactListsPopulateAfterLegacyDiscovery() {
    lmcSettings settings;
    settings.setValue(IDS_PROTOCOLMODE,"Legacy v1.0");
    settings.setValue(IDS_LEGACYCOMPAT,true);
    const auto setup = [&](lmcMessaging& messenger,const QString& id) {
      QUdpSocket reserve;
      if(!reserve.bind(QHostAddress(QHostAddress::LocalHost),quint16(0))) return false;
      const int port=reserve.localPort(); reserve.close();
      settings.setValue(IDS_TCPPORT,QString::number(freePort())); settings.setValue(IDS_UDPPORT,port); settings.sync();
      XmlMessage init; messenger.init(&init);
      messenger.localUser->id=id; messenger.localUser->name=id;
      messenger.findChild<lmcNetwork*>()->setLocalId(&messenger.localUser->id);
      messenger.start(); messenger.localUser->address="127.0.0.1";
      return messenger.isConnected()&&messenger.canReceive();
    };
    lmcMessaging a,b;
    if(!setup(a,"a-legacy-fixture") || !setup(b,"b-legacy-fixture")) { a.stop(); b.stop(); QSKIP("No local adapter for bind-only discovery test"); }
    const auto announce = [](lmcMessaging& target,lmcMessaging& peer) {
      XmlMessage announce;
      announce.addData(XN_TCPPORT,QString::number(peer.findChild<lmcNetwork*>()->tcpServerPort()));
      QString wire=Message::addHeader(MT_Announce,1,&peer.localUser->id,nullptr,&announce);
      DatagramHeader header(DT_Broadcast,peer.localUser->id,"127.0.0.1");
      return QMetaObject::invokeMethod(&target,"receiveBroadcast",Qt::DirectConnection,Q_ARG(DatagramHeader*,&header),Q_ARG(QString*,&wire));
    };
    QVERIFY(announce(a,b)); QVERIFY(announce(b,a));
    QTRY_VERIFY_WITH_TIMEOUT(a.getUser(&b.localUser->id)!=nullptr && b.getUser(&a.localUser->id)!=nullptr,15000);
    a.stop(); b.stop();
  }
};
QTEST_MAIN(TstNetworkRecovery)
#include "tst_networkrecovery.moc"
