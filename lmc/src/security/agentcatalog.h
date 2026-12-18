// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <QJsonArray>
#include <QStringList>
namespace AgentCatalog {
QStringList executableNames(const QString& text);
QJsonArray entries();
}
