// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef AGENTADMINISTRATION_H
#define AGENTADMINISTRATION_H
#include "adminauth.h"
#include <functional>
// Returns an authenticated, encrypted response; empty on authentication failure.
QByteArray administerAgents(AdminAuth& auth, const QString& requester, const QString& target,
    const QString& action, const QString& nonce, const QByteArray& proof, const QByteArray& payload, const std::function<bool(const QByteArray&)>& gate = {});
#endif
