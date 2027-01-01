// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file web_host_navigation_policy.cpp
/// @brief A page never navigates: the view's own first load is the only one allowed, and a
///        click is handed to the consumer (offered, or refused with its reason).

#include "sak/web_host_policy.h"

#include <QByteArray>
#include <QRegularExpression>

namespace sak::web_host {

namespace {

constexpr auto kBase64UrlOptions = QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals;

/// A character a browser's URL parser trims from both ends of a link: ASCII whitespace and the
/// C0 controls (U+0000 to U+0020).
bool isTrimmedFromLinks(QChar character) {
    return character.unicode() <= u' ';
}

/// @p link as a browser's URL parser reads it: trimmed, tabs and line breaks removed.
QString parsedLink(const QString& link) {
    qsizetype first = 0;
    qsizetype last = link.size();
    while (first < last && isTrimmedFromLinks(link.at(first))) {
        ++first;
    }
    while (last > first && isTrimmedFromLinks(link.at(last - 1))) {
        --last;
    }
    QString parsed = link.mid(first, last - first);
    parsed.remove(QLatin1Char('\t'));
    parsed.remove(QLatin1Char('\n'));
    parsed.remove(QLatin1Char('\r'));
    return parsed;
}

/// A link content keeps as written: the document itself (empty, or a fragment of it) or an
/// address the consumer may offer (http, https, mailto; scheme letters in any case).
bool isKeptContentLink(const QString& parsed) {
    static const QRegularExpression kOfferableScheme(QStringLiteral("^(?:https?|mailto):"),
                                                     QRegularExpression::CaseInsensitiveOption);
    return parsed.isEmpty() || parsed.startsWith(QLatin1Char('#')) ||
           kOfferableScheme.match(parsed).hasMatch();
}

/// A link to one of these is offered to the consumer, which asks before the system browser
/// opens it. Any other link (file:, javascript:, a page of S.A.K.'s own) is only refused.
bool isOfferableLink(const QUrl& url) {
    const QString scheme = url.scheme();
    return scheme == QLatin1String("https") || scheme == QLatin1String("http") ||
           scheme == QLatin1String("mailto");
}

QString kindName(NavigationKind kind) {
    switch (kind) {
    case NavigationKind::LinkClicked:
        return QStringLiteral("a link");
    case NavigationKind::Typed:
        return QStringLiteral("a load");
    case NavigationKind::FormSubmitted:
        return QStringLiteral("a form");
    case NavigationKind::BackForward:
        return QStringLiteral("history");
    case NavigationKind::Reload:
        return QStringLiteral("a reload");
    case NavigationKind::Redirect:
        return QStringLiteral("a redirect or refresh");
    case NavigationKind::Other:
        break;
    }
    return QStringLiteral("a navigation");
}

bool isInitialLoad(const NavigationRequest& request) {
    return request.main_frame && !request.expected_initial.isEmpty() &&
           request.url == request.expected_initial &&
           (request.kind == NavigationKind::Typed || request.kind == NavigationKind::Other);
}

QString leavingReason(const NavigationRequest& request) {
    return QStringLiteral("The page tried to leave for %1 (%2%3); it stays where it is.")
        .arg(quotedUrl(request.url),
             kindName(request.kind),
             request.main_frame ? QString() : QStringLiteral(", in a frame"));
}

/// A placeholder is never followed: a click on one is reported with the link the email wrote.
NavigationVerdict refusedLinkVerdict(const NavigationRequest& request) {
    const auto original = refusedLinkOriginal(request.url);
    const bool clicked = request.kind == NavigationKind::LinkClicked && request.main_frame;
    NavigationVerdict verdict{
        .allowed = false,
        .reason = original
                      ? QStringLiteral("The link to %1 was not opened: an email's links open only "
                                       "as web or mail addresses (http, https, mailto).")
                            .arg(quotedUrl(QUrl(*original)))
                      : QStringLiteral("The page followed a refused link that does not read back "
                                       "(%1); it was refused.")
                            .arg(quotedUrl(request.url)),
        .link_activated = {},
        .link_refused = {},
    };
    if (clicked) {
        verdict.link_refused = original ? QUrl(*original) : request.url;
    }
    return verdict;
}

}  // namespace

std::optional<QString> refusedLinkPlaceholder(const QString& link) {
    const QString parsed = parsedLink(link);
    if (isKeptContentLink(parsed)) {
        return std::nullopt;
    }
    return QLatin1String(kRefusedLinkScheme) + QLatin1Char(':') +
           QString::fromLatin1(parsed.toUtf8().toBase64(kBase64UrlOptions));
}

std::optional<QString> refusedLinkOriginal(const QUrl& url) {
    if (url.scheme() != QLatin1String(kRefusedLinkScheme) || url.hasQuery() || url.hasFragment() ||
        !url.host().isEmpty()) {
        return std::nullopt;
    }
    const QByteArray payload = url.path(QUrl::FullyEncoded).toLatin1();
    const auto decoded = QByteArray::fromBase64Encoding(
        payload, kBase64UrlOptions | QByteArray::AbortOnBase64DecodingErrors);
    if (payload.isEmpty() || !decoded) {
        return std::nullopt;
    }
    // Exactly what refusedLinkPlaceholder writes: one encoding per link, valid UTF-8.
    QString original = QString::fromUtf8(*decoded);
    if (original.toUtf8() != *decoded || original.toUtf8().toBase64(kBase64UrlOptions) != payload) {
        return std::nullopt;
    }
    return original;
}

NavigationVerdict decideNavigation(const NavigationRequest& request) {
    if (request.url.scheme() == QLatin1String(kRefusedLinkScheme)) {
        return refusedLinkVerdict(request);
    }
    const bool initial_load = isInitialLoad(request);
    // What no page may reach (W-D13), the view's own load included: the browser's own pages, its
    // tools, file: and javascript:, and a data: page that is not the host's.
    const auto target = checkFrameTarget(request.url, request.main_frame, initial_load);
    if (initial_load && target) {
        return {.allowed = true, .reason = {}, .link_activated = {}, .link_refused = {}};
    }
    NavigationVerdict verdict{
        .allowed = false,
        .reason = target ? leavingReason(request) : target.error(),
        .link_activated = {},
        .link_refused = {},
    };
    if (request.kind == NavigationKind::LinkClicked && request.main_frame) {
        // A click is the consumer's to answer: offered when the system browser may open it,
        // otherwise reported with the reason, so the user is told why nothing happened.
        if (target && isOfferableLink(request.url)) {
            verdict.link_activated = request.url;
        } else {
            verdict.link_refused = request.url;
        }
    }
    return verdict;
}

}  // namespace sak::web_host
