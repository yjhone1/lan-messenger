// SPDX-License-Identifier: GPL-3.0-or-later
#include "adminviewsession.h"
#include <QNetworkInterface>
#include <QTimer>
#include <QDateTime>
#include <QFileDialog>
#include <QFileInfo>
#include <QJsonDocument>
#include <QMessageBox>
#include <QSaveFile>
#include <chrono>

AdminViewSession::AdminViewSession(QObject* parent, AddressProvider addresses, Clock clock)
    : QObject(parent), m_addresses(std::move(addresses)), m_expiry(new QTimer(this)) {
  m_clock = clock ? std::move(clock) : Clock([] {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
  });
  if(!m_addresses) m_addresses = [] {
    QStringList values;
    for(const auto& adapter : QNetworkInterface::allInterfaces()) {
      if(!(adapter.flags() & QNetworkInterface::IsUp) || !(adapter.flags() & QNetworkInterface::IsRunning) ||
          (adapter.flags() & QNetworkInterface::IsLoopBack)) continue;
      for(const auto& entry : adapter.addressEntries()) values << entry.ip().toString();
    }
    return values;
  };
  m_expiry->setObjectName("adminViewExpiry");
  m_expiry->setSingleShot(true);
  connect(m_expiry, &QTimer::timeout, this, &AdminViewSession::refresh);
  auto* poll = new QTimer(this);
  poll->setInterval(1000);
  connect(poll, &QTimer::timeout, this, &AdminViewSession::refresh);
  poll->start();
  m_designated = designated();
}
bool AdminViewSession::designatedAddress(const QStringList& addresses) {
  return addresses.contains(QStringLiteral("192.168.10.212"));
}
bool AdminViewSession::designated() const { return designatedAddress(m_addresses()); }
bool AdminViewSession::canSave() const {
  const auto age=m_clock()-m_started;
  return m_active && designated() && (m_maximumDuration<=0 || (age>=0 && age<m_maximumDuration)) && (!m_hasParentSession || (m_parentSession && m_parentSession->canSave()));
}
void AdminViewSession::begin() {
  ++m_generation;
  m_active = true; m_started = m_clock(); m_expiry->stop(); refresh();
  emit availabilityChanged();
}
void AdminViewSession::clear() {
  ++m_generation;
  m_active = false; m_expiry->stop(); emit availabilityChanged();
}
void AdminViewSession::refresh() {
  const bool special = designated();
  if(m_designated != special) { m_designated = special; emit availabilityChanged(); }
  if(!m_active) return;
  if(special && m_maximumDuration<=0) { m_expiry->stop(); return; }
  const qint64 remaining = (special?m_maximumDuration:60000) - (m_clock() - m_started);
  if(remaining <= 0) {
    clear(); emit expired();
  } else if(!m_expiry->isActive()) m_expiry->start(int(remaining));
}

void saveAdminView(QWidget* parent, AdminViewSession* session, const QString& html, QJsonObject data) {
  if(!session->canSave()) return;
  const quint64 generation = session->generation();
  QString filter = QObject::tr("HTML 보고서 (*.html)");
  QString path = QFileDialog::getSaveFileName(parent, QObject::tr("관리자 조회 결과 저장"),
      "관리자조회_" + QDateTime::currentDateTime().toString("yyyyMMdd_HHmmss") + ".html",
      filter + ";;" + QObject::tr("JSON 원문 (*.json)"), &filter, QFileDialog::DontUseNativeDialog);
  if(path.isEmpty()) return;
  // Recheck the viewing PC after the file dialog (address may have changed).
  if(!session->canSave() || session->generation() != generation) {
    QMessageBox::warning(parent, QObject::tr("저장 불가"), QObject::tr("192.168.10.212 조회 PC에서 인증된 결과만 저장할 수 있습니다.")); return;
  }
  const bool json = filter.contains("*.json");
  if(QFileInfo(path).suffix().isEmpty()) {
    path += json ? ".json" : ".html";
    if(QFileInfo::exists(path) && QMessageBox::question(parent, QObject::tr("덮어쓰기 확인"),
        QObject::tr("이미 있는 파일을 덮어쓰시겠습니까?")) != QMessageBox::Yes) return;
  }
  if(!session->canSave() || session->generation() != generation) return;
  const QByteArray bytes = json ? QJsonDocument(data).toJson(QJsonDocument::Indented) : html.toUtf8();
  QSaveFile file(path);
  if(!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
    QMessageBox::warning(parent, QObject::tr("저장 실패"), file.errorString());
  else QMessageBox::information(parent, QObject::tr("저장 완료"), QObject::tr("조회 결과를 저장했습니다.\n%1").arg(path));
}

bool AdminViewSession::isDesignatedPc() { AdminViewSession session; return session.designated(); }
