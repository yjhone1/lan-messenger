// SPDX-License-Identifier: GPL-3.0-or-later
#include <QtTest>
#include <QTemporaryDir>
#include <QJsonDocument>
#include <QFileInfo>
#include <atomic>
#include <QUuid>
#include <QStandardPaths>
#include "security/agentdailymonitor.h"
#include "security/managementaccess.h"
#include "core/settings.h"

class TstAgentDaily : public QObject {
  Q_OBJECT
  QTemporaryDir root;
  static QJsonObject sample() {
    return {{"protocol",1},{"ok",true},{"id",QUuid::createUuid().toString(QUuid::WithoutBraces)},
      {"deviceId",QUuid::createUuid().toString(QUuid::WithoutBraces)}, {"day","2026-12-14"},
      {"time","2026-12-14T00:00:00.000Z"},
      {"matches",QJsonArray{QJsonObject{{"key","fixture"},{"name","Test Agent"},{"executable","test-agent.exe"},{"count",1}}}}};
  }
private slots:
  void initTestCase() {
    QVERIFY(root.isValid()); QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,root.path());
    QStandardPaths::setTestModeEnabled(true);
  }
  void init() { lmcSettings s; s.remove("Security/AgentDailyLastDay");s.remove("Security/AgentDailyOutbox");s.remove("Security/AgentDailyLastResult");s.remove("Management/AgentDailyReports");s.sync(); }
  void scheduleUsesNineAmKoreaAndOneAttemptPerDate() {
    const auto before=QDateTime::fromString("2026-12-13T23:59:59Z",Qt::ISODate);
    const auto nine=QDateTime::fromString("2026-12-14T00:00:00Z",Qt::ISODate);
    QVERIFY(AgentDailyMonitor::dueDay(before,{}).isEmpty());
    QCOMPARE(AgentDailyMonitor::dueDay(nine,{}),QString("2026-12-14"));
    QVERIFY(AgentDailyMonitor::dueDay(nine,"2026-12-14").isEmpty());
    QVERIFY(AgentDailyMonitor::dueDay(nine,"2026-12-15").isEmpty());
    QCOMPARE(AgentDailyMonitor::dueDay(nine.addSecs(5*3600),"2026-12-13"),QString("2026-12-14"));
    QCOMPARE(AgentDailyMonitor::dueDay(nine.addDays(1),"2026-12-14"),QString("2026-12-15"));
  }
  void scanDoesNotRepeatOnRetryOrRestartAndDeliveryNeedsAck() {
    QDateTime now=QDateTime::fromString("2026-12-14T00:00:00Z",Qt::ISODate);
    std::atomic<int> calls{0};
    const auto collector=[&calls](const QList<AiAgentSpec>&){++calls;return QJsonObject{{"ok",true},{"matches",sample().value("matches")}};};
    AgentDailyMonitor monitor(nullptr,[&now]{return now;},collector);
    QSignalSpy ready(&monitor,&AgentDailyMonitor::reportReady);
    monitor.start();monitor.tick();
    QTRY_COMPARE(ready.size(),1); QCOMPARE(calls.load(),1);
    monitor.tick();QCOMPARE(calls.load(),1);
    AgentDailyMonitor restarted(nullptr,[&now]{return now;},collector);
    restarted.start();restarted.tick();QCOMPARE(calls.load(),1);restarted.stop();
    auto pending=AgentDailyMonitor::pending();QCOMPARE(pending.size(),1);
    QVERIFY(AgentDailyMonitor::validReport(pending.first().toObject()));
    QVERIFY(!AgentDailyMonitor::acknowledge("unrelated-ack"));QCOMPARE(AgentDailyMonitor::pending().size(),1);
    const auto first=pending.first().toObject().value("id").toString();
    now=now.addDays(1);monitor.tick();QTRY_COMPARE(ready.size(),2);QCOMPARE(calls.load(),2);
    QCOMPARE(AgentDailyMonitor::pending().size(),2);
    QVERIFY(AgentDailyMonitor::acknowledge(first));QCOMPARE(AgentDailyMonitor::pending().size(),1);
    QVERIFY(!AgentDailyMonitor::acknowledge(first));monitor.stop();
  }
  void scanFailureIsRecordedWithoutInventingAnEmptySuccess() {
    const auto now=QDateTime::fromString("2026-12-14T00:00:00Z",Qt::ISODate);
    std::atomic<int> calls{0};
    AgentDailyMonitor monitor(nullptr,[now]{return now;},[&calls](const QList<AiAgentSpec>&){++calls;return QJsonObject{{"ok",false},{"error","test-only collection failure"}};});
    monitor.start();monitor.tick();
    QTRY_VERIFY([&]{lmcSettings s;return !s.value("Security/AgentDailyLastResult").toByteArray().isEmpty();}());
    lmcSettings s;const auto last=QJsonDocument::fromJson(s.value("Security/AgentDailyLastResult").toByteArray()).object();
    QVERIFY(!last.value("ok").toBool());QVERIFY(AgentDailyMonitor::pending().isEmpty());
    monitor.tick();QCOMPARE(calls.load(),1);monitor.stop();
  }
  void routesAllowOnlyInternalTargetAndActual212Receiver() {
    const QHostAddress pc("192.168.20.30"),admin("192.168.10.212"),other("192.168.10.211"),outside("10.0.0.1");
    QVERIFY(AgentDailyMonitor::allowedRoute(pc,admin,false));
    QVERIFY(AgentDailyMonitor::allowedRoute(admin,pc,true));
    QVERIFY(!AgentDailyMonitor::allowedRoute(pc,other,false));
    QVERIFY(!AgentDailyMonitor::allowedRoute(other,pc,true));
    QVERIFY(!AgentDailyMonitor::allowedRoute(outside,admin,false));
    QVERIFY(!AgentDailyMonitor::allowedRoute(admin,outside,true));
  }
  void reportsAreValidatedDeduplicatedAndDoNotChangePolicy() {
    auto report=sample();QVERIFY(AgentDailyMonitor::validReport(report));
    auto* blocker=AiAgentBlocker::instance();const auto state=blocker->managementSnapshot();
    QCOMPARE(AgentDailyMonitor::receive("peer","PC","192.168.1.2",report),1);
    QCOMPARE(AgentDailyMonitor::receive("peer","PC","192.168.1.2",report),0);
    report["id"]=QUuid::createUuid().toString(QUuid::WithoutBraces);
    QCOMPARE(AgentDailyMonitor::receive("peer","PC","192.168.1.2",report),0);
    QCOMPARE(AgentDailyMonitor::received().size(),1);QCOMPARE(blocker->managementSnapshot(),state);
    report["matches"]=QJsonArray();QVERIFY(!AgentDailyMonitor::validReport(report));
    QCOMPARE(AgentDailyMonitor::receive("peer","PC","192.168.1.2",report),-1);
    report=sample();report["unexpectedPayload"]=QString(17000,'x');QVERIFY(!AgentDailyMonitor::validReport(report));
  }
  void immediateScanDoesNotConsumeDailyScheduleOrChangePolicy() {
    lmcSettings settings;
    settings.setValue("Security/AgentDailyLastDay","2026-12-16");
    settings.setValue("Security/AgentDailyLastResult",QByteArray("{\"ok\":true,\"fixture\":true}"));
    settings.setValue("Security/AgentDailyOutbox",QJsonDocument(QJsonArray{sample()}).toJson(QJsonDocument::Compact));settings.sync();
    const auto before=AiAgentBlocker::instance()->managementSnapshot();
    const auto outbox=AgentDailyMonitor::pending();
    int calls=0;
    const auto collector=[&calls](const QList<AiAgentSpec>&){++calls;return QJsonObject{{"ok",true},{"matches",QJsonArray()}};};
    const auto first=AgentDailyMonitor::inspectNow({},collector),second=AgentDailyMonitor::inspectNow({},collector);
    QCOMPARE(calls,2);QVERIFY(first.value("ok").toBool());QVERIFY(second.value("ok").toBool());
    const auto a=first.value("report").toObject(),b=second.value("report").toObject();
    QVERIFY(AgentDailyMonitor::validReport(a));QCOMPARE(a.value("kind").toString(),QString("manual"));
    QVERIFY(a.value("matches").toArray().isEmpty());QVERIFY(a.value("id")!=b.value("id"));
    lmcSettings after;QCOMPARE(after.value("Security/AgentDailyLastDay").toString(),QString("2026-12-16"));
    QCOMPARE(after.value("Security/AgentDailyLastResult").toByteArray(),QByteArray("{\"ok\":true,\"fixture\":true}"));
    QCOMPARE(AgentDailyMonitor::pending(),outbox);QCOMPARE(AiAgentBlocker::instance()->managementSnapshot(),before);
    QCOMPARE(AgentDailyMonitor::receive("peer","PC","192.168.1.2",sample()),1);
    QCOMPARE(AgentDailyMonitor::receive("peer","PC","192.168.1.2",a),1);
    QCOMPARE(AgentDailyMonitor::receive("peer","PC","192.168.1.2",a),0);
    QCOMPARE(AgentDailyMonitor::receive("peer","PC","192.168.1.2",b),1);
    QCOMPARE(AgentDailyMonitor::received().size(),2);
    const auto failed=AgentDailyMonitor::inspectNow({},[](const QList<AiAgentSpec>&){return QJsonObject{{"ok",false},{"error","fixture read failure"}};});
    QVERIFY(!failed.value("ok").toBool());QVERIFY(!failed.contains("report"));
  }
  void statusDistinguishesNoTargetsFromEnabledAndDisabled() {
    QJsonObject state{{"enforcementEnabled",true},{"agents",QJsonArray{QJsonObject{{"allowed",true}}}}};
    QCOMPARE(AiAgentBlocker::enforcementStatus(state),QString::fromUtf8("차단 대상 없음"));
    QCOMPARE(AiAgentBlocker::blockedCount(state),0);
    state["agents"]=QJsonArray{QJsonObject{{"allowed",false}}};
    QVERIFY(AiAgentBlocker::enforcementStatus(state).contains("3초 차단 켜짐"));
    state["enforcementEnabled"]=false;
    QVERIFY(AiAgentBlocker::enforcementStatus(state).contains("3초 차단 꺼짐"));
    state["agents"]=QJsonArray{QJsonObject{{"allowed",true}}};
    QCOMPARE(AiAgentBlocker::enforcementStatus(state),QString::fromUtf8("차단 대상 없음"));
  }
  void realCollectorOnlyReadsItsOwnTestProcessName() {
    AiAgentSpec own;own.key="test-self";own.name="Read-only fixture";
    own.matchExecutables=QStringList{QFileInfo(QCoreApplication::applicationFilePath()).fileName()};
    const auto result=AgentDailyMonitor::collect({own});
#if defined(Q_OS_WIN) || defined(Q_OS_LINUX)
    QVERIFY(result.value("ok").toBool());QVERIFY(!result.value("matches").toArray().isEmpty());
#else
    QVERIFY(!result.value("ok").toBool());
#endif
  }
  void enforcementRequiresExplicitEnableAndCanReturnToDailyOnly() {
    auto* blocker=AiAgentBlocker::instance();blocker->setAllAllowed(true);blocker->setEnforcementEnabled(false);blocker->start();
    QVERIFY(!blocker->monitoring());
    QString error;QVERIFY(blocker->saveCustomAgent({},"Daily fixture",{"lmc-daily-test-no-such-agent-2026.exe"},&error));
    QString key;for(const auto& value:blocker->managementSnapshot().value("agents").toArray())if(value.toObject().value("name")=="Daily fixture")key=value.toObject().value("key").toString();
    QVERIFY(!key.isEmpty());blocker->setAgentAllowed(key,false);
    QVERIFY(!blocker->monitoring());QCOMPARE(blocker->enforceNow(),0);
    auto state=blocker->managementSnapshot();
    const auto enabled=blocker->applyManagementCommand({{"op","enforcement"},{"enabled",true},{"revision",state.value("revision")}});
    QVERIFY(enabled.value("ok").toBool());QVERIFY(blocker->monitoring());QVERIFY(blocker->enforcementEnabled());
    QVERIFY(!blocker->applyManagementCommand({{"op","enforcement"},{"enabled",false},{"revision",state.value("revision")}}).value("ok").toBool());
    state=blocker->managementSnapshot();
    QVERIFY(blocker->applyManagementCommand({{"op","enforcement"},{"enabled",false},{"revision",state.value("revision")}}).value("ok").toBool());
    QVERIFY(!blocker->monitoring());QVERIFY(!blocker->enforcementEnabled());QVERIFY(!blocker->isAllowed(key));
    blocker->setAllAllowed(true);blocker->removeCustomAgent(key);blocker->stop();
  }
};
QTEST_GUILESS_MAIN(TstAgentDaily)
#include "tst_agentdaily.moc"
