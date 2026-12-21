// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <QString>
#include <QByteArray>
namespace AdminCredentials {
QByteArray protect(const QByteArray& plain);
QByteArray unprotect(const QByteArray& cipher);
bool remember(const QString& peer, const QString& password);
QString recall(const QString& peer);
bool usedByOtherPeer(const QString& peer,const QString& password);
void forget(const QString& peer);
}
