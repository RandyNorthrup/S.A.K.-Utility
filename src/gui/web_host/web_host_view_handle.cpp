// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file web_host_view_handle.cpp
/// @brief createWebHostView (R5): a WebHostView behind the plain IWebHostView interface, so a
///        consumer that delay-loads sak_web_host.dll imports one function and no data.

#include "sak/web_host_view.h"

#include <QPointer>

#include <utility>

namespace sak {

namespace {

/// Owns one WebHostView (a child of the consumer's widget) and forwards its signals to the
/// consumer's sinks. Destroyed: the sinks are dropped first, so nothing the view still emits
/// while it goes reaches a consumer that is already tearing down, then the view is deleted.
class WebHostViewHandle final : public IWebHostView {
public:
    WebHostViewHandle(WebHostProfile profile,
                      WebHostServices services,
                      WebHostViewSinks sinks,
                      QWidget* parent)
        : m_sinks(std::move(sinks))
        , m_view(new WebHostView(profile, std::move(services), parent))
        , m_profile(profile) {
        connectSinks();
    }

    ~WebHostViewHandle() override {
        // Every forwarding lambda reads m_sinks: emptied, they call nothing.
        m_sinks = {};
        if (!m_view.isNull()) {
            delete m_view.data();
        }
    }

    WebHostViewHandle(const WebHostViewHandle&) = delete;
    WebHostViewHandle& operator=(const WebHostViewHandle&) = delete;
    WebHostViewHandle(WebHostViewHandle&&) = delete;
    WebHostViewHandle& operator=(WebHostViewHandle&&) = delete;

    std::expected<void, QString> loadBundle(const WebHostBundle& bundle,
                                            WebHostBridge* bridge) override {
        if (m_view.isNull()) {
            return std::unexpected(goneReason());
        }
        return m_view->loadBundle(bundle, bridge);
    }

    ShowContentResult showContent(const WebHostContent& content) override {
        if (m_view.isNull()) {
            ShowContentResult result;
            result.error = goneReason();
            return result;
        }
        return m_view->showContent(content);
    }

    void applyTheme() override {
        if (!m_view.isNull()) {
            m_view->applyTheme();
        }
    }

    [[nodiscard]] QWidget* widget() const override { return m_view.data(); }

    [[nodiscard]] WebHostProfile profile() const override { return m_profile; }

private:
    /// Its parent widget can delete the view before this handle goes.
    static QString goneReason() {
        return QStringLiteral(
            "The web view was deleted with the window that held it; make a new one.");
    }

    void connectSinks() {
        const WebHostView* view = m_view.data();
        QObject::connect(view, &WebHostView::linkActivated, view, [this](const QUrl& url) {
            if (m_sinks.link_activated) {
                m_sinks.link_activated(url);
            }
        });
        QObject::connect(
            view, &WebHostView::linkRefused, view, [this](const QUrl& url, const QString& reason) {
                if (m_sinks.link_refused) {
                    m_sinks.link_refused(url, reason);
                }
            });
        QObject::connect(view, &WebHostView::pageFailed, view, [this](const QString& reason) {
            if (m_sinks.page_failed) {
                m_sinks.page_failed(reason);
            }
        });
        QObject::connect(view, &WebHostView::pageGone, view, [this](const QString& reason) {
            if (m_sinks.page_gone) {
                m_sinks.page_gone(reason);
            }
        });
        QObject::connect(view, &WebHostView::loadFinished, view, [this](bool ok) {
            if (m_sinks.load_finished) {
                m_sinks.load_finished(ok);
            }
        });
        QObject::connect(view, &WebHostView::contentReady, view, [this](bool ok) {
            if (m_sinks.content_ready) {
                m_sinks.content_ready(ok);
            }
        });
    }

    WebHostViewSinks m_sinks;
    QPointer<WebHostView> m_view;
    WebHostProfile m_profile;
};

}  // namespace

std::unique_ptr<IWebHostView> createWebHostView(WebHostProfile profile,
                                                WebHostServices services,
                                                WebHostViewSinks sinks,
                                                QWidget* parent) {
    return std::make_unique<WebHostViewHandle>(
        profile, std::move(services), std::move(sinks), parent);
}

}  // namespace sak
