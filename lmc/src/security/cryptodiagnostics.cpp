// SPDX-License-Identifier: GPL-3.0-or-later
#include "cryptodiagnostics.h"
#include <QSslSocket>
#include <QtGlobal>
#include <openssl/crypto.h>
#include <openssl/opensslv.h>

QJsonObject cryptoDiagnostics() {
#if OPENSSL_VERSION_NUMBER < 0x10100000L
  const char* runtime = SSLeay_version(SSLEAY_VERSION);
#else
  const char* runtime = OpenSSL_version(OPENSSL_VERSION);
#endif
  const auto available = [](const QString& value) {
    return value.isEmpty() ? QStringLiteral("확인 불가") : value;
  };
  return {{"OpenSSL 빌드 버전", QString::fromLatin1(OPENSSL_VERSION_TEXT)},
      {"OpenSSL 실행 버전", available(QString::fromLatin1(runtime ? runtime : ""))},
      {"Qt 빌드 버전", QString::fromLatin1(QT_VERSION_STR)},
      {"Qt 실행 버전", QString::fromLatin1(qVersion())},
      {"Qt TLS 지원", QSslSocket::supportsSsl()},
      {"Qt TLS용 OpenSSL 빌드 버전", available(QSslSocket::sslLibraryBuildVersionString())},
      {"Qt TLS용 실행 라이브러리 버전", available(QSslSocket::sslLibraryVersionString())},
      {"안내", QStringLiteral("메신저 암호화에 사용하는 OpenSSL과 Qt TLS용 라이브러리는 다를 수 있습니다. OpenSSL 버전은 TLS 연결 규약 버전과 별개이며, 버전 차이만으로 통신 오류 원인을 확정할 수 없습니다.")}};
}
