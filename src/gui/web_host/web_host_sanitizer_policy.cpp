// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file web_host_sanitizer_policy.cpp
/// @brief The content html's cleaning (W-D11): the shared tag scanner (sak_html_scanner), read
///        no further than the content cap.
///
/// The guarantee is elsewhere: the document's CSP meta element comes first, JavaScript is off,
/// every navigation is refused and the host document loads once. The scanner removes what has no
/// business in a preview (script, meta, base, link, frames and plug-ins, event attributes) so a
/// mistake in one of those layers is not enough on its own.

#include "sak/html_scanner.h"
#include "sak/web_host_policy.h"

#include <QStringView>

namespace sak::web_host {

QString sanitizeContentHtml(const QString& html) {
    // Read no further than the cap: the document has to fit one data: URL anyway.
    // Each link that is not the document itself or a web or mail address becomes a placeholder a
    // click carries to decideNavigation (H2): Chromium would block it in the page, unreported.
    return sak::html::sanitizeHtml(QStringView(html).left(kMaxContentHtmlChars),
                                   refusedLinkPlaceholder);
}

}  // namespace sak::web_host
