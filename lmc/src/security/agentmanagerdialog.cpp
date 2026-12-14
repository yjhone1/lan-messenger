// SPDX-License-Identifier: GPL-3.0-or-later
#include "agentmanagerdialog.h"
#include <QDialogButtonBox>
#include <QDateTime>
#include <QFormLayout>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

AgentManagerDialog::AgentManagerDialog(const QString& target, const QString& name, QWidget* parent, AdminViewSession::AddressProvider addresses)
    : QDialog(parent), m_target(target) {
  m_session = new AdminViewSession(this, std::move(addresses));
  setAttribute(Qt::WA_DeleteOnClose);
  setWindowTitle(tr("AI 에이전트 관리 — %1").arg(name));
  resize(800, 540);
  auto* layout = new QVBoxLayout(this);
  auto* notice = new QLabel(tr("대상: %1\n조회·변경마다 대상 PC의 관리자 비밀번호로 인증합니다. 차단은 메신저 실행 중 일치하는 프로세스를 주기적으로 종료하는 설정입니다. 추가·수정한 항목은 허용으로 저장됩니다.").arg(name), this);
  notice->setWordWrap(true);
  notice->setTextFormat(Qt::PlainText);
  layout->addWidget(notice);
  m_refresh = new QPushButton(tr("비밀번호로 조회 / 새로고침"), this);
  m_refresh->setObjectName("agentManagerRefresh");
  layout->addWidget(m_refresh);
  m_table = new QTableWidget(0, 4, this);
  m_table->setObjectName("agentManagerTable");
  m_table->setHorizontalHeaderLabels({tr("이름"), tr("실행 파일"), tr("정책"), tr("구분")});
  m_table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
  m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_table->setSelectionMode(QAbstractItemView::SingleSelection);
  m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
  layout->addWidget(m_table);
  auto* buttons = new QHBoxLayout;
  m_add = new QPushButton(tr("항목 추가…"), this);
  m_add->setObjectName("agentManagerAdd");
  m_edit = new QPushButton(tr("항목 수정…"), this);
  m_remove = new QPushButton(tr("항목 삭제"), this);
  m_allow = new QPushButton(tr("선택 항목 허용"), this);
  m_allow->setObjectName("agentManagerAllow");
  m_block = new QPushButton(tr("선택 항목 차단"), this);
  for(auto* button : {m_add, m_edit, m_remove, m_allow, m_block}) buttons->addWidget(button);
  layout->addLayout(buttons);
  m_status = new QLabel(tr("조회 버튼을 누르면 대상 PC의 관리자 비밀번호를 확인합니다."), this);
  m_status->setObjectName("agentManagerStatus");
  m_status->setWordWrap(true);
  m_status->setTextFormat(Qt::PlainText);
  layout->addWidget(m_status);
  auto* close = new QDialogButtonBox(QDialogButtonBox::Close, this);
  connect(close, &QDialogButtonBox::rejected, this, &QDialog::close);
  layout->addWidget(close);
  connect(m_refresh, &QPushButton::clicked, this, [this] { submit({}); });
  connect(m_add, &QPushButton::clicked, this, [this] { edit(false); });
  connect(m_edit, &QPushButton::clicked, this, [this] { edit(true); });
  connect(m_table, &QTableWidget::itemSelectionChanged, this, &AgentManagerDialog::updateControls);
  const auto policy = [this](bool allowed) {
    const auto entries = m_state.value("agents").toArray();
    const int row = m_table->currentRow();
    if(row < 0 || row >= entries.size()) return;
    const auto entry = entries.at(row).toObject();
    submit({{"op", "policy"}, {"key", entry.value("key")}, {"allowed", allowed}});
  };
  connect(m_allow, &QPushButton::clicked, this, [policy] { policy(true); });
  connect(m_block, &QPushButton::clicked, this, [this, policy] {
    if(QMessageBox::question(this, tr("AI 에이전트 차단"), tr("대상 PC에서 선택한 에이전트의 실행 중인 프로세스가 종료될 수 있습니다. 차단하시겠습니까?")) == QMessageBox::Yes) policy(false);
  });
  connect(m_remove, &QPushButton::clicked, this, [this] {
    const auto entry = m_state.value("agents").toArray().at(m_table->currentRow()).toObject();
    if(QMessageBox::question(this, tr("항목 삭제"), tr("%1 항목을 삭제하고 이 항목의 차단을 해제하시겠습니까?").arg(entry.value("name").toString())) == QMessageBox::Yes)
      submit({{"op", "remove"}, {"key", entry.value("key")}});
  });
  auto* save = new QPushButton(tr("조회 결과 저장…"), this);
  save->setObjectName("agentManagerSave");
  layout->addWidget(save);
  const auto availability = [this, save] {
    save->setVisible(m_session->designated()); save->setEnabled(m_session->canSave() && !m_busy);
  };
  connect(m_session, &AdminViewSession::availabilityChanged, save, availability);
  availability();
  connect(save, &QPushButton::clicked, this, [this] {
    QString html = "<html><head><meta charset='utf-8'></head><body><h2>AI 에이전트 조회 결과</h2><p>" + windowTitle().toHtmlEscaped() + "</p><table border='1'>";
    for(int row = 0; row < m_table->rowCount(); ++row) {
      html += "<tr>";
      for(int column = 0; column < 4; ++column) html += "<td>" + m_table->item(row, column)->text().toHtmlEscaped() + "</td>";
      html += "</tr>";
    }
    html += "</table><p>응답 수신 시각 (UTC): " + m_receivedUtc.toHtmlEscaped() + "</p></body></html>";
    saveAdminView(this, m_session, html, {{"target", m_target}, {"receivedUtc", m_receivedUtc}, {"state", m_state}});
  });
  connect(m_session, &AdminViewSession::expired, this, [this] {
    setStatus(tr("잠김: 1분이 지났습니다. 다시 조회하십시오."));
  });
  updateControls();
}

void AgentManagerDialog::submit(QJsonObject command) {
  if(m_busy) return;
  if(!command.isEmpty()) command["revision"] = m_state.value("revision");
  m_busy = true;
  // Keep the existing viewing deadline while the password dialog/request is pending.
  // Opening an authentication prompt must not extend the life of the previous result.
  if(auto* save = findChild<QPushButton*>("agentManagerSave")) save->setEnabled(false);
  updateControls();
  m_status->setText(tr("대상 PC의 관리자 인증 및 응답 대기 중…"));
  emit operationRequested(command);
}

void AgentManagerDialog::setStatus(const QString& text) {
  m_receivedUtc.clear();
  m_state = {}; m_table->setRowCount(0);
  m_session->clear();
  m_busy = false; m_status->setText(text); updateControls();
}

void AgentManagerDialog::setResult(const QJsonObject& result) {
  m_receivedUtc = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
  m_state = result.value("state").toObject();
  const auto entries = m_state.value("agents").toArray();
  m_table->setRowCount(0);
  for(const auto& value : entries) {
    const auto entry = value.toObject();
    const int row = m_table->rowCount(); m_table->insertRow(row);
    const QStringList fields{entry.value("name").toString(), entry.value("executables").toString(),
        entry.value("allowed").toBool() ? tr("허용") : tr("차단"), entry.value("custom").toBool() ? tr("사용자 추가") : tr("기본 제공")};
    for(int column = 0; column < 4; ++column) m_table->setItem(row, column, new QTableWidgetItem(fields.at(column)));
  }
  m_busy = false;
  m_session->begin();
  m_status->setText(result.value("message").toString(tr("대상 PC의 현재 설정을 조회했습니다.")));
  updateControls();
}

void AgentManagerDialog::updateControls() {
  const int row = m_table->currentRow();
  const auto entries = m_state.value("agents").toArray();
  const bool selected = row >= 0 && row < entries.size();
  const bool custom = selected && entries.at(row).toObject().value("custom").toBool();
  m_refresh->setEnabled(!m_busy);
  m_add->setEnabled(!m_busy && !m_state.isEmpty());
  m_edit->setEnabled(!m_busy && custom); m_remove->setEnabled(!m_busy && custom);
  m_allow->setEnabled(!m_busy && selected); m_block->setEnabled(!m_busy && selected);
}

void AgentManagerDialog::edit(bool existing) {
  const auto entry = existing ? m_state.value("agents").toArray().at(m_table->currentRow()).toObject() : QJsonObject();
  QDialog editor(this);
  editor.setWindowTitle(existing ? tr("AI 에이전트 항목 수정") : tr("AI 에이전트 항목 추가"));
  auto* layout = new QFormLayout(&editor);
  auto* name = new QLineEdit(entry.value("name").toString(), &editor); name->setMaxLength(100);
  auto* executables = new QLineEdit(entry.value("executables").toString(), &editor); executables->setMaxLength(2200);
  layout->addRow(tr("이름"), name); layout->addRow(tr("실행 파일 이름"), executables);
  auto* help = new QLabel(tr("예: myagent.exe, myagent-cli.exe\n작업 관리자 → 세부 정보의 정확한 이름을 입력하십시오. 경로·명령어·와일드카드는 사용할 수 없습니다. 저장 후 기본 정책은 허용입니다."), &editor);
  help->setWordWrap(true); layout->addRow(help);
  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &editor);
  connect(buttons, &QDialogButtonBox::accepted, &editor, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, &editor, &QDialog::reject); layout->addRow(buttons);
  if(editor.exec() != QDialog::Accepted) return;
  submit({{"op", "save"}, {"key", entry.value("key").toString()}, {"name", name->text()},
      {"executables", QJsonArray::fromStringList(executables->text().split(QRegularExpression("[,;\\n]"), Qt::KeepEmptyParts))}});
}

void AgentManagerDialog::reject() {
  // An embedded management tab must remain visible when Escape is pressed.
  if(windowType() != Qt::Widget) QDialog::reject();
}
