// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef ADMINAUTH_H
#define ADMINAUTH_H
#include <QByteArray>
#include <QJsonObject>
#include <QMap>
#include <QString>
#include <functional>

class AdminAuth {
public:
  explicit AdminAuth(std::function<qint64()> clock = {});
  static bool configured();
  static bool verifyLocalPassword(const QString& password);
  static bool setPassword(const QString& password, const QString& currentPassword = {});
  static QString generatePassword();
  static bool passwordAcceptable(const QString& password);
  static bool needsProvisioning();
  static bool prepareController();
  static QString installationCode();
  static bool completeProvisioning(const QString& password, const QString& controller);
  void invalidate();
  static bool initializeManagedPassword(bool replaceExisting = false);
  static bool replaceManagedPassword(const QString& password);
  static QString managedPassword();
  static QByteArray derive(const QString& password, const QByteArray& salt);
  static QByteArray context(const QString& requester, const QString& target,
                            const QString& action, const QString& nonce);
  static QByteArray proof(const QByteArray& key, const QByteArray& context);
  static QByteArray seal(const QByteArray& key, const QByteArray& context, const QByteArray& plain);
  static QByteArray open(const QByteArray& key, const QByteArray& context, const QByteArray& packet);

  QJsonObject challenge(const QString& requester, const QString& target, const QString& action);
  // Consumes a challenge on both success and failure. Never accepts unsolicited or replayed proofs.
  bool authorize(const QString& requester, const QString& target, const QString& action,
                 const QString& nonce, const QByteArray& suppliedProof, QByteArray* key = nullptr);
private:
  struct Pending { QString requester, target, action; qint64 expires; QByteArray key; };
  QMap<QString, Pending> m_pending;
  QMap<QString, qint64> m_retryAfter;
  std::function<qint64()> m_clock;
};
#endif
