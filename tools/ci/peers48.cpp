// SPDX-License-Identifier: GPL-3.0-or-later
#include <QtTest>
#include <QStandardPaths>
#include <QProcess>
#include "network/network.h"
#include "messaging/messaging.h"
#include "messaging/rosterfile.h"
#include "core/settings.h"
#include <memory>
#include <QTableWidget>
#include "security/managementdialog.h"
#include "gui/main/mainwindow.h"
#include "gui/contacts/usertreewidget.h"
class PublishedPeers : public QObject {
    Q_OBJECT
private slots:
    void models() {
        QTemporaryDir temp;
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,temp.path());
        QStandardPaths::setTestModeEnabled(true);
        lmcMainWindow window;
        ManagementDialog admin(nullptr,[]{return QStringList{"192.168.10.212"};});
        auto* rows=admin.findChild<QTableWidget*>("managementPeers");
        auto* tree=window.findChild<lmcUserTreeWidget*>("tvUserList");
        QVERIFY(rows && tree);
        QList<Group> groups{Group("AAA111","LabFirst"),Group("BBB222","LabSecond"),Group(GRP_DEFAULT_ID,GRP_DEFAULT)};
        QList<User> users;
        for(int i=1;i<=3;++i){
            QString k=QString::number(i);
            users.append(User("LabPeer"+k,"","192.168.10.5"+k,"OnlineLab"+k,statusCode[0],groups[i-1].id,-1,"","","7"));
        }
        window.rebuildContacts(groups,users);
        admin.setPeers(users);
        auto* first=tree->topLevelItem(0)->child(0);
        auto* third=tree->topLevelItem(2)->child(0);
        QVERIFY(first && third);
        int resets=0, unrelated=0;
        connect(tree->model(),&QAbstractItemModel::modelReset,this,[&]{++resets;});
        connect(tree->model(),&QAbstractItemModel::rowsAboutToBeRemoved,this,[&](const QModelIndex& p,int a,int b){
            if(!p.isValid() || p.row()!=1 || a!=0 || b!=0)++unrelated;
        });
        for(int cycle=0;cycle<5;++cycle){
            for(bool active:{false,true}){
                auto current=users;
                if(active){window.addUser(&users[1],true);window.addUser(&users[1],true);}
                else{current.removeAt(1);window.removeUser(&users[1].id);window.removeUser(&users[1].id);}
                admin.setPeers(current);
                QCOMPARE(rows->rowCount(),int(current.size()));
                for(int i=0;i<current.size();++i) QCOMPARE(rows->item(i,0)->text(),current[i].name);
                QCOMPARE(tree->topLevelItem(0)->child(0),first);
                QCOMPARE(tree->topLevelItem(2)->child(0),third);
                QCOMPARE(tree->topLevelItem(1)->childCount(),int(active));
                if(active) QCOMPARE(tree->topLevelItem(1)->child(0)->text(0),users[1].name);
                QVERIFY(!window.rosterDiagnostics(current).value("목록 불일치").toBool());
            }
        }
        QCOMPARE(resets,0);QCOMPARE(unrelated,0);
        qInfo()<<"PASS model cycles=5 retained both rows, no tree reset, admin rows 3/2/3";
    }
    void releasedClient() {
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
        const auto launch=[&](int i,int port){
            cfg.setValue(IDS_TCPPORT,QString::number(port));cfg.sync();
            auto p=std::make_unique<lmcMessaging>();
            XmlMessage init;p->init(&init);
            p->localUser->id="LabPeer"+QString::number(i);
            p->localUser->name="OnlineLab"+QString::number(i);
            p->findChild<lmcNetwork*>()->setLocalId(&p->localUser->id);
            p->start();return p;
        };
        auto one=launch(1,48521),two=launch(2,48522),three=launch(3,48523);
        for(auto* p:{one.get(),two.get(),three.get()}) {
            p->findChild<lmcUdpNetwork*>()->blockSignals(true);
            QVERIFY(p->isConnected() && p->canReceive());
        }
        QTest::qWait(4000);
        for(auto* p:{one.get(),two.get(),three.get()}) p->findChild<lmcUdpNetwork*>()->blockSignals(false);
        QSettings installed(qEnvironmentVariable("APPDATA")+"/LAN Messenger/LAN Messenger.ini",QSettings::IniFormat);
        installed.setValue("AutoShow",true);installed.sync();
        QProcess client,monitor;
        auto env=QProcessEnvironment::systemEnvironment();
        for(const auto& k:{"QT_PLUGIN_PATH","QT_QPA_PLATFORM","QT_QPA_PLATFORM_PLUGIN_PATH"})env.remove(k);
        env.insert("QT_ACCESSIBILITY","1");
        client.setProcessEnvironment(env);
        client.start(exe,QStringList{"/silent","/udpport=48381"});
        QVERIFY(client.waitForStarted());
        QTest::qWait(5500);
        QVERIFY(client.state()==QProcess::Running);
        QProcess restore;restore.setProcessEnvironment(env);restore.start(exe,QStringList{});
        monitor.setProcessChannelMode(QProcess::MergedChannels);
        monitor.start("powershell.exe",QStringList{"-NoProfile","-ExecutionPolicy","Bypass","-File",qEnvironmentVariable("TEST_MONITOR"),QString::number(client.processId())});
        QVERIFY(monitor.waitForStarted());
        QString host;
        for(auto user:one->visibleContacts())if(!user.id.startsWith("LabPeer"))host=user.id;
        const auto ready=[&]{
            for(auto user:one->visibleContacts())if(!user.id.startsWith("LabPeer"))host=user.id;
            return !host.isEmpty() && one->isPeerReady(&host) && three->isPeerReady(&host) && two->isPeerReady(&host);
        };
        QTRY_VERIFY_WITH_TIMEOUT(ready(),80000);
        int lost=0,missing=0,duplicates=0,samples=0,errors=0;
        for(auto* p:{one.get(),three.get()})connect(p->findChild<lmcNetwork*>(),&lmcNetwork::connectionLost,&monitor,[&](QString* id){if(*id==host)++lost;});
        bool armed=false;
        const auto observe=[&](bool active,int limit){
            int stable=0;
            QElapsedTimer timer;timer.start();
            while(timer.elapsed()<limit){
                QTest::qWait(50);
                if(!one->isPeerReady(&host) || !three->isPeerReady(&host))++lost;
                while(monitor.canReadLine()){
                    auto s=QString::fromLocal8Bit(monitor.readLine()).trimmed();
                    if(!s.startsWith("UI")){if(errors++<22)qInfo().noquote()<<s;continue;}
                    const bool others=s.count("OnlineLab1")==1 && s.count("OnlineLab3")==1;
                    const auto n=s.count("OnlineLab2");
                    if(armed){++samples;if(!others)++missing;if(n>1)++duplicates;}
                    const bool group=s.contains("LabSecond|OnlineLab2");
                    if(others && n==int(active) && (!active || (group && two->isPeerReady(&host))))++stable;else stable=0;
                }
                if(stable>=12){
                    qInfo()<<"PASS UI active"<<active<<"12 consecutive samples, elapsed ms"<<timer.elapsed();
                    return true;
                }
            }
            qInfo()<<"UI timeout"<<monitor.state()<<"sessions"<<lost<<"samples"<<samples;
            return false;
        };
        QVERIFY(observe(true,30000));armed=true;
        for(int round=1;round<=3;++round){
            two->stop();QTest::qWait(300);two.reset();
            QVERIFY(observe(false,30000));
            QTest::qWait(1800);
            two=launch(2,48523+round);
            QVERIFY(observe(true,85000));
            RosterFile file;QVERIFY(file.read(path,false));
            QCOMPARE(file.assignments.value("LabPeer2"),QString("BBB222"));
            QCOMPARE(file.assignments.value("LabPeer1"),QString("AAA111"));
            QCOMPARE(file.assignments.value("LabPeer3"),QString(GRP_DEFAULT_ID));
            qInfo()<<"PASS round"<<round<<"samples"<<samples<<"missing"<<missing<<"duplicates"<<duplicates<<"session losses"<<lost;
        }
        QCOMPARE(missing,0);QCOMPARE(duplicates,0);QCOMPARE(lost,0);
        QProcess quit;quit.setProcessEnvironment(env);quit.start(exe,QStringList{"/silent","/term","/quit"});
        QVERIFY(quit.waitForFinished(15000));
        QVERIFY(client.waitForFinished(15000) || client.state()==QProcess::NotRunning);
        monitor.waitForFinished(5000);
        one->stop();two->stop();three->stop();
    }
};
QTEST_MAIN(PublishedPeers)
#include "tst_networkrecovery.moc"
