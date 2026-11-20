// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai_chat/ai_chat_resume_action.h"

#include "sak/panel_chrome.h"

#include <QPushButton>
#include <QWidget>

#include <utility>

namespace sak::ai {

AiChatResumeAction::AiChatResumeAction(QWidget* view, Resume resume)
    : QObject(view), m_resume(std::move(resume)) {
    m_button = new QPushButton(tr("Resume"), view);
    PanelChrome::of(view)->addFooterWidget(m_button, FooterRole::Action);
    // Queued: the press returns before the resumed turn starts (and before a card it asks for).
    connect(
        m_button,
        &QPushButton::clicked,
        this,
        [this] {
            if (m_resume) {
                m_resume();
            }
        },
        Qt::QueuedConnection);
    setWaiting(0);
}

void AiChatResumeAction::setWaiting(qsizetype count) {
    m_waiting = count > 0 ? count : 0;
    if (m_waiting > 0) {
        const bool one = m_waiting == 1;
        m_button->setAccessibleName(one ? tr("Resume 1 waiting tool call")
                                        : tr("Resume %1 waiting tool calls").arg(m_waiting));
        m_button->setToolTip(
            one ? tr("1 tool call was waiting when this chat stopped. Resume judges it again under "
                     "the current mode before it runs.")
                : tr("%1 tool calls were waiting when this chat stopped. Resume judges each one "
                     "again under the current mode before it runs.")
                      .arg(m_waiting));
        m_button->setAccessibleDescription(m_button->toolTip());
    }
    m_button->setVisible(m_waiting > 0);
}

}  // namespace sak::ai
