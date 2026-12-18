// SPDX-License-Identifier: GPL-3.0-or-later
#include "agentcatalog.h"
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

QStringList AgentCatalog::executableNames(const QString& text) {
  QStringList result;
  const QRegularExpression name("^[a-z0-9][a-z0-9_. -]{0,123}\\.exe$", QRegularExpression::CaseInsensitiveOption);
  for(auto token:text.split(QRegularExpression("[,;\\n]|\\s+/\\s+"),Qt::SkipEmptyParts)) {
    token=token.trimmed();
    if(name.match(token).hasMatch() && !result.contains(token,Qt::CaseInsensitive))result.append(token);
  }
  return result;
}

QJsonArray AgentCatalog::entries() {
  QFile file(":/security/agentcatalog-v6.json");
  if(!file.open(QIODevice::ReadOnly))return {};
  QJsonArray entries;
  for(const auto& value:QJsonDocument::fromJson(file.readAll()).array()) {
    const auto sheet=value.toObject();const auto source=sheet.value("sheet").toString();
    const bool full=source.startsWith(QStringLiteral("차단순서"));
    const bool summary=source.startsWith(QStringLiteral("프로세스명"));
    const bool domain=source.startsWith(QStringLiteral("방화벽"));
    const auto rows=sheet.value("rows").toArray();
    const auto headers=rows.isEmpty()?QJsonObject():rows.first().toObject().value("cells").toObject();
    const auto label=full?QStringLiteral("전체 목록"):summary?QStringLiteral("프로세스 요약"):domain?QStringLiteral("도메인 참고"):QStringLiteral("실행 파일 목록");
    for(const auto& rowValue:sheet.value("rows").toArray()) {
      const auto row=rowValue.toObject();const auto number=row.value("row").toString();
      if(number=="1")continue;
      const auto cells=row.value("cells").toObject();
      QStringList details;
      for(auto it=cells.begin();it!=cells.end();++it){auto column=it.key();column.remove(QRegularExpression("\\d+$"));details.append(headers.value(column+"1").toString(column)+": "+it.value().toString());}
      const auto cell=[&](const char* column){return cells.value(QString::fromLatin1(column)+number).toString();};
      const auto process=full?cell("H"):summary?cell("A"):cell("B");
      const auto name=full?cell("C"):summary?cell("B"):cell("E");
      const auto note=full?cell("I"):summary?cell("C")+"\n"+cell("D"):cell("C")+"\n"+cell("D")+"\n"+cell("F");
      entries.append(QJsonObject{{"name",name},{"processText",process},{"note",note},{"source",label},
        {"sheet",source},{"row",number},{"domain",domain},{"details",details.join("\n")},
        {"executables",QJsonArray::fromStringList(domain?QStringList():executableNames(process))}});
    }
  }
  return entries;
}
