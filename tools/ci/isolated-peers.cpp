// SPDX-License-Identifier: GPL-3.0-or-later
#include <QtTest>
#include <QStandardPaths>
#include <QProcess>
#include "network/network.h"
#include "messaging/messaging.h"
#include "messaging/rosterfile.h"
#include "core/settings.h"
class PublishedPeers : public QObject {
    Q_OBJECT
private slots:
    void latePeers() {
        QVERIFY(qEnvironmentVariable("LMC_RUNNER")=="github-hosted");
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,tmp.path());
        QStandardPaths::setTestModeEnabled(true);
        const auto path=qEnvironmentVariable("TEST_ROSTER");
        const auto exe=qEnvironmentVariable("TEST_EXE");
        QVERIFY(!path.isEmpty() && !exe.isEmpty());
        lmcSettings cfg;
        cfg.setValue(IDS_UDPPORT,48381);
        cfg.setValue(IDS_TCPPORT,"0");
        cfg.sync();
        lmcMessaging one,two,three;
        int n=0;
        for (auto *p : {&one,&two,&three}) {
            cfg.setValue(IDS_TCPPORT,QString::number(48521+n));
            cfg.sync();
            XmlMessage init;
            p->init(&init);
            const auto i=QString::number(++n);
            p->localUser->id="LabPeer"+i;
            p->localUser->name="OnlineLab"+i;
            p->findChild<lmcNetwork*>()->setLocalId(&p->localUser->id);
            p->start();
            p->findChild<lmcUdpNetwork*>()->blockSignals(true);
            QVERIFY(p->isConnected() && p->canReceive());
        }
        QTest::qWait(4000);
        one.findChild<lmcUdpNetwork*>()->blockSignals(false);
        QProcess client;
        auto env=QProcessEnvironment::systemEnvironment();
        env.remove("QT_PLUGIN_PATH");
        env.remove("QT_QPA_PLATFORM");
        env.remove("QT_QPA_PLATFORM_PLUGIN_PATH");
        client.setProcessEnvironment(env);
        client.start(exe,QStringList{"/silent","/udpport=48381"});
        QVERIFY(client.waitForStarted());
        const auto seen=[&](int i){
            RosterFile file;
            const auto index=QString::number(i);
            return file.read(path,false) && file.names.value("LabPeer"+index)=="OnlineLab"+index;
        };
        QTRY_VERIFY_WITH_TIMEOUT(seen(1),25000);
        QTRY_VERIFY_WITH_TIMEOUT(!one.visibleContacts().isEmpty(),5000);
        const auto host=one.visibleContacts().first().id;
        int lost=0;
        connect(one.findChild<lmcNetwork*>(),&lmcNetwork::connectionLost,this,[&](QString* id){ if(*id==host)++lost; });
        QTest::qWait(15000);
        QVERIFY(!seen(2) && !seen(3));
        qInfo()<<"PASS first peer visible, late peers not yet recorded";
        two.findChild<lmcUdpNetwork*>()->blockSignals(false);
        three.findChild<lmcUdpNetwork*>()->blockSignals(false);
        QElapsedTimer timer;timer.start();
        QTRY_VERIFY_WITH_TIMEOUT(seen(2) && seen(3),85000);
        qInfo()<<"PASS late peers discovered after ms"<<timer.elapsed();
        RosterFile roster;
        QVERIFY(roster.read(path,false));
        QCOMPARE(roster.assignments.value("LabPeer1"),QString("AAA111"));
        QCOMPARE(roster.assignments.value("LabPeer2"),QString("BBB222"));
        QCOMPARE(roster.assignments.value("LabPeer3"),QString(GRP_DEFAULT_ID));
        for(auto* p:{&one,&two,&three}) {
            auto id=host;
            QVERIFY(p->isPeerReady(&id));
        }
        QCOMPARE(lost,0);
        qInfo()<<"PASS three peer sessions, new and prior group assignments, no first peer disconnect";
        QCOMPARE(QProcess::execute(exe,QStringList{"/silent","/term","/quit"}),0);
        QVERIFY(client.waitForFinished(15000) || client.state()==QProcess::NotRunning);
        one.stop();two.stop();three.stop();
    }
};
QTEST_MAIN(PublishedPeers)
#include "tst_networkrecovery.moc"
