// SPDX-License-Identifier: GPL-3.0-or-later
#include "installedprogramsview.h"
#include <QTableWidget>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>
#include <QJsonArray>
#include <QLineEdit>
#include <atomic>
#include <QTabWidget>
#include <QHBoxLayout>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QDir>
#include <QStandardPaths>
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QMessageBox>
#include "managedpc.h"

InstalledProgramsView::InstalledProgramsView(QWidget* parent, AdminViewSession::AddressProvider addresses)
    : QWidget(parent), m_session(new AdminViewSession(this, std::move(addresses))) {
  auto* layout = new QVBoxLayout(this);
  m_refresh = new QPushButton(tr("대상 PC 관리자 비밀번호로 설치 프로그램 조회"), this);
  m_refresh->setObjectName("installedProgramsRefresh");
  layout->addWidget(m_refresh);
  m_status = new QLabel(tr("192.168.10.212 관리자 PC에서 건별로 조회합니다. 대상 PC도 이 기능을 지원하는 버전이어야 합니다."), this);
  m_status->setTextFormat(Qt::PlainText);
  m_status->setWordWrap(true);
  layout->addWidget(m_status);
  auto* filter = new QLineEdit(this);
  filter->setPlaceholderText(tr("프로그램 이름 검색"));
  layout->addWidget(filter);
  m_table = new QTableWidget(0, 7, this);
  m_table->setObjectName("installedProgramsTable");
  m_table->setHorizontalHeaderLabels({tr("프로그램"), tr("버전"), tr("게시자"), tr("등록 날짜"), tr("대상 범위"), tr("레지스트리 보기"), tr("출처")});
  m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_table->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
  m_table->horizontalHeader()->setStretchLastSection(true);
  auto* tabs = new QTabWidget(this);
  tabs->addTab(m_table, tr("현재 설치 목록"));
  m_changes = new QTableWidget(0, 4, this);
  m_changes->setObjectName("installedProgramChanges");
  m_changes->setHorizontalHeaderLabels({tr("변경"), tr("프로그램"), tr("이전 버전"), tr("현재 버전")});
  m_changes->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_changes->horizontalHeader()->setStretchLastSection(true);
  tabs->addTab(m_changes, tr("저장 기준과 비교"));
  layout->addWidget(tabs);
  auto* baselineButtons = new QHBoxLayout;
  m_baseline = new QPushButton(tr("현재 목록을 비교 기준으로 저장"), this);
  m_compare = new QPushButton(tr("저장 기준과 변경 비교"), this);
  baselineButtons->addWidget(m_baseline);
  baselineButtons->addWidget(m_compare);
  layout->addLayout(baselineButtons);
  const auto baselinePath = [this] { return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/management/baselines/" + QString::fromLatin1(QCryptographicHash::hash(m_target.toUtf8(), QCryptographicHash::Sha256).toHex()) + ".json"; };
  connect(m_baseline, &QPushButton::clicked, this, [this, baselinePath] {
    if(!m_session->canSave() || m_snapshot.value("deviceId").toString().isEmpty())
      return;
    if(QMessageBox::question(this, tr("비교 기준 저장"), tr("현재 조회 목록을 이 PC의 새 비교 기준으로 저장하시겠습니까? 기존 기준은 교체됩니다.")) != QMessageBox::Yes)
      return;
    if(!m_session->canSave())
      return;
    const auto path = baselinePath();
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    const auto bytes = QJsonDocument(QJsonObject{{"target", m_target}, {"snapshot", m_snapshot}}).toJson(QJsonDocument::Compact);
    if(!file.open(QIODevice::WriteOnly) || !file.setPermissions(QFile::ReadOwner | QFile::WriteOwner) || file.write(bytes) != bytes.size() || !file.commit())
      QMessageBox::warning(this, tr("저장 실패"), file.errorString());
    else
      QMessageBox::information(this, tr("기준 저장"), tr("인증된 현재 목록을 저장했습니다. 다음 조회 후 비교할 수 있습니다."));
  });
  connect(m_compare, &QPushButton::clicked, this, [this, baselinePath, tabs] {
    if(!m_session->canSave() || m_snapshot.isEmpty())
      return;
    QFile file(baselinePath());
    if(file.size() > 250 * 1024 || !file.open(QIODevice::ReadOnly)) {
      QMessageBox::information(this, tr("기준 목록"), tr("먼저 인증된 조회 목록을 비교 기준으로 저장하십시오."));
      return;
    }
    const auto baseline = QJsonDocument::fromJson(file.readAll()).object();
    if(baseline.value("target").toString() != m_target)
      return;
    const auto comparison = ManagedPc::comparePrograms(baseline.value("snapshot").toObject(), m_snapshot);
    if(!comparison.value("ok").toBool()) {
      QMessageBox::warning(this, tr("비교 불가"), comparison.value("message").toString());
      return;
    }
    const auto rows = comparison.value("rows").toArray();
    m_changes->setRowCount(int(rows.size()));
    const QStringList fields = {"change", "name", "before", "after"};
    for(int r = 0; r < int(rows.size()); ++r)
      for(int c = 0; c < 4; ++c)
        m_changes->setItem(r, c, new QTableWidgetItem(rows[r].toObject().value(fields[c]).toString()));
    tabs->setCurrentIndex(1);
    QMessageBox::information(this, tr("변경 비교"), tr("기준 시각: %1\n현재 시각: %2\n중복 식별로 비교 제외: %3개\n%4").arg(baseline.value("snapshot").toObject().value("collectedUtc").toString(), m_snapshot.value("collectedUtc").toString()).arg(comparison.value("ambiguous").toInt()).arg(comparison.value("message").toString()));
  });
  m_save = new QPushButton(tr("설치 프로그램 조회 결과 저장…"), this);
  layout->addWidget(m_save);
  connect(filter, &QLineEdit::textChanged, this, [this](const QString& text) {
    for(int row = 0; row < m_table->rowCount(); ++row)
      m_table->setRowHidden(row, !m_table->item(row, 0)->text().contains(text, Qt::CaseInsensitive));
  });
  connect(m_refresh, &QPushButton::clicked, this, [this, filter] {
    if(!m_session->designated() || m_target.isEmpty())
      return;
    clear();
    filter->clear();
    m_waiting = true;
    m_status->setText(tr("관리자 인증 후 대상 PC에서 한 번 수집합니다…"));
    emit queryRequested(m_target, m_generation);
  });
  connect(m_session, &AdminViewSession::availabilityChanged, this, [this] {
    if(!m_session->designated() && (m_waiting || !m_snapshot.isEmpty())) {
      clear();
      m_status->setText(tr("관리자 PC 주소가 변경되어 조회 결과를 잠갔습니다."));
    }
    m_refresh->setEnabled(m_session->designated() && !m_target.isEmpty());
    m_save->setVisible(m_session->designated());
    m_save->setEnabled(m_session->canSave() && !m_snapshot.isEmpty());
    m_baseline->setEnabled(m_session->canSave() && !m_snapshot.value("deviceId").toString().isEmpty());
    m_compare->setEnabled(m_session->canSave() && !m_snapshot.value("deviceId").toString().isEmpty());
  });
  connect(m_save, &QPushButton::clicked, this, [this] {
    if(!m_session->canSave() || m_snapshot.isEmpty())
      return;
    QString html = "<h2>설치 프로그램</h2><p>대상 사용자 ID: " + m_target.toHtmlEscaped() + "</p><p>" + m_status->text().toHtmlEscaped() + "</p><table border='1'><tr>";
    for(int c = 0; c < 7; ++c)
      html += "<th>" + m_table->horizontalHeaderItem(c)->text().toHtmlEscaped() + "</th>";
    html += "</tr>";
    for(int r = 0; r < m_table->rowCount(); ++r) {
      html += "<tr>";
      for(int c = 0; c < 7; ++c)
        html += "<td>" + m_table->item(r, c)->text().toHtmlEscaped() + "</td>";
      html += "</tr>";
    }
    saveAdminView(this, m_session, html + "</table>", {{"targetUserId", m_target}, {"installedPrograms", m_snapshot}});
  });
  clear();
}
void InstalledProgramsView::clear() {
  static std::atomic<quint64> serial{0};
  m_generation = ++serial;
  m_waiting = false;
  m_snapshot = {};
  m_table->setRowCount(0);
  m_changes->setRowCount(0);
  m_session->clear();
}
void InstalledProgramsView::setTarget(const QString& target) {
  m_target = target;
  clear();
  m_status->setText(tr("잠김: 대상 PC 관리자 비밀번호로 조회하십시오. 조회 요청 시에만 수집합니다."));
}
void InstalledProgramsView::status(const QString& target, quint64 generation, const QString& text) {
  if(target != m_target || generation != m_generation || !m_waiting)
    return;
  clear();
  m_status->setText(text);
}
void InstalledProgramsView::result(const QString& target, quint64 generation, const QJsonObject& snapshot) {
  if(target != m_target || generation != m_generation || !m_waiting || !m_session->designated())
    return;
  m_waiting = false;
  m_snapshot = snapshot;
  const QStringList fields = {"name", "version", "publisher", "date", "scope", "view", "source"};
  const auto rows = snapshot.value("entries").toArray();
  m_table->setRowCount(qMin(int(rows.size()), 1000));
  for(int r = 0; r < m_table->rowCount(); ++r)
    for(int c = 0; c < 7; ++c) {
      QString value = rows[r].toObject().value(fields[c]).toString();
      if(value.isEmpty())
        value = tr("정보 없음");
      m_table->setItem(r, c, new QTableWidgetItem(value));
    }
  QStringList sources;
  for(const auto& source : snapshot.value("sources").toArray()) {
    const auto s = source.toObject();
    sources << s.value("source").toString() + ": " + s.value("status").toString();
  }
  m_status->setText(tr("수집 시각(UTC): %1 / 표시: %2개%3\n%4\n%5")
                      .arg(snapshot.value("collectedUtc").toString())
                      .arg(m_table->rowCount())
                      .arg(snapshot.value("truncated").toBool() ? tr(" (시간·크기 제한으로 일부 생략)") : QString())
                      .arg(sources.join(" / "), snapshot.value("notice").toString()));
  m_table->resizeColumnToContents(0);
  m_session->begin();
}
