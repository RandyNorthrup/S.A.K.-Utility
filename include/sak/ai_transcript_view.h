// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <QString>
#include <QStringList>
#include <QVector>
#include <QWidget>

#include <functional>

class QLabel;
class QFrame;
class QResizeEvent;
class QHBoxLayout;
class QPushButton;
class QScrollArea;
class QVBoxLayout;

namespace sak {

class FollowScrollController;

/// @brief Self-contained transcript renderer for the AI Assistant chat surface.
///
/// Appending a message, expanding one, or changing the activity line touches only the row
/// concerned. Only renderMessages() (after a session's transcript is loaded line by line)
/// rebuilds every bubble.
class AiTranscriptView : public QWidget {
public:
    using TextRedactor = std::function<QString(const QString&)>;

    explicit AiTranscriptView(QWidget* parent = nullptr);
    ~AiTranscriptView() override = default;

    AiTranscriptView(const AiTranscriptView&) = delete;
    AiTranscriptView& operator=(const AiTranscriptView&) = delete;
    AiTranscriptView(AiTranscriptView&&) = delete;
    AiTranscriptView& operator=(AiTranscriptView&&) = delete;

    void setTextRedactor(TextRedactor redactor);
    [[nodiscard]] bool appendMessage(const QString& role,
                                     const QString& text,
                                     bool expanded = false);
    /// Queues a line from a loaded transcript without building its bubble; call
    /// renderMessages() once the whole transcript is in.
    [[nodiscard]] bool appendLoadedLine(const QString& line);
    /// Removes every message and its bubble at once.
    void clearMessages();
    [[nodiscard]] int messageCount() const noexcept { return static_cast<int>(m_messages.size()); }

    void setActivityText(const QString& text);
    void updateActivityFrame();

    void scrollToBottomLater(bool force = false);
    void restoreScrollPositionLater(int value);
    [[nodiscard]] bool isScrolledToBottom() const;
    void setAutoScroll(bool enabled);
    void updateJumpToNewestButton();
    void jumpToNewest();
    void renderMessages(bool scroll_to_bottom = true);

    /// @p markdown (an assistant reply) as the rich text its bubble shows: headings, emphasis,
    /// lists, links, inline code and fenced code blocks. Raw HTML in it stays text, a picture it
    /// names becomes "[image]", and links are drawn but not followed.
    [[nodiscard]] static QString renderedMarkdown(const QString& markdown);

protected:
    void resizeEvent(QResizeEvent* event) override;

private:
    struct Message {
        QString id;
        QString role;
        QString text;
        bool expanded{false};
        QWidget* row{nullptr};  // Its row in m_layout; null until built.
    };

    [[nodiscard]] QString redactedText(const QString& text) const;
    [[nodiscard]] QString messageBody(const Message& message, bool* long_text) const;
    [[nodiscard]] QWidget* createTranscriptRow(const Message& message, int bubble_max_width);
    [[nodiscard]] QFrame* createTranscriptBubble(const Message& message,
                                                 const QString& body,
                                                 bool long_text,
                                                 int bubble_max_width);
    void addTranscriptHeading(QVBoxLayout* bubble_layout, QFrame* bubble, const Message& message);
    void addTranscriptBody(QVBoxLayout* bubble_layout,
                           QFrame* bubble,
                           const Message& message,
                           const QString& body);
    [[nodiscard]] QPushButton* createCopyButton(QFrame* bubble, const Message& message);
    void addTranscriptToggle(QVBoxLayout* bubble_layout,
                             QFrame* bubble,
                             const Message& message,
                             bool user,
                             bool long_text);
    [[nodiscard]] QWidget* createActivityRow(int bubble_max_width);
    [[nodiscard]] bool shouldFollowNewest(bool scroll_to_bottom) const;
    [[nodiscard]] int transcriptBubbleMaxWidth() const;
    void appendRenderedRows(int bubble_max_width);
    void insertActivityRow(int bubble_max_width);
    void removeActivityRow();
    void applyBubbleWidths();
    void restoreRenderScroll(bool follow_newest, int previous_scroll_value);
    void copyMessageToClipboard(const Message& message, QPushButton* button);
    void toggleMessageExpanded(const QString& message_id);
    void clearLayout();
    void applyActivityFrame();

    QWidget* m_content{nullptr};
    QVBoxLayout* m_layout{nullptr};
    QScrollArea* m_scroll{nullptr};
    FollowScrollController* m_scrollController{nullptr};
    QPushButton* m_jumpToNewestButton{nullptr};
    QLabel* m_activityLabel{nullptr};
    QWidget* m_activityRow{nullptr};
    QVector<Message> m_messages;
    /// False while loaded lines are queued without bubbles: the next change rebuilds.
    bool m_rowsInSync{true};
    TextRedactor m_redactor;
    QString m_activityText;
    int m_messageSequence{0};
    int m_activityStep{0};
};

}  // namespace sak
