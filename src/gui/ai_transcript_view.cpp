// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai_transcript_view.h"

#include "sak/follow_scroll_controller.h"
#include "sak/layout_constants.h"
#include "sak/style_constants.h"
#include "sak/widget_helpers.h"

#include <QClipboard>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QIcon>
#include <QIconEngine>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QResizeEvent>
#include <QScrollArea>
#include <QSize>
#include <QSizePolicy>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextFragment>

#include <utility>
#include <vector>

namespace sak {

namespace {

constexpr int kBracketHeaderDelimiterLength = 2;
constexpr int kRoleDelimiterLength = 2;
constexpr int kMaximumRolePrefixChars = 32;
constexpr int kFallbackViewportWidth = 900;
constexpr int kBubbleWidthPercent = 76;
// Body text on the type scale: 9.5 pt was the one size between note and body.
constexpr double kTranscriptBodyFontPointSize = sak::ui::kFontSizeBody;
constexpr int kActivityAnimationFrameCount = 4;
constexpr int kCopyButtonSize = sak::ui::kUiButtonSizeInline;
constexpr auto kCopyIconPath = ":/icons/icons/icons8-pm-copy.svg";
constexpr auto kMonospaceFamily = "Consolas";
/// What stands in for a picture a reply names: the label never loads a file or a URL.
constexpr auto kPictureStandIn = "[image]";

QScrollArea* createTranscriptScrollArea(QWidget* parent, QWidget* content) {
    auto* scroll = new QScrollArea(parent);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidget(content);
    return scroll;
}

void configureTranscriptButton(QPushButton* button, const QString& icon_path) {
    if (button == nullptr) {
        return;
    }
    button->setMinimumHeight(sak::ui::kUiButtonHeightDialog);
    button->setStyleSheet(sak::ui::kSecondaryButtonStyle);
    if (!icon_path.isEmpty()) {
        button->setIcon(QIcon(icon_path));
        button->setIconSize(QSize(sak::ui::kUiIconSmall, sak::ui::kUiIconSmall));
    }
}

bool isUserChatRole(const QString& role) {
    const QString normalized = role.trimmed().toLower();
    return normalized == QLatin1String("you") || normalized == QLatin1String("user") ||
           normalized == QLatin1String("user request");
}

bool isAssistantChatRole(const QString& role) {
    return role.trimmed().compare(QLatin1String("assistant"), Qt::CaseInsensitive) == 0;
}

/// The small label over a bubble that is neither the user's nor the assistant's. Those two carry
/// none: their side and look tell them apart (the owner, 2026-11-19, on "PROMPT:" and
/// "ASSISTANT RESULT:").
QString chatRoleHeading(const QString& role) {
    if (isUserChatRole(role) || isAssistantChatRole(role)) {
        return {};
    }
    const QString normalized = role.trimmed().toLower();
    const std::vector<std::pair<const char*, const char*>> contains_rules{
        {"workflow", "Workflow result"},
        {"tool", "Tool result"},
        {"error", "Error"},
        {"system", "System"},
        {"queued", "Queued request"},
        {"steering", "Run steering"},
    };
    for (const auto& [needle, heading] : contains_rules) {
        if (normalized.contains(QString::fromLatin1(needle))) {
            return QObject::tr(heading);
        }
    }
    return role.trimmed().isEmpty() ? QObject::tr("Message") : role.trimmed();
}

/// The copy glyph in the muted text colour of the theme showing when it is drawn, so it follows a
/// theme change. As shipped it is a blue and white picture: a stray badge beside the reply's text.
class MutedGlyphIconEngine final : public QIconEngine {
public:
    explicit MutedGlyphIconEngine(QString path) : m_path(std::move(path)), m_source(m_path) {}

    QPixmap pixmap(const QSize& size, QIcon::Mode mode, QIcon::State state) override {
        const QColor color = mode == QIcon::Disabled
                                 ? sak::ui::themedColor(sak::ui::kColorTextDisabled)
                                 : sak::ui::themedColor(sak::ui::kColorTextMuted);
        return toneGlyphPixmap(m_source.pixmap(size, QIcon::Normal, state),
                               color,
                               kButtonGlyphNearWhite);
    }

    void paint(QPainter* painter,
               const QRect& rect,
               QIcon::Mode mode,
               QIcon::State state) override {
        const qreal ratio = painter->device() != nullptr ? painter->device()->devicePixelRatioF()
                                                         : 1.0;
        QPixmap drawn =
            pixmap(QSize(qRound(rect.width() * ratio), qRound(rect.height() * ratio)), mode, state);
        drawn.setDevicePixelRatio(ratio);
        painter->drawPixmap(rect, drawn);
    }

    [[nodiscard]] QIconEngine* clone() const override { return new MutedGlyphIconEngine(m_path); }

private:
    QString m_path;
    QIcon m_source;
};

/// The range of @p fragment in @p document, selected.
QTextCursor fragmentCursor(QTextDocument& document, const QTextFragment& fragment) {
    QTextCursor cursor(&document);
    cursor.setPosition(fragment.position());
    cursor.setPosition(fragment.position() + fragment.length(), QTextCursor::KeepAnchor);
    return cursor;
}

/// Every picture the reply names, replaced by a stand-in: a QLabel loads an <img> from disk.
void replacePictures(QTextDocument& document) {
    bool replaced = true;
    while (replaced) {
        replaced = false;
        for (QTextBlock block = document.begin(); block.isValid() && !replaced;
             block = block.next()) {
            for (auto it = block.begin(); !it.atEnd() && !replaced; ++it) {
                const QTextFragment fragment = it.fragment();
                if (fragment.isValid() && fragment.charFormat().isImageFormat()) {
                    fragmentCursor(document, fragment)
                        .insertText(QString::fromLatin1(kPictureStandIn), QTextCharFormat());
                    replaced = true;
                }
            }
        }
    }
}

/// Code in Consolas, and fenced code blocks on the inset surface.
void styleCode(QTextDocument& document) {
    QTextCharFormat monospace;
    monospace.setFontFamilies({QString::fromLatin1(kMonospaceFamily)});
    const QColor inset = sak::ui::themedColor(sak::ui::kColorBgSurface);
    for (QTextBlock block = document.begin(); block.isValid(); block = block.next()) {
        const bool fenced = block.blockFormat().hasProperty(QTextFormat::BlockCodeFence);
        if (fenced) {
            QTextBlockFormat code = block.blockFormat();
            code.setBackground(inset);
            QTextCursor(block).setBlockFormat(code);
        }
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const QTextFragment fragment = it.fragment();
            if (fragment.isValid() && (fenced || fragment.charFormat().fontFixedPitch())) {
                fragmentCursor(document, fragment).mergeCharFormat(monospace);
            }
        }
    }
}

}  // namespace

QString AiTranscriptView::renderedMarkdown(const QString& markdown) {
    QTextDocument document;
    // MarkdownNoHTML: raw HTML in a reply is text, so "<script>" and "<img onerror=...>" show as
    // written and nothing in them is markup.
    document.setMarkdown(markdown,
                         QTextDocument::MarkdownFeatures(QTextDocument::MarkdownDialectGitHub) |
                             QTextDocument::MarkdownNoHTML);
    replacePictures(document);
    styleCode(document);
    return document.toHtml();
}

AiTranscriptView::AiTranscriptView(QWidget* parent) : QWidget(parent) {
    // The whole view in the transcript's surface: the Jump row's margins under the transcript
    // showed the page through, an 8 px #0f172a band above the composer in dark and a faint one in
    // light (review 5, Z17). The composer's top border is the one line between them.
    setObjectName(QStringLiteral("aiTranscriptView"));
    setAttribute(Qt::WA_StyledBackground, true);
    setStyleSheet(sak::ui::backgroundStyle("QWidget#aiTranscriptView", sak::ui::kColorBgSurface));
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(
        sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone);
    root->setSpacing(sak::ui::kSpacingNone);

    m_content = new QWidget(this);
    m_content->setObjectName(QStringLiteral("aiTranscriptContent"));
    // One surface: each message's row is a plain QWidget, which the theme fills with the page
    // colour, so every message sat on a darker full-width band with seams between them (the
    // owner, 2026-11-19). The rows take no fill; the bubbles are the only shapes.
    m_content->setStyleSheet(
        sak::ui::backgroundStyle("QWidget#aiTranscriptContent", sak::ui::kColorBgSurface) +
        sak::ui::backgroundStyle("QWidget#aiTranscriptRow", "transparent"));
    m_layout = new QVBoxLayout(m_content);
    m_layout->setContentsMargins(sak::ui::kMarginMedium,
                                 sak::ui::kMarginMedium,
                                 sak::ui::kMarginMedium,
                                 sak::ui::kMarginMedium);
    m_layout->setSpacing(sak::ui::kSpacingLarge);
    m_layout->addStretch();

    m_scroll = createTranscriptScrollArea(this, m_content);
    m_scroll->setObjectName(QStringLiteral("aiTranscriptScroll"));
    m_scroll->setMinimumHeight(sak::kDialogHeightSmall + sak::ui::kMarginXLarge);
    m_scroll->setStyleSheet(
        sak::ui::backgroundStyle("QScrollArea#aiTranscriptScroll", sak::ui::kColorBgSurface));
    setAccessible(m_scroll, QObject::tr("AI conversation transcript"));
    root->addWidget(m_scroll, 1);

    m_scrollController = new FollowScrollController(m_scroll, this);

    // No margins above and below: while the button is hidden the row takes no height, and the
    // transcript runs down to the composer with no empty band under it.
    auto* nav_row = new QHBoxLayout();
    nav_row->setContentsMargins(
        sak::ui::kMarginMedium, sak::ui::kMarginNone, sak::ui::kMarginMedium, sak::ui::kMarginNone);
    nav_row->addStretch();

    m_jumpToNewestButton = new QPushButton(QObject::tr("Jump to newest"), this);
    configureTranscriptButton(m_jumpToNewestButton,
                              QStringLiteral(":/icons/icons/icons8-sent.svg"));
    m_jumpToNewestButton->setToolTip(QObject::tr("Resume following the latest AI chat activity"));
    setAccessible(m_jumpToNewestButton,
                  QObject::tr("Jump to newest AI message"),
                  QObject::tr("Scrolls the AI transcript to the bottom and resumes auto-scroll"));
    connect(m_jumpToNewestButton,
            &QPushButton::clicked,
            m_scrollController,
            &FollowScrollController::jumpToNewest);
    m_jumpToNewestButton->hide();
    m_scrollController->setJumpToNewestButton(m_jumpToNewestButton);
    nav_row->addWidget(m_jumpToNewestButton);
    root->addLayout(nav_row);
}

void AiTranscriptView::setTextRedactor(TextRedactor redactor) {
    m_redactor = std::move(redactor);
}

bool AiTranscriptView::appendMessage(const QString& role, const QString& text, bool expanded) {
    const QString body = redactedText(text).trimmed();
    if (body.isEmpty()) {
        return false;
    }
    Message message;
    message.id = QStringLiteral("msg_%1").arg(++m_messageSequence);
    message.role = role.trimmed().isEmpty() ? QStringLiteral("Message") : role.trimmed();
    message.text = body;
    message.expanded = expanded;
    m_messages.append(message);
    if (!m_rowsInSync || m_layout == nullptr) {
        renderMessages(true);
        return true;
    }
    // Only the new bubble is built; it goes after the existing rows, above the activity row
    // and the trailing stretch.
    const bool follow_newest = shouldFollowNewest(true);
    Message& added = m_messages.last();
    added.row = createTranscriptRow(added, transcriptBubbleMaxWidth());
    m_layout->insertWidget(static_cast<int>(m_messages.size()) - 1, added.row);
    if (follow_newest) {
        scrollToBottomLater();
    }
    updateJumpToNewestButton();
    return true;
}

bool AiTranscriptView::appendLoadedLine(const QString& line) {
    const QString trimmed = line.trimmed();
    if (trimmed.isEmpty()) {
        return false;
    }

    QString role;
    QString text;
    if (trimmed.startsWith(QLatin1Char('['))) {
        const int end = static_cast<int>(trimmed.indexOf(QStringLiteral("]\n")));
        if (end > 1) {
            role = trimmed.mid(1, end - 1).trimmed();
            text = trimmed.mid(end + kBracketHeaderDelimiterLength).trimmed();
        }
    }
    if (role.isEmpty()) {
        const int colon = static_cast<int>(trimmed.indexOf(QStringLiteral(": ")));
        if (colon > 0 && colon < kMaximumRolePrefixChars) {
            role = trimmed.left(colon).trimmed();
            text = trimmed.mid(colon + kRoleDelimiterLength).trimmed();
        }
    }
    if (role.isEmpty()) {
        role = QStringLiteral("Message");
        text = trimmed;
    }

    const QString body = redactedText(text).trimmed();
    if (body.isEmpty()) {
        return false;
    }
    Message message;
    message.id = QStringLiteral("msg_%1").arg(++m_messageSequence);
    message.role = std::move(role);
    message.text = body;
    message.expanded = false;
    m_messages.append(message);
    m_rowsInSync = false;
    return true;
}

void AiTranscriptView::clearMessages() {
    m_messages.clear();
    m_messageSequence = 0;
    renderMessages(false);
}

void AiTranscriptView::setActivityText(const QString& text) {
    const QString next_text = text.trimmed();
    const bool text_changed = m_activityText != next_text;
    m_activityText = next_text;
    m_activityStep = 0;
    if (!m_rowsInSync) {
        if (text_changed) {
            renderMessages(true);
        }
        return;
    }
    if (m_activityText.isEmpty()) {
        removeActivityRow();
        return;
    }
    if (m_activityLabel == nullptr) {
        insertActivityRow(transcriptBubbleMaxWidth());
    }
    applyActivityFrame();
    if (text_changed && shouldFollowNewest(true)) {
        scrollToBottomLater();
    }
}

void AiTranscriptView::updateActivityFrame() {
    if (m_activityText.isEmpty()) {
        return;
    }
    if (m_activityLabel == nullptr) {
        if (m_rowsInSync) {
            insertActivityRow(transcriptBubbleMaxWidth());
        } else {
            renderMessages(true);
        }
    }
    if (m_activityLabel == nullptr) {
        return;
    }
    applyActivityFrame();
    scrollToBottomLater();
}

void AiTranscriptView::insertActivityRow(int bubble_max_width) {
    if (m_layout == nullptr) {
        return;
    }
    m_activityRow = createActivityRow(bubble_max_width);
    // Above the trailing stretch, which is always the layout's last item.
    m_layout->insertWidget(m_layout->count() - 1, m_activityRow);
}

void AiTranscriptView::removeActivityRow() {
    if (m_activityRow == nullptr || m_layout == nullptr) {
        return;
    }
    m_layout->removeWidget(m_activityRow);
    m_activityRow->deleteLater();
    m_activityRow = nullptr;
    m_activityLabel = nullptr;
}

void AiTranscriptView::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    // Bubbles are built at the width current then; keep them at the same share of the
    // viewport when it changes, as a full rebuild would.
    applyBubbleWidths();
}

void AiTranscriptView::applyBubbleWidths() {
    if (m_content == nullptr) {
        return;
    }
    const int bubble_max_width = transcriptBubbleMaxWidth();
    for (QFrame* bubble : m_content->findChildren<QFrame*>()) {
        const QString name = bubble->objectName();
        if (name == QLatin1String("aiTranscriptActivityBubble")) {
            bubble->setMaximumWidth(qMin(bubble_max_width, sak::kDialogWidthLarge));
        } else if (name.startsWith(QLatin1String("aiTranscriptBubble"))) {
            bubble->setMaximumWidth(bubble_max_width);
        }
    }
}

void AiTranscriptView::scrollToBottomLater(bool force) {
    if (m_scrollController != nullptr) {
        m_scrollController->scrollToBottomLater(force);
    }
}

void AiTranscriptView::restoreScrollPositionLater(int value) {
    if (m_scrollController != nullptr) {
        m_scrollController->restoreScrollPositionLater(value);
    }
}

bool AiTranscriptView::isScrolledToBottom() const {
    return (m_scrollController == nullptr) || m_scrollController->isScrolledToBottom();
}

void AiTranscriptView::setAutoScroll(bool enabled) {
    if (m_scrollController != nullptr) {
        m_scrollController->setAutoScroll(enabled);
    }
}

void AiTranscriptView::updateJumpToNewestButton() {
    if (m_scrollController != nullptr) {
        m_scrollController->updateJumpToNewestButton();
    }
}

void AiTranscriptView::jumpToNewest() {
    if (m_scrollController != nullptr) {
        m_scrollController->jumpToNewest();
    }
}

void AiTranscriptView::renderMessages(bool scroll_to_bottom) {
    if ((m_layout == nullptr) || (m_content == nullptr) || (m_scroll == nullptr)) {
        return;
    }

    const bool follow_newest = shouldFollowNewest(scroll_to_bottom);
    const int previous_scroll_value =
        (m_scrollController != nullptr) ? m_scrollController->scrollValue() : 0;

    clearLayout();
    appendRenderedRows(transcriptBubbleMaxWidth());
    m_rowsInSync = true;
    restoreRenderScroll(follow_newest, previous_scroll_value);
    updateJumpToNewestButton();
}

bool AiTranscriptView::shouldFollowNewest(bool scroll_to_bottom) const {
    return scroll_to_bottom &&
           ((m_scrollController == nullptr) || m_scrollController->autoScroll());
}

int AiTranscriptView::transcriptBubbleMaxWidth() const {
    const int viewport_width = (m_scroll != nullptr) && (m_scroll->viewport() != nullptr)
                                   ? m_scroll->viewport()->width()
                                   : kFallbackViewportWidth;
    return qMax(sak::kDetachLogMinW, (viewport_width * kBubbleWidthPercent) / sak::kPercentMax);
}

void AiTranscriptView::appendRenderedRows(int bubble_max_width) {
    for (auto& message : m_messages) {
        message.row = createTranscriptRow(message, bubble_max_width);
        m_layout->addWidget(message.row);
    }
    if (!m_activityText.isEmpty()) {
        m_activityRow = createActivityRow(bubble_max_width);
        m_layout->addWidget(m_activityRow);
        applyActivityFrame();
    }
    m_layout->addStretch();
}

void AiTranscriptView::restoreRenderScroll(bool follow_newest, int previous_scroll_value) {
    if (follow_newest) {
        scrollToBottomLater();
    } else {
        restoreScrollPositionLater(previous_scroll_value);
    }
}

QString AiTranscriptView::redactedText(const QString& text) const {
    return m_redactor ? m_redactor(text) : text;
}

QString AiTranscriptView::messageBody(const Message& message, bool* long_text) const {
    constexpr int kCollapsedChars = 1800;
    constexpr int kCollapsedLines = 28;
    const QStringList all_lines = message.text.split(QLatin1Char('\n'), Qt::KeepEmptyParts);
    const bool is_long = message.text.size() > kCollapsedChars ||
                         all_lines.size() > kCollapsedLines;
    if (long_text != nullptr) {
        *long_text = is_long;
    }
    if (!is_long || message.expanded) {
        return message.text;
    }
    QString body = message.text.left(kCollapsedChars).trimmed();
    const auto collapsed_lines = body.split(QLatin1Char('\n'), Qt::KeepEmptyParts);
    if (collapsed_lines.size() > kCollapsedLines) {
        body = collapsed_lines.mid(0, kCollapsedLines).join(QLatin1Char('\n')).trimmed();
    }
    return body + QStringLiteral("\n...[truncated]");
}

QWidget* AiTranscriptView::createTranscriptRow(const Message& message, int bubble_max_width) {
    bool long_text = false;
    const bool user = isUserChatRole(message.role);
    const QString body = messageBody(message, &long_text);
    auto* row = new QWidget(m_content);
    row->setObjectName(QStringLiteral("aiTranscriptRow"));
    auto* row_layout = new QHBoxLayout(row);
    row_layout->setContentsMargins(
        sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone);
    row_layout->setSpacing(sak::ui::kSpacingNone);
    if (user) {
        row_layout->addStretch();
    }

    auto* bubble = createTranscriptBubble(message, body, long_text, bubble_max_width);
    row_layout->addWidget(bubble);
    if (!user) {
        row_layout->addStretch();
    }
    return row;
}

QFrame* AiTranscriptView::createTranscriptBubble(const Message& message,
                                                 const QString& body,
                                                 bool long_text,
                                                 int bubble_max_width) {
    const bool user = isUserChatRole(message.role);
    auto* bubble = new QFrame(m_content);
    bubble->setObjectName(user ? QStringLiteral("aiTranscriptBubbleUser")
                               : QStringLiteral("aiTranscriptBubbleResult"));
    bubble->setMaximumWidth(bubble_max_width);
    bubble->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
    bubble->setStyleSheet(sak::ui::transcriptBubbleStyle(user));
    auto* bubble_layout = new QVBoxLayout(bubble);
    bubble_layout->setContentsMargins(sak::ui::kMarginMedium,
                                      sak::ui::kMarginMedium,
                                      sak::ui::kMarginMedium,
                                      sak::ui::kMarginMedium);
    bubble_layout->setSpacing(sak::ui::kSpacingSmall);
    addTranscriptHeading(bubble_layout, bubble, message);
    addTranscriptBody(bubble_layout, bubble, message, body);
    addTranscriptToggle(bubble_layout, bubble, message, user, long_text);
    return bubble;
}

void AiTranscriptView::addTranscriptHeading(QVBoxLayout* bubble_layout,
                                            QFrame* bubble,
                                            const Message& message) {
    const QString heading = chatRoleHeading(message.role);
    if (heading.isEmpty()) {
        return;
    }
    // chatRoleHeading() falls through to the raw role for anything it does not recognize, and the
    // role is parsed off a transcript line loaded from disk, so it is shown verbatim too.
    auto* role_label = new QLabel(heading, bubble);
    role_label->setTextFormat(Qt::PlainText);
    role_label->setStyleSheet(sak::ui::transparentTextStyle(
        sak::ui::kFontSizeNote, sak::ui::kFontWeightSemibold, sak::ui::kColorTextMuted));
    bubble_layout->addWidget(role_label);
}

QPushButton* AiTranscriptView::createCopyButton(QFrame* bubble, const Message& message) {
    auto* copy = new QPushButton(bubble);
    copy->setObjectName(QStringLiteral("aiTranscriptCopyButton"));
    copy->setIcon(QIcon(new MutedGlyphIconEngine(QString::fromLatin1(kCopyIconPath))));
    copy->setIconSize(QSize(sak::ui::kUiIconSmall, sak::ui::kUiIconSmall));
    copy->setFixedSize(kCopyButtonSize, kCopyButtonSize);
    copy->setFlat(true);
    copy->setCursor(Qt::PointingHandCursor);
    copy->setToolTip(QObject::tr("Copy this reply as written, with its markdown"));
    copy->setAccessibleName(QObject::tr("Copy chat result"));
    copy->setAccessibleDescription(
        QObject::tr("Copies only this chat result bubble to the clipboard"));
    copy->setStyleSheet(sak::ui::transparentHoverButtonStyle(sak::ui::kColorBgPageHover));
    connect(copy, &QPushButton::clicked, this, [this, message, copy] {
        copyMessageToClipboard(message, copy);
    });
    return copy;
}

void AiTranscriptView::addTranscriptBody(QVBoxLayout* bubble_layout,
                                         QFrame* bubble,
                                         const Message& message,
                                         const QString& body) {
    const bool user = isUserChatRole(message.role);
    // The assistant's reply is markdown and is drawn as such (renderedMarkdown: no raw HTML, no
    // pictures, links drawn but not followed). Everything else -- the user's prompt, tool, MCP and
    // workflow output -- is shown as written, never as markup, so it cannot forge emphasis or make
    // the app fetch an <img src=...> resource.
    auto* body_label = new QLabel(bubble);
    body_label->setObjectName(QStringLiteral("aiTranscriptBody"));
    if (isAssistantChatRole(message.role)) {
        body_label->setTextFormat(Qt::RichText);
        body_label->setOpenExternalLinks(false);
        body_label->setText(renderedMarkdown(body));
    } else {
        body_label->setTextFormat(Qt::PlainText);
        body_label->setText(body);
    }
    body_label->setWordWrap(true);
    body_label->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    body_label->setStyleSheet(sak::ui::transparentBodyTextStyle(
        kTranscriptBodyFontPointSize, user ? sak::ui::kColorBgWhite : sak::ui::kColorTextBody));
    if (user) {
        bubble_layout->addWidget(body_label);
        return;
    }
    // The copy button at the bubble's top-right, beside the text, not on a line of its own.
    auto* body_row = new QHBoxLayout();
    body_row->setContentsMargins(
        sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone);
    body_row->setSpacing(sak::ui::kSpacingSmall);
    body_row->addWidget(body_label, 1);
    body_row->addWidget(createCopyButton(bubble, message), 0, Qt::AlignRight | Qt::AlignTop);
    bubble_layout->addLayout(body_row);
}

void AiTranscriptView::addTranscriptToggle(
    QVBoxLayout* bubble_layout, QFrame* bubble, const Message& message, bool user, bool long_text) {
    if (!long_text) {
        return;
    }
    auto* toggle = new QPushButton(
        message.expanded ? QObject::tr("Collapse") : QObject::tr("Expand full result"), bubble);
    toggle->setFlat(true);
    toggle->setCursor(Qt::PointingHandCursor);
    // White on the blue user bubble in either theme; on the assistant's, the theme's link blue.
    // The white went through the token aliases and became the dark theme's base colour.
    toggle->setStyleSheet(
        sak::ui::transcriptToggleStyle(user ? QString::fromLatin1(sak::ui::kColorBgWhite)
                                            : sak::ui::cssColor(sak::ui::kColorPrimaryDark)));
    const QString message_id = message.id;
    connect(toggle, &QPushButton::clicked, this, [this, message_id] {
        toggleMessageExpanded(message_id);
    });
    bubble_layout->addWidget(toggle, 0, Qt::AlignLeft);
}

QWidget* AiTranscriptView::createActivityRow(int bubble_max_width) {
    auto* row = new QWidget(m_content);
    row->setObjectName(QStringLiteral("aiTranscriptRow"));
    auto* row_layout = new QHBoxLayout(row);
    row_layout->setContentsMargins(
        sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone);
    row_layout->setSpacing(sak::ui::kSpacingNone);

    auto* bubble = new QFrame(row);
    bubble->setObjectName(QStringLiteral("aiTranscriptActivityBubble"));
    bubble->setMaximumWidth(qMin(bubble_max_width, sak::kDialogWidthLarge));
    bubble->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
    bubble->setStyleSheet(sak::ui::transcriptActivityBubbleStyle());

    auto* bubble_layout = new QVBoxLayout(bubble);
    bubble_layout->setContentsMargins(sak::ui::kMarginMedium,
                                      sak::ui::kMarginMedium,
                                      sak::ui::kMarginMedium,
                                      sak::ui::kMarginMedium);
    bubble_layout->setSpacing(sak::ui::kSpacingTight);

    auto* role_label = new QLabel(QObject::tr("Status"), bubble);
    role_label->setStyleSheet(sak::ui::transparentTextStyle(
        sak::ui::kFontSizeNote, sak::ui::kFontWeightSemibold, sak::ui::kColorTextMuted));
    bubble_layout->addWidget(role_label);

    m_activityLabel = new QLabel(bubble);
    // The activity text embeds run-supplied identifiers (workflow phase ids, tool names).
    m_activityLabel->setTextFormat(Qt::PlainText);
    m_activityLabel->setWordWrap(true);
    m_activityLabel->setToolTip(QObject::tr("Current AI activity"));
    m_activityLabel->setStyleSheet(sak::ui::transparentTextStyle(
        kTranscriptBodyFontPointSize, sak::ui::kFontWeightBold, sak::ui::kStatusColorRunning));
    m_activityLabel->setAccessibleDescription(QObject::tr("AI activity indicator"));
    bubble_layout->addWidget(m_activityLabel);

    row_layout->addWidget(bubble);
    row_layout->addStretch();
    return row;
}

void AiTranscriptView::copyMessageToClipboard(const Message& message, QPushButton* button) {
    if (auto* clipboard = QGuiApplication::clipboard()) {
        clipboard->setText(message.text);
    }
    if (button != nullptr) {
        button->setToolTip(QObject::tr("Copied"));
    }
}

void AiTranscriptView::toggleMessageExpanded(const QString& message_id) {
    for (auto& item : m_messages) {
        if (item.id != message_id) {
            continue;
        }
        item.expanded = !item.expanded;
        if (!m_rowsInSync || item.row == nullptr || m_layout == nullptr) {
            renderMessages(false);
            return;
        }
        // Rebuild this one bubble in place and keep the reader where they were.
        const int previous_scroll_value =
            (m_scrollController != nullptr) ? m_scrollController->scrollValue() : 0;
        QWidget* replacement = createTranscriptRow(item, transcriptBubbleMaxWidth());
        delete m_layout->replaceWidget(item.row, replacement);
        item.row->deleteLater();
        item.row = replacement;
        restoreScrollPositionLater(previous_scroll_value);
        return;
    }
}

void AiTranscriptView::clearLayout() {
    if (m_layout == nullptr) {
        return;
    }
    m_activityLabel = nullptr;
    m_activityRow = nullptr;
    for (auto& message : m_messages) {
        message.row = nullptr;
    }
    while (QLayoutItem* item = m_layout->takeAt(0)) {
        if (QWidget* widget = item->widget()) {
            widget->deleteLater();
        }
        if (QLayout* child_layout = item->layout()) {
            while (const QLayoutItem* child = child_layout->takeAt(0)) {
                if (QWidget* child_widget = child->widget()) {
                    child_widget->deleteLater();
                }
                delete child;
            }
            delete child_layout;
        }
        delete item;
    }
}

void AiTranscriptView::applyActivityFrame() {
    if ((m_activityLabel == nullptr) || m_activityText.isEmpty()) {
        return;
    }
    const QString dots = QString(m_activityStep % kActivityAnimationFrameCount, QLatin1Char('.'));
    m_activityLabel->setText(QStringLiteral("%1%2").arg(m_activityText, dots));
    m_activityStep = (m_activityStep + 1) % kActivityAnimationFrameCount;
}

}  // namespace sak
