// SPDX-License-Identifier: GPL-3.0-or-later
#include "managementaccess.h"
#include "core/settings.h"
#include <QJsonDocument>
#include <QCryptographicHash>
#include <QMutex>
#include <QMutexLocker>
#include <QUuid>
#include <QFile>
#include <QRegularExpression>
#include <openssl/evp.h>
#ifdef Q_OS_WIN
#include <windows.h>
#include <wincrypt.h>
#endif
namespace {
QMutex mutex;
QByteArray protect(const QByteArray& input, bool encode) {
#ifdef Q_OS_WIN
  DATA_BLOB source{DWORD(input.size()), reinterpret_cast<BYTE*>(const_cast<char*>(input.constData()))}, output{};
  const BOOL ok = encode ? CryptProtectData(&source, L"LAN Messenger management key", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output)
                         : CryptUnprotectData(&source, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output);
  if(!ok)
    return {};
  QByteArray bytes(reinterpret_cast<char*>(output.pbData), int(output.cbData));
  LocalFree(output.pbData);
  return bytes;
#else
  Q_UNUSED(encode);
  return input;
#endif
}
QByteArray privateKey() {
  QMutexLocker lock(&mutex);
  lmcSettings settings;
  auto stored = settings.value("Management/ControllerKey").toByteArray();
  if(!stored.isEmpty())
    return protect(stored, false);
  EVP_PKEY_CTX* context = EVP_PKEY_CTX_new_id(EVP_PKEY_ED25519, nullptr);
  EVP_PKEY* key = nullptr;
  if(!context)
    return {};
  const bool ok = EVP_PKEY_keygen_init(context) == 1 && EVP_PKEY_keygen(context, &key) == 1;
  EVP_PKEY_CTX_free(context);
  if(!ok) {
    EVP_PKEY_free(key);
    return {};
  }
  QByteArray bytes(32, 0);
  size_t size = 32;
  const bool exported = EVP_PKEY_get_raw_private_key(key, reinterpret_cast<unsigned char*>(bytes.data()), &size) == 1;
  EVP_PKEY_free(key);
  if(!exported || size != 32)
    return {};
  const auto encrypted = protect(bytes, true);
  if(encrypted.isEmpty())
    return {};
  settings.setValue("Management/ControllerKey", encrypted);
  settings.sync();
#ifndef Q_OS_WIN
  QFile::setPermissions(settings.fileName(), QFile::ReadOwner | QFile::WriteOwner);
#endif
  if(settings.status() != QSettings::NoError) {
    bytes.fill(0);
    return {};
  }
  return bytes;
}
bool validFingerprint(const QString& value) {
  return QRegularExpression("^[a-f0-9]{64}$").match(value).hasMatch();
}
} // namespace
QString ManagementAccess::deviceId() {
  QMutexLocker lock(&mutex);
  lmcSettings settings;
  QString id = settings.value("Management/DeviceId").toString();
  if(QUuid(id).isNull()) {
    id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    settings.setValue("Management/DeviceId", id);
    settings.sync();
  }
  return settings.status() == QSettings::NoError ? id : QString();
}
QByteArray ManagementAccess::publicKey() {
  auto bytes = privateKey();
  if(bytes.size() != 32)
    return {};
  EVP_PKEY* key = EVP_PKEY_new_raw_private_key(EVP_PKEY_ED25519, nullptr, reinterpret_cast<const unsigned char*>(bytes.constData()), 32);
  bytes.fill(0);
  if(!key)
    return {};
  QByteArray output(32, 0);
  size_t size = 32;
  const bool ok = EVP_PKEY_get_raw_public_key(key, reinterpret_cast<unsigned char*>(output.data()), &size) == 1;
  EVP_PKEY_free(key);
  return ok && size == 32 ? output : QByteArray();
}
QString ManagementAccess::fingerprint(const QByteArray& key) {
  return key.size() == 32 ? QString::fromLatin1(QCryptographicHash::hash(key, QCryptographicHash::Sha256).toHex()) : QString();
}
QByteArray ManagementAccess::envelope(const QByteArray& context, const QJsonObject& command) {
  const auto body = QJsonDocument(command).toJson(QJsonDocument::Compact);
  if(body.size() > 8192)
    return {};
  auto bytes = privateKey();
  const auto pub = publicKey();
  if(bytes.size() != 32 || pub.size() != 32)
    return {};
  EVP_PKEY* key = EVP_PKEY_new_raw_private_key(EVP_PKEY_ED25519, nullptr, reinterpret_cast<const unsigned char*>(bytes.constData()), 32);
  bytes.fill(0);
  EVP_MD_CTX* md = EVP_MD_CTX_new();
  QByteArray signature(64, 0), data = context + body;
  size_t size = 64;
  const bool ok = key && md && EVP_DigestSignInit(md, nullptr, nullptr, nullptr, key) == 1 && EVP_DigestSign(md, reinterpret_cast<unsigned char*>(signature.data()), &size, reinterpret_cast<const unsigned char*>(data.constData()), size_t(data.size())) == 1;
  EVP_MD_CTX_free(md);
  EVP_PKEY_free(key);
  if(!ok || size != 64)
    return {};
  return QJsonDocument(QJsonObject{{"publicKey", QString::fromLatin1(pub.toHex())}, {"signature", QString::fromLatin1(signature.toHex())}, {"command", QString::fromLatin1(body.toBase64())}}).toJson(QJsonDocument::Compact);
}
bool ManagementAccess::verify(const QByteArray& context, const QByteArray& packet, QJsonObject* command, QString* controller) {
  if(packet.size() > 16000 || !command || !controller)
    return false;
  const auto object = QJsonDocument::fromJson(packet).object();
  const auto pub = QByteArray::fromHex(object.value("publicKey").toString().toLatin1()), sig = QByteArray::fromHex(object.value("signature").toString().toLatin1());
  const auto body = QByteArray::fromBase64(object.value("command").toString().toLatin1());
  if(pub.size() != 32 || sig.size() != 64 || body.size() > 8192)
    return false;
  EVP_PKEY* key = EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, nullptr, reinterpret_cast<const unsigned char*>(pub.constData()), 32);
  EVP_MD_CTX* md = EVP_MD_CTX_new();
  const auto data = context + body;
  const bool ok = key && md && EVP_DigestVerifyInit(md, nullptr, nullptr, nullptr, key) == 1 && EVP_DigestVerify(md, reinterpret_cast<const unsigned char*>(sig.constData()), 64, reinterpret_cast<const unsigned char*>(data.constData()), size_t(data.size())) == 1;
  EVP_MD_CTX_free(md);
  EVP_PKEY_free(key);
  if(!ok)
    return false;
  *command = QJsonDocument::fromJson(body).object();
  *controller = fingerprint(pub);
  return !command->isEmpty();
}
QJsonObject ManagementAccess::controllers() {
  lmcSettings settings;
  return QJsonDocument::fromJson(settings.value("Management/Controllers").toByteArray()).object();
}
bool ManagementAccess::trustedController(const QString& controller){
  lmcSettings s;return validFingerprint(controller) && !s.value("Security/NeedsProvisioning",true).toBool() && s.value("Security/TrustedManagementController").toString()==controller;
}
QString ManagementAccess::role(const QString& controller) {
  return controllers().value(controller).toString();
}
bool ManagementAccess::setRole(const QString& controller, const QString& value) {
  if(!validFingerprint(controller) || (value != "read" && value != "write" && !value.isEmpty()))
    return false;
  auto list = controllers();
  if(value.isEmpty())
    list.remove(controller);
  else {
    if(!list.contains(controller) && list.size() >= 64)
      return false;
    list[controller] = value;
  }
  lmcSettings settings;
  settings.setValue("Management/Controllers", QJsonDocument(list).toJson(QJsonDocument::Compact));
  settings.sync();
  return settings.status() == QSettings::NoError;
}
bool ManagementAccess::readOperation(const QString& op) {
  return QStringList{"health", "processes", "services", "audit", "updates", "agent-scan", "credential-read"}.contains(op);
}
bool ManagementAccess::permitted(const QString& value, const QString& op) {
  if(readOperation(op))
    return value == "read" || value == "write";
  return value == "write" && QStringList{"kill", "service-start", "service-stop", "service-restart", "lock", "restart", "shutdown", "cancel-power", "update", "credential-write"}.contains(op);
}
bool ManagementAccess::permittedAction(const QString& value, const QString& action) {
  if(!QStringList{"remote", "diagnostics", "installed-programs", "agents-read", "agents-write"}.contains(action))
    return false;
  return value == "write" || (value == "read" && action != "remote" && action != "agents-write");
}
