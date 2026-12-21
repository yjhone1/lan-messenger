// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <QDeadlineTimer>
#include <QDialog>
#include <QDialogButtonBox>
#include <QLabel>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>

class RemoteConsent final : public QDialog {
public:
  explicit RemoteConsent(const QString& address, int timeoutMs = 30000)
      : QDialog(nullptr, Qt::Dialog | Qt::WindowStaysOnTopHint),
        deadline(timeoutMs, Qt::PreciseTimer) {
    setWindowTitle(tr("원격제어 요청"));
    setAttribute(Qt::WA_QuitOnClose, false);
    auto* layout = new QVBoxLayout(this);
    auto* message = new QLabel(tr("관리자 PC (%1)에서 원격제어를 요청했습니다.\n"
#ifdef Q_OS_WIN
                                  "승인하면 화면을 공유합니다. 마우스와 키보드 제어는 Windows 원격 지원에서 별도로 승인합니다.\n"
#else
                                  "승인하면 상대방이 이 PC의 화면을 보고 마우스와 키보드를 조작할 수 있습니다.\n"
#endif
                                  "30초 안에 승인하지 않으면 요청이 거부됩니다.").arg(address), this);
    message->setTextFormat(Qt::PlainText);
    layout->addWidget(message);
    auto* buttons = new QDialogButtonBox(this);
    auto* yes = buttons->addButton(tr("승인"), QDialogButtonBox::AcceptRole);
    auto* no = buttons->addButton(tr("거부"), QDialogButtonBox::RejectRole);
    layout->addWidget(buttons);
    yes->setAutoDefault(false);
    no->setDefault(true);
    no->setFocus();
    connect(yes, &QPushButton::clicked, this, [this] {
      if (deadline.hasExpired()) { reject(); return; }
      clickedApproval = true;
      accept();
    });
    connect(no, &QPushButton::clicked, this, &QDialog::reject);
    timeout.setSingleShot(true);
    timeout.setTimerType(Qt::PreciseTimer);
    connect(&timeout, &QTimer::timeout, this, &QDialog::reject);
    connect(this, &QDialog::finished, &timeout, &QTimer::stop);
    timeout.start(timeoutMs);
  }

  bool approved() const { return clickedApproval && result() == Accepted && !deadline.hasExpired(); }
  bool expired() const { return deadline.hasExpired(); }

private:
  // WA_DeleteOnClose defers destruction. A second click or a disconnect can
  // still reach the same dialog while the first finished signal is running.
  void done(int result) override {
    if (finishedOnce) return;
    finishedOnce = true;
    timeout.stop();
    QDialog::done(result);
  }
  bool finishedOnce = false;
  QDeadlineTimer deadline;
  QTimer timeout;
  bool clickedApproval = false;
};
