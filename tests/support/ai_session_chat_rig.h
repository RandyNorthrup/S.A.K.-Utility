// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file ai_session_chat_rig.h
/// @brief A real chat on disk for the item log, restore, fork and rewind tests (harness phase
/// H6): a ConversationStore in a temporary folder, the product AiAgentSession on the scripted
/// seams of ai_turn_engine_fakes.h, and its AiSessionItemLog. Nothing is sent or run.

#pragma once

#include "sak/ai/agent/ai_agent_session_engine.h"
#include "sak/ai/agent/ai_session_item_log.h"
#include "sak/ai/agent/ai_session_naming.h"
#include "sak/ai/agent/ai_session_restore.h"
#include "sak/ai/ai_conversation_store.h"

#include "ai_turn_engine_fakes.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

namespace sak::test {

/// The bytes of @p path, or an empty array when it does not exist.
inline QByteArray fileBytes(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return file.readAll();
}

/// Every file of @p folder (recursively) with its SHA-256, to prove a folder unchanged.
inline QStringList folderFingerprint(const QString& folder) {
    QStringList lines;
    const QDir root(folder);
    const QStringList names = root.entryList(QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot,
                                             QDir::Name);
    for (const QString& name : names) {
        const QByteArray digest = QCryptographicHash::hash(fileBytes(root.filePath(name)),
                                                           QCryptographicHash::Sha256);
        lines.append(name + QLatin1Char(' ') + QString::fromLatin1(digest.toHex()));
    }
    for (const QString& sub : root.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
        for (const QString& line : folderFingerprint(root.filePath(sub))) {
            lines.append(sub + QLatin1Char('/') + line);
        }
    }
    return lines;
}

/// One chat: its store, its seams, its session and its item log.
class ChatRig {
public:
    /// A rig on @p root; @p title is the new session's title (empty: the store's default).
    explicit ChatRig(const QString& root, const QString& title = QStringLiteral("Printer chat"))
        : store(std::make_shared<sak::ai::ConversationStore>(root)) {
        QString error;
        started = store->startSession(title, &error);
        start_error = error;
        tools.settle_at_once = true;
        settings = sak::ai::AiTurnSettings{
            .selection = sak::ai::ModelSelectionValue{.vendor_id = QStringLiteral("loop"),
                                                      .model_id = QStringLiteral("model-1"),
                                                      .effort = {}},
            .mode = sak::ai::AiAccessMode::AssistedFullAccess};
    }
    ~ChatRig() {
        log.reset();
        session.reset();
    }
    ChatRig(const ChatRig&) = delete;
    ChatRig& operator=(const ChatRig&) = delete;
    ChatRig(ChatRig&&) = delete;
    ChatRig& operator=(ChatRig&&) = delete;

    /// Makes the session (with the store's renamer and first-message titler) and attaches the
    /// item log, after @p restored when one is given.
    void open(std::optional<sak::ai::AiRestoredSession> restored = std::nullopt) {
        session = std::make_unique<sak::ai::AiAgentSession>(sak::ai::AiAgentSessionDeps{
            .model = &model,
            .composer = &composer,
            .tools = &tools,
            .approvals = &approvals,
            .vault = nullptr,
            .take_turn_settings = [this]() -> std::expected<sak::ai::AiTurnSettings, QString> {
                if (!settings_refusal.isEmpty()) {
                    return std::unexpected(settings_refusal);
                }
                return settings;
            },
            .new_id = [this]() { return QStringLiteral("%1-id%2").arg(prefix).arg(++next_id); },
            .rename = sak::ai::aiStoreRenamer(store),
            .first_message_title = sak::ai::aiFirstMessageTitler(store),
            .flow_listed = {},
            .check_attachments = {},
        });
        session->setEventSink([this](const sak::ai::AiAgentEvent& event) { events.append(event); });
        if (restored.has_value()) {
            restore_result = session->restore(std::move(*restored));
        }
        log = std::make_unique<sak::ai::AiSessionItemLog>(store->sessionSnapshot(),
                                                          [this](const QString& reason) {
                                                              ++log_failures;
                                                              last_log_failure = reason;
                                                          });
        log->attach(*session);
    }

    /// Sends @p text and waits for its turn to finish; false when it did not.
    bool turn(const QString& text, int wait_ms = 5000) {
        QSignalSpy finished(session.get(), &sak::ai::AiAgentSession::turnFinished);
        const auto sent = session->sendMessage({.local_id = QStringLiteral("l%1").arg(++next_local),
                                                .text = text,
                                                .pre_round = {},
                                                .display_text = {},
                                                .attachment_ids = {}});
        if (!sent) {
            last_send_error = sent.error();
            return false;
        }
        return finished.wait(wait_ms) || !finished.isEmpty();
    }

    [[nodiscard]] QString sessionId() const { return store->currentSessionId(); }
    [[nodiscard]] QString sessionPath(const QString& id) const {
        return QDir(store->rootDirectory()).filePath(id);
    }
    [[nodiscard]] QString itemLogPath(const QString& id) const {
        return QDir(sessionPath(id)).filePath(QStringLiteral("items.jsonl"));
    }

    std::shared_ptr<sak::ai::ConversationStore> store;
    bool started{false};
    QString start_error;
    FakeModelRequester model;
    FakeRequestComposer composer;
    FakeToolStage tools;
    sak::ai::AiApprovalService approvals{[]() {
        return sak::ai::AiApprovalContext{.mode = sak::ai::AiAccessMode::AssistedFullAccess,
                                          .unattended_confirmed = false,
                                          .lease_manager_available = true};
    }};
    sak::ai::AiTurnSettings settings;
    /// Not empty: every send is refused with it, as when no model is chosen.
    QString settings_refusal;
    std::unique_ptr<sak::ai::AiAgentSession> session;
    std::unique_ptr<sak::ai::AiSessionItemLog> log;
    std::expected<void, QString> restore_result;
    QList<sak::ai::AiAgentEvent> events;
    QString prefix{QStringLiteral("a")};
    int next_id{0};
    int next_local{0};
    int log_failures{0};
    QString last_log_failure;
    QString last_send_error;
};

}  // namespace sak::test
