// SPDX-License-Identifier: GPL-3.0-or-later
#include "managementdialog.h"
#include "app/rosterrecovery.h"
#include "terminationdiagnostics.h"
#include <QDateTime>
#include <QTextDocument>
#include <QScrollBar>
#include "gui/contacts/userinfowindow.h"
#include "agentmanagerdialog.h"
#include "agentdailymonitor.h"
#include "agentcatalog.h"
#include <QPlainTextEdit>
#include <QDialogButtonBox>
#include "installedprogramsview.h"
#include "managementaccess.h"
#include "managedpc.h"
#include "adminauth.h"
#include "adminaudit.h"
#include "remoteaccess.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QFormLayout>
#include <QSplitter>
#include <QTableWidget>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QTextBrowser>
#include <QLineEdit>
#include <QCheckBox>
#include <QSpinBox>
#include <QMessageBox>
#include <QTabWidget>
#include <QJsonDocument>
#include <QJsonArray>
#include <QFileInfo>
#include <QFileDialog>
#include <QTimer>
#include <QSignalBlocker>
#include <QApplication>
#include <atomic>
#include "stabilitysimulation.h"
#include "stabilityreport.h"

namespace {
QMessageBox::StandardButton plainQuestion(QWidget* parent, const QString& title, const QString& text, QMessageBox::StandardButtons buttons = QMessageBox::Yes | QMessageBox::No, QMessageBox::StandardButton defaultButton = QMessageBox::No) {
  QMessageBox prompt(QMessageBox::Question, title, text, buttons, parent);
  prompt.setTextFormat(Qt::PlainText);
  prompt.setDefaultButton(defaultButton);
  return static_cast<QMessageBox::StandardButton>(prompt.exec());
}
} // namespace
namespace {
QString esc(const QJsonValue& value) {
  return value.toVariant().toString().toHtmlEscaped();
}
QString operationName(const QString& op) {
  const QMap<QString, QString> names{{"agent-scan", "AI 지금 검사"}, {"health", "종합 점검"}, {"processes", "프로세스 조회"}, {"services", "서비스 조회"}, {"audit", "작업 이력 조회"}, {"updates", "수신 설치 파일 조회"}, {"kill", "프로세스 종료"}, {"service-start", "서비스 시작"}, {"service-stop", "서비스 정지"}, {"service-restart", "서비스 재시작"}, {"lock", "화면 잠금"}, {"restart", "예약 재부팅"}, {"shutdown", "예약 종료"}, {"cancel-power", "예약 취소"}, {"update", "메신저 업데이트"}, {"enroll", "관리 키 등록"}};
  return names.value(op, QStringLiteral("알 수 없는 작업"));
}
QString bytes(double value) {
  return QString::number(value / (1024 * 1024 * 1024), 'f', 2) + " GiB";
}
void tableRows(QTableWidget* table, const QStringList& fields, const QJsonArray& rows) {
  table->setRowCount(qMin(int(rows.size()), 1000));
  for(int r = 0; r < table->rowCount(); ++r)
    for(int c = 0; c < fields.size(); ++c) {
      const auto row = rows[r].toObject();
      auto* item = new QTableWidgetItem(row.value(fields[c]).isBool() ? (row.value(fields[c]).toBool() ? QObject::tr("예") : QObject::tr("아니요")) : row.value(fields[c]).toVariant().toString());
      item->setData(Qt::UserRole, row);
      table->setItem(r, c, item);
    }
}
} // namespace
ManagementDialog::ManagementDialog(QWidget* parent, AdminViewSession::AddressProvider addresses) : QDialog(parent), m_addresses(addresses) {
  setAttribute(Qt::WA_DeleteOnClose);
  setWindowTitle(tr("관리자 PC 관리"));
  setWindowFlags(windowFlags() | Qt::WindowMinMaxButtonsHint | Qt::WindowCloseButtonHint);
  resize(1180, 760);
  m_consoleSession = new AdminViewSession(this, addresses);
  m_resultSession = new AdminViewSession(this, addresses);
  auto* layout = new QVBoxLayout(this);
  auto* notice = new QLabel(tr("원격 작업: 192.168.x.x 내부망 / 대상 PC 관리자 인증은 매번 필요 / 조회 버튼을 누른 건만 수집합니다."), this);
  notice->setWordWrap(true);
  layout->addWidget(notice);
  m_authStatus=new QLabel(tr("인증 상태: 조회 전 / 대상 PC의 비밀번호로 매번 인증합니다."),this);
  m_authStatus->setObjectName("managementAuthenticationStatus");
  m_authStatus->setTextFormat(Qt::PlainText);
  m_authStatus->setWordWrap(true);
  layout->addWidget(m_authStatus);
  auto* split = new QSplitter(this);
  layout->addWidget(split, 1);
  auto* left = new QWidget(split);
  auto* leftLayout = new QVBoxLayout(left);
  auto* search = new QLineEdit(left);
  m_search=search;
  search->setObjectName("managementPeerSearch");
  search->setPlaceholderText(tr("이름·IP 검색"));
  search->setClearButtonEnabled(true);
  leftLayout->addWidget(search);
  m_peers = new QTableWidget(0, 9, left);
  m_peers->setObjectName("managementPeers");
  m_peers->setHorizontalHeaderLabels({tr("대화명 / PC명"), tr("IP"), tr("버전"), tr("발견 상태"), tr("마지막 인증 조회"), tr("업데이트 확인"),tr("마지막 발견 (현지 시각)"),tr("통신 상태 (인증 조회)"),tr("대상 목록 점검 (인증 조회)")});
  m_peers->horizontalHeader()->moveSection(3,1);
  m_peers->horizontalHeader()->moveSection(8,3);
  m_peers->setColumnWidth(8,250);
  m_peers->setColumnWidth(3,165);
  m_peers->setColumnWidth(6,165);
  m_peers->setColumnWidth(7,310);
  m_peers->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_peers->setSelectionMode(QAbstractItemView::SingleSelection);
  m_peers->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_peers->horizontalHeader()->setStretchLastSection(true);
  leftLayout->addWidget(m_peers);
  m_tabs = new QTabWidget(split);
  auto page = [this](const QString& title) {auto* widget=new QWidget(m_tabs);m_tabs->addTab(widget,title);return new QVBoxLayout(widget); };
  auto button = [this](QVBoxLayout* target, const QString& text, const std::function<void()>& callback) {auto* value=new QPushButton(text,this);target->addWidget(value);connect(value,&QPushButton::clicked,this,callback);return value; };
  auto table = [this](QVBoxLayout* target, const QStringList& headers) {auto* value=new QTableWidget(0,headers.size(),this);value->setHorizontalHeaderLabels(headers);value->setSelectionBehavior(QAbstractItemView::SelectRows);value->setSelectionMode(QAbstractItemView::SingleSelection);value->setEditTriggers(QAbstractItemView::NoEditTriggers);value->horizontalHeader()->setStretchLastSection(true);target->addWidget(value);return value; };
  auto* overview = page(tr("종합 점검"));
  button(overview, tr("대상 PC 관리자 인증 후 종합 점검"), [this] { submit({{"op", "health"}}); });
  m_health = new QTextBrowser(this);
  m_health->setObjectName("managementHealth");
  m_health->setOpenLinks(false);
  m_health->setOpenExternalLinks(false);
  overview->addWidget(m_health);
  button(overview, tr("원격 화면 제어 신청"), [this] {if(!m_target.isEmpty())emit remoteRequested(m_target); });

  auto* stability=page(tr("전체 PC 안정성 점검"));
  auto* hint=new QLabel(tr("종료·재실행 횟수는 선택 기간 기준입니다. 마지막 비정상 종료는 전체 기록 기준이며 목록·그룹은 점검 시점 상태입니다."),this);
  hint->setWordWrap(true);
  stability->addWidget(hint);
  auto* options=new QHBoxLayout;
  stability->addLayout(options);
  m_period=new QComboBox(this);
  m_period->setObjectName("stabilityPeriod");
  m_period->addItems(StabilityReport::periods());
  options->addWidget(new QLabel(tr("통계 기간"),this));
  options->addWidget(m_period);
  options->addStretch();
  for(bool all:{false,true}) {
    auto* simulation=new QPushButton(all?tr("전체 모의시험"):tr("항목별 모의시험"),this);
    options->addWidget(simulation);
    connect(simulation,&QPushButton::clicked,this,[this,all] {
      if(!m_expired && m_consoleSession->designated()) StabilitySimulation::open(this,all);
    });
  }
  auto* bar=new QHBoxLayout;
  stability->addLayout(bar);
  m_liveButton=new QPushButton(tr("전체 PC 실동작 점검"),this);
  m_liveButton->setObjectName("runLiveStability");
  m_liveButton->setToolTip(tr("실제 감시 프로세스와 인증 통신을 점검합니다. 별도 시험 프로세스만 종료·재실행하며 운영 메신저에는 종료 명령을 보내지 않습니다."));
  options->insertWidget(2,m_liveButton);
  m_runBatch=new QPushButton(tr("전체 PC 점검"),this);
  m_runBatch->setObjectName("runStability");
  m_cancelBatch=new QPushButton(tr("중지"),this);
  m_errorsOnly=new QCheckBox(tr("비정상·미확인만 표시"),this);
  m_saveBatch=new QPushButton(tr("표시 결과 저장"),this);
  m_errorsOnly->setObjectName("stabilityErrors");
  m_cancelBatch->setObjectName("stopStability");
  bar->addWidget(m_runBatch);
  bar->addWidget(m_cancelBatch);
  bar->addWidget(m_errorsOnly);
  bar->addStretch();
  bar->addWidget(m_saveBatch);
  m_progress=new QLabel(this);
  m_progress->setTextFormat(Qt::PlainText);
  m_progress->setWordWrap(true);
  stability->addWidget(m_progress);
  m_stability=table(stability,StabilityReport::headers());
  m_stability->setObjectName("stabilityTable");
  m_stability->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
  m_stability->horizontalHeader()->setStretchLastSection(false);
  m_stability->horizontalHeader()->moveSection(14,5); // Show the last exit beside the counts.
  connect(m_period,QOverload<int>::of(&QComboBox::currentIndexChanged),this,[this] {
    for(auto it=m_reports.cbegin();it!=m_reports.cend();++it) renderStability(it.key(),it.value());
    updateBatch();
  });
  connect(m_runBatch,&QPushButton::clicked,this,[this]{ startBatch(); });
  connect(m_liveButton,&QPushButton::clicked,this,[this]{ startBatch(true); });
  connect(m_cancelBatch,&QPushButton::clicked,this,&ManagementDialog::stopBatch);
  connect(m_saveBatch,&QPushButton::clicked,this,&ManagementDialog::saveBatch);
  connect(m_errorsOnly,&QCheckBox::toggled,this,&ManagementDialog::updateBatch);
  updateBatch();

  auto* checks = page(tr("원격제어 점검"));
  auto* checkHelp = new QLabel(tr("직접 두 번 거부하거나 승인 후 메모장에서 클릭과 키 입력을 해 보세요. "
                             "권한 확인 등으로 일반 화면이 전환되면 일시정지와 자동 재개 결과를 표시합니다. 선택한 답변은 기록하지 않습니다."), this);
  checkHelp->setWordWrap(true);
  checks->addWidget(checkHelp);
  button(checks, tr("원격제어 요청"), [this] {
    if(m_expired) return;
    if(m_target.isEmpty()) m_status->setText(tr("대시보드에서 대상 PC를 선택하세요."));
    else if(m_waiting) m_status->setText(tr("진행 중인 조회가 끝난 뒤 다시 요청하세요."));
    else emit remoteRequested(m_target);
  });
  button(checks, tr("양쪽 기록 새로고침"), [this] { checkRemote(); });
  m_remoteReport = new QTextBrowser(this);
  m_remoteReport->setObjectName("remoteCheckReport");
  checks->addWidget(m_remoteReport);
  connect(m_tabs, &QTabWidget::currentChanged, this, [this] {
    if(m_tabs->currentWidget() == m_remoteReport->parentWidget()) checkRemote();
  });

  m_programs = new InstalledProgramsView(this, addresses);
  m_tabs->addTab(m_programs, tr("프로그램·비교"));
  connect(m_programs, &InstalledProgramsView::queryRequested, this, &ManagementDialog::installedProgramsRequested);
  auto* processes = page(tr("프로세스"));
  button(processes, tr("관리자 인증 후 프로세스 조회"), [this] { submit({{"op", "processes"}}); });
  m_processes = table(processes, {tr("프로그램"), tr("PID"), tr("메모리 바이트"), tr("보호 항목")});
  button(processes, tr("선택 프로세스 종료…"), [this] {const auto row=selected(m_processes);if(row.isEmpty() || row.value("protected").toBool())return;submit({{"op","kill"},{"name",row.value("name")},{"pid",row.value("pid")},{"started",row.value("started")}},true); });
  auto* services = page(tr("서비스"));
  auto* serviceNotice = new QLabel(tr("이 표는 Windows 서비스의 실행 상태입니다. AI 에이전트 차단 정책·종료 성공 여부를 뜻하지 않습니다. 차단 설정은 AI 에이전트 설정 탭에서, 실제 종료 성공·실패는 관리자 상태 조회의 최근 운영 기록에서 확인하십시오."),this);
  serviceNotice->setObjectName("managementServiceAgentNotice");
  services->addWidget(serviceNotice);
  button(services, tr("관리자 인증 후 서비스 조회"), [this] { submit({{"op", "services"}}); });
  services->addWidget(new QLabel(tr("상태 번호: 1 정지 / 2 시작 중 / 3 정지 중 / 4 실행 중 / 7 일시 중지. 보호 서비스는 변경할 수 없습니다."), this));
  m_services = table(services, {tr("서비스 이름"), tr("표시 이름"), tr("상태"), tr("PID"), tr("보호 항목")});
  for(const auto& op : QStringList{"service-start", "service-stop", "service-restart"})
    button(services, op == "service-start" ? tr("선택 서비스 시작…") : (op == "service-stop" ? tr("선택 서비스 정지…") : tr("선택 서비스 재시작…")), [this, op] {const auto row=selected(m_services);if(row.isEmpty()||row.value("protected").toBool())return;submit({{"op",op},{"name",row.value("name")},{"state",row.value("state")}},true); });
  auto* power = page(tr("전원·잠금"));
  power->addWidget(new QLabel(tr("예약 작업은 저장하지 않은 작업에 영향을 줄 수 있습니다. 강제 앱 종료는 하지 않으며, 실행 결과는 재접속 후 확인하십시오."), this));
  m_delay = new QSpinBox(this);
  m_delay->setRange(60, 3600);
  m_delay->setValue(300);
  m_delay->setSuffix(tr("초 후 실행"));
  power->addWidget(m_delay);
  for(const auto& op : QStringList{"lock", "restart", "shutdown", "cancel-power"})
    button(power, op == "lock" ? tr("대상 PC 화면 잠금…") : (op == "restart" ? tr("대상 PC 예약 재부팅…") : (op == "shutdown" ? tr("대상 PC 예약 종료…") : tr("이 관리자가 등록한 예약 취소…"))), [this, op] { submit({{"op", op}, {"delay", m_delay->value()}}, true); });
  power->addStretch();
  auto* updates = page(tr("업데이트"));
  updates->addWidget(new QLabel(tr("1. 승인한 설치 파일 선택·전송 → 대상 사용자가 수신\n2. 수신 완료 목록 조회 → 3. 같은 SHA-256 파일 실행 요청\n대상 PC의 설치 동의와 Windows 권한이 필요합니다. 요청 접수는 업데이트 완료가 아니며, 재접속 후 버전을 확인합니다."), this));
  button(updates, tr("1. 승인할 설치 파일 선택·전송…"), [this] {if(m_target.isEmpty())return;const auto path=QFileDialog::getOpenFileName(this,tr("승인할 메신저 설치 파일"),{},tr("메신저 설치 파일 (lmc-*-win*.exe)"));if(path.isEmpty())return;if(!ManagedPc::validInstallerName(QFileInfo(path).fileName())){QMessageBox::warning(this,tr("파일 확인"),tr("정식 숫자 버전의 메신저 설치 파일 이름이 필요합니다."));return;}const auto hash=ManagedPc::installerHash(path);if(hash.isEmpty()){QMessageBox::warning(this,tr("파일 확인"),tr("파일 읽기 또는 크기 제한 오류입니다."));return;}if(plainQuestion(this,tr("설치 파일 승인"),tr("대상: %1\n파일: %2\nSHA-256: %3\n이 파일을 전송하시겠습니까?").arg(m_target,QFileInfo(path).fileName(),hash))!=QMessageBox::Yes)return;m_approvedHash=hash;m_approvedName=QFileInfo(path).fileName();emit installerTransferRequested(m_target,path); });
  button(updates, tr("2. 대상 PC 수신 완료 설치 파일 조회"), [this] { submit({{"op", "updates"}}); });
  m_updates = table(updates, {tr("설치 파일"), tr("바이트"), tr("SHA-256"), tr("수신 완료 시각")});
  button(updates, tr("3. 승인한 파일의 설치 실행 요청…"), [this] {const auto row=selected(m_updates);if(row.isEmpty() || m_approvedHash.isEmpty() || row.value("sha256").toString()!=m_approvedHash || row.value("name").toString()!=m_approvedName){QMessageBox::warning(this,tr("승인 필요"),tr("먼저 같은 설치 파일을 이 창에서 선택·승인하고 대상 PC가 수신 완료해야 합니다."));return;}submit({{"op","update"},{"candidate",row.value("token")},{"sha256",m_approvedHash}},true); });
  m_diagnostics = new lmcUserInfoWindow(this, addresses);
  m_diagnostics->init(true);
  m_diagnostics->moveAdminPages(m_tabs);
  connect(m_diagnostics, &lmcUserInfoWindow::adminDiagnosticsRequested, this, [this](QString* target) {
    if(!m_expired && target && *target==m_target && !m_target.isEmpty()) emit diagnosticsRequested(m_target,m_auxGeneration);
  });
  m_agentPage = new QWidget(m_tabs);
  new QVBoxLayout(m_agentPage);
  m_tabs->addTab(m_agentPage, tr("AI 에이전트 설정"));
  auto* discoveries=page(tr("AI 검사 알림"));
  auto* dailyNotice=new QLabel(tr("매일 오전 9시(한국시간)는 1·2·3번만, 지금 검사는 1~4번 모두 검사합니다. 3·4번은 참고용 감지입니다. 참고용 감지는 공용 실행 파일의 실행 여부이며 AI 사용을 확정하지 않고 자동 차단하지 않습니다. 설치된 전체 프로그램 목록을 뜻하지 않습니다. 알림만으로 자동 차단하지 않습니다. 대상 PC를 선택하고 비밀번호 인증 후 차단할 항목을 지정하십시오."),this);
  dailyNotice->setObjectName("agentDailyNotice");discoveries->addWidget(dailyNotice);
  m_dailyReports=table(discoveries,{tr("검사 시각 (한국시간)"),tr("대상 PC"),tr("IP"),tr("발견 에이전트·실행 파일"),tr("검사 구분")});
  m_dailyReports->setObjectName("agentDailyReports");
  button(discoveries,tr("선택한 발견 PC의 AI 설정 열기"),[this]{
    const int row=m_dailyReports->currentRow();if(row<0||!m_dailyReports->item(row,0))return;
    const auto id=m_dailyReports->item(row,0)->data(Qt::UserRole).toString();
    if(m_online.contains(id) && m_keys.contains(id)) {
      selectTarget(id);
      m_tabs->setCurrentWidget(m_agentPage);
      m_status->setText(tr("대상 PC를 선택했습니다. AI 설정에서 비밀번호로 조회한 뒤 차단을 지정하십시오."));
      return;
    }
    m_status->setText(tr("현재 대화 상대 목록에 없는 PC입니다. 대상 PC가 연결된 뒤 다시 선택하십시오."));
  });
  auto* credentials=page(tr("대상 비밀번호"));
  credentials->addWidget(new QLabel(tr("212 관리자 로그인은 이 창에서 한 번만 합니다. 대상 연결 비밀번호는 Windows 사용자 계정으로 암호화 보관합니다. 기존 검증값만 있는 비밀번호 원문은 복원할 수 없으며 새 값으로 변경할 수 있습니다."),this));
  m_targetPassword=new QLineEdit(this);m_targetPassword->setObjectName("targetAdministratorPassword");m_targetPassword->setEchoMode(QLineEdit::Password);m_targetPassword->setMaxLength(1024);credentials->addWidget(m_targetPassword);
  auto* reveal=new QCheckBox(tr("비밀번호 표시"),this);credentials->addWidget(reveal);connect(reveal,&QCheckBox::toggled,this,[this](bool checked){m_targetPassword->setEchoMode(checked?QLineEdit::Normal:QLineEdit::Password);});
  button(credentials,tr("현재 대상 비밀번호 조회"),[this]{submit({{"op","credential-read"}});});
  button(credentials,tr("이 비밀번호를 대상 PC에 적용…"),[this]{if(m_targetPassword->text().size()<12){m_credentialStatus->setText(tr("새 비밀번호는 12자 이상이어야 합니다."));return;}submit({{"op","credential-write"},{"newPassword",m_targetPassword->text()}},true);});
  button(credentials,tr("이 비밀번호로 대상 연결 (기존 비밀번호 등록)"),[this]{if(m_expired || m_target.isEmpty() || m_targetPassword->text().isEmpty())return;emit connectionPasswordChanged(m_target,m_targetPassword->text());m_credentialStatus->setText(tr("연결 비밀번호를 이 로그인 세션에 등록했습니다. 대상 인증 성공 후 암호화 보관됩니다."));});
  m_credentialStatus=new QLabel(tr("대상 PC를 선택한 뒤 조회 또는 변경하십시오."),this);m_credentialStatus->setTextFormat(Qt::PlainText);credentials->addWidget(m_credentialStatus);credentials->addStretch();
  auto* reference=page(tr("AI 차단 기준표 v6"));m_catalogPage=reference->parentWidget();
  auto* catalogNotice=new QLabel(tr("Ctrl 또는 Shift로 여러 행을 선택할 수 있습니다. 선택 항목 추가 및 차단은 확인 후 차단합니다. 기존 실행 파일은 해당 설정으로 이동하고, 없는 전용 실행 파일은 허용 상태로 추가할 수 있습니다. 공용 프로세스·도메인 권고는 별도 통제가 필요한 참고 항목입니다."),this);catalogNotice->setTextFormat(Qt::PlainText);reference->addWidget(catalogNotice);
  auto* catalogSearch=new QLineEdit(this);catalogSearch->setObjectName("agentReferenceSearch");catalogSearch->setPlaceholderText(tr("기준표 이름·실행 파일·도메인 검색"));reference->addWidget(catalogSearch);
  m_catalogTable=new QTableWidget(0,3,this);m_catalogTable->setObjectName("agentCatalogReference");m_catalogTable->setHorizontalHeaderLabels({tr("이름 / 연관 도구"),tr("실행 파일 / 참고 항목"),tr("출처")});
  m_catalogTable->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);m_catalogTable->setSelectionBehavior(QAbstractItemView::SelectRows);m_catalogTable->setSelectionMode(QAbstractItemView::ExtendedSelection);m_catalogTable->setEditTriggers(QAbstractItemView::NoEditTriggers);auto* selectionButtons=new QHBoxLayout;
  auto* selectAll=new QPushButton(tr("전체 선택"),this);selectAll->setObjectName("agentReferenceSelectAll");
  auto* clearSelection=new QPushButton(tr("선택 해제"),this);clearSelection->setObjectName("agentReferenceClearSelection");
  selectAll->setToolTip(tr("검색 결과에 표시된 항목만 선택합니다."));
  selectionButtons->addWidget(selectAll);selectionButtons->addWidget(clearSelection);selectionButtons->addStretch();reference->addLayout(selectionButtons);reference->addWidget(m_catalogTable);
  connect(selectAll,&QPushButton::clicked,this,[this]{
    QItemSelection rows;for(int row=0;row<m_catalogTable->rowCount();++row)if(!m_catalogTable->isRowHidden(row))rows.select(m_catalogTable->model()->index(row,0),m_catalogTable->model()->index(row,m_catalogTable->columnCount()-1));
    m_catalogTable->selectionModel()->select(rows,QItemSelectionModel::ClearAndSelect|QItemSelectionModel::Rows);
  });
  connect(clearSelection,&QPushButton::clicked,m_catalogTable,&QTableWidget::clearSelection);
  m_catalogDetails=new QPlainTextEdit(this);m_catalogDetails->setObjectName("agentCatalogDetails");m_catalogDetails->setReadOnly(true);m_catalogDetails->setMaximumHeight(190);reference->addWidget(m_catalogDetails);
  m_catalogImport=new QPushButton(tr("설정에서 열기 / 항목 추가…"),this);m_catalogImport->setObjectName("agentCatalogImport");reference->addWidget(m_catalogImport);
  auto* batchBlock=new QPushButton(tr("선택 항목 추가 및 차단…"),this);batchBlock->setObjectName("agentCatalogBatchBlock");reference->addWidget(batchBlock);
  connect(batchBlock,&QPushButton::clicked,this,[this]{
    if(m_expired || m_target.isEmpty() || !m_agents)return;
    QJsonArray entries;for(const auto& index:m_catalogTable->selectionModel()->selectedRows())if(!m_catalogTable->isRowHidden(index.row()))entries.append(m_catalogTable->item(index.row(),0)->data(Qt::UserRole).toJsonObject());
    m_tabs->setCurrentWidget(m_agentPage);m_agents->importCatalogEntries(entries,true);
  });
  for(const auto& value:AgentCatalog::entries()){
    const auto entry=value.toObject();const int row=m_catalogTable->rowCount();m_catalogTable->insertRow(row);
    const QStringList fields{entry.value("name").toString(),entry.value("processText").toString(),entry.value("source").toString()};
    for(int col=0;col<3;++col){auto* item=new QTableWidgetItem(fields[col]);item->setData(Qt::UserRole,entry);item->setToolTip(entry.value("details").toString());m_catalogTable->setItem(row,col,item);}
  }
  connect(m_catalogTable,&QTableWidget::itemSelectionChanged,this,&ManagementDialog::updateCatalogControls);
  connect(catalogSearch,&QLineEdit::textChanged,this,[this](const QString& query){for(int row=0;row<m_catalogTable->rowCount();++row){bool match=false;for(int col=0;col<3;++col)match=match||m_catalogTable->item(row,col)->text().contains(query,Qt::CaseInsensitive);m_catalogTable->setRowHidden(row,!match);}if(m_catalogTable->currentRow()>=0 && m_catalogTable->isRowHidden(m_catalogTable->currentRow()))m_catalogTable->clearSelection();updateCatalogControls();});
  connect(m_catalogImport,&QPushButton::clicked,this,[this]{if(m_expired || m_target.isEmpty() || !m_agents || m_catalogTable->selectedItems().isEmpty())return;QJsonArray entries;for(const auto& index:m_catalogTable->selectionModel()->selectedRows())if(!m_catalogTable->isRowHidden(index.row()))entries.append(m_catalogTable->item(index.row(),0)->data(Qt::UserRole).toJsonObject());m_tabs->setCurrentWidget(m_agentPage);if(entries.size()==1)m_agents->importCatalogEntry(entries.first().toObject());else m_agents->importCatalogEntries(entries,false);});
  updateCatalogControls();
  auto* authentication = page(tr("인증 안내"));
  auto* help = new QLabel(tr("① 192.168.10.212의 관리자 비밀번호로 이 관리 창에 로그인합니다.\n② 대상 PC를 선택하면 보관된 연결 비밀번호로 자동 인증합니다. 기존 비밀번호가 다르면 대상 비밀번호 탭에 한 번 등록하십시오.\n③ 대상 PC는 최초 업데이트 시 초기 비밀번호 192.168.10.212로 전환되며, 이후 중앙에서 조회·변경한 값은 보존됩니다.\nWindows 로그인 비밀번호와는 별개입니다. 모든 원격 작업은 실제 192.168.x.x 내부망 연결에 한정됩니다. 원격제어는 요청할 때마다 대상 PC 사용자가 30초 이내에 승인해야 연결됩니다. 설치·전원 작업은 별도 확인을 따릅니다."),this);
  help->setObjectName("managementAuthenticationHelp");
  authentication->addWidget(help);
  authentication->addStretch();
  refreshAuxiliary();
  for(auto* label : findChildren<QLabel*>()) {
    label->setWordWrap(true);
    label->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
  }
  notice->setMaximumHeight(60);
  split->setStretchFactor(0, 2);
  split->setStretchFactor(1, 3);
  split->setSizes({450, 700});
  m_status = new QLabel(tr("대상 PC를 선택하십시오. 메신저에서 발견한 대화 상대가 자동 표시되며 PC 등록은 필요하지 않습니다."), this);
  m_status->setMaximumHeight(70);
  m_status->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
  m_status->setTextFormat(Qt::PlainText);
  m_status->setWordWrap(true);
  layout->addWidget(m_status);
  auto* exportResult = new QPushButton(tr("최근 관리 조회 결과 저장…"), this);
  layout->addWidget(exportResult);
  connect(exportResult, &QPushButton::clicked, this, [this] {if(!m_resultSession->canSave()||m_result.isEmpty())return;QString html=m_result.value("op")=="health"?m_health->toHtml():"<h2>관리자 조회 결과</h2><pre>"+QString::fromUtf8(QJsonDocument(m_result).toJson(QJsonDocument::Indented)).toHtmlEscaped()+"</pre>";saveAdminView(this,m_resultSession,html,{{"target",m_target},{"result",m_result}}); });
  connect(m_peers, &QTableWidget::itemSelectionChanged, this, &ManagementDialog::choose);
  connect(search, &QLineEdit::textChanged, this, &ManagementDialog::filterPeers);
  connect(m_consoleSession, &AdminViewSession::expired, this, &ManagementDialog::expireConsole);
  connect(m_resultSession, &AdminViewSession::expired, this, &ManagementDialog::clearResults);
  auto* policy = new QTimer(this);
  policy->setInterval(1000);
  connect(policy, &QTimer::timeout, this, [this] {if(!m_consoleSession->designated()){expireConsole();} });
  policy->start();
  m_consoleSession->begin();
  refreshDailyReports();
}
void ManagementDialog::setPeers(const QList<User>& peers) {
  if(m_expired)
    return;
  refreshDailyReports();
  const auto previous=m_online;
  const auto known=m_history.rows();
  QSet<QString> moved;
  m_online.clear();
  for(const auto& user : peers) {
    if(!PeerHistory::visible(user)) continue;
    if(previous.contains(user.id) && (!m_keys.contains(user.id) || previous.value(user.id).address!=user.address)) moved.insert(user.id);
    if(moved.contains(user.id)) m_returned.insert(user.id);
    m_online[user.id]=user;
    m_history.remember(user);
  }
  for(const auto& id:previous.keys())
    if(!m_online.contains(id) || moved.contains(id)) invalidatePeer(id);
  for(const auto& id:m_online.keys())
    if(!m_keys.contains(id)) m_keys.insert(id,++m_nextKey);
  for(const auto& id:known.keys()) if(!m_online.contains(id)) m_returned.insert(id);
  for(auto it=previous.cbegin();it!=previous.cend();++it)
    if(!m_online.contains(it.key()) || moved.contains(it.key())) m_observations.remove(it.key());
  for(const auto& id:m_batch.keys()) {
    if(!m_online.contains(id) || moved.contains(id)) {
      emit cancelInspection(id,m_batch.value(id));
      finishRow(id,{{"message",tr("연결 끊김 또는 주소 변경")}});
    }
  }
  if(!m_target.isEmpty() && (!m_online.contains(m_target) || moved.contains(m_target))) {
    // Discovery can change during a modal editor. Invalidate results without deleting its parent.
    m_diagnostics->adminDiagnosticsStatus(m_target,tr("대상이 대화 상대 목록에서 사라졌습니다. 다시 발견된 뒤 조회하십시오."));
    if(m_agents) { m_agents->setStatus(tr("대상 PC 연결 끊김")); m_agents->setEnabled(false); }
    ++m_auxGeneration;
    m_target.clear();
    if(m_attached) setWindowTitle(tr("M Dashboard · 상세 작업"));
    m_targetPassword->clear(); m_credentialStatus->clear();
    m_authStatus->setText(tr("연결 끊김 · 재연결 후 인증 필요"));
    clearResults();
    m_programs->setTarget({});
    XmlMessage empty; m_diagnostics->setInfo(&empty);
    m_status->setText(tr("연결이 끊겼거나 주소가 변경되었습니다. 재연결 후 대상을 다시 선택하여 인증하세요."));
  }
  renderPeers();
}
void ManagementDialog::invalidatePeer(const QString& id) {
  m_keys.remove(id);
  m_checkedKeys.remove(id);
  if(m_attached && id==m_target) hide();
}

void ManagementDialog::attachDashboard() {
  m_attached=true;
  setAttribute(Qt::WA_DeleteOnClose,false);
  delete m_search->parentWidget();
  m_search=nullptr;
  m_peers=nullptr;
  setWindowTitle(tr("M Dashboard · 상세 작업"));
}

QByteArray ManagementDialog::dashboardRows(const QList<Group>& groups,const QString& self) const {
  if(m_expired || !m_consoleSession->canSave()) return {};
  QMap<QString,QString> names;
  for(const auto& g:groups) names.insert(g.id,g.name);
  QJsonArray rows;
  for(auto it=m_online.cbegin();it!=m_online.cend();++it) {
    const auto& u=it.value();
    const auto key=m_keys.value(it.key());
    if(!key) continue;
    QString state=tr("미확인"), reason=tr("점검 전");
    int row=m_batchRows.value(it.key(),-1);
    if(row>=0 && m_checkedKeys.value(it.key())==key && m_stability->item(row,2)) {
      state=m_stability->item(row,2)->text();
      reason=m_stability->item(row,13)->text().simplified().left(100);
      if(state==tr("미확인")) reason=tr("응답 또는 인증 확인");
      if(reason.isEmpty()) reason=state;
    }
    auto group=names.value(u.group);
    if(group.isEmpty() || group==GRP_DEFAULT) group=tr("기본 그룹");
    const auto verified=m_observations.value(it.key()).toObject();
    QStringList notes;
    for(auto field:{"portSummary","rosterSummary","updateState"}) {
      auto summary=verified.value(field).toString().simplified().left(150);
      if(!summary.isEmpty()) notes.append(summary);
    }
    rows.append(QJsonObject{{"details",notes.join("\n")},{"key",qint64(key)},{"local",it.key()==self},{"name",u.name},
      {"group",group},{"ip",u.address},{"version",u.version},{"state",state},{"reason",reason}});
  }
  return QJsonDocument(rows).toJson(QJsonDocument::Compact)+'\n';
}

bool ManagementDialog::openPanel(quint64 key,int page) {
  if(!m_attached || m_expired || !m_consoleSession->canSave() || QApplication::activeModalWidget()) return false;
  if(page==1 && key==0) {
    m_tabs->setCurrentIndex(1);
  } else {
    if(!key || (page!=0 && page!=2 && page!=3 && page!=4)) return false;
    const auto id=m_keys.key(key);
    if(id.isEmpty() || !m_online.contains(id)) return false;
    m_tabs->setCurrentIndex(0);
    selectTarget(id);
    if(m_target!=id) return false;
    if(page==4) m_tabs->setCurrentWidget(m_agentPage);
    else m_tabs->setCurrentIndex(page);
  }
  showNormal();
  raise();
  activateWindow();
  return true;
}

void ManagementDialog::filterPeers() {
  const auto query=m_search->text().trimmed();
  for(int r=0;r<m_peers->rowCount();++r) {
    const bool match=m_peers->item(r,0)->text().contains(query,Qt::CaseInsensitive) ||
                     m_peers->item(r,1)->text().contains(query,Qt::CaseInsensitive);
    m_peers->setRowHidden(r,!match);
  }
  if(m_peers->currentRow()>=0 && m_peers->isRowHidden(m_peers->currentRow())) {
    m_peers->setCurrentCell(-1,-1);
    choose();
  }
}
void ManagementDialog::renderPeers() {
  if(m_attached) return;
  const auto previous = m_target;
  QSignalBlocker block(m_peers);
  m_peers->setCurrentCell(-1,-1);
  const int scroll=m_peers->verticalScrollBar()->value();
  const auto history=m_history.rows();
  const auto ids = m_online.keys();
  m_peers->setRowCount(ids.size());
  int selectedRow = -1;
  for(int r = 0; r < ids.size(); ++r) {
    const auto id = ids[r];
    const auto stored = m_observations.value(id).toObject();
    const auto row=history.value(id).toObject();
    const auto seen=QDateTime::fromString(row.value("seen").toString(),Qt::ISODate).toLocalTime().toString("yyyy-MM-dd HH:mm:ss");
    const auto state=m_returned.contains(id) ? tr("온라인 · 재발견") : tr("온라인 · 발견 확인");
    QStringList values{row.value("name").toString(),row.value("ip").toString(),row.value("version").toString(),
        state,stored.value("verifiedUtc").toString(),stored.value("updateState").toString(),seen,
        stored.value("portSummary").toString(tr("미확인 · 조회 전")),
        stored.value("rosterSummary").toString(tr("미확인 · 조회 전"))};
    for(int c = 0; c < values.size(); ++c) {
      auto* item = new QTableWidgetItem(values[c]);
      item->setData(Qt::UserRole, id);
      QString detail=values[c];
      if(c==7) detail+=stored.value("portHistory").toString();
      if(c==8) detail+=stored.value("rosterHistory").toString();
      item->setToolTip("<qt>"+detail.toHtmlEscaped().replace("\n","<br>")+"</qt>");
      m_peers->setItem(r, c, item);
    }
    if(id == previous)
      selectedRow = r;
  }
  filterPeers();
  if(selectedRow >= 0 && !m_peers->isRowHidden(selectedRow))
    m_peers->selectRow(selectedRow);
  else if(selectedRow>=0)
    choose();
  m_peers->verticalScrollBar()->setValue(scroll);
}
void ManagementDialog::showDiagnostics(const QString& target,const QJsonObject& snapshot) {
  if(m_expired || target!=m_target || !m_online.contains(target)) return;
  m_diagnostics->showAdminDiagnostics(target,snapshot);
  const auto connection=snapshot.value("목록연결설정점검").toObject();
  QStringList issues;
  int listening=0;
  QStringList pending;
  QString history;
  for(const auto& protocol:QStringList{"UDP","TCP"}) {
    const auto info=connection.value(protocol+"포트점검").toObject();
    const auto state=info.value("현재 상태").toString();
    if(info.contains("오류 포트"))
      history+=tr("\n최근 기록 · %1 %2 · %3 · %4").arg(protocol).arg(info.value("오류 포트").toInt())
          .arg(info.value("오류 구분").toString(),info.contains("복구 UTC")?tr("복구 완료"):tr("복구 미확인"));
    if(state=="수신 중") ++listening;
    else if(state=="자동 재시도 중")
      issues << tr("%1 수신 불가 · %2 · 재시도 중").arg(protocol,info.value("오류 구분").toString(tr("포트 확인 필요")));
    else pending << protocol+" "+(state.isEmpty()?tr("자료 없음"):state);
  }
  auto data=m_observations.value(target).toObject();
  const auto repair=connection.value("목록 자동 복구").toObject();
  data["rosterSummary"]=RosterRecovery::listStatus(connection);
  data["portHistory"]=history;
  QString rosterHistory;
  if(!repair.value("결과").toString().isEmpty())
    rosterHistory=tr("\n최근 기록 · ")+repair.value("결과").toString();
  const auto totals=connection.value("목록 복구 통계").toObject();
  if(!totals.isEmpty())
    rosterHistory+=tr("\n성공 %1 / 실패 %2 / 중단 %3").arg(totals.value("성공").toInt())
        .arg(totals.value("실패").toInt()).arg(totals.value("중단").toInt());
  data["rosterHistory"]=rosterHistory;
  data["portSummary"]=!issues.isEmpty()?tr("비정상 · ")+issues.join(" / "):
      listening==2?tr("정상 · UDP/TCP 수신 중"):tr("미확인 · ")+pending.join(" / ");
  data["verifiedUtc"]=QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
  m_observations[target]=data;
  m_returned.remove(target);
  renderPeers();
}
void ManagementDialog::choose() {
  const int row = m_peers->currentRow();
  const auto target = row >= 0 && m_peers->item(row, 0) ? m_peers->item(row, 0)->data(Qt::UserRole).toString() : QString();
  selectTarget(target);
}
void ManagementDialog::selectTarget(const QString& target) {
  if(!target.isEmpty() && !m_online.contains(target)) return;
  if(target == m_target)
    return;
  m_target = target;
  if(m_attached) setWindowTitle(tr("M Dashboard · %1  %2").arg(m_online.value(target).name,m_online.value(target).address));
  m_targetPassword->clear();m_credentialStatus->clear();
  m_authStatus->setText(tr("인증 상태: 대상 변경 / 조회 전"));
  clearResults();
  m_programs->setTarget(target);
  refreshAuxiliary();
  updateCatalogControls();
  m_approvedHash.clear();
  m_approvedName.clear();
  if(m_tabs->currentWidget() == m_remoteReport->parentWidget()) checkRemote();
}
void ManagementDialog::clearResults() {
  static std::atomic<quint64> serial{0};
  m_generation = ++serial;
  m_waiting = false;
  m_result = {};
  m_resultSession->clear();
  if(m_diagnostics) m_diagnostics->adminDiagnosticsStatus(m_target, tr("잠김: 다시 인증하여 조회하십시오."));
  m_health->clear();
  m_remoteReport->clear();
  for(auto* table : {m_processes, m_services, m_updates})
    table->setRowCount(0);
}
bool ManagementDialog::submit(QJsonObject command, bool confirm) {
  if(m_expired || m_target.isEmpty() || m_waiting)
    return false;
  if(!m_online.contains(m_target)) {
    m_status->setText(tr("대상이 현재 대화 상대 목록에 없습니다."));
    return false;
  }
  if(confirm && plainQuestion(this, tr("관리 작업 확인"), tr("대상: %1 (%2)\n작업: %3\n%4\n계속하시겠습니까?").arg(m_online.value(m_target).name, m_online.value(m_target).address, operationName(command.value("op").toString()), command.value("name").toString())) != QMessageBox::Yes)
    return false;
  if(m_expired)
    return false;
  static std::atomic<quint64> serial{1000000};
  m_generation = ++serial;
  m_waiting = true;
  m_operation=command.value("op").toString();
  m_result = {};
  m_resultSession->clear();
  m_status->setText(tr("대상 PC 비밀번호 인증 중… (별도 등록 승인 없음)"));
  emit operationRequested(m_target, m_generation, command);
  if(command.value("op")=="agent-scan"){const auto target=m_target;const auto token=m_generation;QTimer::singleShot(18000,this,[this,target,token]{if(pending(target,token)){emit cancelInspection(target,token);status(target,token,tr("지금 검사 시간이 초과되었습니다. 연결·비밀번호·대상 버전을 확인하고 다시 시도하십시오."));}});}
  return true;
}
QJsonObject ManagementDialog::selected(QTableWidget* table) const {
  const int row = table->currentRow();
  return row >= 0 && table->item(row, 0) ? table->item(row, 0)->data(Qt::UserRole).toJsonObject() : QJsonObject();
}
void ManagementDialog::status(const QString& target, quint64 generation, const QString& text) {
  if(batchPending(target,generation)) { finishRow(target,{{"message",text}}); return; }
  if(target != m_target || generation != m_generation || !m_waiting)
    return;
  m_waiting = false;
  if(m_operation=="remote-health") showRemoteReport({});
  if(m_operation.startsWith("credential-"))m_credentialStatus->setText(text);
  if(m_operation=="agent-scan" && m_agents){m_agents->setStatus(text);m_agents->setScanStatus(text);}
  m_operation.clear();
  m_status->setText(text);
}
void ManagementDialog::result(const QString& target, quint64 generation, const QJsonObject& data) {
  if(batchPending(target,generation)) { finishRow(target,data); return; }
  if(m_expired)
    return;
  if(target != m_target || generation != m_generation || !m_waiting)
    return;
  if(m_operation=="remote-health") {
    const auto report = data.value("report").toObject();
    if(!data.value("ok").toBool() || data.value("op")!="remote-health" || report.isEmpty()) {
      status(target,generation,tr("점검 응답 없음. 대상 PC 버전과 연결을 확인하세요."));
      return;
    }
    m_waiting = false;
    m_operation.clear();
    showRemoteReport(report);
    m_status->setText(tr("원격제어 점검 완료 · 응답 시점 기준"));
    return;
  }
  if(m_operation.startsWith("credential-")){m_waiting=false;m_operation.clear();const auto secret=data.value("password").toString();m_credentialStatus->setText(data.value("message").toString());if(data.value("ok").toBool() && !secret.isEmpty() && secret.size()<=1024){m_targetPassword->setText(secret);emit credentialVerified(target,secret);}return;}
  const bool manual=m_operation=="agent-scan";
  m_waiting = false;m_operation.clear();
  m_result = data;
  if(manual) {
    if(m_agents)m_agents->setScanResult(data);
    const auto report=data.value("report").toObject();
    if(data.value("ok").toBool() && data.value("op").toString()=="agent-scan" && report.value("kind").toString()=="manual" && AgentDailyMonitor::validReport(report)) {
      const auto user=m_online.value(target);
      const int saved=AgentDailyMonitor::receive(target,user.name,user.address,report);
      const int count=report.value("matches").toArray().size();
      m_status->setText(data.value("message").toString()+(saved<0?tr(" 알림 기록 저장에는 실패했습니다."):QString()));
      m_resultSession->begin();refreshDailyReports();
      if(saved!=0)emit manualScanNotification(tr("%1 (%2) 지금 검사 완료: %3").arg(user.name,user.address,AgentDailyMonitor::reportSummary(report)),AgentDailyMonitor::hasNonReferenceMatches(report));
      AdminAudit::record("agent-manual","read",QString("Immediate scan reply received; matching entries=%1").arg(count));
    } else m_status->setText(data.value("ok").toBool()?tr("지금 검사 결과 검증 실패"):data.value("message").toString(tr("지금 검사 실패")));
    return;
  }
  m_status->setText(data.value("message").toString());
  if(!data.value("ok").toBool())
    return;
  m_resultSession->begin();
  const auto op = data.value("op").toString();
  if(op == "processes")
    tableRows(m_processes, {"name", "pid", "memory", "protected"}, data.value("rows").toArray());
  else if(op == "services")
    tableRows(m_services, {"name", "display", "state", "pid", "protected"}, data.value("rows").toArray());
  else if(op == "updates")
    tableRows(m_updates, {"name", "bytes", "sha256", "receivedUtc"}, data.value("rows").toArray());
  else if(op == "update") {
    auto asset = m_observations.value(target).toObject();
    const auto user = m_online.value(target);
    asset["name"] = user.name.left(128);
    asset["ip"] = user.address;
    asset["version"] = user.version.left(64);
    asset["updateExpected"] = m_approvedName.section('-', 1, 1);
    asset["updateState"] = tr("설치 실행 예약 / 재접속 후 인증 조회 필요");
    m_observations[target] = asset;
    renderPeers();
  } else if(op == "health") {
    QString html = "<h2>PC 종합 점검</h2><table border='1'>";
    const QList<QPair<QString, QString>> fields = {{"수집 시각(UTC)", "collectedUtc"}, {"PC 이름", "host"}, {"PC 식별자", "deviceId"}, {"운영체제", "os"}, {"구조", "architecture"}, {"메신저 버전", "version"}, {"CPU 사용률(약 250ms 표본, %)", "cpuPercent"}, {"메모리 사용률(%)", "memoryPercent"}, {"가동 시간(초)", "uptimeSeconds"}, {"재부팅 등록 상태", "reboot"}};
    for(const auto& field : fields)
      html += "<tr><th>" + field.first + "</th><td>" + (data.contains(field.second) ? esc(data.value(field.second)) : tr("확인 불가")) + "</td></tr>";
    html += "</table><h3>고정 디스크</h3><table border='1'>";
    for(const auto& value : data.value("disks").toArray()) {
      const auto disk = value.toObject();
      html += "<tr><td>" + esc(disk.value("drive")) + "</td><td>" + (disk.contains("error") ? esc(disk.value("error")) : bytes(disk.value("free").toDouble()) + " / " + bytes(disk.value("total").toDouble())) + "</td></tr>";
    }
    html += "</table><h3>최근 24시간 Windows 오류·심각 기록</h3><table border='1'>";
    for(const auto& value : data.value("events").toArray()) {
      const auto event = value.toObject();
      html += "<tr><td>" + esc(event.value("time")) + "</td><td>" + esc(event.value("Channel")) + "</td><td>" + esc(event.value("EventID")) + "</td><td>" + esc(event.value("provider")) + "</td></tr>";
    }
    html += "</table>";
    for(const auto& value : data.value("eventCoverage").toArray())
      html += "<p>" + esc(value) + "</p>";
    m_health->setHtml(html);
    {
      auto asset = m_observations.value(target).toObject();
      const auto old = asset.value("deviceId").toString();
      if(!old.isEmpty() && old != data.value("deviceId").toString())
        m_status->setText(tr("주의: 이 창에서 앞서 조회한 PC 식별자와 현재 응답이 다릅니다. 재설치·설정 초기화·다른 PC 여부를 확인하십시오."));
      else {
        asset["deviceId"] = data.value("deviceId");
        asset["verifiedUtc"] = data.value("collectedUtc");
        asset["version"] = data.value("version");
        asset["host"] = data.value("host");
        if(!asset.value("updateExpected").toString().isEmpty())
          asset["updateState"] = asset.value("updateExpected") == data.value("version") ? tr("인증 조회 버전 일치 확인") : tr("현재 버전이 요청 버전과 다름 / 이력 확인 필요");
        m_observations[target] = asset;
        renderPeers();
      }
    }
  }
}
void ManagementDialog::refreshAuxiliary() {
  static std::atomic<quint64> generation{2000000};
  m_auxGeneration = ++generation;
  XmlMessage info;
  info.addData(XN_USERID,m_target);
  info.addData(XN_NAME,m_online.value(m_target).name);
  info.addData(XN_ADDRESS,m_online.value(m_target).address);
  info.addData(XN_VERSION,m_online.value(m_target).version);
  m_diagnostics->setInfo(&info);
  if(m_agents) { delete m_agents; m_agents=nullptr; }
  m_agents = new AgentManagerDialog(m_target,m_online.value(m_target).name,m_agentPage,m_addresses);
  m_agents->setWindowFlags(Qt::Widget);
  m_agents->setAttribute(Qt::WA_DeleteOnClose,false);
  if(auto* close=m_agents->findChild<QDialogButtonBox*>()) close->hide();
  m_agentPage->layout()->addWidget(m_agents);
  m_agents->setEnabled(!m_target.isEmpty() && !m_expired);
  connect(m_agents,&AgentManagerDialog::catalogRequested,this,[this]{m_tabs->setCurrentWidget(m_catalogPage);});
  const auto target=m_target;
  const auto token=m_auxGeneration;
  connect(m_agents,&AgentManagerDialog::scanCancelled,this,[this,target,token]{if(auxiliaryCurrent(target,token) && m_waiting && m_operation=="agent-scan"){emit cancelInspection(target,m_generation);status(target,m_generation,tr("지금 검사 결과 대기를 취소했습니다."));}});
  connect(m_agents,&AgentManagerDialog::scanRequested,this,[this,target,token]{if(auxiliaryCurrent(target,token) && !submit({{"op","agent-scan"}}))m_agents->setScanStatus(tr("지금 검사를 시작하지 못했습니다. 연결 상태 또는 진행 중인 관리 작업을 확인하십시오."));});
  connect(m_agents,&AgentManagerDialog::operationRequested,this,[this,target,token](const QJsonObject& command) {
    if(auxiliaryCurrent(target,token)) emit agentOperationRequested(target,token,command);
  });
}

void ManagementDialog::remotePending(const QString& peer) {
  if(!m_expired && peer == m_target) showRemoteReport({});
}

void ManagementDialog::scheduleRemoteCheck(const QString& peer) {
  const auto token = m_auxGeneration;
  const auto generation = m_generation;
  QTimer::singleShot(1500,this,[this,peer,token,generation] {
    if(generation == m_generation && auxiliaryCurrent(peer,token) && m_tabs->currentWidget() == m_remoteReport->parentWidget())
      checkRemote();
  });
}

void ManagementDialog::checkRemote() {
  if(m_expired || m_target.isEmpty() || m_waiting) return;
  showRemoteReport({});
  submit({{"op","remote-health"}});
}

void ManagementDialog::showRemoteReport(const QJsonObject& report) {
  const auto local = TerminationDiagnostics::remoteReport(m_target);
  const auto a = local.value("rows").toArray();
  const auto b = report.value("rows").toArray();
  auto time = [](const QJsonValue& stamp) {
    auto dt = QDateTime::fromString(stamp.toString(),Qt::ISODateWithMs);
    return dt.isValid() ? dt.toLocalTime().toString("yyyy-MM-dd HH:mm:ss") : QString("—");
  };
  auto process = [&](const QJsonObject& obj) {
    if(!obj.value("pid").toInt()) return tr("확인 불가 · 응답 전 또는 기록 없음");
    return tr("실행 중 (PID %1) · %2").arg(obj.value("pid").toInt()).arg(time(obj.value("checked")));
  };
  auto continuity = [&](const QJsonObject& row) {
    if(row.isEmpty()) return tr("확인 불가");
    if(row.value("sameRun").toBool()) return tr("실행 유지");
    if(row.value("exit").toString().isEmpty()) return tr("다른 실행 · 종료 시각 미확인");
    return tr("종료 기록 %1 %2").arg(time(row.value("exit")),row.value("code").toString().left(12));
  };
  const QMap<QString,QString> states{{"approved",tr("승인")},{"declined",tr("거부")},
      {"request",tr("요청 기록 · 결과 미확인")},{"timeout",tr("승인 시간 초과")},
      {"noresponse",tr("응답 없음")},{"cancelled",tr("취소")},{"unavailable",tr("연결 거절")}};
  auto input = [&](const QJsonValue& value) {
    return value=="ok" ? tr("처리 성공") : value=="failed" ? tr("처리 실패") : tr("미확인");
  };
  auto desktopChecks = [&](const QJsonObject& admin, const QJsonObject& host) {
    QStringList details;
    QMap<quint64,QJsonObject> viewer, target;
    auto load = [](const QJsonObject& row, QMap<quint64,QJsonObject>& results) {
      for(const auto& item : row.value("desktopChecks").toArray()) {
        const auto check = item.toObject();
        const auto id = check.value("id").toString().toULongLong();
        if(id) results.insert(id,check);
        if(results.size()>=3) break;
      }
    };
    load(admin,viewer);
    load(host,target);
    auto ids = viewer;
    for(auto it=target.cbegin();it!=target.cend();++it) ids.insert(it.key(),it.value());
    if(ids.isEmpty()) details << tr("권한 확인 등 화면 전환 · 일시정지 기록 없음");
    for(auto it=ids.cend();it!=ids.cbegin() && details.size()<3;) {
      const auto id=(--it).key();
      const auto a=viewer.value(id), b=target.value(id);
      const auto left=a.value("result").toString(), right=b.value("result").toString();
      const bool both=!a.isEmpty() && !b.isEmpty();
      const auto pause=both ? tr("일시정지 성공") : tr("일시정지 한쪽만 확인");
      QString outcome;
      if(left=="timeout" || right=="timeout")
        outcome=tr("자동 재개 실패 · 3분 초과");
      else if(left=="interrupted" || right=="interrupted")
        outcome=tr("자동 재개 중단 · 연결 종료");
      else if(left=="superseded" || right=="superseded")
        outcome=tr("자동 재개 미확인 · 다시 일시정지");
      else if((left=="displayed" || left=="view-only") && right=="confirmed") {
        outcome=tr("자동 재개 성공");
        if(b.value("inputBlocked").toBool()) outcome+=tr(" · 이후 입력 거부로 보기 전용 전환");
        else if(left=="view-only") outcome+=tr(" · 보기 전용");
      } else if(left=="displayed" || left=="view-only")
        outcome=tr("새 화면 수신 · 대상 PC 확인 미완료");
      else if(both && left=="paused" && right=="paused" && admin.value("sameRun").toBool()
              && host.value("sameRun").toBool() && !host.contains("ended"))
        outcome=tr("자동 재개 대기 중 · 최대 3분");
      else outcome=tr("자동 재개 미확인");
      const auto record=b.isEmpty() ? a : b;
      const auto end=record.value("finish");
      const auto range=time(record.value("start")) + (end.isString() ? tr(" → %1").arg(time(end)) : QString());
      details << tr("  %1  /  %2  ·  %3").arg(pause,outcome,range);
    }
    return details;
  };
  QStringList lines{tr("관리자 PC   %1").arg(process(local)),tr("대상 PC       %1").arg(process(report))};
  bool pair = a.size() >= 2 && b.size() >= 2;
  bool alive = pair;
  for(int i=0; pair && i<2; ++i) {
    const auto x=a.at(i).toObject(), y=b.at(i).toObject();
    pair = x.value("state")=="declined" && y.value("state")=="declined"
        && !x.value("id").toString().isEmpty() && x.value("id")==y.value("id");
    alive = alive && x.value("sameRun").toBool() && y.value("sameRun").toBool();
  }
  lines << (pair ? (alive ? tr("연속 거부 2회 확인 · 양쪽 실행 유지") : tr("연속 거부 2회 확인 · 실행 변경 있음"))
                 : tr("최근 두 요청의 연속 거부 미확인"));
  if(a.isEmpty()) lines << tr("관리자 PC에 이 대상의 요청 기록이 없습니다.");
  for(const auto& value : a) {
    const auto x=value.toObject();
    QJsonObject y;
    for(const auto& candidate : b)
      if(candidate.toObject().value("id")==x.value("id")) { y=candidate.toObject(); break; }
    lines << "" << tr("%1   관리자 수신  %2  /  대상 결정  %3").arg(time(x.value("time")),
        states.value(x.value("state").toString(),tr("미확인")),states.value(y.value("state").toString(),tr("미확인")));
    lines << tr("관리자 PC  %1  /  대상 PC  %2").arg(continuity(x),continuity(y));
    if(y.value("state")=="approved") {
      lines << tr("연결  %1  /  공유 종료  %2").arg(time(y.value("connected")),time(y.value("ended")));
      lines << tr("마우스 클릭  %1  /  키보드  %2").arg(input(y.value("mouse")),input(y.value("key")));
    }
    if(x.value("state")=="approved" || y.value("state")=="approved")
      lines << desktopChecks(x,y);
  }
  m_remoteReport->setPlainText(lines.join('\n'));
}

void ManagementDialog::expireConsole() {
  if(m_expired)
    return;
  m_expired = true;
  setAttribute(Qt::WA_DeleteOnClose,true);
  if(m_attached) hide();
  stopBatch();
  m_stability->setRowCount(0);
  m_checkedKeys.clear();
  m_batchRows.clear();
  m_reports.clear();
  updateBatch();
  updateCatalogControls();
  clearResults();
  m_programs->setTarget({});
  if(m_agents) { m_agents->setStatus(tr("관리자 세션 만료")); m_agents->setEnabled(false); }
  ++m_auxGeneration;
  m_observations={};
  m_targetPassword->clear();if(m_peers) m_peers->setRowCount(0);
  m_dailyReports->setRowCount(0);
  m_status->setText(tr("관리자 세션이 만료되었거나 내부망 연결이 해제되었습니다. 다시 인증하여 여십시오."));
  auto* pendingClose = new QTimer(this);
  pendingClose->setInterval(100);
  connect(pendingClose, &QTimer::timeout, this, [this, pendingClose] {if(QApplication::activeModalWidget())return;pendingClose->stop();pendingClose->deleteLater();if(m_attached) deleteLater();else close(); });
  pendingClose->start();
}

void ManagementDialog::authenticationProgress(const QString& target,const QString& text) {
  if(!m_expired && target==m_target) m_authStatus->setText(tr("인증 상태: ")+text);
}

void ManagementDialog::refreshDailyReports() {
  if(m_expired || !m_consoleSession->designated()) { m_dailyReports->setRowCount(0); return; }
  const int selectedRow=m_dailyReports->currentRow();
  const auto selectedPeer=selectedRow>=0 && m_dailyReports->item(selectedRow,0)?m_dailyReports->item(selectedRow,0)->data(Qt::UserRole).toString():QString();
  QSignalBlocker block(m_dailyReports);
  const auto reports=AgentDailyMonitor::received();
  m_dailyReports->setRowCount(0);
  for(int i=reports.size()-1;i>=0;--i){
    const auto report=reports[i].toObject();
    auto payload=report;payload.remove("peer");payload.remove("peerName");payload.remove("address");
    if(!AgentDailyMonitor::validReport(payload))continue;
    QStringList matches;for(const auto& v:report.value("matches").toArray()){const auto m=v.toObject();matches<<AgentDailyMonitor::detectionLabel(m)+" / "+m.value("name").toString()+" / "+m.value("executable").toString()+QString(" (%1)").arg(m.value("count").toInt());}
    if(matches.isEmpty())matches<<tr("발견 없음");
    if(report.value("truncated").toBool())matches<<tr("일부 항목 생략");
    const auto time=QDateTime::fromString(report.value("time").toString(),Qt::ISODateWithMs).toOffsetFromUtc(9*3600).toString("yyyy-MM-dd HH:mm:ss");
    const QStringList cells{time,report.value("peerName").toString(),report.value("address").toString(),matches.join("; "),report.value("kind").toString()=="manual"?tr("지금 검사"):tr("일일 검사")};
    const int row=m_dailyReports->rowCount();m_dailyReports->insertRow(row);
    for(int c=0;c<cells.size();++c){auto* item=new QTableWidgetItem(cells[c]);item->setData(Qt::UserRole,report.value("peer").toString());m_dailyReports->setItem(row,c,item);}
    if(report.value("peer").toString()==selectedPeer)m_dailyReports->selectRow(row);
  }
}

void ManagementDialog::updateCatalogControls() {
  bool visible=false;for(int row=0;row<m_catalogTable->rowCount();++row)visible=visible||!m_catalogTable->isRowHidden(row);
  findChild<QPushButton*>("agentReferenceSelectAll")->setEnabled(visible);
  findChild<QPushButton*>("agentReferenceClearSelection")->setEnabled(!m_catalogTable->selectedItems().isEmpty());
  const int row=m_catalogTable->currentRow();const bool selected=row>=0 && !m_catalogTable->selectedItems().isEmpty();
  const auto entry=selected?m_catalogTable->item(row,0)->data(Qt::UserRole).toJsonObject():QJsonObject();
  bool applicable=false;for(const auto& index:m_catalogTable->selectionModel()->selectedRows())if(!m_catalogTable->isRowHidden(index.row()) && !m_catalogTable->item(index.row(),0)->data(Qt::UserRole).toJsonObject().value("domain").toBool())applicable=true;
  const bool enabled=applicable && !m_target.isEmpty() && !m_expired;
  m_catalogImport->setEnabled(enabled);
  if(auto* block=findChild<QPushButton*>("agentCatalogBatchBlock"))block->setEnabled(enabled);
  m_catalogDetails->setPlainText(selected?entry.value("details").toString()+(entry.value("domain").toBool()?tr("\n이 항목은 도메인 참고 자료이며 실행 파일 설정으로 가져오지 않습니다."):QString()):tr("기준표에서 항목을 선택하십시오."));
}

void ManagementDialog::startBatch(bool live) {
  if(m_expired || !m_batch.isEmpty() || !m_queue.isEmpty() || !m_consoleSession->designated()) return;
  m_stability->setRowCount(0);
  m_checkedKeys.clear();
  m_batchRows.clear();
  m_reports.clear();
  m_liveBatch=live;
  const auto headers=live?StabilityReport::liveHeaders():StabilityReport::headers();
  m_stability->setColumnCount(headers.size());
  m_stability->setHorizontalHeaderLabels(headers);
  auto* header=m_stability->horizontalHeader();
  header->moveSection(header->visualIndex(13),3);
  header->setSectionResizeMode(13,QHeaderView::Interactive);
  header->resizeSection(13,260);
  if(live) {
    int position=4;
    for(int column:{17,24,25,23,18,19,20,21,26,27,28,29,30,31,22})
      header->moveSection(header->visualIndex(column),position++);
  }
  for(auto it=m_online.cbegin();it!=m_online.cend();++it) {
    const auto id=it.key();
    const int row=m_stability->rowCount();
    m_stability->insertRow(row);
    m_checkedKeys[id]=m_keys.value(id);
    m_batchRows.insert(id,row);
    m_queue.append(id);
    const auto& peer=it.value();
    const QStringList initial{peer.name,peer.address,tr("대기")};
    for(int c=0;c<m_stability->columnCount();++c)
      m_stability->setItem(row,c,new QTableWidgetItem(initial.value(c,"—")));
  }
  advanceBatch();
}

void ManagementDialog::advanceBatch() {
  if(m_expired) return;
  if(!m_consoleSession->designated()) { expireConsole(); return; }
  static std::atomic<quint64> serial{quint64(1)<<48};
  while(!m_queue.isEmpty() && m_batch.size()<3) {
    const auto id=m_queue.takeFirst();
    const auto row=m_batchRows.value(id);
    const quint64 token=++serial;
    m_batch.insert(id,token);
    if(!m_online.contains(id) || m_online.value(id).address!=m_stability->item(row,1)->text()) {
      finishRow(id,{{"message",tr("연결 끊김 또는 주소 변경")}});
      continue;
    }
    m_stability->item(row,2)->setText(tr("점검 중"));
    QTimer::singleShot(m_liveBatch?40000:18000,this,[this,id,token] {
      if(!batchPending(id,token)) return;
      emit cancelInspection(id,token);
      finishRow(id,StabilityReport::timeoutResult());
    });
    QJsonObject query{{"op","stability"}};
    if(m_liveBatch) query["probe"]=true;
    emit operationRequested(id,token,query);
  }
  updateBatch();
}

void ManagementDialog::finishRow(const QString& id,const QJsonObject& data) {
  if(!m_batch.remove(id)) return;
  const int row=m_batchRows.value(id);
  auto report=data;
  report["checkedAt"]=StabilityReport::localTime(QDateTime::currentDateTime());
  m_reports.insert(row,report);
  renderStability(row,report);
  QTimer::singleShot(0,this,&ManagementDialog::advanceBatch);
}

void ManagementDialog::renderStability(int row,const QJsonObject& data) {
  bool error=false;
  auto cells=StabilityReport::cells(data,error,m_period->currentIndex());
  const bool unknown=cells.first()==tr("조회 실패");
  if(m_liveBatch) {
    bool failed=false;
    const auto live=StabilityReport::liveCells(data,failed);
    cells+=live;
    const auto report=data.value("report").toObject();
    const auto resource=report.value("resources").toObject();
    if(!resource.value("enough").toBool() || resource.value("memoryGrowth").toBool() ||
            resource.value("handleGrowth").toBool() || !report.value("dump").toObject().value("enabled").toBool())
      cells[0]=tr("주의");
    if(!unknown && cells[11].isEmpty()) {
      if(live.at(1)==tr("응답 없음")) cells[11]=tr("감시 프로세스 응답 없음");
      else if(live.at(2)==tr("실패")) cells[11]=tr("시험 종료 감지 실패");
      else if(live.at(3)==tr("실패")) cells[11]=tr("시험 재실행 실패");
      else if(live.at(4)==tr("제한")) cells[11]=tr("자동 복구 조건 미충족");
      else if(failed || cells[0]==tr("주의")) cells[11]=live.at(5);
    }
    error=error || failed;
  }
  if(unknown) cells[0]=tr("미확인");
  else if(error) cells[0]=tr("비정상");
  else if(cells[0]==tr("주의")) {
    cells[0]=tr("확인 필요");
    if(cells[11].isEmpty()) cells[11]=cells[3].contains("백업")?tr("백업에서 목록 복원"):tr("자동 재실행 기록 확인");
  }
  if(cells[11].isEmpty() && cells[0]==tr("정상")) cells[11]=tr("점검 완료");
  for(int i=0;i<cells.size();++i) {
    auto* cell=m_stability->item(row,i+2);
    cell->setText(cells.at(i));
    cell->setToolTip(Qt::convertFromPlainText(cells.at(i)));
  }
  m_stability->item(row,2)->setData(Qt::UserRole,error);
}

void ManagementDialog::stopBatch() {
  const auto active=m_batch;
  m_batch.clear();
  auto remaining=m_queue;
  m_queue.clear();
  for(auto it=active.begin();it!=active.end();++it) {
    remaining.append(it.key());
    emit cancelInspection(it.key(),it.value());
  }
  for(const auto& id:remaining) m_stability->item(m_batchRows.value(id),2)->setText(tr("중지"));
  updateBatch();
}

void ManagementDialog::updateBatch() {
  int abnormal=0,unknown=0,attention=0,visible=0,stopped=0;
  const int total=m_stability->rowCount();
  for(int row=0;row<total;++row) {
    const auto* item=m_stability->item(row,2);
    const bool error=item->data(Qt::UserRole).toBool();
    if(item->text()==tr("비정상")) ++abnormal;
    if(item->text()==tr("미확인")) ++unknown;
    if(item->text()==tr("확인 필요")) ++attention;
    if(item->text()==tr("중지")) ++stopped;
    if(!m_reports.contains(row)) m_stability->item(row,StabilityReport::headers().size()-1)->setText(m_period->currentText());
    const bool hide=StabilityReport::hidden(m_errorsOnly->isChecked(),error);
    m_stability->setRowHidden(row,hide);
    if(!hide) ++visible;
  }
  const int pendingCount=m_batch.size()+m_queue.size();
  m_progress->setText(tr("전체 %1 · 점검 완료 %2 · 비정상 %3 · 확인 필요 %4 · 미확인 %5 · 중지 %6 · 표시 %7")
      .arg(total).arg(m_reports.size()).arg(abnormal).arg(attention).arg(unknown).arg(stopped).arg(visible));
  m_runBatch->setEnabled(!pendingCount && !m_expired);
  m_liveButton->setEnabled(!pendingCount && !m_expired);
  m_cancelBatch->setEnabled(pendingCount>0);
  m_saveBatch->setEnabled(!pendingCount && visible && !m_expired);
}

void ManagementDialog::saveBatch() {
  if(!m_saveBatch->isEnabled() || !m_consoleSession->canSave()) return;
  const auto path=QFileDialog::getSaveFileName(this,tr("표시 결과 저장"),
      "PC-stability-"+QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss")+".csv","CSV (*.csv)");
  if(path.isEmpty() || m_expired || !m_consoleSession->canSave()) return;
  if(!StabilityReport::saveCsv(path,m_stability))
    QMessageBox::warning(this,tr("점검 결과 저장 실패"),tr("파일의 쓰기 권한과 사용 여부를 확인하십시오."));
  else m_progress->setText(tr("저장 완료 · %1").arg(path));
}
