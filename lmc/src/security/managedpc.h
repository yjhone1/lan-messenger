// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <QJsonObject>
namespace ManagedPc {
bool protectedServiceName(const QString& name);
QString validate(const QJsonObject& command);
QJsonObject execute(const QJsonObject& command, const QJsonObject& context = {});
QJsonObject parseEvent(const QString& xml);
QJsonObject comparePrograms(const QJsonObject& before, const QJsonObject& after);
bool verifiedInstallerProduct(const QString& path);
bool validInstallerName(const QString& name);
QString installerHash(const QString& path);
} // namespace ManagedPc
