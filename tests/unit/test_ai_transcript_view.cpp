// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai_transcript_view.h"

#include <QClipboard>
#include <QEvent>
#include <QFrame>
#include <QGuiApplication>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextFragment>
#include <QtTest/QtTest>

#include <algorithm>

namespace {

QString redactSecret(const QString& text) {
    QString redacted = text;
    redacted.replace(QStringLiteral("SECRET"), QStringLiteral("[REDACTED]"));
    return redacted;
}

bool hasLabelContaining(const QWidget& widget, const QString& needle) {
    const auto labels = widget.findChildren<QLabel*>();
    return std::any_of(labels.begin(), labels.end(), [&needle](const QLabel* label) {
        return label && label->text().contains(needle);
    });
}

QFrame* bubbleWithText(QWidget& widget, const QString& needle) {
    for (QFrame* bubble : widget.findChildren<QFrame*>()) {
        if (bubble->objectName().startsWith(QStringLiteral("aiTranscriptBubble")) &&
            hasLabelContaining(*bubble, needle)) {
            return bubble;
        }
    }
    return nullptr;
}

void flushDeferredDeletes() {
    QCoreApplication::processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

QPushButton* buttonWithText(QWidget& widget, const QString& text) {
    const auto buttons = widget.findChildren<QPushButton*>();
    const auto it = std::find_if(buttons.begin(), buttons.end(), [&text](const QPushButton* btn) {
        return btn && btn->text() == text;
    });
    return it == buttons.end() ? nullptr : *it;
}

}  // namespace

class AiTranscriptViewTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void appendMessageRendersRedactedText();
    void appendLoadedLineParsesRoleAndBody();
    void userAndAssistantBubblesCarryNoRoleLabel();
    void assistantRepliesRenderMarkdownSafely();
    void promptsAndToolOutputStayPlainText();
    void longMessageCanExpand();
    void resultBubbleCopyCopiesOnlyThatMessage();
    void appendExpandAndActivityTouchOnlyTheirRow();
    void clearMessagesRemovesBubblesAtOnce();
};

void AiTranscriptViewTests::appendMessageRendersRedactedText() {
    sak::AiTranscriptView view;
    view.resize(800, 600);
    view.setTextRedactor(redactSecret);

    QVERIFY(view.appendMessage(QStringLiteral("You"), QStringLiteral("Run SECRET scan"), true));

    QCOMPARE(view.messageCount(), 1);
    QVERIFY(hasLabelContaining(view, QStringLiteral("Run [REDACTED] scan")));
    QVERIFY(!hasLabelContaining(view, QStringLiteral("SECRET")));
}

void AiTranscriptViewTests::appendLoadedLineParsesRoleAndBody() {
    sak::AiTranscriptView view;
    view.resize(800, 600);

    QVERIFY(view.appendLoadedLine(QStringLiteral("[Assistant]\nFinished scan")));
    view.renderMessages(false);

    QCOMPARE(view.messageCount(), 1);
    QVERIFY(hasLabelContaining(view, QStringLiteral("Finished scan")));
}

// The owner (2026-11-19): "PROMPT:" over the user's bubble and "ASSISTANT RESULT:" over the reply
// read as crude labels. The two are told apart by side and look; other roles keep a small label.
void AiTranscriptViewTests::userAndAssistantBubblesCarryNoRoleLabel() {
    sak::AiTranscriptView view;
    view.resize(900, 700);
    QVERIFY(view.appendMessage(QStringLiteral("You"), QStringLiteral("question")));
    QVERIFY(view.appendMessage(QStringLiteral("Assistant"), QStringLiteral("answer")));
    QVERIFY(view.appendMessage(QStringLiteral("Tool Result"), QStringLiteral("disk ok")));
    flushDeferredDeletes();
    for (const QString& crude : {QStringLiteral("PROMPT"),
                                 QStringLiteral("ASSISTANT RESULT"),
                                 QStringLiteral("TOOL RESULT:")}) {
        QVERIFY2(!hasLabelContaining(view, crude), qPrintable(crude));
    }
    QVERIFY(hasLabelContaining(view, QStringLiteral("Tool result")));
    QFrame* user = bubbleWithText(view, QStringLiteral("question"));
    QFrame* reply = bubbleWithText(view, QStringLiteral("answer"));
    QVERIFY(user != nullptr && reply != nullptr);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    // The user's bubble on the right, the reply on the left.
    QVERIFY(user->mapTo(&view, QPoint(0, 0)).x() > reply->mapTo(&view, QPoint(0, 0)).x());
}

// An assistant reply is markdown and is drawn as such: the owner saw "**Chat and Research
// mode**" with its asterisks. Bold becomes a bold run, a fenced block monospace code; raw HTML in
// the reply stays text, and a picture it names is never loaded.
void AiTranscriptViewTests::assistantRepliesRenderMarkdownSafely() {
    const QString reply = QStringLiteral(
        "**Chat and Research mode** reads files.\n\n```\nGet-NetAdapter\n```\n\n"
        "<img src=x onerror=alert(1)> <script>alert(2)</script> ![logo](C:/secret.png)");
    QTextDocument shown;
    shown.setHtml(sak::AiTranscriptView::renderedMarkdown(reply));

    bool bold = false;
    bool monospace = false;
    bool picture = false;
    for (QTextBlock block = shown.begin(); block.isValid(); block = block.next()) {
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const QTextFragment fragment = it.fragment();
            const QTextCharFormat format = fragment.charFormat();
            bold = bold || (fragment.text().contains(QStringLiteral("Chat and Research mode")) &&
                            format.fontWeight() >= QFont::Bold);
            monospace = monospace ||
                        (fragment.text().contains(QStringLiteral("Get-NetAdapter")) &&
                         format.fontFamilies().toStringList().contains(QStringLiteral("Consolas")));
            picture = picture || format.isImageFormat();
        }
    }
    const QString text = shown.toPlainText();
    QVERIFY2(bold, qPrintable(sak::AiTranscriptView::renderedMarkdown(reply)));
    QVERIFY(monospace);
    QVERIFY(!text.contains(QStringLiteral("**")));
    QVERIFY(!picture);
    QVERIFY(text.contains(QStringLiteral("<img src=x onerror=alert(1)>")));
    QVERIFY(text.contains(QStringLiteral("<script>alert(2)</script>")));
    QVERIFY(text.contains(QStringLiteral("[image]")));

    // In the bubble, and copy gives the reply as written, with its markdown.
    sak::AiTranscriptView view;
    view.resize(900, 700);
    QVERIFY(view.appendMessage(QStringLiteral("Assistant"), reply, true));
    flushDeferredDeletes();
    const auto labels = view.findChildren<QLabel*>(QStringLiteral("aiTranscriptBody"));
    QCOMPARE(labels.size(), 1);
    QCOMPARE(labels.first()->textFormat(), Qt::RichText);
    QVERIFY(!labels.first()->openExternalLinks());
    QPushButton* copy = view.findChild<QPushButton*>(QStringLiteral("aiTranscriptCopyButton"));
    QVERIFY(copy != nullptr);
    QVERIFY(!copy->toolTip().isEmpty());
    copy->click();
    QCOMPARE(QGuiApplication::clipboard()->text(), reply);
}

// The user's own words and tool output are never markup.
void AiTranscriptViewTests::promptsAndToolOutputStayPlainText() {
    sak::AiTranscriptView view;
    view.resize(900, 700);
    QVERIFY(view.appendMessage(QStringLiteral("You"), QStringLiteral("**not bold** <b>x</b>")));
    QVERIFY(view.appendMessage(QStringLiteral("Tool Result"), QStringLiteral("<img src=y>")));
    flushDeferredDeletes();
    for (QLabel* label : view.findChildren<QLabel*>(QStringLiteral("aiTranscriptBody"))) {
        QCOMPARE(label->textFormat(), Qt::PlainText);
    }
    QVERIFY(hasLabelContaining(view, QStringLiteral("**not bold** <b>x</b>")));
}

void AiTranscriptViewTests::longMessageCanExpand() {
    sak::AiTranscriptView view;
    view.resize(900, 700);
    const QString long_text = QString(2200, QLatin1Char('x'));

    QVERIFY(view.appendMessage(QStringLiteral("Tool Result"), long_text));
    // Pin the exact collapsed body, not just presence of the marker: the boundary is
    // kCollapsedChars=1800 (ai_transcript_view.cpp:319), so the body label is the first
    // 1800 'x' plus the truncation marker. A regressed boundary would still emit the marker.
    const auto labels = view.findChildren<QLabel*>();
    const auto body_it = std::find_if(labels.begin(), labels.end(), [](const QLabel* l) {
        return l != nullptr && l->text().endsWith(QStringLiteral("...[truncated]"));
    });
    QVERIFY(body_it != labels.end());
    QCOMPARE((*body_it)->text(),
             QString(1800, QLatin1Char('x')) + QStringLiteral("\n...[truncated]"));

    auto* expand = buttonWithText(view, QStringLiteral("Expand full result"));
    QVERIFY(expand != nullptr);
    expand->click();
    QCoreApplication::processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

    QVERIFY(buttonWithText(view, QStringLiteral("Collapse")) != nullptr);
    QVERIFY(!hasLabelContaining(view, QStringLiteral("...[truncated]")));
}

void AiTranscriptViewTests::resultBubbleCopyCopiesOnlyThatMessage() {
    sak::AiTranscriptView view;
    view.resize(900, 700);
    view.setTextRedactor(redactSecret);

    QVERIFY(view.appendMessage(QStringLiteral("You"), QStringLiteral("User prompt"), true));
    QVERIFY(view.appendMessage(
        QStringLiteral("Assistant"), QStringLiteral("First SECRET result"), true));
    QVERIFY(view.appendMessage(QStringLiteral("Assistant"), QStringLiteral("Second result"), true));
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

    // Locate the copy affordances by their AT-observable accessible name -- the contract a
    // screen-reader user actually relies on, set unconditionally on every result bubble's copy
    // button -- rather than the internal test-handle objectName. The Expand/Collapse toggle
    // carries no accessible name, so this matches exactly the two result-bubble copy buttons and
    // the user bubble still exposes none. findChildren preserves child order, so the first match
    // is still the first ("First ...") result's copy button.
    QList<QPushButton*> copyButtons;
    for (QPushButton* button : view.findChildren<QPushButton*>()) {
        if (button != nullptr && button->accessibleName() == QObject::tr("Copy chat result")) {
            copyButtons.append(button);
        }
    }
    QCOMPARE(copyButtons.size(), 2);
    copyButtons.first()->click();

    QCOMPARE(QGuiApplication::clipboard()->text(), QStringLiteral("First [REDACTED] result"));
}

// Every append, expand and activity change used to delete and rebuild every bubble in the
// transcript (O(n) widgets per streamed line). Now only the row concerned is built: earlier
// bubbles are the same widgets afterwards.
void AiTranscriptViewTests::appendExpandAndActivityTouchOnlyTheirRow() {
    sak::AiTranscriptView view;
    view.resize(900, 700);
    QVERIFY(view.appendMessage(QStringLiteral("You"), QStringLiteral("first prompt"), true));
    QVERIFY(view.appendMessage(QStringLiteral("Tool Result"), QString(2200, QLatin1Char('y'))));
    flushDeferredDeletes();
    const QPointer<QFrame> first = bubbleWithText(view, QStringLiteral("first prompt"));
    QVERIFY(first != nullptr);

    QVERIFY(view.appendMessage(QStringLiteral("Assistant"), QStringLiteral("third reply"), true));
    view.setActivityText(QStringLiteral("Running tool"));
    view.updateActivityFrame();
    flushDeferredDeletes();
    QVERIFY(first != nullptr);
    QVERIFY(bubbleWithText(view, QStringLiteral("third reply")) != nullptr);
    QVERIFY(hasLabelContaining(view, QStringLiteral("Running tool")));
    const QPointer<QFrame> third = bubbleWithText(view, QStringLiteral("third reply"));

    auto* expand = buttonWithText(view, QStringLiteral("Expand full result"));
    QVERIFY(expand != nullptr);
    expand->click();
    flushDeferredDeletes();
    QVERIFY(buttonWithText(view, QStringLiteral("Collapse")) != nullptr);
    QVERIFY(first != nullptr);
    QVERIFY(third != nullptr);

    view.setActivityText(QString());
    flushDeferredDeletes();
    QVERIFY(!hasLabelContaining(view, QStringLiteral("Running tool")));
    QVERIFY(first != nullptr);

    QVERIFY(view.appendMessage(QStringLiteral("Assistant"), QStringLiteral("fourth reply"), true));
    flushDeferredDeletes();
    QVERIFY(bubbleWithText(view, QStringLiteral("fourth reply")) != nullptr);
    QVERIFY(first != nullptr);
    QCOMPARE(view.messageCount(), 4);
}

// Starting a new chat clears the bubbles at once; they used to stay on screen until the
// next message re-rendered the transcript.
void AiTranscriptViewTests::clearMessagesRemovesBubblesAtOnce() {
    sak::AiTranscriptView view;
    view.resize(800, 600);
    QVERIFY(view.appendMessage(QStringLiteral("You"), QStringLiteral("old chat"), true));
    view.clearMessages();
    flushDeferredDeletes();
    QCOMPARE(view.messageCount(), 0);
    QVERIFY(!hasLabelContaining(view, QStringLiteral("old chat")));
}

QTEST_MAIN(AiTranscriptViewTests)
#include "test_ai_transcript_view.moc"
