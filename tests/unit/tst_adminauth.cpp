// SPDX-License-Identifier: GPL-3.0-or-later
#include <QtTest>
#include <QTemporaryDir>
#include <QJsonDocument>
#include "security/adminauth.h"
#include "security/admincredentials.h"
#include "security/managementaccess.h"
#include "core/trace.h"
#include <QFile>
#include "security/adminaudit.h"
#include "security/agentadministration.h"
#include "security/aiagentblocker.h"
#include <QJsonArray>
#include "core/settings.h"

class TstAdminAuth : public QObject {
  Q_OBJECT
  const QString password = "admin-test-passphrase-2026";
  QTemporaryDir settings;
private slots:
  void targetCredentialsNeverFallBackToPlaintext() {
    const QString secret="fixture-managed-secret-2026";
    const auto protectedValue=AdminCredentials::protect(secret.toUtf8());
#ifdef Q_OS_WIN
    QVERIFY(!protectedValue.isEmpty());
    QVERIFY(!protectedValue.contains(secret.toUtf8()));
    QCOMPARE(AdminCredentials::unprotect(protectedValue),secret.toUtf8());
    auto corrupt=protectedValue;corrupt[0]=char(corrupt[0]^1);
    QVERIFY(AdminCredentials::unprotect(corrupt).isEmpty());
    QVERIFY(AdminCredentials::remember("fixture-one",secret));
    QVERIFY(AdminCredentials::usedByOtherPeer("fixture-two",secret));
    QVERIFY(!AdminCredentials::usedByOtherPeer("fixture-one",secret));
    QCOMPARE(AdminCredentials::recall("fixture-one"),secret);
    QVERIFY(AdminCredentials::recall("fixture-two").isEmpty());
    AdminCredentials::forget("fixture-one");
    QVERIFY(AdminCredentials::recall("fixture-one").isEmpty());
#else
    QVERIFY(protectedValue.isEmpty());
    QVERIFY(!AdminCredentials::remember("fixture-one",secret));
#endif
  }
  void initTestCase() {
    QVERIFY(settings.isValid());
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    QStandardPaths::setTestModeEnabled(true);
  }
  void init() {
    lmcSettings local;
    local.remove("Security/NeedsProvisioning");local.remove("Security/BootstrapIssuedUtc");local.remove("Security/TrustedManagementController");local.remove("Security/ControllerSecurityVersion");local.remove("Management/TargetPassword");
    local.remove("Security/ManagedCredentialVersion");local.remove("Security/ManagedPassword");local.remove("Security/AdminSalt"); local.remove("Security/AdminVerifier"); local.sync();
  }
  void uniqueInstallationCodeIsConsumedByProvisioning() {
    QVERIFY(!AdminAuth::passwordAcceptable("192.168.10.212"));
    const auto generated=AdminAuth::generatePassword();QVERIFY(AdminAuth::passwordAcceptable(generated));QVERIFY(generated!=AdminAuth::generatePassword());
#ifdef Q_OS_WIN
    QVERIFY(AdminAuth::initializeManagedPassword(true));const auto code=AdminAuth::installationCode();QVERIFY(!code.isEmpty());QVERIFY(AdminAuth::verifyLocalPassword(code));QVERIFY(AdminAuth::needsProvisioning());
    const auto controller=QString(64,'a');QVERIFY(!ManagementAccess::trustedController(controller));
    QVERIFY(!AdminAuth::completeProvisioning(code,controller));
    QVERIFY(AdminAuth::completeProvisioning(password,controller));QVERIFY(!AdminAuth::needsProvisioning());QVERIFY(ManagementAccess::trustedController(controller));QVERIFY(!ManagementAccess::trustedController(QString(64,'b')));
    QVERIFY(!AdminAuth::verifyLocalPassword(code));QVERIFY(AdminAuth::installationCode().isEmpty());QVERIFY(AdminAuth::initializeManagedPassword(true));QVERIFY(AdminAuth::verifyLocalPassword(password));
    QVERIFY(!AdminAuth::completeProvisioning("different-new-password",QString(64,'b')));QVERIFY(AdminAuth::verifyLocalPassword(password));
    lmcSettings s;s.remove("Security");s.sync();QVERIFY(AdminAuth::initializeManagedPassword(true));QVERIFY(AdminAuth::installationCode()!=code);
#endif
  }
  void controllerMigrationRemovesSharedCredentialAndOldCache(){
    lmcSettings state;const QByteArray salt(16,'x');const auto verifier=AdminAuth::derive("192.168.10.212",salt);state.setValue("Security/AdminSalt",salt.toHex());state.setValue("Security/AdminVerifier",verifier.toHex());state.setValue("Management/TargetPassword/stale","fixture-only");state.sync();
    QVERIFY(AdminAuth::prepareController());QVERIFY(!AdminAuth::configured());QVERIFY(!state.contains("Management/TargetPassword/stale"));QVERIFY(AdminAuth::setPassword(password));QVERIFY(AdminAuth::prepareController());QVERIFY(AdminAuth::verifyLocalPassword(password));
  }
  void installedCodeExpiresAndPendingChallengesCanBeInvalidated(){
    QVERIFY(AdminAuth::setPassword(password));qint64 now=1000000;AdminAuth auth([&]{return now;});
    auto c=auth.challenge("peer","target","remote");const auto key=AdminAuth::derive(password,QByteArray::fromHex(c.value("salt").toString().toLatin1()));const auto nonce=c.value("nonce").toString();auth.invalidate();
    QVERIFY(!auth.authorize("peer","target","remote",nonce,AdminAuth::proof(key,AdminAuth::context("peer","target","remote",nonce))));
    lmcSettings s;s.setValue("Security/NeedsProvisioning",true);s.setValue("Security/BootstrapIssuedUtc",now-1800000);s.sync();QCOMPARE(auth.challenge("peer","target","remote").value("error").toString(),QString("installation-code-expired"));
  }
  void unconfiguredFailsClosed() {
    AdminAuth auth;
    QVERIFY(!AdminAuth::configured());
    QCOMPARE(auth.challenge("requester", "target", "remote").value("error").toString(), QString("password-not-configured"));
    QVERIFY(!auth.authorize("requester", "target", "remote", "nonce", QByteArray(32, 'x')));
  }
  void challengeReasonsDistinguishThrottleAndUnsupportedRequest() {
    QVERIFY(AdminAuth::setPassword(password));
    qint64 now=1000; AdminAuth auth([&now]{return now;});
    QCOMPARE(auth.challenge("peer","target","shell").value("error").toString(),QString("unsupported-request"));
    const auto valid=auth.challenge("peer","target","diagnostics");
    QVERIFY(!valid.value("nonce").toString().isEmpty());
    const auto wait=auth.challenge("peer","target","diagnostics");
    QVERIFY(!wait.value("nonce").toString().isEmpty());
    QVERIFY(wait.value("nonce")!=valid.value("nonce"));
    now+=1000;
    QVERIFY(!auth.challenge("peer","target","diagnostics").value("nonce").toString().isEmpty());
  }
  void passwordChangeRequiresCurrentPassword() {
    QVERIFY(!AdminAuth::setPassword("short"));
    QVERIFY(AdminAuth::setPassword(password));
    QVERIFY(AdminAuth::configured());
    QVERIFY(!AdminAuth::setPassword("another-long-password", "incorrect"));
    QVERIFY(AdminAuth::setPassword("another-long-password", password));
    lmcSettings local;
    const auto serialized = local.value("Security/AdminVerifier").toByteArray();
    QVERIFY(!serialized.contains(password.toUtf8()));
  }
  void localSettingsRequireConfiguredAndCurrentPassword() {
    QVERIFY(!AdminAuth::verifyLocalPassword(""));
    QVERIFY(!AdminAuth::verifyLocalPassword(password));
    QVERIFY(AdminAuth::setPassword(password));
    QVERIFY(!AdminAuth::verifyLocalPassword("incorrect"));
    QVERIFY(AdminAuth::verifyLocalPassword(password));
    QVERIFY(AdminAuth::setPassword("another-long-password", password));
    QVERIFY(!AdminAuth::verifyLocalPassword(password));
    QVERIFY(AdminAuth::verifyLocalPassword("another-long-password"));
  }
  void correctProofIsSingleUseAndBoundToPeerAndPurpose() {
    QVERIFY(AdminAuth::setPassword(password));
    AdminAuth auth;
    auto challenge = auth.challenge("requester", "target", "remote");
    QVERIFY(!challenge.isEmpty());
    const auto nonce = challenge.value("nonce").toString();
    const auto key = AdminAuth::derive(password, QByteArray::fromHex(challenge.value("salt").toString().toLatin1()));
    const auto proof = AdminAuth::proof(key, AdminAuth::context("requester", "target", "remote", nonce));
    QVERIFY(!QJsonDocument(challenge).toJson().contains(password.toUtf8()));
    QVERIFY(auth.authorize("requester", "target", "remote", nonce, proof));
    QVERIFY(!auth.authorize("requester", "target", "remote", nonce, proof));
    challenge = auth.challenge("another-requester", "target", "remote");
    const auto other = challenge.value("nonce").toString();
    const auto wrongPurpose = AdminAuth::proof(key, AdminAuth::context("another-requester", "target", "diagnostics", other));
    QVERIFY(!auth.authorize("another-requester", "target", "remote", other, wrongPurpose));
    QCOMPARE(auth.challenge("another-requester", "target", "remote").value("error").toString(), QString("retry-wait")); // Failure backoff.
  }
  void incorrectPasswordAndCredentialRotationInvalidateProofs() {
    QVERIFY(AdminAuth::setPassword(password));
    AdminAuth auth;
    const auto challenge = auth.challenge("requester", "target", "diagnostics");
    const auto nonce = challenge.value("nonce").toString();
    const auto salt = QByteArray::fromHex(challenge.value("salt").toString().toLatin1());
    const auto wrong = AdminAuth::derive("incorrect-password", salt);
    QVERIFY(!auth.authorize("requester", "target", "diagnostics", nonce,
        AdminAuth::proof(wrong, AdminAuth::context("requester", "target", "diagnostics", nonce))));
    const auto next = auth.challenge("other-peer", "target", "remote");
    const auto nextNonce = next.value("nonce").toString();
    const auto key = AdminAuth::derive(password, salt);
    QVERIFY(AdminAuth::setPassword("rotated-admin-password", password));
    QVERIFY(!auth.authorize("other-peer", "target", "remote", nextNonce,
        AdminAuth::proof(key, AdminAuth::context("other-peer", "target", "remote", nextNonce))));
  }
  void expiredChallengesCannotAuthorizeAndPeersCannotSwapProofs() {
    QVERIFY(AdminAuth::setPassword(password));
    qint64 now = 1000;
    AdminAuth auth([&now] { return now; });
    auto challenge = auth.challenge("requester", "target", "remote");
    auto nonce = challenge.value("nonce").toString();
    const auto key = AdminAuth::derive(password, QByteArray::fromHex(challenge.value("salt").toString().toLatin1()));
    const auto proof = AdminAuth::proof(key, AdminAuth::context("requester", "target", "remote", nonce));
    now += 30001;
    QVERIFY(!auth.authorize("requester", "target", "remote", nonce, proof));
    challenge = auth.challenge("other-peer", "target", "diagnostics");
    nonce = challenge.value("nonce").toString();
    QVERIFY(!auth.authorize("impostor", "target", "diagnostics", nonce,
        AdminAuth::proof(key, AdminAuth::context("other-peer", "target", "diagnostics", nonce))));
  }
  void diagnosticsAreEncryptedAndRejectTamperingAndCrossRequestReplay() {
    const QByteArray key(32, 'k');
    const auto aad = AdminAuth::context("requester", "target", "diagnostics", "nonce");
    const QByteArray plain("{\"agent\":\"failure\",\"network\":\"connected\"}");
    const auto packet = AdminAuth::seal(key, aad, plain);
    QVERIFY(!packet.isEmpty());
    QVERIFY(!packet.contains(plain));
    QCOMPARE(AdminAuth::open(key, aad, packet), plain);
    QVERIFY(AdminAuth::open(QByteArray(32, 'x'), aad, packet).isEmpty());
    QVERIFY(AdminAuth::open(key, AdminAuth::context("requester", "target", "diagnostics", "other"), packet).isEmpty());
    for(int offset : {0, 12, int(packet.size() - 1)}) {
      auto changed = packet; changed[offset] = char(changed[offset] ^ 1);
      QVERIFY(AdminAuth::open(key, aad, changed).isEmpty());
    }
  }
  void agentChangesRequireAuthenticationAndRejectReplayTamperingAndStaleState() {
    QVERIFY(AdminAuth::setPassword(password));
    qint64 now = 1000;
    AdminAuth auth([&now] { return now; });
    auto* blocker = AiAgentBlocker::instance();
    const auto initial = blocker->managementSnapshot();
    QVERIFY(administerAgents(auth, "requester", "target", "agents-write", "missing", {}, {}).isEmpty());
    QCOMPARE(blocker->managementSnapshot(), initial);
    QByteArray lastPacket, lastProof, lastKey;
    QString lastNonce;
    const auto exchange = [&](const QString& action, const QJsonObject& command, bool tamper = false, bool wrongPassword = false) {
      now += 31000;
      const auto challenge = auth.challenge("requester", "target", action);
      lastNonce = challenge.value("nonce").toString();
      lastKey = AdminAuth::derive(wrongPassword ? "incorrect" : password,
          QByteArray::fromHex(challenge.value("salt").toString().toLatin1()));
      lastProof = AdminAuth::proof(lastKey, AdminAuth::context("requester", "target", action, lastNonce));
      lastPacket = AdminAuth::seal(lastKey, AdminAuth::context("requester", "target", action + "/request", lastNonce),
          QJsonDocument(command).toJson(QJsonDocument::Compact));
      if(tamper) lastPacket[12] = char(lastPacket[12] ^ 1);
      const auto reply = administerAgents(auth, "requester", "target", action, lastNonce, lastProof, lastPacket);
      return QJsonDocument::fromJson(AdminAuth::open(lastKey,
          AdminAuth::context("requester", "target", action + "/reply", lastNonce), reply)).object();
    };
    // A read-only challenge cannot authorize writes, even with a valid read proof.
    const auto readChallenge = auth.challenge("read-only-peer", "target", "agents-read");
    const auto readNonce = readChallenge.value("nonce").toString();
    const auto readKey = AdminAuth::derive(password, QByteArray::fromHex(readChallenge.value("salt").toString().toLatin1()));
    QVERIFY(administerAgents(auth, "read-only-peer", "target", "agents-write", readNonce,
        AdminAuth::proof(readKey, AdminAuth::context("read-only-peer", "target", "agents-read", readNonce)), {}).isEmpty());
    QCOMPARE(blocker->managementSnapshot(), initial);
    auto read = exchange("agents-read", {});
    QVERIFY(read.value("ok").toBool());
    QCOMPARE(read.value("state").toObject(), initial);
    QJsonObject add{{"op", "save"}, {"key", ""}, {"name", "Remote test agent"},
        {"executables", QJsonArray{"lmc-test-only-no-such-agent.exe"}}, {"revision", initial.value("revision")}};
    QVERIFY(exchange("agents-write", add, false, true).isEmpty());
    QCOMPARE(blocker->managementSnapshot(), initial);
    QVERIFY(!exchange("agents-write", add, true).value("ok").toBool());
    QCOMPARE(blocker->managementSnapshot(), initial);
    auto saved = exchange("agents-write", add);
    QVERIFY(saved.value("ok").toBool());
    QString key;
    for(const auto& value : saved.value("state").toObject().value("agents").toArray())
      if(value.toObject().value("name").toString() == "Remote test agent") key = value.toObject().value("key").toString();
    QVERIFY(!key.isEmpty()); QVERIFY(blocker->isAllowed(key));
    QVERIFY(administerAgents(auth, "requester", "target", "agents-write", lastNonce, lastProof, lastPacket).isEmpty());
    auto before = blocker->managementSnapshot();
    QJsonObject policy{{"op", "policy"}, {"key", key}, {"allowed", false}, {"revision", initial.value("revision")}};
    QVERIFY(!exchange("agents-write", policy).value("ok").toBool());
    QVERIFY(blocker->isAllowed(key));
    policy["revision"] = before.value("revision");
    QVERIFY(exchange("agents-write", policy).value("ok").toBool());
    QVERIFY(!blocker->isAllowed(key));
    lmcSettings stored;
    QCOMPARE(stored.value(QString(IDS_AIAGENT_GROUP) + "/" + key).toBool(), false);
    before = blocker->managementSnapshot();
    QJsonObject edit{{"op", "save"}, {"key", key}, {"name", "Changed remote agent"},
        {"executables", QJsonArray{"python.exe"}}, {"revision", before.value("revision")}};
    QVERIFY(!exchange("agents-write", edit).value("ok").toBool());
    QCOMPARE(blocker->managementSnapshot(), before);
    edit["executables"] = QJsonArray{"lmc-test-only-no-such-agent-edited.exe"};
    QVERIFY(exchange("agents-write", edit).value("ok").toBool());
    QVERIFY(blocker->isAllowed(key)); // Edited entries reset to allowed.
    auto remove = QJsonObject{{"op", "remove"}, {"key", "opencode"}, {"revision", blocker->managementSnapshot().value("revision")}};
    QVERIFY(!exchange("agents-write", remove).value("ok").toBool()); // Built-ins cannot be removed.
    remove["key"] = key;
    QVERIFY(exchange("agents-write", remove).value("ok").toBool());
    QVERIFY(!AiAgentBlocker::isCustomAgent(key));
  }
  void traceStoresUnicodeAsUtf8() {
    QTemporaryDir logs;
    QVERIFY(logs.isValid());
    const QString fileName = logs.filePath("unicode.log");
    const QString message = QStringLiteral("한글 기록: 연결 확인 / テスト / é / 😀");
    lmcTrace::init(true, fileName); lmcTrace::write(message); lmcTrace::init(false, {});
    QFile file(fileName); QVERIFY(file.open(QIODevice::ReadOnly));
    const auto bytes = file.readAll();
    QVERIFY(bytes.contains(message.toUtf8()));
    QVERIFY(QString::fromUtf8(bytes).contains(message));
  }
  void auditWorksWithoutTraceAndDoesNotCollectArbitraryPayloads() {
    const int before = AdminAudit::recent().size();
    AdminAudit::traceEvent("Sending XML with password=do-not-record chat=private");
    QCOMPARE(AdminAudit::recent().size(), before);
    AdminAudit::traceEvent("AiAgentBlocker: failed to terminate test-process");
    QCOMPARE(AdminAudit::recent().last().toObject().value("result").toString(), QString("failure"));
    for(int i = 0; i < 205; ++i) AdminAudit::record("network", "state", "test connection");
    QCOMPARE(AdminAudit::recent().size(), 200);
    QVERIFY(!QJsonDocument(AdminAudit::recent()).toJson().contains("do-not-record"));
  }
};
QTEST_GUILESS_MAIN(TstAdminAuth)
#include "tst_adminauth.moc"
