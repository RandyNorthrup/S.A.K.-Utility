// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/agent/ai_session_fork.h"

#include "sak/ai/agent/ai_session_item_log.h"
#include "sak/ai/agent/ai_session_restore.h"
#include "sak/ai/ai_conversation_store.h"
#include "sak/ai/ai_turn_history.h"

#include <QSet>

#include <utility>
#include <variant>

namespace sak::ai {

namespace {

QString copyFailed(const QString& reason) {
    return QStringLiteral("Could not copy the chat: %1").arg(reason);
}

// ======================================================================
// Which records a copy keeps
// ======================================================================

/// What a copy has kept so far, so a record that refers to something left out is left out too.
struct CopyState {
    QSet<QString> turns;
    QSet<QString> items;
    QSet<QString> approvals;
    QSet<QString> questions;
};

bool turnKept(const CopyState& state, const std::optional<QString>& turn_id) {
    return !turn_id.has_value() || turn_id->isEmpty() || state.turns.contains(*turn_id);
}

bool keepEvent(const AiTurnStartedEvent& event, const CopyState& state) {
    return state.turns.contains(event.turn_id);
}
bool keepEvent(const AiTurnCompletedEvent& event, const CopyState& state) {
    return state.turns.contains(event.turn_id);
}
bool keepEvent(const AiTurnRetryEvent& event, const CopyState& state) {
    return state.turns.contains(event.turn_id);
}
bool keepEvent(const AiTurnWithdrawnEvent& event, const CopyState& state) {
    return state.turns.contains(event.turn_id);
}
bool keepEvent(const AiUserMessageTurnChangedEvent& event, const CopyState& state) {
    return state.turns.contains(event.turn_id) && state.items.contains(event.user_message_id);
}
bool keepStartedItem(const AiTranscriptItem& item, CopyState& state) {
    if (!turnKept(state, item.turn_id)) {
        return false;
    }
    state.items.insert(item.item_id);
    return true;
}
bool keepEvent(const AiItemStartedEvent& event, CopyState& state) {
    return keepStartedItem(event.item, state);
}
bool keepEvent(const AiToolArgumentPreviewEvent& event, CopyState& state) {
    return keepStartedItem(event.item, state);
}
bool keepEvent(const AiItemUpdatedEvent& event, const CopyState& state) {
    return state.items.contains(event.item.item_id);
}
bool keepEvent(const AiItemCompletedEvent& event, const CopyState& state) {
    return state.items.contains(event.item.item_id);
}
bool keepEvent(const AiTextDeltaEvent& event, const CopyState& state) {
    return state.items.contains(event.item_id);
}
bool keepEvent(const AiMessageAdmittedEvent& event, const CopyState& state) {
    return state.items.contains(event.user_message_id);
}
bool keepEvent(const AiApprovalRequestedEvent& event, CopyState& state) {
    if (!turnKept(state, event.turn_id) ||
        (!event.item_id.isEmpty() && !state.items.contains(event.item_id))) {
        return false;
    }
    state.approvals.insert(event.approval_id);
    return true;
}
bool keepEvent(const AiApprovalResolvedEvent& event, const CopyState& state) {
    return state.approvals.contains(event.approval_id);
}
bool keepEvent(const AiQuestionRequestedEvent& event, CopyState& state) {
    if (!event.item_id.isEmpty() && !state.items.contains(event.item_id)) {
        return false;
    }
    state.questions.insert(event.user_input_id);
    return true;
}
bool keepEvent(const AiQuestionSettledEvent& event, const CopyState& state) {
    return state.questions.contains(event.user_input_id);
}
/// The source's name and token totals stay with the source: a copy starts at zero.
bool keepEvent(const AiTokenUsageEvent& /*event*/, CopyState& /*state*/) {
    return false;
}
bool keepEvent(const AiSessionNamedEvent& /*event*/, CopyState& /*state*/) {
    return false;
}
/// Chat-wide facts before the cut (the model, the status, notices, todos) go with the copy.
/// The state is const here, as in the filters above that only read it: called with a CopyState&,
/// a template taking CopyState& binds it better than their const CopyState& does, so it was
/// chosen over every one of them and they never ran.
template <typename Event>
bool keepEvent(const Event& /*event*/, const CopyState& /*state*/) {
    return true;
}

bool keepRecord(const AiItemLogRecord& record, CopyState& state) {
    if (!record.event.has_value()) {
        return false;  // the source's own cursor, fork and rewind lines are not copied
    }
    return std::visit([&state](const auto& event) { return keepEvent(event, state); },
                      *record.event);
}

// ======================================================================
// The cut
// ======================================================================

/// The source as it stands, and where a copy of it may be cut.
struct Source {
    QString session_id;
    QString title;
    QVector<AiItemLogRecord> records;
    /// The finished turns in order; the turn running now is not one.
    QStringList finished_turns;
    AiConversation conversation;
};

std::expected<QVector<AiItemLogRecord>, QString> decodeAll(const QVector<QJsonObject>& stored) {
    QVector<AiItemLogRecord> records;
    records.reserve(stored.size());
    for (const QJsonObject& object : stored) {
        auto record = aiDecodeItemLogRecord(object);
        if (!record) {
            return std::unexpected(record.error());
        }
        records.append(std::move(*record));
    }
    return records;
}

}  // namespace

/// The turns the restore closed were running in the source: they are not finished turns.
QStringList aiFinishedTurns(const AiRestoredLog& restored) {
    QSet<QString> closed;
    for (const AiAgentEvent& event : restored.closing) {
        if (const auto* completed = std::get_if<AiTurnCompletedEvent>(&event)) {
            closed.insert(completed->turn_id);
        }
    }
    QStringList finished;
    for (const QString& turn_id : restored.completed_turns) {
        if (!closed.contains(turn_id)) {
            finished.append(turn_id);
        }
    }
    return finished;
}

namespace {

QString titleOf(const ConversationStore& store, const QString& session_id) {
    if (store.currentSessionId() == session_id) {
        return store.currentSessionInfo().title;
    }
    for (const AiSessionInfo& info : store.listSessions()) {
        if (info.id == session_id) {
            return info.title;
        }
    }
    return {};
}

std::expected<Source, QString> loadSource(const ConversationStore& store,
                                          const QString& session_id) {
    QString error;
    const auto stored = store.loadItemRecords(session_id, &error);
    if (!stored.has_value()) {
        return std::unexpected(error);
    }
    if (stored->isEmpty()) {
        return std::unexpected(
            QStringLiteral("This chat has no item log (an earlier version made it, or nothing "
                           "was said yet), so it cannot be copied."));
    }
    auto restored = aiRestoreItemLog(*stored);
    if (!restored) {
        return std::unexpected(restored.error());
    }
    auto records = decodeAll(*stored);
    if (!records) {
        return std::unexpected(records.error());
    }
    return Source{
        .session_id = session_id,
        .title = titleOf(store, session_id),
        .records = std::move(*records),
        .finished_turns = aiFinishedTurns(*restored),
        .conversation = std::move(restored->session.conversation),
    };
}

/// The index just past the cut turn's turnCompleted record and the cursor lines after it.
std::optional<qsizetype> cutEnd(const Source& source, const QString& turn_id) {
    for (qsizetype index = 0; index < source.records.size(); ++index) {
        const auto& event = source.records.at(index).event;
        const auto* completed = event.has_value() ? std::get_if<AiTurnCompletedEvent>(&*event)
                                                  : nullptr;
        if (completed == nullptr || completed->turn_id != turn_id) {
            continue;
        }
        qsizetype end = index + 1;
        while (end < source.records.size() && source.records.at(end).cursor.has_value()) {
            ++end;
        }
        return end;
    }
    return std::nullopt;
}

/// The copy's item log: the source's kept records before @p end, then the cursor at the cut.
QVector<QJsonObject> copiedRecords(const Source& source,
                                   const QStringList& kept_turns,
                                   qsizetype end) {
    CopyState state;
    state.turns = QSet<QString>(kept_turns.cbegin(), kept_turns.cend());
    QVector<QJsonObject> out;
    std::optional<AiTurnCursor> cursor;
    for (qsizetype index = 0; index < end; ++index) {
        const AiItemLogRecord& record = source.records.at(index);
        if (record.cursor.has_value()) {
            cursor = record.cursor;
        }
        if (keepRecord(record, state)) {
            out.append(record.raw);
        }
    }
    if (cursor.has_value()) {
        out.append(aiItemLogCursorRecord(*cursor));
    }
    return out;
}

/// The turn history records of the kept turns. A record written before turns were tagged can
/// be placed in no turn: such a history is copied whole, and only for a cut at the last
/// finished turn while nothing runs, or the copy is refused.
std::expected<QVector<TurnItem>, QString> copiedTurnItems(const ConversationStore& store,
                                                          const Source& source,
                                                          const QStringList& kept_turns) {
    QString error;
    const auto stored = store.loadTurnRecords(source.session_id, &error);
    if (!stored.has_value()) {
        return std::unexpected(error);
    }
    const QSet<QString> kept(kept_turns.cbegin(), kept_turns.cend());
    const bool whole = kept_turns.size() == source.finished_turns.size() &&
                       !source.conversation.runningTurnId().has_value();
    QVector<TurnItem> items;
    for (const QJsonObject& object : *stored) {
        auto item = TurnItem::fromJson(object);
        if (!item) {
            return std::unexpected(item.error());
        }
        if (item->turn_id.isEmpty() && !whole) {
            return std::unexpected(QStringLiteral(
                "This chat's model history predates turn tags, so it can be copied only "
                "through its last finished turn."));
        }
        if (item->turn_id.isEmpty() || kept.contains(item->turn_id)) {
            items.append(std::move(*item));
        }
    }
    return items;
}

// ======================================================================
// Writing the copy
// ======================================================================

/// The copy as it will be written.
struct Copy {
    AiForkOrigin origin;
    QString title;
    QVector<QJsonObject> records;
    QVector<TurnItem> turn_items;
    QStringList kept_turns;
};

std::expected<Copy, QString> planCopy(const ConversationStore& store,
                                      const Source& source,
                                      const AiForkOrigin& origin) {
    Copy copy{.origin = origin, .title = {}, .records = {}, .turn_items = {}, .kept_turns = {}};
    if (origin.through_turn_id.isEmpty()) {
        return copy;  // a rewind to before the first message: a new, empty chat
    }
    const qsizetype cut = source.finished_turns.indexOf(origin.through_turn_id);
    const std::optional<qsizetype> end = cutEnd(source, origin.through_turn_id);
    if (cut < 0 || !end.has_value()) {
        return std::unexpected(QStringLiteral("That turn is not a finished turn of this chat."));
    }
    const QStringList kept = source.finished_turns.mid(0, cut + 1);
    copy.records = copiedRecords(source, kept, *end);
    auto turn_items = copiedTurnItems(store, source, kept);
    if (!turn_items) {
        return std::unexpected(turn_items.error());
    }
    copy.turn_items = std::move(*turn_items);
    copy.kept_turns = kept;
    return copy;
}

/// The whole log the copy writes, checked by a restore before anything is written.
std::expected<QVector<QJsonObject>, QString> framedLog(const Copy& copy) {
    QVector<QJsonObject> log;
    log.append(aiItemLogForkedFromRecord(copy.origin));
    log.append(copy.records);
    log.append(aiItemLogForkCompleteRecord());
    if (auto restored = aiRestoreItemLog(log); !restored) {
        return std::unexpected(copyFailed(restored.error()));
    }
    return log;
}

std::expected<void, QString> writeCopy(ConversationStore& store,
                                       const Copy& copy,
                                       const QVector<QJsonObject>& log,
                                       const AiForkCopyHook& copy_context) {
    QString error;
    if (!store.startSession(copy.title, &error)) {
        return std::unexpected(copyFailed(error));
    }
    // The frame's first line, then the turn history, then the rest, then what the caller copies:
    // a copy that stops anywhere has no forkComplete line and is refused when opened.
    const QVector<QJsonObject> head(log.cbegin(), log.cend() - 1);
    QVector<QJsonObject> turn_records;
    for (const TurnItem& item : copy.turn_items) {
        turn_records.append(item.toJson());
    }
    if (!store.appendItemRecords({head.first()}, &error) ||
        !store.appendTurnRecords(turn_records, &error) ||
        !store.appendItemRecords(head.mid(1), &error)) {
        return std::unexpected(copyFailed(error));
    }
    if (copy_context) {
        const AiForkCopy what{
            .source_session_id = copy.origin.session_id,
            .new_session_id = store.currentSessionId(),
            .kept_turns = copy.kept_turns,
        };
        if (auto copied = copy_context(what); !copied) {
            return std::unexpected(copyFailed(copied.error()));
        }
    }
    // The copy's history facts, before its last line: what it was copied from, and the turns it
    // KEPT (a rewind cuts some), not the source's.
    if (!store.recordCopiedFrom(
            copy.origin.session_id, static_cast<int>(copy.kept_turns.size()), &error)) {
        return std::unexpected(copyFailed(error));
    }
    if (!store.appendItemRecords({log.last()}, &error)) {
        return std::unexpected(copyFailed(error));
    }
    return {};
}

std::expected<AiForkedSession, QString> makeCopy(ConversationStore& store,
                                                 const Copy& copy,
                                                 const AiForkCopyHook& copy_context) {
    auto log = framedLog(copy);
    if (!log) {
        return std::unexpected(log.error());
    }
    const QString previous = store.currentSessionId();
    if (auto written = writeCopy(store, copy, *log, copy_context); !written) {
        QString reopen_error;
        if (!previous.isEmpty() && !store.openSession(previous, &reopen_error)) {
            return std::unexpected(written.error() + QStringLiteral("; ") + reopen_error);
        }
        return std::unexpected(written.error());
    }
    return AiForkedSession{
        .session_id = store.currentSessionId(),
        .title = copy.title,
        .draft = {},
    };
}

QStringList existingTitles(const ConversationStore& store) {
    QStringList titles;
    for (const AiSessionInfo& info : store.listSessions()) {
        titles.append(info.title);
    }
    return titles;
}

// ======================================================================
// Rewind's checks
// ======================================================================

/// The finished turn before @p turn_id; empty when it is the first.
QString turnBefore(const Source& source, const QString& turn_id) {
    const qsizetype index = source.finished_turns.indexOf(turn_id);
    return index > 0 ? source.finished_turns.at(index - 1) : QString();
}

bool cardMatches(const Source& source, const AiRewindRequest& request) {
    const std::optional<AiTranscriptItem> card = source.conversation.item(request.item_id);
    return card.has_value() && card->kind == kAiItemKindUserMessage &&
           card->turn_id == request.turn_id && card->text.value_or(QString()) == request.text &&
           source.finished_turns.contains(request.turn_id) &&
           turnBefore(source, request.turn_id) == request.last_turn_id.value_or(QString());
}

}  // namespace

std::expected<QStringList, QString> aiFinishedTurns(const ConversationStore& store,
                                                    const QString& session_id) {
    QString error;
    const auto stored = store.loadItemRecords(session_id, &error);
    if (!stored.has_value()) {
        return std::unexpected(error);
    }
    if (stored->isEmpty()) {
        return QStringList{};
    }
    const auto restored = aiRestoreItemLog(*stored);
    if (!restored) {
        return std::unexpected(restored.error());
    }
    return aiFinishedTurns(*restored);
}

QString aiForkTitle(const QString& source_title, const QStringList& existing_titles) {
    // The plain "(fork)" is the first; the next fork of the same chat is "(fork 2)".
    constexpr int kSecondForkNumber = 2;
    const QString base = source_title.trimmed();
    QString title = QStringLiteral("%1 (fork)").arg(base);
    for (int number = kSecondForkNumber; existing_titles.contains(title); ++number) {
        title = QStringLiteral("%1 (fork %2)").arg(base).arg(number);
    }
    return title;
}

std::expected<AiForkedSession, QString> aiForkSession(ConversationStore& store,
                                                      const QString& source_session_id,
                                                      const std::optional<QString>& through_turn_id,
                                                      const AiForkCopyHook& copy_context) {
    auto source = loadSource(store, source_session_id);
    if (!source) {
        return std::unexpected(source.error());
    }
    if (source->finished_turns.isEmpty()) {
        return std::unexpected(QStringLiteral("This chat has no finished turn to copy yet."));
    }
    const AiForkOrigin origin{
        .session_id = source_session_id,
        .through_turn_id = through_turn_id.value_or(source->finished_turns.last()),
        .rewind = false,
    };
    auto copy = planCopy(store, *source, origin);
    if (!copy) {
        return std::unexpected(copy.error());
    }
    copy->title = aiForkTitle(source->title, existingTitles(store));
    return makeCopy(store, *copy, copy_context);
}

std::expected<AiForkedSession, QString> aiRewindSession(ConversationStore& store,
                                                        const AiRewindRequest& request,
                                                        const AiForkCopyHook& copy_context) {
    if (store.currentSessionId() != request.source_session_id) {
        return std::unexpected(QStringLiteral("Only the chat that is open can be rewound."));
    }
    auto source = loadSource(store, request.source_session_id);
    if (!source) {
        return std::unexpected(source.error());
    }
    if (!cardMatches(*source, request)) {
        return std::unexpected(QStringLiteral("This message can no longer be rewound."));
    }
    const AiForkOrigin origin{
        .session_id = request.source_session_id,
        .through_turn_id = request.last_turn_id.value_or(QString()),
        .rewind = true,
    };
    auto copy = planCopy(store, *source, origin);
    if (!copy) {
        return std::unexpected(copy.error());
    }
    copy->title = source->title;
    // Bound to the source before the copy becomes the open session: the marker goes there.
    const std::shared_ptr<const ConversationStore> source_store = store.sessionSnapshot();
    auto made = makeCopy(store, *copy, copy_context);
    if (!made) {
        return std::unexpected(made.error());
    }
    QString error;
    if (!source_store->appendItemRecords(
            {aiItemLogRewoundIntoRecord(made->session_id, request.turn_id)}, &error)) {
        // The source stays the open chat: a rewind its source cannot note is not done. The copy
        // stays on disk, whole, and is listed like any other chat.
        QString reopen_error;
        if (!store.openSession(request.source_session_id, &reopen_error)) {
            error += QStringLiteral("; ") + reopen_error;
        }
        return std::unexpected(
            QStringLiteral("The chat was not rewound: its source could not note it: %1")
                .arg(error));
    }
    made->draft = request.text;
    return std::move(*made);
}

}  // namespace sak::ai
