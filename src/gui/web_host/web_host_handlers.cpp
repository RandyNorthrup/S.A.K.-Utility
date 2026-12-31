// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file web_host_handlers.cpp
/// @brief The profile and the request interceptor: each asks the policy and does what it says.

#include "sak/web_host_internal.h"
#include "sak/web_host_runtime.h"

#include <QWebEngineProfile>
#include <QWebEngineSettings>
#include <QWebEngineUrlRequestInfo>

#include <array>

namespace sak::web_host {

namespace {

struct SettingsAttribute {
    QWebEngineSettings::WebAttribute attribute{};
    bool ProfileSettings::* value{nullptr};
};

/// Each QWebEngineSettings attribute and the policy field that sets it.
constexpr auto kSettingsAttributes = std::to_array<SettingsAttribute>({
    {.attribute = QWebEngineSettings::JavascriptEnabled, .value = &ProfileSettings::javascript},
    {
        .attribute = QWebEngineSettings::JavascriptCanOpenWindows,
        .value = &ProfileSettings::javascript_can_open_windows,
    },
    {
        .attribute = QWebEngineSettings::JavascriptCanAccessClipboard,
        .value = &ProfileSettings::javascript_can_access_clipboard,
    },
    {
        .attribute = QWebEngineSettings::JavascriptCanPaste,
        .value = &ProfileSettings::javascript_can_paste,
    },
    {
        .attribute = QWebEngineSettings::LocalContentCanAccessRemoteUrls,
        .value = &ProfileSettings::local_content_can_access_remote_urls,
    },
    {
        .attribute = QWebEngineSettings::LocalContentCanAccessFileUrls,
        .value = &ProfileSettings::local_content_can_access_file_urls,
    },
    {.attribute = QWebEngineSettings::PluginsEnabled, .value = &ProfileSettings::plugins},
    {.attribute = QWebEngineSettings::PdfViewerEnabled, .value = &ProfileSettings::pdf_viewer},
    {
        .attribute = QWebEngineSettings::NavigateOnDropEnabled,
        .value = &ProfileSettings::navigate_on_drop,
    },
    {
        .attribute = QWebEngineSettings::ScreenCaptureEnabled,
        .value = &ProfileSettings::screen_capture,
    },
    {
        .attribute = QWebEngineSettings::AutoLoadIconsForPage,
        .value = &ProfileSettings::auto_load_icons,
    },
    {.attribute = QWebEngineSettings::TouchIconsEnabled, .value = &ProfileSettings::touch_icons},
    {.attribute = QWebEngineSettings::DnsPrefetchEnabled, .value = &ProfileSettings::dns_prefetch},
    {
        .attribute = QWebEngineSettings::HyperlinkAuditingEnabled,
        .value = &ProfileSettings::hyperlink_auditing,
    },
    {
        .attribute = QWebEngineSettings::FullScreenSupportEnabled,
        .value = &ProfileSettings::full_screen,
    },
    {
        .attribute = QWebEngineSettings::AllowRunningInsecureContent,
        .value = &ProfileSettings::allow_running_insecure_content,
    },
    {
        .attribute = QWebEngineSettings::AllowGeolocationOnInsecureOrigins,
        .value = &ProfileSettings::geolocation_on_insecure_origins,
    },
    {
        .attribute = QWebEngineSettings::WebRTCPublicInterfacesOnly,
        .value = &ProfileSettings::webrtc_public_interfaces_only,
    },
    {.attribute = QWebEngineSettings::ErrorPageEnabled, .value = &ProfileSettings::error_page},
    {.attribute = QWebEngineSettings::AutoLoadImages, .value = &ProfileSettings::auto_load_images},
    {.attribute = QWebEngineSettings::WebGLEnabled, .value = &ProfileSettings::webgl},
});

/// The policy asks for nothing that would be written to disk. The host makes no other profile,
/// so a policy that asked for one is refused rather than half applied.
std::expected<void, QString> checkMemoryOnly(const ProfileSettings& settings) {
    if (!settings.off_the_record || !settings.storage_name.isEmpty() ||
        !settings.memory_http_cache || settings.persistent_cookies || settings.dev_tools) {
        return std::unexpected(QStringLiteral(
            "The web host's profile policy asks for storage, a disk cache, cookies or developer "
            "tools; S.A.K. makes no such profile."));
    }
    return {};
}

/// The policy's kind of a request (QWebEngineUrlRequestInfo::ResourceType without Qt's enum).
RequestKind requestKind(QWebEngineUrlRequestInfo::ResourceType type) {
    switch (type) {
    case QWebEngineUrlRequestInfo::ResourceTypeMainFrame:
    case QWebEngineUrlRequestInfo::ResourceTypeNavigationPreloadMainFrame:
        return RequestKind::MainFrame;
    case QWebEngineUrlRequestInfo::ResourceTypeSubFrame:
    case QWebEngineUrlRequestInfo::ResourceTypeNavigationPreloadSubFrame:
        return RequestKind::SubFrame;
    case QWebEngineUrlRequestInfo::ResourceTypeImage:
    case QWebEngineUrlRequestInfo::ResourceTypeFavicon:
        return RequestKind::Image;
    default:
        return RequestKind::Other;
    }
}

}  // namespace

QWebEngineProfile* createProfile(WebHostProfile profile,
                                 QObject* parent,
                                 const RefusalSink& refuse) {
    // WebGL follows the run's render mode (W-D12): on the GPU only, never elevated.
    const ProfileSettings settings =
        profileSettings(profile, WebHostRuntime::renderConfig().mode == RenderMode::Gpu);
    if (const auto checked = checkMemoryOnly(settings); !checked) {
        refuse(checked.error());
        return nullptr;
    }
    // No storage name: an off-the-record profile. QWebEngineProfile::defaultProfile() is never
    // used, and nothing is shared between views.
    auto* web_profile = new QWebEngineProfile(parent);
    if (!web_profile->isOffTheRecord() || !web_profile->storageName().isEmpty()) {
        delete web_profile;
        refuse(
            QStringLiteral("QtWebEngine made a profile that keeps data; the page was not shown."));
        return nullptr;
    }
    web_profile->setHttpCacheType(QWebEngineProfile::MemoryHttpCache);
    web_profile->setPersistentCookiesPolicy(QWebEngineProfile::NoPersistentCookies);
    web_profile->setPersistentPermissionsPolicy(
        QWebEngineProfile::PersistentPermissionsPolicy::AskEveryTime);
    web_profile->setSpellCheckEnabled(settings.spell_check);
    QWebEngineSettings* web_settings = web_profile->settings();
    for (const SettingsAttribute& each : kSettingsAttributes) {
        web_settings->setAttribute(each.attribute, settings.*each.value);
    }
    return web_profile;
}

RequestInterceptor::RequestInterceptor(RequestScope scope, RefusalSink refuse, QObject* parent)
    : QWebEngineUrlRequestInterceptor(parent)
    , m_scope(std::move(scope))
    , m_refuse(std::move(refuse)) {}

void RequestInterceptor::interceptRequest(QWebEngineUrlRequestInfo& info) {
    const QUrl url = info.requestUrl();
    const QByteArray method = info.requestMethod();
    const RequestKind kind = requestKind(info.resourceType());
    const auto verdict =
        m_scope.profile == WebHostProfile::Trusted
            ? checkTrustedFrameRequest(url, method, kind, m_scope.bundle)
            : checkUntrustedFrameRequest({.url = url, .method = method, .kind = kind},
                                         *m_scope.allowance);
    if (!verdict) {
        info.block(true);
        m_refuse(verdict.error());
    }
}

}  // namespace sak::web_host
