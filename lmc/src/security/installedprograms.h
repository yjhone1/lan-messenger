// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef INSTALLEDPROGRAMS_H
#define INSTALLEDPROGRAMS_H
#include "adminauth.h"
#include <QHostAddress>
#include <QJsonArray>
namespace InstalledPrograms {
bool allowedRequester(const QHostAddress& actualAddress);
QByteArray authorize(AdminAuth& auth, const QString& requester, const QString& target,
    const QString& nonce, const QByteArray& proof, const QHostAddress& actualAddress);
QJsonObject boundedSnapshot(const QJsonArray& entries, const QJsonArray& sources, bool truncated = false);
QJsonObject collect();
}
#endif
