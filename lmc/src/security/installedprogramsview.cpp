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

InstalledProgramsView::InstalledProgramsView(QWidget* parent, AdminViewSession::AddressProvider addresses)
    : QWidget(parent), m_session(new AdminViewSession(this, std::move(addresses))) {
  auto* layout = new QVBoxLayout(this);
  m_refresh = new QPushButton(tr("대상 PC 관리자 비밀번호로 설치 프로그램 조회"), this);
  m_refresh->setObjectName("installedProgramsRefresh");
  layout->addWidget(m_refresh);
  m_status = new QLabel(tr("192.168.10.212 관리자 PC에서 건별로 조회합니다. 대상 PC도 이 기능을 지원하는 버전이어야 합니다."), this);
  m_status->setTextFormat(Qt::PlainText); m_status->setWordWrap(true);
  layout->addWidget(m_status);
  auto* filter = new QLineEdit(this); filter->setPlaceholderText(tr("프로그램 이름 검색")); layout->addWidget(filter);
  m_table = new QTableWidget(0, 7, this); m_table->setObjectName("installedProgramsTable");
  m_table->setHorizontalHeaderLabels({tr("프로그램"), tr("버전"), tr("게시자"), tr("등록 날짜"), tr("대상 범위"), tr("레지스트리 보기"), tr("출처")});
  m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_table->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
  m_table->horizontalHeader()->setStretchLastSection(true); layout->addWidget(m_table);
  m_save = new QPushButton(tr("설치 프로그램 조회 결과 저장…"), this); layout->addWidget(m_save);
  connect(filter, &QLineEdit::textChanged, this, [this](const QString& text) {
    for(int row = 0; row < m_table->rowCount(); ++row)
      m_table->setRowHidden(row, !m_table->item(row, 0)->text().contains(text, Qt::CaseInsensitive));
  });
  connect(m_refresh, &QPushButton::clicked, this, [this, filter] {
    if(!m_session->designated() || m_target.isEmpty()) return;
    clear(); filter->clear(); m_waiting = true;
    m_status->setText(tr("관리자 인증 후 대상 PC에서 한 번 수집합니다…"));
    emit queryRequested(m_target, m_generation);
  });
  connect(m_session, &AdminViewSession::availabilityChanged, this, [this] {
    if(!m_session->designated() && (m_waiting || !m_snapshot.isEmpty())) {
      clear(); m_status->setText(tr("관리자 PC 주소가 변경되어 조회 결과를 잠갔습니다."));
    }
    m_refresh->setEnabled(m_session->designated() && !m_target.isEmpty());
    m_save->setVisible(m_session->designated());
    m_save->setEnabled(m_session->canSave() && !m_snapshot.isEmpty());
  });
  connect(m_save, &QPushButton::clicked, this, [this] {
    if(!m_session->canSave() || m_snapshot.isEmpty()) return;
    QString html = "<h2>설치 프로그램</h2><p>대상 사용자 ID: " + m_target.toHtmlEscaped() + "</p><p>" + m_status->text().toHtmlEscaped() + "</p><table border='1'><tr>";
    for(int c=0;c<7;++c) html += "<th>" + m_table->horizontalHeaderItem(c)->text().toHtmlEscaped() + "</th>";
    html += "</tr>";
    for(int r=0;r<m_table->rowCount();++r) { html += "<tr>"; for(int c=0;c<7;++c) html += "<td>" + m_table->item(r,c)->text().toHtmlEscaped() + "</td>"; html += "</tr>"; }
    saveAdminView(this, m_session, html + "</table>", {{"targetUserId",m_target},{"installedPrograms",m_snapshot}});
  });
  clear();
}
void InstalledProgramsView::clear() {
  static std::atomic<quint64> serial{0};
  m_generation = ++serial; m_waiting = false; m_snapshot = {}; m_table->setRowCount(0); m_session->clear();
}
void InstalledProgramsView::setTarget(const QString& target) { m_target = target; clear(); m_status->setText(tr("잠김: 대상 PC 관리자 비밀번호로 조회하십시오. 조회 요청 시에만 수집합니다.")); }
void InstalledProgramsView::status(const QString& target, quint64 generation, const QString& text) {
  if(target != m_target || generation != m_generation || !m_waiting) return;
  clear(); m_status->setText(text);
}
void InstalledProgramsView::result(const QString& target, quint64 generation, const QJsonObject& snapshot) {
  if(target != m_target || generation != m_generation || !m_waiting || !m_session->designated()) return;
  m_waiting = false; m_snapshot = snapshot;
  const QStringList fields = {"name","version","publisher","date","scope","view","source"};
  const auto rows = snapshot.value("entries").toArray();
  m_table->setRowCount(qMin(int(rows.size()), 1000));
  for(int r=0;r<m_table->rowCount();++r) for(int c=0;c<7;++c) {
    QString value = rows[r].toObject().value(fields[c]).toString();
    if(value.isEmpty()) value = tr("정보 없음");
    m_table->setItem(r,c,new QTableWidgetItem(value));
  }
  QStringList sources;
  for(const auto& source : snapshot.value("sources").toArray()) {
    const auto s = source.toObject(); sources << s.value("source").toString() + ": " + s.value("status").toString();
  }
  m_status->setText(tr("수집 시각(UTC): %1 / 표시: %2개%3\n%4\n%5")
      .arg(snapshot.value("collectedUtc").toString()).arg(m_table->rowCount())
      .arg(snapshot.value("truncated").toBool() ? tr(" (시간·크기 제한으로 일부 생략)") : QString())
      .arg(sources.join(" / "), snapshot.value("notice").toString()));
  m_table->resizeColumnToContents(0); m_session->begin();
}
