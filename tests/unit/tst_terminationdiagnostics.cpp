// SPDX-License-Identifier: GPL-3.0-or-later
#include <QtTest>
#include <QJsonDocument>
#include <QJsonArray>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUuid>
#include <QProcess>
#include <QTimer>
#include <QFile>
#include <QRegularExpression>
#include <cstdio>
#ifdef Q_OS_WIN
#include <windows.h>
#endif
#include "security/terminationdiagnostics.h"
#include "security/resourcetrend.h"
#include "security/crashdump.h"

class TstTerminationDiagnostics : public QObject {
  Q_OBJECT
private slots:
  void initTestCase() {
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setOrganizationName("lmc-termination-tests");
    QCoreApplication::setApplicationName(QUuid::createUuid().toString(QUuid::WithoutBraces));
  }
  void resourceTrendUsesContiguousSamples() {
    ResourceTrend trend;
    for(int i=0;i<=30;++i) trend.add(i*10000,(100LL+2*i)*1048576,200+4*i);
    const auto report=trend.report(300000);
    QVERIFY(report.value("enough").toBool());
    QVERIFY(report.value("handleGrowth").toBool());
    QVERIFY(report.value("memoryGrowth").toBool());
    QCOMPARE(report.value("handlesDelta").toInt(),120);
    QVERIFY(trend.report(380000).isEmpty());
    trend.add(380000,1000,50);
    QVERIFY(!trend.report(380000).value("enough").toBool());
    QCOMPARE(trend.report(380000).value("samples").toInt(),1);
  }
  void dumpMetadataExcludesOtherFilesAndContents() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    QVERIFY(QDir(tmp.path()).mkdir("crashes"));
    for(const auto& name:QStringList{"lmc-0123456789abcdef0123456789abcdef.dmp","unrelated.dmp"}) {
      QFile f(tmp.filePath("crashes/"+name));
      QVERIFY(f.open(QIODevice::WriteOnly));
      f.write("sentinel");
    }
    const auto meta=CrashDump::status(tmp.path());
    QCOMPARE(meta.value("count").toInt(),1);
    QVERIFY(!QJsonDocument(meta).toJson().contains("sentinel"));
    QVERIFY(!QJsonDocument(meta).toJson().contains(".dmp"));
  }
  void totalsUseObservedExitsAndActualStarts() {
    const auto dir=TerminationDiagnostics::directory();
    QVERIFY(QDir().mkpath(dir));
    const auto now=QDateTime::currentDateTimeUtc();
    QStringList created;
    auto put=[&](char ch,const QString& part,const QJsonObject& data) {
      const auto path=dir+"/"+QString(32,QChar(ch))+"."+part+".json";
      QFile f(path);
      QVERIFY(f.open(QIODevice::WriteOnly|QIODevice::NewOnly));
      created.append(path);
      QVERIFY(f.write(QJsonDocument(data).toJson())>0);
    };
    const auto before=TerminationDiagnostics::stability();
    for(char id:QByteArray("abc")) {
      const int age=id=='c'?90000:600;
      put(id,"start",{{"startUtc",now.addSecs(-age).toString(Qt::ISODateWithMs)},{"automaticRestart",id!='a'}});
      put(id,"observer",{{"exitUtc",now.addSecs(10-age).toString(Qt::ISODateWithMs)},
          {"exitCode","0xC0000005"},{"recovery",id=='b'?"":"자동 재실행 요청 실패"}});
    }
    put('b',"finish",{{"time",now.toString(Qt::ISODateWithMs)}});
    const auto after=TerminationDiagnostics::stability();
    for(const auto& path:created) QVERIFY(QFile::remove(path));
    for(const auto& key:{"abnormal","requested","failed","restarted"})
      QCOMPARE(after.value(key).toInt()-before.value(key).toInt(),1);
  }
  void persistentCountsSurviveRetentionWithoutDuplicates() {
    using namespace TerminationDiagnostics;
    const auto oldName=QCoreApplication::applicationName();
    QCoreApplication::setApplicationName(QUuid::createUuid().toString(QUuid::WithoutBraces));
    const auto dir=directory();
    QVERIFY(QDir().mkpath(dir));
    const auto now=QDateTime::currentDateTimeUtc();
    auto put=[&](const QString& path,const QJsonObject& data) {
      QSaveFile target(path);
      QVERIFY(target.open(QIODevice::WriteOnly));
      QVERIFY(target.write(QJsonDocument(data).toJson())>0);
      QVERIFY(target.commit());
    };
    for(int i=0;i<16;++i) {
      const auto path=dir+"/"+QString("%1").arg(i,32,16,QChar('0'));
      const int age=(i%4==0?0:i%4==1?2:i%4==2?14:40)*86400+60;
      put(path+".start.json",{{"startUtc",now.addSecs(-age-10).toString(Qt::ISODateWithMs)},{"automaticRestart",true}});
      put(path+".observer.json",{{"exitUtc",now.addSecs(-age).toString(Qt::ISODateWithMs)},
          {"exitCode","0xC0000005"},{"recovery","자동 재실행 요청 실패"}});
    }
    for(int i=0;i<3;++i) {
      start(false);
      const auto result=stability();
      finish(0);
      QVERIFY(!result.value("storageError").toBool());
      QCOMPARE(result.value("lastExit").toString(),now.addSecs(-60).toString(Qt::ISODateWithMs));
      const auto periods=result.value("periods").toObject();
      for(const auto& field:{"abnormal","restarted","requested","failed"}) {
        QCOMPARE(periods.value("1").toObject().value(field).toInt(),4);
        QCOMPARE(periods.value("7").toObject().value(field).toInt(),8);
        QCOMPARE(periods.value("30").toObject().value(field).toInt(),12);
        QCOMPARE(periods.value("0").toObject().value(field).toInt(),16);
      }
    }
    QVERIFY(QFile::exists(dir+"/stability-history.json"));
    QCoreApplication::setApplicationName(oldName);
  }
  void restartOnlyForCrashesAndBoundTheAttempts() {
    using TerminationDiagnostics::shouldRelaunch;
    QVERIFY(shouldRelaunch(0xC0000005u,false,false,0));
    QVERIFY(shouldRelaunch(0xC0000374u,false,false,1));
    QVERIFY(!shouldRelaunch(0xC0000005u,false,false,2));
    QVERIFY(!shouldRelaunch(0xC0000005u,true,false,0));
    QVERIFY(!shouldRelaunch(0xC0000005u,false,true,0));
    QVERIFY(!shouldRelaunch(0,false,false,0));
    QVERIFY(!shouldRelaunch(1,false,false,0));
  }
  void recordsFirstInstanceLifecycleWithoutInventingAnExit() {
    TerminationDiagnostics::start(false);
    TerminationDiagnostics::activity("관리자 상태 조회 요청");
    const auto running = TerminationDiagnostics::snapshot().value("runs").toArray().first().toObject();
    QVERIFY(running.value("currentSession").toBool());
    QVERIFY(!running.value("startUtc").toString().isEmpty());
    QVERIFY(!running.value("executable").toString().isEmpty());
    QVERIFY(running.value("observation").toObject().isEmpty());
    QVERIFY(running.value("finish").toObject().isEmpty());
    QCOMPARE(running.value("activity").toObject().value("activities").toArray().last().toObject().value("operation").toString(), QString("관리자 상태 조회 요청"));
    TerminationDiagnostics::finish(7);
    const auto closed = TerminationDiagnostics::snapshot().value("runs").toArray().first().toObject();
    QVERIFY(!closed.value("currentSession").toBool());
    QCOMPARE(closed.value("finish").toObject().value("eventLoopExitCode").toInt(),7);
    QVERIFY(!closed.value("observation").toObject().contains("exitUtc"));
  }
  void remoteReportsSurviveRestartWithoutLeakingOtherPeers() {
    using namespace TerminationDiagnostics;
    start(false);
    const auto peer = QUuid::createUuid().toString();
    for(int i=0;i<4;++i) {
      auto nonce = QString("test-request-%1").arg(i);
      remoteEvent(peer,nonce,"request");
      remoteEvent(peer,nonce,"declined");
    }
    remoteEvent(peer,"test-request-0","approved");
    auto report=remoteReport(peer);
    QCOMPARE(report.value("rows").toArray().size(),3);
    QCOMPARE(report.value("rows").toArray().first().toObject().value("state").toString(),QString("declined"));
    QVERIFY(!QJsonDocument(report).toJson().contains("test-request"));
    QVERIFY(remoteReport(peer+"x").value("rows").toArray().isEmpty());
    finish(0);
    start(false);
    auto old=remoteReport(peer).value("rows").toArray().first().toObject();
    QVERIFY(!old.value("sameRun").toBool());
    QVERIFY(!old.value("exit").toString().isEmpty());
    finish(0);
  }
  void pauseChecksAreBoundedAndCorrelated() {
    using namespace TerminationDiagnostics;
    start(false);
    const auto peer=QUuid::createUuid().toString();
    const QString nonce="private-request";
    remoteEvent(peer,nonce,"request");
    remoteEvent(peer,nonce,"approved");
    for(quint64 i=1;i<=4;++i) {
      remoteEvent(peer,nonce,"paused",i);
      remoteEvent(peer,nonce,"paused",i);
      remoteEvent(peer,nonce,"confirmed",i);
      remoteEvent(peer,nonce,"timeout",i);
    }
    remoteEvent(peer,nonce,"key-failed");
    remoteEvent(peer,"other","paused",5);
    remoteEvent(peer,nonce,"ended");
    remoteEvent(peer,nonce,"paused",6);
    finish(0);
    start(false);
    const auto row=remoteReport(peer).value("rows").toArray().first().toObject();
    QCOMPARE(row.value("state").toString(),QString("approved"));
    const auto checks=row.value("desktopChecks").toArray();
    QCOMPARE(checks.size(),3);
    QCOMPARE(checks.first().toObject().value("id").toString(),QString("4"));
    QCOMPARE(checks.last().toObject().value("id").toString(),QString("2"));
    QCOMPARE(checks.first().toObject().value("result").toString(),QString("confirmed"));
    QVERIFY(checks.first().toObject().value("inputBlocked").toBool());
    QVERIFY(!QJsonDocument(row).toJson().contains("private-request"));
    finish(0);
  }
  void persistsAnUnfinishedRunAndBoundsActivities() {
    TerminationDiagnostics::start(false);
    for(int i=0;i<30;++i) TerminationDiagnostics::activity(QString("operation-%1").arg(i));
    const auto previous = TerminationDiagnostics::snapshot().value("runs").toArray().first().toObject();
    QCOMPARE(previous.value("activity").toObject().value("activities").toArray().size(),20);
    const QString previousId=previous.value("session").toString();
    TerminationDiagnostics::start(false); // Simulates a missing controlled-finish marker.
    const auto runs=TerminationDiagnostics::snapshot().value("runs").toArray();
    bool found=false;
    for(const auto& entry:runs) {
      const auto run=entry.toObject();
      if(run.value("session").toString()!=previousId) continue;
      found=true;
      QVERIFY(!run.value("currentSession").toBool());
      QVERIFY(run.value("finish").toObject().isEmpty());
      QVERIFY(run.value("observation").toObject().isEmpty());
    }
    QVERIFY(found);
    TerminationDiagnostics::finish(0);
  }
  void parsesOnlyMessengerWindowsEventsAndPreservesNamedFields() {
    const QString xml="<Event xmlns='http://schemas.microsoft.com/win/2004/08/events/event'><System><Provider Name='Application Error'/><EventID>1000</EventID><TimeCreated SystemTime='2026-11-24T02:00:00Z'/><EventRecordID>123</EventRecordID></System><EventData><Data Name='AppName'>lmc.exe</Data><Data Name='ExceptionCode'>c0000005</Data><Data Name='ModuleName'>example.dll</Data><Data Name='FaultingOffset'>00001234</Data></EventData></Event>";
    const auto event=TerminationDiagnostics::parseWindowsEvent(xml);
    QCOMPARE(event.value("EventID").toString(),QString("1000"));
    QCOMPARE(event.value("time").toString(),QString("2026-11-24T02:00:00Z"));
    QCOMPARE(event.value("fields").toObject().value("ExceptionCode").toString(),QString("c0000005"));
    QCOMPARE(event.value("fields").toObject().value("ModuleName").toString(),QString("example.dll"));
    QVERIFY(TerminationDiagnostics::parseWindowsEvent(QString(xml).replace("lmc.exe","unrelated.exe")).isEmpty());
    QVERIFY(TerminationDiagnostics::parseWindowsEvent(QString(xml).replace("lmc.exe","prefix-lmc.exe")).isEmpty());
    QVERIFY(TerminationDiagnostics::parseWindowsEvent(xml.left(50)).isEmpty());
    QVERIFY(TerminationDiagnostics::parseWindowsEvent(QString(xml).replace("1000","1009")).isEmpty());
  }
  void cachedEventsAndHistoryStayWithinTransportBudget() {
    QJsonArray events;
    for(int i=0;i<16;++i) events.append(QJsonObject{{"time","2026-11-24T02:00:00Z"},{"detail",QString(6000,'x')}});
    QSaveFile file(TerminationDiagnostics::directory()+"/windows-events.json");
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(QJsonDocument(QJsonObject{{"events",events}}).toJson(QJsonDocument::Compact));
    QVERIFY(file.commit());
    const auto snapshot=TerminationDiagnostics::snapshot();
    QVERIFY(QJsonDocument(snapshot).toJson(QJsonDocument::Compact).size()<=80*1024);
    QVERIFY(snapshot.value("truncated").toBool());
  }
  void probeChildrenDoNotStartApplicationSessions() {
    using namespace TerminationDiagnostics;
    const auto before=observerSession();
    const auto pid=QCoreApplication::applicationPid();
    for(const auto& mode:QStringList{"probe-exit","probe-ready","invalid"}) {
      QProcess child;
      child.start(QCoreApplication::applicationFilePath(),QStringList{"/diagnostics-observer",mode});
      QVERIFY(child.waitForFinished(7000));
#ifdef Q_OS_WIN
      QCOMPARE(quint32(child.exitCode()),quint32(probeChild(mode.toLatin1())));
#else
      QCOMPARE(child.exitCode(),probeChild(mode.toLatin1()) & 255);
#endif
    }
    QCOMPARE(pid,QCoreApplication::applicationPid());
    QCOMPARE(before,observerSession());
  }
  void observerProbesWithoutClosingHost() {
#ifdef Q_OS_WIN
    using namespace TerminationDiagnostics;
    const auto old=qgetenv("LMC_TERMINATION_TEST_APP");
    qputenv("LMC_TERMINATION_TEST_APP",QCoreApplication::applicationName().toUtf8());
    start(true);
    const auto id=observerSession();
    const auto pid=QCoreApplication::applicationPid();
    const auto counts=stability().value("periods").toObject().value("0").toObject();
    const auto probe=checkObserver(id);
    const auto after=stability().value("periods").toObject().value("0").toObject();
    const auto current=observerSession();
    finish(0);
    if(old.isNull()) qunsetenv("LMC_TERMINATION_TEST_APP");
    else qputenv("LMC_TERMINATION_TEST_APP",old);
    QVERIFY2(probe.value("observer").toBool(),qPrintable(probe.value("detail").toString()));
    QVERIFY2(probe.value("detected").toBool(),qPrintable(probe.value("detail").toString()));
    QVERIFY2(probe.value("restarted").toBool(),qPrintable(probe.value("detail").toString()));
    QCOMPARE(current,id);
    QCOMPARE(pid,QCoreApplication::applicationPid());
    QCOMPARE(counts,after);
#else
    QSKIP("Windows observer and isolated recovery integration");
#endif
  }
  void windowsObserverRecordsControlledAndForcedFixtureExits() {
#ifdef Q_OS_WIN
    for(const auto& mode : {QString("normal"),QString("forced")}) {
      QProcess fixture;
      auto environment=QProcessEnvironment::systemEnvironment();
      environment.insert("LMC_TERMINATION_TEST_APP",QCoreApplication::applicationName());
      fixture.setProcessEnvironment(environment);
      fixture.start(QCoreApplication::applicationFilePath(),{"--observer-parent",mode});
      QVERIFY(fixture.waitForStarted());
      QVERIFY(fixture.waitForReadyRead(10000));
      const QString line=QString::fromUtf8(fixture.readAllStandardOutput()).trimmed();
      QVERIFY(line.startsWith("SESSION="));
      const QString id=line.mid(8);
      QVERIFY(QRegularExpression("^[a-f0-9]{32}$").match(id).hasMatch());
      QVERIFY(fixture.waitForFinished(20000));
      const QString path=TerminationDiagnostics::directory()+"/"+id+".observer.json";
      const auto observation=[&] { QFile f(path); if(!f.open(QIODevice::ReadOnly)) return QJsonObject(); return QJsonDocument::fromJson(f.readAll()).object(); };
      QTRY_VERIFY_WITH_TIMEOUT(observation().contains("exitUtc"),10000);
      QCOMPARE(observation().value("exitCode").toString(), mode=="normal" ? QString("0x00000000") : QString("0xC0000005"));
      QVERIFY(observation().value("runtimeSeconds").toDouble()>=0);
      QCOMPARE(QFile::exists(TerminationDiagnostics::directory()+"/"+id+".finish.json"),mode=="normal");
    }
#else
    QSKIP("Windows process observer integration test");
#endif
  }
};
int main(int argc,char**argv) {
  if(argc==3 && QByteArray(argv[1])=="/diagnostics-observer")
    return TerminationDiagnostics::probeChild(argv[2]);
#ifdef Q_OS_WIN
  if(argc>1 && (QByteArray(argv[1])=="/diagnostics-observer" || QByteArray(argv[1])=="--observer-parent")) {
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setOrganizationName("lmc-termination-tests");
    QCoreApplication::setApplicationName(qEnvironmentVariable("LMC_TERMINATION_TEST_APP"));
    if(QByteArray(argv[1])=="/diagnostics-observer") return TerminationDiagnostics::runObserver(argc,argv);
    const QString appName=QCoreApplication::applicationName();
    QCoreApplication app(argc,argv);
    app.setApplicationName(appName);
    TerminationDiagnostics::start(true);
    const QString id=TerminationDiagnostics::snapshot().value("runs").toArray().first().toObject().value("session").toString();
    std::printf("SESSION=%s\n",id.toUtf8().constData()); std::fflush(stdout);
    QTimer check;
    QObject::connect(&check,&QTimer::timeout,&app,[&] {
      QFile status(TerminationDiagnostics::directory()+"/"+id+".observer.json");
      if(!status.open(QIODevice::ReadOnly) || QJsonDocument::fromJson(status.readAll()).object().value("status").toString()!="프로세스 종료 관측 중") return;
      if(argc>2 && QByteArray(argv[2])=="forced") TerminateProcess(GetCurrentProcess(),0xC0000005);
      TerminationDiagnostics::finish(0); app.quit();
    });
    check.start(100);
    QTimer::singleShot(15000,&app,[&] { app.exit(5); });
    return app.exec();
  }
#endif
  QCoreApplication app(argc,argv);
  TstTerminationDiagnostics test;
  return QTest::qExec(&test,argc,argv);
}
#include "tst_terminationdiagnostics.moc"
