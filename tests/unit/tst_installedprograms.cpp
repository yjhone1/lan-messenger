// SPDX-License-Identifier: GPL-3.0-or-later
#include <QtTest>
#include <QTemporaryDir>
#include <QJsonDocument>
#include <QTableWidget>
#include <QPushButton>
#include <QTcpServer>
#include "network/netstreamer.h"
#include "security/installedprograms.h"
#include "security/installedprogramsview.h"
#include "core/settings.h"
class TstInstalledPrograms : public QObject {
  Q_OBJECT
  QTemporaryDir settings;
private slots:
  void initTestCase() {
    QStandardPaths::setTestModeEnabled(true);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    lmcSettings local; local.remove("Security/AdminSalt"); local.remove("Security/AdminVerifier"); local.sync();
    QVERIFY(AdminAuth::setPassword("inventory-test-password-2026"));
  }
  void actualAddressAndAuthentication() {
    QVERIFY(InstalledPrograms::allowedRequester(QHostAddress("192.168.10.212")));
    QVERIFY(InstalledPrograms::allowedRequester(QHostAddress("::ffff:192.168.10.212")));
    for(const auto& ip : {"192.168.10.21", "192.168.10.213", "127.0.0.1", "::1", "0.0.0.0"})
      QVERIFY(!InstalledPrograms::allowedRequester(QHostAddress(ip)));
    AdminAuth auth;
    auto attempt = [&](const QString& requester, const QHostAddress& address, const QString& password, const QString& purpose) {
      const auto challenge = auth.challenge(requester,"target","installed-programs");
      const auto nonce = challenge.value("nonce").toString();
      const auto key = AdminAuth::derive(password,QByteArray::fromHex(challenge.value("salt").toString().toLatin1()));
      const auto proof = AdminAuth::proof(key,AdminAuth::context(requester,"target",purpose,nonce));
      const auto authorized = InstalledPrograms::authorize(auth,requester,"target",nonce,proof,address);
      QVERIFY(InstalledPrograms::authorize(auth,requester,"target",nonce,proof,address).isEmpty()); // single-use
      if(requester == "valid") QCOMPARE(authorized,key); else QVERIFY(authorized.isEmpty());
    };
    attempt("valid",QHostAddress("192.168.10.212"),"inventory-test-password-2026","installed-programs");
    attempt("advertised-192.168.10.212",QHostAddress("192.168.10.213"),"inventory-test-password-2026","installed-programs");
    attempt("bad-password",QHostAddress("192.168.10.212"),"wrong","installed-programs");
    attempt("wrong-purpose",QHostAddress("192.168.10.212"),"inventory-test-password-2026","diagnostics");
  }
  void boundedMetadataAndUnicode() {
    QJsonArray input;
    for(int n=0;n<3000;++n) input.append(QJsonObject{{"name",QString::fromUtf8("한글 프로그램 ")+QString::number(n)},
      {"publisher",QString(400,'x')},{"UninstallString","private command"},{"license","secret"}});
    const auto snapshot = InstalledPrograms::boundedSnapshot(input,{});
    const auto rows = snapshot.value("entries").toArray();
    QVERIFY(snapshot.value("truncated").toBool()); QVERIFY(rows.size()<=1000); QVERIFY(!rows.isEmpty());
    QVERIFY(QJsonDocument(snapshot).toJson(QJsonDocument::Compact).size()<220*1024);
    QVERIFY(rows.first().toObject().value("name").toString().startsWith(QString::fromUtf8("한글")));
    QVERIFY(!QJsonDocument(snapshot).toJson().contains("private command"));
    QVERIFY(!rows.first().toObject().contains("license"));
    QVERIFY(rows.first().toObject().value("publisher").toString().size()<=256);
  }
  void socketAddressCannotUseAdvertisedAddress() {
    QTcpServer server; QVERIFY(server.listen(QHostAddress::LocalHost));
    QTcpSocket client; client.connectToHost(QHostAddress::LocalHost,server.serverPort());
    QVERIFY(client.waitForConnected(2000));
    QTRY_VERIFY(server.hasPendingConnections());
    MsgStream stream("local","advertised-admin","192.168.10.212",0);
    QVERIFY(stream.peerHostAddress().isNull());
    stream.init(server.nextPendingConnection());
    QCOMPARE(stream.peerHostAddress(),QHostAddress(QHostAddress::LocalHost));
    QVERIFY(!InstalledPrograms::allowedRequester(stream.peerHostAddress()));
    stream.stop(); QVERIFY(stream.peerHostAddress().isNull());
  }
  void collectorReturnsBoundedCoverageWithoutLoggingInventory() {
    const auto snapshot = InstalledPrograms::collect();
    QVERIFY(!snapshot.value("collectedUtc").toString().isEmpty());
    QVERIFY(!snapshot.value("sources").toArray().isEmpty());
    QVERIFY(snapshot.value("entries").toArray().size()<=1000);
    QVERIFY(QJsonDocument(snapshot).toJson(QJsonDocument::Compact).size()<220*1024);
  }
  void oneShotTargetGenerationAndAddressLoss() {
    QStringList addresses{"192.168.10.212"};
    InstalledProgramsView view(nullptr,[&]{return addresses;}); view.setTarget("first");
    QSignalSpy query(&view,&InstalledProgramsView::queryRequested);
    auto* refresh = view.findChild<QPushButton*>("installedProgramsRefresh");
    auto* table = view.findChild<QTableWidget*>("installedProgramsTable");
    QVERIFY(refresh->isEnabled()); QCOMPARE(query.count(),0);
    refresh->click(); QCOMPARE(query.count(),1);
    const quint64 old = query.last()[1].toULongLong();
    view.setTarget("second"); view.setTarget("first"); refresh->click();
    const auto current = query.last()[1].toULongLong();
    const auto snapshot = InstalledPrograms::boundedSnapshot({QJsonObject{{"name","Example"}}},{});
    view.result("first",old,snapshot); QCOMPARE(table->rowCount(),0);
    view.result("other",current,snapshot); QCOMPARE(table->rowCount(),0);
    view.result("first",current,snapshot); QCOMPARE(table->rowCount(),1);
    QTest::qWait(1100); QCOMPARE(query.count(),2); // no periodic query
    addresses = QStringList{"192.168.10.213"};
    QTRY_COMPARE(table->rowCount(),0); QVERIFY(!refresh->isEnabled());
    refresh->click(); QCOMPARE(query.count(),2);
  }
};
QTEST_MAIN(TstInstalledPrograms)
#include "tst_installedprograms.moc"
