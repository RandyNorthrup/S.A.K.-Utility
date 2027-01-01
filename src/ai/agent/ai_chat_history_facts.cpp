// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/agent/ai_chat_history_facts.h"

#include "sak/ai/agent/ai_session_fork.h"
#include "sak/ai/agent/ai_session_restore.h"
#include "sak/logger.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QPointer>
#include <QScopeGuard>
#include <QThread>
#include <QThreadPool>

#include <chrono>
#include <condition_variable>
#include <exception>
#include <mutex>
#include <utility>

namespace sak::ai {

/// What a backfill shares with its pass in flight on the pool: the stop the pass is told
/// through, and whether it has ended. The pass holds its own reference, so the link outlives a
/// backfill destroyed before its pass ends.
struct AiHistoryFactsPassLink {
    std::stop_source stop;
    std::mutex mutex;
    std::condition_variable ended;
    bool in_flight{false};
};

std::expected<AiChatHistoryFacts, QString> aiChatHistoryFactsOf(const ConversationStore& store,
                                                                const QString& session_id,
                                                                const AiRestoredLog& restored,
                                                                AiTurnsCounted counted) {
    if (!restored.session.read_only_reason.isEmpty()) {
        // An old chat: its turns are its transcript's user prompts.
        QString error;
        const std::optional<int> prompts = store.transcriptUserPrompts(session_id, &error);
        if (!prompts.has_value()) {
            return std::unexpected(error);
        }
        return AiChatHistoryFacts{.forked_from = QString(), .finished_turns = *prompts};
    }
    const qsizetype turns = counted == AiTurnsCounted::OnceOpened
                                ? restored.completed_turns.size()
                                : aiFinishedTurns(restored).size();
    return AiChatHistoryFacts{
        .forked_from = restored.forked_from ? restored.forked_from->session_id : QString(),
        .finished_turns = static_cast<int>(turns),
    };
}

std::expected<AiChatHistoryFacts, QString> aiChatHistoryFacts(const ConversationStore& store,
                                                              const QString& session_id) {
    const auto restored = aiLoadSession(store, session_id);
    if (!restored) {
        return std::unexpected(restored.error());
    }
    return aiChatHistoryFactsOf(store, session_id, *restored, AiTurnsCounted::AsLogged);
}

namespace {

#ifdef SAK_AI_TEST_HOOKS
// Test-only (SAK_AI_TEST_HOOKS). A product build has none: the helper below does nothing.
std::function<void(const QString&)> g_before_record_hook;

void beforeHistoryFactsRecord(const QString& chat_id) {
    if (g_before_record_hook) {
        g_before_record_hook(chat_id);
    }
}
#else
void beforeHistoryFactsRecord(const QString& /*chat_id*/) {}
#endif  // SAK_AI_TEST_HOOKS

/// Leaves listed chat @p chat unrecorded by @p pass, for a later pass or run.
void leaveForLater(AiHistoryFactsPass& pass, const AiSessionInfo& chat) {
    ++pass.remaining;
    pass.left.append(chat);
}

/// Whether listed chat @p chat is gone (deleted, or pruned, since the run's listing): skipped,
/// logged at debug, never counted as failed.
bool chatDeletedSinceListed(const AiSessionInfo& chat) {
    if (QFileInfo::exists(QDir(chat.path).filePath(QStringLiteral("manifest.json")))) {
        return false;
    }
    sak::logDebug("AI chat history facts: chat {} is gone since it was listed; skipped",
                  chat.id.toStdString());
    return true;
}

/// Reads closed chat @p chat's facts from its log and records them in its manifest, counted in
/// @p pass. Its log cannot be read: its facts stay unrecorded, never guessed. Told to stop through
/// @p stop while it read them: they are not recorded.
void backfillOne(const ConversationStore& reader,
                 const AiSessionInfo& chat,
                 AiHistoryFactsPass& pass,
                 const std::stop_token& stop) {
    if (chatDeletedSinceListed(chat)) {
        return;
    }
    const auto facts = aiChatHistoryFacts(reader, chat.id);
    if (!facts) {
        sak::logWarning("AI chat history facts for {} were not recorded: {}",
                        chat.id.toStdString(),
                        facts.error().toStdString());
        pass.failed.append(chat.id);
        return;
    }
    beforeHistoryFactsRecord(chat.id);
    if (stop.stop_requested()) {
        // Told to stop while this chat was read: its backfill is going, nothing more is written.
        pass.stopped = true;
        leaveForLater(pass, chat);
        return;
    }
    QString write_error;
    if (reader.recordHistoryFacts(chat, *facts, &write_error)) {
        ++pass.recorded;
        return;
    }
    if (ConversationStore::sessionOpenInAnyStore(chat.path)) {
        return;  // opened meanwhile: its store writes them now
    }
    if (chatDeletedSinceListed(chat)) {
        return;  // deleted while its facts were read
    }
    sak::logWarning("AI chat history facts for {} could not be written: {}",
                    chat.id.toStdString(),
                    write_error.toStdString());
    pass.failed.append(chat.id);
}

}  // namespace

QVector<AiSessionInfo> aiChatsLackingHistoryFacts(const QString& root_dir) {
    const ConversationStore reader(root_dir);
    QString list_error;
    QVector<AiSessionInfo> chats = reader.listSessions(&list_error);
    if (!list_error.isEmpty()) {
        sak::logWarning("AI chat history facts: the chats could not be listed: {}",
                        list_error.toStdString());
        return {};
    }
    chats.removeIf([](const AiSessionInfo& chat) { return chat.hasHistoryFacts(); });
    return chats;
}

AiHistoryFactsPass aiBackfillChatHistoryFactsOf(const QString& root_dir,
                                                const QVector<AiSessionInfo>& chats,
                                                const AiHistoryFactsBudget& budget,
                                                const QSet<QString>& skip,
                                                const std::stop_token& stop) {
    AiHistoryFactsPass pass;
    const ConversationStore reader(root_dir);
    QElapsedTimer clock;
    clock.start();
    for (const AiSessionInfo& chat : chats) {
        // @p chats is the run's listing of chats lacking facts (aiChatsLackingHistoryFacts), or
        // what a pass left of it; one that has them by now is left as it is under the manifest
        // lock (recordHistoryFacts). A chat open in a store writes its own facts: never touched.
        if (skip.contains(chat.id) || ConversationStore::sessionOpenInAnyStore(chat.path)) {
            continue;
        }
        // Told to stop: no chat is read from here on, not even the one every pass reads.
        if (stop.stop_requested()) {
            pass.stopped = true;
            leaveForLater(pass, chat);
            continue;
        }
        // Every pass reads at least one chat, so a run always ends, whatever its budget.
        const bool out_of_budget = pass.scanned > 0 && (pass.scanned >= budget.max_chats ||
                                                        clock.elapsed() >= budget.max_ms);
        if (out_of_budget) {
            leaveForLater(pass, chat);
            continue;
        }
        ++pass.scanned;
        backfillOne(reader, chat, pass, stop);
    }
    return pass;
}

AiHistoryFactsPass aiBackfillChatHistoryFacts(const QString& root_dir,
                                              const AiHistoryFactsBudget& budget,
                                              const QSet<QString>& skip) {
    return aiBackfillChatHistoryFactsOf(
        root_dir, aiChatsLackingHistoryFacts(root_dir), budget, skip);
}

#ifdef SAK_AI_TEST_HOOKS
void aiSetBeforeHistoryFactsRecordHookForTesting(std::function<void(const QString& chat_id)> hook) {
    g_before_record_hook = std::move(hook);
}
#endif  // SAK_AI_TEST_HOOKS

AiChatHistoryFactsBackfill::AiChatHistoryFactsBackfill(QString root_dir,
                                                       AiHistoryFactsBudget budget,
                                                       QObject* parent)
    : QObject(parent)
    , m_root_dir(std::move(root_dir))
    , m_budget(budget)
    , m_link(std::make_shared<AiHistoryFactsPassLink>()) {}

AiChatHistoryFactsBackfill::~AiChatHistoryFactsBackfill() {
    // A pass in flight reads and writes under the chats' folder: it is told to stop and waited
    // for, bounded, so whoever owns that folder can let it go once this object is gone. A
    // destructor must not throw: only the link's mutex and the log text can fail here, and a
    // failure is logged instead of leaving the destructor.
    try {
        m_link->stop.request_stop();
        std::unique_lock lock(m_link->mutex);
        const bool ended =
            m_link->ended.wait_for(lock,
                                   std::chrono::milliseconds(kAiHistoryFactsStopWaitMs),
                                   [this] { return !m_link->in_flight; });
        lock.unlock();
        if (!ended) {
            sak::logWarning(
                "AI chat history facts: the pass had not ended {} ms after it was told to stop "
                "(still queued or reading one chat); it records nothing more",
                kAiHistoryFactsStopWaitMs);
        }
    } catch (const std::exception& error) {
        sak::logError("AI chat history facts: stopping the pass at teardown failed: {}",
                      error.what());
    } catch (...) {
        sak::logError(
            "AI chat history facts: stopping the pass at teardown failed (non-standard "
            "exception)");
    }
}

void AiChatHistoryFactsBackfill::start() {
    // Each pass's result is posted to the application's thread (runPass), so this object lives
    // there: the GUI thread.
    Q_ASSERT(QCoreApplication::instance() != nullptr &&
             thread() == QCoreApplication::instance()->thread());
    if (m_running) {
        return;
    }
    m_running = true;
    m_failed.clear();
    m_left.reset();
    m_recorded = 0;
    m_passes = 0;
    runPass();
}

void AiChatHistoryFactsBackfill::runPass() {
    // Off the GUI thread: the pass reads item logs. Its result is posted to the application's
    // thread, which is this object's (asserted in start()), and taken only while this object is
    // still here: the QPointer is read on that thread, where the object is destroyed.
    // The run's one listing is made in its first pass; every later pass takes what is left of it.
    // The pass holds the link: told through it to stop, and marking through it that it has ended
    // (after its result is posted), which the destructor waits for.
    const QPointer<AiChatHistoryFactsBackfill> self(this);
    {
        const std::scoped_lock lock(m_link->mutex);
        m_link->in_flight = true;
    }
    QThreadPool::globalInstance()->start([self,
                                          link = m_link,
                                          root = m_root_dir,
                                          budget = m_budget,
                                          skip = m_failed,
                                          left = m_left] {
        const auto ended = qScopeGuard([&link] {
            {
                const std::scoped_lock lock(link->mutex);
                link->in_flight = false;
            }
            link->ended.notify_all();
        });
        const std::stop_token stop = link->stop.get_token();
        if (stop.stop_requested()) {
            return;  // told to stop while still queued: it lists and reads nothing
        }
        const QVector<AiSessionInfo> chats = left.has_value() ? *left
                                                              : aiChatsLackingHistoryFacts(root);
        const AiHistoryFactsPass pass =
            aiBackfillChatHistoryFactsOf(root, chats, budget, skip, stop);
        if (pass.stopped) {
            return;  // its backfill is going: nothing to post
        }
        QMetaObject::invokeMethod(
            QCoreApplication::instance(),
            [self, pass] {
                if (!self.isNull()) {
                    self->passDone(pass);
                }
            },
            Qt::QueuedConnection);
    });
}

void AiChatHistoryFactsBackfill::passDone(const AiHistoryFactsPass& pass) {
    ++m_passes;
    m_recorded += pass.recorded;
    m_left = pass.left;
    for (const QString& chat_id : pass.failed) {
        m_failed.insert(chat_id);
    }
    Q_EMIT passFinished(pass.recorded, pass.failed);
    if (pass.remaining > 0) {
        runPass();
        return;
    }
    m_running = false;
    sak::logInfo("AI chat history facts: {} chats recorded, {} left unrecorded, in {} passes",
                 m_recorded,
                 m_failed.size(),
                 m_passes);
    Q_EMIT finished(m_recorded, static_cast<int>(m_failed.size()), m_passes);
}

}  // namespace sak::ai
