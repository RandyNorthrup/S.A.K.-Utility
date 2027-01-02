// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file web_host_view.cpp
/// @brief WebHostView: one off-the-record profile and one page, created on first use; never
///        shared, so two TRUSTED consumers never share a profile.

#include "sak/web_host_view.h"

#include "sak/style_constants.h"
#include "sak/web_host_internal.h"
#include "sak/web_host_manifest.h"
#include "sak/web_host_style_constants.h"

#include <QApplication>
#include <QColor>
#include <QEvent>
#include <QFile>
#include <QFont>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QVBoxLayout>
#include <QWebChannel>
#include <QWebEngineDownloadRequest>
#include <QWebEngineLoadingInfo>
#include <QWebEngineProfile>
#include <QWebEngineScript>
#include <QWebEngineScriptCollection>
#include <QWebEngineView>

#include <utility>

namespace sak {

namespace {

/// A showContent that showed nothing, and why.
ShowContentResult contentRefused(const QString& error) {
    ShowContentResult result;
    result.error = error;
    return result;
}

/// Refusals logged one by one per view; past this a page that keeps asking (an image grid, a
/// retry loop) is logged once more, as a count, rather than flooding the log.
constexpr int kMaxLoggedRefusals = 64;

/// The theme script's name in the page's script collection, so a theme change replaces it.
constexpr auto kThemeScriptName = "sak-theme";
/// The script that gives a page S.A.K.'s scroll bars and its bundle's own rules
/// (WebHostBundle::page_rules).
constexpr auto kPageRulesScriptName = "sak-page-rules";
/// The bridge world's script (qwebchannel.js and web_host::bridgeWorldScript).
constexpr auto kBridgeScriptName = "sak-bridge";
/// QtWebChannel's client, compiled into Qt WebEngine's resources.
constexpr auto kChannelScriptResource = ":/qtwebchannel/qwebchannel.js";

web_host::ThemeInputs currentThemeInputs() {
    const QFont font = QApplication::font();
    return {
        .mode = ui::usingDarkUiTheme() ? web_host::ThemeMode::Dark : web_host::ThemeMode::Light,
        .font_family = font.family(),
        .font_point_size = font.pointSizeF(),
    };
}

}  // namespace

/// The view's state. Every QtWebEngine object is made on the first loadBundle or showContent.
struct WebHostViewPrivate {
    WebHostViewPrivate(WebHostProfile chosen, WebHostServices given)
        : profile(chosen), services(std::move(given)) {}

    WebHostProfile profile;
    WebHostServices services;
    QString label;
    QWebEngineProfile* web_profile{nullptr};
    web_host::WebHostPage* page{nullptr};
    QWebEngineView* view{nullptr};
    /// UNTRUSTED: the one host document the interceptor lets through, once (W-D11).
    std::shared_ptr<web_host::HostDocumentAllowance> allowance =
        std::make_shared<web_host::HostDocumentAllowance>();
    /// TRUSTED: the bundle, the consumer's bridge and the proxy the page reaches (W-D14).
    WebHostBundle bundle;
    QPointer<WebHostBridge> bridge;
    QPointer<WebHostBridgeProxy> proxy;
    QPointer<QWebChannel> channel;
    QString channel_script;
    QWidget* bridge_error{nullptr};
    bool bridge_lost{false};
    bool content_pending{false};
    bool closing{false};
    int logged_refusals{0};
    bool started{false};
};

WebHostView::WebHostView(Profile profile, WebHostServices services, QWidget* parent)
    : QWidget(parent)
    , m_private(std::make_unique<WebHostViewPrivate>(profile, std::move(services))) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(ui::kMarginNone, ui::kMarginNone, ui::kMarginNone, ui::kMarginNone);
    layout->setSpacing(ui::kSpacingNone);
}

WebHostView::~WebHostView() {
    // Nothing reports a loss while the view goes, and nothing outlives it that calls back into
    // it: the proxy first (its destroyed connection names this view), then the page before its
    // profile, which is a child of this widget.
    m_private->closing = true;
    if (!m_private->proxy.isNull()) {
        disconnect(m_private->proxy.data(), nullptr, this, nullptr);
        delete m_private->proxy.data();
    }
    if (m_private->view != nullptr) {
        m_private->view->setPage(nullptr);
    }
    delete m_private->page;
    m_private->page = nullptr;
}

WebHostView::Profile WebHostView::profile() const {
    return m_private->profile;
}

std::expected<void, QString> WebHostView::loadBundle(const WebHostBundle& bundle,
                                                     WebHostBridge* bridge) {
    if (m_private->profile != Profile::Trusted) {
        return std::unexpected(QStringLiteral(
            "A content view cannot load a S.A.K. page; S.A.K.'s pages use a trusted view."));
    }
    if (const auto ready = checkCanStart(); !ready) {
        return ready;
    }
    if (const auto checked = web_host::checkBundle(bundle); !checked) {
        return checked;
    }
    const QString name = web_host::bundleName(bundle);
    if (bridge == nullptr) {
        return std::unexpected(QStringLiteral("The %1 page was given no bridge object.").arg(name));
    }
    // qrc: serves the bundle as it is compiled in (W-D10), so it is checked here, once, before
    // anything loads: every file the bytes its manifest.json lists, and the entry carrying the
    // policy built from that manifest (its scripts' SHA-256) first, with no inline script.
    if (const auto pinned = web_host::checkTrustedBundle(bundle); !pinned) {
        return std::unexpected(pinned.error());
    }
    QFile channel_script{QLatin1String(kChannelScriptResource)};
    if (!channel_script.open(QIODevice::ReadOnly)) {
        return std::unexpected(
            QStringLiteral("Qt WebEngine's channel script %1 could not be read; the %2 page "
                           "cannot reach S.A.K.")
                .arg(channel_script.fileName(), name));
    }
    m_private->label = name;
    m_private->bundle = bundle;
    m_private->bridge = bridge;
    m_private->channel_script = QString::fromUtf8(channel_script.readAll());
    if (const auto started = startPage(bundle); !started) {
        return started;
    }
    connect(bridge, &WebHostBridge::refused, this, [this](const QString& reason) {
        refuse(reason);
    });
    installBridgeScript(m_private->channel_script);
    publishBridge();
    loadInitial(web_host::bundleEntryUrl(bundle));
    return {};
}

void WebHostView::publishBridge() {
    // The page's bridge world reaches this proxy only: receive and hostMessage, behind the flood
    // guard. Its loss (the consumer's bridge destroyed, or the proxy itself) stops the bridge and
    // is reported once.
    WebHostBridgeProxy::Sinks sinks{
        .refuse = refusalSink(),
        .lost = [this](const QString& reason) { bridgeLost(reason, false); },
    };
    auto* proxy = new WebHostBridgeProxy(m_private->bridge.data(),
                                         std::move(sinks),
                                         WebHostBridgeProxy::Clock(),
                                         web_host::FloodLimits(),
                                         this);
    m_private->proxy = proxy;
    connect(proxy, &QObject::destroyed, this, [this] {
        if (!m_private->closing) {
            bridgeLost(QStringLiteral("The %1 page's bridge object was destroyed; the page no "
                                      "longer reaches S.A.K.")
                           .arg(m_private->label),
                       !m_private->bridge.isNull());
        }
    });
    auto* channel = new QWebChannel(m_private->page);
    channel->registerObject(QLatin1String(web_host::kBridgeObjectName), proxy);
    m_private->channel = channel;
    m_private->page->setWebChannel(channel, web_host::kSakBridgeWorld);
}

void WebHostView::bridgeLost(const QString& reason, bool can_retry) {
    if (m_private->bridge_lost) {
        return;
    }
    m_private->bridge_lost = true;
    refuse(reason);
    if (m_private->page != nullptr) {
        m_private->page->setWebChannel(nullptr, web_host::kSakBridgeWorld);
    }
    if (!m_private->channel.isNull()) {
        m_private->channel->deleteLater();
    }
    if (!m_private->proxy.isNull()) {
        disconnect(m_private->proxy.data(), nullptr, this, nullptr);
        m_private->proxy->deleteLater();
    }
    // A plain message in place of the page, and Retry while the consumer's bridge is there.
    delete m_private->bridge_error;
    m_private->bridge_error = new QWidget(this);
    auto* layout = new QVBoxLayout(m_private->bridge_error);
    layout->setContentsMargins(
        ui::kMarginMedium, ui::kMarginMedium, ui::kMarginMedium, ui::kMarginMedium);
    layout->setSpacing(ui::kSpacingMedium);
    auto* message = new QLabel(reason, m_private->bridge_error);
    message->setWordWrap(true);
    message->setTextFormat(Qt::PlainText);
    layout->addWidget(message);
    if (can_retry) {
        auto* retry = new QPushButton(tr("Retry"), m_private->bridge_error);
        connect(retry, &QPushButton::clicked, this, &WebHostView::retryBridge);
        layout->addWidget(retry, 0, Qt::AlignLeft);
    }
    layout->addStretch(1);
    if (m_private->view != nullptr) {
        m_private->view->hide();
    }
    this->layout()->addWidget(m_private->bridge_error);
}

void WebHostView::retryBridge() {
    if (m_private->bridge.isNull() || m_private->page == nullptr) {
        return;
    }
    m_private->bridge_error->hide();
    m_private->bridge_error->deleteLater();
    m_private->bridge_error = nullptr;
    m_private->bridge_lost = false;
    m_private->view->show();
    publishBridge();
    loadInitial(web_host::bundleEntryUrl(m_private->bundle));
}

ShowContentResult WebHostView::showContent(const WebHostContent& content) {
    if (m_private->profile != Profile::Untrusted) {
        return contentRefused(QStringLiteral(
            "A trusted view cannot show outside content; content uses an untrusted view."));
    }
    if (const auto prepared = checkPrepared(); !prepared) {
        return contentRefused(prepared.error());
    }
    const auto document = web_host::inlineContentDocument(content);
    if (!document) {
        return contentRefused(document.error());
    }
    m_private->label = QStringLiteral("content");
    if (!m_private->started) {
        if (const auto started = startPage({}); !started) {
            return contentRefused(started.error());
        }
    }
    for (const QString& reason : document->left_out) {
        warn(QStringLiteral("Web host (content): %1").arg(reason));
    }
    // A new document replaces the allowance: one not spent yet is revoked (R1).
    m_private->allowance->expect(document->url);
    m_private->content_pending = true;
    loadInitial(document->url);
    return {
        .ok = true,
        .error = {},
        .text_only = document->text_only,
        .left_out = document->text_only ? static_cast<int>(content.images.size())
                                        : static_cast<int>(document->left_out.size()),
        .reasons = document->left_out,
    };
}

void WebHostView::applyTheme() {
    if (m_private->page == nullptr) {
        return;
    }
    if (m_private->profile == Profile::Untrusted) {
        // Email is shown on white in both themes, as mail clients show it (R4); the document asks
        // for the light color scheme. The themed frame around it is the consumer's.
        m_private->page->setBackgroundColor(QColor(Qt::white));
        return;
    }
    const web_host::ThemeInputs inputs = currentThemeInputs();
    m_private->page->setBackgroundColor(QColor(web_host::windowColor(inputs.mode)));
    installThemeScript();
    // The application's own world: the page's scripts cannot see or replace this call.
    m_private->page->runJavaScript(web_host::themeUpdateScript(inputs),
                                   QWebEngineScript::ApplicationWorld);
}

void WebHostView::installThemeScript() {
    // qrc: serves the page as it is (W-D10): the theme reaches it as this script, run in the
    // application's own world when the document is ready, and replaced on a theme change.
    QWebEngineScriptCollection& scripts = m_private->page->scripts();
    for (const QWebEngineScript& old : scripts.find(QLatin1String(kThemeScriptName))) {
        scripts.remove(old);
    }
    QWebEngineScript script;
    script.setName(QLatin1String(kThemeScriptName));
    script.setInjectionPoint(QWebEngineScript::DocumentReady);
    script.setWorldId(QWebEngineScript::ApplicationWorld);
    script.setRunsOnSubFrames(false);
    script.setSourceCode(web_host::themeUpdateScript(currentThemeInputs()));
    scripts.insert(script);
}

void WebHostView::installPageRulesScript(const QString& rules) {
    QWebEngineScript script;
    script.setName(QLatin1String(kPageRulesScriptName));
    script.setInjectionPoint(QWebEngineScript::DocumentReady);
    script.setWorldId(QWebEngineScript::ApplicationWorld);
    script.setRunsOnSubFrames(false);
    script.setSourceCode(web_host::pageRulesScript(rules));
    m_private->page->scripts().insert(script);
}

void WebHostView::installBridgeScript(const QString& channel_script) {
    // The bridge's own world, before the page's first script (W-D14): QtWebChannel's client and
    // the bridge script. The page's world never gets the transport.
    QWebEngineScript script;
    script.setName(QLatin1String(kBridgeScriptName));
    script.setInjectionPoint(QWebEngineScript::DocumentCreation);
    script.setWorldId(web_host::kSakBridgeWorld);
    script.setRunsOnSubFrames(false);
    script.setSourceCode(channel_script + QLatin1Char('\n') + web_host::bridgeWorldScript());
    m_private->page->scripts().insert(script);
}

void WebHostView::changeEvent(QEvent* event) {
    QWidget::changeEvent(event);
    if (event->type() == QEvent::PaletteChange) {
        applyTheme();
    }
}

std::expected<void, QString> WebHostView::checkPrepared() const {
    // The program's folders and log come in through WebHostServices (R5): without them the view
    // could neither put the working directory back nor say why it refused.
    const WebHostServices& services = m_private->services;
    if (services.child_working_directory.isEmpty() || !services.engine_folder ||
        !services.log_warning) {
        return std::unexpected(QStringLiteral(
            "The web host was not given the program's folders and log, so no page is shown."));
    }
    if (WebHostRuntime::isPrepared()) {
        return {};
    }
    // The run's own refusal (a debugging port asked for, the sandbox turned off) when there is
    // one: the view says that, and the rest of S.A.K. runs.
    const QString refused = WebHostRuntime::refusalReason();
    return std::unexpected(
        refused.isEmpty()
            ? QStringLiteral(
                  "The web host was not prepared when the application started, so no page is "
                  "shown.")
            : refused);
}

std::expected<void, QString> WebHostView::checkCanStart() const {
    if (const auto prepared = checkPrepared(); !prepared) {
        return prepared;
    }
    if (m_private->started) {
        return std::unexpected(
            QStringLiteral("A view shows one page; a second page needs a view of its own."));
    }
    return {};
}

std::expected<void, QString> WebHostView::startPage(const WebHostBundle& bundle) {
    // W-D7: the profile and the view are made in the run folder's webwd; the working directory is
    // childWorkingDirectory() again when this returns, on every path.
    return web_host::createEngineObjects(m_private->services,
                                         [this, &bundle] { return createPage(bundle); });
}

std::expected<void, QString> WebHostView::createPage(const WebHostBundle& bundle) {
    const WebHostProfile profile = m_private->profile;
    QString refusal;
    m_private->web_profile = web_host::createProfile(
        profile, this, [&refusal](const QString& reason) { refusal = reason; });
    if (m_private->web_profile == nullptr) {
        return std::unexpected(refusal);
    }
    m_private->started = true;
    // This view's own profile, never shared: a TRUSTED consumer's interceptor admits its own
    // bundle prefix only; an UNTRUSTED one, its host document once.
    m_private->web_profile->setUrlRequestInterceptor(new web_host::RequestInterceptor(
        {.profile = profile, .bundle = bundle, .allowance = m_private->allowance},
        refusalSink(),
        m_private->web_profile));
    connect(m_private->web_profile,
            &QWebEngineProfile::downloadRequested,
            this,
            [this](QWebEngineDownloadRequest* download) {
                download->cancel();
                refuse(QStringLiteral("The page tried to download a file; it was refused."));
            });
    m_private->page = new web_host::WebHostPage(
        m_private->web_profile,
        {
            .refuse = refusalSink(),
            .link_activated = [this](const QUrl& url) { Q_EMIT linkActivated(url); },
            .link_refused =
                [this](const QUrl& url, const QString& reason) {
                    warn(QStringLiteral("Web host (%1): %2").arg(m_private->label, reason));
                    Q_EMIT linkRefused(url, reason);
                },
        },
        nullptr);
    connectPage();
    if (profile == WebHostProfile::Trusted) {
        installPageRulesScript(QLatin1String(web_host::kPageScrollBarRules) + bundle.page_rules);
    }
    m_private->view = new QWebEngineView(this);
    m_private->view->setContextMenuPolicy(Qt::NoContextMenu);
    m_private->view->setPage(m_private->page);
    layout()->addWidget(m_private->view);
    setFocusProxy(m_private->view);
    return {};
}

void WebHostView::connectPage() {
    connect(m_private->page, &QWebEnginePage::loadFinished, this, [this](bool ok) {
        Q_EMIT loadFinished(ok);
    });
    // The view's own load, by its URL: a refused navigation also ends a load (loadFinished),
    // and a replaced document's late end is not this one's.
    connect(m_private->page,
            &QWebEnginePage::loadingChanged,
            this,
            [this](const QWebEngineLoadingInfo& info) {
                if (info.status() != QWebEngineLoadingInfo::LoadStartedStatus) {
                    loadEnded(info.url(),
                              info.status() == QWebEngineLoadingInfo::LoadSucceededStatus);
                }
            });
    connect(m_private->page,
            &QWebEnginePage::renderProcessTerminated,
            this,
            [this](QWebEnginePage::RenderProcessTerminationStatus status, int exit_code) {
                const QString reason =
                    QStringLiteral("The %1 page's renderer stopped (status %2, exit code %3).")
                        .arg(m_private->label)
                        .arg(static_cast<int>(status))
                        .arg(exit_code);
                // Logged exactly once, whatever came before: by refuse() while its cap lasts,
                // here once the cap is spent. A page that is gone is never one refusal of many.
                if (m_private->logged_refusals >= kMaxLoggedRefusals) {
                    warn(QStringLiteral("Web host (%1): %2").arg(m_private->label, reason));
                }
                // A refusal as before (every consumer's page_failed hears it as it did), then
                // pageGone, unless a consumer deleted the view in between.
                const QPointer<WebHostView> self(this);
                refuse(reason);
                if (!self.isNull()) {
                    Q_EMIT pageGone(reason);
                }
            });
}

void WebHostView::loadEnded(const QUrl& url, bool ok) {
    const QUrl expected = m_private->page->expectedInitialLoad();
    if (expected.isEmpty() || url != expected) {
        return;
    }
    m_private->page->initialLoadEnded();
    if (!ok) {
        refuse(QStringLiteral("The %1 page did not load.").arg(m_private->label));
    }
    if (m_private->content_pending) {
        m_private->content_pending = false;
        Q_EMIT contentReady(ok);
    }
}

void WebHostView::loadInitial(const QUrl& url) {
    applyTheme();
    m_private->page->expectInitialLoad(url);
    m_private->page->setUrl(url);
}

web_host::RefusalSink WebHostView::refusalSink() {
    return [this](const QString& reason) {
        refuse(reason);
    };
}

void WebHostView::refuse(const QString& reason) {
    ++m_private->logged_refusals;
    if (m_private->logged_refusals <= kMaxLoggedRefusals) {
        warn(QStringLiteral("Web host (%1): %2").arg(m_private->label, reason));
    } else if (m_private->logged_refusals == kMaxLoggedRefusals + 1) {
        warn(QStringLiteral("Web host (%1): further refusals are not logged one by one")
                 .arg(m_private->label));
    }
    Q_EMIT pageFailed(reason);
}

void WebHostView::warn(const QString& line) const {
    // checkPrepared refuses a view without a log before anything can be refused or left out.
    if (m_private->services.log_warning) {
        m_private->services.log_warning(line);
    }
}

}  // namespace sak
