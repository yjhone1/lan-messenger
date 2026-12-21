// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <QJsonObject>
#include <QByteArray>
namespace ManagementAccess {
QString deviceId();
QByteArray publicKey();
QString fingerprint(const QByteArray& publicKey);
QByteArray envelope(const QByteArray& context, const QJsonObject& command);
bool verify(const QByteArray& context, const QByteArray& envelope, QJsonObject* command, QString* controller);
bool trustedController(const QString& controller);
QString role(const QString& controller);
bool setRole(const QString& controller, const QString& role);
QJsonObject controllers();
bool readOperation(const QString& operation);
bool permitted(const QString& role, const QString& operation);
bool permittedAction(const QString& role, const QString& action);
} // namespace ManagementAccess
