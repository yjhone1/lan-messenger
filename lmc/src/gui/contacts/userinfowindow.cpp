/****************************************************************************
**
** This file is part of LAN Messenger.
** 
** Copyright (c) 2010 - 2012 Qualia Digital Solutions.
** 
** Contact:  qualiatech@gmail.com
** 
** LAN Messenger is free software: you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation, either version 3 of the License, or
** (at your option) any later version.
**
** LAN Messenger is distributed in the hope that it will be useful,
** but WITHOUT ANY WARRANTY; without even the implied warranty of
** MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
** GNU General Public License for more details.
**
** You should have received a copy of the GNU General Public License
** along with LAN Messenger.  If not, see <http://www.gnu.org/licenses/>.
**
****************************************************************************/


#include "userinfowindow.h"
#include "app/rosterrecovery.h"
#include "gui/main/mainwindow.h"
#include "capture/capturewindow.h"
#include <QFrame>
#include <QTextCursor>
#include <QJsonDocument>
#include <QJsonArray>
#include <QTimer>
#include <QLabel>
#include <QMessageBox>
#include <QSignalBlocker>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QGridLayout>
#include "security/terminationdiagnostics.h"

namespace {
QString reportTime(const QString& text) {
  const auto date = QDateTime::fromString(text, Qt::ISODateWithMs);
  if(!date.isValid() || date.timeSpec() == Qt::LocalTime) return text.isEmpty() ? QStringLiteral("정보 없음") : text;
  return date.toOffsetFromUtc(9 * 3600).toString("yyyy-MM-dd HH:mm:ss 'KST'");
}
QString rosterReport(const QJsonObject& snapshot,const QString& name) {
  const auto c=snapshot.value("목록연결설정점검").toObject();
  const auto d=c.value("목록 복구 통계").toObject();
  const auto latest=c.value("목록 자동 복구").toObject();
  const auto empty=d.value("최근 0명 점검").toObject();
  QString html="<h2>대화 상대 목록 점검</h2><p>"+name.toHtmlEscaped()+" · "+
      reportTime(snapshot.value("조회시각_UTC").toString()).toHtmlEscaped()+"</p>";
  const QString table="<table border='1' cellspacing='0' cellpadding='5' width='100%'>";
  html+=table;
  const auto row=[&](const QString& label,const QString& value) {
    html+="<tr><th align='left'>"+label.toHtmlEscaped()+"</th><td>"+value.toHtmlEscaped()+"</td></tr>";
  };
  row("목록 점검",RosterRecovery::listStatus(c));
  for(const auto& key:QStringList{"표시 대상 인원","그룹 배치 인원","현재 펼친 목록 인원","그룹에 없는 인원"})
    row(key,c.value(key).toVariant().toString());
  for(const auto& key:QStringList{"오프라인 보관 인원","시작 통신 상태","그룹 불러오기","그룹 저장 및 백업"})
    if(c.contains(key)) row(key,c.value(key).toVariant().toString());
  const auto runs=snapshot.value("종료원인점검").toObject().value("runs").toArray();
  for(const auto& entry:runs) {
    const auto run=entry.toObject();
    if(run.value("currentSession").toBool()) {
      row("현재 실행",reportTime(run.value("startUtc").toString())+
          (run.value("automaticRestart").toBool()?" · 자동 재실행":""));
      if(run.contains("bootSeconds")) row("부팅 후 실행 시점",QString::number(run.value("bootSeconds").toDouble())+"초");
    } else {
      const auto observed=run.value("observation").toObject();
      row("직전 종료",reportTime(observed.value("exitUtc").toString(run.value("finish").toObject().value("time").toString()))+
          " "+observed.value("exitCode").toString());
      row("직전 자동 재실행",observed.value("recovery").toString("요청 기록 없음"));
      break;
    }
  }
  row("어댑터 / IP",c.value("현재어댑터").toString()+" / "+c.value("현재IP").toString());
  for(const auto& protocol:QStringList{"UDP","TCP"}) {
    const auto info=c.value(protocol+"포트점검").toObject();
    row(protocol+" 수신",info.value("현재 상태").toString("정보 없음")+" "+info.value("현재 수신 포트").toVariant().toString());
  }
  row("검색 신호 수신 횟수",c.value("검색신호수신횟수").toVariant().toString());
  row("마지막 검색 신호",reportTime(c.value("마지막검색신호_UTC").toString()));
  row("최근 자동 복구",latest.value("결과").toString(c.contains("목록 자동 복구")?"기록 없음":"자료 없음"));
  if(d.isEmpty()) return html+"</table><p>통계와 0명 점검 자료가 없습니다. 대상 PC의 버전을 확인하세요.</p>";
  if(!empty.isEmpty()) {
    row("최근 0명 점검",reportTime(empty.value("점검 UTC").toString())+" · "+empty.value("진단").toString());
    if(empty.contains("재검색 UTC")) row("자동 재검색",reportTime(empty.value("재검색 UTC").toString()));
    if(empty.contains("재발견 UTC")) row("다시 발견한 시각",reportTime(empty.value("재발견 UTC").toString()));
  }
  html+="</table><p>수신 포트가 열려 있어도 다른 PC와 통신되는지는 확정할 수 없습니다.</p>";
  html+=QString("<h3>자동 복구 누적 · 성공 %1건 / 실패 %2건 / 중단 %3건</h3>")
      .arg(d.value("성공").toInt()).arg(d.value("실패").toInt()).arg(d.value("중단").toInt());
  html+="<p>통계 기능 적용 이후의 실제 자동 복구만 집계합니다. 모의시험과 0명 재검색은 제외합니다.</p>";
  html+="<h3>복구 이력 · 최근 20건</h3>";
  const auto history=d.value("이력").toArray();
  if(history.isEmpty()) return html+"완료된 복구 이력이 없습니다.";
  html+=table+"<tr><th>오류 시각 / 구분</th><th>복구 전</th><th>복구 후</th><th>결과 / 재점검 시각</th></tr>";
  for(const auto& item:history) {
    const auto h=item.toObject();
    const auto field=[&](const QString& key){return h.value(key).toString("—").toHtmlEscaped();};
    html+="<tr><td>"+reportTime(h.value("오류 UTC").toString()).toHtmlEscaped()+"<br>"+field("오류 구분")+
        "</td><td>"+field("복구 전")+"</td><td>"+field("복구 후")+"</td><td>"+field("결과")+"<br>"+
        reportTime(h.value("점검 UTC").toString()).toHtmlEscaped()+"</td></tr>";
  }
  return html+"</table>";
}

QString simulateRoster(bool repair) {
  // A separate, hidden tree exercises the same comparison, repair and verification paths.
  lmcMainWindow tree;
  RosterRecovery trial(RosterRecovery::Mode::Simulation);
  const QList<Group> groups{Group(GRP_DEFAULT_ID,GRP_DEFAULT)};
  QList<User> users;
  for(int i=1;i<=3;++i)
    users.append(User(QString::number(i),"","","Test",statusCode[0],GRP_DEFAULT_ID,-1,"","","0"));
  tree.rebuildContacts(groups,users.mid(0,2));
  for(int i=0;i<3;++i)
    trial.check(tree.rosterDiagnostics(users),true,[&]{ if(repair) tree.rebuildContacts(groups,users); });
  const auto result=trial.report();
  const auto totals=trial.diagnostics();
  const bool passed=totals.value(repair?"성공":"실패").toInt()==1 &&
      totals.value("이력").toArray().size()==1;
  return QString("%1 · %2 · %3\n%4 → %5")
      .arg(repair?"복구 성공 모의시험":"복구 실패 모의시험",passed?"시험 통과":"시험 실패",
           result.value("결과").toString("판정 불가"),result.value("복구 전").toString(),
           result.value("복구 후").toString());
}

QString simulateNetworkFault() {
  RosterRecovery trial(RosterRecovery::Mode::Simulation);
  bool searched=false;
  QJsonObject network{{"현재어댑터","Test"},{"현재IP","192.0.2.1"},
                      {"실제UDP",QJsonObject{{"수신소켓바인딩",false}}},{"실제TCP수신포트",0}};
  trial.monitorEmpty(true,network,[&]{ searched=true; });
  const auto fault=trial.diagnostics().value("최근 0명 점검").toObject();
  trial.monitorEmpty(false,{},[&]{ searched=true; });
  const auto restored=trial.diagnostics().value("최근 0명 점검").toObject();
  const auto status=fault.value("진단").toString();
  const bool recovered=!restored.value("재발견 UTC").toString().isEmpty();
  const bool passed=!searched && status=="통신 이상 · UDP 및 TCP 수신 불가" && recovered;
  return QString("통신 장애 모의시험 · %1\n발견 0명 · %2 → %3")
      .arg(passed?"시험 통과":"시험 실패",status,recovered?"사용자 재발견":"재발견 기록 없음");
}

QString reportLabel(const QString& value) {
  static const QMap<QString, QString> labels = {
    {"agent-daily", "AI 일일 검사"}, {"agent-enforcement", "AI 주기 차단"}, {"checked", "검사 완료"}, {"received", "알림 수신"}, {"delivered", "알림 전달 확인"}, {"enabled", "켜짐"}, {"disabled", "꺼짐"}, {"admin-auth", "관리자 인증"}, {"verified", "검증 성공"}, {"rejected", "인증 거부"}, {"challenge-failed", "인증 준비 실패"}, {"source-denied", "요청 주소 거부"}, {"network", "통신"}, {"admin", "관리자"}, {"agent", "AI 에이전트"}, {"agents", "AI 에이전트"},
    {"roster","대화 상대 목록"},{"interrupted","확인 중단"},
    {"state", "상태"}, {"error", "오류"}, {"failure", "실패"}, {"success", "성공"},
    {"configuration", "설정"}, {"authentication", "인증"}, {"read", "조회"}, {"denied", "거부"},
    {"recovery", "통신 복구 요청"}, {"recovered", "통신 복구 완료"}, {"retry", "재시도 대기"}};
  return labels.value(value, value.isEmpty() ? QStringLiteral("정보 없음") : value);
}
QString reportRawDetail(const QString& value) {
  if(value.startsWith("Accepted connection from user ") || value.startsWith("Connecting to user ")) {
    for(int i = 0; i < value.size(); ++i) {
      if(value.at(i).category() == QChar::Other_Control || value.at(i) == QChar::ReplacementCharacter)
        return value.left(i) + QStringLiteral(" [비문자 데이터 표시 생략: 이전 연결 식별자 오류. 저장 원문은 JSON에서 확인]");
    }
  }
  return value;
}
QString reportDetail(const QString& value) {
  if(value == "Error: Message decryption failed") return "메시지 복호화 실패";
  if(value == "Error: No encryption session for peer") return "상대방의 암호화 세션 없음";
  if(value == "Error: No decryption session for peer") return "상대방의 복호화 세션 없음";
  if(value == "Error: Invalid peer identifier rejected") return "비문자 데이터가 포함되었거나 잘못된 사용자 식별자를 거부함";
  if(value.startsWith("Error: Handshake RSA-OAEP decryption failed from ")) return "암호화 연결키 복호화 실패 (대상 식별자는 원문 참조)";
  if(value.startsWith("Error: Empty handshake payload from ")) return "암호화 연결 패킷 내용 없음";
  if(value.startsWith("Connecting to user ")) return "상대방에게 연결 시도 (성공 여부는 이 기록만으로 알 수 없음)";
  if(value.startsWith("Accepted connection from user ")) return "TCP 연결 수락 (암호화 연결 완료와는 별개)";
  if(value == "Authenticated read-only diagnostics query") return "관리자 인증 후 읽기 전용 상태 조회";
  if(value == "Administrator credential configured locally") return "해당 PC에서 관리자 비밀번호 설정";
  if(value == "Password proof verified") return "대상 PC 비밀번호 증명 검증 성공";
  if(value == "Missing or consumed challenge") return "인증 요청이 없거나 이미 사용된 일회용 요청";
  if(value == "Password proof, expiry, peer, purpose or credential rotation rejected") return "비밀번호 증명·유효기간·요청자·목적 또는 비밀번호 변경 검사 실패 (세부 원인은 이 기록만으로 확정 불가)";
  if(value == "Connected") return "연결됨";
  if(value == "Disconnected") return "연결 끊김";
  return value;
}
QString diagnosticReport(const QJsonObject& snapshot, XmlMessage user) {
  const auto escaped = [](const QString& value) { return value.toHtmlEscaped(); };
  QString html = "<html><body><h2>관리자 상태 조회 보고서</h2>"
      "<p>선택한 PC에서 인증 후 받은 읽기 전용 조회 자료입니다. 실시간 감시 화면이나 Windows 충돌 보고서가 아닙니다.</p>"
      "<h3>조회 대상 및 상태</h3><table border='1' cellspacing='0' cellpadding='6' width='100%'>";
  const auto row = [&](const QString& label, const QString& value) {
    html += "<tr><th align='left'>" + escaped(label) + "</th><td>" + escaped(value.isEmpty() ? QStringLiteral("정보 없음") : value) + "</td></tr>";
  };
  row("대상 사용자 (사용자 정보)", user.data(XN_NAME));
  row("PC 이름 (사용자 정보)", user.data(XN_HOST));
  row("IP 주소 (사용자 정보)", user.data(XN_ADDRESS));
  row("메신저 버전 (사용자 정보)", user.data(XN_VERSION));
  row("조회 시각 (한국시간)", reportTime(snapshot.value("조회시각_UTC").toString()));
  row("조회 시각 원문", snapshot.value("조회시각_UTC").toString());
  for(const auto& key : {QStringLiteral("메신저연결"), QStringLiteral("수신가능"), QStringLiteral("에이전트감시동작")}) {
    const auto value = snapshot.value(key);
    row(key == "메신저연결" ? "메신저 연결" : key == "수신가능" ? "수신 가능" : "에이전트 감시 동작",
        value.isBool() ? (value.toBool() ? "예" : "아니요") : "정보 없음");
  }
  const auto daily=snapshot.value("에이전트일일검사").toObject();
  int blocked=snapshot.value("에이전트차단대상수").toInt(-1);
  const auto policySummary=snapshot.value("현재에이전트정책_종료성공과는별개").toObject();
  if(blocked<0 && !policySummary.isEmpty()){blocked=0;for(auto it=policySummary.constBegin();it!=policySummary.constEnd();++it)if(it.value().toString()=="차단")++blocked;}
  if(snapshot.contains("에이전트3초차단설정"))row("AI 에이전트 3초 차단 상태",blocked==0?QStringLiteral("차단 대상 없음"):(snapshot.value("에이전트3초차단설정").toBool()?QStringLiteral("켜짐"):QStringLiteral("꺼짐 / 일일 검사만")));
  row("AI 일일 검사 예정","매일 오전 9시 (한국시간), 메신저 실행 중");
  row("AI 최근 일일 검사",daily.isEmpty()?QStringLiteral("제공된 기록 없음"):reportTime(daily.value("time").toString()));
  if(!daily.isEmpty())row("AI 일일 검사 결과",daily.value("ok").toBool()?QStringLiteral("검사 완료"):QStringLiteral("검사 실패: ")+daily.value("error").toString());
  html += "</table><h3>사용자 목록·연결 설정 점검</h3><p>조회 PC가 192.168.10.212이면 자동 잠금 없이 저장할 수 있습니다.</p>";
  const auto connection = snapshot.value("목록연결설정점검").toObject();
  html += "<table border='1' cellspacing='0' cellpadding='6' width='100%'>";
  const auto showObject = [&](const QJsonObject& object, const QString& prefix) {
    for(auto it = object.begin(); it != object.end(); ++it) {
      if(it.value().isObject()) continue;
      row(prefix + it.key(), it.value().isBool() ? (it.value().toBool() ? "예" : "아니요") : it.value().toVariant().toString());
    }
  };
  showObject(connection, {});
  if(connection.contains("목록 자동 복구")) {
    const auto repair=connection.value("목록 자동 복구").toObject();
    row("목록 자동 복구 / 최근 결과",repair.value("결과").toString("자동 복구 기록 없음"));
    if(!repair.isEmpty()) {
      row("목록 자동 복구 / 오류 시각",reportTime(repair.value("오류 UTC").toString()));
      for(const auto& key:QStringList{"오류 구분","복구 전","복구 후"})
        if(repair.contains(key)) row("목록 자동 복구 / "+key,repair.value(key).toString());
      if(repair.contains("점검 UTC")) row("목록 자동 복구 / 재점검 시각",reportTime(repair.value("점검 UTC").toString()));
    }
  }
  showObject(connection.value("실제UDP").toObject(), "UDP / ");
  for(const auto& protocol : QStringList{"UDP","TCP"}) {
    const auto port = connection.value(protocol+"포트점검").toObject();
    if(port.isEmpty()) continue;
    const auto prefix=protocol+QStringLiteral(" 포트 점검 / ");
    row(prefix+QStringLiteral("현재 상태"),port.value("현재 상태").toString());
    if(port.contains("현재 수신 포트")) row(prefix+QStringLiteral("현재 수신 포트"),QString::number(port.value("현재 수신 포트").toInt()));
    if(!port.contains("오류 포트")) continue;
    for(const auto& key : QStringList{"오류 포트","오류 구분","오류 상세","사용 프로그램","Windows 제외 범위","재시도 횟수"})
      if(port.contains(key)) row(prefix+key,port.value(key).toVariant().toString());
    row(prefix+QStringLiteral("최초 실패 시각"),reportTime(port.value("최초 실패 UTC").toString()));
    if(port.contains("복구 UTC")) row(prefix+QStringLiteral("복구 시각"),reportTime(port.value("복구 UTC").toString()));
    row(prefix+QStringLiteral("참고"),QStringLiteral("최근 오류 당시의 IPv4 사용 프로그램과 제외 범위입니다. 해당 항목만으로 원인을 확정할 수 없습니다."));
  }
  const auto saved = connection.value("저장설정").toObject();
  for(auto it = saved.begin(); it != saved.end(); ++it) {
    const auto field = it.value().toObject();
    row(it.key(), field.value("출처").toString() + " / " + field.value("값").toString());
  }
  if(connection.isEmpty()) row("수집 상태", "상대 PC에서 설정 점검 자료를 제공하지 않았습니다.");
  html += "</table><h3>OpenSSL 버전 점검</h3><table border='1' cellspacing='0' cellpadding='6' width='100%'>";
  const auto crypto = snapshot.value("암호화라이브러리점검").toObject();
  showObject(crypto, {});
  if(crypto.isEmpty()) row("수집 상태", "상대 PC에서 OpenSSL 버전 정보를 제공하지 않았습니다. 해당 기능이 포함된 버전으로 업데이트하십시오.");
  html += "</table><h3>AI 에이전트 정책</h3><p>허용·차단 설정이며, 실제 프로세스 종료 성공 여부와는 별개입니다.</p>"
      "<table border='1' cellspacing='0' cellpadding='6' width='100%'><tr><th>에이전트 식별자</th><th>정책</th></tr>";
  const auto policy = snapshot.value("현재에이전트정책_종료성공과는별개").toObject();
  for(auto it = policy.begin(); it != policy.end(); ++it)
    html += "<tr><td>" + escaped(it.key()) + "</td><td>" + escaped(it.value().toString("정보 없음")) + "</td></tr>";
  if(policy.isEmpty()) html += "<tr><td colspan='2'>제공된 정책 정보 없음</td></tr>";
  html += "</table><h3>최근 운영 기록 (최대 200개)</h3>"
      "<table border='1' cellspacing='0' cellpadding='5' width='100%'>"
      "<tr><th>발생 시각 (한국시간)</th><th>구분</th><th>종류</th><th>상세 내용</th><th>기록 원문</th></tr>";
  const auto events = snapshot.value("최근운영기록_최대200개").toArray();
  for(int i = qMax(0, int(events.size()) - 200); i < events.size(); ++i) {
    const auto event = events.at(i).toObject();
    const auto detail = event.value("detail").toString();
    html += "<tr><td>" + escaped(reportTime(event.value("time").toString())) + "</td><td>" +
        escaped(reportLabel(event.value("category").toString())) + "</td><td>" +
        escaped(reportLabel(event.value("result").toString())) + "</td><td>" + escaped(reportDetail(detail)) +
        "</td><td>" + escaped(reportRawDetail(detail)) + "</td></tr>";
  }
  if(events.isEmpty()) html += "<tr><td colspan='5'>제공된 운영 기록 없음</td></tr>";
  html += "</table><p>" + escaped(snapshot.value("안내").toString()) +
      "</p><p>이 자료만으로 메신저 자동 종료 원인을 확정할 수 없습니다. 실제 종료 시각의 Windows 오류 기록과 대조해야 합니다.</p></body></html>";
  return html;
}
QString terminationReport(const QJsonObject& snapshot) {
  const auto data = snapshot.value("종료원인점검").toObject();
  if(data.isEmpty()) return "<h2>종료 원인 점검</h2><p>상대 PC에서 자동 수집 자료를 제공하지 않았습니다. 해당 PC의 메신저를 이 기능이 포함된 설치본으로 업데이트한 뒤 다시 실행하세요.</p>";
  const auto e = [](const QString& value) { return (value.isEmpty() ? QStringLiteral("확인 불가 / 제공 기록 없음") : value).toHtmlEscaped(); };
  QString html = "<html><body><h2>종료 원인 점검표</h2><p>인증된 상대 PC의 자동 수집 기록입니다. 종료 원인을 판정하는 화면은 아닙니다. 관측하지 못한 항목은 확인 불가로 표시합니다.</p>";
  const auto table = [&] { html += "<table border='1' cellspacing='0' cellpadding='5' width='100%'>"; };
  const auto row = [&](const QString& key, const QString& value) { html += "<tr><th align='left'>" + e(key) + "</th><td>" + e(value) + "</td></tr>"; };
  html += "<p>" + e(data.value("notice").toString()) + "</p>";
  if(!data.value("storageError").toString().isEmpty()) html += "<p><b>"+e(data.value("storageError").toString())+"</b></p>";
  if(data.value("truncated").toBool()) html += "<p>응답 크기 제한으로 일부 오래된 기록이 생략되었습니다.</p>";
  int index = 0;
  for(const auto& entry : data.value("runs").toArray()) {
    const auto run = entry.toObject();
    const auto observation = run.value("observation").toObject();
    const auto finish = run.value("finish").toObject();
    const auto activity = run.value("activity").toObject();
    html += QString("<h3>실행 기록 %1</h3>").arg(++index);
    table();
    row("실행 시각 (한국시간)", reportTime(run.value("startUtc").toString()));
    row("실제 프로세스 종료 시각 (외부 관측)", reportTime(observation.value("exitUtc").toString()));
    row("실행 유지 시간 (외부 관측)", observation.value("runtimeSeconds").isDouble() ? QString::number(observation.value("runtimeSeconds").toDouble(), 'f', 0) + "초" : QString());
    row("종료 코드 (외부 관측)", observation.value("exitCode").toString());
    row("종료 절차 완료 기록 시각 (실제 종료 시각과 구분)", reportTime(finish.value("time").toString()));
    row("앱 반환 코드 (종료 절차 완료 기록)", finish.value("eventLoopExitCode").isDouble() ? QString::number(finish.value("eventLoopExitCode").toInt()) : QString());
    if(run.contains("bootSeconds")) row("부팅 후 실행 시점",QString::number(run.value("bootSeconds").toDouble())+"초");
    if(run.value("automaticRestart").toBool()) row("시작 방식","비정상 종료 후 자동 재실행");
    if(observation.contains("recovery")) row("자동 재실행",observation.value("recovery").toString());
    row("관측 상태", observation.value("status").toString(run.value("observerStatus").toString()));
    if(run.contains("observerLaunched")) row("기록용 프로세스 시작 요청 성공", run.value("observerLaunched").toBool() ? "예 (실제 관측 상태는 위 항목 확인)" : "아니요");
    row("현재 응답 프로세스의 실행 기록", run.value("currentSession").toBool() ? "예" : "아니요");
    row("실행 파일 전체 경로", run.value("executable").toString());
    row("메신저 버전", run.value("version").toString());
    row("실행 파일 비트 수", run.value("processBits").isDouble() ? QString::number(run.value("processBits").toInt()) + "비트" : QString());
    row("운영체제 (수집값)", run.value("os").toString());
    row("마지막 앱 표본 시각", reportTime(activity.value("sampleUtc").toString()));
    row("마지막 표본의 표시 창 / 트레이 아이콘 수", activity.contains("visibleWindows") ? QString("%1 / %2 (종료 순간 상태는 확인 불가)").arg(activity.value("visibleWindows").toInt()).arg(activity.value("visibleTrayIcons").toInt()) : QString());
    row("마지막 표본의 메모리 / 핸들 수", activity.contains("workingSetBytes") ? QString("작업 집합 %1 MB / 핸들 %2").arg(activity.value("workingSetBytes").toDouble()/1048576.0,0,'f',1).arg(activity.value("handles").isDouble() ? QString::number(activity.value("handles").toInt()) : QString("확인 불가")) : QString());
    row("종료 당시 실제 사용자 작업", "확인 불가. 아래는 앱이 마지막으로 처리한 활동이며 종료 순간의 실제 작업과 다를 수 있습니다.");
    row("관련 자료 저장 폴더 (대상 PC)", run.value("evidenceDirectory").toString());
    QStringList files;
    for(const auto& name : run.value("evidenceFiles").toArray()) files.append(name.toString());
    row("보관한 관련 로그 파일", files.join("\n"));
    row("/trace 상세 로그", run.value("traceFile").toString());
    html += "</table><h4>최근 관측 활동</h4>"; table();
    for(const auto& value : activity.value("activities").toArray()) {
      const auto event = value.toObject(); row(reportTime(event.value("time").toString()), event.value("operation").toString());
    }
    html += "</table><h4>네트워크 표본 및 변화 (약 5초 간격 관측)</h4>"; table();
    for(const auto& value : observation.value("networkChanges").toArray()) {
      const auto change = value.toObject();
      QStringList lines;
      for(const auto& adapterValue : change.value("interfaces").toArray()) {
        const auto adapter = adapterValue.toObject(); QStringList ips;
        for(const auto& ip : adapter.value("ipv4").toArray()) ips.append(ip.toString());
        lines.append(adapter.value("name").toString() + QString(" / 활성=%1 / 연결 플래그=%2 / IPv4=%3")
            .arg(adapter.value("up").toBool() ? "예" : "아니요", adapter.value("running").toBool() ? "예" : "아니요", ips.join(", ")));
      }
      row(reportTime(change.value("time").toString()) + (change.value("stage").toString() == "afterExit" ? " (종료 후 표본)" : ""), lines.isEmpty() ? "관측된 비루프백 인터페이스 없음" : lines.join("\n"));
    }
    html += "</table>";
  }
  if(index == 0) html += "<p>제공된 실행 기록 없음</p>";
  const auto windows = data.value("windows").toObject();
  html += "<h3>Windows 응용 프로그램 오류 기록</h3><p>아래 기록은 lmc.exe 관련 항목입니다. 특정 실행의 종료 원인이라고 자동 연결하지 않습니다. 종료 시각·프로세스·오류 모듈을 함께 대조하세요.</p>";
  table(); row("이벤트 수집 시각", reportTime(windows.value("collectedUtc").toString()));
  row("조회 상태", windows.value("status").toString()); row("조회 범위", windows.value("scope").toString()); html += "</table>";
  if(windows.value("truncated").toBool()) html += "<p>Windows 이벤트 캐시 크기 제한으로 일부 오래된 항목을 생략했습니다.</p>";
  const auto events = windows.value("events").toArray();
  for(const auto& value : events) {
    const auto event = value.toObject();
    html += "<h4>Windows 이벤트</h4>"; table();
    row("발생 시각", reportTime(event.value("time").toString())); row("이벤트 공급자", event.value("provider").toString());
    row("이벤트 ID", event.value("EventID").toString()); row("레코드 ID", event.value("EventRecordID").toString());
    const auto fields = event.value("fields").toObject();
    static const QMap<QString,QString> labels{{"AppName","오류 응용 프로그램"},{"AppVersion","응용 프로그램 버전"},{"ModuleName","오류 모듈"},{"ExceptionCode","예외 코드"},{"FaultingOffset","오류 오프셋"},{"IntegratorReportId","보고서 ID"},{"ReportId","보고서 ID"},{"AppPath","응용 프로그램 경로"},{"ModulePath","오류 모듈 경로"}};
    for(auto it = fields.begin(); it != fields.end(); ++it) row(labels.contains(it.key()) ? labels.value(it.key()) + " (" + it.key() + ")" : it.key(), it.value().toString());
    html += "</table>";
  }
  if(events.isEmpty()) html += "<p>제공된 Windows 오류 기록 없음. 오류가 없었다는 뜻은 아니며 조회 권한·범위·기록 지연을 확인하세요.</p>";
  return html + "</body></html>";
}
}

lmcUserInfoWindow::lmcUserInfoWindow(QWidget* parent, AdminViewSession::AddressProvider addresses)
    : QDialog(parent),
      pSettings(nullptr),
      m_isLocalUser(false) {
  m_programs = new InstalledProgramsView(this, addresses);
  connect(m_programs, &InstalledProgramsView::queryRequested, this, &lmcUserInfoWindow::installedProgramsRequested);
  m_reportSession = new AdminViewSession(this, std::move(addresses));
  connect(m_reportSession, &AdminViewSession::expired, this, [this] {
    clearAdminDiagnostics(tr("잠김: 조회 시간이 만료되었습니다. 다시 인증하십시오."));
  });
  ui.setupUi(this);
  layout()->setSizeConstraint(QLayout::SetMinimumSize);
  //	remove the help button from window button group
  setWindowFlags(windowFlags() & ~Qt::WindowContextHelpButtonHint);
  //	Destroy the window when it closes
  setAttribute(Qt::WA_DeleteOnClose, true);

}

lmcUserInfoWindow::~lmcUserInfoWindow() {
}

void lmcUserInfoWindow::init(bool adminPages) {
  setWindowIcon(QIcon(IDR_APPICON));

  QFont font = ui.lblUserName->font();
  int fontSize = ui.lblUserName->fontInfo().pixelSize();
  fontSize += (fontSize * 0.1);
  font.setPixelSize(fontSize);
  font.setBold(true);
  ui.lblUserName->setFont(font);

  pSettings = new lmcSettings();


  connect(ui.btnRemoteDesktop, &QPushButton::clicked, this, &lmcUserInfoWindow::requestRemoteDesktop);
  connect(ui.btnScreenCapture, &QPushButton::clicked, this, &lmcUserInfoWindow::onScreenCaptureClicked);

  if(!adminPages) { m_programs->hide(); setUIText(); return; }
  auto* adminTab = new QWidget(ui.tabWidget);
  auto* adminLayout = new QVBoxLayout(adminTab);
  adminLayout->addWidget(new QLabel(tr("관리자 조회는 매번 인증이 필요합니다. 원격 작업은 양쪽 PC 모두 192.168.x.x 내부망일 때만 허용합니다."), adminTab));
  m_adminRefresh = new QPushButton(tr("관리자 비밀번호로 상태 조회 / 새로고침"), adminTab);
  m_adminRefresh->setObjectName("adminDiagnosticsRefresh");
  adminLayout->addWidget(m_adminRefresh);
  auto* agents = new QPushButton(tr("AI 에이전트 허용·차단 / 항목 관리…"), adminTab);
  agents->setObjectName("agentManagementButton");
  adminLayout->addWidget(agents);
  connect(agents, &QPushButton::clicked, this, [this] {
    if(!m_targetUserId.isEmpty()) emit agentManagementRequested(&m_targetUserId);
  });
  m_adminViews = new QTabWidget(adminTab);
  m_adminReport = new QTextBrowser(m_adminViews);
  m_adminReport->setObjectName("adminDiagnosticsReport");
  m_adminReport->setOpenLinks(false);
  m_adminReport->setOpenExternalLinks(false);
  m_adminViews->addTab(m_adminReport, tr("보고서"));
  m_adminDetails = new QPlainTextEdit(m_adminViews);
  m_adminDetails->setReadOnly(true);
  m_adminDetails->setObjectName("adminDiagnosticsDetails");
  m_adminViews->addTab(m_adminDetails, tr("원문 JSON"));
  m_adminViews->addTab(m_programs, tr("설치 프로그램"));
  adminLayout->addWidget(m_adminViews);
  const auto addSave = [this](QVBoxLayout* layout, QWidget* parent, const QString& name) {
    auto* save = new QPushButton(tr("조회 결과 저장…"), parent);
    save->setObjectName(name);
    const auto availability = [this, save] {
      save->setVisible(m_reportSession->designated());
      save->setEnabled(m_reportSession->canSave());
    };
    connect(m_reportSession, &AdminViewSession::availabilityChanged, save, availability);
    availability(); layout->addWidget(save);
    connect(save, &QPushButton::clicked, this, [this] {
      if(!m_reportSession->canSave()) return;
      QTextDocument document;
      QTextCursor cursor(&document);
      cursor.insertHtml(m_adminReport->toHtml()); cursor.insertBlock();
      cursor.insertHtml(m_rosterReport->toHtml()); cursor.insertBlock();
      cursor.insertHtml(m_terminationReport->toHtml());
      saveAdminView(parentWidget() ? parentWidget() : this, m_reportSession, document.toHtml(), m_savedSnapshot);
    });
  };
  addSave(adminLayout, adminTab, "adminDiagnosticsSave");
  ui.tabWidget->addTab(adminTab, tr("관리자 상태 조회"));
  auto* rosterTab=new QWidget(ui.tabWidget);
  auto* rosterLayout=new QVBoxLayout(rosterTab);
  auto* actions=new QHBoxLayout();
  auto* inspect=new QPushButton(tr("지금 목록 점검"),rosterTab);
  inspect->setObjectName("rosterCheckNow");
  actions->addWidget(inspect);
  actions->addWidget(new QLabel(tr("선택한 PC의 실제 기록을 인증 후 조회합니다."),rosterTab),1);
  rosterLayout->addLayout(actions);
  auto* toggle=new QPushButton(tr("모의시험 펼치기"),rosterTab);
  toggle->setObjectName("rosterTrialToggle");
  toggle->setCheckable(true);
  rosterLayout->addWidget(toggle);
  auto* panel=new QWidget(rosterTab);
  panel->hide();
  rosterLayout->addWidget(panel);
  connect(toggle,&QPushButton::toggled,panel,[panel,toggle](bool open){
    panel->setVisible(open);
    toggle->setText(open?tr("모의시험 접기"):tr("모의시험 펼치기"));
  });
  auto* trials=new QGridLayout(panel);
  trials->addWidget(new QLabel(tr("관리자 PC 전용 시험 · 실제 목록과 통계에는 영향을 주지 않습니다."),panel),0,0,1,2);
  auto* trial=new QLabel(tr("시험을 선택하면 여기에 결과가 표시됩니다."),rosterTab);
  trial->setObjectName("rosterTrialResult");
  trial->setWordWrap(true);
  trial->setTextFormat(Qt::PlainText);
  trials->addWidget(trial,3,0,1,2);
  auto addTrial=[&](int index,const QString& label,const QString& name,std::function<QString()> run) {
    auto* button=new QPushButton(label,rosterTab);
    button->setObjectName(name);
    trials->addWidget(button,1+index/2,index%2);
    connect(button,&QPushButton::clicked,trial,[trial,run]{ trial->setText(run()); });
  };
  addTrial(0,tr("복구 성공 모의시험"),"rosterSimulate",[]{ return simulateRoster(true); });
  addTrial(1,tr("복구 실패 모의시험"),"rosterSimulateFailure",[]{ return simulateRoster(false); });
  addTrial(2,tr("통신 장애 모의시험"),"rosterSimulateNetwork",simulateNetworkFault);
  addTrial(3,tr("누적 통계 저장·복원 시험"),"rosterSimulateStorage",[]{
    return RosterRecovery::verifyStatisticsStorage()
        ? QStringLiteral("누적 통계 저장·복원 시험 · 시험 통과\n임시 파일 복원 확인 · 성공 2건 / 실패 1건 / 중단 1건 · 이력 4건 일치")
        : QStringLiteral("누적 통계 저장·복원 시험 · 시험 실패\n임시 파일 저장·읽기 실패 또는 복원 결과 불일치");
  });
  m_rosterReport=new QTextBrowser(rosterTab);
  m_rosterReport->setObjectName("rosterReport");
  m_rosterReport->setOpenLinks(false);
  m_rosterReport->setOpenExternalLinks(false);
  rosterLayout->addWidget(m_rosterReport);
  ui.tabWidget->addTab(rosterTab,tr("목록 점검"));
  auto* terminationTab = new QWidget(ui.tabWidget);
  auto* terminationLayout = new QVBoxLayout(terminationTab);
  auto* terminationRefresh = new QPushButton(tr("관리자 인증 후 종료 점검 기록 조회 / 새로고침"), terminationTab);
  terminationRefresh->setObjectName("terminationDiagnosticsRefresh");
  terminationLayout->addWidget(terminationRefresh);
  m_terminationReport = new QTextBrowser(terminationTab);
  m_terminationReport->setObjectName("terminationDiagnosticsReport");
  m_terminationReport->setOpenLinks(false); m_terminationReport->setOpenExternalLinks(false);
  terminationLayout->addWidget(m_terminationReport);
  addSave(terminationLayout, terminationTab, "terminationDiagnosticsSave");
  ui.tabWidget->addTab(terminationTab, tr("종료 원인 점검"));
  const auto requestDiagnostics = [this] {
    ++m_diagnosticsGeneration;
    clearAdminDiagnostics(tr("관리자 인증 후 상대방의 상태를 조회합니다..."));
    emit adminDiagnosticsRequested(&m_targetUserId);
  };
  connect(m_adminRefresh, &QPushButton::clicked, this, requestDiagnostics);
  connect(inspect,&QPushButton::clicked,this,[this,requestDiagnostics] {
    if(m_targetUserId.isEmpty()) { m_rosterReport->setPlainText(tr("온라인 PC를 먼저 선택하십시오.")); return; }
    requestDiagnostics();
  });
  connect(terminationRefresh, &QPushButton::clicked, this, requestDiagnostics);
  setUIText();
}

void lmcUserInfoWindow::setInfo(XmlMessage* pMessage, const QString& localUserId) {
  userInfo = *pMessage;
  m_targetUserId = userInfo.data(XN_USERID);
  m_programs->setTarget(m_targetUserId);
  m_isLocalUser = (!localUserId.isEmpty() && !m_targetUserId.isEmpty() && m_targetUserId == localUserId);

  ++m_diagnosticsGeneration;
  clearAdminDiagnostics(tr("잠김: 관리자 비밀번호를 입력하여 상태를 조회하십시오."));
  ui.btnRemoteDesktop->setVisible(!m_isLocalUser && AdminViewSession::isDesignatedPc());
  ui.btnScreenCapture->setVisible(m_isLocalUser);

  setUIText();
  ui.tabWidget->setCurrentIndex(0);
}

void lmcUserInfoWindow::settingsChanged(void) {
}

void lmcUserInfoWindow::changeEvent(QEvent* pEvent) {
  switch(pEvent->type()) {
  case QEvent::LanguageChange:
    setUIText();
    break;
  default:
    break;
  }

  QDialog::changeEvent(pEvent);
}

void lmcUserInfoWindow::setUIText(void) {
  ui.retranslateUi(this);
  setWindowTitle(tr("User Information"));

  if(userInfo.header(XN_TYPE).isNull())
    return;

  QString filePath = userInfo.data(XN_AVATAR);
  //	if image not found, use the default avatar image for this user
  if(!QFile::exists(filePath))
    filePath = AVT_DEFAULT;
  ui.lblAvatar->setPixmap(QPixmap(filePath));
  ui.lblUserName->setText(userInfo.data(XN_NAME));
  ui.lblStatus->setText(lmcStrings::statusDesc()[Helper::statusIndexFromCode(userInfo.data(XN_STATUS))]);

  QString data = userInfo.data(XN_FIRSTNAME);
  if(!data.isNull() && data.compare("N/A") != 0)
    ui.txtFirstName->setText(data);
  data = userInfo.data(XN_LASTNAME);
  if(!data.isNull() && data.compare("N/A") != 0)
    ui.txtLastName->setText(data);
  data = userInfo.data(XN_ABOUT);
  if(!data.isNull() && data.compare("N/A") != 0)
    ui.txtAbout->setPlainText(data);

  ui.lblIPAddress->setText(userInfo.data(XN_ADDRESS));
  QString mac = userInfo.data(XN_MACADDRESS);
  ui.lblMacAddress->setText(mac.isEmpty() ? "N/A" : mac);
  ui.lblLogonName->setText(userInfo.data(XN_LOGON));
  ui.lblComputerName->setText(userInfo.data(XN_HOST));
  ui.lblOSName->setText(userInfo.data(XN_OS));
  QString cpu = userInfo.data(XN_CPU);
  ui.lblCpu->setText(cpu.isEmpty() ? "N/A" : cpu);
  QString mem = userInfo.data(XN_MEMORY);
  ui.lblMemory->setText(mem.isEmpty() ? "N/A" : mem);
  QString gpu = userInfo.data(XN_GPU);
  ui.lblGpu->setText(gpu.isEmpty() ? "N/A" : gpu);
  QString ver = userInfo.data(XN_VERSION).trimmed();
  ui.lblVersion->setText(ver.isEmpty() ? "N/A" : ver);
}

void lmcUserInfoWindow::onScreenCaptureClicked(void) {
  TerminationDiagnostics::activity("화면 캡처 창 열기");
  auto* window = lmcCaptureWindow::instance();
  window->show();
  window->raise();
  window->activateWindow();
}

void lmcUserInfoWindow::requestRemoteDesktop(void) {
  if(!m_isLocalUser && !m_targetUserId.isEmpty())
    emit remoteDesktopRequested(&m_targetUserId);
}

void lmcUserInfoWindow::showAdminDiagnostics(const QString& target, const QJsonObject& snapshot) {
  if(target != m_targetUserId || !m_adminDetails) return;
  m_adminDetails->setPlainText(QString::fromUtf8(QJsonDocument(snapshot).toJson(QJsonDocument::Indented)));
  m_adminReport->setHtml(diagnosticReport(snapshot, userInfo));
  m_rosterReport->setHtml(rosterReport(snapshot,userInfo.data(XN_NAME)));
  m_terminationReport->setHtml(terminationReport(snapshot));
  m_adminViews->setCurrentIndex(0);
  if(width() < 900) resize(900, qMax(height(), 640));
  ++m_diagnosticsGeneration;
  m_savedSnapshot = snapshot;
  m_savedSnapshot["조회대상"] = QJsonObject{{"사용자ID", m_targetUserId}, {"사용자명", userInfo.data(XN_NAME)},
      {"PC이름", userInfo.data(XN_HOST)}, {"IP주소", userInfo.data(XN_ADDRESS)}};
  m_reportSession->begin();
}
void lmcUserInfoWindow::adminDiagnosticsStatus(const QString& target, const QString& text) {
  if(target == m_targetUserId && m_adminDetails) { ++m_diagnosticsGeneration; clearAdminDiagnostics(text); }
}

void lmcUserInfoWindow::clearAdminDiagnostics(const QString& text) {
  m_reportSession->clear();
  m_savedSnapshot = {};
  if(m_adminDetails) m_adminDetails->setPlainText(text);
  if(m_adminReport) m_adminReport->setPlainText(text);
  if(m_rosterReport) m_rosterReport->setPlainText(text);
  if(m_terminationReport) m_terminationReport->setPlainText(text);
  if(m_adminViews) m_adminViews->setCurrentIndex(0);
}

void lmcUserInfoWindow::moveAdminPages(QTabWidget* destination) {
  // The existing report renderer remains the owner of authentication/session state.
  // Only the report pages are reparented into the administrator console.
  auto* agents = findChild<QPushButton*>("agentManagementButton");
  if(agents) agents->hide();
  if(auto* duplicateSave=findChild<QPushButton*>("terminationDiagnosticsSave")) duplicateSave->hide();
  const int programs = m_adminViews->indexOf(m_programs);
  if(programs >= 0) { m_adminViews->removeTab(programs); m_programs->hide(); }
  while(ui.tabWidget->count() > 2) {
    const int index = 2;
    auto* page = ui.tabWidget->widget(index);
    const auto title = ui.tabWidget->tabText(index);
    ui.tabWidget->removeTab(index);
    destination->addTab(page, title);
  }
}
