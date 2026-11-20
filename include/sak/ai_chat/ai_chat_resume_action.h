// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file ai_chat_resume_action.h
/// @brief The chat view's Resume (H6, mount step (h)): a native button in the view's one footer
/// row (its PanelChrome, FooterRole::Action, beside the report actions), shown only while the open
/// chat has tool calls waiting to be resumed (a Stop handed them back, or the chat was reopened
/// with them).
///
/// A press asks the host to resume them (AiChatSessionHost::resumeWaitingCalls): each call is
/// judged again under the mode of now, through the approval service, never on an old decision.
/// Nothing runs without that press. The button has no disabled state of its own: a press the
/// session refuses (a turn runs, the chat compacts) is said on the page in the session's words.
/// Its accessible name and tooltip carry how many calls wait.

#include <QObject>

#include <functional>

class QPushButton;
class QWidget;

namespace sak::ai {

class AiChatResumeAction : public QObject {
    Q_OBJECT

public:
    /// What a press does (the host's resumeWaitingCalls).
    using Resume = std::function<void()>;

    /// Adds the button to @p view's footer row (PanelChrome::of(view), FooterRole::Action),
    /// hidden until calls wait. A child of @p view. A press calls @p resume, queued, so the
    /// press returns first.
    AiChatResumeAction(QWidget* view, Resume resume);

    /// How many calls wait in the open chat: shown with the count when @p count > 0, hidden at 0.
    void setWaiting(qsizetype count);

    [[nodiscard]] qsizetype waiting() const { return m_waiting; }
    [[nodiscard]] bool isShown() const { return m_waiting > 0; }
    [[nodiscard]] QPushButton* button() const { return m_button; }

private:
    Resume m_resume;
    qsizetype m_waiting{0};
    QPushButton* m_button{nullptr};
};

}  // namespace sak::ai
