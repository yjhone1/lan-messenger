// SPDX-License-Identifier: GPL-3.0-or-later
#include "adminauth.h"
#include "admincredentials.h"
#include "adminaudit.h"
#include <QStringList>
#include "core/settings.h"
#include <QDateTime>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>

namespace {
constexpr int rounds = 200000;
QByteArray randomBytes(int count) {
  QByteArray bytes(count, 0);
  if(RAND_bytes(reinterpret_cast<unsigned char*>(bytes.data()), count) != 1) bytes.clear();
  return bytes;
}
QByteArray setting(const char* name) {
  lmcSettings settings;
  return QByteArray::fromHex(settings.value(QString::fromLatin1(name)).toByteArray());
}
bool equal(const QByteArray& a, const QByteArray& b) {
  return a.size() == 32 && b.size() == 32 && CRYPTO_memcmp(a.constData(), b.constData(), 32) == 0;
}
// Keep OpenSSL 1.0 compatibility without depending on core/crypto.h's context macro.
struct Cipher {
#if OPENSSL_VERSION_NUMBER < 0x10100000L
  EVP_CIPHER_CTX storage;
  EVP_CIPHER_CTX* ptr = &storage;
  Cipher() { EVP_CIPHER_CTX_init(ptr); }
  ~Cipher() { EVP_CIPHER_CTX_cleanup(ptr); }
#else
  EVP_CIPHER_CTX* ptr = EVP_CIPHER_CTX_new();
  ~Cipher() { EVP_CIPHER_CTX_free(ptr); }
#endif
};
}

AdminAuth::AdminAuth(std::function<qint64()> clock) : m_clock(std::move(clock)) {
  if(!m_clock) m_clock = [] { return QDateTime::currentMSecsSinceEpoch(); };
}

bool AdminAuth::configured() {
  return setting("Security/AdminSalt").size() == 16 && setting("Security/AdminVerifier").size() == 32;
}

bool AdminAuth::verifyLocalPassword(const QString& password) {
  return configured() && equal(derive(password, setting("Security/AdminSalt")), setting("Security/AdminVerifier"));
}

QByteArray AdminAuth::derive(const QString& password, const QByteArray& salt) {
  if(salt.size() != 16 || password.size() > 1024) return {};
  QByteArray utf8 = password.toUtf8(), key(32, 0);
  const int ok = PKCS5_PBKDF2_HMAC(utf8.constData(), utf8.size(),
      reinterpret_cast<const unsigned char*>(salt.constData()), salt.size(), rounds, EVP_sha256(),
      key.size(), reinterpret_cast<unsigned char*>(key.data()));
  OPENSSL_cleanse(utf8.data(), size_t(utf8.size()));
  return ok == 1 ? key : QByteArray();
}

bool AdminAuth::setPassword(const QString& password, const QString& currentPassword) {
  if(!passwordAcceptable(password)) return false;
  if(configured() && !verifyLocalPassword(currentPassword)) return false;
  const QByteArray salt = randomBytes(16), key = derive(password, salt);
  if(key.size() != 32) return false;
  lmcSettings settings;
  settings.setValue("Security/AdminSalt", salt.toHex());
  settings.setValue("Security/AdminVerifier", key.toHex());
  settings.sync();
#ifndef Q_OS_WIN
  QFile::setPermissions(settings.fileName(), QFile::ReadOwner | QFile::WriteOwner);
#endif
  return settings.status() == QSettings::NoError;
}

QByteArray AdminAuth::context(const QString& requester, const QString& target,
                            const QString& action, const QString& nonce) {
  return QJsonDocument(QJsonArray{"LMC-ADMIN-1", requester, target, action, nonce}).toJson(QJsonDocument::Compact);
}

QByteArray AdminAuth::proof(const QByteArray& key, const QByteArray& data) {
  if(key.size() != 32) return {};
  QByteArray output(32, 0);
  unsigned int size = 0;
  if(!HMAC(EVP_sha256(), key.constData(), key.size(), reinterpret_cast<const unsigned char*>(data.constData()),
      size_t(data.size()), reinterpret_cast<unsigned char*>(output.data()), &size) || size != 32) return {};
  return output;
}

QJsonObject AdminAuth::challenge(const QString& requester, const QString& target, const QString& action) {
  const qint64 now = m_clock();
  for(auto it = m_pending.begin(); it != m_pending.end();) {
    if(it->expires <= now) it = m_pending.erase(it); else ++it;
  }
  for(auto it = m_retryAfter.begin(); it != m_retryAfter.end();) {
    if(it.value() <= now) it = m_retryAfter.erase(it); else ++it;
  }
  if(!configured()) return {{"error", "password-not-configured"}};
  {lmcSettings s;if(s.value("Security/NeedsProvisioning",false).toBool()){
    const auto age=now-s.value("Security/BootstrapIssuedUtc",0).toLongLong();
    if(age<0 || age>=1800000)return {{"error","installation-code-expired"}};
  }}
  if(requester.isEmpty() || target.isEmpty() ||
     !QStringList{"remote", "diagnostics", "agents-read", "agents-write", "installed-programs", "management-read", "management-write"}.contains(action))
    return {{"error", "unsupported-request"}};
  if(m_retryAfter.value(requester) > now)
    return {{"error", "retry-wait"}, {"retryAfterMs", double(m_retryAfter.value(requester)-now)}};
  if(m_pending.size() >= 64) return {{"error", "busy"}};
  const QByteArray nonce = randomBytes(24);
  if(nonce.isEmpty()) return {{"error", "random-failed"}};
  const QString id = QString::fromLatin1(nonce.toHex());
  m_pending[id] = {requester, target, action, now + 30000, setting("Security/AdminVerifier")};
  // Successful requests can follow each other within one authenticated console session.
  return {{"nonce", id}, {"salt", QString::fromLatin1(setting("Security/AdminSalt").toHex())}, {"action", action}, {"authorization", "password-source212-v1"}, {"features",QJsonArray{"agent-scan-v1","managed-credentials-v1","managed-security-v2","remote-unattended-v1"}}};
}

bool AdminAuth::authorize(const QString& requester, const QString& target, const QString& action,
                          const QString& nonce, const QByteArray& suppliedProof, QByteArray* key) {
  if(!m_pending.contains(nonce)) { AdminAudit::record("admin-auth","rejected","Missing or consumed challenge"); return false; }
  const Pending pending = m_pending.take(nonce);
  lmcSettings state;const auto age=m_clock()-state.value("Security/BootstrapIssuedUtc",0).toLongLong();
  const bool installationValid=!state.value("Security/NeedsProvisioning",false).toBool() || (age>=0 && age<1800000);
  const bool ok = installationValid && pending.requester == requester && pending.target == target && pending.action == action &&
      pending.expires > m_clock() && equal(pending.key, setting("Security/AdminVerifier")) &&
      equal(proof(pending.key, context(requester, target, action, nonce)), suppliedProof);
  AdminAudit::record("admin-auth",ok?"verified":"rejected", ok?"Password proof verified":"Password proof, expiry, peer, purpose or credential rotation rejected");
  if(ok && key) *key = pending.key;
  if(!ok) m_retryAfter[requester] = m_clock() + 30000;
  return ok;
}

QByteArray AdminAuth::seal(const QByteArray& key, const QByteArray& aad, const QByteArray& plain) {
  if(key.size() != 32 || plain.size() > 256 * 1024) return {};
  QByteArray nonce = randomBytes(12), out(plain.size() + 16, 0), tag(16, 0);
  if(nonce.size() != 12) return {};
  const QByteArray encryptionKey = proof(key, QByteArray("LMC-ADMIN-DIAGNOSTICS-KEY-V1"));
  Cipher c;
  int size = 0, finalSize = 0;
  if(!c.ptr || EVP_EncryptInit_ex(c.ptr, EVP_aes_256_gcm(), nullptr,
      reinterpret_cast<const unsigned char*>(encryptionKey.constData()), reinterpret_cast<const unsigned char*>(nonce.constData())) != 1 ||
     EVP_EncryptUpdate(c.ptr, nullptr, &size, reinterpret_cast<const unsigned char*>(aad.constData()), aad.size()) != 1 ||
     EVP_EncryptUpdate(c.ptr, reinterpret_cast<unsigned char*>(out.data()), &size,
      reinterpret_cast<const unsigned char*>(plain.constData()), plain.size()) != 1 ||
     EVP_EncryptFinal_ex(c.ptr, reinterpret_cast<unsigned char*>(out.data()) + size, &finalSize) != 1 ||
     EVP_CIPHER_CTX_ctrl(c.ptr, EVP_CTRL_GCM_GET_TAG, 16, tag.data()) != 1) return {};
  out.resize(size + finalSize);
  return nonce + out + tag;
}

QByteArray AdminAuth::open(const QByteArray& key, const QByteArray& aad, const QByteArray& packet) {
  if(key.size() != 32 || packet.size() < 28 || packet.size() > 256 * 1024 + 28) return {};
  const QByteArray cipher = packet.mid(12, packet.size() - 28);
  QByteArray out(cipher.size() + 16, 0), tag = packet.right(16);
  const QByteArray encryptionKey = proof(key, QByteArray("LMC-ADMIN-DIAGNOSTICS-KEY-V1"));
  Cipher c;
  int size = 0, finalSize = 0;
  if(!c.ptr || EVP_DecryptInit_ex(c.ptr, EVP_aes_256_gcm(), nullptr,
      reinterpret_cast<const unsigned char*>(encryptionKey.constData()), reinterpret_cast<const unsigned char*>(packet.constData())) != 1 ||
     EVP_DecryptUpdate(c.ptr, nullptr, &size, reinterpret_cast<const unsigned char*>(aad.constData()), aad.size()) != 1 ||
     EVP_DecryptUpdate(c.ptr, reinterpret_cast<unsigned char*>(out.data()), &size,
      reinterpret_cast<const unsigned char*>(cipher.constData()), cipher.size()) != 1 ||
     EVP_CIPHER_CTX_ctrl(c.ptr, EVP_CTRL_GCM_SET_TAG, 16, tag.data()) != 1 ||
     EVP_DecryptFinal_ex(c.ptr, reinterpret_cast<unsigned char*>(out.data()) + size, &finalSize) != 1) return {};
  out.resize(size + finalSize);
  return out;
}

QString AdminAuth::generatePassword(){return QString::fromLatin1(randomBytes(24).toBase64(QByteArray::Base64UrlEncoding|QByteArray::OmitTrailingEquals));}
bool AdminAuth::passwordAcceptable(const QString& password){
  // Historical shared value is retained only to reject and migrate it, never as a login fallback.
  return password.size()>=12 && password.size()<=1024 && !password.trimmed().isEmpty() && password!=QStringLiteral("192.168.10.212");
}
bool AdminAuth::needsProvisioning(){lmcSettings s;return s.value("Security/NeedsProvisioning",true).toBool();}
void AdminAuth::invalidate(){for(auto it=m_pending.begin();it!=m_pending.end();++it)it->key.fill(0);m_pending.clear();}
bool AdminAuth::replaceManagedPassword(const QString& password) {
  if(!passwordAcceptable(password))return false;
  const auto salt=randomBytes(16), verifier=derive(password,salt);
  if(salt.size()!=16 || verifier.size()!=32)return false;
  const auto saved=AdminCredentials::protect(password.toUtf8());
#ifdef Q_OS_WIN
  if(saved.isEmpty())return false;
#endif
  lmcSettings settings;
  settings.setValue("Security/AdminSalt",salt.toHex());settings.setValue("Security/AdminVerifier",verifier.toHex());
  if(saved.isEmpty())settings.remove("Security/ManagedPassword");else settings.setValue("Security/ManagedPassword",saved);
  settings.setValue("Security/ManagedCredentialVersion",2);settings.sync();return settings.status()==QSettings::NoError;
}
bool AdminAuth::initializeManagedPassword(bool replaceExisting) {
  lmcSettings s;
  if(configured() && s.value("Security/ManagedCredentialVersion",0).toInt()>=2)return true;
  if(configured() && !replaceExisting)return true;
  auto code=generatePassword();if(code.isEmpty() || !replaceManagedPassword(code)){code.fill(QChar(0));return false;}code.fill(QChar(0));
  s.setValue("Security/NeedsProvisioning",true);s.setValue("Security/BootstrapIssuedUtc",QDateTime::currentMSecsSinceEpoch());
  s.remove("Security/TrustedManagementController");s.remove("Management/Controllers");s.sync();return s.status()==QSettings::NoError;
}
QString AdminAuth::installationCode(){
  lmcSettings s;if(!needsProvisioning())return {};
  const auto age=QDateTime::currentMSecsSinceEpoch()-s.value("Security/BootstrapIssuedUtc",0).toLongLong();
  if(!configured() || age<0 || age>=1800000){
    auto code=generatePassword();if(code.isEmpty() || !replaceManagedPassword(code))return {};
    s.setValue("Security/NeedsProvisioning",true);s.setValue("Security/BootstrapIssuedUtc",QDateTime::currentMSecsSinceEpoch());s.sync();if(s.status()!=QSettings::NoError)return {};
  }
  return managedPassword();
}
bool AdminAuth::completeProvisioning(const QString& password,const QString& controller){
  lmcSettings s;const auto pinned=s.value("Security/TrustedManagementController").toString();
  if(controller.size()!=64 || controller.contains(QRegularExpression("[^a-f0-9]")) || (!pinned.isEmpty() && pinned!=controller) || verifyLocalPassword(password))return false;
  if(!replaceManagedPassword(password))return false;
  s.setValue("Security/TrustedManagementController",controller);s.setValue("Security/NeedsProvisioning",false);s.remove("Security/BootstrapIssuedUtc");s.sync();return s.status()==QSettings::NoError;
}
bool AdminAuth::prepareController(){
  lmcSettings s;if(s.value("Security/ControllerSecurityVersion",0).toInt()>=2)return true;
  if(s.value("Security/NeedsProvisioning",false).toBool() || verifyLocalPassword(QStringLiteral("192.168.10.212"))){s.remove("Security/AdminSalt");s.remove("Security/AdminVerifier");s.remove("Security/ManagedPassword");}
  s.setValue("Security/NeedsProvisioning",false);s.remove("Security/BootstrapIssuedUtc");s.remove("Management/TargetPassword");s.setValue("Security/ControllerSecurityVersion",2);s.sync();return s.status()==QSettings::NoError;
}
QString AdminAuth::managedPassword() {
  lmcSettings settings;auto bytes=AdminCredentials::unprotect(settings.value("Security/ManagedPassword").toByteArray());
  const auto password=QString::fromUtf8(bytes);bytes.fill(0);
  return verifyLocalPassword(password)?password:QString();
}
