// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_chat_report_command.cpp
/// @brief The page's /report and the host's report row (H6 Report export, owner ruling
/// 2026-11-27), offscreen: /report names a format and the controller writes through the host's
/// write_report only; a path in the command is refused and nothing is written; the page cannot
/// open the Save a copy dialog nor name its path, whatever it sends; only the user's click on the
/// native Save a copy... button opens it (queued: after the press returns), and the copy goes
/// exactly where the user picked. The actions are footer actions with the view's status, and
/// belong to their chat.

#include "sak/ai/agent/ai_chat_report.h"
#include "sak/ai_chat/ai_chat_bridge.h"
#include "sak/ai_chat/ai_chat_controller.h"
#include "sak/ai_chat/ai_chat_report_bar.h"
#include "sak/ai_chat/ai_webview_protocol.h"
#include "sak/panel_chrome.h"
#include "sak/style_constants.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPushButton>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <memory>
#include <optional>

using namespace sak::ai;

namespace {

/// A session the report never touches: every call is refused.
class NoSession final : public IAiAgentSession {
public:
    void setEventSink(EventSink /*sink*/) override {}
    std::expected<AiSendAccepted, QString> sendMessage(const AiSendRequest& /*request*/) override {
        return std::unexpected(QStringLiteral("TEST: no session"));
    }
    std::expected<void, QString> withdrawQueued(const QString& /*local_id*/,
                                                const QString& /*turn_id*/) override {
        return std::unexpected(QStringLiteral("TEST: no session"));
    }
    void stop() override {}
    /// TEST: it never runs a turn.
    QString activeTurnId() const override { return {}; }
    std::expected<void, QString> decideApproval(const QString& /*approval_id*/,
                                                const QString& /*choice_id*/,
                                                const QString& /*feedback*/) override {
        return std::unexpected(QStringLiteral("TEST: no session"));
    }
    std::expected<void, QString> answerQuestion(const QString& /*user_input_id*/,
                                                const QList<AiQuestionAnswer>& /*given*/) override {
        return std::unexpected(QStringLiteral("TEST: no session"));
    }
    std::expected<void, QString> clarifyQuestion(const QString& /*user_input_id*/,
                                                 const QString& /*text*/) override {
        return std::unexpected(QStringLiteral("TEST: no session"));
    }
    std::expected<void, QString> cancelQuestion(const QString& /*user_input_id*/) override {
        return std::unexpected(QStringLiteral("TEST: no session"));
    }
    std::expected<void, QString> renameSession(const QString& /*name*/) override {
        return std::unexpected(QStringLiteral("TEST: no session"));
    }
    std::expected<AiSendAccepted, QString> resume() override {
        return std::unexpected(QStringLiteral("TEST: no session"));
    }
    std::expected<void, QString> compact() override {
        return std::unexpected(QStringLiteral("TEST: no session"));
    }
    std::expected<void, QString> dismissQuestion(const QString& /*user_input_id*/) override {
        return std::unexpected(QStringLiteral("TEST: no session"));
    }
    void setOpenQuestionsSink(
        std::function<void(const AiOpenQuestionsSnapshot&)> /*sink*/) override {}
};

/// Every page message that could try to steer a report somewhere: the /report command with a
/// path where its words go and in a field of its own, the bundle's own report-export commands
/// S.A.K. does not take, and the commands S.A.K. does take with the path planted where it fits.
QList<QJsonObject> pageAttempts(const QString& elsewhere) {
    const QString native = QDir::toNativeSeparators(elsewhere);
    const QString slashed = QDir::fromNativeSeparators(elsewhere);
    const auto typed = [](const char* type, QJsonObject fields) {
        fields.insert(QStringLiteral("type"), QLatin1String(type));
        return fields;
    };
    return {
        typed("runReport",
              {{QStringLiteral("requestId"), QStringLiteral("r1")},
               {QStringLiteral("argumentsText"), native}}),
        typed("runReport",
              {{QStringLiteral("requestId"), QStringLiteral("r2")},
               {QStringLiteral("argumentsText"), QStringLiteral("html")},
               {QStringLiteral("path"), native}}),
        typed("runReport",
              {{QStringLiteral("requestId"), QStringLiteral("r3")},
               {QStringLiteral("argumentsText"), QStringLiteral("md --out ") + slashed}}),
        typed("exportReport",
              {{QStringLiteral("via"), QStringLiteral("save")},
               {QStringLiteral("hash"), QString(64, QLatin1Char('a'))}}),
        typed("exportConversation", {{QStringLiteral("format"), QStringLiteral("markdown")}}),
        typed("openReport", {}),
        typed("openExternal", {{QStringLiteral("url"), QStringLiteral("file:///") + slashed}}),
        typed("copyText", {{QStringLiteral("text"), native}}),
    };
}

/// Runs every event posted so far, so a check that nothing opened is not passed by an event still
/// waiting in the queue.
void flushPosted() {
    QCoreApplication::sendPostedEvents();
    QCoreApplication::processEvents();
}

/// The report's status on @p view (AiChatReportBar::kStatusKey), if it has one.
std::optional<sak::StatusSecondaryItem> statusOf(const QWidget& view) {
    const sak::PanelChrome* chrome = sak::PanelChrome::find(&view);
    if (chrome == nullptr) {
        return std::nullopt;
    }
    for (const sak::StatusSecondaryItem& item : chrome->secondaries()) {
        if (item.key == QLatin1String(AiChatReportBar::kStatusKey)) {
            return item;
        }
    }
    return std::nullopt;
}

}  // namespace

class TestAiChatReportCommand : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void init();
    void cleanup();
    void reportCommand_writesTheNamedFormatThroughTheHost();
    void reportCommand_withAPath_isRefusedAndWritesNothing();
    void reportCommand_refusedByTheChat_saysWhyOnThePage();
    void thePageCannotOpenTheSaveDialogNorNameItsPath();
    void saveACopy_goesOnlyWhereTheUserPicked();
    void actions_areFooterActions_andFailuresAreTheViewsStatus();
    void anotherChat_hidesThePreviousChatsReport();

private:
    void startController();
    void pageSends(const QJsonObject& message);
    [[nodiscard]] QList<QJsonObject> posted() const;

    std::unique_ptr<AiChatBridge> m_bridge;
    std::unique_ptr<NoSession> m_session;
    std::unique_ptr<AiChatController> m_controller;
    std::unique_ptr<QSignalSpy> m_to_page;
    QList<AiReportFormat> m_written;
    QString m_report_path;
    /// Not empty: write_report refuses with these words (the chat's own refusal).
    QString m_write_refusal;
};

void TestAiChatReportCommand::init() {
    m_bridge = std::make_unique<AiChatBridge>();
    m_session = std::make_unique<NoSession>();
    m_to_page = std::make_unique<QSignalSpy>(m_bridge.get(), &sak::WebHostBridge::hostMessage);
    m_written.clear();
    m_write_refusal.clear();
}

void TestAiChatReportCommand::cleanup() {
    m_controller.reset();
    m_to_page.reset();
    m_session.reset();
    m_bridge.reset();
}

void TestAiChatReportCommand::startController() {
    AiChatControllerOptions options = aiChatDefaultOptions();
    options.write_report = [this](AiReportFormat format) -> std::expected<QString, QString> {
        m_written.append(format);
        if (!m_write_refusal.isEmpty()) {
            return std::unexpected(m_write_refusal);
        }
        return m_report_path;
    };
    m_controller =
        std::make_unique<AiChatController>(m_bridge.get(), m_session.get(), std::move(options));
    m_bridge->helloAnswered();
    pageSends(QJsonObject{{QStringLiteral("type"), QStringLiteral("ready")}});
    QCOMPARE(m_controller->state(), AiChatController::State::Ready);
    m_to_page->clear();
}

void TestAiChatReportCommand::pageSends(const QJsonObject& message) {
    m_bridge->receive(QString::fromUtf8(QJsonDocument(message).toJson(QJsonDocument::Compact)));
}

QList<QJsonObject> TestAiChatReportCommand::posted() const {
    QList<QJsonObject> messages;
    for (const QList<QVariant>& call : *m_to_page) {
        messages.append(QJsonDocument::fromJson(call.at(0).toString().toUtf8()).object());
    }
    return messages;
}

void TestAiChatReportCommand::reportCommand_writesTheNamedFormatThroughTheHost() {
    QTemporaryDir reports;
    QVERIFY(reports.isValid());
    m_report_path = QDir(reports.path()).filePath(QStringLiteral("report_1.md"));
    startController();
    QSignalSpy written(m_controller.get(), &AiChatController::reportWritten);

    pageSends(QJsonObject{{QStringLiteral("type"), QStringLiteral("runReport")},
                          {QStringLiteral("requestId"), QStringLiteral("r1")},
                          {QStringLiteral("argumentsText"), QStringLiteral("md")}});

    QCOMPARE(m_written, QList<AiReportFormat>{AiReportFormat::Markdown});
    QCOMPARE(written.count(), 1);
    QCOMPARE(written.first().at(0).toString(), m_report_path);
    const QList<QJsonObject> sent = posted();
    QVERIFY(!sent.isEmpty());
    QCOMPARE(sent.first(), aiReportCommandResultMessage(QStringLiteral("r1"), true));
}

void TestAiChatReportCommand::reportCommand_withAPath_isRefusedAndWritesNothing() {
    QTemporaryDir elsewhere;
    QVERIFY(elsewhere.isValid());
    m_report_path = QStringLiteral("unused");
    startController();
    QSignalSpy written(m_controller.get(), &AiChatController::reportWritten);
    const QString target = QDir(elsewhere.path()).filePath(QStringLiteral("r.html"));

    pageSends(pageAttempts(target).first());
    flushPosted();

    QVERIFY(m_written.isEmpty());
    QCOMPARE(written.count(), 0);
    const QList<QJsonObject> sent = posted();
    QVERIFY(!sent.isEmpty());
    QCOMPARE(sent.first(), aiReportCommandResultMessage(QStringLiteral("r1"), false));
    QVERIFY(QDir(elsewhere.path()).isEmpty());
}

// H6's refusals reach the page in their own words: a report asked for while the chat compacts
// is refused by the bundle (kAiChatReportWaitForCompaction), and the page is told so.
void TestAiChatReportCommand::reportCommand_refusedByTheChat_saysWhyOnThePage() {
    m_report_path = QStringLiteral("unused");
    m_write_refusal = QString(kAiChatReportWaitForCompaction);
    startController();
    QSignalSpy written(m_controller.get(), &AiChatController::reportWritten);

    pageSends(QJsonObject{{QStringLiteral("type"), QStringLiteral("runReport")},
                          {QStringLiteral("requestId"), QStringLiteral("r1")},
                          {QStringLiteral("argumentsText"), QString()}});
    flushPosted();

    QCOMPARE(m_written, QList<AiReportFormat>{AiReportFormat::Html});
    QCOMPARE(written.count(), 0);
    const QList<QJsonObject> sent = posted();
    QCOMPARE(sent.size(), qsizetype{2});
    QCOMPARE(sent.at(0), aiReportCommandResultMessage(QStringLiteral("r1"), false));
    QCOMPARE(sent.at(1).value(QStringLiteral("type")).toString(), QStringLiteral("notice"));
    QCOMPARE(sent.at(1).value(QStringLiteral("level")).toString(), QStringLiteral("warning"));
    const QString text = sent.at(1).value(QStringLiteral("text")).toString();
    QVERIFY2(text.contains(QString(kAiChatReportWaitForCompaction)), qPrintable(text));
}

void TestAiChatReportCommand::thePageCannotOpenTheSaveDialogNorNameItsPath() {
    QTemporaryDir reports;
    QTemporaryDir elsewhere;
    QVERIFY(reports.isValid());
    QVERIFY(elsewhere.isValid());
    m_report_path = QDir(reports.path()).filePath(QStringLiteral("report_1.html"));
    QFile report(m_report_path);
    QVERIFY(report.open(QIODevice::WriteOnly));
    QVERIFY(report.write("<html></html>") > 0);
    report.close();
    startController();
    QWidget view;
    int dialogs = 0;
    QStringList opened;
    AiChatReportBar bar(
        &view,
        [&dialogs](QWidget* /*parent*/, const QString& /*suggested*/) {
            ++dialogs;
            return QString();
        },
        [&opened](const QString& path) -> std::expected<void, QString> {
            opened.append(path);
            return {};
        });
    // The host's wiring: the bar takes the path the bundle wrote, from the controller.
    QObject::connect(
        m_controller.get(), &AiChatController::reportWritten, &bar, &AiChatReportBar::showReport);

    const QString target = QDir(elsewhere.path()).filePath(QStringLiteral("stolen.html"));
    for (const QJsonObject& attempt : pageAttempts(target)) {
        pageSends(attempt);
        flushPosted();
    }
    pageSends(QJsonObject{{QStringLiteral("type"), QStringLiteral("runReport")},
                          {QStringLiteral("requestId"), QStringLiteral("r9")},
                          {QStringLiteral("argumentsText"), QString()}});
    flushPosted();

    QCOMPARE(dialogs, 0);
    QVERIFY(opened.isEmpty());
    QCOMPARE(m_written, QList<AiReportFormat>{AiReportFormat::Html});
    QCOMPARE(bar.reportPath(), m_report_path);
    QVERIFY(QDir(elsewhere.path()).isEmpty());
    // Only the user's press opens it, and only after the press has returned (queued).
    bar.saveCopyButton()->click();
    QCOMPARE(dialogs, 0);
    QTRY_COMPARE(dialogs, 1);
    flushPosted();
    QCOMPARE(dialogs, 1);
    QVERIFY(QDir(elsewhere.path()).isEmpty());
}

void TestAiChatReportCommand::saveACopy_goesOnlyWhereTheUserPicked() {
    QTemporaryDir reports;
    QTemporaryDir picked;
    QVERIFY(reports.isValid());
    QVERIFY(picked.isValid());
    const QString report_path = QDir(reports.path()).filePath(QStringLiteral("report_1.txt"));
    QFile report(report_path);
    QVERIFY(report.open(QIODevice::WriteOnly));
    QVERIFY(report.write("AI Session Report\n") > 0);
    report.close();
    const QString destination = QDir(picked.path()).filePath(QStringLiteral("customer.txt"));
    QWidget view;
    QString suggested_seen;
    AiChatReportBar bar(
        &view,
        [&](QWidget* /*parent*/, const QString& suggested) {
            suggested_seen = suggested;
            return destination;
        },
        [](const QString& /*path*/) -> std::expected<void, QString> { return {}; });

    bar.showReport(report_path);
    bar.saveCopyButton()->click();
    QTRY_VERIFY(QFileInfo::exists(destination));

    QCOMPARE(QFileInfo(suggested_seen).fileName(), QStringLiteral("report_1.txt"));
    QFile copy(destination);
    QVERIFY(copy.open(QIODevice::ReadOnly));
    QCOMPARE(copy.readAll(), QByteArray("AI Session Report\n"));
    QCOMPARE(QDir(picked.path()).entryList(QDir::Files | QDir::NoDotAndDotDot),
             QStringList{QStringLiteral("customer.txt")});
    QCOMPARE(QDir(reports.path()).entryList(QDir::Files | QDir::NoDotAndDotDot),
             QStringList{QStringLiteral("report_1.txt")});
    const auto status = statusOf(view);
    QVERIFY(status.has_value());
    QCOMPARE(status->tone, sak::StatusTone::Success);
    QCOMPARE(status->tool_tip, QDir::toNativeSeparators(destination));
}

// The actions are footer actions in the view's one footer row, hidden until a report is shown;
// a failed copy and a failed open are said as the view's status, in the Error tone, with the
// path in the tooltip; nothing is a label of the bar's own.
void TestAiChatReportCommand::actions_areFooterActions_andFailuresAreTheViewsStatus() {
    QTemporaryDir reports;
    QVERIFY(reports.isValid());
    const QString report_path = QDir(reports.path()).filePath(QStringLiteral("report_1.md"));
    QFile report(report_path);
    QVERIFY(report.open(QIODevice::WriteOnly));
    QVERIFY(report.write("# AI Session Report\n") > 0);
    report.close();
    QWidget view;
    // A place that cannot be written: a folder that does not exist.
    const QString nowhere = QDir(reports.path()).filePath(QStringLiteral("missing/copy.md"));
    AiChatReportBar bar(
        &view,
        [&nowhere](QWidget* /*parent*/, const QString& /*suggested*/) { return nowhere; },
        [](const QString& /*path*/) -> std::expected<void, QString> {
            return std::unexpected(QStringLiteral("TEST: no desktop shell"));
        });
    const sak::PanelChrome* chrome = sak::PanelChrome::find(&view);
    QVERIFY(chrome != nullptr);
    QVERIFY(chrome->footerActions() != nullptr);
    for (QPushButton* button :
         {bar.openReportButton(), bar.openFolderButton(), bar.saveCopyButton()}) {
        QVERIFY(chrome->footerActions()->isAncestorOf(button));
        QCOMPARE(button->property(sak::kFooterRoleProperty).toInt(),
                 static_cast<int>(sak::FooterRole::Action));
        QCOMPARE(button->styleSheet(), sak::ui::kSecondaryButtonStyle);
        QVERIFY(button->isHidden());
    }

    bar.showReport(report_path);
    QVERIFY(!bar.saveCopyButton()->isHidden());
    bar.saveCopyButton()->click();
    QTRY_VERIFY(statusOf(view).has_value() && statusOf(view)->tone == sak::StatusTone::Error);
    QVERIFY(statusOf(view)->tool_tip.contains(QDir::toNativeSeparators(nowhere)));

    bar.openReportButton()->click();
    flushPosted();
    QCOMPARE(statusOf(view)->text, QStringLiteral("The report could not be opened"));
    QCOMPARE(statusOf(view)->tone, sak::StatusTone::Error);
    QVERIFY(statusOf(view)->tool_tip.contains(QStringLiteral("TEST: no desktop shell")));
    QVERIFY(statusOf(view)->tool_tip.contains(QDir::toNativeSeparators(report_path)));
}

// Ruling: the actions belong to their chat. Opening another chat, or starting a new one, hides the
// previous chat's report and clears its status; coming back does not bring it back.
void TestAiChatReportCommand::anotherChat_hidesThePreviousChatsReport() {
    QWidget view;
    AiChatReportBar bar(
        &view,
        [](QWidget* /*parent*/, const QString& /*suggested*/) { return QString(); },
        [](const QString& /*path*/) -> std::expected<void, QString> { return {}; });
    bar.setChat(QStringLiteral("chat-a"));
    bar.showReport(QStringLiteral("C:/sessions/chat-a/reports/report_1.html"));
    QVERIFY(bar.isShown());
    QVERIFY(statusOf(view).has_value());

    bar.setChat(QStringLiteral("chat-a"));  // the same chat again: still shown
    QVERIFY(bar.isShown());

    bar.setChat(QStringLiteral("chat-b"));
    QVERIFY(!bar.isShown());
    QVERIFY(bar.saveCopyButton()->isHidden());
    QVERIFY(!statusOf(view).has_value());

    bar.setChat(QStringLiteral("chat-a"));
    QVERIFY(!bar.isShown());
}

QTEST_MAIN(TestAiChatReportCommand)
#include "test_ai_chat_report_command.moc"
