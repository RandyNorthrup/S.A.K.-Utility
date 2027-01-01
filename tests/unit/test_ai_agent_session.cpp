// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_agent_session.cpp
/// @brief The turn engine through its product session (AiAgentSession, AiTurnLoop) against
/// scripted seams (tests/support/ai_turn_engine_fakes.h): one turn and its single finalize, the
/// steering queue (D4-D6), Stop from every state including the continuation gap (D7, D11), every
/// call's output carried to the next request (D1), errorKind and the key state (only auth
/// touches it), the spend cap's and the vault's hooks, retries, the tool-round cap, and the turn's
/// settings taken once (D-C20), and a message's attachment ids going with it (the turn's own on
/// its first request, a steer's with the steer; an id the chat does not hold refuses the send).
/// Every event the session emits is also folded by its own conversation reducer, and each case
/// ends with no event refused.

#include "sak/ai/agent/ai_agent_session_engine.h"
#include "sak/ai/agent/ai_attached_workflow.h"
#include "sak/ai/ai_harness_constants.h"

#include "../support/ai_turn_engine_fakes.h"

#include <QSignalSpy>
#include <QtTest/QtTest>

#include <algorithm>
#include <memory>
#include <optional>

using namespace sak::ai;
using sak::test::FakeModelRequester;
using sak::test::FakeRequestComposer;
using sak::test::FakeToolStage;
using sak::test::FakeVaultGate;

namespace {

constexpr int kWaitMs = 5000;
/// Long enough for any posted step a wrong engine might still run.
constexpr int kSettleMs = 50;
/// The gap between the two Stops: inside a stopped command's settling grace.
constexpr int kSecondStopGapMs = 3000;

ModelRequestFailure httpFailure(int status, const QString& message) {
    return ModelRequestFailure{.stage = ModelRequestFailureStage::Transport,
                               .outcome = ModelTransportOutcome::HttpError,
                               .http_status = status,
                               .envelope = {},
                               .message = message};
}

}  // namespace

class TestAiAgentSession : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void init();
    void cleanup();

    void idleSend_startsOneTurnAndAnswers();
    void sendWithoutAModel_isRefusedAndShowsNothing();
    void sendWhileRunning_steers_andTheNextRequestAdmitsIt();
    void steerDuringTheFinalAnswer_getsARequestOfItsOwn();
    void steeringTheLastRequestMissed_becomesItsOwnTurn();
    void withdrawnSteer_neverReachesTheModel();
    void stopWhileTheVaultAsks_endsOnceCancelled();
    void vaultIsAskedBeforeTheFirstRequestOnly();
    void vaultLeftLocked_failsAsAuth();
    void stopInTheContinuationGap_sendsNothingMore();
    void stopWhileTheModelStreams_keepsThePartialText();
    void activeTurnId_isTheTurnThePageHas_atEveryEvent();
    void stopDuringTools_carriesEveryOutputToTheNextRequest();
    void serverError_neverTouchesTheKey();
    void authFailure_touchesTheKeyAndOffersProviders();
    void spendCapRefusal_offersRaisingTheCap();
    void retryIsShownAsTurnRetry();
    void toolRoundCap_endsTheTurn();
    void outputTheStageMissed_isSettledByTheEngine();
    void selectionChangedMidRun_appliesFromTheNextTurn();
    void composerRefusal_failsTheTurnAndKeepsTheSteering();
    void outputLimitedReply_isContinuedOnce();
    void secondOutputLimit_failsTheTurn();
    void outputLimitedReplyCalls_neverRun();
    void hostNoteNeverEntersTheChain();
    void aResumedCallIsSettledOnce();
    void stopInThePreRound_endsOnce();
    void stopBeforeThePreRoundStarts_handsItBack();
    void aRefusedTurnHandsItsPreRoundBack();
    void aRefusedHostNoteStillRunsTheTurn();
    void aPreRoundIsRefusedWhileATurnRuns();
    void aTurnsOwnMessageIsAdmitted_withTheAcceptedId();
    void aSecondStopWhileACommandSettles_endsOnce();
    void approvalsAndQuestions_refusePlainly();
    void attachmentIds_goWithTheirMessage();
    void unknownAttachmentId_refusesTheSend();

private:
    void makeSession(bool with_vault = false, bool with_tools = true);
    [[nodiscard]] QStringList types() const;
    [[nodiscard]] int count(const QString& type) const;
    [[nodiscard]] QList<AiTurnCompletedEvent> completions() const;
    [[nodiscard]] bool waitForCompletions(int expected) const;
    AiSendAccepted send(const QString& local_id, const QString& text);
    std::expected<AiSendAccepted, QString> sendWithPreRound(const QVector<AiHostCall>& pre_round);
    std::expected<AiSendAccepted, QString> sendWithAttachments(const QString& local_id,
                                                               const QString& text,
                                                               const QStringList& ids);

    std::unique_ptr<FakeModelRequester> m_model;
    std::unique_ptr<FakeRequestComposer> m_composer;
    std::unique_ptr<FakeToolStage> m_tools;
    std::unique_ptr<FakeVaultGate> m_vault;
    std::unique_ptr<AiApprovalService> m_approvals;
    std::unique_ptr<AiAgentSession> m_session;
    AiTurnSettings m_settings;
    QString m_settings_refusal;
    QList<AiAgentEvent> m_events;
    int m_next_id{0};
    /// The first take of the turn's settings succeeds, every later one refuses.
    bool m_refuse_after_first_take{false};
    int m_settings_takes{0};
    /// The ids the chat's context holds (the session's check_attachments).
    QStringList m_held_attachments;
};

void TestAiAgentSession::init() {
    m_model = std::make_unique<FakeModelRequester>();
    m_composer = std::make_unique<FakeRequestComposer>();
    m_tools = std::make_unique<FakeToolStage>();
    m_vault = std::make_unique<FakeVaultGate>();
    m_approvals = std::make_unique<AiApprovalService>(
        []() { return AiApprovalContext{.mode = AiAccessMode::AssistedFullAccess}; });
    m_settings =
        AiTurnSettings{.selection = ModelSelectionValue{.vendor_id = QStringLiteral("loop"),
                                                        .model_id = QStringLiteral("model-1"),
                                                        .effort = {}},
                       .mode = AiAccessMode::AssistedFullAccess};
    m_settings_refusal.clear();
    m_events.clear();
    m_next_id = 0;
    m_refuse_after_first_take = false;
    m_settings_takes = 0;
    m_held_attachments.clear();
}

void TestAiAgentSession::cleanup() {
    if (m_session) {
        QCOMPARE(m_session->refusedEvents(), qsizetype{0});
    }
    m_session.reset();
}

void TestAiAgentSession::makeSession(bool with_vault, bool with_tools) {
    m_session = std::make_unique<AiAgentSession>(AiAgentSessionDeps{
        .model = m_model.get(),
        .composer = m_composer.get(),
        .tools = with_tools ? m_tools.get() : nullptr,
        .approvals = m_approvals.get(),
        .vault = with_vault ? m_vault.get() : nullptr,
        .take_turn_settings = [this]() -> std::expected<AiTurnSettings, QString> {
            if (!m_settings_refusal.isEmpty()) {
                return std::unexpected(m_settings_refusal);
            }
            if (m_refuse_after_first_take && m_settings_takes++ > 0) {
                return std::unexpected(QStringLiteral("No model is chosen."));
            }
            return m_settings;
        },
        .new_id = [this]() { return QStringLiteral("id%1").arg(++m_next_id); },
        .rename = {},
        .first_message_title = {},
        // H5: the attached workflow hostCall() starts is one the chat lists.
        .flow_listed =
            [](const QString& flow_id) { return flow_id == QStringLiteral("disk-cleanup"); },
        .check_attachments = [this](const QStringList& ids) -> std::expected<void, QString> {
            for (const QString& id : ids) {
                if (!m_held_attachments.contains(id)) {
                    return std::unexpected(
                        QStringLiteral("This chat holds no attachment '%1'.").arg(id));
                }
            }
            return {};
        },
    });
    m_session->setEventSink([this](const AiAgentEvent& event) { m_events.append(event); });
}

QStringList TestAiAgentSession::types() const {
    QStringList out;
    for (const AiAgentEvent& event : m_events) {
        out.append(aiAgentEventType(event));
    }
    return out;
}

int TestAiAgentSession::count(const QString& type) const {
    return static_cast<int>(types().count(type));
}

QList<AiTurnCompletedEvent> TestAiAgentSession::completions() const {
    QList<AiTurnCompletedEvent> out;
    for (const AiAgentEvent& event : m_events) {
        if (const auto* completed = std::get_if<AiTurnCompletedEvent>(&event)) {
            out.append(*completed);
        }
    }
    return out;
}

bool TestAiAgentSession::waitForCompletions(int expected) const {
    return QTest::qWaitFor([this, expected]() { return completions().size() >= expected; },
                           kWaitMs);
}

AiSendAccepted TestAiAgentSession::send(const QString& local_id, const QString& text) {
    const auto accepted = m_session->sendMessage({.local_id = local_id,
                                                  .text = text,
                                                  .pre_round = {},
                                                  .display_text = {},
                                                  .attachment_ids = {}});
    if (!accepted) {
        QTest::qFail(qPrintable(QStringLiteral("send refused: ") + accepted.error()),
                     __FILE__,
                     __LINE__);
        return {};
    }
    return *accepted;
}

// ======================================================================
// One turn
// ======================================================================

void TestAiAgentSession::idleSend_startsOneTurnAndAnswers() {
    makeSession();
    m_model->script(sak::test::textAnswer(QStringLiteral("r1"), QStringLiteral("Hello")));
    const AiSendAccepted accepted = send(QStringLiteral("l1"), QStringLiteral("hi"));
    QCOMPARE(accepted.disposition, QStringLiteral("started"));
    QVERIFY(waitForCompletions(1));
    QCOMPARE(types(),
             (QStringList{QStringLiteral("turnStarted"),
                          QStringLiteral("sessionStatus"),
                          QStringLiteral("itemStarted"),
                          QStringLiteral("messageAdmitted"),
                          QStringLiteral("itemStarted"),
                          QStringLiteral("textDelta"),
                          QStringLiteral("itemCompleted"),
                          QStringLiteral("tokenUsage"),
                          QStringLiteral("turnCompleted"),
                          QStringLiteral("sessionStatus")}));
    QCOMPARE(completions().front().terminal, QString(kAiTurnTerminalCompleted));
    QCOMPARE(completions().front().turn_id, accepted.turn_id);
    QCOMPARE(m_composer->rounds.size(), 1);
    QCOMPARE(m_composer->rounds.front().user_text, QStringLiteral("hi"));
    QCOMPARE(m_session->cursor().previous_response_id, QStringLiteral("r1"));
    QVERIFY(!m_session->isRunning());
    QTest::qWait(50);
    QCOMPARE(count(QStringLiteral("turnCompleted")), 1);
}

void TestAiAgentSession::sendWithoutAModel_isRefusedAndShowsNothing() {
    makeSession();
    m_settings_refusal = QStringLiteral("No model is chosen.");
    const auto accepted = m_session->sendMessage({.local_id = QStringLiteral("l1"),
                                                  .text = QStringLiteral("hi"),
                                                  .pre_round = {},
                                                  .display_text = {},
                                                  .attachment_ids = {}});
    QVERIFY(!accepted);
    QCOMPARE(accepted.error(), QStringLiteral("No model is chosen."));
    QVERIFY(m_events.isEmpty());
    QVERIFY(!m_session->sendMessage({.local_id = QStringLiteral("l2"),
                                     .text = QStringLiteral(" "),
                                     .pre_round = {},
                                     .display_text = {},
                                     .attachment_ids = {}}));
}

// ======================================================================
// Steering (D4-D6)
// ======================================================================

void TestAiAgentSession::sendWhileRunning_steers_andTheNextRequestAdmitsIt() {
    makeSession();
    m_model->script(sak::test::callsAnswer(QStringLiteral("r1"),
                                           {{QStringLiteral("inventory"), QStringLiteral("c1")}}));
    m_model->script(sak::test::textAnswer(QStringLiteral("r2"), QStringLiteral("Done")));
    const AiSendAccepted first = send(QStringLiteral("l1"), QStringLiteral("Check the disk"));
    QVERIFY(QTest::qWaitFor([this]() { return m_tools->isRunning(); }, kWaitMs));
    const AiSendAccepted steered = send(QStringLiteral("l2"), QStringLiteral("Only drive C"));
    QCOMPARE(steered.disposition, QStringLiteral("steered"));
    QCOMPARE(steered.turn_id, first.turn_id);
    QCOMPARE(m_session->steering().steeringCount(), qsizetype{1});
    m_tools->settleAll(QStringLiteral("{\"ok\":true}"));
    QVERIFY(waitForCompletions(1));
    QCOMPARE(m_composer->rounds.size(), 2);
    QCOMPARE(m_composer->rounds.at(1).steered, QStringList{QStringLiteral("Only drive C")});
    QCOMPARE(m_composer->rounds.at(1).outputs.size(), 1);
    QCOMPARE(m_composer->rounds.at(1).previous_response_id, QStringLiteral("r1"));
    QVERIFY(m_session->conversation().isMessageAdmitted(*steered.user_message_id));
    QCOMPARE(count(QStringLiteral("turnCompleted")), 1);
}

void TestAiAgentSession::steerDuringTheFinalAnswer_getsARequestOfItsOwn() {
    makeSession();
    sak::test::FakeModelAnswer held = sak::test::textAnswer(QStringLiteral("r1"),
                                                            QStringLiteral("First answer"));
    held.held = true;
    m_model->script(held);
    m_model->script(sak::test::textAnswer(QStringLiteral("r2"), QStringLiteral("Second answer")));
    send(QStringLiteral("l1"), QStringLiteral("Clean up"));
    QVERIFY(QTest::qWaitFor([this]() { return m_model->running; }, kWaitMs));
    send(QStringLiteral("l2"), QStringLiteral("Keep the downloads"));
    m_model->answerHeld();
    QVERIFY(waitForCompletions(1));
    // The steer that arrived while the final answer streamed got its own request (D4).
    QCOMPARE(m_model->requests.size(), 2);
    QCOMPARE(m_composer->rounds.at(1).steered, QStringList{QStringLiteral("Keep the downloads")});
    QCOMPARE(completions().size(), 1);
    QCOMPARE(completions().front().terminal, QString(kAiTurnTerminalCompleted));
}

void TestAiAgentSession::steeringTheLastRequestMissed_becomesItsOwnTurn() {
    makeSession();
    sak::test::FakeModelAnswer held =
        sak::test::failureAnswer(httpFailure(503, QStringLiteral("busy")));
    held.held = true;
    m_model->script(held);
    m_model->script(sak::test::textAnswer(QStringLiteral("r2"), QStringLiteral("On it")));
    const AiSendAccepted first = send(QStringLiteral("l1"), QStringLiteral("Clean up"));
    QVERIFY(QTest::qWaitFor([this]() { return m_model->running; }, kWaitMs));
    const AiSendAccepted steer = send(QStringLiteral("l2"), QStringLiteral("Keep the downloads"));
    m_model->answerHeld();  // the turn fails with the steer still waiting
    QVERIFY(waitForCompletions(2));
    QCOMPARE(completions().at(0).turn_id, first.turn_id);
    QCOMPARE(completions().at(0).terminal, QString(kAiTurnTerminalFailed));
    // Never dropped: the steer moved to a turn of its own and ran.
    QCOMPARE(count(QStringLiteral("userMessageTurnChanged")), 1);
    QCOMPARE(m_composer->rounds.size(), 2);
    QCOMPARE(m_composer->rounds.at(1).user_text, QStringLiteral("Keep the downloads"));
    QVERIFY(completions().at(1).turn_id != first.turn_id);
    QCOMPARE(completions().at(1).terminal, QString(kAiTurnTerminalCompleted));
    QVERIFY(m_session->conversation().isMessageAdmitted(*steer.user_message_id));
}

void TestAiAgentSession::withdrawnSteer_neverReachesTheModel() {
    makeSession();
    sak::test::FakeModelAnswer held = sak::test::callsAnswer(
        QStringLiteral("r1"), {{QStringLiteral("inventory"), QStringLiteral("c1")}});
    m_model->script(held);
    m_model->script(sak::test::textAnswer(QStringLiteral("r2"), QStringLiteral("Done")));
    send(QStringLiteral("l1"), QStringLiteral("Check"));
    QVERIFY(QTest::qWaitFor([this]() { return m_tools->isRunning(); }, kWaitMs));
    const AiSendAccepted steer = send(QStringLiteral("l2"), QStringLiteral("never mind"));
    QVERIFY(m_session->withdrawQueued(QStringLiteral("l2"), steer.turn_id));
    QVERIFY(!m_session->withdrawQueued(QStringLiteral("l2"), steer.turn_id));
    m_tools->settleAll(QStringLiteral("ok"));
    QVERIFY(waitForCompletions(1));
    QVERIFY(m_composer->rounds.at(1).steered.isEmpty());
    QCOMPARE(m_session->conversation().item(*steer.user_message_id)->status,
             QString(kAiItemStatusCancelled));
}

// ======================================================================
// The vault: before the first request only, and one finalize on Stop
// ======================================================================

void TestAiAgentSession::stopWhileTheVaultAsks_endsOnceCancelled() {
    makeSession(true);
    send(QStringLiteral("l1"), QStringLiteral("hi"));
    QVERIFY(QTest::qWaitFor([this]() { return m_vault->isAsking(); }, kWaitMs));
    m_session->stop();
    QCOMPARE(m_vault->withdrawn, 1);
    QTest::qWait(50);
    QCOMPARE(count(QStringLiteral("turnCompleted")), 1);
    QCOMPARE(completions().front().terminal, QString(kAiTurnTerminalCancelled));
    QCOMPARE(count(QStringLiteral("sessionStatus")), 2);
    QVERIFY(m_model->requests.isEmpty());
    QVERIFY(!m_session->isRunning());
}

void TestAiAgentSession::vaultIsAskedBeforeTheFirstRequestOnly() {
    makeSession(true);
    m_model->script(sak::test::callsAnswer(QStringLiteral("r1"),
                                           {{QStringLiteral("inventory"), QStringLiteral("c1")}}));
    m_model->script(sak::test::textAnswer(QStringLiteral("r2"), QStringLiteral("Done")));
    send(QStringLiteral("l1"), QStringLiteral("hi"));
    QVERIFY(QTest::qWaitFor([this]() { return m_vault->isAsking(); }, kWaitMs));
    QVERIFY(m_model->requests.isEmpty());  // nothing is sent while the vault is locked
    m_vault->answer(true);
    QVERIFY(QTest::qWaitFor([this]() { return m_tools->isRunning(); }, kWaitMs));
    m_vault->locked = true;  // locked again mid-turn: the continuation never asks
    m_tools->settleAll(QStringLiteral("ok"));
    QVERIFY(waitForCompletions(1));
    QCOMPARE(m_vault->asked, 1);
    QCOMPARE(m_model->requests.size(), 2);
}

void TestAiAgentSession::vaultLeftLocked_failsAsAuth() {
    makeSession(true);
    QSignalSpy rejected(m_session.get(), &AiAgentSession::credentialRejected);
    send(QStringLiteral("l1"), QStringLiteral("hi"));
    QVERIFY(QTest::qWaitFor([this]() { return m_vault->isAsking(); }, kWaitMs));
    m_vault->answer(false, QStringLiteral("The unlock dialog was cancelled."));
    QVERIFY(waitForCompletions(1));
    QCOMPARE(completions().front().error_kind, std::optional<QString>(QStringLiteral("auth")));
    QCOMPARE(rejected.count(), 1);
    QVERIFY(m_model->requests.isEmpty());
}

// ======================================================================
// Stop (D7, D11) and every call's output (D1)
// ======================================================================

void TestAiAgentSession::stopInTheContinuationGap_sendsNothingMore() {
    makeSession();
    m_model->script(sak::test::callsAnswer(QStringLiteral("r1"),
                                           {{QStringLiteral("inventory"), QStringLiteral("c1")}}));
    m_model->script(sak::test::textAnswer(QStringLiteral("r2"), QStringLiteral("never sent")));
    send(QStringLiteral("l1"), QStringLiteral("hi"));
    QVERIFY(QTest::qWaitFor([this]() { return m_tools->isRunning(); }, kWaitMs));
    m_tools->settleAll(QStringLiteral("ok"));  // the continuation is now posted, not sent
    QVERIFY(m_session->isRunning());           // still busy: Stop has something to stop
    m_session->stop();
    QTest::qWait(50);
    QCOMPARE(m_model->requests.size(), 1);
    QCOMPARE(count(QStringLiteral("turnCompleted")), 1);
    QCOMPARE(completions().front().terminal, QString(kAiTurnTerminalCancelled));
    // The settled output is kept for the next request (D1).
    QCOMPARE(m_session->cursor().unsent_outputs.size(), 1);
    QCOMPARE(m_composer->recorded_outputs.size(), 1);
}

void TestAiAgentSession::stopWhileTheModelStreams_keepsThePartialText() {
    makeSession();
    sak::test::FakeModelAnswer held = sak::test::textAnswer(QStringLiteral("r1"),
                                                            QStringLiteral("unused"));
    held.held = true;
    held.deltas.clear();
    m_model->script(held);
    send(QStringLiteral("l1"), QStringLiteral("hi"));
    QVERIFY(QTest::qWaitFor([this]() { return m_model->running; }, kWaitMs));
    m_model->deltaHeld(QStringLiteral("Partial "));
    m_session->stop();
    QCOMPARE(m_model->cancels, 1);
    QCOMPARE(completions().size(), 1);
    QCOMPARE(completions().front().terminal, QString(kAiTurnTerminalCancelled));
    const auto& items = m_session->conversation().items();
    const auto reply = std::find_if(items.cbegin(), items.cend(), [](const AiTranscriptItem& item) {
        return item.kind == kAiItemKindAgentMessage;
    });
    QVERIFY(reply != items.cend());
    QCOMPARE(reply->text, std::optional<QString>(QStringLiteral("Partial ")));
    QCOMPARE(reply->status, QString(kAiItemStatusCompleted));
}

// activeTurnId is the turn as the page sees it, read at every event the session emits: the turn's
// id from its turnStarted up to its turnCompleted, and none from the turnCompleted on. A Stop
// while the reply streams closes the reply inside the turn's finalize, where the loop no longer
// counts as running, before the turnCompleted: the page still has the turn there.
void TestAiAgentSession::activeTurnId_isTheTurnThePageHas_atEveryEvent() {
    makeSession();
    QVERIFY2(m_session->activeTurnId().isEmpty(), "A session that never ran names a turn");
    QList<std::pair<QString, QString>> seen;
    m_session->setEventSink([this, &seen](const AiAgentEvent& event) {
        m_events.append(event);
        seen.append({aiAgentEventType(event), m_session->activeTurnId()});
    });
    sak::test::FakeModelAnswer held = sak::test::textAnswer(QStringLiteral("r1"),
                                                            QStringLiteral("unused"));
    held.held = true;
    held.deltas.clear();
    m_model->script(held);
    const AiSendAccepted accepted = send(QStringLiteral("l1"), QStringLiteral("hi"));
    QVERIFY(!accepted.turn_id.isEmpty());
    QVERIFY(QTest::qWaitFor([this]() { return m_model->running; }, kWaitMs));
    m_model->deltaHeld(QStringLiteral("Partial "));
    QCOMPARE(m_session->activeTurnId(), accepted.turn_id);
    m_session->stop();
    QCOMPARE(completions().size(), 1);
    QVERIFY(seen.size() > 2);
    QCOMPARE(seen.front().first, QStringLiteral("turnStarted"));
    bool ended = false;
    bool closed_in_finalize = false;
    for (const auto& [type, active] : std::as_const(seen)) {
        ended = ended || type == QLatin1String("turnCompleted");
        closed_in_finalize = closed_in_finalize ||
                             (!ended && type == QLatin1String("itemCompleted"));
        const QString page_has = ended ? QString() : accepted.turn_id;
        QVERIFY2(active == page_has,
                 qPrintable(QStringLiteral("At its %1 the session named the turn '%2'; the page "
                                           "has '%3'")
                                .arg(type, active, page_has)));
    }
    QVERIFY2(closed_in_finalize, "The Stop closed no reply before the turn ended");
    QVERIFY2(m_session->activeTurnId().isEmpty(), "The session still names a turn that ended");
}

void TestAiAgentSession::stopDuringTools_carriesEveryOutputToTheNextRequest() {
    makeSession();
    m_model->script(
        sak::test::callsAnswer(QStringLiteral("r1"),
                               {{QStringLiteral("inventory"), QStringLiteral("c1")},
                                {QStringLiteral("run_powershell"), QStringLiteral("c2")}}));
    m_model->script(sak::test::textAnswer(QStringLiteral("r2"), QStringLiteral("next turn")));
    send(QStringLiteral("l1"), QStringLiteral("hi"));
    QVERIFY(QTest::qWaitFor([this]() { return m_tools->isRunning(); }, kWaitMs));
    m_session->stop();
    QCOMPARE(m_tools->stops, 1);
    QCOMPARE(completions().size(), 1);
    QCOMPARE(completions().front().terminal, QString(kAiTurnTerminalCancelled));
    QCOMPARE(m_session->cursor().unsent_outputs.size(), 2);
    send(QStringLiteral("l2"), QStringLiteral("go on"));
    QVERIFY(waitForCompletions(2));
    // The next request answers both calls of the stopped round before anything else (D1).
    const AiRoundInput& next = m_composer->rounds.at(1);
    QCOMPARE(next.previous_response_id, QStringLiteral("r1"));
    QCOMPARE(next.outputs.size(), 2);
    QCOMPARE(next.outputs.at(0).call_id, QStringLiteral("c1"));
    QCOMPARE(next.outputs.at(1).call_id, QStringLiteral("c2"));
    QVERIFY(m_session->cursor().unsent_outputs.isEmpty());
}

// ======================================================================
// errorKind and the key state; the spend cap; retries
// ======================================================================

void TestAiAgentSession::serverError_neverTouchesTheKey() {
    makeSession();
    QSignalSpy rejected(m_session.get(), &AiAgentSession::credentialRejected);
    QSignalSpy offered(m_session.get(), &AiAgentSession::actionOffered);
    m_model->script(sak::test::failureAnswer(httpFailure(500, QStringLiteral("boom"))));
    send(QStringLiteral("l1"), QStringLiteral("hi"));
    QVERIFY(waitForCompletions(1));
    QCOMPARE(completions().front().terminal, QString(kAiTurnTerminalFailed));
    QCOMPARE(completions().front().error_kind, std::optional<QString>(QStringLiteral("server")));
    QCOMPARE(rejected.count(), 0);
    QCOMPARE(offered.count(), 0);
    // The reason names what happened, in plain words first.
    QVERIFY(completions().front().reason->startsWith(aiTurnErrorSentence(AiTurnErrorKind::Server)));
}

void TestAiAgentSession::authFailure_touchesTheKeyAndOffersProviders() {
    makeSession();
    QSignalSpy rejected(m_session.get(), &AiAgentSession::credentialRejected);
    QSignalSpy offered(m_session.get(), &AiAgentSession::actionOffered);
    m_model->script(sak::test::failureAnswer(httpFailure(401, QStringLiteral("bad key"))));
    send(QStringLiteral("l1"), QStringLiteral("hi"));
    QVERIFY(waitForCompletions(1));
    QCOMPARE(completions().front().error_kind, std::optional<QString>(QStringLiteral("auth")));
    QCOMPARE(rejected.count(), 1);
    QCOMPARE(rejected.front().at(0).toString(), QStringLiteral("loop"));
    QCOMPARE(offered.count(), 1);
    QCOMPARE(offered.front().at(0).value<AiSessionAction>(), AiSessionAction::OpenProviders);
}

void TestAiAgentSession::spendCapRefusal_offersRaisingTheCap() {
    makeSession();
    QSignalSpy rejected(m_session.get(), &AiAgentSession::credentialRejected);
    QSignalSpy offered(m_session.get(), &AiAgentSession::actionOffered);
    m_model->script(sak::test::failureAnswer(
        ModelRequestFailure{.stage = ModelRequestFailureStage::SpendCap,
                            .envelope = {},
                            .message = QStringLiteral("Raise the cap or start a new chat")}));
    send(QStringLiteral("l1"), QStringLiteral("hi"));
    QVERIFY(waitForCompletions(1));
    QCOMPARE(completions().front().error_kind, std::optional<QString>(QStringLiteral("spend_cap")));
    QCOMPARE(rejected.count(), 0);
    QCOMPARE(offered.count(), 1);
    QCOMPARE(offered.front().at(0).value<AiSessionAction>(), AiSessionAction::RaiseSpendCap);
}

void TestAiAgentSession::retryIsShownAsTurnRetry() {
    makeSession();
    sak::test::FakeModelAnswer answer = sak::test::textAnswer(QStringLiteral("r1"),
                                                              QStringLiteral("ok"));
    answer.retries = {{2, 3, 1000}};
    m_model->script(answer);
    send(QStringLiteral("l1"), QStringLiteral("hi"));
    QVERIFY(waitForCompletions(1));
    QCOMPARE(count(QStringLiteral("turnRetry")), 1);
    const auto retry = m_session->conversation().lastRetry();
    QVERIFY(retry.has_value());
    QCOMPARE(retry->attempt, qint64{2});
    QCOMPARE(retry->max_attempts, qint64{3});
    QCOMPARE(retry->retry_delay_ms, qint64{1000});
}

// ======================================================================
// Limits and invariants
// ======================================================================

void TestAiAgentSession::toolRoundCap_endsTheTurn() {
    makeSession();
    m_tools->settle_at_once = true;
    for (int round = 0; round < kAiMaxToolRoundsPerTurn + 1; ++round) {
        m_model->script(sak::test::callsAnswer(QStringLiteral("r%1").arg(round),
                                               {{QStringLiteral("inventory"),
                                                 QStringLiteral("c%1").arg(round)}}));
    }
    send(QStringLiteral("l1"), QStringLiteral("loop forever"));
    QVERIFY(waitForCompletions(1));
    QCOMPARE(m_model->requests.size(), kAiMaxToolRoundsPerTurn);
    QCOMPARE(completions().front().terminal, QString(kAiTurnTerminalFailed));
    QVERIFY(completions().front().reason->contains(QString::number(kAiMaxToolRoundsPerTurn)));
    QCOMPARE(m_session->cursor().unsent_outputs.size(), 1);
}

void TestAiAgentSession::outputTheStageMissed_isSettledByTheEngine() {
    makeSession();
    m_model->script(sak::test::callsAnswer(QStringLiteral("r1"),
                                           {{QStringLiteral("inventory"), QStringLiteral("c1")},
                                            {QStringLiteral("inventory"), QStringLiteral("c2")}}));
    m_model->script(sak::test::textAnswer(QStringLiteral("r2"), QStringLiteral("Done")));
    send(QStringLiteral("l1"), QStringLiteral("hi"));
    QVERIFY(QTest::qWaitFor([this]() { return m_tools->isRunning(); }, kWaitMs));
    AiToolRoundResult missing;
    missing.outputs = {{QStringLiteral("c2"), QStringLiteral("ok")}};
    m_tools->finishWith(missing);
    QVERIFY(waitForCompletions(1));
    const QVector<OpenAIFunctionOutput>& sent = m_composer->rounds.at(1).outputs;
    QCOMPARE(sent.size(), 2);
    QCOMPARE(sent.at(0).call_id, QStringLiteral("c1"));
    QVERIFY(sent.at(0).output.startsWith(QStringLiteral("error:")));
    QCOMPARE(sent.at(1).output, QStringLiteral("ok"));
}

void TestAiAgentSession::selectionChangedMidRun_appliesFromTheNextTurn() {
    makeSession();
    m_model->script(sak::test::callsAnswer(QStringLiteral("r1"),
                                           {{QStringLiteral("inventory"), QStringLiteral("c1")}}));
    m_model->script(sak::test::textAnswer(QStringLiteral("r2"), QStringLiteral("Done")));
    m_model->script(sak::test::textAnswer(QStringLiteral("r3"), QStringLiteral("Next")));
    send(QStringLiteral("l1"), QStringLiteral("hi"));
    QVERIFY(QTest::qWaitFor([this]() { return m_tools->isRunning(); }, kWaitMs));
    m_settings.selection.model_id = QStringLiteral("model-2");  // changed while the turn runs
    m_tools->settleAll(QStringLiteral("ok"));
    QVERIFY(waitForCompletions(1));
    QCOMPARE(m_model->requests.at(0).model, QStringLiteral("model-1"));
    QCOMPARE(m_model->requests.at(1).model, QStringLiteral("model-1"));
    send(QStringLiteral("l2"), QStringLiteral("again"));
    QVERIFY(waitForCompletions(2));
    QCOMPARE(m_model->requests.at(2).model, QStringLiteral("model-2"));
}

void TestAiAgentSession::composerRefusal_failsTheTurnAndKeepsTheSteering() {
    makeSession();
    m_composer->refusal = QStringLiteral("This chat's history could not be read.");
    m_settings_refusal.clear();
    send(QStringLiteral("l1"), QStringLiteral("hi"));
    QVERIFY(waitForCompletions(1));
    QCOMPARE(completions().front().terminal, QString(kAiTurnTerminalFailed));
    QCOMPARE(completions().front().reason,
             std::optional<QString>(QStringLiteral("This chat's history could not be read.")));
    QVERIFY(!completions().front().error_kind.has_value());
    QVERIFY(m_model->requests.isEmpty());
}

// ======================================================================
// The output-limit continuation (plan 0.3: one per turn)
// ======================================================================

namespace {

sak::test::FakeModelAnswer cutAnswer(const QString& id, const QString& text) {
    sak::test::FakeModelAnswer answer = sak::test::textAnswer(id, text);
    answer.result->output_limited = true;
    return answer;
}

}  // namespace

void TestAiAgentSession::outputLimitedReply_isContinuedOnce() {
    makeSession();
    m_model->script(cutAnswer(QStringLiteral("r1"), QStringLiteral("The first half")));
    m_model->script(sak::test::textAnswer(QStringLiteral("r2"), QStringLiteral(" and the rest")));
    send(QStringLiteral("l1"), QStringLiteral("Explain the event log"));
    QVERIFY(waitForCompletions(1));
    QCOMPARE(completions().front().terminal, QString(kAiTurnTerminalCompleted));
    QCOMPARE(m_model->requests.size(), 2);
    // The engine alone opts in to a reply cut short, on every request it sends.
    QVERIFY(m_model->requests.at(0).accept_output_limited);
    QVERIFY(m_model->requests.at(1).accept_output_limited);
    QVERIFY(!m_composer->rounds.at(0).output_continuation);
    QVERIFY(m_composer->rounds.at(1).output_continuation);
    QCOMPARE(m_composer->rounds.at(1).previous_response_id, QStringLiteral("r1"));
    QCOMPARE(count(QStringLiteral("backendNotice")), 1);
}

void TestAiAgentSession::secondOutputLimit_failsTheTurn() {
    makeSession();
    m_model->script(cutAnswer(QStringLiteral("r1"), QStringLiteral("part one")));
    m_model->script(cutAnswer(QStringLiteral("r2"), QStringLiteral("part two")));
    m_model->script(sak::test::textAnswer(QStringLiteral("r3"), QStringLiteral("never asked")));
    send(QStringLiteral("l1"), QStringLiteral("Write it all"));
    QVERIFY(waitForCompletions(1));
    QCOMPARE(m_model->requests.size(), 2);
    QCOMPARE(completions().front().terminal, QString(kAiTurnTerminalFailed));
    QVERIFY(completions().front().reason.has_value());
    QVERIFY(!completions().front().error_kind.has_value());
}

void TestAiAgentSession::outputLimitedReplyCalls_neverRun() {
    makeSession();
    sak::test::FakeModelAnswer cut = sak::test::callsAnswer(
        QStringLiteral("r1"), {{QStringLiteral("run_powershell"), QStringLiteral("c1")}});
    cut.result->output_limited = true;  // a wire that left a call in a cut reply
    m_model->script(cut);
    m_model->script(sak::test::textAnswer(QStringLiteral("r2"), QStringLiteral("Done")));
    send(QStringLiteral("l1"), QStringLiteral("hi"));
    QVERIFY(waitForCompletions(1));
    QVERIFY(m_tools->rounds.isEmpty());
    QCOMPARE(m_model->requests.size(), 2);
    QVERIFY(m_composer->rounds.at(1).outputs.isEmpty());
}

void TestAiAgentSession::approvalsAndQuestions_refusePlainly() {
    makeSession();
    const auto decided = m_session->decideApproval(QStringLiteral("nope"),
                                                   QString(kAiApprovalChoiceAllowOnce),
                                                   QString());
    QVERIFY(!decided);
    QCOMPARE(decided.error(), aiApprovalErrorText(AiApprovalError::UnknownApproval));
    QVERIFY(!m_session->answerQuestion(QStringLiteral("q1"), {}));
    QVERIFY(!m_session->clarifyQuestion(QStringLiteral("q1"), QStringLiteral("which")));
    QVERIFY(!m_session->cancelQuestion(QStringLiteral("q1")));
    QVERIFY(m_events.isEmpty());
}

// ======================================================================
// The host's pre-round (ai_host_call.h) and the turn's own message admitted
// ======================================================================

namespace {

AiHostCall hostCall(const QString& call_id, AiHostCallDelivery delivery) {
    // H5: a host note is an attached workflow's own call (the session refuses any other shape).
    if (delivery == AiHostCallDelivery::HostNote) {
        return aiAttachedWorkflowHostCall(call_id, QStringLiteral("disk-cleanup"));
    }
    return AiHostCall{
        .call = {call_id, QStringLiteral("run_workflow"), QStringLiteral("{\"intent\":\"x\"}")},
        .delivery = delivery,
        .lead_in = AiHostCallLeadIn::None,
    };
}

}  // namespace

std::expected<AiSendAccepted, QString> TestAiAgentSession::sendWithPreRound(
    const QVector<AiHostCall>& pre_round) {
    return m_session->sendMessage({
        .local_id = QStringLiteral("l1"),
        .text = QStringLiteral("Clean up"),
        .pre_round = pre_round,
        .display_text = {},
        .attachment_ids = {},
    });
}

void TestAiAgentSession::hostNoteNeverEntersTheChain() {
    makeSession();
    m_tools->settle_at_once = true;
    m_model->script(sak::test::textAnswer(QStringLiteral("r1"), QStringLiteral("Done")));
    QVERIFY(sendWithPreRound({hostCall(QStringLiteral("h1"), AiHostCallDelivery::HostNote)}));
    QVERIFY(waitForCompletions(1));
    QCOMPARE(completions().front().terminal, QString(kAiTurnTerminalCompleted));
    // Judged and run by the tool stage, as the user's own words started it.
    QCOMPARE(m_tools->rounds.size(), qsizetype{1});
    QCOMPARE(m_tools->rounds.front().calls.front().call_id, QStringLiteral("h1"));
    QVERIFY(m_tools->rounds.front().user_input_admitted);
    // A framed note in the first request, never a function output.
    const AiRoundInput& first = m_composer->rounds.front();
    QCOMPARE(first.host_notes.size(), qsizetype{1});
    QCOMPARE(first.host_notes.front().call_id, QStringLiteral("h1"));
    QCOMPARE(first.host_notes.front().output, QStringLiteral("ok"));
    QCOMPARE(first.host_notes.front().lead_in, AiHostCallLeadIn::AttachedWorkflow);
    QVERIFY(first.outputs.isEmpty());
    QVERIFY(m_session->cursor().unsent_outputs.isEmpty());
}

void TestAiAgentSession::aResumedCallIsSettledOnce() {
    makeSession();
    AiRestoredSession restored;
    restored.cursor.unsent_outputs = {{QStringLiteral("c9"), QStringLiteral("settled before")}};
    // H5/H6: a resumed call comes from the session's own pending list (restore, then Resume),
    // never from a message's pre-round.
    restored.pending_calls = {
        hostCall(QStringLiteral("c9"), AiHostCallDelivery::FunctionOutput).call,
        hostCall(QStringLiteral("c10"), AiHostCallDelivery::FunctionOutput).call};
    QVERIFY(m_session->restore(std::move(restored)));
    m_tools->settle_at_once = true;
    m_model->script(sak::test::textAnswer(QStringLiteral("r1"), QStringLiteral("Done")));
    QVERIFY(m_session->resume());
    QVERIFY(waitForCompletions(1));
    // c9 was settled already: never run again, never sent twice; c10 joins it in the chain.
    QCOMPARE(m_tools->rounds.size(), qsizetype{1});
    QCOMPARE(m_tools->rounds.front().calls.size(), qsizetype{1});
    QCOMPARE(m_tools->rounds.front().calls.front().call_id, QStringLiteral("c10"));
    const QVector<OpenAIFunctionOutput>& sent = m_composer->rounds.front().outputs;
    QCOMPARE(sent.size(), qsizetype{2});
    QCOMPARE(sent.at(0).call_id, QStringLiteral("c9"));
    QCOMPARE(sent.at(0).output, QStringLiteral("settled before"));
    QCOMPARE(sent.at(1).call_id, QStringLiteral("c10"));
    QVERIFY(m_composer->rounds.front().host_notes.isEmpty());
}

void TestAiAgentSession::stopInThePreRound_endsOnce() {
    makeSession();
    QVERIFY(sendWithPreRound({hostCall(QStringLiteral("h1"), AiHostCallDelivery::HostNote)}));
    QVERIFY(QTest::qWaitFor([this]() { return m_tools->isRunning(); }, kWaitMs));
    m_session->stop();
    QVERIFY(waitForCompletions(1));
    QCOMPARE(completions().front().terminal, QString(kAiTurnTerminalCancelled));
    QCOMPARE(m_tools->stops, 1);
    QVERIFY(m_model->requests.isEmpty());
    QTest::qWait(kSettleMs);
    QCOMPARE(count(QStringLiteral("turnCompleted")), 1);
}

void TestAiAgentSession::stopBeforeThePreRoundStarts_handsItBack() {
    makeSession();
    // H5/H6: the waiting model call is the restored chat's own; the message brings the attached
    // workflow, and the turn's pre-round is both (the resumed call first).
    AiRestoredSession restored;
    restored.pending_calls = {
        hostCall(QStringLiteral("c1"), AiHostCallDelivery::FunctionOutput).call};
    QVERIFY(m_session->restore(std::move(restored)));
    QList<AiTurnOutcome> finished;
    connect(m_session.get(),
            &AiAgentSession::turnFinished,
            this,
            [&finished](const AiTurnOutcome& outcome) { finished.append(outcome); });
    QVERIFY(sendWithPreRound({hostCall(QStringLiteral("h1"), AiHostCallDelivery::HostNote)}));
    m_session->stop();  // before the posted pre-round began
    QVERIFY(waitForCompletions(1));
    QCOMPARE(completions().front().terminal, QString(kAiTurnTerminalCancelled));
    // Never entered the stage: nothing ran or was settled, and the waiting model call is handed
    // back to stay pending (the attached workflow's note ends with the turn).
    QVERIFY(m_tools->rounds.isEmpty());
    QVERIFY(m_session->cursor().unsent_outputs.isEmpty());
    QCOMPARE(finished.size(), 1);
    const AiTurnOutcome& outcome = finished.front();
    QCOMPARE(outcome.unrun_pre_round.size(), qsizetype{1});
    QCOMPARE(outcome.unrun_pre_round.front().call.call_id, QStringLiteral("c1"));
    QTest::qWait(kSettleMs);
    QCOMPARE(count(QStringLiteral("turnCompleted")), 1);
}

void TestAiAgentSession::aRefusedTurnHandsItsPreRoundBack() {
    makeSession();
    // H5/H6: the waiting call is the restored chat's own, resumed (never a message's pre-round).
    AiRestoredSession restored;
    restored.pending_calls = {
        hostCall(QStringLiteral("c1"), AiHostCallDelivery::FunctionOutput).call};
    QVERIFY(m_session->restore(std::move(restored)));
    m_refuse_after_first_take = true;  // the session's check passes, the turn's own take refuses
    QList<AiTurnOutcome> finished;
    connect(m_session.get(),
            &AiAgentSession::turnFinished,
            this,
            [&finished](const AiTurnOutcome& outcome) { finished.append(outcome); });
    QVERIFY(m_session->resume());
    QVERIFY(waitForCompletions(1));
    QCOMPARE(completions().front().terminal, QString(kAiTurnTerminalFailed));
    QVERIFY(m_tools->rounds.isEmpty());
    QVERIFY(m_session->cursor().unsent_outputs.isEmpty());
    QCOMPARE(finished.size(), 1);
    const AiTurnOutcome& outcome = finished.front();
    QCOMPARE(outcome.unrun_pre_round.size(), qsizetype{1});
    QCOMPARE(outcome.unrun_pre_round.front().call.call_id, QStringLiteral("c1"));
}

void TestAiAgentSession::aRefusedHostNoteStillRunsTheTurn() {
    makeSession();
    m_model->script(sak::test::textAnswer(QStringLiteral("r1"), QStringLiteral("Done")));
    QVERIFY(sendWithPreRound({hostCall(QStringLiteral("h1"), AiHostCallDelivery::HostNote)}));
    QVERIFY(QTest::qWaitFor([this]() { return m_tools->isRunning(); }, kWaitMs));
    m_tools->settleAll(QStringLiteral("error: refused: workflows are off in this mode"));
    QVERIFY(waitForCompletions(1));
    QCOMPARE(completions().front().terminal, QString(kAiTurnTerminalCompleted));
    // The note says why, and the model is asked anyway.
    QCOMPARE(m_model->requests.size(), qsizetype{1});
    QVERIFY(
        m_composer->rounds.front().host_notes.front().output.contains(QStringLiteral("refused")));
}

void TestAiAgentSession::aPreRoundIsRefusedWhileATurnRuns() {
    makeSession();
    sak::test::FakeModelAnswer held = sak::test::textAnswer(QStringLiteral("r1"),
                                                            QStringLiteral("A"));
    held.held = true;
    m_model->script(held);
    send(QStringLiteral("l0"), QStringLiteral("First"));
    QVERIFY(QTest::qWaitFor([this]() { return m_model->running; }, kWaitMs));
    QVERIFY(!sendWithPreRound({hostCall(QStringLiteral("h1"), AiHostCallDelivery::HostNote)}));
    m_model->answerHeld();
    QVERIFY(waitForCompletions(1));
    QVERIFY(m_tools->rounds.isEmpty());
}

void TestAiAgentSession::aTurnsOwnMessageIsAdmitted_withTheAcceptedId() {
    makeSession();
    m_model->script(sak::test::textAnswer(QStringLiteral("r1"), QStringLiteral("Hello")));
    const AiSendAccepted accepted = send(QStringLiteral("l1"), QStringLiteral("Hi"));
    QVERIFY(waitForCompletions(1));
    QCOMPARE(count(QStringLiteral("messageAdmitted")), 1);
    for (const AiAgentEvent& event : m_events) {
        if (const auto* admitted = std::get_if<AiMessageAdmittedEvent>(&event)) {
            QCOMPARE(std::optional<QString>(admitted->user_message_id), accepted.user_message_id);
        }
    }
}

// A stopped command can take seconds to settle (its grace); a second Stop meanwhile is a no-op:
// the stage is stopped once and the turn ends exactly once.
void TestAiAgentSession::aSecondStopWhileACommandSettles_endsOnce() {
    makeSession();
    m_tools->hold_stop = true;
    m_model->script(sak::test::callsAnswer(
        QStringLiteral("r1"), {{QStringLiteral("c1"), QStringLiteral("run_powershell")}}));
    send(QStringLiteral("l1"), QStringLiteral("Clean up"));
    QVERIFY(QTest::qWaitFor([this]() { return m_tools->isRunning(); }, kWaitMs));
    m_session->stop();
    QTest::qWait(kSecondStopGapMs);
    m_session->stop();
    QCOMPARE(m_tools->stops, 1);
    QCOMPARE(count(QStringLiteral("turnCompleted")), 0);
    m_tools->settleStopped();
    QVERIFY(waitForCompletions(1));
    QCOMPARE(completions().front().terminal, QString(kAiTurnTerminalCancelled));
    QTest::qWait(kSettleMs);
    QCOMPARE(count(QStringLiteral("turnCompleted")), 1);
    QCOMPARE(m_tools->stops, 1);
}

// ======================================================================
// Attachments: ids only, each with its message
// ======================================================================

std::expected<AiSendAccepted, QString> TestAiAgentSession::sendWithAttachments(
    const QString& local_id, const QString& text, const QStringList& ids) {
    return m_session->sendMessage(AiSendRequest{
        .local_id = local_id,
        .text = text,
        .pre_round = {},
        .display_text = {},
        .attachment_ids = ids,
    });
}

void TestAiAgentSession::attachmentIds_goWithTheirMessage() {
    m_held_attachments = {QStringLiteral("a1"), QStringLiteral("a2")};
    makeSession();
    m_model->script(sak::test::callsAnswer(QStringLiteral("r1"),
                                           {{QStringLiteral("inventory"), QStringLiteral("c1")}}));
    m_model->script(sak::test::textAnswer(QStringLiteral("r2"), QStringLiteral("Done")));
    QVERIFY(sendWithAttachments(
        QStringLiteral("l1"), QStringLiteral("Read the log"), {QStringLiteral("a1")}));
    QVERIFY(QTest::qWaitFor([this]() { return m_tools->isRunning(); }, kWaitMs));
    const auto steered = sendWithAttachments(QStringLiteral("l2"),
                                             QStringLiteral("And this picture"),
                                             {QStringLiteral("a2")});
    QVERIFY2(steered, qPrintable(steered ? QString() : steered.error()));
    QCOMPARE(steered->disposition, QStringLiteral("steered"));
    m_tools->settleAll(QStringLiteral("{\"ok\":true}"));
    QVERIFY(waitForCompletions(1));
    QCOMPARE(m_composer->rounds.size(), 2);
    // Round 0 carries the turn's own message's ids; the steer's arrive with the steer.
    QCOMPARE(m_composer->rounds.at(0).attachment_ids, QStringList{QStringLiteral("a1")});
    QCOMPARE(m_composer->rounds.at(1).steered, QStringList{QStringLiteral("And this picture")});
    QCOMPARE(m_composer->rounds.at(1).attachment_ids, QStringList{QStringLiteral("a2")});
}

void TestAiAgentSession::unknownAttachmentId_refusesTheSend() {
    m_held_attachments = {QStringLiteral("a1")};
    makeSession();
    const auto refused = sendWithAttachments(QStringLiteral("l1"),
                                             QStringLiteral("Read these"),
                                             {QStringLiteral("a1"), QStringLiteral("x9")});
    QVERIFY(!refused);
    QVERIFY(refused.error().contains(QStringLiteral("x9")));
    // Refused before anything was shown, recorded or sent.
    QVERIFY(m_events.isEmpty());
    QTest::qWait(kSettleMs);
    QVERIFY(m_composer->rounds.isEmpty());
    QVERIFY(m_model->requests.isEmpty());
}

QTEST_GUILESS_MAIN(TestAiAgentSession)
#include "test_ai_agent_session.moc"
