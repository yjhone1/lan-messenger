// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef TERMINATIONDIAGNOSTICS_H
#define TERMINATIONDIAGNOSTICS_H
#include <QJsonObject>
#include <QString>
namespace TerminationDiagnostics {
bool shouldRelaunch(quint32 code,bool cleanExit,bool shuttingDown,int recentAttempts);
// First instance only. The observer is a hidden, non-networked instance of lmc.exe.
void start(bool launchObserver = true);
void finish(int exitCode);
void remoteEvent(const QString& peer, const QString& nonce, const QString& event, quint64 pauseId = 0);
QJsonObject remoteReport(const QString& peer);
void activity(const QString& operation);
QJsonObject stability();
QJsonObject snapshot();
QString directory();
QJsonObject parseWindowsEvent(const QString& xml);
int probeChild(const QByteArray& mode);
QString observerSession();
QJsonObject checkObserver(const QString& id);
int runObserver(int argc, char** argv);
}
#endif
