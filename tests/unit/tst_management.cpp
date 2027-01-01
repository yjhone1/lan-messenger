// SPDX-License-Identifier: GPL-3.0-or-later
#include <QtTest>
#include <QCheckBox>
#include "security/stabilityreport.h"
#include "security/dashboardlauncher.h"
#include "security/stabilitysimulation.h"
#include <QTemporaryDir>
#include <QJsonDocument>
#include <QJsonArray>
#include <QFile>
#include <QTableWidget>
#include <QTextBrowser>
#include <QPushButton>
#include <QProcess>
#include <QThread>
#include <QMessageBox>
#include <QPointer>
#include <cstdio>
#ifdef Q_OS_WIN
#include <windows.h>
#endif
#include "security/managementaccess.h"
#include "gui/main/mainwindow.h"
#include "gui/contacts/usertreewidget.h"
#include "messaging/messaging.h"
#include "security/remoteaccess.h"
#include "security/agentmanagerdialog.h"
#include "security/agentdailymonitor.h"
#include <QUuid>
#include <QPlainTextEdit>
#include "gui/contacts/userinfowindow.h"
#include <QTabWidget>
#include <QLabel>
#include "security/managedpc.h"
#include "security/managementdialog.h"
#include "security/terminationdiagnostics.h"
#include "security/agentadministration.h"
#include "security/aiagentblocker.h"
#include "security/agentcatalog.h"
#include <QLineEdit>
#include <QDialogButtonBox>
#include "core/settings.h"
#include "core/stdlocation.h"
#include "app/rosterrecovery.h"
#include "messaging/rosterfile.h"
#include "security/adminaudit.h"
class TstManagement : public QObject {
  Q_OBJECT
  QTemporaryDir settings;
private slots:
  void dashboardRejectsUnapprovedImage() {
    DashboardLauncher launcher;
    QVERIFY(!launcher.verify(0));
    QVERIFY(!launcher.verify(quint32(QCoreApplication::applicationPid())));
    QVERIFY(launcher.executable().isEmpty());
  }
  void dashboardTracksConnections() {
    bool designated=true;
    ManagementDialog d(nullptr,[&]{return QStringList{designated?"192.168.10.212":"192.168.10.20"};});
    d.attachDashboard();
    User a{}; a.id="a"; a.name="개발실"; a.address="192.168.10.8"; a.group="g";
    User b=a; b.id="b";
    User local=a; local.id="self"; local.address="192.168.10.212";
    User invalid=a; invalid.id="blocked";invalid.address="203.0.113.45";
    const auto rows=[&]{return QJsonDocument::fromJson(d.dashboardRows({Group("g","업무 그룹")},"self")).array();};
    d.setPeers({a,b,local,a,invalid});
    auto before=rows();
    QCOMPARE(before.size(),3);
    QVERIFY(before.at(2).toObject()["local"].toBool());
    const auto first=before.at(0).toObject()["key"].toInt();
    QCOMPARE(before.at(0).toObject()["state"].toString(),QString("미확인"));
    QVERIFY(d.openPanel(first,0));
    QVERIFY(!d.findChild<QTableWidget*>("managementPeers"));
    QVERIFY(d.windowTitle().contains(a.address));
    QVERIFY(!d.openPanel(first,9));
    d.close();
    QVERIFY(d.openPanel(first,3));
    d.setPeers({b,local});
    QVERIFY(!d.isVisible());
    QCOMPARE(rows().size(),2);
    QCOMPARE(rows().at(0),before.at(1));
    d.setPeers({a,b,local});
    QCOMPARE(rows().size(),3);
    QCOMPARE(rows().at(0).toObject()["group"].toString(),QString("업무 그룹"));
    QVERIFY(!d.openPanel(first,0));
    const auto next=rows().at(0).toObject()["key"].toInt();
    QVERIFY(d.openPanel(next,4));
    a.address="192.168.10.9";
    d.setPeers({a,b,local});
    QVERIFY(!d.openPanel(next,0));
    QVERIFY(d.openPanel(0,1));
    designated=false;
    QVERIFY(!d.openPanel(0,1));
    QVERIFY(d.dashboardRows({},{}).isEmpty());
  }
  void dashboardExecutable() {
    const QString path=qEnvironmentVariable("LMC_TEST_DASHBOARD");
    if(path.isEmpty()) QSKIP("Local Windows bundle integration test");
    ManagementDialog d(nullptr,[]{return QStringList{"192.168.10.212"};});
    d.attachDashboard();
    QList<User> peers;
    for(int i=0;i<200;++i) {
      User u{};u.id=QString::number(i);u.name="한국어 PC";u.address="192.168.10."+QString::number(i+1);
      peers.append(u);
    }
    QProcess app;
    app.start(path,QStringList{"--linked"});
    QVERIFY(app.waitForStarted());
    DashboardLauncher launcher;
    QVERIFY(launcher.verify(quint32(app.processId())));
    QVERIFY(QFileInfo(launcher.executable())==QFileInfo(path));
    for(int n:{200,199,200,0}) {
      d.setPeers(peers.mid(0,n));
      app.write(d.dashboardRows({},{}));
      QTRY_VERIFY_WITH_TIMEOUT(app.canReadLine(),10000);
      QCOMPARE(app.readLine().trimmed(),QByteArray("ready ")+QByteArray::number(n));
    }
    app.closeWriteChannel();
    QVERIFY(app.waitForFinished(5000));
    QCOMPARE(app.exitCode(),0);
  }
  void liveDiagnosticsRequireUnchangedPidAndMessageAck() {
    QJsonObject report{{"pid",12},{"pidAfter",13},{"sameSession",true}};
    const QJsonObject probe{{"observer",true},{"detected",true},{"restarted",true},{"eligible",true}};
    QJsonObject data{{"ok",true},{"op","stability"},{"probe",probe},{"report",report},{"transport","verified"},{"rttMs",1}};
    bool error=false;
    auto cells=StabilityReport::liveCells(data,error);
    QVERIFY(error);
    QVERIFY(cells.at(6).contains("변경"));
    report["pidAfter"]=12;
    data["report"]=report;
    data["rttMs"]=-1;
    cells=StabilityReport::liveCells(data,error);
    QVERIFY(error);
    QCOMPARE(cells.at(7),QString("시간 초과"));
    data["rttMs"]=0;
    cells=StabilityReport::liveCells(data,error);
    QVERIFY(!error);
    QCOMPARE(cells.at(8),QString("0"));
  }
  void liveBatchSeparatesTransportObserverAndRecovery() {
    ManagementDialog dialog(nullptr,[]{return QStringList{"192.168.10.212"};});
    auto* live=dialog.findChild<QPushButton*>("runLiveStability");
    auto* run=dialog.findChild<QPushButton*>("runStability");
    auto* table=dialog.findChild<QTableWidget*>("stabilityTable");
    auto* errors=dialog.findChild<QCheckBox*>("stabilityErrors");
    QVERIFY(live && run && table && errors);
    User a; a.id="a"; a.name="First"; a.address="192.168.10.2";
    User b=a;b.id="b";b.address="192.168.10.212";
    User c=a;c.id="c";c.address="192.168.10.4";
    dialog.setPeers({a,b,c});
    QSignalSpy requests(&dialog,&ManagementDialog::operationRequested);
    live->click();
    QCOMPARE(requests.size(),3);
    QVERIFY(!run->isEnabled());
    for(const auto& request:requests) QVERIFY(request.at(2).toJsonObject().value("probe").toBool());
    const QJsonObject report{{"start","2026-01-01T01:00:00.000Z"},{"load","정상"},{"save","완료"},
        {"abnormal",0},{"restarted",0},{"requested",0},{"failed",0},{"partial",false},
        {"storageError",false},{"primaryOk",true},{"backupOk",true},{"same",true}};
    QJsonObject probe{{"observer",true},{"detected",true},{"restarted",true},{"eligible",true}};
    auto measured=report;
    measured["pid"]=123; measured["pidAfter"]=123; measured["sameSession"]=true;
    measured["resources"]=QJsonObject{{"enough",true}};
    measured["dump"]=QJsonObject{{"enabled",true},{"count",0}};
    QJsonObject reply{{"ok",true},{"op","stability"},{"transport","verified"},{"report",measured},{"probe",probe},{"rttMs",14}};
    dialog.result("a",requests.at(0).at(1).toULongLong(),reply);
    probe["eligible"]=false;
    reply["probe"]=probe;
    reply["transport"]="local";
    dialog.result("b",requests.at(1).at(1).toULongLong(),reply);
    dialog.status("c",requests.at(2).at(1).toULongLong(),"응답 시간 초과");
    QTRY_VERIFY(run->isEnabled());
    QCOMPARE(table->columnCount(),int(StabilityReport::liveHeaders().size()));
    QCOMPARE(table->item(0,2)->text(),QString("정상"));
    QCOMPARE(table->item(0,23)->text(),QString("123 → 123 · 유지"));
    QCOMPARE(table->item(0,24)->text(),QString("수신 확인"));
    QCOMPARE(table->item(0,25)->text(),QString("14"));
    QCOMPARE(table->item(2,2)->text(),QString("미확인"));
    QCOMPARE(table->item(0,17)->text(),QString("인증 왕복 성공"));
    QCOMPARE(table->item(0,19)->text(),QString("통과"));
    QCOMPARE(table->item(0,20)->text(),QString("통과"));
    QCOMPARE(table->item(1,17)->text(),QString("로컬 · 통신 제외"));
    QCOMPARE(table->item(1,21)->text(),QString("제한"));
    QCOMPARE(table->item(1,2)->text(),QString("비정상"));
    QCOMPARE(table->item(1,13)->text(),QString("자동 복구 조건 미충족"));
    QCOMPARE(table->item(2,17)->text(),QString("미확인"));
    QCOMPARE(table->item(2,20)->text(),QString("미확인"));
    errors->setChecked(true);
    QVERIFY(table->isRowHidden(0) && !table->isRowHidden(1) && !table->isRowHidden(2));
    run->click();
    QCOMPARE(table->columnCount(),int(StabilityReport::headers().size()));
    QVERIFY(!requests.last().at(2).toJsonObject().contains("probe"));
  }
  void independentStabilitySimulations() {
    for(int i=0;i<StabilitySimulation::names().size();++i) {
      QString detail;
      const bool passed=StabilitySimulation::run(i,detail);
      QVERIFY2(passed,qPrintable(StabilitySimulation::names().at(i)+" "+detail));
    }
  }
  void stabilityBatchExcludesOfflineAndSeparatesFailuresAndStaleResults() {
    ManagementDialog dialog(nullptr,[]{return QStringList{"192.168.10.212"};});
    auto* run=dialog.findChild<QPushButton*>("runStability");
    auto* table=dialog.findChild<QTableWidget*>("stabilityTable");
    auto* errors=dialog.findChild<QCheckBox*>("stabilityErrors");
    auto* cancel=dialog.findChild<QPushButton*>("stopStability");
    QVERIFY(run && table && errors && cancel);
    QVERIFY(ManagementAccess::readOperation("stability"));
    User a;a.id="a";a.name="one";a.address="192.168.1.1";
    User b=a;b.id="b";b.address="192.168.1.2";
    User c=a;c.id="c";c.address="192.168.1.3";
    dialog.setPeers({a,b,c});
    dialog.setPeers({a,b});
    QSignalSpy spy(&dialog,&ManagementDialog::operationRequested);
    run->click();
    QCOMPARE(spy.size(),2);
    QCOMPARE(table->rowCount(),2);
    const auto old=spy.at(0).at(1).toULongLong();
    cancel->click();
    QVERIFY(!dialog.pending("a",old));
    run->click();
    dialog.status("a",old,"stale");
    QCOMPARE(table->item(0,2)->text(),QString("점검 중"));
    dialog.status("b",spy.at(3).at(1).toULongLong(),"인증 실패");
    QJsonObject report{{"start","2026-01-01T01:00:00.000Z"},{"load","정상"},{"save","완료"},
        {"abnormal",0},{"restarted",0},{"requested",0},{"failed",0},{"partial",false},
        {"storageError",false},{"primaryOk",true},{"backupOk",true},{"same",true}};
    dialog.result("a",spy.at(2).at(1).toULongLong(),{{"ok",true},{"op","stability"},{"report",report}});
    QTRY_VERIFY(run->isEnabled());
    QCOMPARE(table->item(0,2)->text(),QString("정상"));
    QCOMPARE(table->item(1,2)->text(),QString("미확인"));
    QCOMPARE(table->item(1,13)->text(),QString("인증 실패"));
    QCOMPARE(table->item(0,13)->text(),QString("점검 완료"));
    errors->setChecked(true);
    QVERIFY(table->isRowHidden(0) && !table->isRowHidden(1));
    auto* period=dialog.findChild<QComboBox*>("stabilityPeriod");
    QVERIFY(period);
    period->setCurrentIndex(1);
    QCOMPARE(table->item(0,2)->text(),QString("미확인"));
    period->setCurrentIndex(0);
    QCOMPARE(table->item(0,2)->text(),QString("정상"));
    QCOMPARE(spy.size(),4);
    bool error=false;
    run->click();
    QCOMPARE(spy.size(),6);
    auto older=report;
    older["abnormal"]=2;
    report["lastExit"]="2025-12-31T01:00:00.000Z";
    report["periods"]=QJsonObject{{"1",report},{"7",older},{"30",older},{"0",older}};
    dialog.result("a",spy.at(4).at(1).toULongLong(),{{"ok",true},{"op","stability"},{"report",report}});
    dialog.status("b",spy.at(5).at(1).toULongLong(),"인증 실패");
    QTRY_VERIFY(run->isEnabled());
    QVERIFY(table->isRowHidden(0));
    for(int i=1;i<=3;++i) {
      period->setCurrentIndex(i);
      QVERIFY(!table->isRowHidden(0));
      QCOMPARE(table->item(0,3)->text(),QString("2"));
      QCOMPARE(table->item(0,2)->text(),QString("비정상"));
      QVERIFY(table->item(0,13)->text().contains("비정상 종료"));
      QCOMPARE(table->item(0,14)->text(),StabilityReport::displayTime(report.value("lastExit")));
      QCOMPARE(table->item(0,16)->text(),period->currentText());
    }
    QCOMPARE(spy.size(),6);
    report["same"]=false;
    QCOMPARE(StabilityReport::cells({{"ok",true},{"op","stability"},{"report",report}},error).first(),QString("오류"));
    QVERIFY(error);
    QCOMPARE(StabilityReport::csvLine({"=1","a,b","c\"d"}),QByteArray("\"'=1\",\"a,b\",\"c\"\"d\"\r\n"));
  }
  void controlColumnUnifiesLegacyTypesWithoutChangingPolicies() {
    AgentManagerDialog agents("peer","Fixture",nullptr,[]{return QStringList{"192.168.10.212"};});QSignalSpy operations(&agents,&AgentManagerDialog::operationRequested);
    QJsonArray entries;for(const auto& category:QStringList{"autonomous","coding","system-control","custom"})entries.append(QJsonObject{{"key",category},{"name",category},{"priority",category},{"custom",category=="custom"},{"processControl",true},{"allowed",true}});
    agents.setResult({{"ok",true},{"state",QJsonObject{{"revision","fixture"},{"agents",entries},{"enforcementEnabled",false}}}});auto* table=agents.findChild<QTableWidget*>("agentManagerTable");
    const QStringList labels{"2. 단독 차단 (자율 작업)","2. 단독 차단 (코딩)","2. 단독 차단 (시스템 조작)","2. 단독 차단 (사용자 추가)"};
    for(int row=0;row<labels.size();++row){QCOMPARE(table->item(row,3)->text(),labels[row]);QCOMPARE(table->item(row,2)->text(),QString("허용"));}QCOMPARE(operations.size(),0);
  }
  void referenceScanIsSeparatedInDetailsReportsAndNotifications_data() {
    QTest::addColumn<bool>("mixed");QTest::newRow("reference-only") << false;QTest::newRow("mixed") << true;
  }
  void referenceScanIsSeparatedInDetailsReportsAndNotifications() {
    QFETCH(bool,mixed);lmcSettings settings;settings.remove("Management/AgentDailyReports");settings.sync();
    ManagementDialog dialog(nullptr,[]{return QStringList{"192.168.10.212"};});User peer;peer.id="reference-fixture";peer.name="Fixture";peer.address="192.168.1.2";dialog.setPeers({peer});dialog.findChild<QTableWidget*>("managementPeers")->selectRow(0);
    QSignalSpy queries(&dialog,&ManagementDialog::operationRequested),notifications(&dialog,&ManagementDialog::manualScanNotification);
    dialog.agentsView()->findChild<QPushButton*>("agentScanNow")->click();QCOMPARE(queries.size(),1);
    QJsonArray matches{QJsonObject{{"key","reference"},{"name","Shared runtime"},{"executable","python.exe"},{"count",2},{"detection","reference"}}};
    if(mixed)matches.append(QJsonObject{{"key","dedicated"},{"name","Dedicated"},{"executable","fixture.exe"},{"count",1},{"detection","dedicated"}});
    const auto result=AgentDailyMonitor::inspectNow({},[matches](const QList<AiAgentSpec>&){return QJsonObject{{"ok",true},{"matches",matches}};});
    dialog.result(peer.id,queries.first()[1].toULongLong(),result);QCOMPARE(notifications.size(),1);QCOMPARE(notifications.first()[1].toBool(),mixed);
    const auto text=dialog.agentsView()->findChild<QPlainTextEdit*>("agentScanDetails")->toPlainText();QVERIFY(text.contains("참고용 감지 · 자동 차단 제외"));QVERIFY(text.contains("AI 사용 확정"));
    auto* table=dialog.findChild<QTableWidget*>("agentDailyReports");QCOMPARE(table->rowCount(),1);QVERIFY(table->item(0,3)->text().contains("참고용 감지"));
    if(mixed){QVERIFY(text.contains("전용 실행 파일 감지"));QVERIFY(table->item(0,3)->text().contains("전용 실행 파일 감지"));}
    settings.remove("Management/AgentDailyReports");settings.sync();
  }
  void settingsPolicyBatchUsesVisibleRowsAndStableKeys_data() {
    QTest::addColumn<bool>("allowed");
    QTest::newRow("allow") << true;
    QTest::newRow("block") << false;
  }
  void settingsPolicyBatchUsesVisibleRowsAndStableKeys() {
    QFETCH(bool,allowed);
    AgentManagerDialog agents("peer","Fixture",nullptr,[]{return QStringList{"192.168.10.212"};});
    QSignalSpy requests(&agents,&AgentManagerDialog::operationRequested);
    const auto agent=[](const QString& key,bool control){return QJsonObject{{"key",key},{"name",key},{"executables",key+".exe"},{"processControl",control},{"custom",true},{"allowed",true}};};
    QJsonArray registered{agent("one",true),agent("two",true),agent("reference",false),agent("hidden",true)};
    const auto response=[&](const QString& revision){return QJsonObject{{"ok",true},{"state",QJsonObject{{"revision",revision},{"enforcementEnabled",true},{"agents",registered}}}};};
    agents.setResult(response("r1"));auto* table=agents.findChild<QTableWidget*>("agentManagerTable");
    QCOMPARE(table->selectionMode(),QAbstractItemView::ExtendedSelection);
    table->setRowHidden(3,true);agents.findChild<QPushButton*>("agentManagerSelectAll")->click();
    QCOMPARE(table->selectionModel()->selectedRows().size(),3);
    QVERIFY(!agents.findChild<QPushButton*>("agentManagerEdit")->isEnabled());
    QVERIFY(!agents.findChild<QPushButton*>("agentManagerRemove")->isEnabled());
    auto* action=agents.findChild<QPushButton*>(allowed?"agentManagerAllow":"agentManagerBlock");QVERIFY(action->isEnabled());action->click();
    auto* preview=agents.findChild<QDialog*>("agentBatchPreview");QVERIFY(preview);QCOMPARE(requests.size(),0);
    const auto details=preview->findChild<QPlainTextEdit*>("agentBatchPreviewDetails")->toPlainText();
    QVERIFY(details.contains("one.exe"));QVERIFY(details.contains("two.exe"));QVERIFY(!details.contains("reference.exe"));QVERIFY(!details.contains("hidden.exe"));
    preview->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Apply)->click();
    QCOMPARE(requests.size(),1);auto command=requests.last()[0].toJsonObject();QCOMPARE(command.value("key").toString(),QString("one"));QCOMPARE(command.value("allowed").toBool(),allowed);QCOMPARE(command.value("revision").toString(),QString("r1"));
    registered=QJsonArray{agent("two",true),agent("one",true),agent("reference",false),agent("hidden",true)};
    agents.setResult(response("r2"));QTRY_COMPARE(requests.size(),2);command=requests.last()[0].toJsonObject();
    QCOMPARE(command.value("key").toString(),QString("two"));QCOMPARE(command.value("allowed").toBool(),allowed);QCOMPARE(command.value("revision").toString(),QString("r2"));
    agents.setResult(response("r3"));QTRY_VERIFY(agents.findChild<QLabel*>("agentManagerStatus")->text().contains("완료"));QCOMPARE(requests.size(),2);
    agents.findChild<QPushButton*>("agentManagerClearSelection")->click();QVERIFY(table->selectedItems().isEmpty());QVERIFY(!action->isEnabled());
    table->selectRow(2);QVERIFY(!agents.findChild<QPushButton*>("agentManagerBlock")->isEnabled());QVERIFY(!agents.findChild<QPushButton*>("agentManagerAllow")->isEnabled());
  }
  void settingsPolicyBatchHonoursSearchAndOnlyEditsOneSelectedCustomItem() {
    AgentManagerDialog agents("peer","Fixture",nullptr,[]{return QStringList{"192.168.10.212"};});
    const QJsonArray registered{QJsonObject{{"key","a"},{"name","Visible"},{"custom",true},{"processControl",true}},QJsonObject{{"key","b"},{"name","Other"},{"custom",true},{"processControl",true}}};
    const auto response=[&](const QString& revision){return QJsonObject{{"ok",true},{"state",QJsonObject{{"revision",revision},{"enforcementEnabled",false},{"agents",registered}}}};};
    agents.setResult(response("r1"));auto* table=agents.findChild<QTableWidget*>("agentManagerTable");table->selectAll();
    agents.findChild<QLineEdit*>("agentCatalogSearch")->setText("Visible");
    QVERIFY(agents.findChild<QPushButton*>("agentManagerEdit")->isEnabled());
    agents.findChild<QPushButton*>("agentManagerEdit")->click();auto* editor=agents.findChild<QDialog*>("agentEntryEditor");QVERIFY(editor);QCOMPARE(editor->findChild<QLineEdit*>("agentEntryName")->text(),QString("Visible"));editor->reject();
    agents.setResult(response("r2"));QVERIFY(table->isRowHidden(1));QVERIFY(table->selectionModel()->isRowSelected(0,QModelIndex()));QVERIFY(!table->selectionModel()->isRowSelected(1,QModelIndex()));
  }
  void init() { std::fprintf(stderr,"Management test: %s\n",QTest::currentTestFunction());std::fflush(stderr); }
  void catalogTableUsesMultipleRowsAndExcludesHiddenSelections() {
    ManagementDialog dialog(nullptr,[]{return QStringList{"192.168.10.212"};});
    User peer;peer.id="peer";peer.name="Fixture";peer.address="192.168.10.25";dialog.setPeers({peer});dialog.findChild<QTableWidget*>("managementPeers")->selectRow(0);
    auto* table=dialog.findChild<QTableWidget*>("agentCatalogReference");QCOMPARE(table->selectionMode(),QAbstractItemView::ExtendedSelection);
    table->item(0,0)->setData(Qt::UserRole,QJsonObject{{"executables",QJsonArray{"new-a.exe"}}});
    table->item(1,0)->setData(Qt::UserRole,QJsonObject{{"executables",QJsonArray{"new-b.exe"}}});
    table->selectionModel()->select(table->model()->index(0,0),QItemSelectionModel::Select|QItemSelectionModel::Rows);
    table->selectionModel()->select(table->model()->index(1,0),QItemSelectionModel::Select|QItemSelectionModel::Rows);
    QCOMPARE(table->selectionModel()->selectedRows().size(),2);
    dialog.findChild<QPushButton*>("agentReferenceClearSelection")->click();QVERIFY(table->selectedItems().isEmpty());
    for(int row=1;row<table->rowCount();++row)table->setRowHidden(row,true);
    dialog.findChild<QPushButton*>("agentReferenceSelectAll")->click();QCOMPARE(table->selectionModel()->selectedRows().size(),1);
    dialog.findChild<QPushButton*>("agentCatalogBatchBlock")->click();
    dialog.agentsView()->setResult({{"ok",true},{"state",QJsonObject{{"revision","r1"},{"enforcementEnabled",false},{"agents",QJsonArray()}}}});
    auto* preview=dialog.agentsView()->findChild<QDialog*>("agentBatchPreview");QVERIFY(preview);QVERIFY(preview->findChild<QPlainTextEdit*>("agentBatchPreviewDetails")->toPlainText().contains("new-a.exe"));QVERIFY(!preview->findChild<QPlainTextEdit*>("agentBatchPreviewDetails")->toPlainText().contains("new-b.exe"));
    preview->reject();
  }
  void catalogBatchCancelAndChangedRevisionDoNotApply() {
    AgentManagerDialog agents("peer","Fixture",nullptr,[]{return QStringList{"192.168.10.212"};});QSignalSpy requests(&agents,&AgentManagerDialog::operationRequested);
    const auto response=[](const QString& revision){return QJsonObject{{"ok",true},{"state",QJsonObject{{"revision",revision},{"enforcementEnabled",false},{"agents",QJsonArray()}}}};};
    const QJsonArray entries{QJsonObject{{"executables",QJsonArray{"new-fixture.exe"}}}};
    agents.setResult(response("r1"));agents.importCatalogEntries(entries,true);
    auto* preview=agents.findChild<QDialog*>("agentBatchPreview");QVERIFY(preview);preview->reject();QCOMPARE(requests.size(),0);
    QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);
    agents.importCatalogEntries(entries,true);preview=agents.findChild<QDialog*>("agentBatchPreview");QVERIFY(preview);
    agents.setResult(response("r2"));preview->accept();QCOMPARE(requests.size(),0);
  }
  void catalogBatchAddOnlyPreservesPoliciesAndStopsOnDisconnect() {
    AgentManagerDialog agents("peer","Fixture",nullptr,[]{return QStringList{"192.168.10.212"};});QSignalSpy requests(&agents,&AgentManagerDialog::operationRequested);
    const QJsonObject state{{"revision","r1"},{"enforcementEnabled",false},{"agents",QJsonArray{QJsonObject{{"key","existing"},{"matchExecutables",QJsonArray{"existing.exe"}},{"processControl",true},{"allowed",false}}}}};
    agents.setResult({{"ok",true},{"state",state}});
    agents.importCatalogEntries(QJsonArray{QJsonObject{{"executables",QJsonArray{"existing.exe","new-a.exe","new-b.exe"}}}},false);
    agents.findChild<QDialog*>("agentBatchPreview")->accept();QCOMPARE(requests.size(),1);
    QCOMPARE(requests.first()[0].toJsonObject().value("op").toString(),QString("save"));
    agents.setResult({{"ok",true},{"state",state}});agents.setStatus("disconnected");QCoreApplication::processEvents();QCOMPARE(requests.size(),1);
  }
  void catalogBatchDeduplicatesAndUsesEachReturnedRevision() {
    AgentManagerDialog agents("peer","Fixture",nullptr,[]{return QStringList{"192.168.10.212"};});
    QSignalSpy requests(&agents,&AgentManagerDialog::operationRequested);
    QJsonArray registered{QJsonObject{{"key","existing"},{"name","Existing"},{"matchExecutables",QJsonArray{"fixture.exe"}},{"processControl",true},{"allowed",true}}};
    const auto response=[&](const QString& revision,bool ok=true){return QJsonObject{{"ok",ok},{"message","fixture result"},{"state",QJsonObject{{"revision",revision},{"enforcementEnabled",false},{"agents",registered}}}};};
    agents.setResult(response("r1"));
    const QJsonArray selection{QJsonObject{{"executables",QJsonArray{"fixture.exe","new-fixture.exe"}}},QJsonObject{{"executables",QJsonArray{"FIXTURE.EXE"}}},QJsonObject{{"executables",QJsonArray{"python.exe"}}},QJsonObject{{"domain",true}}};
    agents.importCatalogEntries(selection,true);
    auto* preview=agents.findChild<QDialog*>("agentBatchPreview");QVERIFY(preview);QCOMPARE(requests.size(),0);
    QVERIFY(!preview->findChild<QPlainTextEdit*>("agentBatchPreviewDetails")->toPlainText().contains("python.exe"));preview->accept();
    QCOMPARE(requests.size(),1);auto command=requests.last()[0].toJsonObject();QCOMPARE(command.value("key").toString(),QString("existing"));QCOMPARE(command.value("revision").toString(),QString("r1"));
    agents.setResult(response("r2"));QTRY_COMPARE(requests.size(),2);command=requests.last()[0].toJsonObject();QCOMPARE(command.value("op").toString(),QString("save"));QCOMPARE(command.value("revision").toString(),QString("r2"));
    registered.append(QJsonObject{{"key","new"},{"name","New"},{"matchExecutables",QJsonArray{"new-fixture.exe"}},{"processControl",true},{"allowed",true}});
    agents.setResult(response("r3"));QTRY_COMPARE(requests.size(),3);command=requests.last()[0].toJsonObject();QCOMPARE(command.value("key").toString(),QString("new"));QCOMPARE(command.value("allowed").toBool(true),false);QCOMPARE(command.value("revision").toString(),QString("r3"));
    agents.setResult(response("r4"));QCOMPARE(requests.size(),3);QTRY_VERIFY(agents.findChild<QLabel*>("agentManagerStatus")->text().contains("완료"));
  }
  void catalogBatchFailureStopsRemainingOperations() {
    AgentManagerDialog agents("peer","Fixture",nullptr,[]{return QStringList{"192.168.10.212"};});QSignalSpy requests(&agents,&AgentManagerDialog::operationRequested);
    agents.importCatalogEntries(QJsonArray{QJsonObject{{"executables",QJsonArray{"new-a.exe","new-b.exe"}}}},true);
    QCOMPARE(requests.size(),1);QVERIFY(requests.first()[0].toJsonObject().isEmpty());
    const QJsonObject state{{"revision","r1"},{"enforcementEnabled",false},{"agents",QJsonArray()}};
    agents.setResult({{"ok",true},{"state",state}});auto* preview=agents.findChild<QDialog*>("agentBatchPreview");QVERIFY(preview);preview->accept();QCOMPARE(requests.size(),2);
    agents.setResult({{"ok",false},{"message","save failed"},{"state",state}});QCOMPARE(requests.size(),2);QVERIFY(agents.findChild<QLabel*>("agentManagerStatus")->text().contains("save failed"));
  }
  void catalogRetainsSourceRowsAndDoesNotInterpretPathsOrCommands() {
    const auto entries=AgentCatalog::entries();QCOMPARE(entries.size(),255);
    int domains=0;bool foundDesktop=false;
    for(const auto& value:entries){const auto row=value.toObject();QVERIFY(!row.value("details").toString().isEmpty());
      if(row.value("domain").toBool()){++domains;QVERIFY(row.value("executables").toArray().isEmpty());}
      if(row.value("name").toString().contains("Dots") && row.value("executables").toArray().contains("ChatGPT.exe"))foundDesktop=true;
    }
    QCOMPARE(domains,63);QVERIFY(foundDesktop);
    QCOMPARE(AgentCatalog::executableNames("ChatGPT.exe, LM Studio.exe; chatgpt.EXE"),QStringList({"ChatGPT.exe","LM Studio.exe"}));
    QVERIFY(AgentCatalog::executableNames("C:\\tools\\agent.exe; agent.exe --run; https://example/agent.exe; *.exe").isEmpty());
    AiAgentSpec spec;spec.name="Fixture";spec.matchExecutables=QStringList{"Dedicated Agent.exe"};
    QVERIFY(AiAgentBlocker::validateCustomAgent(spec,nullptr));
    for(const auto& blocked:QStringList{"python.exe","Code - Insiders.exe","cmd.exe","npx.exe"}){spec.matchExecutables=QStringList{blocked};QVERIFY(!AiAgentBlocker::validateCustomAgent(spec,nullptr));}
  }
  void catalogSelectsExistingSettingWithoutDuplicateOrPolicyChange() {
    AgentManagerDialog agents("fixture-peer","Fixture",nullptr,[]{return QStringList{"192.168.10.212"};});
    QSignalSpy requests(&agents,&AgentManagerDialog::operationRequested);
    agents.setResult({{"ok",true},{"state",QJsonObject{{"revision","rev"},{"enforcementEnabled",false},{"agents",QJsonArray{QJsonObject{{"key","existing"},{"name","Existing"},{"executables","fixture.exe"},{"matchExecutables",QJsonArray{"fixture.exe"}},{"allowed",false},{"processControl",true}}}}}}});
    agents.importCatalogEntry({{"name","Reference service"},{"executables",QJsonArray{"FIXTURE.EXE"}}});
    QCOMPARE(requests.size(),0);QCOMPARE(agents.findChild<QTableWidget*>("agentManagerTable")->currentRow(),0);
    QVERIFY(!agents.findChild<QDialog*>("agentEntryEditor"));
    QCOMPARE(agents.findChild<QTableWidget*>("agentManagerTable")->item(0,2)->text(),QString("차단 지정 · 중지됨"));
  }
  void catalogLoadsSettingsFirstAndPreservesEditorRevision() {
    AgentManagerDialog agents("fixture-peer","Fixture",nullptr,[]{return QStringList{"192.168.10.212"};});
    QSignalSpy requests(&agents,&AgentManagerDialog::operationRequested);
    agents.importCatalogEntry({{"name","Fixture service"},{"executables",QJsonArray{"new-fixture.exe"}},{"note","Source note"}});
    QCOMPARE(requests.size(),1);QVERIFY(requests.first()[0].toJsonObject().isEmpty());
    agents.setResult({{"ok",true},{"state",QJsonObject{{"revision","revision-before"},{"enforcementEnabled",false},{"agents",QJsonArray()}}}});
    QTRY_VERIFY(agents.findChild<QDialog*>("agentEntryEditor"));auto* editor=agents.findChild<QDialog*>("agentEntryEditor");
    QCOMPARE(editor->findChild<QLineEdit*>("agentEntryName")->text(),QString("Fixture service"));
    QCOMPARE(editor->findChild<QLineEdit*>("agentEntryExecutables")->text(),QString("new-fixture.exe"));
    agents.setResult({{"ok",true},{"state",QJsonObject{{"revision","revision-after"},{"enforcementEnabled",false},{"agents",QJsonArray()}}}});
    editor->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Save)->click();
    QCOMPARE(requests.size(),2);const auto command=requests.last()[0].toJsonObject();
    QCOMPARE(command.value("op").toString(),QString("save"));QCOMPARE(command.value("revision").toString(),QString("revision-before"));
    QCOMPARE(command.value("executables").toArray(),QJsonArray{"new-fixture.exe"});QVERIFY(!command.contains("allowed"));
  }
  void catalogAndSettingsNavigateBothWaysAndDomainCannotBeImported() {
    ManagementDialog dialog(nullptr,[]{return QStringList{"192.168.10.212"};});
    User peer;peer.id="catalog-peer";peer.name="Catalog";peer.address="192.168.10.25";
    dialog.setPeers({peer});dialog.findChild<QTableWidget*>("managementPeers")->selectRow(0);
    auto* table=dialog.findChild<QTableWidget*>("agentCatalogReference");auto* importButton=dialog.findChild<QPushButton*>("agentCatalogImport");
    QCOMPARE(table->rowCount(),255);QVERIFY(!importButton->isEnabled());
    table->selectRow(0);QVERIFY(importButton->isEnabled());
    QSignalSpy queries(&dialog,&ManagementDialog::agentOperationRequested);importButton->click();QCOMPARE(queries.size(),1);
    for(int row=0;row<table->rowCount();++row)if(table->item(row,0)->data(Qt::UserRole).toJsonObject().value("domain").toBool()){table->selectRow(row);break;}
    QVERIFY(!importButton->isEnabled());importButton->click();QCOMPARE(queries.size(),1);
    dialog.agentsView()->findChild<QPushButton*>("agentCatalogOpen")->click();
    auto* tabs=dialog.findChild<QTabWidget*>();QCOMPARE(tabs->tabText(tabs->currentIndex()),QString("AI 차단 기준표 v6"));
  }
  void closingAgentViewAlsoClosesPendingCatalogEditor() {
    auto* agents=new AgentManagerDialog("fixture-peer","Fixture",nullptr,[]{return QStringList{"192.168.10.212"};});
    agents->setResult({{"ok",true},{"state",QJsonObject{{"revision","rev"},{"enforcementEnabled",false},{"agents",QJsonArray()}}}});
    agents->importCatalogEntry({{"name","Fixture"},{"executables",QJsonArray{"new-fixture.exe"}}});
    QPointer<QDialog> editor=agents->findChild<QDialog*>("agentEntryEditor");QVERIFY(editor);
    delete agents;QVERIFY(editor.isNull());
  }
  void initTestCase() {
#ifdef Q_OS_WIN
    SetUnhandledExceptionFilter([](EXCEPTION_POINTERS* fault) -> LONG { HMODULE module=nullptr;char path[MAX_PATH]={};const auto address=fault->ExceptionRecord->ExceptionAddress;GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,reinterpret_cast<LPCSTR>(address),&module);if(module)GetModuleFileNameA(module,path,MAX_PATH);std::fprintf(stderr,"Management test fault 0x%lx module=%s offset=0x%llx\n",fault->ExceptionRecord->ExceptionCode,path,static_cast<unsigned long long>(reinterpret_cast<quintptr>(address)-reinterpret_cast<quintptr>(module)));std::fflush(stderr);return EXCEPTION_EXECUTE_HANDLER; });
#endif
    QVERIFY(settings.isValid());
    QStandardPaths::setTestModeEnabled(true);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    lmcSettings local;
    local.remove("Management");
    local.remove("Security/AdminSalt");
    local.remove("Security/AdminVerifier");
    local.sync();
  }
  void passwordQueriesNeedNoEnrolledController() {
    lmcSettings local; local.remove("Management/Controllers"); local.sync();
    QVERIFY(AdminAuth::setPassword("management-test-password-2026"));
    QVERIFY(ManagementAccess::controllers().isEmpty());
    AdminAuth auth;
    const auto challenge=auth.challenge("admin212","target","management-read");
    QCOMPARE(challenge.value("authorization").toString(),QString("password-source212-v1"));
    const auto nonce=challenge.value("nonce").toString();
    const auto key=AdminAuth::derive("management-test-password-2026",QByteArray::fromHex(challenge.value("salt").toString().toLatin1()));
    QVERIFY(auth.authorize("admin212","target","management-read",nonce,AdminAuth::proof(key,AdminAuth::context("admin212","target","management-read",nonce))));
    QVERIFY(ManagementAccess::controllers().isEmpty());
    local.remove("Security/AdminSalt");local.remove("Security/AdminVerifier");local.sync();
  }
  void discoveryReportsRenderAndKeepSelectionAcrossRosterRefresh() {
    const QJsonObject report{{"protocol",1},{"ok",true},{"id",QUuid::createUuid().toString(QUuid::WithoutBraces)},
      {"deviceId",QUuid::createUuid().toString(QUuid::WithoutBraces)},{"day","2026-12-14"},{"time","2026-12-14T00:00:00.000Z"},
      {"matches",QJsonArray{QJsonObject{{"key","fixture"},{"name","Test Agent"},{"executable","test-agent.exe"},{"count",1}}}}};
    QCOMPARE(AgentDailyMonitor::receive("daily-fixture-peer","Fixture PC","192.168.1.2",report),1);
    ManagementDialog dialog(nullptr,[]{return QStringList{"192.168.10.212"};});
    auto* rows=dialog.findChild<QTableWidget*>("agentDailyReports");QVERIFY(rows);QCOMPARE(rows->rowCount(),1);
    QCOMPARE(rows->item(0,1)->text(),QString("Fixture PC"));QVERIFY(rows->item(0,3)->text().contains("test-agent.exe"));
    rows->selectRow(0);dialog.refreshDailyReports();QCOMPARE(rows->currentRow(),0);
    lmcSettings s;s.remove("Management/AgentDailyReports");s.sync();
  }
  void immediateScanReportsZeroAndRejectsStaleReplies() {
    lmcSettings settings;settings.remove("Management/AgentDailyReports");settings.sync();
    ManagementDialog dialog(nullptr,[]{return QStringList{"192.168.10.212"};});
    User first;first.id="manual-one";first.name="One";first.address="192.168.1.2";
    User second=first;second.id="manual-two";second.name="Two";second.address="192.168.1.3";
    dialog.setPeers({first,second});auto* peers=dialog.findChild<QTableWidget*>("managementPeers");peers->selectRow(0);
    QSignalSpy queries(&dialog,&ManagementDialog::operationRequested),notifications(&dialog,&ManagementDialog::manualScanNotification);
    auto* scan=dialog.agentsView()->findChild<QPushButton*>("agentScanNow");QVERIFY(scan && scan->isEnabled());
    scan->click();QCOMPARE(queries.size(),1);QVERIFY(!scan->isEnabled());
    QCOMPARE(queries.first()[2].toJsonObject().value("op").toString(),QString("agent-scan"));QVERIFY(ManagementAccess::readOperation("agent-scan"));
    auto result=AgentDailyMonitor::inspectNow({},[](const QList<AiAgentSpec>&){return QJsonObject{{"ok",true},{"matches",QJsonArray()}};});
    result["state"]=QJsonObject{{"agents",QJsonArray{QJsonObject{{"name","Test"},{"executables","test.exe"},{"allowed",true},{"key","fixture"},{"custom",false}}}}, {"enforcementEnabled",true},{"revision","fixture"}};
    dialog.result(first.id,queries.first()[1].toULongLong(),result);
    QCOMPARE(notifications.size(),1);QVERIFY(!notifications.first()[1].toBool());
    QVERIFY(dialog.agentsView()->findChild<QPlainTextEdit*>("agentScanDetails")->toPlainText().contains("발견 없음"));
    QVERIFY(dialog.agentsView()->findChild<QLabel*>("agentEnforcementStatus")->text().contains("차단 대상 없음"));
    QVERIFY(!dialog.agentsView()->findChild<QPushButton*>("agentEnforcementEnable")->isEnabled());
    auto* reports=dialog.findChild<QTableWidget*>("agentDailyReports");QCOMPARE(reports->rowCount(),1);QVERIFY(reports->item(0,3)->text().contains("발견 없음"));
    scan->click();QCOMPARE(queries.size(),2);const auto generation=queries.last()[1].toULongLong();
    peers->selectRow(1);dialog.result(first.id,generation,result);QCOMPARE(notifications.size(),1);
    QVERIFY(dialog.agentsView()->findChild<QPlainTextEdit*>("agentScanDetails")->toPlainText().isEmpty());
    settings.remove("Management/AgentDailyReports");settings.sync();
  }
  void scanCancellationRestoresControlsAndDiscardsLateReply() {
    ManagementDialog dialog(nullptr,[]{return QStringList{"192.168.10.212"};});
    User peer;peer.id="cancel-peer";peer.name="Cancel";peer.address="192.168.10.25";
    dialog.setPeers({peer});dialog.findChild<QTableWidget*>("managementPeers")->selectRow(0);
    QSignalSpy queries(&dialog,&ManagementDialog::operationRequested),cancelled(&dialog,&ManagementDialog::cancelInspection),notifications(&dialog,&ManagementDialog::manualScanNotification);
    auto* scan=dialog.agentsView()->findChild<QPushButton*>("agentScanNow");auto* cancel=dialog.agentsView()->findChild<QPushButton*>("agentScanCancel");
    QVERIFY(scan->isEnabled());QVERIFY(!cancel->isEnabled());scan->click();QCOMPARE(queries.size(),1);QVERIFY(cancel->isEnabled());
    const auto generation=queries.first()[1].toULongLong();cancel->click();QCOMPARE(cancelled.size(),1);QVERIFY(scan->isEnabled());QVERIFY(!cancel->isEnabled());
    auto result=AgentDailyMonitor::inspectNow({},[](const QList<AiAgentSpec>&){return QJsonObject{{"ok",true},{"matches",QJsonArray()}};});
    dialog.result(peer.id,generation,result);QCOMPARE(notifications.size(),0);QVERIFY(dialog.agentsView()->findChild<QPlainTextEdit*>("agentScanDetails")->toPlainText().contains("취소"));
  }
  void remoteChecksMatchBothRunsAndClearOnDisconnect() {
    using namespace TerminationDiagnostics;
    start(false);
    ManagementDialog dialog(nullptr,[]{return QStringList{"192.168.10.212"};});
    User peer; peer.id=QUuid::createUuid().toString(); peer.name="Test"; peer.address="192.168.10.22";
    dialog.setPeers({peer});
    dialog.findChild<QTableWidget*>("managementPeers")->selectRow(0);
    auto* view=dialog.findChild<QTextBrowser*>("remoteCheckReport");
    QVERIFY(view);
    for(const auto& nonce : QStringList{"one","two"}) {
      remoteEvent(peer.id,nonce,"request");
      remoteEvent(peer.id,nonce,"declined");
    }
    QSignalSpy queries(&dialog,&ManagementDialog::operationRequested);
    for(auto* tabs : dialog.findChildren<QTabWidget*>())
      for(int i=0;i<tabs->count();++i)
        if(tabs->tabText(i)=="원격제어 점검") tabs->setCurrentIndex(i);
    QCOMPARE(queries.size(),1);
    QCOMPARE(queries.first()[2].toJsonObject().value("op").toString(),QString("remote-health"));
    auto respond = [&](const QJsonObject& report) {
      dialog.result(peer.id,queries.last()[1].toULongLong(),
                    {{"ok",true},{"op","remote-health"},{"report",report}});
    };
    respond(remoteReport(peer.id));
    QVERIFY(view->toPlainText().contains("양쪽 실행 유지"));
    auto refresh = [&] {
      for(auto* button : dialog.findChildren<QPushButton*>())
        if(button->text()=="양쪽 기록 새로고침") button->click();
    };
    refresh();
    respond(remoteReport("other"));
    QVERIFY(!view->toPlainText().contains("양쪽 실행 유지"));
    remoteEvent(peer.id,"three","request");
    remoteEvent(peer.id,"three","approved");
    remoteEvent(peer.id,"three","connected");
    remoteEvent(peer.id,"three","mouse-ok");
    remoteEvent(peer.id,"three","key-failed");
    refresh();
    respond(remoteReport(peer.id));
    QVERIFY(view->toPlainText().contains("마우스 클릭  처리 성공"));
    QVERIFY(view->toPlainText().contains("키보드  처리 실패"));
    QVERIFY(view->toPlainText().contains("일시정지 기록 없음"));
    remoteEvent(peer.id,"three","paused",1);
    refresh();
    respond(remoteReport(peer.id));
    QVERIFY(view->toPlainText().contains("일시정지 성공"));
    QVERIFY(view->toPlainText().contains("자동 재개 대기 중"));
    remoteEvent(peer.id,"three","displayed",1);
    refresh();
    auto host=remoteReport(peer.id);
    respond(host);
    QVERIFY(!view->toPlainText().contains("자동 재개 성공"));
    auto rows=host.value("rows").toArray();
    auto row=rows.first().toObject();
    auto check=row.value("desktopChecks").toArray().first().toObject();
    check["result"]="confirmed";
    auto showCheck = [&](const QString& id) {
      check["id"]=id;
      row["desktopChecks"]=QJsonArray{check};
      rows[0]=row;
      host["rows"]=rows;
      refresh();
      respond(host);
    };
    showCheck("2");
    QVERIFY(!view->toPlainText().contains("자동 재개 성공"));
    showCheck("1");
    QVERIFY(view->toPlainText().contains("자동 재개 성공"));
    check["inputBlocked"]=true;
    showCheck("1");
    QVERIFY(view->toPlainText().contains("이후 입력 거부로 보기 전용 전환"));
    remoteEvent(peer.id,"three","paused",2);
    remoteEvent(peer.id,"three","timeout",2);
    remoteEvent(peer.id,"three","paused",3);
    remoteEvent(peer.id,"three","interrupted",3);
    refresh();
    respond(remoteReport(peer.id));
    QVERIFY(view->toPlainText().contains("자동 재개 실패 · 3분 초과"));
    QVERIFY(view->toPlainText().contains("자동 재개 중단 · 연결 종료"));
    QVERIFY(!view->toPlainText().contains("양쪽 실행 유지"));
    refresh();
    dialog.setPeers({});
    respond(remoteReport(peer.id));
    QVERIFY(view->toPlainText().isEmpty());
    finish(0);
  }
  void rosterHistorySurvivesRestartWithoutStoringSensitiveContent() {
    const auto path=settings.filePath("peers.json");
    PeerHistory first;
    first.load(path);
    User peer; peer.id="stable"; peer.name="Computer"; peer.address="192.168.1.43";
    peer.note="private-note-sentinel";
    first.remember(peer);
    User outside=peer; outside.id="outside"; outside.address="10.0.0.7";
    first.remember(outside);
    QVERIFY(first.save());
    QFile file(path); QVERIFY(file.open(QIODevice::ReadOnly));
    QVERIFY(!file.readAll().contains("private-note-sentinel"));
    PeerHistory restored;
    restored.load(path);
    QCOMPARE(restored.rows().size(),1);
    ManagementDialog dialog(nullptr,[]{return QStringList{"192.168.10.212"};});
    dialog.restorePeers(restored);
    dialog.setPeers({});
    auto* table=dialog.findChild<QTableWidget*>("managementPeers");
    QCOMPARE(table->rowCount(),0);
    peer.address="192.168.1.44";
    dialog.setPeers({peer});
    QCOMPARE(table->rowCount(),1);
    QCOMPARE(table->item(0,1)->text(),peer.address);
    QVERIFY(!table->item(0,6)->text().isEmpty());
    QVERIFY(table->item(0,3)->text().contains("재발견"));
    table->selectRow(0);
    dialog.showDiagnostics(peer.id,{{"목록연결설정점검",QJsonObject{{"UDP포트점검",QJsonObject{
        {"오류 포트",50000},{"오류 구분","주소 사용 중"},{"복구 UTC","2026-12-24T02:00:00Z"}}}}}});
    QVERIFY(table->item(0,7)->toolTip().contains("UDP 50000"));
    QVERIFY(table->item(0,7)->toolTip().contains("복구 완료"));
    QVERIFY(table->item(0,7)->text().startsWith("미확인"));
    QVERIFY(table->item(0,8)->text().startsWith("미확인"));
    dialog.showDiagnostics(peer.id,{{"목록연결설정점검",QJsonObject{{"목록 자동 복구",QJsonObject{{"결과","자동 복구 성공 · 목록 일치"}}}}}});
    QVERIFY(table->item(0,8)->toolTip().contains("자동 복구 성공"));
    QVERIFY(table->item(0,8)->text().startsWith("미확인"));
    QJsonObject ports{{"UDP포트점검",QJsonObject{{"현재 상태","수신 중"}}},
                      {"TCP포트점검",QJsonObject{{"현재 상태","자동 재시도 중"},{"오류 구분","주소 사용 중"}}}};
    dialog.showDiagnostics(peer.id,{{"목록연결설정점검",ports}});
    QVERIFY(table->item(0,7)->text().startsWith("비정상 · TCP 수신 불가"));
    ports["TCP포트점검"]=QJsonObject{{"현재 상태","수신 중"}};
    dialog.showDiagnostics(peer.id,{{"목록연결설정점검",ports}});
    QVERIFY(table->item(0,7)->text().startsWith("정상"));
    dialog.setPeers({});
    QCOMPARE(table->rowCount(),0);
    dialog.setPeers({peer});
    QCOMPARE(table->rowCount(),1);
    QVERIFY(!table->item(0,7)->text().contains("50000"));
    QVERIFY(!table->item(0,8)->text().contains("자동 복구 성공"));
  }
  void reinstallWithMissingVersionPreservesGroupFile() {
    const auto path=StdLocation::groupFile();
    QSettings groups(path,QSettings::IniFormat);
    groups.clear();
    groups.beginWriteArray(IDS_GROUPHDR);
    groups.setArrayIndex(0);
    groups.setValue(IDS_GROUP,"kept");
    groups.setValue(IDS_GROUPNAME,"Sales");
    groups.endArray();
    groups.beginWriteArray(IDS_GROUPMAPHDR);
    groups.setArrayIndex(0);
    groups.setValue(IDS_USER,"existing");
    groups.setValue(IDS_GROUP,"kept");
    groups.endArray();
    groups.sync();
    lmcSettings prefs;
    prefs.remove(IDS_VERSION);
    prefs.setValue("Test/Keep","unrelated");
    QVERIFY(prefs.migrateSettings());
    groups.sync();
    QCOMPARE(groups.beginReadArray(IDS_GROUPHDR),1);
    groups.setArrayIndex(0);
    QCOMPARE(groups.value(IDS_GROUP).toString(),QString("kept"));
    groups.endArray();
    QCOMPARE(groups.beginReadArray(IDS_GROUPMAPHDR),1);
    groups.setArrayIndex(0);
    QCOMPARE(groups.value(IDS_GROUP).toString(),QString("kept"));
    groups.endArray();
    QCOMPARE(prefs.value("Test/Keep").toString(),QString("unrelated"));
    groups.clear();
    prefs.remove("Test/Keep");
  }
  void groupNameDoubleClickExpandsAndCollapses() {
    lmcUserTreeWidget tree(nullptr);
    tree.setIndentation(0);
    tree.setHeaderHidden(true);
    auto* group=new lmcUserTreeWidgetGroupItem;
    group->setData(0,TypeRole,"Group");
    group->setText(0,"Sales");
    tree.addTopLevelItem(group);
    auto* user=new lmcUserTreeWidgetUserItem;
    user->setData(0,TypeRole,"User");
    user->setData(0,StatusRole,0);
    user->setText(0,"Example");
    group->addChild(user);
    tree.show();
    QCoreApplication::processEvents();
    const QPoint name(30,tree.visualItemRect(group).center().y());
    const auto toggle=[&] {
      QTest::mouseClick(tree.viewport(),Qt::LeftButton,Qt::NoModifier,name);
      QTest::mouseDClick(tree.viewport(),Qt::LeftButton,Qt::NoModifier,name);
    };
    QVERIFY(!group->isExpanded());
    toggle();
    QTRY_VERIFY(group->isExpanded());
    toggle();
    QTRY_VERIFY(!group->isExpanded());
  }
  void departedContactsDisappearAndReturnToOriginalGroup() {
    lmcMainWindow window;
    QList<Group> groups{Group("team","영업부"),Group(GRP_DEFAULT_ID,GRP_DEFAULT)};
    User user("peer","","192.168.1.21","이름",statusCode[0],"team",-1,"","","7");
    window.rebuildContacts(groups,{user});
    auto* tree=window.findChild<lmcUserTreeWidget*>("tvUserList");
    QVERIFY(tree);
    auto* team=tree->topLevelItem(0);
    QVERIFY(team->child(0));
    for(int i=0;i<5;++i) {
      window.removeUser(&user.id);
      window.removeUser(&user.id);
      QCOMPARE(team->childCount(),0);
      auto stats=window.rosterDiagnostics({});
      QCOMPARE(stats.value("그룹 배치 인원").toInt(),0);
      QVERIFY(!stats.value("목록 불일치").toBool());
      auto targets=window.getContactsList();
      QCOMPARE(targets.first()->childCount(),0);
      qDeleteAll(targets);
      window.addUser(&user,true);
      QCOMPARE(team->childCount(),1);
      auto* item=team->child(0);
      QVERIFY(item);
      QCOMPARE(item->text(0),user.name);
      QVERIFY(!item->isDisabled());
      QVERIFY(!window.rosterDiagnostics({user}).value("목록 불일치").toBool());
    }
    window.rebuildContacts(groups,{});
    QCOMPARE(tree->topLevelItem(0)->childCount(),0);
  }
  void rosterBackupSurvivesDamageAndMissingPrimary() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto path=dir.filePath("group.cfg");
    RosterFile state{{Group("team","영업부"),Group(GRP_DEFAULT_ID,GRP_DEFAULT)},{{"peer","team"}},{{"peer","이름"}}};
    QVERIFY(state.save(path).contains("검증 완료"));
    const auto valid=RosterFile::bytes(path);
    QVERIFY(!valid.isEmpty());
    QCOMPARE(RosterFile::bytes(path+".bak"),valid);
    for(int i=0;i<2;++i) {
      if(i==0) QVERIFY(RosterFile::replace(path,valid.left(valid.size()-6)));
      else QVERIFY(QFile::remove(path));
      RosterFile loaded;
      QString status;
      QVERIFY(loaded.load(path,status));
      QVERIFY(status.contains("복원 완료"));
      QCOMPARE(loaded.names,state.names);
      QCOMPARE(loaded.assignments,state.assignments);
      QCOMPARE(loaded.groups.first().name,QString("영업부"));
      QCOMPARE(RosterFile::bytes(path),valid);
    }
    QVERIFY(state.save(dir.path()).contains("실패"));
  }
  void moveGroupsAndContactsWithoutNesting() {
    lmcMainWindow window;
    QList<Group> groups{Group(GRP_DEFAULT_ID,GRP_DEFAULT),Group("new","New"),Group("last","Last")};
    QList<User> users{User("first","","192.168.1.21","First",statusCode[0],GRP_DEFAULT_ID,-1,"","","0"),
                      User("second","","192.168.1.22","Second",statusCode[0],"last",-1,"","","0")};
    window.rebuildContacts(groups,users);
    auto* tree=window.findChild<lmcUserTreeWidget*>("tvUserList");
    QVERIFY(tree);
    QString movedUser,movedGroup;
    int position=-1;
    connect(&window,&lmcMainWindow::groupUpdated,this,[&](GroupOp op,QVariant id,QVariant row) {
      if(op==GO_Move) { movedGroup=id.toString(); position=row.toInt(); }
    });
    connect(&window,&lmcMainWindow::messageSent,this,[&](MessageType type,QString* id,XmlMessage* xml) {
      if(type==MT_Group) { movedUser=*id; movedGroup=xml->data(XN_GROUP); }
    });
    auto* base=tree->topLevelItem(0);
    auto* added=tree->topLevelItem(1);
    auto* last=tree->topLevelItem(2);
    auto* first=base->child(0);
    added->setExpanded(false);
    QVERIFY(tree->moveRosterItem(added,base));
    QCOMPARE(position,0);
    QCOMPARE(movedGroup,QString("new"));
    QCOMPARE(tree->topLevelItem(0),added);
    QVERIFY(tree->moveRosterItem(first,added));
    QCOMPARE(movedUser,QString("first"));
    QCOMPARE(movedGroup,QString("new"));
    QVERIFY(added->isExpanded());
    QVERIFY(!tree->moveRosterItem(first,added));
    QVERIFY(tree->moveRosterItem(added,last->child(0)));
    QCOMPARE(position,2);
    QCOMPARE(tree->topLevelItem(2),added);
    QCOMPARE(first->parent(),added);
    QVERIFY(tree->moveRosterItem(first,last->child(0)));
    QCOMPARE(movedGroup,QString("last"));
    QCOMPARE(last->childCount(),2);
    QVERIFY(!window.rosterDiagnostics(users).value("목록 불일치").toBool());
    QCOMPARE(tree->topLevelItemCount(),3);
  }
  void reinstallRestoresGroupsByIdAndRepairsOrphans() {
    lmcSettings prefs;
    prefs.beginWriteArray(IDS_GROUPEXPHDR);
    prefs.setArrayIndex(0); prefs.setValue(IDS_GROUP,false);
    prefs.setArrayIndex(1); prefs.setValue("GroupId","kept"); prefs.setValue(IDS_GROUP,false);
    prefs.endArray(); prefs.sync();
    lmcMessaging model;
    model.groupList={Group("kept","Sales"),Group("kept","Duplicate"),Group("","bad"),Group("lost"," ")};
    User member; member.caps=0; member.avatar=-1; member.id="one"; member.group="kept"; member.name="First"; member.status=statusCode[0];
    User orphan=member; orphan.id="two"; orphan.group="lost"; orphan.name="Second";
    User absent=member; absent.id="offline"; absent.status=statusCode[ST_COUNT-1];
    model.userList={member,orphan,absent};
    model.repairGroups();
    QCOMPARE(model.groupList.size(),2);
    QCOMPARE(model.userList.at(0).group,QString("kept"));
    QCOMPARE(model.userList.at(1).group,QString(GRP_DEFAULT_ID));
    const auto contacts=model.visibleContacts();
    QCOMPARE(contacts.size(),2);
    lmcMainWindow window;
    window.rebuildContacts(model.groupList,contacts,false);
    auto* tree=window.findChild<QTreeWidget*>("tvUserList");
    QVERIFY(tree);
    QVERIFY(!tree->topLevelItem(0)->isExpanded());
    QVERIFY(tree->topLevelItem(1)->isExpanded());
    QCOMPARE(window.rosterDiagnostics(contacts).value("현재 펼친 목록 인원").toInt(),1);
    delete tree->topLevelItem(1)->takeChild(0);
    QCOMPARE(window.rosterDiagnostics(contacts).value("그룹에 없는 인원").toInt(),1);
    window.rebuildContacts(model.groupList,contacts);
    QCOMPARE(window.rosterDiagnostics(contacts).value("현재 펼친 목록 인원").toInt(),2);
    window.addUser(&orphan,true);
    QCOMPARE(window.rosterDiagnostics(contacts).value("그룹 배치 인원").toInt(),2);
    prefs.remove(IDS_GROUPEXPHDR);
  }
  void automaticRepairIgnoresCollapsedGroupsAndRechecksMissingUsers() {
    lmcSettings settings;
    settings.remove("RosterRecovery");
    RosterRecovery recovery;
    lmcMainWindow window;
    User user("id-sentinel","1","192.168.1.5","name-sentinel",statusCode[0],GRP_DEFAULT_ID,-1,"","","0");
    QList<User> users{user};
    QList<Group> groups{Group(GRP_DEFAULT_ID,GRP_DEFAULT)};
    window.rebuildContacts(groups,users);
    auto* tree=window.findChild<QTreeWidget*>("tvUserList");
    QVERIFY(tree);
    int runs=0;
    const auto check=[&] {
      recovery.check(window.rosterDiagnostics(users),true,[&] {
        ++runs;
        window.rebuildContacts(groups,users);
      });
    };
    tree->collapseAll();
    check(); check();
    QCOMPARE(runs,0);
    QVERIFY(!tree->topLevelItem(0)->isExpanded());
    delete tree->topLevelItem(0)->takeChild(0);
    check();
    window.rebuildContacts(groups,users);
    check();
    QCOMPARE(runs,0);
    delete tree->topLevelItem(0)->takeChild(0);
    check();
    QCOMPARE(runs,0);
    check();
    QCOMPARE(runs,1);
    QVERIFY(recovery.report().value("결과").toString().contains("확인 중"));
    check();
    QCOMPARE(runs,1);
    const auto data=recovery.report();
    QVERIFY(data.value("복구 전").toString().contains("그룹 배치 0명"));
    QVERIFY(data.value("복구 후").toString().contains("그룹 배치 1명"));
    QVERIFY(data.value("결과").toString().contains("성공"));
    QVERIFY(!QJsonDocument(data).toJson().contains("sentinel"));
    QCOMPARE(RosterRecovery().report(),data);
    QCOMPARE(AdminAudit::recent().last().toObject().value("result").toString(),QString("success"));
    tree->topLevelItem(0)->child(0)->setData(0,IdRole,"wrong-id");
    check(); check(); check();
    QCOMPARE(runs,2);
    QVERIFY(recovery.report().value("오류 구분").toString().contains("누락"));
  }
  void automaticRepairLimitsFailuresAndReportsInterruptedVerification() {
    RosterRecovery recovery;
    int runs=0;
    const QJsonObject broken{{"목록 불일치",true},{"표시 대상 인원",3},{"그룹 배치 인원",2},{"그룹에 없는 인원",1}};
    const auto poll=[&](bool connected) { recovery.check(broken,connected,[&]{ ++runs; }); };
    poll(false); poll(false);
    QCOMPARE(runs,0);
    poll(true); poll(true); poll(false);
    QCOMPARE(runs,1);
    QVERIFY(recovery.report().value("결과").toString().contains("중단"));
    poll(true); poll(true); poll(true);
    QCOMPARE(runs,2);
    QVERIFY(recovery.report().value("결과").toString().contains("실패"));
    for(int i=0;i<10;++i) poll(true);
    QCOMPARE(runs,2);
    QCOMPARE(AdminAudit::recent().last().toObject().value("result").toString(),QString("failure"));
  }
  void zeroContactsChecksConnectivityAndRateLimitsRediscovery() {
    lmcSettings settings;
    settings.remove("EmptyRoster");
    RosterRecovery monitor;
    int searches=0;
    QJsonObject network;
    const auto poll=[&]{monitor.monitorEmpty(true,network,[&]{++searches;});};
    const auto last=[&]{return monitor.diagnostics().value("최근 0명 점검").toObject();};
    poll();
    QVERIFY(last().value("진단").toString().contains("어댑터"));
    network["현재IP"]="192.168.10.21";
    network["현재어댑터"]="LAN";
    network["실제TCP수신포트"]=50000;
    poll();
    QVERIFY(last().value("진단").toString().contains("UDP 수신 불가"));
    network["실제TCP수신포트"]=0;
    network["실제UDP"]=QJsonObject{{"수신소켓바인딩",true}};
    poll();
    QVERIFY(last().value("진단").toString().contains("TCP 수신 불가"));
    network["실제TCP수신포트"]=50000;
    QVERIFY(RosterRecovery::emptyStatus(network).contains("검색 신호 없음"));
    QVERIFY(RosterRecovery::emptyStatus(network).contains("방화벽"));
    network["마지막검색신호_UTC"]=QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
    QVERIFY(RosterRecovery::emptyStatus(network).contains("검색 신호 수신"));
    network["인식한사용자수"]=2; // Only offline records remain, no visible contacts.
    poll();
    QCOMPARE(searches,0);
    QTRY_VERIFY_WITH_TIMEOUT((poll(),searches==1),13000);
    poll(); poll();
    QCOMPARE(searches,1);
    QVERIFY(last().contains("재검색 UTC"));
    QTRY_VERIFY_WITH_TIMEOUT((poll(),searches==2),23000);
    poll(); poll();
    QCOMPARE(searches,2);
    monitor.monitorEmpty(false,{},[]{});
    QVERIFY(last().contains("재발견 UTC"));
    QCOMPARE(RosterRecovery().diagnostics().value("최근 0명 점검").toObject(),last());
  }
  void rosterHistoryIsBoundedAndTotalsPersist() {
    lmcSettings settings;
    settings.remove("RosterRecovery");
    RosterRecovery monitor;
    const QJsonObject broken{{"목록 불일치",true},{"표시 대상 인원",3},{"그룹 배치 인원",2}};
    const QJsonObject fixed{{"목록 불일치",false},{"표시 대상 인원",3},{"그룹 배치 인원",3}};
    const auto attempt=[&](QJsonObject after) {
      monitor.check(broken,true,[]{});
      monitor.check(broken,true,[]{});
      monitor.check(after,true,[]{});
    };
    for(int i=0;i<21;++i) attempt(fixed);
    attempt({{"표시 대상 인원",0},{"그룹 배치 인원",0}});
    attempt(broken);
    const auto saved=RosterRecovery().diagnostics();
    QCOMPARE(saved.value("성공").toInt(),21);
    QCOMPARE(saved.value("실패").toInt(),1);
    QCOMPARE(saved.value("중단").toInt(),1);
    const auto history=saved.value("이력").toArray();
    QCOMPARE(history.size(),20);
    QVERIFY(history.first().toObject().value("결과").toString().contains("실패"));
    QVERIFY(history.at(1).toObject().value("결과").toString().contains("중단"));
  }
  void rosterStatusDistinguishesMissingHiddenAndUnknown() {
    QJsonObject stats{{"표시 대상 인원",3},{"그룹 배치 인원",2},{"목록 불일치",true}};
    QVERIFY(RosterRecovery::listStatus(stats).contains("1명 누락"));
    stats["그룹 배치 인원"]=3;
    QVERIFY(RosterRecovery::listStatus(stats).contains("배치 불일치"));
    stats["목록 불일치"]=false;
    stats["현재 펼친 목록 인원"]=1;
    QVERIFY(RosterRecovery::listStatus(stats).contains("접힌 그룹"));
    stats["현재 펼친 목록 인원"]=3;
    QVERIFY(RosterRecovery::listStatus(stats).startsWith("정상"));
    QVERIFY(RosterRecovery::listStatus({}).startsWith("미확인"));
    QVERIFY(RosterRecovery::listStatus({{"표시 대상 인원",0},{"그룹 배치 인원",0}}).startsWith("미확인"));
  }
  void rosterConsoleSeparatesSimulationAndAuthenticatedInspection() {
    ManagementDialog dialog(nullptr,[]{return QStringList{"192.168.10.212"};});
    auto* trial=dialog.findChild<QPushButton*>("rosterSimulate");
    auto* inspect=dialog.findChild<QPushButton*>("rosterCheckNow");
    auto* result=dialog.findChild<QLabel*>("rosterTrialResult");
    auto* report=dialog.findChild<QTextBrowser*>("rosterReport");
    QVERIFY(trial && inspect && result && report);
    auto* toggle=dialog.findChild<QPushButton*>("rosterTrialToggle");
    QVERIFY(toggle && trial->parentWidget()->isHidden());
    toggle->click();
    QVERIFY(!trial->parentWidget()->isHidden());
    QSignalSpy requests(&dialog,&ManagementDialog::diagnosticsRequested);
    const auto saved=RosterRecovery().diagnostics();
    const auto before=AdminAudit::recent();
    trial->click();
    QVERIFY(result->text().contains("성공"));
    QVERIFY(result->text().contains("그룹 배치 2명"));
    QVERIFY(result->text().contains("그룹 배치 3명"));
    QVERIFY(result->text().contains("시험 통과"));
    auto* failure=dialog.findChild<QPushButton*>("rosterSimulateFailure");
    auto* networkTrial=dialog.findChild<QPushButton*>("rosterSimulateNetwork");
    auto* storage=dialog.findChild<QPushButton*>("rosterSimulateStorage");
    QVERIFY(failure && networkTrial && storage);
    failure->click();
    QVERIFY(result->text().contains("시험 통과"));
    QVERIFY(result->text().contains("자동 복구 실패 · 불일치 지속"));
    QCOMPARE(int(result->text().count("그룹 배치 2명")),2);
    networkTrial->click();
    QVERIFY(result->text().contains("시험 통과"));
    QVERIFY(result->text().contains("UDP 및 TCP 수신 불가"));
    QVERIFY(result->text().contains("사용자 재발견"));
    storage->click();
    QVERIFY(result->text().contains("시험 통과"));
    QVERIFY(result->text().contains("성공 2건 / 실패 1건 / 중단 1건"));
    QVERIFY(result->text().contains("이력 4건 일치"));
    QCOMPARE(requests.count(),0);
    QCOMPARE(RosterRecovery().diagnostics(),saved);
    QCOMPARE(AdminAudit::recent(),before);
    inspect->click();
    QCOMPARE(requests.count(),0);
    User peer; peer.id="roster-peer"; peer.name="Sample"; peer.address="192.168.10.53";
    dialog.setPeers({peer});
    auto* table=dialog.findChild<QTableWidget*>("managementPeers");
    table->selectRow(0);
    inspect->click();
    QCOMPARE(requests.count(),1);
    QCOMPARE(requests.first().first().toString(),peer.id);
    const QJsonObject event{{"결과","<audit-test>"},{"복구 전","3/2"},{"복구 후","3/3"}};
    const QJsonObject totals{{"성공",12},{"실패",2},{"중단",1},{"이력",QJsonArray{event}}};
    const QJsonObject network{{"그룹 불러오기","백업에서 복원 완료"},{"시작 통신 상태","통신 복구 완료"},{"목록 복구 통계",totals},{"표시 대상 인원",0},{"그룹 배치 인원",0},{"목록 점검","UDP 수신 불가"}};
    dialog.showDiagnostics(peer.id,{{"목록연결설정점검",network}});
    QVERIFY(report->toPlainText().contains("백업에서 복원 완료"));
    QVERIFY(report->toPlainText().contains("통신 복구 완료"));
    QVERIFY(report->toPlainText().contains("성공 12건"));
    QVERIFY(report->toPlainText().contains("<audit-test>"));
    QVERIFY(report->toPlainText().contains("UDP 수신 불가"));
    QVERIFY(table->item(0,8)->text().startsWith("비정상"));
    QVERIFY(table->item(0,8)->toolTip().contains("실패 2"));
    const auto actual=report->toPlainText();
    for(auto* button:{trial,failure,networkTrial,storage}) {
      button->click();
      QVERIFY(result->text().contains("시험 통과"));
      QCOMPARE(report->toPlainText(),actual);
    }
    QCOMPARE(requests.count(),1);
    dialog.setPeers({});
    QVERIFY(!report->toPlainText().contains("성공 12건"));
  }
  void rosterSearchFollowsDiscoveryAndReconnect() {
    ManagementDialog dialog(nullptr,[]{return QStringList{"192.168.10.212"};});
    auto* rows=dialog.findChild<QTableWidget*>("managementPeers");
    auto* search=dialog.findChild<QLineEdit*>("managementPeerSearch");
    QVERIFY(rows && search);
    User a; a.id="a"; a.name="Alpha"; a.address="192.168.10.51";
    User b; b.id="b"; b.name="Bravo"; b.address="192.168.10.52";
    dialog.setPeers({a});
    rows->selectRow(0);
    search->setText(" bravo ");
    QVERIFY(rows->isRowHidden(0));
    QCOMPARE(rows->currentRow(),-1);
    dialog.setPeers({a,b});
    QCOMPARE(rows->rowCount(),2);
    QVERIFY(!rows->isRowHidden(1));
    rows->selectRow(1);
    dialog.setPeers({b});
    QCOMPARE(rows->rowCount(),1);
    QCOMPARE(rows->item(0,0)->text(),b.name);
    QCOMPARE(rows->currentRow(),0);
    QVERIFY(!rows->isRowHidden(0));
    search->clear();
    QCOMPARE(rows->rowCount(),1);
    a.address="192.168.10.53";
    dialog.setPeers({a,b});
    QCOMPARE(rows->rowCount(),2);
    QCOMPARE(rows->item(0,1)->text(),a.address);
    QCOMPARE(rows->currentRow(),1);
    search->setText(b.address);
    b.address="192.168.10.54";
    dialog.setPeers({a,b});
    QCOMPARE(rows->currentRow(),-1);
    search->clear();
    QCOMPARE(rows->item(1,1)->text(),b.address);
    QVERIFY(!rows->isRowHidden(1));
  }
  void automaticRosterNeedsNoRegistrationAndRemovesDepartedPeers() {
    ManagementDialog dialog(nullptr,[]{return QStringList{"192.168.10.212"};});
    QVERIFY(dialog.windowFlags().testFlag(Qt::WindowMaximizeButtonHint));
    QVERIFY(dialog.windowFlags().testFlag(Qt::WindowMinimizeButtonHint));
    for(auto* button: dialog.findChildren<QPushButton*>()) QVERIFY(!button->text().contains("PC 등록"));
    auto* notice=dialog.findChild<QLabel*>("managementServiceAgentNotice");
    QVERIFY(notice && notice->text().contains("차단 정책"));
    User peer; peer.id="auto-peer"; peer.name="Auto"; peer.address="192.168.10.20";
    dialog.setPeers({peer});
    auto* rows=dialog.findChild<QTableWidget*>("managementPeers");
    QCOMPARE(rows->rowCount(),1); QCOMPARE(rows->columnCount(),9);
    rows->selectRow(0);
    QSignalSpy queries(&dialog,&ManagementDialog::operationRequested);
    for(auto* button: dialog.findChildren<QPushButton*>()) if(button->text()==QString::fromUtf8("대상 PC 관리자 인증 후 종합 점검"))button->click();
    QCOMPARE(queries.size(),1);
    const auto generation=queries.first()[1].toULongLong();
    QVERIFY(dialog.pending(peer.id,generation));
    dialog.result(peer.id,generation,{{"ok",true},{"op","health"},{"deviceId","auto-device"},{"collectedUtc","2026-12-14T00:00:00Z"}});
    QCOMPARE(rows->item(0,4)->text(),QString("2026-12-14T00:00:00Z"));
    dialog.setPeers({});
    QCOMPARE(rows->rowCount(),0);
    for(auto* button: dialog.findChildren<QPushButton*>()) if(button->text()==QString::fromUtf8("대상 PC 관리자 인증 후 종합 점검"))button->click();
    QCOMPARE(queries.size(),1);
    QVERIFY(dialog.findChild<QTextBrowser*>("managementHealth")->toPlainText().isEmpty());
    QVERIFY(!dialog.pending(peer.id,generation));
    User outside=peer;outside.address="10.0.0.20";
    dialog.setPeers({outside}); QCOMPARE(rows->rowCount(),0);
    dialog.setPeers({peer}); QCOMPARE(rows->rowCount(),1);
  }
  void administratorSourceAndReportPlacement() {
    QVERIFY(RemoteAccess::allowedAdministratorConnection(QHostAddress("192.168.200.3"),QHostAddress("192.168.10.212")));
    QVERIFY(RemoteAccess::allowedAdministratorConnection(QHostAddress("192.168.1.3"),QHostAddress("::ffff:192.168.10.212")));
    for(const auto& peer: QStringList{"192.168.10.211","192.168.1.212","10.0.0.212","127.0.0.1","8.8.8.8"})
      QVERIFY(!RemoteAccess::allowedAdministratorConnection(QHostAddress("192.168.10.2"),QHostAddress(peer)));
    QVERIFY(!RemoteAccess::allowedAdministratorConnection(QHostAddress("10.0.0.2"),QHostAddress("192.168.10.212")));
    lmcUserInfoWindow user; user.init();
    QVERIFY(!user.findChild<QTextBrowser*>("adminDiagnosticsReport"));
    ManagementDialog dialog(nullptr,[]{return QStringList{"192.168.10.212"};});
    QVERIFY(dialog.findChild<QTextBrowser*>("adminDiagnosticsReport"));
    QVERIFY(dialog.findChild<QTextBrowser*>("terminationDiagnosticsReport"));
    QVERIFY(dialog.findChild<QLabel*>("managementAuthenticationHelp"));
    QVERIFY(dialog.findChild<QLabel*>("managementAuthenticationStatus"));
    QSet<QString> titles;
    for(auto* tabs: dialog.findChildren<QTabWidget*>()) for(int i=0;i<tabs->count();++i) titles.insert(tabs->tabText(i));
    QVERIFY(titles.contains("AI 에이전트 설정"));
    QVERIFY(!titles.contains("등록·권한"));
    auto* agents=dialog.agentsView();
    QVERIFY(agents);
    agents->show();
    QVERIFY(!agents->isHidden());
    agents->reject();
    QVERIFY(!agents->isHidden());
  }
  void stableDeviceAndSigningIdentity() {
    const auto id = ManagementAccess::deviceId();
    QVERIFY(!id.isEmpty());
    QCOMPARE(ManagementAccess::deviceId(), id);
    const auto key = ManagementAccess::publicKey();
    QCOMPARE(key.size(), 32);
    QCOMPARE(ManagementAccess::publicKey(), key);
    QCOMPARE(ManagementAccess::fingerprint(key).size(), 64);
    QVERIFY(ManagementAccess::fingerprint({}).isEmpty());
  }
  void signatureBindsPeerPurposeNonceAndPayload() {
    const auto context = AdminAuth::context("requester", "target", "management-write/request", "nonce");
    const QJsonObject source{{"op", "restart"}, {"delay", 300}};
    const auto packet = ManagementAccess::envelope(context, source);
    QVERIFY(!packet.isEmpty());
    QJsonObject command;
    QString controller;
    QVERIFY(ManagementAccess::verify(context, packet, &command, &controller));
    QCOMPARE(command, source);
    QCOMPARE(controller, ManagementAccess::fingerprint(ManagementAccess::publicKey()));
    QVERIFY(!ManagementAccess::verify(AdminAuth::context("other", "target", "management-write/request", "nonce"), packet, &command, &controller));
    QVERIFY(!ManagementAccess::verify(AdminAuth::context("requester", "target", "management-read/request", "nonce"), packet, &command, &controller));
    QVERIFY(!ManagementAccess::verify(AdminAuth::context("requester", "target", "management-write/request", "replay"), packet, &command, &controller));
    auto forged = QJsonDocument::fromJson(packet).object();
    forged["command"] = QString::fromLatin1(QByteArray("{\"op\":\"shutdown\",\"delay\":60}").toBase64());
    QVERIFY(!ManagementAccess::verify(context, QJsonDocument(forged).toJson(), &command, &controller));
    QVERIFY(!ManagementAccess::verify(context, QByteArray(17000, 'x'), &command, &controller));
    QVERIFY(ManagementAccess::envelope(context, {{"op", QString(9000, 'x')}}).isEmpty());
  }
  void rolesCoverNewAndExistingManagementPaths() {
    for(const auto& op : QStringList{"health", "processes", "services", "audit", "updates"}) {
      QVERIFY(ManagementAccess::permitted("read", op));
      QVERIFY(ManagementAccess::permitted("write", op));
      QVERIFY(!ManagementAccess::permitted("", op));
    }
    for(const auto& op : QStringList{"kill", "service-start", "service-stop", "service-restart", "lock", "restart", "shutdown", "cancel-power", "update"}) {
      QVERIFY(!ManagementAccess::permitted("read", op));
      QVERIFY(ManagementAccess::permitted("write", op));
    }
    for(const auto& action : QStringList{"remote", "agents-write"}) {
      QVERIFY(!ManagementAccess::permittedAction("read", action));
      QVERIFY(ManagementAccess::permittedAction("write", action));
    }
    for(const auto& action : QStringList{"diagnostics", "installed-programs", "agents-read"})
      QVERIFY(ManagementAccess::permittedAction("read", action));
    QVERIFY(!ManagementAccess::permitted("write", "shell"));
    QVERIFY(!ManagementAccess::permittedAction("write", "unknown"));
    const auto controller = ManagementAccess::fingerprint(ManagementAccess::publicKey());
    QVERIFY(ManagementAccess::setRole(controller, "read"));
    QCOMPARE(ManagementAccess::role(controller), QString("read"));
    QVERIFY(!ManagementAccess::setRole(controller, "admin"));
    QVERIFY(!ManagementAccess::setRole("fake", "write"));
    QVERIFY(ManagementAccess::setRole(controller, {}));
    QVERIFY(ManagementAccess::role(controller).isEmpty());
  }
  void existingAgentMutationCannotBypassRoleGate() {
    QVERIFY(AdminAuth::setPassword("management-test-password-2026"));
    AdminAuth auth;
    const auto challenge = auth.challenge("reader", "target", "agents-write"), before = AiAgentBlocker::instance()->managementSnapshot();
    const auto nonce = challenge.value("nonce").toString();
    const auto key = AdminAuth::derive("management-test-password-2026", QByteArray::fromHex(challenge.value("salt").toString().toLatin1()));
    const auto payload = AdminAuth::seal(key, AdminAuth::context("reader", "target", "agents-write/request", nonce), QByteArray("{\"op\":\"anything\"}"));
    bool called = false;
    const auto reply = administerAgents(auth, "reader", "target", "agents-write", nonce, AdminAuth::proof(key, AdminAuth::context("reader", "target", "agents-write", nonce)), payload, [&](const QByteArray& verified) {called=true;return verified==key && ManagementAccess::permittedAction("read","agents-write"); });
    QVERIFY(called);
    QVERIFY(reply.isEmpty());
    QCOMPARE(AiAgentBlocker::instance()->managementSnapshot(), before);
  }
  void validationRejectsUnsafeOrMalformedOperationsWithoutExecution() {
    QVERIFY(!ManagedPc::validate({{"op", "shell"}, {"command", "anything"}}).isEmpty());
    QVERIFY(!ManagedPc::validate({{"op", "restart"}, {"delay", 0}}).isEmpty());
    QVERIFY(!ManagedPc::validate({{"op", "shutdown"}, {"delay", 3601}}).isEmpty());
    QVERIFY(!ManagedPc::validate({{"op", "kill"}, {"pid", 4}, {"name", "System"}, {"started", "1"}}).isEmpty());
    QVERIFY(!ManagedPc::validate({{"op", "kill"}, {"pid", 123}, {"name", "app.exe"}}).isEmpty());
    QVERIFY(!ManagedPc::validate({{"op", "service-stop"}, {"name", QString("bad\nname")}, {"state", 4}}).isEmpty());
    QVERIFY(ManagedPc::validate({{"op", "service-stop"}, {"name", "example"}, {"state", 4}}).isEmpty());
    QVERIFY(!ManagedPc::validate({{"op", "update"}, {"candidate", "../other"}, {"sha256", QString(64, 'a')}}).isEmpty());
    QVERIFY(ManagedPc::validInstallerName("lmc-1.4.0.11-win-setup.exe"));
    QVERIFY(ManagedPc::validInstallerName("lmc-1.4.0.11-win32.exe"));
    QVERIFY(!ManagedPc::validInstallerName("../lmc-1.4.0.11-win32.exe"));
    QVERIFY(!ManagedPc::validInstallerName("cmd.exe"));
    QVERIFY(!ManagedPc::validInstallerName("lmc-1.4.0.11-win32.exe.bat"));
  }
  void serviceProtectionIsCheckedWithoutCallingAnyService() {
    QVERIFY(ManagedPc::protectedServiceName("RpcSs"));
    QVERIFY(ManagedPc::protectedServiceName("WinDefend"));
    QVERIFY(!ManagedPc::protectedServiceName("example-test-service"));
  }
  void expiryDoesNotDeleteConsoleDuringModalPrompt() {
    auto* dialog = new ManagementDialog(nullptr, [] { return QStringList{"192.168.10.212"}; });
    QPointer<ManagementDialog> guard(dialog);
    const auto sessions = dialog->findChildren<AdminViewSession*>();
    QVERIFY(!sessions.isEmpty());
    // Qt 5.15.2 QMessageBox::showEvent dereferences the Windows native interface,
    // which offscreen does not provide. QDialog preserves the same modal lifetime
    // contract without invoking that unrelated native system-menu path.
    auto* prompt = new QDialog(dialog);
    QTimer::singleShot(0, prompt, [session = sessions.first()] { qInfo("Management expiry modal: dispatching expiry");QMetaObject::invokeMethod(session, "expired", Qt::DirectConnection);qInfo("Management expiry modal: expiry returned"); });
    QTimer::singleShot(50, prompt, [prompt] {qInfo("Management expiry modal: accepting prompt");prompt->accept(); });
    qInfo("Management expiry modal: entering event loop");
    prompt->exec();
    qInfo("Management expiry modal: event loop returned");
    QVERIFY(guard);
    prompt->deleteLater();
    QTRY_VERIFY(guard.isNull());
    qInfo("Management expiry modal: console safely destroyed");
  }
  void untrustedInstallerNeverExecutesAndIsNotAcceptedAsProduct() {
    QTemporaryDir directory;
    const auto path = directory.path() + "/lmc-1.4.0.11-win-setup.exe";
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write(QByteArray(4096, 'x')), qint64(4096));
    file.close();
    const auto hash = ManagedPc::installerHash(path);
    QCOMPARE(hash.size(), 64);
    QVERIFY(!ManagedPc::verifiedInstallerProduct(path));
    const QJsonObject command{{"op", "update"}, {"candidate", "11111111-1111-1111-1111-111111111111"}, {"sha256", hash}};
    const auto response = ManagedPc::execute(command, {{"installer", QJsonObject{{"path", path}, {"name", QFileInfo(path).fileName()}}}});
    QVERIFY(!response.value("ok").toBool());
    QVERIFY(!response.contains("stagedPath"));
  }
  void windowsProcessIdentityUsesOnlyControlledChild() {
#ifdef Q_OS_WIN
    QProcess child;
    child.start(QCoreApplication::applicationFilePath(), {"--management-fixture"});
    QVERIFY(child.waitForStarted(5000));
    HANDLE process = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, DWORD(child.processId()));
    QVERIFY(process);
    FILETIME created, exit, kernel, user;
    const bool times = GetProcessTimes(process, &created, &exit, &kernel, &user) != FALSE;
    CloseHandle(process);
    QVERIFY(times);
    const QString started = QString::number((quint64(created.dwHighDateTime) << 32) | created.dwLowDateTime);
    QJsonObject command{{"op", "kill"}, {"pid", double(child.processId())}, {"name", QFileInfo(QCoreApplication::applicationFilePath()).fileName()}, {"started", "0"}};
    QVERIFY(!ManagedPc::execute(command).value("ok").toBool());
    QVERIFY(child.state() == QProcess::Running);
    command["started"] = started;
    const auto result = ManagedPc::execute(command);
    if(!result.value("ok").toBool()) {
      child.kill();
      child.waitForFinished(2000);
    }
    QVERIFY2(result.value("ok").toBool(), qPrintable(result.value("message").toString()));
    QVERIFY(child.waitForFinished(3000));
    QVERIFY(ManagedPc::verifiedInstallerProduct(QString::fromUtf8(LMC_PRODUCT_FIXTURE)));
#else
    QSKIP("Windows native operations run in the Windows CI jobs");
#endif
  }
  void programComparisonHonoursIdentityAmbiguityAndPartialCoverage() {
    auto item = [](const QString& name, const QString& version) { return QJsonObject{{"name", name}, {"version", version}, {"publisher", "Example"}, {"scope", "PC"}, {"view", "64"}, {"source", "registry"}}; };
    QJsonObject before{{"deviceId", "one"}, {"entries", QJsonArray{item("changed", "1"), item("missing", "1"), item("duplicate", "1"), item("duplicate", "2")}}};
    QJsonObject after{{"deviceId", "one"}, {"truncated", true}, {"entries", QJsonArray{item("changed", "2"), item("new", "1"), item("duplicate", "3")}}};
    const auto result = ManagedPc::comparePrograms(before, after);
    QVERIFY(result.value("ok").toBool());
    QCOMPARE(result.value("ambiguous").toInt(), 1);
    QCOMPARE(result.value("rows").toArray().size(), 3);
    QVERIFY(QJsonDocument(result).toJson().contains(QString::fromUtf8("부분 수집").toUtf8()));
    after["deviceId"] = "different";
    QVERIFY(!ManagedPc::comparePrograms(before, after).value("ok").toBool());
  }
  void boundedWindowsEventMetadataOnly() {
    const auto event = ManagedPc::parseEvent("<Event><System><Provider Name='Example'/><EventID>1000</EventID><Level>2</Level><Channel>Application</Channel><TimeCreated SystemTime='2026-12-10T00:00:00Z'/></System><EventData><Data>private text</Data></EventData></Event>");
    QCOMPARE(event.value("EventID").toString(), QString("1000"));
    QVERIFY(!QJsonDocument(event).toJson().contains("private text"));
    QVERIFY(ManagedPc::parseEvent("<Event>").isEmpty());
    QVERIFY(ManagedPc::parseEvent(QString(40000, 'x')).isEmpty());
  }
  void readOnlyHealthDoesNotInventUnsupportedMetrics() {
    const auto data = ManagedPc::execute({{"op", "health"}});
    QVERIFY(data.value("ok").toBool());
    QVERIFY(!data.value("deviceId").toString().isEmpty());
    QVERIFY(QJsonDocument(data).toJson(QJsonDocument::Compact).size() < 100 * 1024);
#ifndef Q_OS_WIN
    QVERIFY(!data.contains("cpuPercent"));
    QVERIFY(!data.contains("reboot"));
#endif
  }
  void managementWindowIgnoresStaleOrWrongTargetResponses() {
    ManagementDialog dialog(nullptr, [] { return QStringList{"192.168.10.212"}; });
    User one;
    one.id = "one";
    one.name = "One";
    one.address = "192.168.1.1";
    one.version = "1.4.0.11";
    User two = one;
    two.id = "two";
    two.name = "Two";
    two.address = "192.168.200.2";
    dialog.setPeers({one, two});
    auto* table = dialog.findChild<QTableWidget*>("managementPeers");
    QVERIFY(table);
    table->selectRow(0);
    QSignalSpy queries(&dialog, &ManagementDialog::operationRequested);
    QPushButton* refresh = nullptr;
    for(auto* button : dialog.findChildren<QPushButton*>())
      if(button->text() == QString::fromUtf8("대상 PC 관리자 인증 후 종합 점검"))
        refresh = button;
    QVERIFY(refresh);
    refresh->click();
    QCOMPARE(queries.count(), 1);
    const auto generation = queries.first()[1].toULongLong();
    auto* report = dialog.findChild<QTextBrowser*>("managementHealth");
    const QJsonObject data{{"ok", true}, {"op", "health"}, {"host", "<b>untrusted</b>"}, {"deviceId", "test"}};
    dialog.result("other", generation, data);
    QVERIFY(report->toPlainText().isEmpty());
    dialog.result("one", generation - 1, data);
    QVERIFY(report->toPlainText().isEmpty());
    dialog.result("one", generation, data);
    QVERIFY(report->toPlainText().contains("<b>untrusted</b>"));
    table->selectRow(1);
    QVERIFY(report->toPlainText().isEmpty());
    const auto preview = qEnvironmentVariable("LMC_MANAGEMENT_PREVIEW");
    if(!preview.isEmpty()) {
      table->selectRow(0);
      refresh->click();
      auto fixture = data;
      fixture["host"] = "TEST-PC-01";
      fixture["os"] = "Windows (test fixture)";
      fixture["version"] = "1.4.0.11";
      fixture["cpuPercent"] = 12.5;
      fixture["memoryPercent"] = 40;
      fixture["uptimeSeconds"] = 3600;
      fixture["reboot"] = QString::fromUtf8("테스트용 표시 데이터");
      dialog.result("one", queries.last()[1].toULongLong(), fixture);
      dialog.show();
      QCoreApplication::processEvents();
      QVERIFY(dialog.grab().save(preview));
    }
  }
};
int main(int argc, char** argv) {
  if(argc == 2 && QByteArray(argv[1]) == "--management-fixture") {
    QCoreApplication app(argc, argv);
    QThread::sleep(30);
    return 0;
  }
  QApplication app(argc, argv);
  app.setQuitOnLastWindowClosed(false);
  // Native Windows styles assume a Windows platform integration, absent in offscreen CI.
  if(QApplication::platformName()==QStringLiteral("offscreen"))QApplication::setStyle(QStringLiteral("Fusion"));
  TstManagement test;
  return QTest::qExec(&test, argc, argv);
}
#include "tst_management.moc"
