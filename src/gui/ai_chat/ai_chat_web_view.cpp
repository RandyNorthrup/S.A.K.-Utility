// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai_chat/ai_chat_web_view.h"

#include "sak/ai_chat/ai_chat_bridge.h"
#include "sak/busy_feedback.h"
#include "sak/layout_constants.h"
#include "sak/logger.h"
#include "sak/panel_chrome.h"
#include "sak/style_constants.h"
#include "sak/web_host_style_constants.h"

#include <QApplication>
#include <QClipboard>
#include <QEvent>
#include <QGridLayout>
#include <QGuiApplication>
#include <QLabel>
#include <QPainter>
#include <QPaintEvent>
#include <QPalette>
#include <QPushButton>
#include <QShowEvent>
#include <QVBoxLayout>

#include <utility>

namespace sak::ai {

namespace {

constexpr auto kChatBundlePrefix = "/web/chat/";
constexpr auto kChatBundleEntry = "index.html";
/// The context meter's key in the chat's status section.
constexpr auto kContextStatusKey = "ai-context";

/// The status bar tone of a context-meter level: nearly full warns, over the window is an error.
StatusTone contextTone(const QString& level) {
    if (level == QLatin1String("over")) {
        return StatusTone::Error;
    }
    return level == QLatin1String("high") ? StatusTone::Warning : StatusTone::Normal;
}

/// The placeholder: the shared busy strip, and a callback after its first paint.
class PaintedPlaceholder final : public QWidget {
public:
    PaintedPlaceholder(std::function<void()> first_painted, QWidget* parent)
        : QWidget(parent), m_first_painted(std::move(first_painted)), m_strip(new BusyStrip(this)) {
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(
            ui::kMarginMedium, ui::kMarginMedium, ui::kMarginMedium, ui::kMarginMedium);
        layout->addWidget(m_strip);
        layout->addStretch(1);
    }

    void start() {
        m_strip->start(QCoreApplication::translate("AiChatWebView", "Starting the AI chat..."));
    }

    void stop() { m_strip->finish(); }

    void armFirstPaint(std::function<void()> first_painted) {
        m_first_painted = std::move(first_painted);
    }

protected:
    void paintEvent(QPaintEvent* event) override {
        // By hand: the theme makes a plain widget on an inner tab page transparent, and the page
        // under this one is the chat's own dark start, near black in the light theme. The theme
        // writes that into this widget's palette too, so the color is the application's.
        QPainter(this).fillRect(event->rect(), QApplication::palette().window());
        if (m_first_painted) {
            // Once: the window has painted with the placeholder in it.
            std::exchange(m_first_painted, {})();
        }
    }

private:
    std::function<void()> m_first_painted;
    BusyStrip* m_strip{nullptr};
};

PaintedPlaceholder* placeholderOf(QWidget* widget) {
    return dynamic_cast<PaintedPlaceholder*>(widget);
}

}  // namespace

struct AiChatWebView::Attempt {
    std::unique_ptr<AiChatBridge> bridge;
    std::unique_ptr<AiChatController> controller;
    std::unique_ptr<IWebHostView> view;
    /// The page's load ended well once; later load endings change nothing.
    bool loaded{false};
};

WebHostBundle aiChatBundle() {
    return WebHostBundle{
        .qrc_prefix = QLatin1String(kChatBundlePrefix),
        .entry = QLatin1String(kChatBundleEntry),
        .page_rules = QLatin1String(web_host::kChatPageRules),
    };
}

AiChatWebView::AiChatWebView(AiChatWebViewDeps deps,
                             IAiAgentSession* session,
                             AiChatControllerOptions options,
                             QWidget* parent)
    : QWidget(parent), m_deps(std::move(deps)), m_session(session), m_options(std::move(options)) {
    m_load_timer.setSingleShot(true);
    m_load_timer.setInterval(m_deps.load_timeout_ms);
    connect(&m_load_timer, &QTimer::timeout, this, [this] {
        fail(tr("The chat page did not load within %1 seconds.")
                 .arg(m_deps.load_timeout_ms / kMillisecondsPerSecond));
    });
    m_ready_timer.setSingleShot(true);
    m_ready_timer.setInterval(m_deps.ready_timeout_ms);
    connect(&m_ready_timer, &QTimer::timeout, this, [this] {
        fail(tr("The chat page was not ready within %1 seconds.")
                 .arg(m_deps.ready_timeout_ms / kMillisecondsPerSecond));
    });
    buildPages();
}

AiChatWebView::~AiChatWebView() {
    // Every web view before the widgets: each drops its sinks first, so nothing here is called
    // while it goes.
    m_attempt.reset();
    m_retired.clear();
}

AiChatController* AiChatWebView::controller() const {
    return m_attempt ? m_attempt->controller.get() : nullptr;
}

IWebHostView* AiChatWebView::webView() const {
    return m_attempt ? m_attempt->view.get() : nullptr;
}

void AiChatWebView::buildPages() {
    auto* layout = new QGridLayout(this);
    // A web page is a square window of its own: flush with the tab row's frame it covered the
    // frame's rounded corners.
    layout->setContentsMargins(
        ui::kSpacingTight, ui::kSpacingTight, ui::kSpacingTight, ui::kSpacingTight);
    m_view_host = new QWidget(this);
    auto* host_layout = new QVBoxLayout(m_view_host);
    host_layout->setContentsMargins(
        ui::kMarginNone, ui::kMarginNone, ui::kMarginNone, ui::kMarginNone);
    m_placeholder = new PaintedPlaceholder({}, this);
    m_error = new QWidget(this);
    m_error->setAutoFillBackground(true);
    auto* error_layout = new QVBoxLayout(m_error);
    error_layout->setContentsMargins(
        ui::kMarginMedium, ui::kMarginMedium, ui::kMarginMedium, ui::kMarginMedium);
    error_layout->setSpacing(ui::kSpacingMedium);
    m_error_text = new QLabel(m_error);
    m_error_text->setWordWrap(true);
    m_error_text->setTextFormat(Qt::PlainText);
    m_details = new QPushButton(tr("Details"), m_error);
    m_details->setStyleSheet(ui::kSecondaryButtonStyle);  // Retry is the filled one
    m_details->setCheckable(true);
    m_error_detail = new QLabel(m_error);
    m_error_detail->setWordWrap(true);
    m_error_detail->setTextFormat(Qt::PlainText);
    m_error_detail->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_error_detail->setForegroundRole(QPalette::PlaceholderText);
    m_error_detail->hide();
    m_retry = new QPushButton(tr("Retry"), m_error);
    connect(m_details, &QPushButton::toggled, m_error_detail, &QWidget::setVisible);
    connect(m_retry, &QPushButton::clicked, this, &AiChatWebView::retry);
    error_layout->addWidget(m_error_text);
    error_layout->addWidget(m_details, 0, Qt::AlignLeft);
    error_layout->addWidget(m_error_detail);
    error_layout->addWidget(m_retry, 0, Qt::AlignLeft);
    error_layout->addStretch(1);
    // One cell: the page under the placeholder, the error over both.
    layout->addWidget(m_view_host, 0, 0);
    layout->addWidget(m_placeholder, 0, 0);
    layout->addWidget(m_error, 0, 0);
    m_view_host->hide();
    m_placeholder->hide();
    m_error->hide();
}

QString AiChatWebView::errorText() const {
    return m_error_text->text();
}

QString AiChatWebView::errorDetail() const {
    return m_error_detail->text();
}

void AiChatWebView::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    if (m_stage == Stage::Idle) {
        startPlaceholder();
    }
}

void AiChatWebView::changeEvent(QEvent* event) {
    QWidget::changeEvent(event);
    if (event->type() == QEvent::PaletteChange && controller() != nullptr) {
        controller()->themeChanged();
    }
}

void AiChatWebView::startPlaceholder() {
    setStage(Stage::Placeholder);
    m_error->hide();
    auto* placeholder = placeholderOf(m_placeholder);
    // The web view is made only after the window has painted with the placeholder in it, on the
    // next turn of the event loop (D-C31).
    placeholder->armFirstPaint([this] { QTimer::singleShot(0, this, &AiChatWebView::createView); });
    placeholder->start();
    m_placeholder->show();
    m_placeholder->raise();
    // Shown from showEvent, after this widget's layout has run: lay it out now, so its first
    // paint fills the view instead of sitting at its size hint until the next layout pass.
    layout()->activate();
    m_placeholder->update();
}

void AiChatWebView::retry() {
    if (m_stage != Stage::Failed) {
        return;
    }
    startPlaceholder();
}

void AiChatWebView::createView() {
    if (m_stage != Stage::Placeholder) {
        return;
    }
    const WebHostAvailability availability = m_deps.availability ? m_deps.availability()
                                                                 : WebHostAvailability{};
    if (!availability.available) {
        showUnavailable(availability);
        return;
    }
    m_attempt = std::make_unique<Attempt>();
    m_attempt->bridge = std::make_unique<AiChatBridge>();
    m_attempt->controller = std::make_unique<AiChatController>(m_attempt->bridge.get(),
                                                               m_session,
                                                               wireOptionsForNewController());
    m_controller_made = true;
    connectController();
    // The host hearing the page's hello also ends its load (it can come before loadFinished).
    connect(m_attempt->bridge.get(),
            &WebHostBridge::hostReady,
            this,
            &AiChatWebView::startReadyDeadline);
    handKeptStateTo(*m_attempt->controller);
    setStage(Stage::Loading);
    m_attempt->view = m_deps.create_view ? m_deps.create_view(sinks(), m_view_host) : nullptr;
    if (!m_attempt->view) {
        fail(tr("The web view could not be made."));
        return;
    }
    m_view_host->layout()->addWidget(m_attempt->view->widget());
    m_attempt->view->widget()->show();
    m_view_host->show();
    m_placeholder->raise();
    if (const auto loaded = m_attempt->view->loadBundle(aiChatBundle(), m_attempt->bridge.get());
        !loaded) {
        fail(loaded.error());
        return;
    }
    // Chromium starting and the bundle loading count against the load deadline only; the ready
    // deadline starts when the load is over.
    m_load_timer.start();
}

AiChatControllerOptions AiChatWebView::wireOptionsForNewController() {
    AiChatControllerOptions options = m_options;
    // The mark is drawn for the device pixels of the screen this view is on now.
    options.device_pixel_ratio = devicePixelRatioF();
    if (m_access_mode) {
        // A new controller (a Retry's) starts its page on the mode the host settled, not the
        // profile's first.
        options.profile.initial_mode_id = aiChatModeIdFor(*m_access_mode);
    }
    // What the page saves is kept here too, so a controller made later restores the latest save,
    // not the state this view was made with. The view outlives every controller it makes.
    options.save_state = [this, host_save = m_options.save_state](const QJsonValue& state) {
        m_options.restored_state = state;
        if (host_save) {
            host_save(state);
        }
    };
    // Only a Retry's page is given the open chat's history at its ready: it restores a save
    // taken while idle, and the session may have gone on since. The first page shows the chat
    // from what the host posts to it.
    if (!m_controller_made) {
        options.open_chat_history = {};
    }
    return options;
}

void AiChatWebView::handKeptStateTo(AiChatController& controller) const {
    // The controller keeps each and posts it whenever its page is ready.
    if (!m_open_questions.isEmpty()) {
        controller.postOpenQuestions(m_open_questions);
    }
    if (m_selection_catalog) {
        controller.postSelectionCatalog(*m_selection_catalog);
    }
    if (m_session_info) {
        controller.postSessionInfo(m_session_info->first, m_session_info->second);
    }
    if (m_surface_state) {
        controller.postSurfaceState(m_surface_state->first, m_surface_state->second);
    }
}

void AiChatWebView::setAccessMode(AiAccessMode mode) {
    if (aiChatModeIdFor(mode).isEmpty()) {
        logWarning("AI chat: the host settled no access mode");
        return;
    }
    m_access_mode = mode;
    if (controller() != nullptr) {
        controller()->setAccessMode(mode);
    }
}

void AiChatWebView::postSelectionCatalog(const AiChatSelectionCatalog& catalog) {
    const auto allowed = aiCheckHostMessage(aiSelectionCatalogMessage(catalog));
    if (controller() != nullptr) {
        // The controller refuses and logs a bad one on its own.
        controller()->postSelectionCatalog(catalog);
    } else if (!allowed) {
        logWarning("AI chat: the model picker's choices were refused ({})",
                   allowed.error().toStdString());
    }
    if (allowed) {
        m_selection_catalog = catalog;
    }
}

void AiChatWebView::postSessionInfo(const QString& model_id, const QString& session_id) {
    m_session_info = std::pair(model_id, session_id);
    if (controller() != nullptr) {
        controller()->postSessionInfo(model_id, session_id);
    }
}

void AiChatWebView::postSessionList(const QJsonObject& message) const {
    if (controller() != nullptr) {
        controller()->postSessionList(message);
    }
}

void AiChatWebView::postHistoryLoaded(const QJsonObject& message) const {
    if (controller() != nullptr) {
        controller()->postHistoryLoaded(message);
    }
}

void AiChatWebView::postSurfaceState(const QString& session_id, qint64 attachment_epoch) {
    m_surface_state = std::pair(session_id, attachment_epoch);
    if (controller() != nullptr) {
        controller()->postSurfaceState(session_id, attachment_epoch);
    }
}

void AiChatWebView::postConversationCleared() {
    // A controller made later starts clean: nothing of the old conversation is restored on its
    // page, and no reset is queued for it.
    m_options.restored_state = QJsonValue(QJsonValue::Null);
    m_open_questions = QJsonObject();
    m_session_info.reset();
    m_surface_state.reset();
    if (controller() != nullptr) {
        controller()->postConversationCleared();
    }
}

void AiChatWebView::postOpenQuestions(const QJsonObject& message) {
    const auto refused = AiChatController::openQuestionsRefusal(message);
    if (controller() != nullptr) {
        // The controller refuses and logs a bad one on its own.
        controller()->postOpenQuestions(message);
    } else if (refused) {
        logWarning("AI chat: open questions for the page were refused ({})",
                   refused->toStdString());
    }
    // The snapshot is whole each time, so the latest good one is all a new controller needs.
    if (!refused) {
        m_open_questions = message;
    }
}

WebHostViewSinks AiChatWebView::sinks() {
    return WebHostViewSinks{
        .link_activated = [this](const QUrl& url) { Q_EMIT externalLinkRequested(url); },
        .link_refused = {},
        .page_failed = {},
        .page_gone = [this](const QString& reason) { pageStopped(reason); },
        .load_finished = [this](bool ok) { loadEnded(ok); },
        .content_ready = {},
    };
}

void AiChatWebView::connectController() {
    const AiChatController* controller = m_attempt->controller.get();
    connect(controller, &AiChatController::ready, this, &AiChatWebView::pageReady);
    connect(controller, &AiChatController::contractError, this, &AiChatWebView::fail);
    connect(controller,
            &AiChatController::modeSelectionRequested,
            this,
            &AiChatWebView::modeSelectionRequested);
    connect(
        controller, &AiChatController::statusTextChanged, this, &AiChatWebView::statusTextChanged);
    // The context meter's words go to the main window's status bar while the chat is shown
    // (D-C11); the page keeps only its in-transcript status.
    connect(controller,
            &AiChatController::statusTextChanged,
            this,
            [this](const QString& text, const QString& level) {
                const QString shown = level == QLatin1String("none") ? QString() : text;
                PanelChrome::of(this)->setSecondary(
                    QLatin1String(kContextStatusKey), shown, {}, contextTone(level));
            });
    // One path per source: the page's openExternal carries its exact text; a link clicked in the
    // page comes from the web view itself (sinks().link_activated).
    connect(controller,
            &AiChatController::externalHrefRequested,
            this,
            &AiChatWebView::externalHrefRequested);
    connect(controller,
            &AiChatController::newConversationRequested,
            this,
            &AiChatWebView::newConversationRequested);
    connect(controller, &AiChatController::copyRequested, this, [](const QString& text) {
        QGuiApplication::clipboard()->setText(text);
    });
    connect(controller, &AiChatController::approvalWaiting, this, &AiChatWebView::approvalWaiting);
    connect(controller,
            &AiChatController::hostActionRequested,
            this,
            &AiChatWebView::hostActionRequested);
    connect(
        controller, &AiChatController::accountsRequested, this, &AiChatWebView::accountsRequested);
    connect(controller,
            &AiChatController::accessModeRequested,
            this,
            &AiChatWebView::accessModeRequested);
    connect(controller,
            &AiChatController::selectionRequested,
            this,
            &AiChatWebView::selectionRequested);
    connect(controller, &AiChatController::reportWritten, this, &AiChatWebView::reportWritten);
}

void AiChatWebView::loadEnded(bool ok) {
    if (controller() == nullptr || m_stage != Stage::Loading) {
        return;
    }
    if (m_attempt->loaded || controller()->state() != AiChatController::State::Loading) {
        // A later load ending (a refused navigation ends one too) changes nothing once the page
        // has loaded or the handshake has begun.
        return;
    }
    if (!ok) {
        fail(tr("The chat page did not load."));
        return;
    }
    // Loaded is not listening: the page's first state goes on the bridge's hostReady (the
    // controller's), and the ready deadline runs from here until the page is ready.
    m_attempt->loaded = true;
    startReadyDeadline();
}

void AiChatWebView::startReadyDeadline() {
    // The load deadline runs only while the load is in progress: once it has stopped, the ready
    // deadline has started already (a reload's hello changes nothing).
    if (m_stage != Stage::Loading || !m_load_timer.isActive()) {
        return;
    }
    m_load_timer.stop();
    m_ready_timer.start();
}

void AiChatWebView::pageReady() {
    if (m_stage != Stage::Loading) {
        return;
    }
    m_load_timer.stop();
    m_ready_timer.stop();
    placeholderOf(m_placeholder)->stop();
    m_placeholder->hide();
    setStage(Stage::Ready);
}

void AiChatWebView::fail(const QString& detail) {
    failAs(tr("The AI chat could not start."), "the chat did not start", detail);
}

void AiChatWebView::pageStopped(const QString& detail) {
    failAs(tr("The AI chat stopped."), "the chat page stopped", detail);
}

void AiChatWebView::failAs(const QString& headline, std::string_view what, const QString& detail) {
    if (m_stage == Stage::Failed || m_stage == Stage::Unavailable) {
        return;
    }
    logWarning("AI chat: {} ({})", what, detail.toStdString());
    tearDown();
    showError(headline, detail, true);
    setStage(Stage::Failed);
}

void AiChatWebView::showUnavailable(const WebHostAvailability& availability) {
    logWarning("AI chat: the web host is not available ({})", availability.detail.toStdString());
    tearDown();
    showError(availability.user_reason.isEmpty() ? QString::fromLatin1(kWebHostUnavailableReason)
                                                 : availability.user_reason,
              availability.detail,
              false);
    setStage(Stage::Unavailable);
}

void AiChatWebView::showError(const QString& text, const QString& detail, bool can_retry) {
    placeholderOf(m_placeholder)->stop();
    m_placeholder->hide();
    m_view_host->hide();
    m_error_text->setText(text);
    m_error_detail->setText(detail);
    m_details->setChecked(false);
    m_details->setVisible(!detail.isEmpty());
    m_retry->setVisible(can_retry);
    m_error->show();
    m_error->raise();
}

void AiChatWebView::tearDown() {
    m_load_timer.stop();
    m_ready_timer.stop();
    if (!m_attempt) {
        return;
    }
    m_attempt->controller->disconnect(this);
    m_attempt->bridge->disconnect(this);
    if (m_attempt->view && m_attempt->view->widget() != nullptr) {
        m_attempt->view->widget()->hide();
    }
    m_retired.push_back(std::move(m_attempt));
    QTimer::singleShot(0, this, [this] { m_retired.clear(); });
}

void AiChatWebView::setStage(Stage stage) {
    if (m_stage == stage) {
        return;
    }
    m_stage = stage;
    Q_EMIT stageChanged(stage);
}

void AiChatWebView::approvalWaiting() {
    QWidget* const top = window();
    if (top != nullptr && !top->isActiveWindow()) {
        QApplication::alert(top);
    }
}

}  // namespace sak::ai
