// SPDX-License-Identifier: GPL-3.0-or-later
#include "agentmanagerdialog.h"
#include "agentdailymonitor.h"
#include "agentcatalog.h"
#include "aiagentblocker.h"
#include <QPlainTextEdit>
#include <QDateTime>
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
  m_session = new AdminViewSession(this, addresses);
  m_scanSession = new AdminViewSession(this, std::move(addresses));
  m_scanSession->setObjectName("agentScanSession");
  setAttribute(Qt::WA_DeleteOnClose);
  setWindowTitle(tr("AI 에이전트 관리 — %1").arg(name));
  resize(800, 540);
  auto* layout = new QVBoxLayout(this);
  auto* notice = new QLabel(tr("대상: %1\n212 관리자 창에서 로그인한 인증을 사용합니다. 기본은 매일 오전 9시(한국시간) 실행 중인 에이전트를 검사해 212번에 알립니다. 선택 항목 차단 또는 3초 차단 시작을 인증하면 주기적으로 종료를 시도합니다. 추가·수정한 항목은 허용으로 저장됩니다.").arg(name), this);
  notice->setWordWrap(true);
  notice->setTextFormat(Qt::PlainText);
  layout->addWidget(notice);
  m_refresh = new QPushButton(tr("에이전트 목록 검색 / 새로고침"), this);
  m_refresh->setObjectName("agentManagerRefresh");
  layout->addWidget(m_refresh);
  m_scan=new QPushButton(tr("지금 검사 · 결과/알림 확인"),this);
  m_scan->setObjectName("agentScanNow");layout->addWidget(m_scan);
  m_cancelScan=new QPushButton(tr("지금 검사 대기 취소"),this);m_cancelScan->setObjectName("agentScanCancel");layout->addWidget(m_cancelScan);connect(m_cancelScan,&QPushButton::clicked,this,[this]{emit scanCancelled();});
  m_scanDetails=new QPlainTextEdit(this);m_scanDetails->setReadOnly(true);
  m_scanDetails->setObjectName("agentScanDetails");m_scanDetails->setMaximumHeight(140);
  m_scanDetails->setPlaceholderText(tr("지금 검사 결과: 아직 검사하지 않았습니다."));layout->addWidget(m_scanDetails);
  connect(m_scan,&QPushButton::clicked,this,[this]{if(m_busy)return;m_scanSession->clear();m_lastScan={};m_scanDetails->setPlainText(tr("대상 PC 비밀번호 인증 및 지금 검사 응답 대기 중…"));m_busy=true;m_scanPending=true;updateControls();emit scanRequested();});
  connect(m_scanSession,&AdminViewSession::expired,this,[this]{setScanStatus(tr("지금 검사 결과가 잠겼습니다. 다시 검사하십시오."));});
  m_modeStatus=new QLabel(tr("검사·차단 모드: 비밀번호로 대상 PC 설정을 먼저 조회하십시오."),this);
  m_modeStatus->setObjectName("agentEnforcementStatus");m_modeStatus->setWordWrap(true);m_modeStatus->setTextFormat(Qt::PlainText);
  layout->addWidget(m_modeStatus);
  auto* modes=new QHBoxLayout;
  m_enableEnforcement=new QPushButton(tr("이 PC의 3초 차단 시작…"),this);
  m_disableEnforcement=new QPushButton(tr("3초 차단 중지 / 일일 검사만"),this);
  m_enableEnforcement->setObjectName("agentEnforcementEnable");m_disableEnforcement->setObjectName("agentEnforcementDisable");
  modes->addWidget(m_enableEnforcement);modes->addWidget(m_disableEnforcement);layout->addLayout(modes);
  connect(m_enableEnforcement,&QPushButton::clicked,this,[this]{if(QMessageBox::question(this,tr("3초 차단 시작"),tr("대상 PC에서 차단으로 지정한 항목을 3초마다 확인하고 종료를 시도합니다. 대상 PC의 비밀번호로 적용하시겠습니까?"))==QMessageBox::Yes)submit({{"op","enforcement"},{"enabled",true}});});
  connect(m_disableEnforcement,&QPushButton::clicked,this,[this]{submit({{"op","enforcement"},{"enabled",false}});});
  auto* search=new QLineEdit(this);search->setObjectName("agentCatalogSearch");search->setPlaceholderText(tr("목록에서 이름·실행 파일 검색"));layout->addWidget(search);
  connect(search,&QLineEdit::textChanged,this,[this](const QString& query){for(int row=0;row<m_table->rowCount();++row){bool match=false;for(int col=0;col<4;++col)if(m_table->item(row,col) && m_table->item(row,col)->text().contains(query,Qt::CaseInsensitive))match=true;m_table->setRowHidden(row,!match);}updateControls();});
  m_table = new QTableWidget(0, 4, this);
  m_table->setObjectName("agentManagerTable");
  m_table->setHorizontalHeaderLabels({tr("이름"), tr("실행 파일"), tr("설정한 정책"), tr("구분")});
  m_table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
  m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_table->setSelectionMode(QAbstractItemView::ExtendedSelection);
  m_table->setToolTip(tr("Ctrl·Shift로 여러 행을 선택한 뒤 선택 항목 허용 또는 차단을 누르십시오."));
  m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
  auto* selectionButtons=new QHBoxLayout;
  auto* selectAll=new QPushButton(tr("전체 선택"),this);selectAll->setObjectName("agentManagerSelectAll");
  auto* clearSelection=new QPushButton(tr("선택 해제"),this);clearSelection->setObjectName("agentManagerClearSelection");
  selectAll->setToolTip(tr("검색 결과에 표시된 항목만 선택합니다."));
  selectionButtons->addWidget(selectAll);selectionButtons->addWidget(clearSelection);selectionButtons->addStretch();layout->addLayout(selectionButtons);
  connect(selectAll,&QPushButton::clicked,this,[this]{
    QItemSelection rows;for(int row=0;row<m_table->rowCount();++row)if(!m_table->isRowHidden(row))rows.select(m_table->model()->index(row,0),m_table->model()->index(row,m_table->columnCount()-1));
    m_table->selectionModel()->select(rows,QItemSelectionModel::ClearAndSelect|QItemSelectionModel::Rows);
  });
  connect(clearSelection,&QPushButton::clicked,m_table,&QTableWidget::clearSelection);
  layout->addWidget(m_table);
  auto* buttons = new QHBoxLayout;
  m_add = new QPushButton(tr("항목 추가…"), this);
  m_add->setObjectName("agentManagerAdd");
  m_edit = new QPushButton(tr("항목 수정…"), this);m_edit->setObjectName("agentManagerEdit");
  m_remove = new QPushButton(tr("항목 삭제"), this);m_remove->setObjectName("agentManagerRemove");
  m_allow = new QPushButton(tr("선택 항목 허용"), this);
  m_allow->setObjectName("agentManagerAllow");
  m_block = new QPushButton(tr("선택 항목 차단"), this);m_block->setObjectName("agentManagerBlock");
  auto* catalog=new QPushButton(tr("기준표 v6에서 추가…"),this);catalog->setObjectName("agentCatalogOpen");
  connect(catalog,&QPushButton::clicked,this,&AgentManagerDialog::catalogRequested);
  for(auto* button : {m_add, catalog, m_edit, m_remove, m_allow, m_block}) buttons->addWidget(button);
  layout->addLayout(buttons);
  m_status = new QLabel(tr("목록 검색으로 대상 PC의 에이전트 설정을 조회합니다."), this);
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
  connect(m_allow, &QPushButton::clicked, this, [this] { setSelectedPolicy(true); });
  connect(m_block, &QPushButton::clicked, this, [this] { setSelectedPolicy(false); });
  connect(m_remove, &QPushButton::clicked, this, [this] {
    const auto selected=selectedAgents();if(m_busy || selected.size()!=1 || !selected.first().toObject().value("custom").toBool())return;
    const auto entry=selected.first().toObject();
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
    if(m_scanSession->canSave() && !m_lastScan.isEmpty())html+="</table><h3>지금 검사 결과</h3><pre>"+m_scanDetails->toPlainText().toHtmlEscaped()+"</pre><table>";
    html += "</table><p>응답 수신 시각 (UTC): " + m_receivedUtc.toHtmlEscaped() + "</p></body></html>";
    saveAdminView(this, m_session, html, {{"target", m_target}, {"receivedUtc", m_receivedUtc}, {"state", m_state},{"manualScan",m_scanSession->canSave()?m_lastScan:QJsonObject()}});
  });
  connect(m_session, &AdminViewSession::expired, this, [this] {
    setStatus(tr("잠김: 1분이 지났습니다. 다시 조회하십시오."));
  });
  updateControls();
}

void AgentManagerDialog::submit(QJsonObject command) {
  if(m_busy) return;
  if(!command.isEmpty() && !command.contains("revision")) command["revision"] = m_state.value("revision");
  m_busy = true;
  // Keep the existing viewing deadline while the password dialog/request is pending.
  // Opening an authentication prompt must not extend the life of the previous result.
  if(auto* save = findChild<QPushButton*>("agentManagerSave")) save->setEnabled(false);
  updateControls();
  m_status->setText(m_batchActive?tr("일괄 적용 진행 중: %1개 요청 완료 / %2개 응답·적용 대기").arg(m_batchCompleted).arg(m_batchCommands.size()+1):tr("대상 PC의 관리자 인증 및 응답 대기 중…"));
  emit operationRequested(command);
}

void AgentManagerDialog::setStatus(const QString& text) {
  const auto status=m_batchActive?tr("일괄 작업 중단: %1개 요청 완료. 마지막 요청의 적용 여부는 다시 조회하십시오. %2").arg(m_batchCompleted).arg(text):text;
  m_pendingBatch={};m_batchCommands={};m_batchActive=false;
  if(auto* preview=findChild<QDialog*>("agentBatchPreview"))preview->reject();
  if(auto* editor=findChild<QDialog*>("agentEntryEditor"))editor->reject();
  m_receivedUtc.clear();
  m_scanPending=false;m_scanSession->clear();m_scanDetails->clear();m_lastScan={};
  m_pendingCatalog={};m_state = {}; m_table->setRowCount(0);
  m_session->clear();
  m_modeStatus->setText(tr("검사·차단 모드: 다시 인증하여 조회하십시오."));
  m_busy = false; m_status->setText(status); updateControls();
}

void AgentManagerDialog::setResult(const QJsonObject& result) {
  QStringList selectedKeys;for(const auto& value:selectedAgents())selectedKeys.append(value.toObject().value("key").toString());
  m_receivedUtc = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
  m_state = result.value("state").toObject();
  const auto entries = m_state.value("agents").toArray();
  m_modeStatus->setText(tr("현재 모드: %1 / 일일 검사 오전 9시").arg(AiAgentBlocker::enforcementStatus(m_state)));
  m_table->setRowCount(0);
  for(const auto& value : entries) {
    const auto entry = value.toObject();
    const int row = m_table->rowCount(); m_table->insertRow(row);
    const QStringList fields{entry.value("name").toString(), entry.value("executables").toString(),
        !entry.value("processControl").toBool(true) ? tr("참고 · 조건별 통제 필요") : entry.value("allowed").toBool() ? tr("허용") : (m_state.contains("enforcementEnabled") && !m_state.value("enforcementEnabled").toBool() ? tr("차단 지정 · 중지됨") : tr("차단")), entry.value("custom").toBool() ? tr("사용자 추가") : entry.value("priority").toString(tr("기본 제공"))};
    for(int column = 0; column < 4; ++column){auto* item=new QTableWidgetItem(fields.at(column));item->setToolTip(entry.value("note").toString());m_table->setItem(row,column,item);}
    const auto query=findChild<QLineEdit*>("agentCatalogSearch")->text();bool match=false;
    for(const auto& field:fields)match=match||field.contains(query,Qt::CaseInsensitive);
    m_table->setRowHidden(row,!match);
    if(match && selectedKeys.contains(entry.value("key").toString()))m_table->selectionModel()->select(m_table->model()->index(row,0),QItemSelectionModel::Select|QItemSelectionModel::Rows);
  }
  m_busy = false;
  m_session->begin();
  m_status->setText(result.value("message").toString(tr("대상 PC의 현재 설정을 조회했습니다.")));
  updateControls();
  const auto pending=m_pendingCatalog;m_pendingCatalog={};
  if(m_batchActive){
    if(!result.value("ok").toBool()){m_batchCommands={};m_batchActive=false;m_status->setText(tr("일괄 작업 중단: %1개 요청 적용 완료. %2").arg(m_batchCompleted).arg(result.value("message").toString()));return;}
    ++m_batchCompleted;m_busy=true;updateControls();
    QTimer::singleShot(0,this,[this]{if(m_batchActive){m_busy=false;advanceBatch();}});return;
  }
  if(!m_pendingBatch.isEmpty()){
    const auto batch=m_pendingBatch;const bool block=m_pendingBatchBlock;m_pendingBatch={};
    if(result.value("ok").toBool())importCatalogEntries(batch,block);
    return;
  }
  if(!pending.isEmpty() && result.value("ok").toBool())QTimer::singleShot(0,this,[this,pending]{importCatalogEntry(pending);});
}

void AgentManagerDialog::updateControls() {
  const auto selected=selectedAgents();
  const bool custom=selected.size()==1 && selected.first().toObject().value("custom").toBool();
  bool controllable=false;for(const auto& value:selected)controllable=controllable||value.toObject().value("processControl").toBool(true);
  bool visible=false;for(int row=0;row<m_table->rowCount();++row)visible=visible||!m_table->isRowHidden(row);
  findChild<QPushButton*>("agentManagerSelectAll")->setEnabled(!m_busy && visible);
  findChild<QPushButton*>("agentManagerClearSelection")->setEnabled(!m_busy && !m_table->selectedItems().isEmpty());
  m_refresh->setEnabled(!m_busy);
  m_scan->setEnabled(!m_busy);
  m_cancelScan->setEnabled(m_scanPending);
  const bool modes=!m_busy && m_state.contains("enforcementEnabled");
  m_enableEnforcement->setEnabled(modes && AiAgentBlocker::blockedCount(m_state)>0 && !m_state.value("enforcementEnabled").toBool());
  m_disableEnforcement->setEnabled(modes && m_state.value("enforcementEnabled").toBool());
  m_add->setEnabled(!m_busy && !m_state.isEmpty());
  m_edit->setEnabled(!m_busy && custom); m_remove->setEnabled(!m_busy && custom);
  m_allow->setEnabled(!m_busy && controllable); m_block->setEnabled(!m_busy && controllable && m_state.contains("enforcementEnabled"));
}

void AgentManagerDialog::importCatalogEntry(const QJsonObject& entry) {
  if(entry.value("domain").toBool()){m_status->setText(tr("도메인은 실행 파일 항목으로 추가하지 않습니다. 기준표의 참고 안내를 확인하십시오."));return;}
  if(m_busy){m_status->setText(tr("진행 중인 작업이 끝난 뒤 기준표 항목을 다시 선택하십시오."));return;}
  if(m_target.isEmpty()){m_status->setText(tr("대상 PC를 먼저 선택하십시오."));return;}
  if(m_state.isEmpty()){m_pendingCatalog=entry;submit({});return;}
  QStringList wanted;for(const auto& value:entry.value("executables").toArray())if(!wanted.contains(value.toString(),Qt::CaseInsensitive))wanted.append(value.toString());
  const auto agents=m_state.value("agents").toArray();QStringList remaining;int selected=-1;
  for(const auto& executable:wanted){
    int found=-1;
    for(int row=0;row<agents.size();++row){const auto agent=agents[row].toObject();QStringList registered;
      for(const auto& value:agent.value("matchExecutables").toArray())registered.append(value.toString());
      registered.append(AgentCatalog::executableNames(agent.value("executables").toString()));
      if(registered.contains(executable,Qt::CaseInsensitive)){found=row;break;}
    }
    if(found>=0){if(selected<0 || agents[found].toObject().value("processControl").toBool(true))selected=found;continue;}
    AiAgentSpec candidate;candidate.name=QStringLiteral("Catalog entry");candidate.matchExecutables=QStringList{executable};
    if(AiAgentBlocker::validateCustomAgent(candidate,nullptr))remaining.append(executable);
  }
  if(selected>=0 && remaining.isEmpty()){
    if(auto* search=findChild<QLineEdit*>("agentCatalogSearch"))search->clear();
    m_table->setRowHidden(selected,false);m_table->selectRow(selected);m_table->scrollToItem(m_table->item(selected,0));
    m_status->setText(agents[selected].toObject().value("processControl").toBool(true)?tr("이미 등록된 실행 파일입니다. 해당 설정 항목을 선택했습니다. 허용·차단 버튼으로 관리하십시오."):tr("공용·조건부 프로세스의 참고 항목을 선택했습니다. 파일 이름만으로 차단하지 않습니다."));return;
  }
  QJsonObject initial=entry;initial["executables"]=remaining.join(", ");
  if(remaining.isEmpty())initial["note"]=entry.value("note").toString()+tr("\n자동으로 추가할 전용 실행 파일이 없습니다. 대상 PC에서 확인한 전용 실행 파일 이름을 직접 입력하십시오.");
  edit(false,initial);
}

void AgentManagerDialog::importCatalogEntries(const QJsonArray& entries, bool block) {
  if(m_busy || entries.isEmpty() || m_target.isEmpty())return;
  if(auto* preview=findChild<QDialog*>("agentBatchPreview")){preview->raise();return;}
  if(m_state.isEmpty()){m_pendingBatch=entries;m_pendingBatchBlock=block;submit({});return;}
  const auto agents=m_state.value("agents").toArray();
  QJsonArray commands;QStringList seen,keys,summary;int skipped=0,added=0,existing=0;
  for(const auto& value:entries){const auto entry=value.toObject();bool applicable=false;
    if(entry.value("domain").toBool()){++skipped;continue;}
    for(const auto& file:entry.value("executables").toArray()){
      const auto exe=file.toString().toLower();if(seen.contains(exe)){applicable=true;continue;}
      QJsonObject found;
      for(const auto& agentValue:agents){const auto agent=agentValue.toObject();QStringList names;
        for(const auto& item:agent.value("matchExecutables").toArray())names.append(item.toString());
        names.append(AgentCatalog::executableNames(agent.value("executables").toString()));
        if(names.contains(exe,Qt::CaseInsensitive)){found=agent;break;}
      }
      if(!found.isEmpty()){
        if(!found.value("processControl").toBool(true))continue;
        applicable=true;seen.append(exe);const auto key=found.value("key").toString();if(keys.contains(key))continue;keys.append(key);++existing;
        summary.append(tr("기존: %1").arg(found.value("name").toString()));
        if(block)commands.append(QJsonObject{{"op","policy"},{"key",key},{"allowed",false}});
      }else{
        AiAgentSpec candidate;candidate.name=exe;candidate.matchExecutables=QStringList{exe};
        if(!AiAgentBlocker::validateCustomAgent(candidate,nullptr))continue;
        applicable=true;seen.append(exe);++added;summary.append(tr("추가: %1").arg(exe));
        commands.append(QJsonObject{{"op","save"},{"key",""},{"name",exe},{"executables",QJsonArray{exe}}});
        if(block)commands.append(QJsonObject{{"op","catalog-policy"},{"executable",exe}});
      }
    }
    if(!applicable)++skipped;
  }
  if(commands.isEmpty()){m_status->setText(tr("추가할 새 실행 파일이 없습니다. 기존 %1개, 참고·제외 %2개입니다.").arg(existing).arg(skipped));return;}
  if(block && !m_state.contains("enforcementEnabled")){m_status->setText(tr("대상 PC를 최신 버전으로 업데이트한 뒤 다시 조회하십시오."));return;}
  confirmBatch(commands,summary,tr("기준표 선택 항목 일괄 적용"),
    tr("대상: %1\n새 실행 파일 %2개 / 기존 설정 %3개 / 참고·제외 행 %4개\n%5\n오류 발생 시 중단하며 이미 적용한 항목은 유지됩니다.")
      .arg(m_target).arg(added).arg(existing).arg(skipped).arg(block?tr("추가 후 차단하고 3초 차단을 켭니다."):tr("새 항목은 허용으로 추가하며 기존 정책은 유지합니다.")));
}

QJsonArray AgentManagerDialog::selectedAgents() const {
  const auto entries=m_state.value("agents").toArray();QJsonArray selected;
  for(int row=0;row<m_table->rowCount() && row<entries.size();++row)
    if(!m_table->isRowHidden(row) && m_table->selectionModel()->isRowSelected(row,QModelIndex()))selected.append(entries.at(row));
  return selected;
}

void AgentManagerDialog::setSelectedPolicy(bool allowed) {
  if(m_busy || m_state.isEmpty() || m_target.isEmpty())return;
  const auto selected=selectedAgents();QJsonArray commands;QStringList summary,keys;int skipped=0;
  for(const auto& value:selected){const auto entry=value.toObject();const auto key=entry.value("key").toString();
    if(!entry.value("processControl").toBool(true) || key.isEmpty()){++skipped;continue;}
    if(keys.contains(key))continue;keys.append(key);
    commands.append(QJsonObject{{"op","policy"},{"key",key},{"allowed",allowed}});
    summary.append(tr("%1: %2 — %3").arg(allowed?tr("허용"):tr("차단"),entry.value("name").toString(),entry.value("executables").toString()));
  }
  if(commands.isEmpty())return;
  if(!allowed && !m_state.contains("enforcementEnabled"))return;
  confirmBatch(commands,summary,allowed?tr("선택 항목 일괄 허용"):tr("선택 항목 일괄 차단"),
    tr("대상: %1\n적용 %2개 / 참고·제외 %3개\n%4\n오류 발생 시 중단하며 이미 적용한 항목은 유지됩니다.")
      .arg(m_target).arg(commands.size()).arg(skipped).arg(allowed?tr("선택한 항목을 허용합니다. 다른 항목의 정책은 유지합니다."):tr("선택한 항목을 차단하고 3초 차단을 켭니다.")));
}

void AgentManagerDialog::confirmBatch(const QJsonArray& commands,const QStringList& summary,const QString& title,const QString& text) {
  if(m_busy || commands.isEmpty())return;
  if(auto* preview=findChild<QDialog*>("agentBatchPreview")){preview->raise();return;}
  auto* preview=new QDialog(this);preview->setWindowTitle(title);
  preview->setObjectName("agentBatchPreview");preview->setAttribute(Qt::WA_DeleteOnClose);preview->resize(600,420);
  auto* layout=new QVBoxLayout(preview);
  auto* notice=new QLabel(text,preview);
  notice->setTextFormat(Qt::PlainText);notice->setWordWrap(true);layout->addWidget(notice);
  auto* details=new QPlainTextEdit(summary.join("\n"),preview);details->setObjectName("agentBatchPreviewDetails");details->setReadOnly(true);layout->addWidget(details);
  auto* buttons=new QDialogButtonBox(QDialogButtonBox::Apply|QDialogButtonBox::Cancel,preview);layout->addWidget(buttons);
  connect(buttons->button(QDialogButtonBox::Apply),&QPushButton::clicked,preview,&QDialog::accept);
  connect(buttons,&QDialogButtonBox::rejected,preview,&QDialog::reject);
  buttons->button(QDialogButtonBox::Cancel)->setDefault(true);
  const auto revision=m_state.value("revision");
  connect(preview,&QDialog::finished,this,[this,commands,revision](int answer){
    if(answer!=QDialog::Accepted)return;
    if(m_busy || m_state.isEmpty() || m_state.value("revision")!=revision){m_status->setText(tr("설정이 변경되었습니다. 다시 선택하여 적용하십시오."));return;}
    m_batchCompleted=0;m_batchCommands=commands;m_batchActive=true;advanceBatch();
  });preview->open();
}

void AgentManagerDialog::advanceBatch() {
  if(m_batchCommands.isEmpty()){m_batchActive=false;updateControls();m_status->setText(tr("일괄 적용 완료: %1개 요청을 저장했습니다. 실제 종료 성공 여부는 운영 기록을 확인하십시오.").arg(m_batchCompleted));return;}
  auto command=m_batchCommands.first().toObject();m_batchCommands.removeAt(0);
  if(command.value("op")=="catalog-policy"){
    const auto exe=command.value("executable").toString();QString key;
    for(const auto& value:m_state.value("agents").toArray()){const auto agent=value.toObject();
      if(!agent.value("processControl").toBool(true))continue;
      QStringList names=AgentCatalog::executableNames(agent.value("executables").toString());
      for(const auto& file:agent.value("matchExecutables").toArray())names.append(file.toString());
      if(names.contains(exe,Qt::CaseInsensitive)){key=agent.value("key").toString();break;}
    }
    if(key.isEmpty()){m_batchCommands={};m_batchActive=false;m_status->setText(tr("일괄 작업 중단: 추가한 항목을 확인하지 못했습니다. 목록을 새로고침하십시오."));return;}
    command={{"op","policy"},{"key",key},{"allowed",false}};
  }
  submit(command);
}

void AgentManagerDialog::edit(bool existing, const QJsonObject& initial) {
  if(auto* openEditor=findChild<QDialog*>("agentEntryEditor")){openEditor->raise();openEditor->activateWindow();return;}
  const auto selected=selectedAgents();
  if(existing && (selected.size()!=1 || !selected.first().toObject().value("custom").toBool()))return;
  const auto entry=existing?selected.first().toObject():initial;
  const auto revision=m_state.value("revision");
  auto* editor=new QDialog(this);editor->setAttribute(Qt::WA_DeleteOnClose);editor->setObjectName("agentEntryEditor");
  editor->setWindowTitle(existing?tr("AI 에이전트 항목 수정"):tr("AI 에이전트 항목 추가"));
  auto* layout=new QFormLayout(editor);
  auto* name=new QLineEdit(entry.value("name").toString(),editor);name->setObjectName("agentEntryName");name->setMaxLength(100);
  auto* executables=new QLineEdit(entry.value("executables").toString(),editor);executables->setObjectName("agentEntryExecutables");executables->setMaxLength(2200);
  layout->addRow(tr("이름"),name);layout->addRow(tr("실행 파일 이름"),executables);
  auto* help=new QLabel(tr("작업 관리자 → 세부 정보의 전용 실행 파일 이름을 쉼표로 구분하십시오. 경로·명령어·와일드카드·공용 프로세스는 사용할 수 없습니다. 저장 후 기본 정책은 허용입니다.")+"\n"+entry.value("note").toString(),editor);
  help->setTextFormat(Qt::PlainText);help->setWordWrap(true);layout->addRow(help);
  auto* buttons=new QDialogButtonBox(QDialogButtonBox::Save|QDialogButtonBox::Cancel,editor);
  connect(buttons,&QDialogButtonBox::accepted,editor,&QDialog::accept);connect(buttons,&QDialogButtonBox::rejected,editor,&QDialog::reject);layout->addRow(buttons);
  connect(editor,&QDialog::accepted,this,[this,name,executables,entry,revision,existing]{
    if(m_busy || m_state.isEmpty()){m_status->setText(tr("조회 상태가 바뀌었습니다. 목록을 다시 조회한 뒤 추가하십시오."));return;}
    submit({{"op","save"},{"revision",revision},{"key",existing?entry.value("key").toString():QString()},{"name",name->text()},
      {"executables",QJsonArray::fromStringList(executables->text().split(QRegularExpression("[,;\\n]"),Qt::KeepEmptyParts))}});
  });
  editor->open();
}

void AgentManagerDialog::reject() {
  // An embedded management tab must remain visible when Escape is pressed.
  if(windowType() != Qt::Widget) QDialog::reject();
}

void AgentManagerDialog::setScanStatus(const QString& text) {
  m_scanPending=false;m_scanSession->clear();m_lastScan={};m_scanDetails->setPlainText(text);m_busy=false;updateControls();
}
void AgentManagerDialog::setScanResult(const QJsonObject& result) {
  const auto report=result.value("report").toObject();
  if(!result.value("ok").toBool()){setScanStatus(result.value("message").toString(tr("지금 검사 실패")));return;}
  if(result.value("op").toString()!="agent-scan" || report.value("kind").toString()!="manual" || !AgentDailyMonitor::validReport(report)){setScanStatus(tr("지금 검사 결과 검증 실패"));return;}
  if(result.value("state").isObject())setResult(result);
  m_lastScan=report;
  const auto matches=report.value("matches").toArray();
  const auto time=QDateTime::fromString(report.value("time").toString(),Qt::ISODateWithMs).toOffsetFromUtc(9*3600).toString("yyyy-MM-dd HH:mm:ss 'KST'");
  QStringList lines{tr("지금 검사 완료 · %1").arg(time),AgentDailyMonitor::reportSummary(report),tr("참고용은 공용 실행 파일의 실행 감지이며 AI 사용 확정이나 자동 차단을 뜻하지 않습니다.")};
  for(const auto& value:matches){const auto row=value.toObject();lines<<AgentDailyMonitor::detectionLabel(row)+" | "+row.value("name").toString()+" | "+row.value("executable").toString()+tr(" | %1개").arg(row.value("count").toInt());}
  if(report.value("truncated").toBool())lines<<tr("일부 항목은 표시 한도로 생략되었습니다.");
  m_scanDetails->setPlainText(lines.join("\n"));m_scanPending=false;m_busy=false;m_scanSession->begin();updateControls();
}
