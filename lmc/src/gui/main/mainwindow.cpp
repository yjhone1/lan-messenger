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


#include <QDesktopServices>
#include <QListWidget>
#include <QPushButton>
#include <QScrollBar>
#include <QVBoxLayout>
#include "app/rosterrecovery.h"
#include <QJsonObject>
#include <QSet>
#include <QTimer>
#include <QRandomGenerator>
#include <QUrl>
#include <QShortcut>
#include "mainwindow.h"
#include "security/adminviewsession.h"
#include "security/utilitydialog.h"
#include "security/terminationdiagnostics.h"
#include "gui/widgets/actionhelper.h"
#include "gui/chat/messagelog.h"
#include "messaging/history.h"
#include "capture/capturewindow.h"

lmcMainWindow::lmcMainWindow(QWidget* parent, Qt::WindowFlags flags)
    : QWidget(parent, flags) {
  ui.setupUi(this);

  connect(ui.tvUserList, &QTreeWidget::itemActivated,
          this, &lmcMainWindow::tvUserList_itemActivated);
  connect(ui.tvUserList, &lmcUserTreeWidget::itemContextMenu, this, &lmcMainWindow::tvUserList_itemContextMenu);
  connect(ui.tvUserList, &lmcUserTreeWidget::itemDragDropped, this, &lmcMainWindow::tvUserList_itemDragDropped);
  connect(ui.txtNote, &QLineEdit::returnPressed, this, &lmcMainWindow::txtNote_returnPressed);
  connect(ui.txtNote, &lmcLineEdit::lostFocus, this, &lmcMainWindow::txtNote_lostFocus);

  ui.txtNote->installEventFilter(this);
  ui.tvUserList->installEventFilter(this);

  windowLoaded = false;
}

lmcMainWindow::~lmcMainWindow(void) {
}

void lmcMainWindow::init(User* pLocalUser, QList<Group>* pGroupList, bool connected) {
  setWindowIcon(QIcon(IDR_APPICON));

  this->pLocalUser = pLocalUser;

  createMainMenu();
  connect(ui.tvUserList, &QTreeWidget::currentItemChanged, this, &lmcMainWindow::tvUserList_currentItemChanged);
  createToolBar();
  createStatusMenu();
  createAvatarMenu();

  createTrayMenu();
  createTrayIcon();
  bConnected=connected;

  createGroupMenu();
  createUserMenu();

  ui.lblDividerTop->setBackgroundRole(QPalette::Highlight);
  ui.lblDividerTop->setAutoFillBackground(true);

  ui.tvUserList->setIconSize(QSize(16, 16));
  ui.tvUserList->header()->setSectionsMovable(false);
  ui.tvUserList->header()->setStretchLastSection(false);
  ui.tvUserList->header()->setSectionResizeMode(0, QHeaderView::Stretch);
  btnStatus->setIconSize(QSize(20, 20));
  int index = Helper::statusIndexFromCode(pLocalUser->status);
  //	if status is not recognized, default to available
  index = qMax(index, 0);
  btnStatus->setIcon(QIcon(QPixmap(statusPic[index], "PNG")));
  statusGroup->actions()[index]->setChecked(true);
  QFont font = ui.lblUserName->font();
  int fontSize = ui.lblUserName->fontInfo().pixelSize();
  fontSize += (fontSize * 0.1);
  font.setPixelSize(fontSize);
  font.setBold(true);
  ui.lblUserName->setFont(font);
  ui.lblStatus->setText(statusGroup->checkedAction()->text());
  nAvatar = pLocalUser->avatar;
  ui.txtNote->setText(pLocalUser->note);

  pSoundPlayer = new lmcSoundPlayer();
  pSettings = new lmcSettings();
  restoreGeometry(pSettings->value(IDS_WINDOWMAIN).toByteArray());
  //	get saved settings
  settingsChanged(true);
  setUIText();

  rebuildContacts(*pGroupList,{},false);

  new QShortcut(QKeySequence(Qt::Key_Print), this, SLOT(captureAction_triggered()));
  new QShortcut(QKeySequence(Qt::Key_F11), this, SLOT(captureAction_triggered()));
}

void lmcMainWindow::start(void) {
  //	if no avatar is set, select a random avatar (useful when running for the first time)
  if(nAvatar >= AVT_COUNT || nAvatar < -1) {
    nAvatar = QRandomGenerator::global()->bounded(AVT_COUNT);
  }
  // This method should only be called from here, otherwise an MT_Notify message is sent
  // and the program will connect to the network before start() is called.
  setAvatar();
  pTrayIcon->setVisible(showSysTray);
  if(pSettings->value(IDS_AUTOSHOW, IDS_AUTOSHOW_VAL).toBool())
    show();
}

void lmcMainWindow::show(void) {
  windowLoaded = true;
  QWidget::show();
}

void lmcMainWindow::restore(void) {
  //	if window is minimized, restore it to previous state
  if(windowState().testFlag(Qt::WindowMinimized))
    setWindowState(windowState() & ~Qt::WindowMinimized);
  setWindowState(windowState() | Qt::WindowActive);
  raise(); // make main window the top most window of the application
  show();
  activateWindow(); // bring window to foreground
}

void lmcMainWindow::minimize(void) {
  // This function actually hides the window, basically the opposite of restore()
  hide();
  showMinimizeMessage();
}

void lmcMainWindow::stop(void) {
  stopping=true;
  //	These settings are saved only if the window was opened at least once by the user
  if(windowLoaded) {
    pSettings->setValue(IDS_WINDOWMAIN, saveGeometry());
    pSettings->setValue(IDS_MINIMIZEMSG, showMinimizeMsg, IDS_MINIMIZEMSG_VAL);
  }

  pSettings->beginWriteArray(IDS_GROUPEXPHDR);
  for(int index = 0; index < ui.tvUserList->topLevelItemCount(); index++) {
    pSettings->setArrayIndex(index);
    pSettings->setValue("GroupId",ui.tvUserList->topLevelItem(index)->data(0,IdRole));
    pSettings->setValue(IDS_GROUP, ui.tvUserList->topLevelItem(index)->isExpanded());
  }
  pSettings->endArray();

  pTrayIcon->hide();

  //	delete all temp files from cache
  QDir cacheDir(StdLocation::cacheDir());
  if(!cacheDir.exists())
    return;
  QDir::Filters filters = QDir::Files | QDir::Readable;
  QDir::SortFlags sort = QDir::Name;
  //  save all cached conversations to history, then delete the files
  QString filter = "msg_*.tmp";
  lmcMessageLog* pMessageLog = new lmcMessageLog();
  QStringList fileNames = cacheDir.entryList(QStringList() << filter, filters, sort);
  for(QString fileName : fileNames) {
    QString filePath = cacheDir.absoluteFilePath(fileName);
    pMessageLog->restoreMessageLog(filePath, false);
    QString szMessageLog = pMessageLog->prepareMessageLogForSave();
    History::save(pMessageLog->peerName, QDateTime::currentDateTime(), &szMessageLog);
    QFile::remove(filePath);
  }
  pMessageLog->deleteLater();

  //  delete all other temp files
  filter = "*.tmp";
  fileNames = cacheDir.entryList(QStringList() << filter, filters, sort);
  for(QString fileName : fileNames) {
    QString filePath = cacheDir.absoluteFilePath(fileName);
    QFile::remove(filePath);
  }
}

void lmcMainWindow::rebuildContacts(QList<Group> groups,QList<User> contacts,bool expand) {
  ui.tvUserList->setUpdatesEnabled(false);
  ui.tvUserList->clear();
  initGroups(&groups);
  for(auto& user:contacts) addUser(&user,true);
  if(expand) ui.tvUserList->expandAll();
  ui.tvUserList->setUpdatesEnabled(true);
}

QJsonObject lmcMainWindow::rosterDiagnostics(const QList<User>& contacts) const {
  QSet<QString> discovered,listed;
  for(const auto& user:contacts) discovered.insert(user.id);
  int visible=0, total=0, offline=0;
  for(int i=0;i<ui.tvUserList->topLevelItemCount();++i) {
    const auto* group=ui.tvUserList->topLevelItem(i);
    for(int j=0;j<group->childCount();++j) {
      const auto* child=group->child(j);
      if(child->isDisabled()) { ++offline; continue; }
      listed.insert(child->data(0,IdRole).toString());
      ++total;
      if(group->isExpanded() && !group->isHidden() && !child->isHidden()) ++visible;
    }
  }
  const bool mismatch=discovered!=listed || total!=listed.size();
  return {{"오프라인 보관 인원",offline},{"목록 불일치",mismatch},{"표시 대상 인원",int(discovered.size())},{"그룹 배치 인원",total},{"현재 펼친 목록 인원",visible},
          {"그룹에 없는 인원",int((discovered-listed).size())},
          {"목록 점검",mismatch ? "목록 복구 권장" : total==0 ? "표시 대상 없음 · 통신 상태 확인" : visible<total ? "접힌 그룹 확인" : "일치"}};
}

void lmcMainWindow::openRosterDialog(std::function<QList<User>()> getContacts,
                                     std::function<QJsonObject()> network) {
  if(auto* existing=findChild<QDialog*>("rosterDialog")) {
    if(auto* search=existing->findChild<QLineEdit*>()) search->clear();
    existing->showNormal();
    existing->raise();
    existing->activateWindow();
    return;
  }
  auto* dialog=new QDialog(this);
  dialog->setObjectName("rosterDialog");
  dialog->setAttribute(Qt::WA_DeleteOnClose);
  dialog->setWindowTitle(tr("목록 복구"));
  dialog->resize(520,520);
  auto* layout=new QVBoxLayout(dialog);
  auto* summary=new QLabel(dialog);
  summary->setWordWrap(true);
  layout->addWidget(summary);
  auto* search=new QLineEdit(dialog);
  search->setPlaceholderText(tr("이름 또는 IP 검색"));
  search->setClearButtonEnabled(true);
  layout->addWidget(search);
  auto* list=new QListWidget(dialog);
  layout->addWidget(list,1);
  auto* empty=new QLabel(dialog);
  empty->setObjectName("rosterEmpty");
  empty->setTextFormat(Qt::PlainText);
  empty->setWordWrap(true);
  empty->setTextInteractionFlags(Qt::TextSelectableByMouse);
  layout->addWidget(empty,1);
  auto* result=new QLabel(dialog);
  result->setObjectName("rosterResult");
  result->setWordWrap(true);
  result->hide();
  layout->addWidget(result);
  auto* repair=new QPushButton(tr("목록 복구 및 다시 검색"),dialog);
  repair->setAutoDefault(false);
  layout->addWidget(repair);
  const auto refresh=[this,summary,list,search,empty,getContacts,network,result,repair] {
    const auto contacts=getContacts();
    const auto stats=rosterDiagnostics(contacts);
    if(repair->isEnabled() && (result->property("discovered").toInt()!=contacts.size() ||
       result->property("placed").toInt()!=stats.value("그룹 배치 인원").toInt() ||
       result->property("mismatch").toBool()!=stats.value("목록 불일치").toBool())) result->hide();
    summary->setText(tr("발견 %1명 · 그룹 배치 %2명 · 펼친 목록 %3명 · 오프라인 %5명\n%4")
        .arg(contacts.size()).arg(stats.value("그룹 배치 인원").toInt())
        .arg(stats.value("현재 펼친 목록 인원").toInt()).arg(stats.value("목록 점검").toString()).arg(stats.value("오프라인 보관 인원").toInt()));
    const auto selected=list->currentItem()?list->currentItem()->data(Qt::UserRole).toString():QString();
    const int scroll=list->verticalScrollBar()->value();
    list->clear();
    for(const auto& user:contacts) {
      const auto text=user.name+"    "+user.address;
      if(!text.contains(search->text().trimmed(),Qt::CaseInsensitive)) continue;
      auto* row=new QListWidgetItem(text,list);
      row->setData(Qt::UserRole,user.id);
      if(user.id==selected) list->setCurrentItem(row);
    }
    for(int i=0;i<ui.tvUserList->topLevelItemCount();++i) {
      const auto* group=ui.tvUserList->topLevelItem(i);
      for(int j=0;j<group->childCount();++j) {
        const auto* item=group->child(j);
        if(!item->isDisabled()) continue;
        const auto text=item->text(0)+"    "+group->text(0)+tr(" · 오프라인");
        if(!text.contains(search->text().trimmed(),Qt::CaseInsensitive)) continue;
        auto* row=new QListWidgetItem(text,list);
        row->setFlags(Qt::NoItemFlags);
      }
    }
    list->verticalScrollBar()->setValue(scroll);
    list->setVisible(list->count()>0);
    empty->setVisible(contacts.isEmpty() || list->count()==0);
    if(contacts.isEmpty()) empty->setText(RosterRecovery::emptyDetails(network()));
    else if(!list->count()) empty->setText(tr("검색 조건에 맞는 사용자가 없습니다. 이름이나 IP 검색어를 지워 보세요."));
  };
  connect(list,&QListWidget::itemActivated,dialog,[this,getContacts](QListWidgetItem* row) {
    if(!row || !(row->flags() & Qt::ItemIsEnabled)) return;
    QString id=row->data(Qt::UserRole).toString();
    for(const auto& user:getContacts())
      if(user.id==id) { emit chatStarting(&id); return; }
  });
  connect(repair,&QPushButton::clicked,dialog,[this,dialog,repair,search,refresh,getContacts,result] {
    repair->setEnabled(false);
    result->setText(tr("목록을 복구하고 대화 상대를 다시 검색하고 있습니다."));
    result->show();
    search->clear();
    emit recoverContacts();
    refresh();
    QTimer::singleShot(getContacts().isEmpty()?6000:2000,dialog,[this,repair,refresh,getContacts,result] {
      refresh();
      const auto contacts=getContacts();
      const auto stats=rosterDiagnostics(contacts);
      result->setProperty("discovered",int(contacts.size()));
      result->setProperty("placed",stats.value("그룹 배치 인원").toInt());
      result->setProperty("mismatch",stats.value("목록 불일치").toBool());
      result->setText(contacts.isEmpty() ? tr("재검색 결과 · 현재 발견된 사용자가 없습니다.") :
          stats.value("목록 불일치").toBool() ? tr("복구 후에도 사용자 목록이 일치하지 않습니다.") :
          tr("복구 후 확인 · 발견 %1명과 그룹 배치가 일치합니다.").arg(contacts.size()));
      repair->setEnabled(true);
    });
  });
  connect(search,&QLineEdit::textChanged,dialog,refresh);
  auto* timer=new QTimer(dialog);
  connect(timer,&QTimer::timeout,dialog,refresh);
  timer->start(1000);
  refresh();
  dialog->show();
}

void lmcMainWindow::addUser(User* pUser,bool silent) {
  if(!pUser)
    return;

  if(auto* existing=getUserItem(&pUser->id)) {
    if(!existing->isDisabled()) { updateUser(pUser); return; }
    existing->setDisabled(false);
    existing->setData(0,CapsRole,pUser->caps);
    existing->setToolTip(0,QString());
    updateUser(pUser);
    setUserAvatar(&pUser->id,&pUser->avatarPath);
    if(!silent) sendAvatar(&pUser->id);
    return;
  }
  int index = qMax(0,Helper::statusIndexFromCode(pUser->status));

  lmcUserTreeWidgetUserItem* pItem = new lmcUserTreeWidgetUserItem();
  pItem->setData(0, IdRole, pUser->id);
  pItem->setData(0, TypeRole, "User");
  pItem->setData(0, StatusRole, index);
  pItem->setData(0, SubtextRole, pUser->note);
  pItem->setData(0, CapsRole, pUser->caps);
  pItem->setText(0, pUser->name);
  if(statusToolTip)
    pItem->setToolTip(0, lmcStrings::statusDesc()[index]);

  pItem->setIcon(0, QIcon(QPixmap(statusPic[index], "PNG")));

  lmcUserTreeWidgetGroupItem* pGroupItem = (lmcUserTreeWidgetGroupItem*)getGroupItem(&pUser->group);
  if(!pGroupItem) {
    QString id=GRP_DEFAULT_ID;
    pGroupItem=static_cast<lmcUserTreeWidgetGroupItem*>(getGroupItem(&id));
    if(!pGroupItem) {
      QList<Group> fallback{Group(id,GRP_DEFAULT)};
      initGroups(&fallback);
      pGroupItem=static_cast<lmcUserTreeWidgetGroupItem*>(getGroupItem(&id));
    }
  }
  pGroupItem->addChild(pItem);
  pGroupItem->sortChildren(0, Qt::AscendingOrder);

  // this should be called after item has been added to tree
  setUserAvatar(&pUser->id, &pUser->avatarPath);

  if(silent) return;
  if(isHidden() || !isActiveWindow()) {
    QString msg = tr("%1 is online.");
    showTrayMessage(TM_Status, msg.arg(pItem->text(0)));
    pSoundPlayer->play(SE_UserOnline);
  }

  sendAvatar(&pUser->id);
}

void lmcMainWindow::updateUser(User* pUser) {
  if(!pUser)
    return;

  QTreeWidgetItem* pItem = getUserItem(&pUser->id);
  if(pItem && !pItem->isDisabled()) {
    updateStatusImage(pItem, &pUser->status);
    int index = qMax(0,Helper::statusIndexFromCode(pUser->status));
    pItem->setData(0, StatusRole, index);
    pItem->setData(0, SubtextRole, pUser->note);
    pItem->setText(0, pUser->name);
    if(statusToolTip)
      pItem->setToolTip(0, lmcStrings::statusDesc()[index]);
    QTreeWidgetItem* pGroupItem = pItem->parent();
    pGroupItem->sortChildren(0, Qt::AscendingOrder);
  }
}

void lmcMainWindow::restoreOffline(QList<User> users) {
  for(auto& user:users) {
    if(getUserItem(&user.id)) continue;
    addUser(&user,true);
    removeUser(&user.id,true);
  }
}

void lmcMainWindow::removeUser(QString* id,bool silent) {
  auto* item=getUserItem(id);
  if(!item || item->isDisabled()) return;
  const auto name=item->text(0);
  if(ui.tvUserList->currentItem()==item) ui.tvUserList->setCurrentItem(nullptr);
  item->setData(0,StatusRole,ST_COUNT-1);
  item->setData(0,CapsRole,0);
  item->setData(0,SubtextRole,QString());
  item->setIcon(0,QIcon());
  // Keep the original display name and avatar when connectivity changes.
  item->setToolTip(0,tr("오프라인 · 다시 연결되면 온라인으로 전환됩니다."));
  item->setDisabled(true);
  if(!silent && pSoundPlayer && (isHidden() || !isActiveWindow())) {
    showTrayMessage(TM_Status,tr("%1 is offline.").arg(name));
    pSoundPlayer->play(SE_UserOffline);
  }
}

void lmcMainWindow::receiveMessage(MessageType type, QString* lpszUserId, XmlMessage* pMessage) {
  QString filePath;

  switch(type) {
  case MT_Avatar:
    filePath = pMessage->data(XN_FILEPATH);
    setUserAvatar(lpszUserId, &filePath);
    break;
  default:
    break;
  }
}

void lmcMainWindow::connectionStateChanged(bool connected) {
  if(connected)
    showTrayMessage(TM_Connection, tr("You are online."));
  else
    showTrayMessage(TM_Connection, tr("You are no longer connected."), lmcStrings::appName(), TMI_Warning);

  bConnected = connected;
  setTrayTooltip();
}

void lmcMainWindow::settingsChanged(bool init) {
  showSysTray = pSettings->value(IDS_SYSTRAY, IDS_SYSTRAY_VAL).toBool();
  showSysTrayMsg = pSettings->value(IDS_SYSTRAYMSG, IDS_SYSTRAYMSG_VAL).toBool();
  //	this setting should be loaded only at window init
  if(init)
    showMinimizeMsg = pSettings->value(IDS_MINIMIZEMSG, IDS_MINIMIZEMSG_VAL).toBool();
  //	this operation should not be done when window inits
  if(!init)
    pTrayIcon->setVisible(showSysTray);
  minimizeHide = pSettings->value(IDS_MINIMIZETRAY, IDS_MINIMIZETRAY_VAL).toBool();
  singleClickActivation = pSettings->value(IDS_SINGLECLICKTRAY, IDS_SINGLECLICKTRAY_VAL).toBool();
  allowSysTrayMinimize = pSettings->value(IDS_ALLOWSYSTRAYMIN, IDS_ALLOWSYSTRAYMIN_VAL).toBool();
  showAlert = pSettings->value(IDS_ALERT, IDS_ALERT_VAL).toBool();
  noBusyAlert = pSettings->value(IDS_NOBUSYALERT, IDS_NOBUSYALERT_VAL).toBool();
  noDNDAlert = pSettings->value(IDS_NODNDALERT, IDS_NODNDALERT_VAL).toBool();
  statusToolTip = pSettings->value(IDS_STATUSTOOLTIP, IDS_STATUSTOOLTIP_VAL).toBool();
  int viewType = pSettings->value(IDS_USERLISTVIEW, IDS_USERLISTVIEW_VAL).toInt();
  ui.tvUserList->setView((UserListView)viewType);
  for(int index = 0; index < ui.tvUserList->topLevelItemCount(); index++) {
    QTreeWidgetItem* item = ui.tvUserList->topLevelItem(index);
    for(int childIndex = 0; childIndex < item->childCount(); childIndex++) {
      QTreeWidgetItem* childItem = item->child(childIndex);
      //			QSize itemSize = ui.tvUserList->view() == ULV_Detailed ? QSize(0, 36) : QSize(0, 20);
      //			childItem->setSizeHint(0, itemSize);

      QString toolTip = statusToolTip ? lmcStrings::statusDesc()[childItem->data(0, StatusRole).toInt()] : QString();
      childItem->setToolTip(0, toolTip);
    }
  }
  pSoundPlayer->settingsChanged();
  ui.lblUserName->setText(pLocalUser->name); // in case display name has been changed
}

void lmcMainWindow::showTrayMessage(TrayMessageType type, QString szMessage, QString szTitle, TrayMessageIcon icon) {
  if(stopping || !pTrayIcon || !showSysTray || !showSysTrayMsg)
    return;

  bool showMsg = showSysTray;

  switch(type) {
  case TM_Status:
    if(!showAlert || (pLocalUser->status == "Busy" && noBusyAlert) || (pLocalUser->status == "NoDisturb" && noDNDAlert))
      return;
    break;
  default:
    break;
  }

  if(szTitle.isNull())
    szTitle = lmcStrings::appName();

  QSystemTrayIcon::MessageIcon trayIcon = QSystemTrayIcon::Information;
  switch(icon) {
  case TMI_Info:
    trayIcon = QSystemTrayIcon::Information;
    break;
  case TMI_Warning:
    trayIcon = QSystemTrayIcon::Warning;
    break;
  case TMI_Error:
    trayIcon = QSystemTrayIcon::Critical;
    break;
  default:
    break;
  }

  if(showMsg) {
    lastTrayMessageType = type;
    pTrayIcon->showMessage(szTitle, szMessage, trayIcon);
  }
}

QList<QTreeWidgetItem*> lmcMainWindow::getContactsList(void) {
  QList<QTreeWidgetItem*> contactsList;
  for(int index=0;index<ui.tvUserList->topLevelItemCount();++index) {
    auto* original=ui.tvUserList->topLevelItem(index);
    auto* group=original->clone();
    for(int i=group->childCount()-1;i>=0;--i)
      if(original->child(i)->isDisabled()) delete group->takeChild(i);
    contactsList.append(group);
  }

  return contactsList;
}

bool lmcMainWindow::eventFilter(QObject* pObject, QEvent* pEvent) {
  Q_UNUSED(pObject);
  if(pEvent->type() == QEvent::KeyPress) {
    QKeyEvent* pKeyEvent = static_cast<QKeyEvent*>(pEvent);
    if(pKeyEvent->key() == Qt::Key_Escape) {
      close();
      return true;
    }
  }

  return false;
}

void lmcMainWindow::closeEvent(QCloseEvent* pEvent) {
  //	close main window to system tray
  pEvent->ignore();
  minimize();
}

void lmcMainWindow::changeEvent(QEvent* pEvent) {
  switch(pEvent->type()) {
  case QEvent::WindowStateChange:
    if(minimizeHide) {
      QWindowStateChangeEvent* e = (QWindowStateChangeEvent*)pEvent;
      if(isMinimized() && e->oldState() != Qt::WindowMinimized) {
        QTimer::singleShot(0, this, &QWidget::hide);
        pEvent->ignore();
        showMinimizeMessage();
      }
    }
    break;
  case QEvent::LanguageChange:
    setUIText();
    break;
  default:
    break;
  }

  QWidget::changeEvent(pEvent);
}

void lmcMainWindow::sendMessage(MessageType type, QString* lpszUserId, XmlMessage* pMessage) {
  emit messageSent(type, lpszUserId, pMessage);
}

void lmcMainWindow::trayShowAction_triggered(void) {
  restore();
}

void lmcMainWindow::trayHistoryAction_triggered(void) {
  emit showHistory();
}

void lmcMainWindow::trayFileAction_triggered(void) {
  emit showTransfers();
}

void lmcMainWindow::traySettingsAction_triggered(void) {
  emit showSettings();
}

void lmcMainWindow::trayAboutAction_triggered(void) {
  emit showAbout();
}

void lmcMainWindow::trayExitAction_triggered(void) {
  emit appExiting();
}

void lmcMainWindow::statusAction_triggered(QAction* action) {
  QString status = action->data().toString();
  int index = Helper::statusIndexFromCode(status);
  if(index != -1) {
    btnStatus->setIcon(QIcon(QPixmap(statusPic[index], "PNG")));
    ui.lblStatus->setText(statusGroup->checkedAction()->text());
    pLocalUser->status = statusCode[index];
    pSettings->setValue(IDS_STATUS, pLocalUser->status);

    sendMessage(MT_Status, NULL, &status);
  }
}

void lmcMainWindow::avatarAction_triggered(void) {
  setAvatar();
}

void lmcMainWindow::avatarBrowseAction_triggered(void) {
  QString dir = pSettings->value(IDS_OPENPATH, IDS_OPENPATH_VAL).toString();
  QString fileName = QFileDialog::getOpenFileName(this, tr("Select avatar picture"), dir,
                                                  "Images (*.bmp *.gif *.jpg *.jpeg *.png *.tif *.tiff)");
  if(!fileName.isEmpty()) {
    pSettings->setValue(IDS_OPENPATH, QFileInfo(fileName).dir().absolutePath());
    setAvatar(fileName);
  }
}

void lmcMainWindow::chatRoomAction_triggered(void) {
  // Generate a thread id which is a combination of the local user id and a guid
  // This ensures that no other user will generate an identical thread id
  QString threadId = Helper::getUuid();
  threadId.prepend(pLocalUser->id);
  emit chatRoomStarting(&threadId);
}

void lmcMainWindow::publicChatAction_triggered(void) {
  emit showPublicChat();
}

void lmcMainWindow::refreshAction_triggered(void) {
  QString szUserId;
  QString szMessage;

  sendMessage(MT_Refresh, &szUserId, &szMessage);
}

void lmcMainWindow::helpAction_triggered(void) {
  QRect rect = geometry();
  emit showHelp(&rect);
}

void lmcMainWindow::homePageAction_triggered(void) {
  QDesktopServices::openUrl(QUrl(IDA_DOMAIN));
}

void lmcMainWindow::updateAction_triggered(void) {
  QRect rect = geometry();
  emit showUpdate(&rect);
}

void lmcMainWindow::trayIcon_activated(QSystemTrayIcon::ActivationReason reason) {
  switch(reason) {
  case QSystemTrayIcon::Trigger:
    if(singleClickActivation)
      processTrayIconTrigger();
    break;
  case QSystemTrayIcon::DoubleClick:
    if(!singleClickActivation)
      processTrayIconTrigger();
    break;
  default:
    break;
  }
}

void lmcMainWindow::trayMessage_clicked(void) {
  switch(lastTrayMessageType) {
  case TM_Status:
    trayShowAction_triggered();
    break;
  case TM_Transfer:
    emit showTransfers();
    break;
  default:
    break;
  }
}

void lmcMainWindow::tvUserList_itemActivated(QTreeWidgetItem* pItem, int column) {
  Q_UNUSED(column);
  if(!pItem || pItem->isDisabled()) return;
  if(pItem->data(0, TypeRole).toString().compare("User") == 0) {
    QString szUserId = pItem->data(0, IdRole).toString();
    emit chatStarting(&szUserId);
  }
}

void lmcMainWindow::tvUserList_itemContextMenu(QTreeWidgetItem* pItem, QPoint& pos) {
  if(!pItem || pItem->isDisabled())
    return;

  if(pItem->data(0, TypeRole).toString().compare("Group") == 0) {
    for(int index = 0; index < pGroupMenu->actions().count(); index++)
      pGroupMenu->actions()[index]->setData(pItem->data(0, IdRole));

    bool defGroup = (pItem->data(0, IdRole).toString().compare(GRP_DEFAULT_ID) == 0);
    groupDeleteAction->setEnabled(!defGroup);
    const int row=ui.tvUserList->indexOfTopLevelItem(pItem);
    groupMoveUp->setEnabled(row>0);
    groupMoveDown->setEnabled(row+1<ui.tvUserList->topLevelItemCount());
    pGroupMenu->exec(pos);
  } else if(pItem->data(0, TypeRole).toString().compare("User") == 0) {
    for(int index = 0; index < pUserMenu->actions().count(); index++)
      pUserMenu->actions()[index]->setData(pItem->data(0, IdRole));

    bool fileCap = ((pItem->data(0, CapsRole).toUInt() & UC_File) == UC_File);
    pUserMenu->actions()[1]->setEnabled(fileCap);
    bool folderCap = ((pItem->data(0, CapsRole).toUInt() & UC_Folder) == UC_Folder);
    pUserMenu->actions()[2]->setEnabled(folderCap);
    userRemoteAction->setVisible(AdminViewSession::isDesignatedPc());
    pMoveUserMenu->clear();
    const auto id=pItem->data(0,IdRole).toString();
    for(int i=0;i<ui.tvUserList->topLevelItemCount();++i) {
      auto* group=ui.tvUserList->topLevelItem(i);
      auto* action=pMoveUserMenu->addAction(group->text(0).replace("&","&&"));
      action->setEnabled(group!=pItem->parent());
      const auto destination=group->data(0,IdRole).toString();
      connect(action,&QAction::triggered,this,[this,id,destination] {
        QString userId=id,groupId=destination;
        auto* target=getGroupItem(&groupId);
        if(target) ui.tvUserList->moveRosterItem(getUserItem(&userId),target);
      });
    }
    pUserMenu->exec(pos);
  }
}

void lmcMainWindow::tvUserList_itemDragDropped(QTreeWidgetItem* pItem) {
  if(dynamic_cast<lmcUserTreeWidgetUserItem*>(pItem)) {
    QString szUserId = pItem->data(0, IdRole).toString();
    if(!pItem->parent()) { emit recoverContacts(); return; }
    pItem->parent()->setExpanded(true);
    QString szMessage = pItem->parent()->data(0, IdRole).toString();
    sendMessage(MT_Group, &szUserId, &szMessage);
    QTreeWidgetItem* pGroupItem = pItem->parent();
    pGroupItem->sortChildren(0, Qt::AscendingOrder);
  } else if(dynamic_cast<lmcUserTreeWidgetGroupItem*>(pItem)) {
    int index = ui.tvUserList->indexOfTopLevelItem(pItem);
    QString groupId = pItem->data(0, IdRole).toString();
    if(index>=0) emit groupUpdated(GO_Move, groupId, index);
  }
}

void lmcMainWindow::tvUserList_currentItemChanged(QTreeWidgetItem* pCurrent, QTreeWidgetItem* pPrevious) {
  Q_UNUSED(pPrevious);
  bool bEnabled = (pCurrent && pCurrent->data(0, TypeRole).toString().compare("User") == 0);
  toolChatAction->setEnabled(bEnabled);
  toolFileAction->setEnabled(bEnabled);
}

void lmcMainWindow::groupAddAction_triggered(void) {
  QString groupName = QInputDialog::getText(this, tr("Add New Group"), tr("Enter a name for the group"));

  if(groupName.trimmed().isEmpty())
    return;

  if(getGroupItemByName(&groupName)) {
    QString msg = tr("A group named '%1' already exists. Please enter a different name.");
    QMessageBox::warning(this, lmcStrings::appName(), msg.arg(groupName));
    return;
  }

  //generate a group id that is not assigned to any existing group
  QString groupId;
  do {
    groupId = Helper::getUuid();
  } while(getGroupItem(&groupId));

  emit groupUpdated(GO_New, groupId, groupName);
  lmcUserTreeWidgetGroupItem* pItem = new lmcUserTreeWidgetGroupItem();
  pItem->setData(0, IdRole, groupId);
  pItem->setData(0, TypeRole, "Group");
  pItem->setText(0, groupName);
  pItem->setSizeHint(0, QSize(0, 20));
  ui.tvUserList->addTopLevelItem(pItem);
  ui.tvUserList->scrollToItem(pItem);
  //	set the item as expanded after adding it to the treeview, else wont work
  pItem->setExpanded(true);
}

void lmcMainWindow::groupRenameAction_triggered(void) {
  QTreeWidgetItem* pGroupItem = ui.tvUserList->currentItem();
  QString groupId = pGroupItem->data(0, IdRole).toString();
  QString oldName = pGroupItem->data(0, Qt::DisplayRole).toString();
  QString newName = QInputDialog::getText(this, tr("Rename Group"),
                                          tr("Enter a new name for the group"), QLineEdit::Normal, oldName);

  if(newName.trimmed().isEmpty() || newName.compare(oldName) == 0)
    return;

  if(getGroupItemByName(&newName)) {
    QString msg = tr("A group named '%1' already exists. Please enter a different name.");
    QMessageBox::warning(this, lmcStrings::appName(), msg.arg(newName));
    return;
  }

  emit groupUpdated(GO_Rename, groupId, newName);
  pGroupItem->setText(0, newName);
}

void lmcMainWindow::groupDeleteAction_triggered(void) {
  QTreeWidgetItem* pGroupItem = ui.tvUserList->currentItem();
  QString groupId = pGroupItem->data(0, IdRole).toString();
  QString defGroupId = GRP_DEFAULT_ID;
  QTreeWidgetItem* pDefGroupItem = getGroupItem(&defGroupId);
  if(!pDefGroupItem || pGroupItem==pDefGroupItem) return;
  while(pGroupItem->childCount()) {
    QTreeWidgetItem* pUserItem = pGroupItem->child(0);
    pGroupItem->removeChild(pUserItem);
    pDefGroupItem->addChild(pUserItem);
    QString szUserId = pUserItem->data(0, IdRole).toString();
    QString szMessage = pUserItem->parent()->data(0, IdRole).toString();
    sendMessage(MT_Group, &szUserId, &szMessage);
  }
  pDefGroupItem->sortChildren(0, Qt::AscendingOrder);
  pDefGroupItem->setExpanded(true);

  emit groupUpdated(GO_Delete, groupId, QVariant());
  ui.tvUserList->takeTopLevelItem(ui.tvUserList->indexOfTopLevelItem(pGroupItem));
}

void lmcMainWindow::userConversationAction_triggered(void) {
  if(!ui.tvUserList->currentItem() || ui.tvUserList->currentItem()->isDisabled() || !ui.tvUserList->currentItem()->parent()) return;
  QString userId = ui.tvUserList->currentItem()->data(0, IdRole).toString();
  emit chatStarting(&userId);
}

void lmcMainWindow::userBroadcastAction_triggered(void) {
  emit showBroadcast();
}

void lmcMainWindow::userFileAction_triggered(void) {
  if(!ui.tvUserList->currentItem() || ui.tvUserList->currentItem()->isDisabled() || !ui.tvUserList->currentItem()->parent()) return;
  QString userId = ui.tvUserList->currentItem()->data(0, IdRole).toString();
  QString dir = pSettings->value(IDS_OPENPATH, IDS_OPENPATH_VAL).toString();
  QFileDialog::Options options;
  if(!qEnvironmentVariableIsEmpty("LMC_NON_NATIVE_DIALOGS")) options |= QFileDialog::DontUseNativeDialog;
  const QStringList fileNames = QFileDialog::getOpenFileNames(this, tr("전송할 파일 선택"), dir, QString(), nullptr, options);
  if(!fileNames.isEmpty()) {
    pSettings->setValue(IDS_OPENPATH, QFileInfo(fileNames.first()).dir().absolutePath());
    for(QString fileName : fileNames)
      sendMessage(MT_File, &userId, &fileName);
  }
}

void lmcMainWindow::userFolderAction_triggered(void) {
  if(!ui.tvUserList->currentItem() || ui.tvUserList->currentItem()->isDisabled() || !ui.tvUserList->currentItem()->parent()) return;
  QString userId = ui.tvUserList->currentItem()->data(0, IdRole).toString();
  QString dir = pSettings->value(IDS_OPENPATH, IDS_OPENPATH_VAL).toString();
  QString path = QFileDialog::getExistingDirectory(this, QString(), dir, QFileDialog::ShowDirsOnly);
  if(!path.isEmpty()) {
    pSettings->setValue(IDS_OPENPATH, QFileInfo(path).absolutePath());
    sendMessage(MT_Folder, &userId, &path);
  }
}

void lmcMainWindow::userRemoteAction_triggered(void) {
  if(!ui.tvUserList->currentItem() || ui.tvUserList->currentItem()->isDisabled() || !ui.tvUserList->currentItem()->parent()) return;
  QString userId = ui.tvUserList->currentItem()->data(0, IdRole).toString();
  emit remoteStarting(&userId);
}

void lmcMainWindow::userInfoAction_triggered(void) {
  if(!ui.tvUserList->currentItem() || ui.tvUserList->currentItem()->isDisabled() || !ui.tvUserList->currentItem()->parent()) return;
  QString userId = ui.tvUserList->currentItem()->data(0, IdRole).toString();
  QString message;
  sendMessage(MT_Query, &userId, &message);
}

void lmcMainWindow::txtNote_returnPressed(void) {
  //	Shift the focus from txtNote to another control
  ui.tvUserList->setFocus();
}

void lmcMainWindow::txtNote_lostFocus(void) {
  QString note = ui.txtNote->text();
  pSettings->setValue(IDS_NOTE, note, IDS_NOTE_VAL);
  pLocalUser->note = note;
  sendMessage(MT_Note, NULL, &note);
}

void lmcMainWindow::createMainMenu(void) {
  pMainMenu = new QMenuBar(this);
  pFileMenu = pMainMenu->addMenu("&Messenger");
  chatRoomAction = ActionHelper::createAction(pFileMenu, "&New Chat Room", this,
                                              &lmcMainWindow::chatRoomAction_triggered, QIcon(),
                                              QKeySequence::New);
  publicChatAction = ActionHelper::createAction(pFileMenu, "&Public Chat", this,
                                                &lmcMainWindow::publicChatAction_triggered,
                                                QIcon(QPixmap(IDR_CHATROOM, "PNG")));
  pFileMenu->addSeparator();
  refreshAction = ActionHelper::createAction(pFileMenu, "&Refresh contacts list", this,
                                             &lmcMainWindow::refreshAction_triggered,
                                             QIcon(QPixmap(IDR_REFRESH, "PNG")), QKeySequence::Refresh);
  pFileMenu->addSeparator();
  exitAction = ActionHelper::createAction(pFileMenu, "E&xit", this, &lmcMainWindow::trayExitAction_triggered,
                                          QIcon(QPixmap(IDR_CLOSE, "PNG")));
  pToolsMenu = pMainMenu->addMenu("&Tools");
  auto* managementAction = pToolsMenu->addAction(tr("관리자 PC 관리…"),this,[this]{emit showManagement();});
  managementAction->setObjectName("pcManagementAction");
  managementAction->setVisible(AdminViewSession::isDesignatedPc());
  auto* managementPolicy = new QTimer(this);
  connect(managementPolicy, &QTimer::timeout, this, [managementAction] { managementAction->setVisible(AdminViewSession::isDesignatedPc()); });
  managementPolicy->start(1000);
  QMenu* utilities = pToolsMenu->addMenu(tr("&Utilities (This PC)"));
  utilities->setObjectName("localUtilitiesMenu");
  utilities->menuAction()->setVisible(AdminViewSession::isDesignatedPc());
  connect(managementPolicy, &QTimer::timeout, utilities, [utilities] {
    utilities->menuAction()->setVisible(AdminViewSession::isDesignatedPc());
  });
  auto* passwordAction=utilities->addAction(tr("Administrator Password..."),this,[this]{configureLocalAdminPassword(this);});
  passwordAction->setObjectName("localAdminPasswordAction");passwordAction->setVisible(AdminViewSession::isDesignatedPc());
  connect(managementPolicy,&QTimer::timeout,this,[passwordAction]{passwordAction->setVisible(AdminViewSession::isDesignatedPc());});
  captureAction = ActionHelper::createAction(pToolsMenu, "Screen &Capture (OpenSourceCapture)...", this,
                                             &lmcMainWindow::captureAction_triggered,
                                             QIcon(QPixmap(IDR_TOOLS, "PNG")),
                                             QKeySequence(Qt::Key_Print));

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
  historyAction = ActionHelper::createAction(pToolsMenu, "&History", this,
                                             &lmcMainWindow::trayHistoryAction_triggered,
                                             QIcon(QPixmap(IDR_HISTORY, "PNG")),
                                             QKeySequence(QKeyCombination(Qt::ControlModifier, Qt::Key_H)));
  transferAction = ActionHelper::createAction(pToolsMenu, "File &Transfers", this,
                                              &lmcMainWindow::trayFileAction_triggered,
                                              QIcon(QPixmap(IDR_TRANSFER, "PNG")),
                                              QKeySequence(QKeyCombination(Qt::ControlModifier, Qt::Key_J)));
#else
  historyAction = ActionHelper::createAction(pToolsMenu, "&History", this,
                                             &lmcMainWindow::trayHistoryAction_triggered,
                                             QIcon(QPixmap(IDR_HISTORY, "PNG")),
                                             QKeySequence(static_cast<int>(Qt::CTRL) | static_cast<int>(Qt::Key_H)));
  transferAction = ActionHelper::createAction(pToolsMenu, "File &Transfers", this,
                                              &lmcMainWindow::trayFileAction_triggered,
                                              QIcon(QPixmap(IDR_TRANSFER, "PNG")),
                                              QKeySequence(static_cast<int>(Qt::CTRL) | static_cast<int>(Qt::Key_J)));
#endif
  pToolsMenu->addSeparator();
  pToolsMenu->addAction(tr("목록 복구"),this,&lmcMainWindow::showAllContacts);
  pToolsMenu->addSeparator();
  settingsAction = ActionHelper::createAction(pToolsMenu, "&Preferences", this,
                                              &lmcMainWindow::traySettingsAction_triggered,
                                              QIcon(QPixmap(IDR_TOOLS, "PNG")), QKeySequence::Preferences);
  pHelpMenu = pMainMenu->addMenu("&Help");
  helpAction = ActionHelper::createAction(pHelpMenu, "&Help", this, &lmcMainWindow::helpAction_triggered,
                                          QIcon(QPixmap(IDR_QUESTION, "PNG")), QKeySequence::HelpContents);
  pHelpMenu->addSeparator();
  QString text = "%1 &online";
  onlineAction = ActionHelper::createAction(pHelpMenu, text.arg(lmcStrings::appName()), this,
                                            &lmcMainWindow::homePageAction_triggered,
                                            QIcon(QPixmap(IDR_WEB, "PNG")));
  updateAction = ActionHelper::createAction(pHelpMenu, "Check for &Updates", this,
                                            &lmcMainWindow::updateAction_triggered);
  aboutAction = ActionHelper::createAction(pHelpMenu, "&About", this, &lmcMainWindow::trayAboutAction_triggered,
                                           QIcon(QPixmap(IDR_INFO, "PNG")));

  layout()->setMenuBar(pMainMenu);
}

void lmcMainWindow::createTrayMenu(void) {
  pTrayMenu = new QMenu(this);

  QString text = "&Show %1";
  trayShowAction = ActionHelper::createAction(pTrayMenu, text.arg(lmcStrings::appName()), this,
                                              &lmcMainWindow::trayShowAction_triggered,
                                              QIcon(QPixmap(IDR_MESSENGER, "PNG")));
  pTrayMenu->addSeparator();
  trayStatusAction = pTrayMenu->addMenu(pStatusMenu);
  trayStatusAction->setText("&Change Status");
  pTrayMenu->addSeparator();
  trayCaptureAction = ActionHelper::createAction(pTrayMenu, "Screen &Capture (OpenSourceCapture)...", this,
                                                 &lmcMainWindow::captureAction_triggered,
                                                 QIcon(QPixmap(IDR_TOOLS, "PNG")));
  pTrayMenu->addSeparator();
  trayHistoryAction = ActionHelper::createAction(pTrayMenu, "&History", this,
                                                 &lmcMainWindow::trayHistoryAction_triggered,
                                                 QIcon(QPixmap(IDR_HISTORY, "PNG")));
  trayTransferAction = ActionHelper::createAction(pTrayMenu, "File &Transfers", this,
                                                  &lmcMainWindow::trayFileAction_triggered,
                                                  QIcon(QPixmap(IDR_TRANSFER, "PNG")));
  pTrayMenu->addSeparator();
  traySettingsAction = ActionHelper::createAction(pTrayMenu, "&Preferences", this,
                                                  &lmcMainWindow::traySettingsAction_triggered,
                                                  QIcon(QPixmap(IDR_TOOLS, "PNG")));
  trayAboutAction = ActionHelper::createAction(pTrayMenu, "&About", this,
                                               &lmcMainWindow::trayAboutAction_triggered,
                                               QIcon(QPixmap(IDR_INFO, "PNG")));
  pTrayMenu->addSeparator();
  trayExitAction = ActionHelper::createAction(pTrayMenu, "E&xit", this, &lmcMainWindow::trayExitAction_triggered,
                                              QIcon(QPixmap(IDR_CLOSE, "PNG")));

  pTrayMenu->setDefaultAction(trayShowAction);
}

void lmcMainWindow::createTrayIcon(void) {
  pTrayIcon = new QSystemTrayIcon(this);
  pTrayIcon->setIcon(QIcon(IDR_APPICON));
  pTrayIcon->setContextMenu(pTrayMenu);

  connect(pTrayIcon, &QSystemTrayIcon::activated,
          this, &lmcMainWindow::trayIcon_activated);
  connect(pTrayIcon, &QSystemTrayIcon::messageClicked, this, &lmcMainWindow::trayMessage_clicked);
}

void lmcMainWindow::createStatusMenu(void) {
  pStatusMenu = new QMenu(this);
  statusGroup = new QActionGroup(this);
  connect(statusGroup, &QActionGroup::triggered, this, &lmcMainWindow::statusAction_triggered);

  for(int index = 0; index < ST_COUNT; index++) {
    QAction* pAction = new QAction(QIcon(QPixmap(statusPic[index], "PNG")), lmcStrings::statusDesc()[index], this);
    pAction->setData(statusCode[index]);
    pAction->setCheckable(true);
    statusGroup->addAction(pAction);
    pStatusMenu->addAction(pAction);
  }

  btnStatus->setMenu(pStatusMenu);
}

void lmcMainWindow::createAvatarMenu(void) {
  pAvatarMenu = new QMenu(this);

  lmcImagePickerAction* pAction = new lmcImagePickerAction(this, avtPic, AVT_COUNT, 48, 4, &nAvatar);
  connect(pAction, &QAction::triggered, this, &lmcMainWindow::avatarAction_triggered);
  pAvatarMenu->addAction(pAction);
  pAvatarMenu->addSeparator();
  avatarBrowseAction = ActionHelper::createAction(pAvatarMenu, "&Select picture...", this,
                                                  &lmcMainWindow::avatarBrowseAction_triggered);

  ui.btnAvatar->setMenu(pAvatarMenu);
}

void lmcMainWindow::createGroupMenu(void) {
  pGroupMenu = new QMenu(this);

  groupAddAction = ActionHelper::createAction(pGroupMenu, "Add &New Group", this,
                                              &lmcMainWindow::groupAddAction_triggered);
  pGroupMenu->addSeparator();
  groupRenameAction = ActionHelper::createAction(pGroupMenu, "&Rename This Group", this,
                                                 &lmcMainWindow::groupRenameAction_triggered);
  groupDeleteAction = ActionHelper::createAction(pGroupMenu, "&Delete This Group", this,
                                                 &lmcMainWindow::groupDeleteAction_triggered);
  pGroupMenu->addSeparator();
  groupMoveUp=pGroupMenu->addAction(tr("그룹 위로 이동"));
  groupMoveDown=pGroupMenu->addAction(tr("그룹 아래로 이동"));
  for(auto* action:{groupMoveUp,groupMoveDown}) {
    connect(action,&QAction::triggered,this,[this,action] {
      QString id=action->data().toString();
      auto* group=getGroupItem(&id);
      if(!group) return;
      const int row=ui.tvUserList->indexOfTopLevelItem(group);
      auto* target=ui.tvUserList->topLevelItem(row+(action==groupMoveUp?-1:1));
      if(target) ui.tvUserList->moveRosterItem(group,target);
    });
  }
}

void lmcMainWindow::createUserMenu(void) {
  pUserMenu = new QMenu(this);

  userChatAction = ActionHelper::createAction(pUserMenu, "&Conversation", this,
                                              &lmcMainWindow::userConversationAction_triggered);
  userFileAction = ActionHelper::createAction(pUserMenu, "Send &File", this,
                                              &lmcMainWindow::userFileAction_triggered);
  userFolderAction = ActionHelper::createAction(pUserMenu, "Send a Fol&der", this,
                                                &lmcMainWindow::userFolderAction_triggered);
  userRemoteAction = ActionHelper::createAction(pUserMenu, "Remote &Desktop...", this,
                                                &lmcMainWindow::userRemoteAction_triggered);
  pUserMenu->addSeparator();
  userBroadcastAction = ActionHelper::createAction(pUserMenu, "Send &Broadcast Message", this,
                                                   &lmcMainWindow::userBroadcastAction_triggered);
  pUserMenu->addSeparator();
  userInfoAction = ActionHelper::createAction(pUserMenu, "Get &Information", this,
                                              &lmcMainWindow::userInfoAction_triggered);
  pMoveUserMenu=pUserMenu->addMenu(tr("그룹으로 이동"));
}

void lmcMainWindow::createToolBar(void) {
  QToolBar* pStatusBar = new QToolBar(ui.frame);
  pStatusBar->setStyleSheet("QToolBar { border: 0px; padding: 0px; }");
  ui.statusLayout->insertWidget(0, pStatusBar);
  QAction* pStatusAction = pStatusBar->addAction("");
  btnStatus = (QToolButton*)pStatusBar->widgetForAction(pStatusAction);
  btnStatus->setPopupMode(QToolButton::MenuButtonPopup);

  QToolBar* pToolBar = new QToolBar(ui.wgtToolBar);
  pToolBar->setIconSize(QSize(40, 20));
  ui.toolBarLayout->addWidget(pToolBar);

  pToolBar->setToolButtonStyle(Qt::ToolButtonIconOnly);
  toolChatAction = ActionHelper::createAction(pToolBar, "&Conversation", this,
                                              &lmcMainWindow::userConversationAction_triggered,
                                              QIcon(QPixmap(IDR_CHAT, "PNG")));
  toolChatAction->setEnabled(false);
  toolFileAction = ActionHelper::createAction(pToolBar, "Send &File", this,
                                              &lmcMainWindow::userFileAction_triggered,
                                              QIcon(QPixmap(IDR_FILE, "PNG")));
  toolFileAction->setEnabled(false);
  pToolBar->addSeparator();
  toolBroadcastAction = ActionHelper::createAction(pToolBar, "Send &Broadcast Message", this,
                                                   &lmcMainWindow::userBroadcastAction_triggered,
                                                   QIcon(QPixmap(IDR_BROADCASTMSG, "PNG")));
  pToolBar->addSeparator();
  toolChatRoomAction = ActionHelper::createAction(pToolBar, "&New Chat Room", this,
                                                  &lmcMainWindow::chatRoomAction_triggered,
                                                  QIcon(QPixmap(IDR_NEWCHATROOM, "PNG")));
  toolPublicChatAction = ActionHelper::createAction(pToolBar, "&Public Chat", this,
                                                    &lmcMainWindow::publicChatAction_triggered,
                                                    QIcon(QPixmap(IDR_CHATROOM, "PNG")));
  pToolBar->addSeparator();
  toolCaptureAction = ActionHelper::createAction(pToolBar, "Screen &Capture (OpenSourceCapture)", this,
                                                 &lmcMainWindow::captureAction_triggered,
                                                 QIcon(QPixmap(IDR_TOOLS, "PNG")));

  QToolButton* pButton = (QToolButton*)pToolBar->widgetForAction(toolChatAction);
  pButton->setAutoRaise(false);
  pButton = (QToolButton*)pToolBar->widgetForAction(toolFileAction);
  pButton->setAutoRaise(false);
  pButton = (QToolButton*)pToolBar->widgetForAction(toolBroadcastAction);
  pButton->setAutoRaise(false);
  pButton = (QToolButton*)pToolBar->widgetForAction(toolChatRoomAction);
  pButton->setAutoRaise(false);
  pButton = (QToolButton*)pToolBar->widgetForAction(toolPublicChatAction);
  pButton->setAutoRaise(false);
  pButton = (QToolButton*)pToolBar->widgetForAction(toolCaptureAction);
  pButton->setAutoRaise(false);
}

void lmcMainWindow::setUIText(void) {
  ui.retranslateUi(this);
  if(auto* utilities = findChild<QMenu*>("localUtilitiesMenu")) utilities->setTitle(tr("&Utilities (This PC)"));
  if(auto* action = findChild<QAction*>("localAgentSettingsAction")) action->setText(tr("AI Agent Settings..."));
  if(auto* action = findChild<QAction*>("localAdminPasswordAction")) action->setText(tr("Administrator Password..."));

  setWindowTitle(lmcStrings::appName());

  pFileMenu->setTitle(tr("&Messenger"));
  chatRoomAction->setText(tr("&New Chat Room"));
  publicChatAction->setText(tr("&Public Chat"));
  refreshAction->setText(tr("&Refresh Contacts List"));
  exitAction->setText(tr("E&xit"));
  pToolsMenu->setTitle(tr("&Tools"));
  historyAction->setText(tr("&History"));
  transferAction->setText(tr("File &Transfers"));
  settingsAction->setText(tr("&Preferences"));
  pHelpMenu->setTitle(tr("&Help"));
  helpAction->setText(tr("&Help"));
  QString text = tr("%1 &online");
  onlineAction->setText(text.arg(lmcStrings::appName()));
  updateAction->setText(tr("Check for &Updates..."));
  aboutAction->setText(tr("&About"));
  text = tr("&Show %1");
  trayShowAction->setText(text.arg(lmcStrings::appName()));
  trayStatusAction->setText(tr("&Change Status"));
  trayHistoryAction->setText(tr("&History"));
  trayTransferAction->setText(tr("File &Transfers"));
  traySettingsAction->setText(tr("&Preferences"));
  trayAboutAction->setText(tr("&About"));
  trayExitAction->setText(tr("E&xit"));
  groupAddAction->setText(tr("Add &New Group"));
  groupRenameAction->setText(tr("&Rename This Group"));
  groupDeleteAction->setText(tr("&Delete This Group"));
  userChatAction->setText(tr("&Conversation"));
  userBroadcastAction->setText(tr("Send &Broadcast Message"));
  userFileAction->setText(tr("Send &File"));
  userFolderAction->setText(tr("Send Fol&der"));
  userRemoteAction->setText(tr("Remote &Desktop..."));
  userInfoAction->setText(tr("Get &Information"));
  avatarBrowseAction->setText(tr("&Browse for more pictures..."));
  toolChatAction->setText(tr("&Conversation"));
  toolFileAction->setText(tr("Send &File"));
  toolBroadcastAction->setText(tr("Send &Broadcast Message"));
  toolChatRoomAction->setText(tr("&New Chat Room"));
  toolPublicChatAction->setText(tr("&Public Chat"));
  captureAction->setText(tr("Screen &Capture (OpenSourceCapture)..."));
  trayCaptureAction->setText(tr("Screen &Capture (OpenSourceCapture)..."));
  toolCaptureAction->setText(tr("Screen &Capture (OpenSourceCapture)"));

  for(int index = 0; index < statusGroup->actions().count(); index++)
    statusGroup->actions()[index]->setText(lmcStrings::statusDesc()[index]);

  ui.lblUserName->setText(pLocalUser->name); // in case of retranslation
  if(statusGroup->checkedAction())
    ui.lblStatus->setText(statusGroup->checkedAction()->text());

  for(int index = 0; index < ui.tvUserList->topLevelItemCount(); index++) {
    QTreeWidgetItem* item = ui.tvUserList->topLevelItem(index);
    for(int childIndex = 0; childIndex < item->childCount(); childIndex++) {
      QTreeWidgetItem* childItem = item->child(childIndex);
      int statusIndex = childItem->data(0, StatusRole).toInt();
      childItem->setToolTip(0, lmcStrings::statusDesc()[statusIndex]);
    }
  }

  setTrayTooltip();
}

void lmcMainWindow::showMinimizeMessage(void) {
  if(showMinimizeMsg) {
    QString msg = tr("%1 will continue to run in the background. Activate this icon to restore the application window.");
    showTrayMessage(TM_Minimize, msg.arg(lmcStrings::appName()));
    showMinimizeMsg = false;
  }
}

void lmcMainWindow::initGroups(QList<Group>* pGroupList) {
  for(int index = 0; index < pGroupList->count(); index++) {
    lmcUserTreeWidgetGroupItem* pItem = new lmcUserTreeWidgetGroupItem();
    pItem->setData(0, IdRole, pGroupList->value(index).id);
    pItem->setData(0, TypeRole, "Group");
    pItem->setText(0, pGroupList->value(index).name);
    pItem->setSizeHint(0, QSize(0, 22));
    ui.tvUserList->addTopLevelItem(pItem);
  }

  // Old positional settings may refer to a different group after reinstall.
  lmcSettings settings;
  const int size=qMin(10000,settings.beginReadArray(IDS_GROUPEXPHDR));
  QMap<QString,bool> expanded;
  for(int i=0;i<size;++i) {
    settings.setArrayIndex(i);
    const auto id=settings.value("GroupId").toString();
    if(!id.isEmpty()) expanded.insert(id,settings.value(IDS_GROUP,true).toBool());
  }
  settings.endArray();
  for(int i=0;i<ui.tvUserList->topLevelItemCount();++i) {
    auto* item=ui.tvUserList->topLevelItem(i);
    item->setExpanded(expanded.value(item->data(0,IdRole).toString(),true));
  }
}

void lmcMainWindow::updateStatusImage(QTreeWidgetItem* pItem, QString* lpszStatus) {
  int index = Helper::statusIndexFromCode(*lpszStatus);
  if(index != -1)
    pItem->setIcon(0, QIcon(QPixmap(statusPic[index], "PNG")));
}

void lmcMainWindow::setAvatar(QString fileName) {
  //	create cache folder if it does not exist
  QDir cacheDir(StdLocation::cacheDir());
  if(!cacheDir.exists())
    cacheDir.mkpath(cacheDir.absolutePath());
  QString filePath = StdLocation::avatarFile();
  QDir().mkpath(QFileInfo(filePath).absolutePath());

  //	Save the image as a file in the data folder
  QPixmap avatar;
  bool loadFromStdPath = false;
  if(!fileName.isEmpty()) {
    //	save a backup of the image in the cache folder
    avatar = QPixmap(fileName);
    nAvatar = -1;
  } else {
    //	nAvatar = -1 means custom avatar is set, otherwise load from resource
    if(nAvatar < 0) {
      //	load avatar from image file if file exists, else load default
      if(QFile::exists(filePath)) {
        avatar = QPixmap(filePath);
        loadFromStdPath = true;
      } else
        avatar = QPixmap(AVT_DEFAULT);
    } else if(nAvatar < AVT_COUNT)
      avatar = QPixmap(avtPic[nAvatar]);
    else
      avatar = QPixmap(AVT_DEFAULT);
  }

  if(avatar.isNull())
    avatar.load(AVT_DEFAULT);

  if(!loadFromStdPath && !avatar.isNull()) {
    avatar = avatar.scaled(QSize(AVT_WIDTH, AVT_HEIGHT), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    avatar.save(filePath);
  }

  QPixmap btnPixmap(filePath, "PNG");
  if(btnPixmap.isNull())
    btnPixmap = avatar;
  ui.btnAvatar->setIcon(QIcon(btnPixmap));
  pLocalUser->avatar = nAvatar;
  sendAvatar(NULL);
}

QTreeWidgetItem* lmcMainWindow::getUserItem(QString* lpszUserId) {
  for(int topIndex = 0; topIndex < ui.tvUserList->topLevelItemCount(); topIndex++) {
    for(int index = 0; index < ui.tvUserList->topLevelItem(topIndex)->childCount(); index++) {
      QTreeWidgetItem* pItem = ui.tvUserList->topLevelItem(topIndex)->child(index);
      if(pItem->data(0, IdRole).toString().compare(*lpszUserId) == 0)
        return pItem;
    }
  }

  return NULL;
}

QTreeWidgetItem* lmcMainWindow::getGroupItem(QString* lpszGroupId) {
  for(int topIndex = 0; topIndex < ui.tvUserList->topLevelItemCount(); topIndex++) {
    QTreeWidgetItem* pItem = ui.tvUserList->topLevelItem(topIndex);
    if(pItem->data(0, IdRole).toString().compare(*lpszGroupId) == 0)
      return pItem;
  }

  return NULL;
}

QTreeWidgetItem* lmcMainWindow::getGroupItemByName(QString* lpszGroupName) {
  for(int topIndex = 0; topIndex < ui.tvUserList->topLevelItemCount(); topIndex++) {
    QTreeWidgetItem* pItem = ui.tvUserList->topLevelItem(topIndex);
    if(pItem->data(0, Qt::DisplayRole).toString().compare(*lpszGroupName) == 0)
      return pItem;
  }

  return NULL;
}

void lmcMainWindow::sendMessage(MessageType type, QString* lpszUserId, QString* lpszMessage) {
  XmlMessage xmlMessage;

  switch(type) {
  case MT_Status:
    xmlMessage.addData(XN_STATUS, *lpszMessage);
    break;
  case MT_Note:
    xmlMessage.addData(XN_NOTE, *lpszMessage);
    break;
  case MT_Refresh:
    break;
  case MT_Group:
    xmlMessage.addData(XN_GROUP, *lpszMessage);
    break;
  case MT_File:
  case MT_Folder:
    xmlMessage.addData(XN_FILETYPE, FileTypeNames[FT_Normal]);
    xmlMessage.addData(XN_FILEOP, FileOpNames[FO_Request]);
    xmlMessage.addData(XN_FILEPATH, *lpszMessage);
    break;
  case MT_Avatar:
    xmlMessage.addData(XN_FILETYPE, FileTypeNames[FT_Avatar]);
    xmlMessage.addData(XN_FILEOP, FileOpNames[FO_Request]);
    xmlMessage.addData(XN_FILEPATH, *lpszMessage);
    break;
  case MT_Query:
    xmlMessage.addData(XN_QUERYOP, QueryOpNames[QO_Get]);
    break;
  default:
    break;
  }

  sendMessage(type, lpszUserId, &xmlMessage);
}

void lmcMainWindow::sendAvatar(QString* lpszUserId) {
  QString filePath = StdLocation::avatarFile();
  if(!QFile::exists(filePath))
    return;

  sendMessage(MT_Avatar, lpszUserId, &filePath);
}

void lmcMainWindow::setUserAvatar(QString* lpszUserId, QString* lpszFilePath) {
  QTreeWidgetItem* pUserItem = getUserItem(lpszUserId);
  if(!pUserItem)
    return;

  QPixmap avatar;
  if(!lpszFilePath || lpszFilePath->isEmpty() || !QFile::exists(*lpszFilePath) || !avatar.load(*lpszFilePath))
    avatar.load(AVT_DEFAULT);
  if(!avatar.isNull())
    avatar = avatar.scaled(QSize(32, 32), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
  pUserItem->setData(0, AvatarRole, QIcon(avatar));
}

void lmcMainWindow::processTrayIconTrigger(void) {
  // If system tray minimize is disabled, restore() will be called every time.
  // Otherwise, window is restored or minimized
  if(!allowSysTrayMinimize || isHidden() || isMinimized())
    restore();
  else
    minimize();
}

void lmcMainWindow::setTrayTooltip(void) {
  if(bConnected)
    pTrayIcon->setToolTip(lmcStrings::appName());
  else {
    QString msg = tr("%1 - Not Connected");
    pTrayIcon->setToolTip(msg.arg(lmcStrings::appName()));
  }
}

void lmcMainWindow::captureAction_triggered(void) {
  TerminationDiagnostics::activity("화면 캡처 창 열기");
  lmcCaptureWindow* pWnd = lmcCaptureWindow::instance();
  pWnd->show();
  pWnd->raise();
  pWnd->activateWindow();
}

