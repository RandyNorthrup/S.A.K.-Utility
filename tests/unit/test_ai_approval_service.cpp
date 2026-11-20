// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

// AiApprovalService, the harness's one asynchronous approval service: request and decide, the
// re-judge with the mode of the moment, only an offered choice approves, cancel and cancelAll
// settle each approval exactly once (also from inside a slot), no "always" choice for commands,
// and the pending limit; high-stakes questions answered only by the native dialog (D-C27), and a
// decision accepted once per pending id. Nothing here waits: every signal is a direct connection,
// and the native presenter is a fake that records what it was shown.

#include "sak/ai/ai_harness_constants.h"
#include "sak/ai/approval/ai_approval_service.h"

#include <QCryptographicHash>
#include <QHash>
#include <QSet>
#include <QtTest/QtTest>

using namespace sak::ai;

namespace {

/// The context the service reads, changed by the test between request and decide.
struct FakeSession {
    AiApprovalContext context{.mode = AiAccessMode::AssistedFullAccess,
                              .unattended_confirmed = true,
                              .lease_manager_available = true};
};

AiApprovalRequest commandRequest(const QString& item_id) {
    AiApprovalRequest request;
    request.item_id = item_id;
    request.raw_args = QStringLiteral("{\"command\":\"Restart-Service spooler\"}");
    request.turn_id = QStringLiteral("t1");
    request.subject.kind = QStringLiteral("command");
    request.subject.command = QStringLiteral("Restart-Service spooler");
    request.query.tool_name = QStringLiteral("run_powershell");
    request.query.tool_class = AiToolClass::Shell;
    request.query.policy_decision.allowed = true;
    request.query.policy_decision.risky_change = true;
    request.query.policy_decision.requires_lease = true;
    return request;
}

AiApprovalRequest catastrophicRequest(const QString& item_id) {
    AiApprovalRequest request = commandRequest(item_id);
    request.query.policy_decision.allowed = false;
    request.query.policy_decision.catastrophic_change = true;
    request.query.policy_decision.reason = QStringLiteral(
        "Catastrophic operation blocked: an explicit human confirmation is required");
    return request;
}

/// A command the indirection classifier flags (a script block run through the call operator).
constexpr QLatin1StringView kIndirectCommand{"$probe = { Get-Service }; & $probe"};

/// commandRequest() as the command family reads kIndirectCommand: obfuscated, with its text.
AiApprovalRequest indirectRequest(const QString& item_id) {
    AiApprovalRequest request = commandRequest(item_id);
    request.query.obfuscated = true;
    request.query.command_text = QString(kIndirectCommand);
    return request;
}

/// The provenance a pinned built-in step running @p command carries, against @p manifest_sha256.
AiCommandProvenance provenanceOf(const QString& command, const QString& manifest_sha256) {
    return AiCommandProvenance{
        .built_in_pinned = true,
        .manifest_sha256 = manifest_sha256,
        .command_sha256 = QString::fromLatin1(
            QCryptographicHash::hash(command.toUtf8(), QCryptographicHash::Sha256).toHex()),
    };
}

/// Every settlement the service emitted, by approval id.
class Recorder {
public:
    explicit Recorder(AiApprovalService* service) {
        QObject::connect(service,
                         &AiApprovalService::approvalSettled,
                         [this](const AiApprovalOutcome& outcome) {
                             ++m_settles[outcome.approval_id];
                             m_last = outcome;
                         });
        QObject::connect(service,
                         &AiApprovalService::approvalRequested,
                         [this](const AiApprovalRequestedEvent& event) {
                             m_requested.append(event);
                         });
    }

    [[nodiscard]] int settles(const QString& approval_id) const {
        return m_settles.value(approval_id, 0);
    }
    [[nodiscard]] int totalSettles() const {
        int total = 0;
        for (const int count : m_settles) {
            total += count;
        }
        return total;
    }
    [[nodiscard]] const AiApprovalOutcome& last() const { return m_last; }
    [[nodiscard]] const QList<AiApprovalRequestedEvent>& requested() const { return m_requested; }

private:
    QHash<QString, int> m_settles;
    AiApprovalOutcome m_last;
    QList<AiApprovalRequestedEvent> m_requested;
};

/// The host's native dialog, as a recorder: what was presented and what was withdrawn.
class FakePresenter final : public IAiNativeConfirmPresenter {
public:
    void present(const AiNativeConfirmRequest& request) override { presented.append(request); }
    void withdraw(const QString& approval_id) override { withdrawn.append(approval_id); }

    QList<AiNativeConfirmRequest> presented;
    QStringList withdrawn;
};

struct Fixture {
    Fixture() : service([this]() { return session.context; }) {
        service.setIdGenerator([this]() { return QStringLiteral("ap%1").arg(++next_id); });
        service.setNativePresenter(&presenter);
    }

    FakeSession session;
    int next_id{0};
    FakePresenter presenter;
    AiApprovalService service;
};

AiApprovalRequest elevationRequest(const QString& item_id) {
    AiApprovalRequest request = commandRequest(item_id);
    request.query.needs_elevation = true;
    return request;
}

bool offersChoice(const AiApprovalRequestedEvent& event, QLatin1StringView choice_id) {
    for (const AiApprovalChoice& choice : event.available_choices) {
        if (choice.choice_id == choice_id) {
            return true;
        }
    }
    return false;
}

}  // namespace

class AiApprovalServiceTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void askRegistersACardAndEmitsIt();
    void allowAndDenyNeedNoCard();
    void allowOnceApproves();
    void rejectRefusesWithTheFeedback();
    void decideRejudgesAfterAModeChangeToChat();
    void decideRejudgesCatastrophicIntoUnattended();
    void decideRejudgesIntoUnattendedStillNeedsTheChoice();
    void unofferedChoiceRefused();
    void unknownApprovalChangesNothing();
    void catastrophicApprovalIsTheHumanConfirmation();
    void noAlwaysChoiceForCommands();
    void cancelSettlesOnce();
    void cancelAllSettlesEachExactlyOnce();
    void cancelAllFromASlotSettlesNothingTwice();
    void pendingLimitRefusesMore();
    void pendingRequestsKeepRequestOrder();
    void webDecideOnHighStakesRefused();
    void uacBoundCallIsHighStakes();
    void highStakesWithoutPresenterRefused();
    void sessionConfirmationsAreNativeOnly();
    void replayedOrUnknownIdRefused();
    void doubleDecideRefused();
    void cancelWithdrawsTheNativeQuestion();
    void settledIdsAreBounded();
    void errorTextsAreUnique();
    void aPinnedBuiltInStepIsJudgedAgainstTheBuildsPin();
    void aQueryWithoutAnHonoredPinKeepsItsObfuscationCheck();
};

void AiApprovalServiceTests::askRegistersACardAndEmitsIt() {
    Fixture fixture;
    Recorder recorder(&fixture.service);
    const AiApprovalTicket ticket = fixture.service.request(commandRequest(QStringLiteral("c1")));
    QCOMPARE(ticket.judgement.verdict, AiPermissionVerdict::Ask);
    QCOMPARE(ticket.approval_id, QStringLiteral("ap1"));
    QCOMPARE(fixture.service.pendingCount(), 1);
    QCOMPARE(recorder.requested().size(), 1);
    const AiApprovalRequestedEvent& event = recorder.requested().constFirst();
    QCOMPARE(event.approval_id, QStringLiteral("ap1"));
    QCOMPARE(event.item_id, QStringLiteral("c1"));
    QCOMPARE(event.tool_name, QStringLiteral("run_powershell"));
    QCOMPARE(event.requirement_id.approval_id, QStringLiteral("ap1"));
    QCOMPARE(event.requirement_id.source_index, 0);
    QCOMPARE(event.turn_id.value_or(QString()), QStringLiteral("t1"));
    QVERIFY(event.available_choices == ticket.judgement.choices);
    QVERIFY(!event.is_judge_escalated);
    QCOMPARE(recorder.totalSettles(), 0);
}

void AiApprovalServiceTests::allowAndDenyNeedNoCard() {
    Fixture fixture;
    Recorder recorder(&fixture.service);
    fixture.session.context.mode = AiAccessMode::UnattendedFullAccess;
    const AiApprovalTicket allowed = fixture.service.request(commandRequest(QStringLiteral("c1")));
    QCOMPARE(allowed.judgement.verdict, AiPermissionVerdict::Allow);
    QVERIFY(allowed.approval_id.isEmpty());
    fixture.session.context.mode = AiAccessMode::ChatAndResearch;
    const AiApprovalTicket denied = fixture.service.request(commandRequest(QStringLiteral("c2")));
    QCOMPARE(denied.judgement.verdict, AiPermissionVerdict::Deny);
    QVERIFY(denied.approval_id.isEmpty());
    QCOMPARE(fixture.service.pendingCount(), 0);
    QVERIFY(recorder.requested().isEmpty());
    QCOMPARE(recorder.totalSettles(), 0);
}

void AiApprovalServiceTests::allowOnceApproves() {
    Fixture fixture;
    Recorder recorder(&fixture.service);
    const QString id = fixture.service.request(commandRequest(QStringLiteral("c1"))).approval_id;
    const auto outcome = fixture.service.decide(id, QString(kAiApprovalChoiceAllowOnce), QString());
    QVERIFY(outcome.has_value());
    QVERIFY(outcome->approved);
    QVERIFY(!outcome->human_confirmed);
    QVERIFY(outcome->reason.isEmpty());
    QCOMPARE(outcome->resolved.decision, QString(kAiApprovalDecisionApproved));
    QCOMPARE(outcome->resolved.resolved_by, QStringLiteral("user"));
    QCOMPARE(recorder.settles(id), 1);
    QCOMPARE(fixture.service.pendingCount(), 0);
}

void AiApprovalServiceTests::rejectRefusesWithTheFeedback() {
    Fixture fixture;
    const QString id = fixture.service.request(commandRequest(QStringLiteral("c1"))).approval_id;
    const auto outcome = fixture.service.decide(id,
                                                QString(kAiApprovalChoiceAbort),
                                                QStringLiteral("Not on this customer's PC"));
    QVERIFY(outcome.has_value());
    QVERIFY(!outcome->approved);
    QCOMPARE(outcome->reason, QStringLiteral("Not on this customer's PC"));
    QCOMPARE(outcome->resolved.decision, QString(kAiApprovalDecisionAbort));
}

void AiApprovalServiceTests::decideRejudgesAfterAModeChangeToChat() {
    Fixture fixture;
    const QString id = fixture.service.request(commandRequest(QStringLiteral("c1"))).approval_id;
    QVERIFY(!id.isEmpty());
    // The user switched to Chat while the card waited: the approval no longer runs anything.
    fixture.session.context.mode = AiAccessMode::ChatAndResearch;
    const auto outcome = fixture.service.decide(id, QString(kAiApprovalChoiceAllowOnce), QString());
    QVERIFY(outcome.has_value());
    QVERIFY(!outcome->approved);
    QCOMPARE(outcome->reason, QStringLiteral("Local execution disabled"));
}

void AiApprovalServiceTests::decideRejudgesCatastrophicIntoUnattended() {
    Fixture fixture;
    const QString id =
        fixture.service.request(catastrophicRequest(QStringLiteral("c1"))).approval_id;
    QVERIFY(!id.isEmpty());
    fixture.session.context.mode = AiAccessMode::UnattendedFullAccess;
    const auto outcome = fixture.service.decide(
        id, QString(kAiApprovalChoiceAllowOnce), QString(), AiApprovalChannel::Native);
    QVERIFY(outcome.has_value());
    QVERIFY(!outcome->approved);
    QVERIFY(!outcome->human_confirmed);
    QCOMPARE(outcome->reason,
             QStringLiteral("refused in Unattended; switch to Assisted to run this"));
}

void AiApprovalServiceTests::decideRejudgesIntoUnattendedStillNeedsTheChoice() {
    Fixture fixture;
    const QString first = fixture.service.request(commandRequest(QStringLiteral("c1"))).approval_id;
    const QString second =
        fixture.service.request(commandRequest(QStringLiteral("c2"))).approval_id;
    fixture.session.context.mode = AiAccessMode::UnattendedFullAccess;
    const auto approved =
        fixture.service.decide(first, QString(kAiApprovalChoiceAllowOnce), QString());
    QVERIFY(approved.has_value() && approved->approved);
    const auto rejected =
        fixture.service.decide(second, QString(kAiApprovalChoiceAbort), QString());
    QVERIFY(rejected.has_value() && !rejected->approved);
}

void AiApprovalServiceTests::unofferedChoiceRefused() {
    Fixture fixture;
    Recorder recorder(&fixture.service);
    const QString id = fixture.service.request(commandRequest(QStringLiteral("c1"))).approval_id;
    for (const QString& choice :
         {QString(kAiApprovalChoiceAllowSession), QStringLiteral("approve"), QString()}) {
        const QString next =
            fixture.service.request(commandRequest(QStringLiteral("c-") + choice)).approval_id;
        const auto outcome = fixture.service.decide(next, choice, QString());
        QVERIFY(!outcome.has_value());
        QCOMPARE(outcome.error(), AiApprovalError::ChoiceNotOffered);
        QCOMPARE(recorder.settles(next), 1);
        QVERIFY(!recorder.last().approved);
        QCOMPARE(recorder.last().reason, aiApprovalErrorText(AiApprovalError::ChoiceNotOffered));
    }
    QCOMPARE(fixture.service.pendingCount(), 1);
    QCOMPARE(recorder.settles(id), 0);
}

void AiApprovalServiceTests::unknownApprovalChangesNothing() {
    Fixture fixture;
    Recorder recorder(&fixture.service);
    const QString id = fixture.service.request(commandRequest(QStringLiteral("c1"))).approval_id;
    const auto outcome = fixture.service.decide(QStringLiteral("ap-unknown"),
                                                QString(kAiApprovalChoiceAllowOnce),
                                                QString());
    QVERIFY(!outcome.has_value());
    QCOMPARE(outcome.error(), AiApprovalError::UnknownApproval);
    QCOMPARE(recorder.totalSettles(), 0);
    QCOMPARE(fixture.service.pendingCount(), 1);
    QVERIFY(fixture.service.decide(id, QString(kAiApprovalChoiceAllowOnce), QString()).has_value());
    QCOMPARE(fixture.service.decide(id, QString(kAiApprovalChoiceAllowOnce), QString()).error(),
             AiApprovalError::AlreadySettled);
    QCOMPARE(recorder.settles(id), 1);
    QVERIFY(aiApprovalErrorText(AiApprovalError::UnknownApproval) !=
            aiApprovalErrorText(AiApprovalError::ChoiceNotOffered));
}

void AiApprovalServiceTests::catastrophicApprovalIsTheHumanConfirmation() {
    Fixture fixture;
    Recorder recorder(&fixture.service);
    const AiApprovalTicket ticket =
        fixture.service.request(catastrophicRequest(QStringLiteral("c1")));
    QVERIFY(ticket.judgement.catastrophic);
    QVERIFY(recorder.requested().constFirst().is_judge_escalated);
    QVERIFY(recorder.requested().constFirst().note.has_value());
    const auto outcome = fixture.service.decide(ticket.approval_id,
                                                QString(kAiApprovalChoiceAllowOnce),
                                                QString(),
                                                AiApprovalChannel::Native);
    QVERIFY(outcome.has_value());
    QVERIFY(outcome->approved);
    QVERIFY(outcome->human_confirmed);
}

void AiApprovalServiceTests::noAlwaysChoiceForCommands() {
    Fixture fixture;
    Recorder recorder(&fixture.service);
    (void)fixture.service.request(commandRequest(QStringLiteral("c1")));
    (void)fixture.service.request(catastrophicRequest(QStringLiteral("c2")));
    AiApprovalRequest edit = commandRequest(QStringLiteral("c3"));
    edit.query.tool_name = QStringLiteral("sak_package_manager");
    edit.query.tool_class = AiToolClass::Edit;
    (void)fixture.service.request(edit);
    QCOMPARE(recorder.requested().size(), 3);
    for (const AiApprovalRequestedEvent& event : recorder.requested()) {
        QVERIFY2(!offersChoice(event, kAiApprovalChoiceAllowSession), qPrintable(event.item_id));
        QVERIFY(offersChoice(event, kAiApprovalChoiceAllowOnce));
        QVERIFY(offersChoice(event, kAiApprovalChoiceAbort));
    }
    QVERIFY(fixture.service.readSessionRules().isEmpty());
}

void AiApprovalServiceTests::cancelSettlesOnce() {
    Fixture fixture;
    Recorder recorder(&fixture.service);
    const QString id = fixture.service.request(commandRequest(QStringLiteral("c1"))).approval_id;
    QVERIFY(fixture.service.cancel(id, QStringLiteral("the user stopped the turn")));
    QVERIFY(!fixture.service.cancel(id, QStringLiteral("again")));
    QCOMPARE(recorder.settles(id), 1);
    QVERIFY(recorder.last().cancelled);
    QVERIFY(!recorder.last().approved);
    QCOMPARE(recorder.last().reason, QStringLiteral("the user stopped the turn"));
    QCOMPARE(fixture.service.decide(id, QString(kAiApprovalChoiceAllowOnce), QString()).error(),
             AiApprovalError::AlreadySettled);
}

void AiApprovalServiceTests::cancelAllSettlesEachExactlyOnce() {
    Fixture fixture;
    Recorder recorder(&fixture.service);
    QStringList ids;
    for (const char* item : {"c1", "c2", "c3"}) {
        ids.append(fixture.service.request(commandRequest(QString::fromLatin1(item))).approval_id);
    }
    QCOMPARE(fixture.service.cancelAll(QStringLiteral("new chat")), 3);
    QCOMPARE(fixture.service.cancelAll(QStringLiteral("new chat")), 0);
    for (const QString& id : ids) {
        QCOMPARE(recorder.settles(id), 1);
        QCOMPARE(fixture.service.decide(id, QString(kAiApprovalChoiceAllowOnce), QString()).error(),
                 AiApprovalError::AlreadySettled);
        QVERIFY(!fixture.service.cancel(id, QString()));
    }
    QCOMPARE(recorder.totalSettles(), 3);
    QCOMPARE(fixture.service.pendingCount(), 0);
}

void AiApprovalServiceTests::cancelAllFromASlotSettlesNothingTwice() {
    Fixture fixture;
    Recorder recorder(&fixture.service);
    QStringList ids;
    for (const char* item : {"c1", "c2", "c3"}) {
        ids.append(fixture.service.request(commandRequest(QString::fromLatin1(item))).approval_id);
    }
    // A slot that answers, cancels and cancels everything again while cancelAll is emitting.
    QObject::connect(&fixture.service,
                     &AiApprovalService::approvalSettled,
                     &fixture.service,
                     [&fixture, &ids](const AiApprovalOutcome&) {
                         (void)fixture.service.cancelAll(QStringLiteral("re-entered"));
                         for (const QString& id : ids) {
                             (void)fixture.service.decide(id,
                                                          QString(kAiApprovalChoiceAllowOnce),
                                                          QString());
                             (void)fixture.service.cancel(id, QString());
                         }
                     });
    QCOMPARE(fixture.service.cancelAll(QStringLiteral("closing")), 3);
    for (const QString& id : ids) {
        QCOMPARE(recorder.settles(id), 1);
    }
    QCOMPARE(recorder.totalSettles(), 3);
}

void AiApprovalServiceTests::pendingLimitRefusesMore() {
    Fixture fixture;
    for (qsizetype index = 0; index < kAiMaxPendingApprovals; ++index) {
        const AiApprovalTicket ticket =
            fixture.service.request(commandRequest(QStringLiteral("c%1").arg(index)));
        QCOMPARE(ticket.judgement.verdict, AiPermissionVerdict::Ask);
    }
    const AiApprovalTicket refused =
        fixture.service.request(commandRequest(QStringLiteral("one-too-many")));
    QCOMPARE(refused.judgement.verdict, AiPermissionVerdict::Deny);
    QVERIFY(refused.approval_id.isEmpty());
    QVERIFY(!refused.judgement.reason.isEmpty());
    QCOMPARE(fixture.service.pendingCount(), kAiMaxPendingApprovals);
}

void AiApprovalServiceTests::pendingRequestsKeepRequestOrder() {
    Fixture fixture;
    for (const char* item : {"c1", "c2", "c3"}) {
        (void)fixture.service.request(commandRequest(QString::fromLatin1(item)));
    }
    QVERIFY(fixture.service.cancel(QStringLiteral("ap2"), QString()));
    const QList<AiApprovalRequestedEvent> pending = fixture.service.pendingRequests();
    QCOMPARE(pending.size(), 2);
    QCOMPARE(pending.at(0).item_id, QStringLiteral("c1"));
    QCOMPARE(pending.at(1).item_id, QStringLiteral("c3"));
}

void AiApprovalServiceTests::webDecideOnHighStakesRefused() {
    Fixture fixture;
    Recorder recorder(&fixture.service);
    const QString id =
        fixture.service.request(catastrophicRequest(QStringLiteral("c1"))).approval_id;
    QCOMPARE(fixture.presenter.presented.size(), 1);
    QCOMPARE(fixture.presenter.presented.constFirst().approval_id, id);
    QVERIFY(fixture.presenter.presented.constFirst().catastrophic);
    // The chat card answering (page script can send bridge messages) changes nothing.
    const auto web = fixture.service.decide(id, QString(kAiApprovalChoiceAllowOnce), QString());
    QVERIFY(!web.has_value());
    QCOMPARE(web.error(), AiApprovalError::NativeAnswerRequired);
    QCOMPARE(recorder.totalSettles(), 0);
    QCOMPARE(fixture.service.pendingCount(), 1);
    // Only the native dialog's answer counts.
    const auto native = fixture.service.decide(
        id, QString(kAiApprovalChoiceAllowOnce), QString(), AiApprovalChannel::Native);
    QVERIFY(native.has_value());
    QVERIFY(native->approved);
    QVERIFY(native->human_confirmed);
    QCOMPARE(recorder.settles(id), 1);
}

void AiApprovalServiceTests::uacBoundCallIsHighStakes() {
    Fixture fixture;
    const AiApprovalTicket ticket = fixture.service.request(elevationRequest(QStringLiteral("c1")));
    QVERIFY(ticket.judgement.high_stakes);
    QCOMPARE(fixture.presenter.presented.size(), 1);
    QVERIFY(fixture.presenter.presented.constFirst().needs_elevation);
    QCOMPARE(fixture.service.decide(ticket.approval_id, QString(kAiApprovalChoiceAbort), QString())
                 .error(),
             AiApprovalError::NativeAnswerRequired);
    // A routine command card is not presented natively.
    const AiApprovalTicket routine = fixture.service.request(commandRequest(QStringLiteral("c2")));
    QVERIFY(!routine.judgement.high_stakes);
    QCOMPARE(fixture.presenter.presented.size(), 1);
}

void AiApprovalServiceTests::highStakesWithoutPresenterRefused() {
    Fixture fixture;
    Recorder recorder(&fixture.service);
    fixture.service.setNativePresenter(nullptr);
    const AiApprovalTicket ticket =
        fixture.service.request(catastrophicRequest(QStringLiteral("c1")));
    QCOMPARE(ticket.judgement.verdict, AiPermissionVerdict::Deny);
    QVERIFY(ticket.approval_id.isEmpty());
    QVERIFY(!ticket.judgement.reason.isEmpty());
    QCOMPARE(fixture.service.pendingCount(), 0);
    QVERIFY(recorder.requested().isEmpty());
    const AiApprovalTicket session = fixture.service.requestSessionConfirmation(
        AiNativeConfirmKind::UnattendedStart, QStringLiteral("Unattended runs changes unasked."));
    QCOMPARE(session.judgement.verdict, AiPermissionVerdict::Deny);
    QVERIFY(session.approval_id.isEmpty());
}

void AiApprovalServiceTests::sessionConfirmationsAreNativeOnly() {
    Fixture fixture;
    Recorder recorder(&fixture.service);
    const AiApprovalTicket start = fixture.service.requestSessionConfirmation(
        AiNativeConfirmKind::UnattendedStart, QStringLiteral("Unattended runs changes unasked."));
    QCOMPARE(start.judgement.verdict, AiPermissionVerdict::Ask);
    QVERIFY(start.judgement.high_stakes);
    QCOMPARE(fixture.presenter.presented.size(), 1);
    QCOMPARE(fixture.presenter.presented.constFirst().kind, AiNativeConfirmKind::UnattendedStart);
    QVERIFY(recorder.requested().isEmpty());
    QVERIFY(fixture.service.pendingRequests().isEmpty());
    QCOMPARE(fixture.service
                 .decide(start.approval_id, QString(kAiApprovalChoiceAllowOnce), QString())
                 .error(),
             AiApprovalError::NativeAnswerRequired);
    const auto confirmed = fixture.service.decide(start.approval_id,
                                                  QString(kAiApprovalChoiceAllowOnce),
                                                  QString(),
                                                  AiApprovalChannel::Native);
    QVERIFY(confirmed.has_value() && confirmed->approved);
    QCOMPARE(confirmed->kind, AiNativeConfirmKind::UnattendedStart);

    const AiApprovalTicket restore = fixture.service.requestSessionConfirmation(
        AiNativeConfirmKind::RestorePoint, QStringLiteral("Create a restore point first?"));
    const auto declined = fixture.service.decide(
        restore.approval_id, QString(kAiApprovalChoiceAbort), QString(), AiApprovalChannel::Native);
    QVERIFY(declined.has_value() && !declined->approved);
    QCOMPARE(declined->kind, AiNativeConfirmKind::RestorePoint);

    const AiApprovalTicket wrong = fixture.service.requestSessionConfirmation(
        AiNativeConfirmKind::ToolCall, QStringLiteral("not a session question"));
    QCOMPARE(wrong.judgement.verdict, AiPermissionVerdict::Deny);
    QVERIFY(wrong.approval_id.isEmpty());
}

void AiApprovalServiceTests::replayedOrUnknownIdRefused() {
    Fixture fixture;
    Recorder recorder(&fixture.service);
    const QString id = fixture.service.request(commandRequest(QStringLiteral("c1"))).approval_id;
    // A routine card may be answered from the web chat, once.
    QVERIFY(fixture.service.decide(id, QString(kAiApprovalChoiceAllowOnce), QString()).has_value());
    const auto replay = fixture.service.decide(id, QString(kAiApprovalChoiceAllowOnce), QString());
    QVERIFY(!replay.has_value());
    QCOMPARE(replay.error(), AiApprovalError::AlreadySettled);
    const auto unknown = fixture.service.decide(QStringLiteral("ap-never-issued"),
                                                QString(kAiApprovalChoiceAllowOnce),
                                                QString());
    QVERIFY(!unknown.has_value());
    QCOMPARE(unknown.error(), AiApprovalError::UnknownApproval);
    QCOMPARE(recorder.settles(id), 1);
    QCOMPARE(recorder.totalSettles(), 1);
}

void AiApprovalServiceTests::doubleDecideRefused() {
    Fixture fixture;
    Recorder recorder(&fixture.service);
    const QString id =
        fixture.service.request(catastrophicRequest(QStringLiteral("c1"))).approval_id;
    QVERIFY(fixture.service
                .decide(id, QString(kAiApprovalChoiceAbort), QString(), AiApprovalChannel::Native)
                .has_value());
    const auto again = fixture.service.decide(
        id, QString(kAiApprovalChoiceAllowOnce), QString(), AiApprovalChannel::Native);
    QVERIFY(!again.has_value());
    QCOMPARE(again.error(), AiApprovalError::AlreadySettled);
    QCOMPARE(recorder.settles(id), 1);
    QVERIFY(!recorder.last().approved);
}

void AiApprovalServiceTests::cancelWithdrawsTheNativeQuestion() {
    Fixture fixture;
    const QString high =
        fixture.service.request(catastrophicRequest(QStringLiteral("c1"))).approval_id;
    const QString routine =
        fixture.service.request(commandRequest(QStringLiteral("c2"))).approval_id;
    QCOMPARE(fixture.service.cancelAll(QStringLiteral("new chat")), 2);
    QCOMPARE(fixture.presenter.withdrawn, QStringList{high});
    QVERIFY(!fixture.presenter.withdrawn.contains(routine));
}

void AiApprovalServiceTests::settledIdsAreBounded() {
    Fixture fixture;
    const QString first = fixture.service.request(commandRequest(QStringLiteral("c0"))).approval_id;
    QVERIFY(fixture.service.cancel(first, QString()));
    for (qsizetype index = 0; index < kAiSettledApprovalIdsKept; ++index) {
        const QString id = fixture.service
                               .request(commandRequest(QStringLiteral("c%1").arg(index + 1)))
                               .approval_id;
        QVERIFY(fixture.service.cancel(id, QString()));
    }
    // Forgotten after the bound, and still refused.
    QCOMPARE(fixture.service.decide(first, QString(kAiApprovalChoiceAllowOnce), QString()).error(),
             AiApprovalError::UnknownApproval);
}

void AiApprovalServiceTests::errorTextsAreUnique() {
    QSet<QString> texts;
    for (const AiApprovalError error : {AiApprovalError::UnknownApproval,
                                        AiApprovalError::ChoiceNotOffered,
                                        AiApprovalError::AlreadySettled,
                                        AiApprovalError::NativeAnswerRequired}) {
        texts.insert(aiApprovalErrorText(error));
    }
    QCOMPARE(texts.size(), 4);
}

// The service judges with the pin this build ships, so a pinned built-in workflow step's command
// (its provenance set by the Workflows host) skips the uninspectable-command refusal, and only
// that: Unattended allows it.
void AiApprovalServiceTests::aPinnedBuiltInStepIsJudgedAgainstTheBuildsPin() {
    const QString pin = aiShippedBuiltInFlowManifestPin();
    QVERIFY(!pin.isEmpty());
    Fixture fixture;
    fixture.session.context.mode = AiAccessMode::UnattendedFullAccess;
    AiApprovalRequest pinned = indirectRequest(QStringLiteral("c1"));
    pinned.query.provenance = provenanceOf(QString(kIndirectCommand), pin);
    const AiApprovalTicket allowed = fixture.service.request(pinned);
    QCOMPARE(allowed.judgement.verdict, AiPermissionVerdict::Allow);
}

// A chat call never carries provenance, and a pin that does not match is no pin: each is refused
// in Unattended as a command that cannot be inspected, exactly as before.
void AiApprovalServiceTests::aQueryWithoutAnHonoredPinKeepsItsObfuscationCheck() {
    const QString pin = aiShippedBuiltInFlowManifestPin();
    Fixture fixture;
    fixture.session.context.mode = AiAccessMode::UnattendedFullAccess;
    const AiApprovalRequest chat = indirectRequest(QStringLiteral("c1"));
    AiApprovalRequest other_text = indirectRequest(QStringLiteral("c2"));
    other_text.query.provenance = provenanceOf(QString(kIndirectCommand) + u' ', pin);
    AiApprovalRequest other_manifest = indirectRequest(QStringLiteral("c3"));
    other_manifest.query.provenance = provenanceOf(QString(kIndirectCommand),
                                                   QString(pin.size(), u'0'));
    AiApprovalRequest no_text = indirectRequest(QStringLiteral("c4"));
    no_text.query.provenance = provenanceOf(QString(kIndirectCommand), pin);
    no_text.query.command_text.clear();
    for (const AiApprovalRequest& request : {chat, other_text, other_manifest, no_text}) {
        const AiApprovalTicket ticket = fixture.service.request(request);
        QCOMPARE(ticket.judgement.verdict, AiPermissionVerdict::Deny);
        QCOMPARE(ticket.judgement.reason, QString(kAiUnattendedUninspectableRefusal));
    }
}

QTEST_GUILESS_MAIN(AiApprovalServiceTests)
#include "test_ai_approval_service.moc"
