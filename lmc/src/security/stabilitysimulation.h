// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "stabilityhistory.h"
#include "stabilityreport.h"
#include "messaging/rosterfile.h"
#include <QTemporaryDir>
#include <QComboBox>
#include <QDialog>
#include <QLabel>
#include <QPushButton>
#include <QHeaderView>
#include <QVBoxLayout>

namespace StabilitySimulation {
enum Case { Normal, Crash, Restart, Failed, GroupFailure, Backup, Auth, Timeout, Filter, Csv, Periods };
inline QStringList names() {
  return {"정상 실행","비정상 종료","자동 재실행 성공","자동 재실행 실패","그룹 저장 실패",
          "백업 손상","인증 실패","통신 시간 초과","오류 필터","결과 저장","기간별 통계와 마지막 종료"};
}
inline bool run(int test,QString& detail) {
  const auto now=QDateTime::currentDateTimeUtc();
  auto iso=[&](int seconds){ return now.addSecs(-seconds).toString(Qt::ISODateWithMs); };
  StabilityHistory history(now);
  auto add=[&](int age,bool crash,bool restarted,const QString& recovery) {
    history.add({{"startUtc",iso(age+10)},{"automaticRestart",restarted}},
        {{"exitUtc",iso(age)},{"exitCode",crash?"0xC0000005":"0x00000000"},{"recovery",recovery}},!crash);
  };
  add(120,test==Crash || test==Restart || test==Failed || test==Periods,false,
      test==Failed?"자동 재실행 요청 실패":test==Restart?"자동 재실행 요청 성공":"");
  if(test==Restart) add(30,false,true,"");
  if(test==Periods) {
    for(int days:{2,10,31}) add(days*86400,true,false,"");
    const StabilityHistory restored(now,history.save());
    const auto periods=restored.periods();
    QStringList values;
    for(int i=0;i<4;++i) values<<QString::number(periods.value(StabilityReport::periodKey(i)).toObject().value("abnormal").toInt());
    detail=values.join(" / ")+"건 · "+StabilityReport::displayTime(restored.lastExit());
    return values==QStringList{"1","2","3","4"} && restored.lastExit()==iso(120);
  }
  QJsonObject report{{"start",iso(10)},{"load","정상"},{"save","그룹 저장 및 백업 검증 완료"},
    {"storageError",false},{"primaryOk",true},{"backupOk",true},{"same",true},
    {"periods",history.periods()},{"lastExit",history.lastExit()}};
  if(test==GroupFailure || test==Backup) {
    QTemporaryDir temp;
    if(!temp.isValid()) { detail="임시 폴더 생성 실패"; return false; }
    RosterFile roster;
    roster.groups.append(Group("test","시험"));
    if(test==GroupFailure) report["save"]=roster.save(temp.path()); // A directory cannot be a group file.
    else {
      const auto path=temp.filePath("group.cfg");
      if(roster.save(path).contains("실패") || !roster.read(path+".bak",false) ||
         !RosterFile::replace(path+".bak","invalid")) { detail="시험 파일 준비 실패"; return false; }
      report["backupOk"]=roster.read(path+".bak",false);
      report["same"]=false;
    }
  }
  QJsonObject data{{"ok",true},{"op","stability"},{"report",report}};
  if(test==Auth) data={{"message","인증 실패"}};
  if(test==Timeout) data=StabilityReport::timeoutResult();
  bool error=false;
  auto cells=StabilityReport::cells(data,error);
  detail=cells.first()+" · "+cells.at(11);
  switch(test) {
  case Normal: detail="정상 여부 · 종료 "+cells.at(1)+"건"; return !error && cells.first()=="정상";
  case Crash: return error && cells.at(1)=="1" && cells.at(2)=="0";
  case Restart: detail="요청 "+cells.at(8)+"회 · 실제 시작 "+cells.at(2)+"회"; return cells.at(2)=="1" && cells.at(8)=="1" && cells.at(9)=="0";
  case Failed: return error && cells.at(2)=="0" && cells.at(9)=="1";
  case GroupFailure: detail=cells.at(4); return error && detail.contains("저장 실패");
  case Backup: detail="백업 "+cells.at(5); return error && cells.at(5)=="검증 실패";
  case Auth: return error && cells.first()=="조회 실패" && cells.at(11)=="인증 실패";
  case Timeout: return error && cells.first()=="조회 실패" && cells.at(11)=="응답 시간 초과";
  case Filter:
  case Csv: {
    QTableWidget table(2,StabilityReport::headers().size());
    for(int row=0;row<2;++row) {
      if(row) cells=StabilityReport::cells(StabilityReport::timeoutResult(),error);
      cells.prepend("192.168.0.1");
      cells.prepend(row?"오류,시험":"정상시험");
      for(int c=0;c<cells.size();++c) table.setItem(row,c,new QTableWidgetItem(cells.at(c)));
      table.setRowHidden(row,StabilityReport::hidden(true,error));
    }
    if(test==Filter) {
      detail="정상 숨김 · 오류 표시 · 필터 해제";
      return table.isRowHidden(0) && !table.isRowHidden(1) && !StabilityReport::hidden(false,false);
    }
    QTemporaryDir temp;
    detail="임시 CSV 저장 및 한글·필터 결과 확인";
    if(!temp.isValid() || !StabilityReport::saveCsv(temp.filePath("test.csv"),&table)) return false;
    QFile file(temp.filePath("test.csv"));
    if(!file.open(QIODevice::ReadOnly)) return false;
    const auto bytes=file.readAll();
    return bytes.startsWith("\xef\xbb\xbf") && bytes.contains("\"오류,시험\"") && !bytes.contains("정상시험")
        && bytes.contains("마지막 비정상 종료") && bytes.count('\n')==2;
  }
  default: return false;
  }
}
inline void open(QWidget* parent,bool all) {
  auto* dialog=new QDialog(parent);
  dialog->setWindowTitle("전체 PC 안정성 점검 · 모의시험");
  dialog->setAttribute(Qt::WA_DeleteOnClose);
  dialog->resize(760,540);
  auto* layout=new QVBoxLayout(dialog);
  auto* hint=new QLabel("임시 자료로 집계·표시·파일 처리를 시험합니다. 실제 종료, 인증, 통신은 수행하지 않습니다.");
  hint->setWordWrap(true);
  layout->addWidget(hint);
  auto* bar=new QHBoxLayout;
  layout->addLayout(bar);
  auto* choice=new QComboBox;
  choice->addItems(names());
  auto* one=new QPushButton("선택 항목 시험");
  auto* every=new QPushButton("전체 모의시험");
  bar->addWidget(choice,1);
  bar->addWidget(one);
  bar->addWidget(every);
  auto* table=new QTableWidget(names().size(),3);
  table->setEditTriggers(QAbstractItemView::NoEditTriggers);
  table->setHorizontalHeaderLabels({"시험 항목","판정","확인 내용"});
  table->horizontalHeader()->setSectionResizeMode(0,QHeaderView::ResizeToContents);
  table->horizontalHeader()->setStretchLastSection(true);
  layout->addWidget(table);
  auto* summary=new QLabel("시험할 항목을 선택하세요.");
  layout->addWidget(summary);
  for(int i=0;i<table->rowCount();++i) {
    table->setItem(i,0,new QTableWidgetItem(names().at(i)));
    table->setItem(i,1,new QTableWidgetItem("대기"));
  }
  auto execute=[=](bool batch) {
    int pass=0,fail=0;
    for(int i=0;i<table->rowCount();++i) {
      if(!batch && i!=choice->currentIndex()) continue;
      QString detail;
      const bool ok=run(i,detail);
      if(ok) ++pass; else ++fail;
      table->item(i,1)->setText(ok?"통과":"실패");
      table->setItem(i,2,new QTableWidgetItem(detail));
      if(!batch) table->selectRow(i);
    }
    summary->setText(QString("이번 시험 · 통과 %1건 / 실패 %2건").arg(pass).arg(fail));
  };
  QObject::connect(one,&QPushButton::clicked,dialog,[=]{ execute(false); });
  QObject::connect(every,&QPushButton::clicked,dialog,[=]{ execute(true); });
  dialog->open();
  if(all) execute(true);
}
}
