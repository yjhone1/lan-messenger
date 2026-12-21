// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 LAN Messenger.
// Unit tests for AI Agent process blocking (11 agents including OpenCode),
// local policy serialization, remote policy rejection and enforcement lifecycle.

#include <QtTest>
#include <QProcess>
#include <QTemporaryDir>
#include <cstdio>
#ifdef Q_OS_LINUX
#include <sys/prctl.h>
#endif

#include "capture/capturewindow.h"
#include "security/aiagentblocker.h"
#include "security/cryptodiagnostics.h"
#include "core/settings.h"
#include "app/lmc.h"
#include "gui/contacts/userinfowindow.h"
#include <QTextTable>
#include <QTableWidget>
#include <QLabel>
#include <QJsonArray>
#include <QJsonDocument>
#include <QDialogButtonBox>

class tst_Security : public QObject {
  Q_OBJECT
  QString settingsRoot;

private slots:
  void initTestCase();
  void remotePolicyCannotChangeLocalSettings();
  void enforcementStopsWhenMessengerStops();
  void specsContainElevenAgentsIncludingOpenCode();
  void defaultPolicyAllowsAllAgents();
  void policySerializationRoundTrip();
  void processMatchingDetectsBlockedAgentsAndAllowsBrowsers();
  void captureIsAlwaysEnabledUponInstall();
  void customAgentLifecycleAndValidation();
  void diagnosticsReportPreservesRecordsAndClearsOnLock();
  void agentManagerWaitsForVerifiedResultsAndLocks();
  void viewingAddressControlsExpiryAndExport();
  void prVersionsPreserveUpdateOrdering();
};

void tst_Security::specsContainElevenAgentsIncludingOpenCode() {
  const QList<AiAgentSpec>& list = AiAgentBlocker::specs();
  QVERIFY(list.size() >= 74);
  QCOMPARE(list.at(0).processBinary,QString("decepticon.exe"));
  QCOMPARE(list.at(73).processBinary,QString("whale.exe"));
  for(int i=49;i<74;++i){QVERIFY(!list.at(i).processControl);QVERIFY(list.at(i).matchExecutables.isEmpty());}
  QMap<QString,bool> blocked;for(const auto& entry:list)blocked[entry.key]=false;
  QVERIFY(AiAgentBlocker::matchBlockedAgentKey("python.exe",{},blocked).isEmpty());
  QVERIFY(AiAgentBlocker::matchBlockedAgentKey("chrome.exe",{},blocked).isEmpty());
  QVERIFY(!AiAgentBlocker::matchBlockedAgentKey("LM Studio.exe",{},blocked).isEmpty());

  bool foundOpenCode = false;
  for(const AiAgentSpec& spec : list) {
    if(spec.key == QLatin1String("opencode")) {
      foundOpenCode = true;
      QVERIFY(spec.name.contains("OpenCode",Qt::CaseInsensitive));
      QVERIFY(spec.matchExecutables.contains(QStringLiteral("opencode.exe")));
      QVERIFY(spec.matchExecutables.contains(QStringLiteral("opencode")));
    }
  }
  QVERIFY(foundOpenCode);
}

void tst_Security::defaultPolicyAllowsAllAgents() {
  const QMap<QString, bool> defaults = AiAgentBlocker::defaultPolicy();
  QCOMPARE(defaults.size(), AiAgentBlocker::specs().size());
  for(auto it = defaults.constBegin(); it != defaults.constEnd(); ++it) {
    QVERIFY2(it.value(), qPrintable(QStringLiteral("Agent %1 should be allowed by default").arg(it.key())));
  }
}

void tst_Security::policySerializationRoundTrip() {
  QMap<QString, bool> custom = AiAgentBlocker::defaultPolicy();
  custom[QStringLiteral("opencode")] = true;
  custom[QStringLiteral("autogpt")] = false;

  const QString wire = AiAgentBlocker::serializePolicy(custom);
  const QMap<QString, bool> parsed = AiAgentBlocker::deserializePolicy(wire);

  QCOMPARE(parsed.value(QStringLiteral("opencode")), true);
  QCOMPARE(parsed.value(QStringLiteral("autogpt")), false);
  QCOMPARE(parsed.value(QStringLiteral("babyagi")), true);
  QCOMPARE(parsed.value(QStringLiteral("claudeComputerUse")), true);
}

void tst_Security::processMatchingDetectsBlockedAgentsAndAllowsBrowsers() {
  QMap<QString, bool> policy = AiAgentBlocker::defaultPolicy();

  for(auto it = policy.begin(); it != policy.end(); ++it) it.value() = false;
  // Explicitly blocked -> matched
  QCOMPARE(AiAgentBlocker::matchBlockedAgentKey(QStringLiteral("opencode.exe"), QString(), policy),
           QStringLiteral("opencode"));
  QCOMPARE(AiAgentBlocker::matchBlockedAgentKey(QStringLiteral("opencode-cli"), QString(), policy),
           QStringLiteral("opencode"));
  QCOMPARE(AiAgentBlocker::matchBlockedAgentKey(QStringLiteral("python"), QStringLiteral("python -m autogpt"), policy),
           QStringLiteral("autogpt"));
  QCOMPARE(AiAgentBlocker::matchBlockedAgentKey(QStringLiteral("codex-runner.exe"), QString(), policy),
           QStringLiteral("openaiOperator"));

  // Normal browsers for Web LLM access & generic tools must NEVER be blocked
  QVERIFY(AiAgentBlocker::matchBlockedAgentKey(QStringLiteral("chrome.exe"), QStringLiteral("https://chatgpt.com"), policy).isEmpty());
  QVERIFY(AiAgentBlocker::matchBlockedAgentKey(QStringLiteral("msedge.exe"), QStringLiteral("https://claude.ai"), policy).isEmpty());
  QVERIFY(AiAgentBlocker::matchBlockedAgentKey(QStringLiteral("firefox.exe"), QStringLiteral("https://gemini.google.com"), policy).isEmpty());

  // Allowed when toggled ON
  policy[QStringLiteral("opencode")] = true;
  QVERIFY(AiAgentBlocker::matchBlockedAgentKey(QStringLiteral("opencode.exe"), QString(), policy).isEmpty());
}

void tst_Security::captureIsAlwaysEnabledUponInstall() {
  QVERIFY(lmcCaptureWindow::isCaptureEnabled());
  QVERIFY(lmcCaptureWindow::isUserCaptureEnabled(QStringLiteral("peer-any")));
}

void tst_Security::diagnosticsReportPreservesRecordsAndClearsOnLock() {
  lmcUserInfoWindow window(nullptr, [] { return QStringList{"192.168.10.211"}; });
  window.init(true);
  XmlMessage user;
  user.addData(XN_USERID, "report-peer");
  user.addData(XN_NAME, "<b>Remote PC</b>");
  window.setInfo(&user, "local");
  auto* report = window.findChild<QTextBrowser*>("adminDiagnosticsReport");
  auto* raw = window.findChild<QPlainTextEdit*>("adminDiagnosticsDetails");
  auto* termination = window.findChild<QTextBrowser*>("terminationDiagnosticsReport");
  QVERIFY(report && raw && termination);
  const QString detail = "Error: Message decryption failed";
  const QString binaryDetail = QString("Accepted connection from user 001122aabbccfixture-user") + QChar(0) + "HNDSHKbinary-sentinel";
  const QString injection = "<a href=\"https://example.invalid\">untrusted</a>";
  QJsonObject snapshot{{"조회시각_UTC", "2026-11-24T02:11:19Z"}, {"메신저연결", true},
      {"현재에이전트정책_종료성공과는별개", QJsonObject{{"opencode", "허용"}}},
      {"최근운영기록_최대200개", QJsonArray{
        QJsonObject{{"time", "2026-11-24T01:55:14.656Z"}, {"category", "network"}, {"result", "error"}, {"detail", detail}},
        QJsonObject{{"detail", injection}}, QJsonObject{{"detail", binaryDetail}}}}};
  auto crypto = cryptoDiagnostics();
  QVERIFY(!crypto.value("OpenSSL 빌드 버전").toString().isEmpty());
  QVERIFY(!crypto.value("OpenSSL 실행 버전").toString().isEmpty());
  QVERIFY(crypto.value("Qt TLS 지원").isBool());
  // Exercise the multi-space version strings used by OpenSSL 1.1.1 on every platform.
  crypto["OpenSSL 실행 버전"] = crypto.value("OpenSSL 실행 버전").toString().replace(" ", "  ");
  snapshot["암호화라이브러리점검"] = crypto;
  window.showAdminDiagnostics("other-peer", snapshot);
  QVERIFY(!raw->toPlainText().contains(detail));
  window.showAdminDiagnostics("report-peer", snapshot);
  QVERIFY(termination->toPlainText().contains("자동 수집 자료를 제공하지 않았습니다"));
  QVERIFY(report->toPlainText().contains("2026-11-24 11:11:19 KST"));
  QVERIFY(report->toPlainText().contains("메시지 복호화 실패"));
  QVERIFY(report->toPlainText().contains("OpenSSL 빌드 버전"));
  QVERIFY(report->toPlainText().contains("OpenSSL 실행 버전"));
  // HTML collapses whitespace; OpenSSL 1.1.1 uses two spaces before its release date.
  QVERIFY(report->toPlainText().simplified().contains(crypto.value("OpenSSL 실행 버전").toString().simplified()));
  QVERIFY(report->toPlainText().contains(detail));
  QVERIFY(report->toPlainText().contains(injection));
  QVERIFY(report->toPlainText().contains("비문자 데이터 표시 생략"));
  QVERIFY(!report->toPlainText().contains("HNDSHKbinary-sentinel"));
  QVERIFY(raw->toPlainText().contains("HNDSHKbinary-sentinel"));
  QVERIFY(report->toHtml().contains("&lt;a href="));
  QVERIFY(report->toPlainText().contains("<b>Remote PC</b>"));
  QVERIFY(report->toPlainText().contains("정보 없음"));
  QVERIFY(!report->openExternalLinks());
  QCOMPARE(QJsonDocument::fromJson(raw->toPlainText().toUtf8()).object(), snapshot);
  int tables = 0;
  for(auto* frame : report->document()->rootFrame()->childFrames()) if(qobject_cast<QTextTable*>(frame)) ++tables;
  QCOMPARE(tables, 5);
  auto* expiry = window.findChild<QTimer*>("adminViewExpiry");
  QVERIFY(expiry && expiry->isActive());
  QVERIFY(expiry->interval() <= 60000 && expiry->interval() > 59000);
  QVERIFY(QMetaObject::invokeMethod(window.findChild<AdminViewSession*>(), "expired", Qt::DirectConnection));
  QVERIFY(report->toPlainText().contains("조회 시간이 만료"));
  QCOMPARE(raw->toPlainText(), report->toPlainText());
  QCOMPARE(termination->toPlainText(), report->toPlainText());
  QVERIFY(!expiry->isActive());
  window.showAdminDiagnostics("report-peer", snapshot);
  window.adminDiagnosticsStatus("report-peer", "인증 실패");
  QCOMPARE(report->toPlainText(), QString("인증 실패"));
  QCOMPARE(raw->toPlainText(), QString("인증 실패"));
  QCOMPARE(termination->toPlainText(), QString("인증 실패"));
  snapshot["종료원인점검"] = QJsonObject{{"schema",1},{"runs",QJsonArray{QJsonObject{
      {"startUtc","2026-11-24T02:00:00Z"},{"version","test-version"},
      {"observation",QJsonObject{{"exitUtc","2026-11-24T03:00:00Z"},{"exitCode","0xC0000005"},{"runtimeSeconds",3600}}}}}}};
  window.showAdminDiagnostics("report-peer", snapshot);
  QVERIFY(termination->toPlainText().contains("2026-11-24 12:00:00 KST"));
  QVERIFY(termination->toPlainText().contains("0xC0000005"));
  QVERIFY(termination->toPlainText().contains("3600초"));
  XmlMessage nextUser;
  nextUser.addData(XN_USERID, "next-peer");
  window.setInfo(&nextUser, "local");
  QVERIFY(!report->toPlainText().contains(detail));
  QVERIFY(!raw->toPlainText().contains(detail));
  QVERIFY(!termination->toPlainText().contains("0xC0000005"));
}

void tst_Security::agentManagerWaitsForVerifiedResultsAndLocks() {
  AgentManagerDialog dialog("bound-target", "Test PC", nullptr, [] { return QStringList{"192.168.10.211"}; });
  QSignalSpy requests(&dialog, &AgentManagerDialog::operationRequested);
  auto* table = dialog.findChild<QTableWidget*>("agentManagerTable");
  auto* allow = dialog.findChild<QPushButton*>("agentManagerAllow");
  auto* refresh = dialog.findChild<QPushButton*>("agentManagerRefresh");
  QVERIFY(table && allow && refresh);
  QVERIFY(!allow->isEnabled());
  refresh->click(); QCOMPARE(requests.count(), 1);
  QVERIFY(!refresh->isEnabled());
  QVERIFY(requests.takeFirst().at(0).toJsonObject().isEmpty());
  QJsonObject state{{"revision", "revision-one"}, {"agents", QJsonArray{QJsonObject{
      {"key", "custom-test"}, {"name", "Test agent"}, {"executables", "test-only.exe"}, {"allowed", false}, {"custom", true}}}}};
  dialog.setResult({{"ok", true}, {"state", state}});
  table->selectRow(0); QVERIFY(allow->isEnabled());
  allow->click(); QCOMPARE(requests.count(), 0);
  auto* preview=dialog.findChild<QDialog*>("agentBatchPreview");QVERIFY(preview);
  preview->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Apply)->click();
  QCOMPARE(requests.count(), 1);
  const auto command = requests.takeFirst().at(0).toJsonObject();
  QCOMPARE(command.value("revision").toString(), QString("revision-one"));
  QCOMPARE(command.value("key").toString(), QString("custom-test"));
  QVERIFY(command.value("allowed").toBool());
  QVERIFY(dialog.findChild<QTimer*>("adminViewExpiry")->isActive());
  QCOMPARE(table->item(0, 2)->text(), QString("차단")); // Wait for authenticated response, no optimistic policy change.
  dialog.setStatus("인증 실패"); QCOMPARE(table->rowCount(), 0);
  QVERIFY(!allow->isEnabled());
  dialog.setResult({{"ok", true}, {"state", state}});
  auto* expiry = dialog.findChild<QTimer*>("adminViewExpiry");
  QVERIFY(expiry && expiry->isActive()); QVERIFY(expiry->interval() <= 60000 && expiry->interval() > 59000);
  QVERIFY(QMetaObject::invokeMethod(dialog.findChild<AdminViewSession*>(), "expired", Qt::DirectConnection));
  QCOMPARE(table->rowCount(), 0);
  QVERIFY(dialog.findChild<QLabel*>("agentManagerStatus")->text().contains("잠김"));
  QCOMPARE(dialog.target(), QString("bound-target"));
}

void tst_Security::viewingAddressControlsExpiryAndExport() {
  qint64 boundedNow=0;AdminViewSession bounded(nullptr,[]{return QStringList{"192.168.10.212"};},[&]{return boundedNow;});
  AdminViewSession child(nullptr,[]{return QStringList{"192.168.10.212"};},[&]{return boundedNow;});child.setParentSession(&bounded);
  bounded.setMaximumDuration(600000);QSignalSpy locked(&bounded,&AdminViewSession::expired);bounded.begin();child.begin();QVERIFY(child.canSave());boundedNow=599999;bounded.refresh();QVERIFY(bounded.canSave());boundedNow=600000;QVERIFY(!child.canSave());bounded.refresh();QCOMPARE(locked.size(),1);QVERIFY(!bounded.canSave());
  QVERIFY(!AdminViewSession::designatedAddress({"192.168.10.21", "192.168.10.2120", "::ffff:192.168.10.212"}));
  QVERIFY(AdminViewSession::designatedAddress({"10.1.1.1", "192.168.10.212"}));
  auto* owner=new AdminViewSession(nullptr,[]{return QStringList{"192.168.10.212"};});AdminViewSession orphan(nullptr,[]{return QStringList{"192.168.10.212"};});orphan.setParentSession(owner);owner->begin();orphan.begin();QVERIFY(orphan.canSave());delete owner;QVERIFY(!orphan.canSave());
  QStringList addresses{"192.168.10.211"}; qint64 now = 1000;
  AdminViewSession session(nullptr, [&] { return addresses; }, [&] { return now; });
  QSignalSpy expired(&session, &AdminViewSession::expired);
  QVERIFY(!session.canSave()); session.begin();
  now += 59999; session.refresh(); QCOMPARE(expired.count(), 0);
  now += 1; session.refresh(); QCOMPARE(expired.count(), 1);
  addresses = QStringList{"192.168.10.212"}; session.refresh();
  QVERIFY(!session.canSave()); // Address alone never grants access to a locked result.
  session.begin(); QVERIFY(session.canSave());
  now += 24 * 60 * 60 * 1000; session.refresh(); QCOMPARE(expired.count(), 1);
  QVERIFY(!session.findChild<QTimer*>("adminViewExpiry")->isActive());
  addresses = QStringList{"192.168.10.211"}; session.refresh();
  QCOMPARE(expired.count(), 2); QVERIFY(!session.canSave());
  lmcUserInfoWindow window(nullptr, [] { return QStringList{"192.168.10.212"}; }); window.init(true);
  XmlMessage user; user.addData(XN_USERID, "remote-211"); user.addData(XN_ADDRESS, "192.168.10.211");
  window.setInfo(&user, "local");
  auto* save = window.findChild<QPushButton*>("adminDiagnosticsSave");
  QVERIFY(save && !save->isHidden() && !save->isEnabled());
  window.showAdminDiagnostics("remote-211", {{"메신저연결", true}});
  QVERIFY(save->isEnabled());
  QVERIFY(!window.findChild<QTimer*>("adminViewExpiry")->isActive());
  window.adminDiagnosticsStatus("remote-211", "인증 실패"); QVERIFY(!save->isEnabled());
  AgentManagerDialog agents("remote-211", "Remote PC", nullptr, [] { return QStringList{"192.168.10.212"}; });
  auto* agentSave = agents.findChild<QPushButton*>("agentManagerSave");
  QVERIFY(agentSave && !agentSave->isHidden() && !agentSave->isEnabled());
  agents.setResult({{"ok", true}, {"state", QJsonObject{{"agents", QJsonArray{}}}}});
  QVERIFY(agentSave->isEnabled());
  agents.setStatus("인증 실패"); QVERIFY(!agentSave->isEnabled());
}

void tst_Security::prVersionsPreserveUpdateOrdering() {
  QVERIFY(Helper::compareVersions("v1.4.0.pr7", "1.4.0.5") > 0);
  QVERIFY(Helper::compareVersions("1.4.0.pr12", "1.4.0.pr7") > 0);
  QCOMPARE(Helper::compareVersions("1.4.0.pr7", "1.4.0.7"), 0);
  QVERIFY(Helper::compareVersions("1.4.0.5", "1.4.0.pr7") < 0);
}

void tst_Security::customAgentLifecycleAndValidation() {
  auto* blocker = AiAgentBlocker::instance();
  const int original = AiAgentBlocker::specs().size();
  QString error;
  QVERIFY(!blocker->saveCustomAgent({}, "", {"myagent.exe"}, &error));
  for(const QString& invalid : {"python.exe", "node.exe", "svchost.exe", "chrome.exe", "lmc.exe", "*.exe", "C:/myagent.exe", "myagent.exe --run", ""})
    QVERIFY2(!blocker->saveCustomAgent({}, "Invalid", {invalid}, &error), qPrintable(invalid));
  QVERIFY(!blocker->saveCustomAgent({}, "Duplicate", {"opencode.exe"}, &error));
  QVERIFY(blocker->saveCustomAgent({}, "My Agent", {" MyAgent-Test.EXE ", "myagent-test-cli"}, &error));
  const QString key = AiAgentBlocker::specs().last().key;
  QVERIFY(AiAgentBlocker::isCustomAgent(key));
  QCOMPARE(AiAgentBlocker::specs().size(), original + 1);
  QVERIFY(blocker->isAllowed(key));
  auto policy = blocker->policy();
  policy[key] = false; // Match only; do not terminate any host processes in tests.
  QCOMPARE(AiAgentBlocker::matchBlockedAgentKey("MYAGENT-TEST.EXE", {}, policy), key);
  QVERIFY(AiAgentBlocker::matchBlockedAgentKey("other-myagent-test.exe", {}, policy).isEmpty());
  QCOMPARE(AiAgentBlocker::deserializePolicy(AiAgentBlocker::serializePolicy(policy)).value(key), false);
  QVERIFY(!blocker->saveCustomAgent({}, "Duplicate", {"myagent-test.exe"}, &error));
  QVERIFY(!blocker->saveCustomAgent("opencode", "Override", {"override.exe"}, &error));
  QVERIFY(!blocker->removeCustomAgent("opencode"));
  QVERIFY(blocker->saveCustomAgent(key, "Renamed Agent", {"renamed-test-agent.exe"}, &error));
  QVERIFY(blocker->isAllowed(key));
  policy[key] = false;
  QVERIFY(AiAgentBlocker::matchBlockedAgentKey("myagent-test.exe", {}, policy).isEmpty());
  QCOMPARE(AiAgentBlocker::matchBlockedAgentKey("renamed-test-agent.exe", {}, policy), key);
  lmcSettings saved;
  const auto json = saved.value("Security/CustomAiAgents").toByteArray();
  QVERIFY(json.contains(key.toUtf8()));
  QVERIFY(json.contains("renamed-test-agent.exe"));
  saved.setValue(QStringLiteral(IDS_AIAGENT_GROUP "/") + key, false);
  saved.sync();
  QProcess restarted;
  restarted.start(QCoreApplication::applicationFilePath(), {"--custom-agent-reload", settingsRoot, key});
  QVERIFY(restarted.waitForFinished(15000));
  QCOMPARE(restarted.exitStatus(), QProcess::NormalExit);
  QCOMPARE(restarted.exitCode(), 0);
  QVERIFY(blocker->removeCustomAgent(key));
  QCOMPARE(AiAgentBlocker::specs().size(), original);
  QVERIFY(!blocker->policy().contains(key));
  lmcSettings removed;
  QVERIFY(!removed.value("Security/CustomAiAgents").toByteArray().contains(key.toUtf8()));
  QVERIFY(!removed.contains(QStringLiteral(IDS_AIAGENT_GROUP "/") + key));
  QVERIFY(AiAgentBlocker::matchBlockedAgentKey("renamed-test-agent.exe", {}, policy).isEmpty());
}

void tst_Security::initTestCase() {
  static QTemporaryDir isolatedSettings;
  QVERIFY(isolatedSettings.isValid());
  settingsRoot = isolatedSettings.path();
  QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, isolatedSettings.path());
}

void tst_Security::remotePolicyCannotChangeLocalSettings() {
  auto* blocker = AiAgentBlocker::instance();
  blocker->setAllAllowed(true);
  lmcCore core;
  QString sender("untrusted-peer");
  XmlMessage message;
  message.addData(XN_AIAGENTPOLICY, "opencode=0;autogpt=0");
  message.addData(XN_UTILITYPASS, "192.168.10.212"); // Previous public password must grant no authority.
  QVERIFY(QMetaObject::invokeMethod(&core, "receiveMessage", Qt::DirectConnection,
      Q_ARG(MessageType, MT_UtilityPolicy), Q_ARG(QString*, &sender), Q_ARG(XmlMessage*, &message)));
  QVERIFY(blocker->isAllowed("opencode"));
  QVERIFY(blocker->isAllowed("autogpt"));
}

void tst_Security::enforcementStopsWhenMessengerStops() {
#ifdef Q_OS_LINUX
  if(qEnvironmentVariable("LMC_ISOLATED_PROCESS_TEST") != "1")
    QSKIP("Run in a private PID namespace with LMC_ISOLATED_PROCESS_TEST=1; never terminate host processes in tests.");
  auto* blocker = AiAgentBlocker::instance();
  blocker->setAllAllowed(true);
  QProcess fixture;
  fixture.start(QCoreApplication::applicationFilePath(), {"--agent-fixture"});
  QVERIFY(fixture.waitForStarted());
  QVERIFY(fixture.waitForReadyRead());
  blocker->setEnforcementEnabled(true);
  blocker->start(1000);
  blocker->setAgentAllowed("opencode", false);
  QTRY_COMPARE(fixture.state(), QProcess::NotRunning);
  blocker->start(1000);
  blocker->stop();
  fixture.start(QCoreApplication::applicationFilePath(), {"--agent-fixture"});
  QVERIFY(fixture.waitForStarted());
  QVERIFY(fixture.waitForReadyRead());
  QTest::qWait(1300);
  QCOMPARE(fixture.state(), QProcess::Running);
  blocker->setAllAllowed(true); // Same release path used by /unsync during uninstall.
  lmcSettings saved;
  QVERIFY(saved.value(QStringLiteral(IDS_AIAGENT_GROUP "/opencode"), false).toBool());
  fixture.terminate();
  QVERIFY(fixture.waitForFinished());
#else
  QSKIP("Isolated Linux process lifecycle test");
#endif
}

int main(int argc, char** argv) {
  if(argc == 4 && QByteArray(argv[1]) == "--custom-agent-reload") {
    QCoreApplication application(argc, argv);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, QString::fromLocal8Bit(argv[2]));
    const QString key = QString::fromLocal8Bit(argv[3]);
    auto* blocker = AiAgentBlocker::instance();
    return AiAgentBlocker::isCustomAgent(key) && !blocker->isAllowed(key) &&
        AiAgentBlocker::matchBlockedAgentKey("renamed-test-agent.exe", {}, blocker->policy()) == key ? 0 : 1;
  }
#ifdef Q_OS_LINUX
  if(argc == 2 && QByteArray(argv[1]) == "--agent-fixture") {
    QCoreApplication fixture(argc, argv);
    prctl(PR_SET_NAME, "opencode", 0, 0, 0);
    std::puts("fixture ready");
    std::fflush(stdout);
    QTimer::singleShot(20000, &fixture, &QCoreApplication::quit);
    return fixture.exec();
  }
#endif
  QApplication application(argc, argv);
  tst_Security test;
  return QTest::qExec(&test, argc, argv);
}
#include "tst_security.moc"

