// SPDX-License-Identifier: GPL-3.0-or-later
#include "admincredentials.h"
#include "core/settings.h"
#include <QJsonDocument>
#include <QJsonObject>
#include <QCryptographicHash>
#ifdef Q_OS_WIN
#include <windows.h>
#include <wincrypt.h>
#endif
namespace {
QString key(const QString& peer) {
  return "Management/TargetPassword/"+QString::fromLatin1(QCryptographicHash::hash(peer.toUtf8(),QCryptographicHash::Sha256).toHex());
}
}
QByteArray AdminCredentials::protect(const QByteArray& plain) {
  if(plain.isEmpty() || plain.size()>8192)return {};
#ifdef Q_OS_WIN
  DATA_BLOB input{DWORD(plain.size()),reinterpret_cast<BYTE*>(const_cast<char*>(plain.constData()))},output{};
  if(!CryptProtectData(&input,L"LAN Messenger administrator credential",nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&output))return {};
  QByteArray result(reinterpret_cast<char*>(output.pbData),int(output.cbData));
  SecureZeroMemory(output.pbData,output.cbData);LocalFree(output.pbData);return result;
#else
  return {}; // Persisting plaintext passwords is never a fallback.
#endif
}
QByteArray AdminCredentials::unprotect(const QByteArray& cipher) {
  if(cipher.isEmpty() || cipher.size()>16384)return {};
#ifdef Q_OS_WIN
  DATA_BLOB input{DWORD(cipher.size()),reinterpret_cast<BYTE*>(const_cast<char*>(cipher.constData()))},output{};
  if(!CryptUnprotectData(&input,nullptr,nullptr,nullptr,nullptr,CRYPTPROTECT_UI_FORBIDDEN,&output))return {};
  QByteArray result(reinterpret_cast<char*>(output.pbData),int(output.cbData));
  SecureZeroMemory(output.pbData,output.cbData);LocalFree(output.pbData);return result;
#else
  return {};
#endif
}
bool AdminCredentials::remember(const QString& peer,const QString& password) {
  if(peer.isEmpty() || peer.size()>128 || password.isEmpty() || password.size()>1024)return false;
  auto bytes=QJsonDocument(QJsonObject{{"peer",peer},{"password",password}}).toJson(QJsonDocument::Compact);
  const auto cipher=protect(bytes);bytes.fill(0);if(cipher.isEmpty())return false;
  lmcSettings settings;settings.setValue(key(peer),cipher);settings.sync();return settings.status()==QSettings::NoError;
}
QString AdminCredentials::recall(const QString& peer) {
  if(peer.isEmpty() || peer.size()>128)return {};
  lmcSettings settings;auto bytes=unprotect(settings.value(key(peer)).toByteArray());
  const auto data=QJsonDocument::fromJson(bytes).object();bytes.fill(0);
  if(data.value("peer").toString()!=peer)return {};
  const auto password=data.value("password").toString();return password.size()<=1024?password:QString();
}
bool AdminCredentials::usedByOtherPeer(const QString& peer,const QString& password){
  lmcSettings s;s.beginGroup("Management/TargetPassword");
  for(const auto& name:s.childKeys()){
    auto bytes=unprotect(s.value(name).toByteArray());const auto data=QJsonDocument::fromJson(bytes).object();bytes.fill(0);
    if(data.value("peer").toString()!=peer && data.value("password").toString()==password)return true;
  }
  return false;
}
void AdminCredentials::forget(const QString& peer) {
  lmcSettings settings;settings.remove(key(peer));settings.sync();
}
