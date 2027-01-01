// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai_chat/ai_chat_settings_dialog.h"

#include "sak/ai/agent/ai_question_cards.h"
#include "sak/ai/ai_harness_constants.h"
#include "sak/style_constants.h"

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPalette>
#include <QSpinBox>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

namespace sak::ai {

AiChatSettingsDialog::DeferStore AiChatSettingsDialog::configDeferStore() {
    return DeferStore{
        .read = [] { return aiQuestionDeferSecondsSetting(); },
        .write = [](int seconds) { aiStoreQuestionDeferSeconds(seconds); },
    };
}

AiChatSettingsDialog::AiChatSettingsDialog(AiChatGpuSetting::Store gpu_store,
                                           DeferStore defer_store,
                                           QWidget* parent)
    : QDialog(parent), m_gpu_store(std::move(gpu_store)), m_defer_store(std::move(defer_store)) {
    Q_ASSERT(m_gpu_store.read && m_gpu_store.write);
    Q_ASSERT(m_defer_store.read && m_defer_store.write);
    setWindowTitle(tr("Chat settings"));
    setAccessibleName(windowTitle());
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(
        ui::kMarginLarge, ui::kMarginLarge, ui::kMarginLarge, ui::kMarginLarge);
    layout->setSpacing(ui::kSpacingMedium);

    // The GPU widget shows the stored value and writes nothing itself: OK writes it (accept()).
    m_gpu = new AiChatGpuSetting(
        AiChatGpuSetting::Store{.read = m_gpu_store.read, .write = nullptr}, this);
    layout->addWidget(m_gpu);
    layout->addSpacing(ui::kSpacingLarge);
    buildDeferRow(layout);
    showStoredDefer();
    layout->addStretch(1);

    m_buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(m_buttons, &QDialogButtonBox::accepted, this, &AiChatSettingsDialog::accept);
    connect(m_buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(m_buttons);
}

void AiChatSettingsDialog::buildDeferRow(QVBoxLayout* layout) {
    m_defer_check = new QCheckBox(tr("Move unanswered questions to open questions"), this);
    m_defer_check->setAccessibleName(m_defer_check->text());

    auto* wait_row = new QHBoxLayout();
    wait_row->setSpacing(ui::kSpacingMedium);
    m_defer_wait_label = new QLabel(tr("Wait before moving"), this);
    // The range is the setting's own, so the box cannot show 1..9 or more than an hour; "never"
    // is the check box, never a value of the box.
    m_defer_spin = new QSpinBox(this);
    m_defer_spin->setRange(kAiQuestionDeferMinSeconds, kAiQuestionDeferMaxSeconds);
    m_defer_spin->setSuffix(tr(" seconds"));
    m_defer_spin->setAccessibleName(
        tr("Seconds to wait before moving a question to open questions"));
    m_defer_wait_label->setBuddy(m_defer_spin);
    wait_row->addWidget(m_defer_wait_label);
    wait_row->addWidget(m_defer_spin);
    wait_row->addStretch(1);

    m_defer_note = new QLabel(tr("When this is off, the chat waits on a question until you answer "
                                 "it. A change applies only to questions asked after you press "
                                 "OK."),
                              this);
    m_defer_note->setWordWrap(true);
    m_defer_note->setTextFormat(Qt::PlainText);
    m_defer_note->setForegroundRole(QPalette::PlaceholderText);
    m_defer_check->setAccessibleDescription(m_defer_note->text());

    connect(m_defer_check, &QCheckBox::toggled, this, &AiChatSettingsDialog::enableDeferWait);
    layout->addWidget(m_defer_check);
    layout->addLayout(wait_row);
    layout->addWidget(m_defer_note);
}

void AiChatSettingsDialog::showStoredDefer() {
    // A stored value outside the setting's range shows as the nearest value inside it (the spin
    // box's range), and that is what OK writes.
    const int stored = m_defer_store.read();
    const bool moves = stored != kAiQuestionDeferNeverSeconds;
    m_defer_check->setChecked(moves);
    m_defer_spin->setValue(moves ? stored : kAiQuestionDeferDefaultSeconds);
    enableDeferWait(moves);
}

void AiChatSettingsDialog::enableDeferWait(bool enabled) {
    m_defer_wait_label->setEnabled(enabled);
    m_defer_spin->setEnabled(enabled);
}

int AiChatSettingsDialog::deferSeconds() const {
    if (!m_defer_check->isChecked()) {
        return kAiQuestionDeferNeverSeconds;
    }
    // The spin box's range already holds this; the clamp keeps OK's value inside the setting's
    // range even if the box's range is ever widened.
    return std::clamp(m_defer_spin->value(),
                      kAiQuestionDeferMinSeconds,
                      kAiQuestionDeferMaxSeconds);
}

void AiChatSettingsDialog::accept() {
    m_gpu_store.write(m_gpu->checkBox()->isChecked());
    m_defer_store.write(deferSeconds());
    QDialog::accept();
}

}  // namespace sak::ai
