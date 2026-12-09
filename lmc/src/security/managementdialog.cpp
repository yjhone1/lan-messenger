// SPDX-License-Identifier: GPL-3.0-or-later
#include "managementdialog.h"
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
#include <QSpinBox>
#include <QInputDialog>
#include <QMessageBox>
#include <QTabWidget>
#include <QJsonDocument>
#include <QJsonArray>
#include <QStandardPaths>
#include <QSaveFile>
#include <QFile>
#include <QFileInfo>
#include <QFileDialog>
#include <QDir>
#include <QTimer>
#include <QSignalBlocker>
#include <QApplication>
#include <atomic>

namespace {
QMessageBox::StandardButton plainQuestion(QWidget* parent, const QString& title, const QString& text, QMessageBox::StandardButtons buttons = QMessageBox::Yes | QMessageBox::No, QMessageBox::StandardButton defaultButton = QMessageBox::No) {
  QMessageBox prompt(QMessageBox::Question, title, text, buttons, parent);
  prompt.setTextFormat(Qt::PlainText);
  prompt.setDefaultButton(defaultButton);
  return static_cast<QMessageBox::StandardButton>(prompt.exec());
}
} // namespace
namespace {
QString registryPath() {
  return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + "/management/pcs.json";
}
QString esc(const QJsonValue& value) {
  return value.toVariant().toString().toHtmlEscaped();
}
QString operationName(const QString& op) {
  const QMap<QString, QString> names{{"health", "종합 점검"}, {"processes", "프로세스 조회"}, {"services", "서비스 조회"}, {"audit", "작업 이력 조회"}, {"updates", "수신 설치 파일 조회"}, {"kill", "프로세스 종료"}, {"service-start", "서비스 시작"}, {"service-stop", "서비스 정지"}, {"service-restart", "서비스 재시작"}, {"lock", "화면 잠금"}, {"restart", "예약 재부팅"}, {"shutdown", "예약 종료"}, {"cancel-power", "예약 취소"}, {"update", "메신저 업데이트"}, {"enroll", "관리 키 등록"}};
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
ManagementDialog::ManagementDialog(QWidget* parent, AdminViewSession::AddressProvider addresses) : QDialog(parent) {
  setAttribute(Qt::WA_DeleteOnClose);
  setWindowTitle(tr("관리자 PC 관리"));
  resize(1180, 760);
  m_consoleSession = new AdminViewSession(this, addresses);
  m_resultSession = new AdminViewSession(this, addresses);
  auto* layout = new QVBoxLayout(this);
  auto* notice = new QLabel(tr("원격 작업: 192.168.x.x 내부망 / 대상 PC 관리자 인증은 매번 필요 / 조회 버튼을 누른 건만 수집합니다."), this);
  notice->setWordWrap(true);
  layout->addWidget(notice);
  auto* split = new QSplitter(this);
  layout->addWidget(split, 1);
  auto* left = new QWidget(split);
  auto* leftLayout = new QVBoxLayout(left);
  auto* search = new QLineEdit(left);
  search->setPlaceholderText(tr("이름·IP·부서·담당자 검색"));
  leftLayout->addWidget(search);
  m_peers = new QTableWidget(0, 8, left);
  m_peers->setObjectName("managementPeers");
  m_peers->setHorizontalHeaderLabels({tr("대화명 / PC명"), tr("IP"), tr("부서"), tr("담당자"), tr("버전"), tr("목록 상태"), tr("마지막 인증 조회"), tr("업데이트 확인")});
  m_peers->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_peers->setSelectionMode(QAbstractItemView::SingleSelection);
  m_peers->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_peers->horizontalHeader()->setStretchLastSection(true);
  leftLayout->addWidget(m_peers);
  auto* asset = new QPushButton(tr("선택 PC 등록 / 부서·담당자 편집"), left);
  leftLayout->addWidget(asset);
  connect(asset, &QPushButton::clicked, this, &ManagementDialog::editAsset);
  auto* forget = new QPushButton(tr("선택 PC 등록 해제"), left);
  leftLayout->addWidget(forget);
  connect(forget, &QPushButton::clicked, this, [this] {if(m_target.isEmpty() || !m_assets.contains(m_target))return; if(plainQuestion(this,tr("등록 해제"),tr("관리 목록에서만 제거합니다. 대상 PC의 설정이나 권한은 변경하지 않습니다. 계속하시겠습니까?"))==QMessageBox::Yes){m_assets.remove(m_target);saveRegistry();renderPeers();} });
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
  button(overview, tr("이 조회 결과 저장… (212 관리자 PC)"), [this] {if(m_resultSession->canSave() && m_result.value("op")=="health")saveAdminView(this,m_resultSession,m_health->toHtml(),{{"target",m_target},{"result",m_result}}); });
  button(overview, tr("기존 관리자 상태·종료 점검 열기"), [this] {if(!m_target.isEmpty())emit diagnosticsRequested(m_target); });
  button(overview, tr("원격 화면 제어 신청"), [this] {if(!m_target.isEmpty())emit remoteRequested(m_target); });
  button(overview, tr("AI 에이전트 허용·차단 관리"), [this] {if(!m_target.isEmpty())emit agentsRequested(m_target); });
  m_programs = new InstalledProgramsView(this, addresses);
  m_tabs->addTab(m_programs, tr("프로그램·비교"));
  connect(m_programs, &InstalledProgramsView::queryRequested, this, &ManagementDialog::installedProgramsRequested);
  auto* processes = page(tr("프로세스"));
  button(processes, tr("관리자 인증 후 프로세스 조회"), [this] { submit({{"op", "processes"}}); });
  m_processes = table(processes, {tr("프로그램"), tr("PID"), tr("메모리 바이트"), tr("보호 항목")});
  button(processes, tr("선택 프로세스 종료…"), [this] {const auto row=selected(m_processes);if(row.isEmpty() || row.value("protected").toBool())return;submit({{"op","kill"},{"name",row.value("name")},{"pid",row.value("pid")},{"started",row.value("started")}},true); });
  auto* services = page(tr("서비스"));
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
  auto* audit = page(tr("작업 이력"));
  button(audit, tr("대상 PC 관리자 작업 이력 조회"), [this] { submit({{"op", "audit"}}); });
  m_audit = table(audit, {tr("UTC 시각"), tr("분류"), tr("결과"), tr("상세")});
  auto* access = page(tr("등록·권한"));
  auto* keyLabel = new QLabel(tr("이 관리 PC의 관리 키 지문:\n%1\n대상 PC에서 키를 등록하고 조회/변경 권한을 승인해야 합니다. 아래 권한 목록은 이 PC에 접근할 수 있는 관리 키입니다.").arg(ManagementAccess::fingerprint(ManagementAccess::publicKey())), this);
  keyLabel->setTextFormat(Qt::PlainText);
  keyLabel->setWordWrap(true);
  keyLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
  access->addWidget(keyLabel);
  button(access, tr("선택 대상 PC에 이 관리 키 등록 신청…"), [this] { submit({{"op", "enroll"}}, true); });
  m_controllers = table(access, {tr("이 PC에 등록된 관리 키"), tr("권한")});
  button(access, tr("이 PC의 선택 관리 키: 조회만 허용"), [this] { editRole("read"); });
  button(access, tr("이 PC의 선택 관리 키: 조회·변경 허용"), [this] { editRole("write"); });
  button(access, tr("이 PC의 선택 관리 키: 등록 해제"), [this] { editRole({}); });
  refreshControllers();
  for(auto* label : findChildren<QLabel*>()) {
    label->setWordWrap(true);
    label->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
  }
  notice->setMaximumHeight(60);
  split->setStretchFactor(0, 2);
  split->setStretchFactor(1, 3);
  split->setSizes({450, 700});
  m_status = new QLabel(tr("대상 PC를 선택하십시오. 목록은 메신저의 현재 대화 상대 및 수동 등록 PC입니다."), this);
  m_status->setMaximumHeight(70);
  m_status->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
  m_status->setTextFormat(Qt::PlainText);
  m_status->setWordWrap(true);
  layout->addWidget(m_status);
  auto* exportResult = new QPushButton(tr("현재 인증 조회 결과 저장… (212 관리자 PC)"), this);
  layout->addWidget(exportResult);
  connect(exportResult, &QPushButton::clicked, this, [this] {if(!m_resultSession->canSave()||m_result.isEmpty())return;QString html=m_result.value("op")=="health"?m_health->toHtml():"<h2>관리자 조회 결과</h2><pre>"+QString::fromUtf8(QJsonDocument(m_result).toJson(QJsonDocument::Indented)).toHtmlEscaped()+"</pre>";saveAdminView(this,m_resultSession,html,{{"target",m_target},{"result",m_result}}); });
  connect(m_peers, &QTableWidget::itemSelectionChanged, this, &ManagementDialog::choose);
  connect(search, &QLineEdit::textChanged, this, [this](const QString& text) {for(int r=0;r<m_peers->rowCount();++r){bool match=false;for(int c=0;c<5;++c)match=match||m_peers->item(r,c)->text().contains(text,Qt::CaseInsensitive);m_peers->setRowHidden(r,!match);} });
  connect(m_consoleSession, &AdminViewSession::expired, this, &ManagementDialog::expireConsole);
  connect(m_resultSession, &AdminViewSession::expired, this, &ManagementDialog::clearResults);
  auto* policy = new QTimer(this);
  policy->setInterval(1000);
  connect(policy, &QTimer::timeout, this, [this] {if(!RemoteAccess::hasLocalNetwork()){clearResults();close();} });
  policy->start();
  m_consoleSession->begin();
  QFile registry(registryPath());
  if(registry.size() <= 512 * 1024 && registry.open(QIODevice::ReadOnly))
    m_assets = QJsonDocument::fromJson(registry.readAll()).object();
  if(m_assets.size() > 1000)
    m_assets = {};
}
void ManagementDialog::setPeers(const QList<User>& peers) {
  if(m_expired)
    return;
  m_online.clear();
  for(const auto& user : peers)
    if(RemoteAccess::allowedAddress(QHostAddress(user.address)))
      m_online[user.id] = user;
  renderPeers();
}
void ManagementDialog::renderPeers() {
  const auto previous = m_target;
  QSignalBlocker block(m_peers);
  QStringList ids = m_assets.keys();
  for(auto it = m_online.constBegin(); it != m_online.constEnd(); ++it)
    if(!ids.contains(it.key()))
      ids.append(it.key());
  m_peers->setRowCount(ids.size());
  int selectedRow = -1;
  for(int r = 0; r < ids.size(); ++r) {
    const auto id = ids[r];
    const auto stored = m_assets.value(id).toObject();
    const auto user = m_online.value(id);
    QStringList values{m_online.contains(id) ? user.name : stored.value("name").toString(), m_online.contains(id) ? user.address : stored.value("ip").toString(), stored.value("department").toString(), stored.value("owner").toString(), m_online.contains(id) ? user.version : stored.value("version").toString(), m_online.contains(id) ? tr("대화 상대 목록에 있음") : tr("목록에 없음"), stored.value("verifiedUtc").toString(), stored.value("updateState").toString()};
    for(int c = 0; c < values.size(); ++c) {
      auto* item = new QTableWidgetItem(values[c]);
      item->setData(Qt::UserRole, id);
      m_peers->setItem(r, c, item);
    }
    if(id == previous)
      selectedRow = r;
  }
  if(selectedRow >= 0)
    m_peers->selectRow(selectedRow);
}
void ManagementDialog::choose() {
  const int row = m_peers->currentRow();
  const auto target = row >= 0 && m_peers->item(row, 0) ? m_peers->item(row, 0)->data(Qt::UserRole).toString() : QString();
  if(target == m_target)
    return;
  m_target = target;
  clearResults();
  m_programs->setTarget(target);
  m_approvedHash.clear();
  m_approvedName.clear();
}
void ManagementDialog::clearResults() {
  static std::atomic<quint64> serial{0};
  m_generation = ++serial;
  m_waiting = false;
  m_result = {};
  m_resultSession->clear();
  m_health->clear();
  for(auto* table : {m_processes, m_services, m_audit, m_updates})
    table->setRowCount(0);
}
void ManagementDialog::submit(QJsonObject command, bool confirm) {
  if(m_expired || m_target.isEmpty() || m_waiting)
    return;
  if(!m_online.contains(m_target)) {
    m_status->setText(tr("대상이 현재 대화 상대 목록에 없습니다."));
    return;
  }
  if(confirm && plainQuestion(this, tr("관리 작업 확인"), tr("대상: %1 (%2)\n작업: %3\n%4\n계속하시겠습니까?").arg(m_online.value(m_target).name, m_online.value(m_target).address, operationName(command.value("op").toString()), command.value("name").toString())) != QMessageBox::Yes)
    return;
  if(m_expired)
    return;
  static std::atomic<quint64> serial{1000000};
  m_generation = ++serial;
  m_waiting = true;
  m_result = {};
  m_resultSession->clear();
  m_status->setText(tr("대상 PC 관리자 인증 및 관리 키 검증 중…"));
  emit operationRequested(m_target, m_generation, command);
}
QJsonObject ManagementDialog::selected(QTableWidget* table) const {
  const int row = table->currentRow();
  return row >= 0 && table->item(row, 0) ? table->item(row, 0)->data(Qt::UserRole).toJsonObject() : QJsonObject();
}
void ManagementDialog::status(const QString& target, quint64 generation, const QString& text) {
  if(target != m_target || generation != m_generation || !m_waiting)
    return;
  m_waiting = false;
  m_status->setText(text);
}
void ManagementDialog::result(const QString& target, quint64 generation, const QJsonObject& data) {
  if(m_expired)
    return;
  if(target != m_target || generation != m_generation || !m_waiting)
    return;
  m_waiting = false;
  m_result = data;
  m_status->setText(data.value("message").toString());
  if(!data.value("ok").toBool())
    return;
  m_resultSession->begin();
  const auto op = data.value("op").toString();
  if(op == "processes")
    tableRows(m_processes, {"name", "pid", "memory", "protected"}, data.value("rows").toArray());
  else if(op == "services")
    tableRows(m_services, {"name", "display", "state", "pid", "protected"}, data.value("rows").toArray());
  else if(op == "audit")
    tableRows(m_audit, {"time", "category", "result", "detail"}, data.value("rows").toArray());
  else if(op == "updates")
    tableRows(m_updates, {"name", "bytes", "sha256", "receivedUtc"}, data.value("rows").toArray());
  else if(op == "update") {
    auto asset = m_assets.value(target).toObject();
    const auto user = m_online.value(target);
    asset["name"] = user.name.left(128);
    asset["ip"] = user.address;
    asset["version"] = user.version.left(64);
    asset["updateExpected"] = m_approvedName.section('-', 1, 1);
    asset["updateState"] = tr("설치 실행 예약 / 재접속 후 인증 조회 필요");
    m_assets[target] = asset;
    saveRegistry();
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
    if(m_assets.contains(target)) {
      auto asset = m_assets.value(target).toObject();
      const auto old = asset.value("deviceId").toString();
      if(!old.isEmpty() && old != data.value("deviceId").toString())
        m_status->setText(tr("주의: 저장된 PC 식별자와 현재 응답이 다릅니다. 재설치·설정 초기화·다른 PC 여부를 확인하십시오."));
      else {
        asset["deviceId"] = data.value("deviceId");
        asset["verifiedUtc"] = data.value("collectedUtc");
        asset["version"] = data.value("version");
        asset["host"] = data.value("host");
        if(!asset.value("updateExpected").toString().isEmpty())
          asset["updateState"] = asset.value("updateExpected") == data.value("version") ? tr("인증 조회 버전 일치 확인") : tr("현재 버전이 요청 버전과 다름 / 이력 확인 필요");
        m_assets[target] = asset;
        saveRegistry();
        renderPeers();
      }
    }
  }
}
void ManagementDialog::saveRegistry() {
  QDir().mkpath(QFileInfo(registryPath()).absolutePath());
  QSaveFile file(registryPath());
  const auto bytes = QJsonDocument(m_assets).toJson(QJsonDocument::Compact);
  if(bytes.size() > 512 * 1024) {
    QMessageBox::warning(this, tr("저장 제한"), tr("PC 등록 정보가 저장 크기 제한을 초과했습니다."));
    return;
  }
  if(!file.open(QIODevice::WriteOnly) || !file.setPermissions(QFile::ReadOwner | QFile::WriteOwner) || file.write(bytes) != bytes.size() || !file.commit())
    QMessageBox::warning(this, tr("PC 등록 저장 실패"), file.errorString());
}
void ManagementDialog::editAsset() {
  if(m_expired)
    return;
  if(m_target.isEmpty())
    return;
  if(!m_assets.contains(m_target) && m_assets.size() >= 1000)
    return;
  auto asset = m_assets.value(m_target).toObject();
  bool ok = false;
  const auto department = QInputDialog::getText(this, tr("PC 등록"), tr("부서 (최대 100자)"), QLineEdit::Normal, asset.value("department").toString(), &ok);
  if(!ok || m_expired)
    return;
  const auto owner = QInputDialog::getText(this, tr("PC 등록"), tr("담당자 (최대 100자)"), QLineEdit::Normal, asset.value("owner").toString(), &ok);
  if(!ok || m_expired)
    return;
  const auto user = m_online.value(m_target);
  asset["department"] = department.left(100);
  asset["owner"] = owner.left(100);
  if(m_online.contains(m_target)) {
    asset["name"] = user.name.left(128);
    asset["ip"] = user.address;
    asset["version"] = user.version;
  }
  if(m_result.value("op") == "health" && m_result.value("ok").toBool()) {
    asset["deviceId"] = m_result.value("deviceId");
    asset["verifiedUtc"] = m_result.value("collectedUtc");
  }
  m_assets[m_target] = asset;
  saveRegistry();
  renderPeers();
}
void ManagementDialog::refreshControllers() {
  QJsonArray rows;
  const auto list = ManagementAccess::controllers();
  for(auto it = list.constBegin(); it != list.constEnd(); ++it)
    rows.append(QJsonObject{{"key", it.key()}, {"role", it.value().toString() == "write" ? tr("조회·변경") : tr("조회만")}});
  tableRows(m_controllers, {"key", "role"}, rows);
}
void ManagementDialog::editRole(const QString& role) {
  if(m_expired)
    return;
  const auto row = selected(m_controllers);
  if(row.isEmpty())
    return;
  bool ok = false;
  auto password = QInputDialog::getText(this, tr("로컬 관리자 인증"), tr("이 PC의 관리자 비밀번호를 입력하십시오."), QLineEdit::Password, {}, &ok);
  if(!ok || m_expired)
    return;
  const bool valid = AdminAuth::verifyLocalPassword(password);
  password.fill(QChar(0));
  if(!valid) {
    QMessageBox::warning(this, tr("인증 실패"), tr("이 PC의 관리자 비밀번호가 일치하지 않습니다."));
    return;
  }
  if(ManagementAccess::setRole(row.value("key").toString(), role)) {
    AdminAudit::record("management-access", "changed", "Local controller role changed: " + row.value("key").toString() + " role=" + role);
    refreshControllers();
  }
}

void ManagementDialog::expireConsole() {
  if(m_expired)
    return;
  m_expired = true;
  clearResults();
  m_programs->setTarget({});
  m_controllers->setRowCount(0);
  m_peers->setRowCount(0);
  m_status->setText(tr("관리자 세션이 만료되었거나 내부망 연결이 해제되었습니다. 다시 인증하여 여십시오."));
  auto* pendingClose = new QTimer(this);
  pendingClose->setInterval(100);
  connect(pendingClose, &QTimer::timeout, this, [this, pendingClose] {if(QApplication::activeModalWidget())return;pendingClose->stop();pendingClose->deleteLater();close(); });
  pendingClose->start();
}
