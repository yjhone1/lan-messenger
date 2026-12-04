// SPDX-License-Identifier: GPL-3.0-or-later
#include <QtTest>
#include <QTemporaryDir>
#include "network/resumemonitor.h"
#include "network/tcpnetwork.h"
#include "network/network.h"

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
  void freshAuthenticatedMessagingWorksAfterTransportRestart() {
    lmcCrypto ca,cb; ca.setLegacyCompatibility(false); cb.setLegacyCompatibility(false);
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
};
QTEST_MAIN(TstNetworkRecovery)
#include "tst_networkrecovery.moc"
