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


#include "core/trace.h"
#include "network.h"
#include "security/adminaudit.h"
#include "security/terminationdiagnostics.h"

lmcNetwork::lmcNetwork(QObject* parent)
    : QObject(parent) {
  pUdpNetwork = new lmcUdpNetwork(this);
  pTcpNetwork = new lmcTcpNetwork(this);
  pWebNetwork = new lmcWebNetwork(this);
  connect(pUdpNetwork, &lmcUdpNetwork::broadcastReceived, this, &lmcNetwork::udp_receiveBroadcast);
  connect(pTcpNetwork, &lmcTcpNetwork::newConnection, this, &lmcNetwork::tcp_newConnection);
  connect(pTcpNetwork, &lmcTcpNetwork::connectionLost, this, &lmcNetwork::tcp_connectionLost);
  connect(pTcpNetwork, &lmcTcpNetwork::messageReceived, this, &lmcNetwork::tcp_receiveMessage);
  connect(pTcpNetwork, &lmcTcpNetwork::progressReceived, this, &lmcNetwork::tcp_receiveProgress);
  connect(pWebNetwork, &lmcWebNetwork::messageReceived, this, &lmcNetwork::web_receiveMessage);
  pTimer = NULL;
  pCrypto = new lmcCrypto();
  ipAddress = QString();
  subnetMask = QString();
  networkInterface = QNetworkInterface();
  interfaceName = QString();
  isConnected = false;
  canReceive = false;
  pSettings = nullptr;
  m_resumeMonitor = new ResumeMonitor(this);
  m_recoveryTimer = new QTimer(this);
  m_recoveryTimer->setSingleShot(true);
  m_portRetry.setSingleShot(true);
  connect(&m_portRetry,&QTimer::timeout,this,&lmcNetwork::retryListeners);
  connect(m_resumeMonitor, &ResumeMonitor::recoveryRequested, this, &lmcNetwork::requestRecovery);
  connect(m_recoveryTimer, &QTimer::timeout, this, &lmcNetwork::rebuildConnection);
}

lmcNetwork::~lmcNetwork(void) {
  stop();
  pTcpNetwork->setCrypto(nullptr);
  delete pCrypto;
  delete pSettings;
}

void lmcNetwork::init(XmlMessage* pInitParams) {
  lmcTrace::write("Network initialized");

  pSettings = new lmcSettings();
  m_adapterReady = isConnected = getIPAddress();

  lmcTrace::write("Network interface selected: " + (networkInterface.isValid() ? networkInterface.humanReadableName() : "None") +
                  "\nIP address obtained: " + (ipAddress.isEmpty() ? "NULL" : ipAddress) +
                  "\nSubnet mask obtained: " + (subnetMask.isEmpty() ? "NULL" : subnetMask) +
                  "\nConnection status: " + (isConnected ? "OK" : "Fail"));

  int cliUdpPort = pInitParams->data(XN_ARGUDPPORT).toInt();
  int udpPort = cliUdpPort > 0 ? cliUdpPort : pSettings->value(IDS_UDPPORT, IDS_UDPPORT_VAL).toInt();
  int tcpPort = pSettings->value(IDS_TCPPORT, IDS_TCPPORT_VAL).toString().trimmed().toInt();
  QString protocolMode = pSettings->value(IDS_PROTOCOLMODE, IDS_PROTOCOLMODE_VAL).toString();
  bool legacyCompat = pSettings->value(IDS_LEGACYCOMPAT, IDS_LEGACYCOMPAT_VAL).toBool();
  if(protocolMode == "Strict v3.0")
    legacyCompat = false;
  else if(protocolMode == "Legacy v1.0")
    legacyCompat = true;
  pCrypto->setLegacyCompatibility(legacyCompat);
  pUdpNetwork->init(udpPort);
  pTcpNetwork->init(tcpPort);
}

void lmcNetwork::start(void) {
  if(m_running) return;
  m_running = true;
  lmcTrace::write("Network started");
  pCrypto->generateRSA();

  if(!pTimer) {
    pTimer = new QTimer(this);
    connect(pTimer, &QTimer::timeout, this, &lmcNetwork::timer_timeout);
  }
  pTimer->start(2000);

  pUdpNetwork->setCrypto(pCrypto);
  pTcpNetwork->setCrypto(pCrypto);
  if(m_adapterReady) {
    pUdpNetwork->setMulticastInterface(networkInterface);
    pUdpNetwork->setIPAddress(ipAddress, subnetMask);
    pTcpNetwork->setIPAddress(ipAddress);
    startListeners();
  }
  m_resumeMonitor->start();
}

void lmcNetwork::startListeners() {
  // Preserve working streams, transfers and discovery while repairing only failed listeners.
  auto notify=[this](const QString& message,bool recovered) {
    if(!message.isEmpty()) emit portNotice(message,recovered);
  };
  if(!pUdpNetwork->listening()) {
    pUdpNetwork->start();
    const int port=pUdpNetwork->receivePort();
    if(pUdpNetwork->canReceive) notify(m_udpStatus.recovered(port),true);
    else notify(m_udpStatus.failure(port,pUdpNetwork->receiveError(),pUdpNetwork->receiveErrorText()),false);
  }
  if(!pTcpNetwork->serverPort()) {
    pTcpNetwork->start();
    const int actual=pTcpNetwork->serverPort();
    if(actual) notify(m_tcpStatus.recovered(actual),true);
    else notify(m_tcpStatus.failure(pTcpNetwork->requestedPort(),pTcpNetwork->listenError(),pTcpNetwork->listenErrorText()),false);
  }
  canReceive = pUdpNetwork->listening();
  // With only UDP reception down, outbound announcements can still elicit TCP replies.
  isConnected = pTcpNetwork->serverPort()>0;
  if(!canReceive || !isConnected) m_portRetry.start(5000);
  else m_portRetry.stop();
}

void lmcNetwork::retryListeners() {
  if(!m_running || m_rebuilding || !m_adapterReady || m_recoveryTimer->isActive()) return;
  const bool online=isConnected, receiving=canReceive;
  startListeners();
  if(online!=isConnected || (isConnected && !receiving && canReceive)) emit connectionStateChanged();
}

void lmcNetwork::stop(void) {
  m_running = false;
  m_portRetry.stop();
  m_recoveryTimer->stop();
  m_resumeMonitor->stop();
  if(pTimer) pTimer->stop();

  pUdpNetwork->stop();
  pTcpNetwork->stop();
  pCrypto->clearSessions();
  isConnected = false; canReceive = false;

  lmcTrace::write("Network stopped");
}

QString lmcNetwork::physicalAddress(void) {
  if(networkInterface.isValid())
    return networkInterface.hardwareAddress();

  return QString();

  //	//	get the first active network interface
  //	QNetworkInterface networkInterface;

  //	if(getNetworkInterface(&networkInterface))
  //		return networkInterface.hardwareAddress();

  //	return QString();
}

void lmcNetwork::setLocalId(QString* lpszLocalId) {
  pUdpNetwork->setLocalId(lpszLocalId);
  pTcpNetwork->setLocalId(lpszLocalId);
}

void lmcNetwork::sendBroadcast(QString* lpszData) {
  pUdpNetwork->sendBroadcast(lpszData);
}

void lmcNetwork::addConnection(QString* lpszUserId, QString* lpszAddress, int nPort) {
  pTcpNetwork->addConnection(lpszUserId, lpszAddress, nPort);
}

int lmcNetwork::tcpServerPort(void) const {
  return pTcpNetwork->serverPort();
}

void lmcNetwork::sendMessage(QString* lpszReceiverId, QString* lpszAddress, QString* lpszData) {
  Q_UNUSED(lpszAddress);
  pTcpNetwork->sendMessage(lpszReceiverId, lpszData);
}

bool lmcNetwork::canSendTo(QString* lpszReceiverId) {
  return pTcpNetwork->canSendTo(lpszReceiverId);
}

void lmcNetwork::initSendFile(QString* lpszReceiverId, QString* lpszAddress, QString* lpszData, int nPort) {
  pTcpNetwork->initSendFile(lpszReceiverId, lpszAddress, lpszData, nPort);
}

void lmcNetwork::initReceiveFile(QString* lpszSenderId, QString* lpszAddress, QString* lpszData) {
  pTcpNetwork->initReceiveFile(lpszSenderId, lpszAddress, lpszData);
}

void lmcNetwork::fileOperation(FileMode mode, QString* lpszUserId, QString* lpszData) {
  pTcpNetwork->fileOperation(mode, lpszUserId, lpszData);
}

void lmcNetwork::sendWebMessage(QString* lpszUrl, QString* lpszData) {
  pWebNetwork->sendMessage(lpszUrl, lpszData);
}

void lmcNetwork::settingsChanged(void) {
  QString protocolMode = pSettings->value(IDS_PROTOCOLMODE, IDS_PROTOCOLMODE_VAL).toString();
  bool legacyCompat = pSettings->value(IDS_LEGACYCOMPAT, IDS_LEGACYCOMPAT_VAL).toBool();
  if(protocolMode == "Strict v3.0")
    legacyCompat = false;
  else if(protocolMode == "Legacy v1.0")
    legacyCompat = true;
  pCrypto->setLegacyCompatibility(legacyCompat);
  pUdpNetwork->settingsChanged();
  pTcpNetwork->settingsChanged();
}

void lmcNetwork::timer_timeout(void) {
  if(!m_running || m_rebuilding || m_recoveryTimer->isActive()) return;
  const QString previous = interfaceName + "/" + ipAddress + "/" + subnetMask;
  const bool adapterReady = getIPAddress(false);
  const bool changed = previous != interfaceName + "/" + ipAddress + "/" + subnetMask;
  if(changed || adapterReady!=m_adapterReady) rebuildConnection();
  else if(adapterReady && !m_portRetry.isActive() &&
          (!pUdpNetwork->listening() || !pTcpNetwork->serverPort())) retryListeners();
}

void lmcNetwork::requestRecovery(const QString& reason) {
  if(!m_running || m_rebuilding || m_recoveryTimer->isActive()) return;
  if(isConnected && QDateTime::currentMSecsSinceEpoch() - m_lastRepair < 2000) return;
  AdminAudit::record("network", "recovery", reason.left(180));
  TerminationDiagnostics::activity("통신 복구 요청: " + reason);
  m_recoveryTimer->start(750); // Merge automatic-resume, user-resume and unlock notifications.
}
void lmcNetwork::rebuildConnection() {
  if(!m_running || m_rebuilding) return;
  m_rebuilding = true;
  m_portRetry.stop();
  m_lastRepair = QDateTime::currentMSecsSinceEpoch();
  const bool wasConnected = isConnected;
  isConnected = false; canReceive = false;
  if(wasConnected) emit connectionStateChanged();
  pUdpNetwork->stop();
  pTcpNetwork->stop();
  pCrypto->clearSessions();
  m_adapterReady = getIPAddress(false);
  if(m_adapterReady) {
    pUdpNetwork->setMulticastInterface(networkInterface);
    pUdpNetwork->setIPAddress(ipAddress, subnetMask);
    pUdpNetwork->settingsChanged(); // Rebuild subnet broadcast targets, not accumulated old addresses.
    pTcpNetwork->setIPAddress(ipAddress);
    startListeners();
  }
  AdminAudit::record("network", isConnected && canReceive ? "recovered" : "retry", isConnected && canReceive ? "통신 소켓 재생성 완료. 상대방 재검색 시작" : "네트워크 준비 대기. 자동 재시도 예정");
  if(isConnected) emit connectionStateChanged();
  m_rebuilding = false;
}

void lmcNetwork::udp_receiveBroadcast(DatagramHeader* pHeader, QString* lpszData) {
  ++m_discoveryCount;
  m_lastDiscoveryUtc = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
  emit broadcastReceived(pHeader, lpszData);
}

void lmcNetwork::tcp_newConnection(QString* lpszUserId, QString* lpszAddress) {
  emit newConnection(lpszUserId, lpszAddress);
}

void lmcNetwork::tcp_connectionLost(QString* lpszUserId) {
  if(m_running) emit connectionLost(lpszUserId);
}

void lmcNetwork::tcp_receiveMessage(DatagramHeader* pHeader, QString* lpszData) {
  emit messageReceived(pHeader, lpszData);
}

void lmcNetwork::tcp_receiveProgress(QString* lpszUserId, QString* lpszData) {
  if(m_running) emit progressReceived(lpszUserId, lpszData);
}

void lmcNetwork::web_receiveMessage(QString* lpszData) {
  emit webMessageReceived(lpszData);
}

bool lmcNetwork::getIPAddress(bool verbose) {
  // If an interface is already being used, get it. Ignore all others
  networkInterface = QNetworkInterface::interfaceFromName(interfaceName);
  if(networkInterface.isValid()) {
    QNetworkAddressEntry addressEntry;
    if(isInterfaceUp(&networkInterface) && getIPAddress(&networkInterface, &addressEntry)) {
      ipAddress = addressEntry.ip().toString();
      subnetMask = addressEntry.netmask().toString();
      return true;
    }
    // The remembered adapter may stay present but down after sleep or a Wi-Fi/Ethernet switch.
    interfaceName.clear();
  }

  // Currently, not using preferred connection, since using preferred connection is not
  // working properly.
  // Get the preferred interface name from settings if checking for the first time
  //if(szInterfaceName.isNull())
  //	szInterfaceName = pSettings->value(IDS_CONNECTION, IDS_CONNECTION_VAL).toString();

  //bool usePreferred = (szInterfaceName.compare(IDS_CONNECTION_VAL, Qt::CaseInsensitive) != 0);
  bool usePreferred = false;

  lmcTrace::write("Checking for active network interface...", verbose);

  //	get a list of all network interfaces available in the system
  QList<QNetworkInterface> allInterfaces = QNetworkInterface::allInterfaces();

  bool activeFound = false;

  auto isVirtualInterface = [](const QNetworkInterface& iface) -> bool {
    QString n = iface.name().toLower();
    QString h = iface.humanReadableName().toLower();
    return n.startsWith("docker") || n.startsWith("veth") || n.startsWith("br-") ||
           n.startsWith("virbr") || n.startsWith("vmnet") || n.startsWith("vboxnet") ||
           n.startsWith("wsl") || n.startsWith("tun") || n.startsWith("tap") ||
           h.contains("virtual") || h.contains("vmware") || h.contains("vbox") ||
           h.contains("docker") || h.contains("wsl") || h.contains("hyper-v") ||
           h.contains("loopback");
  };

  // Pass 1: Prefer physical (non-virtual) interfaces with non-link-local IPv4
  // Pass 2: Fallback to any active interface
  for(int pass = 0; pass < 2; pass++) {
    for(int index = 0; index < allInterfaces.count(); index++) {
      if(usePreferred && interfaceName.compare(allInterfaces[index].name()) != 0)
        continue;

      if(pass == 0 && isVirtualInterface(allInterfaces[index]))
        continue;

      if(isInterfaceUp(&allInterfaces[index])) {
        activeFound = true;
        QNetworkAddressEntry addressEntry;
        if(getIPAddress(&allInterfaces[index], &addressEntry)) {
          if(pass == 0 && addressEntry.ip().toString().startsWith("169.254."))
            continue;
          lmcTrace::write("Active network interface found: " + allInterfaces[index].humanReadableName(),
                          verbose);
          ipAddress = addressEntry.ip().toString();
          subnetMask = addressEntry.netmask().toString();
          networkInterface = allInterfaces[index];
          interfaceName = allInterfaces[index].name();
          return true;
        }
      }
    }
  }

  lmcTrace::write(QString("Warning: ") + (activeFound ? "No IP address found" : "No active network interface found"),
                  verbose);
  ipAddress = QString();
  subnetMask = QString();
  return false;
}

bool lmcNetwork::getIPAddress(QNetworkInterface* pNetworkInterface, QNetworkAddressEntry* pAddressEntry) {
  //	get a list of all associated ip addresses of the interface
  QList<QNetworkAddressEntry> addressEntries = pNetworkInterface->addressEntries();
  //	return the first non-link-local ipv4 address if available
  for(int index = 0; index < addressEntries.count(); index++) {
    if(addressEntries[index].ip().protocol() == QAbstractSocket::IPv4Protocol &&
       !addressEntries[index].ip().toString().startsWith("169.254.")) {
      *pAddressEntry = addressEntries[index];
      return true;
    }
  }
  for(int index = 0; index < addressEntries.count(); index++) {
    if(addressEntries[index].ip().protocol() == QAbstractSocket::IPv4Protocol) {
      *pAddressEntry = addressEntries[index];
      return true;
    }
  }
  // if ipv4 address is not present, check for ipv6 address
  for(int index = 0; index < addressEntries.count(); index++) {
    if(addressEntries[index].ip().protocol() == QAbstractSocket::IPv6Protocol) {
      *pAddressEntry = addressEntries[index];
      return true;
    }
  }

  return false;
}

bool lmcNetwork::getNetworkInterface(QNetworkInterface* pNetworkInterface) {
  // If an interface is already being used, get it. Ignore all others
  if(networkInterface.isValid()) {
    *pNetworkInterface = networkInterface;
    return isInterfaceUp(pNetworkInterface);
  }

  // Get the preferred interface name from settings if checking for the first time
  if(interfaceName.isNull())
    interfaceName = pSettings->value(IDS_CONNECTION, IDS_CONNECTION_VAL).toString();

  QString szPreferred = interfaceName;
  // Currently, hard coding usePreferred to False, since using preferred connection is not
  // working properly.
  //bool usePreferred = (szPreferred.compare(IDS_CONNECTION_VAL, Qt::CaseInsensitive) != 0);
  bool usePreferred = false;

  // Return true if preferred interface is available
  if(usePreferred && getNetworkInterface(pNetworkInterface, &szPreferred))
    return true;

  // Return true if a fallback interface is available
  if(!usePreferred && getNetworkInterface(pNetworkInterface, NULL))
    return true;

  return false;
}

bool lmcNetwork::getNetworkInterface(QNetworkInterface* pNetworkInterface, QString* lpszPreferred) {
  lmcTrace::write("Checking for active network interface...");

  //	get a list of all network interfaces available in the system
  QList<QNetworkInterface> allInterfaces = QNetworkInterface::allInterfaces();

  //	return the preferred interface if it is active
  for(int index = 0; index < allInterfaces.count(); index++) {
    // Skip to the next interface if it is not the preferred one
    // Checked only if searching for the preferred adapter
    if(lpszPreferred && lpszPreferred->compare(allInterfaces[index].name()) != 0)
      continue;

    if(isInterfaceUp(&allInterfaces[index])) {
      *pNetworkInterface = allInterfaces[index];
      lmcTrace::write("Active network interface found: " + pNetworkInterface->humanReadableName());
      return true;
    }
  }

  lmcTrace::write("Warning: No active network interface found");
  return false;
}

bool lmcNetwork::isInterfaceUp(QNetworkInterface* pNetworkInterface) {
  if(pNetworkInterface->flags().testFlag(QNetworkInterface::IsUp) && pNetworkInterface->flags().testFlag(QNetworkInterface::IsRunning) && !pNetworkInterface->flags().testFlag(QNetworkInterface::IsLoopBack)) {
    return true;
  }

  return false;
}

bool lmcNetwork::getNetworkAddressEntry(QNetworkAddressEntry* pAddressEntry) {
  //	get the first active network interface
  QNetworkInterface networkInterface;

  if(getNetworkInterface(&networkInterface)) {
    //lmcTrace::write("Querying IP address from network interface...");

    //	get a list of all associated ip addresses of the interface
    QList<QNetworkAddressEntry> addressEntries = networkInterface.addressEntries();
    //	return the first address which is an ipv4 address
    for(int index = 0; index < addressEntries.count(); index++) {
      if(addressEntries[index].ip().protocol() == QAbstractSocket::IPv4Protocol) {
        *pAddressEntry = addressEntries[index];
        this->networkInterface = networkInterface;
        this->interfaceName = networkInterface.name();
        //lmcTrace::write("IPv4 address found for network interface.");
        return true;
      }
    }
    // if ipv4 address is not present, check for ipv6 address
    for(int index = 0; index < addressEntries.count(); index++) {
      if(addressEntries[index].ip().protocol() == QAbstractSocket::IPv6Protocol) {
        *pAddressEntry = addressEntries[index];
        this->networkInterface = networkInterface;
        this->interfaceName = networkInterface.name();
        //lmcTrace::write("IPv6 address found for network interface.");
        return true;
      }
    }

    //lmcTrace::write("Warning: No IP address found for network interface.");
  }

  return false;
}

QJsonObject lmcNetwork::diagnostics() const {
  QJsonObject saved;
  // Explicit allowlist: never export credentials, personal settings or chat history.
  const auto field = [&](const char* key, const QVariant& fallback) {
    const auto value = pSettings->value(key, fallback);
    saved[QString::fromLatin1(key)] = QJsonObject{
        {"출처", pSettings->contains(key) ? "저장된 설정" : "기본값"},
        {"값", value.toString().left(512)}};
  };
  if(pSettings) {
    field(IDS_CONNECTION, IDS_CONNECTION_VAL);
    field(IDS_PROTOCOLMODE, IDS_PROTOCOLMODE_VAL);
    field(IDS_LEGACYCOMPAT, IDS_LEGACYCOMPAT_VAL);
    field(IDS_UDPPORT, IDS_UDPPORT_VAL);
    field(IDS_TCPPORT, IDS_TCPPORT_VAL);
    field(IDS_MULTICAST, IDS_MULTICAST_VAL);
    field(IDS_HISTORY, IDS_HISTORY_VAL);
  }
  return {{"설정파일", pSettings ? pSettings->fileName() : QString()},
      {"설정읽기상태", pSettings ? int(pSettings->status()) : -1},
      {"저장설정", saved}, {"실제프로토콜", pCrypto->isLegacyCompatibility() ? "Legacy v1.0" : "Strict v3.0"},
      {"실제TCP수신포트", pTcpNetwork->serverPort()},
      {"실제UDP", pUdpNetwork->diagnostics()},
      {"UDP포트점검",m_udpStatus.report(pUdpNetwork->listening()?pUdpNetwork->receivePort():0,m_running && m_adapterReady)},
      {"TCP포트점검",m_tcpStatus.report(pTcpNetwork->serverPort(),m_running && m_adapterReady)},
      {"현재IP", ipAddress}, {"현재서브넷", subnetMask},
      {"현재어댑터", networkInterface.humanReadableName()},
      {"검색신호수신횟수", double(m_discoveryCount)}, {"마지막검색신호_UTC", m_lastDiscoveryUtc},
      {"안내", "현재 실행에서 관측한 값입니다. 검색 신호 수신은 사용자 등록 성공을 의미하지 않습니다. 설정·히스토리 삭제 후 목록이 복구되었더라도 원인을 확정할 수 없습니다. 초기화 전후 보고서를 비교하십시오. 채팅 내용은 수집하지 않으며 설정을 자동 삭제하지 않습니다."}};
}
