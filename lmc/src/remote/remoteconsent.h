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
                                  "승인하면 상대방이 이 PC의 화면을 보고 마우스와 키보드를 직접 제어할 수 있습니다.\n"
                                  "권한 확인 중에는 공유를 멈추며 3분 이내에 일반 화면으로 돌아오면 자동 재개합니다.\n"
                                  "승인·거부 및 입력 처리 성공 여부가 점검용으로 기록됩니다.\n30초 안에 승인하지 않으면 요청이 거부됩니다.").arg(address), this);
    message->setTextFormat(Qt::PlainText);
    layout->addWidget(message);
    auto* buttons = new QDialogButtonBox(this);
    auto* yes = buttons->addButton(tr("화면 공유 및 제어 승인"), QDialogButtonBox::AcceptRole);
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
    connect(no, &QPushButton::clicked, this, [this] { clickedRefusal = true; reject(); });
    timeout.setSingleShot(true);
    timeout.setTimerType(Qt::PreciseTimer);
    connect(&timeout, &QTimer::timeout, this, &QDialog::reject);
    connect(this, &QDialog::finished, &timeout, &QTimer::stop);
    timeout.start(timeoutMs);
  }

  bool declined() const { return clickedRefusal && !expired(); }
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
  bool clickedRefusal = false;
  bool clickedApproval = false;
};
