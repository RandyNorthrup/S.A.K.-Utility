// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai_chat/ai_chat_controller.h"
#include "sak/web_host_loader.h"
#include "sak/web_host_view_api.h"

#include <QJsonObject>
#include <QString>
#include <QTimer>
#include <QUrl>
#include <QWidget>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

class QLabel;
class QPushButton;

/// @file ai_chat_web_view.h
/// @brief The chat view: the chat UI bundle in a TRUSTED web host view, made only when it is
/// needed (D-C31).
///
/// Nothing of the web host is touched until the widget is first shown, so a window that opens on
/// another tab never loads it. When shown, a native placeholder with the shared busy strip paints
/// first; only after that first paint, on the next turn of the event loop, the view asks
/// webHostAvailability() and makes the web view. A web host that cannot load shows its plain
/// reason, with the module and error behind Details, and no web view is made. Otherwise the page
/// loads under the placeholder (a view that is hidden gets no animation frames from Chromium, so
/// it stays shown and covered) and is uncovered when the controller says the page is ready. The
/// page's first state goes when the web host answers its hello (WebHostBridge::hostReady), never
/// on loadFinished. Two deadlines bound the wait, so there is never an endless spinner: the load
/// deadline (kAiChatLoadTimeoutMs) runs from the bundle's load request until the page's load ends
/// or the host hears its hello, whichever comes first, and covers Chromium starting and the bundle
/// loading; the ready deadline (kAiChatReadyTimeoutMs) runs from that moment until the page says
/// it is ready. A page that does not load within the load deadline, a load that ends in failure,
/// a page not ready within the ready deadline (one the host never hears say hello included), and
/// a broken handshake all end in one plain error with Retry, which makes a new web view.

namespace sak::ai {

/// How long Chromium has to start and load the page: generous, because a cold start on a loaded
/// or slow PC can take tens of seconds; it bounds the wait so there is never an endless spinner.
inline constexpr int kAiChatLoadTimeoutMs = 60'000;
/// How long the page has to become ready, counted from the end of its load (or the host hearing
/// its hello, if that comes first).
inline constexpr int kAiChatReadyTimeoutMs = 10'000;

/// The bundle the chat loads: qrc:/web/chat/index.html (resources/web_chat.qrc).
[[nodiscard]] WebHostBundle aiChatBundle();

/// What the view needs of the web host; the product binds these to webHostAvailability and
/// createWebHostView (ai_chat_web_view_factory.h), the tests to fakes.
struct AiChatWebViewDeps {
    std::function<WebHostAvailability()> availability;
    std::function<std::unique_ptr<IWebHostView>(WebHostViewSinks, QWidget*)> create_view;
    int load_timeout_ms{kAiChatLoadTimeoutMs};
    int ready_timeout_ms{kAiChatReadyTimeoutMs};
};

class AiChatWebView final : public QWidget {
    Q_OBJECT

public:
    enum class Stage : std::uint8_t {
        Idle,         ///< never shown: nothing made
        Placeholder,  ///< the busy placeholder, before the web view exists
        Loading,      ///< the web view loads under the placeholder
        Ready,        ///< the page is mounted and shown
        Failed,       ///< the plain error and Retry
        Unavailable,  ///< the web host cannot load in this run: its reason, no Retry
    };
    Q_ENUM(Stage)

    /// @p session is not owned and must outlive the view (null: every send fails plainly).
    AiChatWebView(AiChatWebViewDeps deps,
                  IAiAgentSession* session,
                  AiChatControllerOptions options,
                  QWidget* parent = nullptr);
    ~AiChatWebView() override;
    AiChatWebView(const AiChatWebView&) = delete;
    AiChatWebView& operator=(const AiChatWebView&) = delete;
    AiChatWebView(AiChatWebView&&) = delete;
    AiChatWebView& operator=(AiChatWebView&&) = delete;

    [[nodiscard]] Stage stage() const { return m_stage; }
    /// The controller of the current attempt; null before the first and after a failure.
    [[nodiscard]] AiChatController* controller() const;
    /// The web view of the current attempt; null when there is none.
    [[nodiscard]] IWebHostView* webView() const;
    /// The error's plain words and its detail (Failed and Unavailable).
    [[nodiscard]] QString errorText() const;
    [[nodiscard]] QString errorDetail() const;

    /// After a failure: a new web view behind the placeholder.
    void retry();

    /// The open-question cards' whole snapshot (openQuestions, H5): forwarded to the controller,
    /// which checks it, keeps the latest good one and posts it whenever its page is ready. The
    /// view keeps the latest one that passes the same check (AiChatController::
    /// openQuestionsRefusal) for a controller made later (the first, or a Retry's); with no
    /// controller, a refused one is logged here.
    void postOpenQuestions(const QJsonObject& message);
    /// The access mode the host settled (after its native confirmation for Unattended), or the
    /// one that still holds after a declined confirmation: forwarded to the controller. The
    /// latest is kept, and every controller made later (the first, or a Retry's) starts its page
    /// on it, never on the profile's first mode. Invalid is refused and logged.
    void setAccessMode(AiAccessMode mode);
    /// The provider and model picker's choices and the choice that holds: forwarded to the
    /// controller, which checks, keeps and posts it on every ready. The latest that passes the same
    /// check is kept for a controller made later; with no controller, a refused one is logged here.
    void postSelectionCatalog(const AiChatSelectionCatalog& catalog);
    /// The open chat's id and the model chosen now (sessionInfo): forwarded to the controller,
    /// which keeps the latest and posts it on every ready. The latest is kept for a controller
    /// made later; a new chat's reset (postConversationCleared) drops it.
    void postSessionInfo(const QString& model_id, const QString& session_id);
    /// The open chat's id and the host's attachment generation (surfaceState): forwarded to the
    /// controller, which keeps the latest and posts it on every ready. The latest is kept for a
    /// controller made later; a new chat's reset drops it.
    void postSurfaceState(const QString& session_id, qint64 attachment_epoch);
    /// The history palette's chats (sessionList): forwarded to the current controller. Not kept
    /// for a controller made later: its page asks again when its palette opens.
    void postSessionList(const QJsonObject& message) const;
    /// An opened chat's conversation and task list (historyLoaded): forwarded to the current
    /// controller. Not kept: a controller made later (a Retry's) posts the open chat's history as
    /// the session holds it then, from the options' open_chat_history, when its page is ready.
    void postHistoryLoaded(const QJsonObject& message) const;
    /// A new chat replaced the session's conversation: the current controller, if any, posts
    /// conversationCleared once. Nothing is queued for a controller made later; it starts clean
    /// instead (no saved page state and no open questions of the old conversation). The mode and
    /// the catalog are not the conversation's and stay.
    void postConversationCleared();

Q_SIGNALS:
    void stageChanged(sak::ai::AiChatWebView::Stage stage);
    void modeSelectionRequested(const QString& mode_id);
    void statusTextChanged(const QString& text, const QString& level);
    /// A link clicked in the page: Chromium's navigation request (link_activated), and only that.
    void externalLinkRequested(const QUrl& url);
    /// A link the page asked to open (openExternal), exactly as the page sent it
    /// (AiChatController::externalHrefRequested), from whichever controller is current.
    void externalHrefRequested(const QString& href);
    void newConversationRequested();
    /// The page asked for one of its host actions, @p action as the bundle spells it.
    void hostActionRequested(const QString& action);
    /// The page asked for the host's accounts.
    void accountsRequested();
    /// The page picked a mode (AiChatController::accessModeRequested); the page stays on the mode
    /// that holds until setAccessMode.
    void accessModeRequested(sak::ai::AiAccessMode mode);
    /// The page's picker chose a provider and model the current catalog offers
    /// (AiChatController::selectionRequested); the host applies it and posts the catalog again.
    void selectionRequested(const sak::ai::AiChatSelection& selection);
    /// The page's /report wrote a report at @p path, in the chat's reports folder
    /// (AiChatController::reportWritten): the path the host wrote, never one the page sent.
    void reportWritten(const QString& path);

protected:
    void showEvent(QShowEvent* event) override;
    void changeEvent(QEvent* event) override;

private:
    void buildPages();
    void startPlaceholder();
    void createView();
    [[nodiscard]] WebHostViewSinks sinks();
    void connectController();
    /// Makes the options a new controller starts with: the view's, at this window's device pixel
    /// ratio, on the access mode the host settled last, restoring the page's latest saved state.
    /// Not a getter: the save_state it wires writes each save into this view (then calls the
    /// host's), so a controller made later restores the latest one. Only a controller made after
    /// the first (a Retry's) keeps open_chat_history.
    [[nodiscard]] AiChatControllerOptions wireOptionsForNewController();
    /// Gives a new controller what the host posted before it existed: the open questions and the
    /// selection catalog (each the latest good one).
    void handKeptStateTo(AiChatController& controller) const;
    void loadEnded(bool ok);
    /// The page's load is over (its load ended well, or the host heard its hello): the load
    /// deadline stops and the ready deadline starts, once per attempt.
    void startReadyDeadline();
    void pageReady();
    /// The error page with Retry: the chat could not start (@p detail says why).
    void fail(const QString& detail);
    /// The error page with Retry for a page that is gone (its renderer stopped, the view's
    /// page_gone): the chat stopped. A refusal (page_failed) leaves the page as it is.
    void pageStopped(const QString& detail);
    /// What fail() and pageStopped() share: logs "AI chat: <what> (<detail>)", ends the
    /// attempt and shows @p headline over @p detail, with Retry. Once per attempt.
    void failAs(const QString& headline, std::string_view what, const QString& detail);
    void showUnavailable(const WebHostAvailability& availability);
    void showError(const QString& text, const QString& detail, bool can_retry);
    void tearDown();
    void setStage(Stage stage);
    void approvalWaiting();

    /// One try at the page: its bridge, its controller and its web view, destroyed in the
    /// reverse order (the view first: it drops its sinks and lets go of the bridge).
    struct Attempt;

    AiChatWebViewDeps m_deps;
    IAiAgentSession* m_session{nullptr};
    AiChatControllerOptions m_options;
    Stage m_stage{Stage::Idle};
    QWidget* m_placeholder{nullptr};
    QWidget* m_view_host{nullptr};
    QWidget* m_error{nullptr};
    QLabel* m_error_text{nullptr};
    QLabel* m_error_detail{nullptr};
    QPushButton* m_details{nullptr};
    QPushButton* m_retry{nullptr};
    /// From the bundle's load request to the end of the page's load.
    QTimer m_load_timer;
    /// From the end of the page's load to its ready.
    QTimer m_ready_timer;
    /// The latest open-question snapshot that passed its check, for a new controller; empty until
    /// the first.
    QJsonObject m_open_questions;
    /// The access mode the host settled last, for a new controller; none until the first.
    std::optional<AiAccessMode> m_access_mode;
    /// The latest selection catalog that passed its check, for a new controller.
    std::optional<AiChatSelectionCatalog> m_selection_catalog;
    /// The open chat's latest sessionInfo (model id, chat id), for a new controller; none until
    /// the first and after a new chat's reset.
    std::optional<std::pair<QString, QString>> m_session_info;
    /// The open chat's latest surfaceState (chat id, attachment generation), for a new
    /// controller; none until the first and after a new chat's reset.
    std::optional<std::pair<QString, qint64>> m_surface_state;
    std::unique_ptr<Attempt> m_attempt;
    /// A controller was made already: the next one is a Retry's.
    bool m_controller_made{false};
    /// Attempts that ended, deleted on the next turn of the event loop: an attempt can end
    /// inside a call from its own web view or controller.
    std::vector<std::unique_ptr<Attempt>> m_retired;
};

}  // namespace sak::ai
