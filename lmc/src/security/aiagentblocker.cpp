/****************************************************************************
**
** This file is part of LAN Messenger.
**
** Copyright (c) 2010 - 2026 LAN Messenger Contributors.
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

#include "security/aiagentblocker.h"
#include "core/settings.h"
#include "core/trace.h"
#include "adminaudit.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <QUuid>

#ifdef Q_OS_WIN
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <tlhelp32.h>
#elif defined(Q_OS_LINUX)
#include <signal.h>
#include <cerrno>
#include <cstring>
#endif

AiAgentBlocker* AiAgentBlocker::instance() {
  static AiAgentBlocker* s_instance = new AiAgentBlocker(qApp);
  return s_instance;
}

AiAgentBlocker::AiAgentBlocker(QObject* parent)
    : QObject(parent),
      m_policy(defaultPolicy()),
      m_scanTimer(new QTimer(this)) {
  loadFromSettings();
  lmcSettings settings;
  m_enforcementEnabled = settings.value("Security/AgentEnforcementEnabled",false).toBool();
  connect(m_scanTimer, &QTimer::timeout, this, &AiAgentBlocker::enforceNow);
}

AiAgentBlocker::~AiAgentBlocker() {
  stop();
}

const QList<AiAgentSpec>& AiAgentBlocker::builtInSpecs() {
  static const QList<AiAgentSpec> legacy = {
      {
          QStringLiteral("autogpt"),
          QStringLiteral("AutoGPT"),
          QStringLiteral("autogpt.exe / python -m autogpt"),
          QStringLiteral("autonomous"),
          QStringLiteral("High"),
          QStringLiteral("Goal-driven autonomous loop, local shell and file-system automation daemon"),
          {QStringLiteral("autogpt.exe"), QStringLiteral("autogpt"), QStringLiteral("autogpt-cli.exe"), QStringLiteral("autogpt-cli")},
          {QStringLiteral("python -m autogpt"), QStringLiteral("autogpt.py"), QStringLiteral("autogpt/app/main.py")},
      },
      {
          QStringLiteral("babyagi"),
          QStringLiteral("BabyAGI"),
          QStringLiteral("babyagi.exe / babyagi.py"),
          QStringLiteral("autonomous"),
          QStringLiteral("High"),
          QStringLiteral("Autonomous task-decomposition and infinite sub-task execution loop"),
          {QStringLiteral("babyagi.exe"), QStringLiteral("babyagi")},
          {QStringLiteral("babyagi.py"), QStringLiteral("python -m babyagi")},
      },
      {
          QStringLiteral("devin"),
          QStringLiteral("Devin / OpenHands"),
          QStringLiteral("openhands-daemon / devin-agent"),
          QStringLiteral("coding"),
          QStringLiteral("High"),
          QStringLiteral("Autonomous coding engineering agent controlling local terminal and containers"),
          {QStringLiteral("openhands-daemon.exe"), QStringLiteral("openhands-daemon"), QStringLiteral("openhands.exe"), QStringLiteral("openhands"), QStringLiteral("devin-agent.exe"), QStringLiteral("devin-agent")},
          {QStringLiteral("openhands-daemon"), QStringLiteral("python -m openhands"), QStringLiteral("devin-agent")},
      },
      {
          QStringLiteral("metagpt"),
          QStringLiteral("MetaGPT"),
          QStringLiteral("metagpt-worker / python -m metagpt"),
          QStringLiteral("coding"),
          QStringLiteral("High"),
          QStringLiteral("Multi-agent orchestration driving local code generation and compilation"),
          {QStringLiteral("metagpt-worker.exe"), QStringLiteral("metagpt-worker"), QStringLiteral("metagpt.exe"), QStringLiteral("metagpt")},
          {QStringLiteral("python -m metagpt"), QStringLiteral("metagpt.py"), QStringLiteral("metagpt-worker")},
      },
      {
          QStringLiteral("crewai"),
          QStringLiteral("CrewAI"),
          QStringLiteral("crewai-exec / crewai_runner"),
          QStringLiteral("autonomous"),
          QStringLiteral("Medium"),
          QStringLiteral("Role-based multi-agent orchestration executing local Python/shell tools"),
          {QStringLiteral("crewai-exec.exe"), QStringLiteral("crewai-exec"), QStringLiteral("crewai_runner.exe"), QStringLiteral("crewai_runner"), QStringLiteral("crewai.exe"), QStringLiteral("crewai")},
          {QStringLiteral("python -m crewai"), QStringLiteral("crewai_runner"), QStringLiteral("crewai-exec")},
      },
      {
          QStringLiteral("autogen"),
          QStringLiteral("Microsoft AutoGen"),
          QStringLiteral("autogen-agent / pyautogen"),
          QStringLiteral("autonomous"),
          QStringLiteral("High"),
          QStringLiteral("Multi-agent conversation engine with local automated Code Executor"),
          {QStringLiteral("autogen-agent.exe"), QStringLiteral("autogen-agent"), QStringLiteral("autogenstudio.exe"), QStringLiteral("autogenstudio")},
          {QStringLiteral("autogenstudio"), QStringLiteral("python -m autogen"), QStringLiteral("pyautogen")},
      },
      {
          QStringLiteral("claudeComputerUse"),
          QStringLiteral("Claude Computer Use"),
          QStringLiteral("claude-computer-use / anthropic-desktop"),
          QStringLiteral("system-control"),
          QStringLiteral("High"),
          QStringLiteral("Autonomous OS GUI agent with screen capture, mouse click, and keyboard control"),
          {QStringLiteral("claude-computer-use.exe"), QStringLiteral("claude-computer-use"), QStringLiteral("anthropic-desktop.exe"), QStringLiteral("anthropic-desktop"), QStringLiteral("claude-code.exe")},
          {QStringLiteral("claude-computer-use"), QStringLiteral("anthropic-desktop")},
      },
      {
          QStringLiteral("openaiOperator"),
          QStringLiteral("OpenAI Operator / Codex Agent"),
          QStringLiteral("operator-daemon / codex-runner"),
          QStringLiteral("system-control"),
          QStringLiteral("High"),
          QStringLiteral("Browser/local development autonomous control agent and Codex runner"),
          {QStringLiteral("operator-daemon.exe"), QStringLiteral("operator-daemon"), QStringLiteral("codex-runner.exe"), QStringLiteral("codex-runner"), QStringLiteral("codex.exe"), QStringLiteral("codex")},
          {QStringLiteral("operator-daemon"), QStringLiteral("codex-runner"), QStringLiteral("@openai/codex")},
      },
      {
          QStringLiteral("agentgpt"),
          QStringLiteral("AgentGPT"),
          QStringLiteral("agentgpt-node / agentgpt.exe"),
          QStringLiteral("autonomous"),
          QStringLiteral("Medium"),
          QStringLiteral("Autonomous goal-execution daemon spawning local child processes"),
          {QStringLiteral("agentgpt-node.exe"), QStringLiteral("agentgpt-node"), QStringLiteral("agentgpt.exe"), QStringLiteral("agentgpt")},
          {QStringLiteral("agentgpt-node"), QStringLiteral("agentgpt")},
      },
      {
          QStringLiteral("chatdev"),
          QStringLiteral("ChatDev"),
          QStringLiteral("chatdev-run / python run.py"),
          QStringLiteral("coding"),
          QStringLiteral("High"),
          QStringLiteral("Virtual software company agent invoking local compilers and test runners"),
          {QStringLiteral("chatdev-run.exe"), QStringLiteral("chatdev-run"), QStringLiteral("chatdev.exe"), QStringLiteral("chatdev")},
          {QStringLiteral("chatdev-run"), QStringLiteral("chatdev/run.py"), QStringLiteral("python -m chatdev")},
      },
      {
          QStringLiteral("opencode"),
          QStringLiteral("OpenCode"),
          QStringLiteral("opencode.exe / opencode-cli / opencode"),
          QStringLiteral("coding"),
          QStringLiteral("High"),
          QStringLiteral("Terminal-based open-source autonomous coding agent modifying files & running shell commands"),
          {QStringLiteral("opencode.exe"), QStringLiteral("opencode-cli.exe"), QStringLiteral("opencode"), QStringLiteral("opencode-cli")},
          {QStringLiteral("opencode-cli"), QStringLiteral("opencode-ai"), QStringLiteral("@opencode-ai/opencode")},
      },
  };
  static const QList<AiAgentSpec> ordered=[] {
    QList<AiAgentSpec> result;QSet<QString> used;
    const auto add=[&](const QString& key,const QString& name,const QString& exe,const QString& priority,const QString& note,bool controllable){
      AiAgentSpec entry{key,name,exe,priority,priority,note,{},{}};entry.processControl=controllable;
      if(controllable){
        for(const auto& old:legacy){if(old.matchExecutables.contains(exe,Qt::CaseInsensitive) && !used.contains(old.key)){entry.key=old.key;entry.matchExecutables=old.matchExecutables;entry.matchCmdSignatures=old.matchCmdSignatures;used.insert(old.key);break;}}
        if(!entry.matchExecutables.contains(exe,Qt::CaseInsensitive))entry.matchExecutables.append(exe.toLower());
      }
      result.append(entry);
    };
#include "agentcatalog.inc"
    for(const auto& old:legacy)if(!used.contains(old.key))result.append(old);
    return result;
  }();
  return ordered;
}

int AiAgentBlocker::controlGroup(const AiAgentSpec& spec) {
  if(!spec.processControl)return spec.category.startsWith("4.")?4:3;
  return spec.category.startsWith("1.")?1:2;
}
QString AiAgentBlocker::controlGroupLabel(int group) {
  switch(group){
    case 1:return tr("1. 즉시 차단");
    case 2:return tr("2. 단독 차단");
    case 3:return tr("3. 조건별 통제");
    case 4:return tr("4. 차단 제외");
    default:return tr("구분 없음");
  }
}
QString AiAgentBlocker::controlLabel(const QJsonObject& entry) {
  AiAgentSpec spec;spec.category=entry.value("priority").toString();spec.processControl=entry.value("processControl").toBool(true);
  QString type;
  if(entry.value("custom").toBool())type=tr("사용자 추가");
  else if(spec.category=="autonomous")type=tr("자율 작업");
  else if(spec.category=="coding")type=tr("코딩");
  else if(spec.category=="system-control")type=tr("시스템 조작");
  auto label=controlGroupLabel(controlGroup(spec));if(!type.isEmpty())label+=" ("+type+")";
  return label;
}

bool AiAgentBlocker::validateCustomAgent(AiAgentSpec& spec, QString* error) {
  spec.name = spec.name.trimmed();
  QStringList normalized;
  const QRegularExpression executable(QStringLiteral("^[a-z0-9][a-z0-9_. -]{0,127}$"));
  const QStringList reserved = {"python", "python3", "pythonw", "node", "nodejs", "java", "javaw",
      "cmd", "powershell", "pwsh", "bash", "sh", "wscript", "cscript", "rundll32", "dllhost",
      "svchost", "system", "registry", "smss", "csrss", "wininit", "winlogon", "services", "lsass",
      "explorer", "taskmgr", "conhost", "dwm", "chrome", "msedge", "firefox", "iexplore", "lmc", "lan-messenger"};
  if(spec.name.isEmpty() || spec.name.size() > 100 || spec.matchExecutables.isEmpty() || spec.matchExecutables.size() > 16) {
    if(error) *error = tr("Enter a name (up to 100 characters) and 1 to 16 executable names.");
    return false;
  }
  for(QString value : spec.matchExecutables) {
    value = value.trimmed().toLower();
    QString stem = value;
    if(stem.endsWith(".exe")) stem.chop(4);
    bool shared=false;for(const auto& entry:builtInSpecs())if(!entry.processControl){auto binary=entry.processBinary.toLower();if(binary.endsWith(".exe"))binary.chop(4);if(stem==binary)shared=true;}
    if(!executable.match(value).hasMatch() || (value.contains(' ') && !value.endsWith(".exe")) ||
       reserved.contains(stem) || stem.startsWith("python") || shared) {
      if(error) *error = tr("Use exact agent executable names, such as myagent.exe. Paths, wildcards, browsers, system processes and shared runtimes are not allowed.");
      return false;
    }
    if(!normalized.contains(value)) normalized.append(value);
  }
  spec.matchExecutables = normalized;
  spec.processBinary = normalized.join(", ");
  spec.category = "custom";
  spec.description = tr("Custom agent: exact executable name match.");
  spec.matchCmdSignatures.clear();
  return true;
}

QList<AiAgentSpec>& AiAgentBlocker::registry() {
  static QList<AiAgentSpec> entries = [] {
    QList<AiAgentSpec> list = builtInSpecs();
    lmcSettings settings;
    const auto json = QJsonDocument::fromJson(settings.value("Security/CustomAiAgents").toByteArray()).array();
    const QRegularExpression keyPattern("^custom_[a-f0-9]{32}$");
    for(const auto& value : json) {
      if(list.size() >= builtInSpecs().size() + 100) break;
      const auto object = value.toObject();
      AiAgentSpec spec;
      spec.key = object.value("key").toString();
      spec.name = object.value("name").toString();
      for(const auto& exe : object.value("executables").toArray()) spec.matchExecutables.append(exe.toString());
      if(!keyPattern.match(spec.key).hasMatch() || !validateCustomAgent(spec, nullptr)) continue;
      bool duplicate = false;
      for(const auto& existing : list) {
        if(existing.key == spec.key) duplicate = true;
        for(const auto& exe : existing.matchExecutables)
          if(spec.matchExecutables.contains(exe.toLower())) duplicate = true;
      }
      if(!duplicate) list.append(spec);
    }
    return list;
  }();
  return entries;
}

const QList<AiAgentSpec>& AiAgentBlocker::specs() { return registry(); }

bool AiAgentBlocker::isCustomAgent(const QString& key) {
  for(const auto& spec : specs()) if(spec.key == key) return spec.category == "custom";
  return false;
}

void AiAgentBlocker::saveCustomSpecs() {
  QJsonArray entries;
  for(const auto& spec : specs()) {
    if(spec.category != "custom") continue;
    entries.append(QJsonObject{{"key", spec.key}, {"name", spec.name},
        {"executables", QJsonArray::fromStringList(spec.matchExecutables)}});
  }
  lmcSettings settings;
  settings.setValue("Security/CustomAiAgents", QJsonDocument(entries).toJson(QJsonDocument::Compact));
  settings.sync();
}

bool AiAgentBlocker::saveCustomAgent(const QString& key, const QString& name, const QStringList& executables, QString* error) {
  if((!key.isEmpty() && !isCustomAgent(key)) || (key.isEmpty() && specs().size() >= builtInSpecs().size() + 100)) {
    if(error) *error = tr("Only custom agents can be edited; at most 100 custom agents can be added.");
    return false;
  }
  AiAgentSpec spec;
  spec.key = key.isEmpty() ? "custom_" + QUuid::createUuid().toString(QUuid::WithoutBraces).remove('-') : key;
  spec.name = name;
  spec.matchExecutables = executables;
  if(!validateCustomAgent(spec, error)) return false;
  for(const auto& existing : specs()) {
    if(existing.key == spec.key) continue;
    for(const auto& exe : existing.matchExecutables) {
      if(spec.matchExecutables.contains(exe.toLower())) {
        if(error) *error = tr("An executable name is already registered by %1.").arg(existing.name);
        return false;
      }
    }
  }
  auto& list = registry();
  bool replaced = false;
  for(auto& existing : list) if(existing.key == spec.key) { existing = spec; replaced = true; break; }
  if(!replaced) list.append(spec);
  m_policy[spec.key] = true;
  saveCustomSpecs();
  saveToSettings();
  emit specsChanged();
  emit policyChanged(m_policy);
  updateEnforcementTimer();
  return true;
}

bool AiAgentBlocker::removeCustomAgent(const QString& key) {
  if(!isCustomAgent(key)) return false;
  auto& list = registry();
  for(int i = 0; i < list.size(); ++i) if(list[i].key == key) { list.removeAt(i); break; }
  m_policy.remove(key);
  lmcSettings settings;
  settings.remove(QString::fromLatin1(IDS_AIAGENT_GROUP) + "/" + key);
  settings.sync();
  saveCustomSpecs();
  emit specsChanged();
  emit policyChanged(m_policy);
  updateEnforcementTimer();
  return true;
}

QMap<QString, bool> AiAgentBlocker::defaultPolicy() {
  QMap<QString, bool> defaults;
  for(const AiAgentSpec& spec : specs()) {
    defaults.insert(spec.key, true); // New installations allow every agent.
  }
  return defaults;
}

QString AiAgentBlocker::serializePolicy(const QMap<QString, bool>& policyMap) {
  QStringList parts;
  for(const AiAgentSpec& spec : specs()) {
    const bool allowed = policyMap.value(spec.key, true);
    parts.append(spec.key + QLatin1Char('=') + (allowed ? QLatin1Char('1') : QLatin1Char('0')));
  }
  return parts.join(QLatin1Char(';'));
}

QMap<QString, bool> AiAgentBlocker::deserializePolicy(const QString& serialized) {
  QMap<QString, bool> result = defaultPolicy();
  if(serialized.trimmed().isEmpty()) {
    return result;
  }
  const QStringList entries = serialized.split(QLatin1Char(';'), Qt::SkipEmptyParts);
  for(const QString& entry : entries) {
    const int eq = entry.indexOf(QLatin1Char('='));
    if(eq <= 0)
      continue;
    const QString key = entry.left(eq).trimmed();
    const QString val = entry.mid(eq + 1).trimmed();
    if(result.contains(key)) {
      result[key] = (val == QLatin1String("1") || val.compare(QLatin1String("true"), Qt::CaseInsensitive) == 0);
    }
  }
  return result;
}

QString AiAgentBlocker::matchBlockedAgentKey(const QString& processName,
                                             const QString& commandLine,
                                             const QMap<QString, bool>& policyMap) {
  const QString baseName = QFileInfo(processName).fileName().trimmed().toLower();
  const QString lowerCmd = commandLine.trimmed().toLower();
  if(baseName.isEmpty() && lowerCmd.isEmpty()) {
    return QString();
  }

  for(const AiAgentSpec& spec : specs()) {
    const bool allowed = policyMap.value(spec.key, true);
    if(allowed || !spec.processControl) {
      continue;
    }

    for(const QString& exe : spec.matchExecutables) {
      if(baseName == exe.toLower()) {
        return spec.key;
      }
    }

    if(!lowerCmd.isEmpty()) {
      for(const QString& sig : spec.matchCmdSignatures) {
        if(lowerCmd.contains(sig.toLower())) {
          return spec.key;
        }
      }
    }
  }

  return QString();
}

QMap<QString, bool> AiAgentBlocker::policy() const {
  return m_policy;
}

bool AiAgentBlocker::isAllowed(const QString& key) const {
  return m_policy.value(key, true);
}

void AiAgentBlocker::setAgentAllowed(const QString& key, bool allowed) {
  if(!allowed){for(const auto& spec:specs())if(spec.key==key && !spec.processControl)return;}
  if(!m_policy.contains(key))
    return;
  if(m_policy.value(key) == allowed)
    return;
  m_policy[key] = allowed;
  saveToSettings();
  emit policyChanged(m_policy);
  updateEnforcementTimer();
  if(!allowed) {
    enforceNow();
  }
}

void AiAgentBlocker::setPolicy(const QMap<QString, bool>& newPolicy) {
  QMap<QString, bool> merged = defaultPolicy();
  for(auto it = merged.begin(); it != merged.end(); ++it) {
    if(newPolicy.contains(it.key())) {
      it.value() = newPolicy.value(it.key());
    }
  }
  m_policy = merged;
  saveToSettings();
  emit policyChanged(m_policy);
  updateEnforcementTimer();
  enforceNow();
}

void AiAgentBlocker::setAllAllowed(bool allowed) {
  for(auto it = m_policy.begin(); it != m_policy.end(); ++it) {
    it.value() = allowed;
  }
  saveToSettings();
  emit policyChanged(m_policy);
  updateEnforcementTimer();
  if(!allowed) {
    enforceNow();
  }
}

QString AiAgentBlocker::serializedPolicy() const {
  return serializePolicy(m_policy);
}

void AiAgentBlocker::applySerializedPolicy(const QString& serialized) {
  setPolicy(deserializePolicy(serialized));
}

void AiAgentBlocker::start(int intervalMs) {
  if(intervalMs < 1000)
    intervalMs = 1000;
  m_started = true;
  m_interval = intervalMs;
  updateEnforcementTimer();
  enforceNow();
}

QJsonObject AiAgentBlocker::managementSnapshot() const {
  QJsonArray agents;
  for(const auto& spec : specs()) agents.append(QJsonObject{
      {"key", spec.key}, {"name", spec.name}, {"executables", spec.processBinary}, {"matchExecutables",QJsonArray::fromStringList(spec.matchExecutables)}, {"processControl",spec.processControl},{"priority",spec.category},{"note",spec.description},
      {"custom", isCustomAgent(spec.key)}, {"allowed", isAllowed(spec.key)}});
  const QJsonObject policy{{"agents",agents},{"enforcementEnabled",m_enforcementEnabled}};
  const auto revision=QCryptographicHash::hash(QJsonDocument(policy).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256).toHex();
  lmcSettings settings;
  return {{"agents",agents},{"revision",QString::fromLatin1(revision)},{"enforcementEnabled",m_enforcementEnabled},
    {"enforcementIntervalMs",3000},{"blockedCount",blockedCount(policy)},{"dailySchedule","매일 오전 9시 (한국시간)"},
    {"dailyLastResult",QJsonDocument::fromJson(settings.value("Security/AgentDailyLastResult").toByteArray()).object()}};
}

QJsonObject AiAgentBlocker::applyManagementCommand(const QJsonObject& command) {
  const auto result = [this](bool ok, const QString& message) {
    return QJsonObject{{"ok", ok}, {"message", message}, {"state", managementSnapshot()}};
  };
  if(command.value("revision").toString() != managementSnapshot().value("revision").toString())
    return result(false, tr("설정이 변경되었습니다. 최신 목록을 확인한 뒤 다시 요청하십시오."));
  const QString op = command.value("op").toString(), key = command.value("key").toString();
  bool known = false;
  for(const auto& spec : specs()) if(spec.key == key) known = true;
  QString error;
  if(op == "policy" && known && command.value("allowed").isBool()) {
    for(const auto& spec:specs())if(spec.key==key && !spec.processControl && !command.value("allowed").toBool())return result(false,tr("이 항목은 공용 프로세스이므로 이름만으로 차단할 수 없습니다. 비고의 조건별 통제가 필요합니다."));
    setAgentAllowed(key, command.value("allowed").toBool());
    if(!command.value("allowed").toBool())setEnforcementEnabled(true);
  } else if(op == "enforcement" && command.value("enabled").isBool()) {
    setEnforcementEnabled(command.value("enabled").toBool());
  } else if(op == "save" && command.value("key").isString() && command.value("name").isString() && command.value("executables").isArray()) {
    const auto values = command.value("executables").toArray();
    if(values.isEmpty() || values.size() > 16) return result(false, tr("실행 파일 이름은 1~16개를 입력하십시오."));
    QStringList executables;
    for(const auto& value : values) {
      if(!value.isString() || value.toString().size() > 128) return result(false, tr("실행 파일 이름이 올바르지 않습니다."));
      executables << value.toString();
    }
    if(!saveCustomAgent(key, command.value("name").toString(), executables, &error)) return result(false, error);
  } else if(op == "remove" && isCustomAgent(key)) {
    if(!removeCustomAgent(key)) return result(false, tr("항목을 삭제하지 못했습니다."));
  } else return result(false, tr("지원하지 않는 요청 또는 올바르지 않은 항목입니다."));
  // Verify persistence rather than claiming a successful save after a disk error.
  lmcSettings settings;
  QJsonArray custom;
  for(const auto& spec : specs()) if(isCustomAgent(spec.key)) custom.append(QJsonObject{
      {"key", spec.key}, {"name", spec.name}, {"executables", QJsonArray::fromStringList(spec.matchExecutables)}});
  settings.setValue("Security/CustomAiAgents", QJsonDocument(custom).toJson(QJsonDocument::Compact));
  settings.setValue("Security/AgentEnforcementEnabled",m_enforcementEnabled);
  settings.beginGroup(QLatin1String(IDS_AIAGENT_GROUP));
  settings.remove("");
  for(auto it = m_policy.constBegin(); it != m_policy.constEnd(); ++it) settings.setValue(it.key(), it.value());
  settings.endGroup(); settings.sync();
  if(settings.status() != QSettings::NoError)
    return result(false, tr("현재 실행에는 적용했으나 설정 파일 저장에 실패했습니다. 파일 접근 권한을 확인하십시오."));
  return result(true, tr("대상 PC에 적용하고 저장했습니다. 프로세스 종료 성공 여부는 관리자 상태 조회의 운영 기록에서 확인하십시오."));
}

void AiAgentBlocker::stop() {
  m_started=false;
  if(m_scanTimer->isActive()) {
    m_scanTimer->stop();
  }
}

void AiAgentBlocker::loadFromSettings() {
  lmcSettings settings;
  settings.beginGroup(QLatin1String(IDS_AIAGENT_GROUP));
  for(const AiAgentSpec& spec : specs()) {
    m_policy[spec.key] = settings.value(spec.key, true).toBool();
  }
  settings.endGroup();
}

void AiAgentBlocker::saveToSettings() const {
  lmcSettings settings;
  settings.beginGroup(QLatin1String(IDS_AIAGENT_GROUP));
  for(auto it = m_policy.constBegin(); it != m_policy.constEnd(); ++it) {
    settings.setValue(it.key(), it.value());
  }
  settings.endGroup();
  settings.sync();
}

int AiAgentBlocker::enforceNow() {
  int blockedCount = 0;
  if(!m_started || !m_enforcementEnabled) return 0;

  // Quick check: if every agent is allowed, skip OS enumeration entirely
  bool anyBlocked = false;
  for(auto it = m_policy.constBegin(); it != m_policy.constEnd(); ++it) {
    if(!it.value()) {
      anyBlocked = true;
      break;
    }
  }
  if(!anyBlocked) {
    return 0;
  }

#ifdef Q_OS_WIN
  const DWORD selfPid = GetCurrentProcessId();
  HANDLE hSnap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if(hSnap != INVALID_HANDLE_VALUE) {
    PROCESSENTRY32W pe;
    pe.dwSize = sizeof(PROCESSENTRY32W);
    if(Process32FirstW(hSnap, &pe)) {
      do {
        if(pe.th32ProcessID == 0 || pe.th32ProcessID == selfPid)
          continue;

        const QString exeName = QString::fromWCharArray(pe.szExeFile);
        const QString matchedKey = matchBlockedAgentKey(exeName, QString(), m_policy);
        if(!matchedKey.isEmpty()) {
          HANDLE hProc = OpenProcess(PROCESS_TERMINATE, FALSE, pe.th32ProcessID);
          if(hProc) {
            const BOOL terminated = TerminateProcess(hProc, 1);
            const DWORD errorCode = terminated ? 0 : GetLastError();
            CloseHandle(hProc);
            if(!terminated) {
              const QString reason = QStringLiteral("TerminateProcess failed (Windows error %1)").arg(errorCode);
              lmcTrace::write(QStringLiteral("AiAgentBlocker: failed to terminate %1 pid=%2: %3").arg(exeName).arg(pe.th32ProcessID).arg(reason));
              emit agentProcessBlockFailed(exeName, pe.th32ProcessID, reason);
            }
            if(terminated) {
              ++blockedCount;
              QString agentName = matchedKey;
              for(const AiAgentSpec& spec : specs()) {
                if(spec.key == matchedKey) {
                  agentName = spec.name;
                  break;
                }
              }
              lmcTrace::write(QStringLiteral("AiAgentBlocker: terminated blocked agent process %1 (%2, pid=%3)")
                                  .arg(exeName, agentName)
                                  .arg(pe.th32ProcessID));
              emit agentProcessBlocked(matchedKey, agentName, exeName, static_cast<qint64>(pe.th32ProcessID));
            }
          } else {
            const QString reason = QStringLiteral("OpenProcess denied (Windows error %1)").arg(GetLastError());
            lmcTrace::write(QStringLiteral("AiAgentBlocker: failed to open %1 pid=%2: %3").arg(exeName).arg(pe.th32ProcessID).arg(reason));
            emit agentProcessBlockFailed(exeName, pe.th32ProcessID, reason);
          }
        }
      } while(Process32NextW(hSnap, &pe));
    }
    CloseHandle(hSnap);
  }
#elif defined(Q_OS_LINUX)
  const qint64 selfPid = QCoreApplication::applicationPid();
  QDir procDir(QStringLiteral("/proc"));
  const QStringList entries = procDir.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
  for(const QString& entry : entries) {
    bool ok = false;
    const qint64 pid = entry.toLongLong(&ok);
    if(!ok || pid <= 1 || pid == selfPid)
      continue;

    QString comm;
    QFile commFile(QStringLiteral("/proc/%1/comm").arg(pid));
    if(commFile.open(QIODevice::ReadOnly)) {
      comm = QString::fromUtf8(commFile.readAll()).trimmed();
    }

    QString cmdline;
    QFile cmdFile(QStringLiteral("/proc/%1/cmdline").arg(pid));
    if(cmdFile.open(QIODevice::ReadOnly)) {
      QByteArray raw = cmdFile.readAll();
      raw.replace('\0', ' ');
      cmdline = QString::fromUtf8(raw).trimmed();
    }

    const QString matchedKey = matchBlockedAgentKey(comm, cmdline, m_policy);
    if(!matchedKey.isEmpty()) {
      if(::kill(static_cast<pid_t>(pid), SIGTERM) == 0) {
        ++blockedCount;
        QString agentName = matchedKey;
        for(const AiAgentSpec& spec : specs()) {
          if(spec.key == matchedKey) {
            agentName = spec.name;
            break;
          }
        }
        lmcTrace::write(QStringLiteral("AiAgentBlocker: terminated blocked agent process %1 (%2, pid=%3)")
                            .arg(comm, agentName)
                            .arg(pid));
        emit agentProcessBlocked(matchedKey, agentName, comm, pid);
      } else {
        const QString reason = QString::fromLocal8Bit(std::strerror(errno));
        lmcTrace::write(QStringLiteral("AiAgentBlocker: failed to terminate %1 pid=%2: %3").arg(comm).arg(pid).arg(reason));
        emit agentProcessBlockFailed(comm, pid, reason);
      }
    }
  }
#endif

  return blockedCount;
}

void AiAgentBlocker::updateEnforcementTimer() {
  bool blocked=false;
  for(auto it=m_policy.constBegin();it!=m_policy.constEnd();++it) if(!it.value()){blocked=true;break;}
  if(m_started && m_enforcementEnabled && blocked) m_scanTimer->start(m_interval);
  else m_scanTimer->stop();
}
void AiAgentBlocker::setEnforcementEnabled(bool enabled) {
  m_enforcementEnabled=enabled;
  lmcSettings settings;
  settings.setValue("Security/AgentEnforcementEnabled",enabled);settings.sync();
  updateEnforcementTimer();
  AdminAudit::record("agent-enforcement",enabled?"enabled":"disabled",enabled?"3-second enforcement enabled by explicit configuration":"3-second enforcement disabled; daily check remains enabled");
  if(enabled)enforceNow();
}

int AiAgentBlocker::blockedCount(const QJsonObject& state) {
  int count=0;
  for(const auto& value:state.value("agents").toArray())if(value.toObject().value("allowed").isBool() && !value.toObject().value("allowed").toBool() && value.toObject().value("processControl").toBool(true))++count;
  return count;
}
QString AiAgentBlocker::enforcementStatus(const QJsonObject& state) {
  if(!state.contains("enforcementEnabled") || !state.value("agents").isArray())return tr("대상 PC는 차단 모드 조회를 지원하지 않는 구버전입니다. 업데이트하십시오.");
  const int count=blockedCount(state);
  if(count==0)return tr("차단 대상 없음");
  return state.value("enforcementEnabled").toBool()?tr("3초 차단 켜짐 · 차단 대상 %1개").arg(count):tr("3초 차단 꺼짐 · 차단 지정 %1개").arg(count);
}
