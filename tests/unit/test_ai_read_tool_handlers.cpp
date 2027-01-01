// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

// The read-class tool families, headless: sak_skill over a skill store, sak_session_search over
// the call's chat store, and take_screenshot through the screen grab its owner supplies. What is
// exercised is what each refuses before it does anything, what it returns, that the screenshot
// family never grabs without a chat to write into and reports the file it wrote, and one family
// run end to end through AiFamilyToolRunner. No real screen is grabbed: the grab is a stand-in.

#include "sak/ai/ai_conversation_store.h"
#include "sak/ai/ai_skill.h"
#include "sak/ai/ai_skill_store.h"
#include "sak/ai/tools/ai_family_tool_runner.h"
#include "sak/ai/tools/ai_screenshot_tool_handler.h"
#include "sak/ai/tools/ai_session_search_tool_handler.h"
#include "sak/ai/tools/ai_skill_tool_handler.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <memory>

using namespace sak;
using namespace sak::ai;

namespace {

constexpr int kSettleWaitMs = 10'000;
constexpr int kProbeWidth = 640;
constexpr int kProbeHeight = 480;

AiToolCallContext readContext() {
    AiToolCallContext context;
    context.access_mode = AiAccessMode::AssistedFullAccess;
    context.session_policy = AiToolPolicy::ReadOnlyPc;
    context.user_message = QStringLiteral("look around");
    return context;
}

QString errorOf(const QJsonObject& result) {
    return result.value(QStringLiteral("error_message")).toString();
}

QString refusalFor(const IAiToolFamilyHandler& handler,
                   const QString& tool_name,
                   const QJsonObject& arguments,
                   const AiToolCallContext& context) {
    AiToolPreparation preparation;
    handler.prepare(tool_name, arguments, context, &preparation);
    return preparation.refusal;
}

Skill probeSkill() {
    return Skill::fromMarkdown(
        QByteArray("---\nid: probe-skill\ndescription: probe desc.\nwhen_to_use: x\n---\n"
                   "# Probe Skill\nthe probe guidance body\n"),
        QStringLiteral("/x/probe-skill.md"));
}

AiScreenshotToolHandler::ScreenCapture probeCapture() {
    return AiScreenshotToolHandler::ScreenCapture{
        .png = QByteArray("png probe bytes"),
        .width = kProbeWidth,
        .height = kProbeHeight,
    };
}

}  // namespace

class TestAiReadToolHandlers : public QObject {
    Q_OBJECT

private Q_SLOTS:
    // ------------------------------------------------------------------ sak_skill

    void skillFamilyListsLoadsAndRefuses() {
        SkillStore skills;
        QVERIFY(skills.addSkill(probeSkill()));
        const AiSkillToolHandler handler(&skills);
        QCOMPARE(handler.toolNames(), QStringList{QStringLiteral("sak_skill")});

        const QJsonObject list = handler.run(QJsonObject{});
        QVERIFY(list.value(QStringLiteral("success")).toBool());
        QCOMPARE(list.value(QStringLiteral("skill_count")).toInt(), 1);
        const QJsonObject entry = list.value(QStringLiteral("skills")).toArray().first().toObject();
        QCOMPARE(entry.value(QStringLiteral("id")).toString(), QStringLiteral("probe-skill"));
        QVERIFY(!entry.contains(QStringLiteral("body")));  // a listing never carries a body

        const QJsonObject loaded = handler.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("load")},
            {QStringLiteral("skill_id"), QStringLiteral("probe-skill")},
        });
        QVERIFY(loaded.value(QStringLiteral("body"))
                    .toString()
                    .contains(QStringLiteral("the probe guidance body")));

        const QJsonObject unknown = handler.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("load")},
            {QStringLiteral("skill_id"), QStringLiteral("nope")},
        });
        QCOMPARE(unknown.value(QStringLiteral("failure_class")).toString(),
                 QStringLiteral("skill_not_found"));

        const QJsonObject bad_operation{{QStringLiteral("operation"), QStringLiteral("delete")}};
        QCOMPARE(handler.run(bad_operation).value(QStringLiteral("failure_class")).toString(),
                 QStringLiteral("invalid_operation"));
        QCOMPARE(refusalFor(handler, QStringLiteral("sak_skill"), bad_operation, readContext()),
                 errorOf(handler.run(bad_operation)));
        QVERIFY(refusalFor(handler, QStringLiteral("sak_skill"), {}, readContext()).isEmpty());

        const AiSkillToolHandler missing(nullptr);
        QVERIFY(errorOf(missing.run({})).contains(QStringLiteral("Skill store is not available")));
        QVERIFY(!refusalFor(missing, QStringLiteral("sak_skill"), {}, readContext()).isEmpty());
    }

    // ------------------------------------------------------------------ sak_session_search

    void sessionSearchNeedsAStoreAndAQuery() {
        const AiSessionSearchToolHandler handler;
        const QJsonObject query{{QStringLiteral("query"), QStringLiteral("needle")}};
        const QJsonObject no_store = AiSessionSearchToolHandler::search(readContext(), query);
        QCOMPARE(no_store.value(QStringLiteral("failure_class")).toString(),
                 QStringLiteral("session_store_unavailable"));
        QCOMPARE(refusalFor(handler, QStringLiteral("sak_session_search"), query, readContext()),
                 errorOf(no_store));

        QTemporaryDir root;
        QVERIFY(root.isValid());
        ConversationStore store(root.path());
        QString error;
        QVERIFY2(store.startSession(QStringLiteral("Search probe"), &error), qPrintable(error));
        AiToolCallContext context = readContext();
        context.session_store = store.sessionSnapshot();
        const QJsonObject blank{{QStringLiteral("query"), QStringLiteral("   ")}};
        QCOMPARE(refusalFor(handler, QStringLiteral("sak_session_search"), blank, context),
                 AiSessionSearchToolHandler::requestError(blank));
        QVERIFY(AiSessionSearchToolHandler::requestError(blank).contains(QStringLiteral("query")));
        QVERIFY(AiSessionSearchToolHandler::requestError(query).isEmpty());
        QVERIFY(
            refusalFor(handler, QStringLiteral("sak_session_search"), query, context).isEmpty());
    }

    void sessionSearchFindsAChatByItsTitle() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        ConversationStore store(root.path());
        QString error;
        QVERIFY2(store.startSession(QStringLiteral("Needle hunt"), &error), qPrintable(error));
        AiToolCallContext context = readContext();
        context.session_store = store.sessionSnapshot();
        const QJsonObject result = AiSessionSearchToolHandler::search(
            context,
            QJsonObject{
                {QStringLiteral("query"), QStringLiteral("Needle")},
                {QStringLiteral("max_results"), 1},
            });
        QVERIFY2(result.value(QStringLiteral("success")).toBool(), qPrintable(errorOf(result)));
        QCOMPARE(result.value(QStringLiteral("result_count")).toInt(), 1);
        QCOMPARE(result.value(QStringLiteral("results"))
                     .toArray()
                     .first()
                     .toObject()
                     .value(QStringLiteral("session_title"))
                     .toString(),
                 QStringLiteral("Needle hunt"));
    }

    // ------------------------------------------------------------------ take_screenshot

    void screenshotNeverGrabsWithoutAChat() {
        int grabs = 0;
        const AiScreenshotToolHandler handler(
            [&grabs] -> std::expected<AiScreenshotToolHandler::ScreenCapture, QString> {
                ++grabs;
                return probeCapture();
            });
        QCOMPARE(handler.toolNames(), QStringList{QStringLiteral("take_screenshot")});
        const QJsonObject result = handler.capture(readContext(), QStringLiteral("why"));
        QVERIFY(errorOf(result).contains(QStringLiteral("No active AI session")));
        QCOMPARE(refusalFor(handler, QStringLiteral("take_screenshot"), {}, readContext()),
                 errorOf(result));
        QCOMPARE(grabs, 0);
    }

    void screenshotWritesTheCaptureIntoTheChat() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        ConversationStore store(root.path());
        QString error;
        QVERIFY2(store.startSession(QStringLiteral("Screenshot probe"), &error), qPrintable(error));
        AiToolCallContext context = readContext();
        context.session_store = store.sessionSnapshot();
        QStringList reported;
        context.report.artifact_written = [&reported](const QString& path) {
            reported << path;
        };

        const AiScreenshotToolHandler handler(
            [] -> std::expected<AiScreenshotToolHandler::ScreenCapture, QString> {
                return probeCapture();
            });
        const QJsonObject result = handler.capture(context, QStringLiteral("show the error"));
        QVERIFY2(result.value(QStringLiteral("success")).toBool(), qPrintable(errorOf(result)));
        const QString path = result.value(QStringLiteral("path")).toString();
        QVERIFY2(path.contains(QStringLiteral("/screenshots/")), qPrintable(path));
        QCOMPARE(result.value(QStringLiteral("width")).toInt(), kProbeWidth);
        QCOMPARE(result.value(QStringLiteral("height")).toInt(), kProbeHeight);
        QCOMPARE(result.value(QStringLiteral("reason")).toString(),
                 QStringLiteral("show the error"));
        QFile written(path);
        QVERIFY(written.open(QIODevice::ReadOnly));
        QCOMPARE(written.readAll(), probeCapture().png);
        QCOMPARE(reported, QStringList{path});
    }

    void screenshotReportsWhyTheGrabFailed() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        ConversationStore store(root.path());
        QString error;
        QVERIFY2(store.startSession(QStringLiteral("Grab failure"), &error), qPrintable(error));
        AiToolCallContext context = readContext();
        context.session_store = store.sessionSnapshot();
        const AiScreenshotToolHandler failing(
            [] -> std::expected<AiScreenshotToolHandler::ScreenCapture, QString> {
                return std::unexpected(QStringLiteral("probe grab failed"));
            });
        QCOMPARE(errorOf(failing.capture(context, {})), QStringLiteral("probe grab failed"));
        const AiScreenshotToolHandler unwired{AiScreenshotToolHandler::ScreenGrab{}};
        QVERIFY(errorOf(unwired.capture(context, {})).contains(QStringLiteral("take_screenshot")));
    }

    // ------------------------------------------------------------------ through the runner

    void readFamiliesRunThroughTheProductRunner() {
        SkillStore skills;
        QVERIFY(skills.addSkill(probeSkill()));
        AiFamilyToolRunner runner;
        QVERIFY(runner.addHandler(std::make_shared<AiSkillToolHandler>(&skills)));
        QVERIFY(runner.addHandler(std::make_shared<AiSessionSearchToolHandler>()));
        QVERIFY(runner.addHandler(
            std::make_shared<AiScreenshotToolHandler>(AiScreenshotToolHandler::ScreenGrab{})));
        QList<AiToolSettlement> settled;
        connect(&runner,
                &IAiToolRunner::settled,
                this,
                [&settled](const AiToolSettlement& settlement) { settled.append(settlement); });

        AiToolRunRequest request;
        request.call.call_id = QStringLiteral("s1");
        request.call.name = QStringLiteral("sak_skill");
        request.call.arguments_json =
            QStringLiteral("{\"operation\":\"load\",\"skill_id\":\"probe-skill\"}");
        request.context = readContext();
        const AiToolPreparation preparation = runner.prepare(request.call, request.context);
        QVERIFY2(preparation.refusal.isEmpty(), qPrintable(preparation.refusal));
        QCOMPARE(preparation.query.tool_class, AiToolClass::Read);
        QVERIFY(preparation.parallel_read);
        QVERIFY(runner.run(request));
        QTRY_COMPARE_WITH_TIMEOUT(settled.size(), 1, kSettleWaitMs);
        QCOMPARE(settled.first().kind, AiToolSettlementKind::Output);
        QVERIFY2(!settled.first().tool_reported_failure,
                 qPrintable(settled.first().failure_reason));
        const QJsonObject result =
            QJsonDocument::fromJson(settled.first().output.output.toUtf8()).object();
        QCOMPARE(result.value(QStringLiteral("id")).toString(), QStringLiteral("probe-skill"));
    }
};

QTEST_GUILESS_MAIN(TestAiReadToolHandlers)
#include "test_ai_read_tool_handlers.moc"
