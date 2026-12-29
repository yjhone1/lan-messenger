// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <QJsonObject>
namespace CrashDump {
void install(const QString& diagnostics);
QJsonObject status(const QString& diagnostics);
}
