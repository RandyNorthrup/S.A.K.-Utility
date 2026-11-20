// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file ai_fake_chat_web_view.h
/// @brief A fake web host view for tests of an AiChatWebView's owner: it makes no web view, and
/// records each view made, each bundle load and the bridge, so a test can bring the page ready
/// and read what the host posted to it; it can also be unavailable, refuse the bundle, and run on
/// short deadlines, for the chat view's own tests.

#pragma once

#include "sak/ai_chat/ai_chat_web_view.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QPointer>
#include <QSignalSpy>
#include <QString>
#include <QWidget>

#include <memory>
#include <utility>

namespace sak::test {

/// What the fake web views saw.
struct FakeChatViewLog {
    /// How often the view asked whether the web host can load.
    int availability_calls{0};
    int made{0};
    int destroyed{0};
    /// Bundle loads, every view's: a page that was not reloaded was loaded once.
    int loads{0};
    QList<sak::WebHostViewSinks> sinks;
    QPointer<sak::WebHostBridge> bridge;
    /// The qrc prefix of the last bundle loaded.
    QString bundle_prefix;
    /// Not empty: loadBundle refuses with these words.
    QString load_refusal;
};

class FakeChatWebView final : public sak::IWebHostView {
public:
    FakeChatWebView(FakeChatViewLog* log, sak::WebHostViewSinks sinks, QWidget* parent)
        : m_log(log), m_widget(new QWidget(parent)) {
        ++m_log->made;
        m_log->sinks.append(std::move(sinks));
    }
    ~FakeChatWebView() override {
        ++m_log->destroyed;
        delete m_widget.data();
    }
    FakeChatWebView(const FakeChatWebView&) = delete;
    FakeChatWebView& operator=(const FakeChatWebView&) = delete;
    FakeChatWebView(FakeChatWebView&&) = delete;
    FakeChatWebView& operator=(FakeChatWebView&&) = delete;

    std::expected<void, QString> loadBundle(const sak::WebHostBundle& bundle,
                                            sak::WebHostBridge* bridge) override {
        ++m_log->loads;
        m_log->bundle_prefix = bundle.qrc_prefix;
        m_log->bridge = bridge;
        if (!m_log->load_refusal.isEmpty()) {
            return std::unexpected(m_log->load_refusal);
        }
        return {};
    }
    sak::ShowContentResult showContent(const sak::WebHostContent& /*content*/) override {
        return {};
    }
    void applyTheme() override {}
    [[nodiscard]] QWidget* widget() const override { return m_widget.data(); }
    [[nodiscard]] sak::WebHostProfile profile() const override {
        return sak::WebHostProfile::Trusted;
    }

private:
    FakeChatViewLog* m_log;
    QPointer<QWidget> m_widget;
};

/// The chat view's web host deps on the fake: every view a FakeChatWebView. Unavailable
/// (@p available false), the web host says the product's reason with a missing-module detail.
/// @p ready_timeout_ms and @p load_timeout_ms are the view's deadlines.
inline sak::ai::AiChatWebViewDeps fakeChatViewDeps(
    FakeChatViewLog& log,
    bool available = true,
    int ready_timeout_ms = sak::ai::kAiChatReadyTimeoutMs,
    int load_timeout_ms = sak::ai::kAiChatLoadTimeoutMs) {
    sak::ai::AiChatWebViewDeps deps;
    deps.availability = [&log, available] {
        ++log.availability_calls;
        sak::WebHostAvailability availability;
        availability.available = available;
        if (!available) {
            availability.user_reason = QString::fromLatin1(sak::kWebHostUnavailableReason);
            availability.detail =
                QStringLiteral("sak_web_host.dll: The specified module could not be found.");
        }
        return availability;
    };
    deps.create_view = [&log](sak::WebHostViewSinks sinks, QWidget* parent) {
        return std::unique_ptr<sak::IWebHostView>(
            new FakeChatWebView(&log, std::move(sinks), parent));
    };
    deps.ready_timeout_ms = ready_timeout_ms;
    deps.load_timeout_ms = load_timeout_ms;
    return deps;
}

/// Shows the page as ready: loaded, hello answered, ready said.
inline void bringChatPageReady(FakeChatViewLog& log) {
    log.sinks.last().load_finished(true);
    log.bridge->helloAnswered();
    log.bridge->receive(QStringLiteral(R"({"type":"ready"})"));
}

/// The messages @p spy (on WebHostBridge::hostMessage) saw the page receive, in order.
inline QList<QJsonObject> postedChatMessages(const QSignalSpy& spy) {
    QList<QJsonObject> messages;
    for (const QList<QVariant>& call : spy) {
        messages.append(QJsonDocument::fromJson(call.at(0).toString().toUtf8()).object());
    }
    return messages;
}

}  // namespace sak::test
