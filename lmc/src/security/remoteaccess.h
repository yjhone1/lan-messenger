// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <QHostAddress>
namespace RemoteAccess {
bool allowedAddress(const QHostAddress& address);
bool allowedConnection(const QHostAddress& local, const QHostAddress& peer);
bool allowedAdministratorConnection(const QHostAddress& local, const QHostAddress& peer);
bool activeLocalAddress(const QHostAddress& address);
bool hasLocalNetwork();
}
