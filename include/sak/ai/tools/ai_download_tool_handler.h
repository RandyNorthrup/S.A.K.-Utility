// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/tools/ai_tool_family_handler.h"
#include "sak/ai/tools/ai_web_fetch.h"

#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QUrl>

/// @file ai_download_tool_handler.h
/// @brief download_file, headless: one https file into the call's own chat artifacts
/// (downloads/), under a safe Windows file name, size-capped, time-limited and stopped by the
/// call's cancel token. It is fetched by the guarded fetch web_fetch uses (ai_web_fetch.h,
/// AiWebFetcher::fetchBytes): the URL's own checks (https, no credentials, no local or reserved
/// name, no literal non-public address), then on every hop, redirects to other hosts included,
/// the name resolved, every answer checked against the public-address rule and the connection
/// pinned to the checked address. QNetworkAccessManager is not used: it would look the name up
/// again. The body streams to a file in a new folder of this run's temporary folder, within the
/// cap as it arrives and hashed as it arrives, and is then copied into the chat's artifacts;
/// the folder is removed afterwards. Needs no service: the chat's store comes with the call's
/// context.

namespace sak::ai {

/// The largest file download_file takes, enforced while it streams.
inline constexpr qint64 kAiDownloadMaxBytes = qint64{512} * 1024 * 1024;
/// The whole download, redirects included.
inline constexpr int kAiDownloadTimeoutMs = 5 * 60 * 1000;
/// Redirects followed, to any https host, each checked, resolved and pinned again: the limit
/// download_file had through QNetworkAccessManager (its default).
inline constexpr int kAiDownloadMaxRedirects = 50;

/// What one download may take. A test lowers them; nothing raises them past the product's.
struct AiDownloadLimits {
    qint64 max_bytes{kAiDownloadMaxBytes};
    int timeout_ms{kAiDownloadTimeoutMs};
};

class AiDownloadToolHandler final : public IAiToolFamilyHandler {
public:
    /// The product's: this PC's resolver, the pinned HTTPS transport and the product's limits.
    AiDownloadToolHandler();
    /// Another resolver and transport (a test's) and lower limits. The address rule is the
    /// fetcher's, not the seams': whatever @p deps' resolver answers is judged before anything
    /// connects.
    AiDownloadToolHandler(AiWebFetchDeps deps, AiDownloadLimits limits);

    [[nodiscard]] QStringList toolNames() const override;
    [[nodiscard]] AiToolCallRequest policyRequest(const QString& tool_name,
                                                  const QJsonObject& arguments) const override;
    void prepare(const QString& tool_name,
                 const QJsonObject& arguments,
                 const AiToolCallContext& context,
                 AiToolPreparation* preparation) const override;
    [[nodiscard]] QJsonObject execute(const QString& tool_name,
                                      const AiToolCallContext& context,
                                      const QJsonObject& arguments,
                                      const AiToolPolicyDecision& decision) const override;

    /// Downloads @p url_string into the call's chat as @p filename (or the URL's own name) with
    /// the product's seams and limits, and returns the tool's result: the path, size, SHA-256 and
    /// source on success.
    [[nodiscard]] static QJsonObject download(const AiToolCallContext& context,
                                              const QString& url_string,
                                              const QString& filename);
    /// The same, on @p deps within @p limits (each cut to the product's).
    [[nodiscard]] static QJsonObject download(const AiWebFetchDeps& deps,
                                              const AiDownloadLimits& limits,
                                              const AiToolCallContext& context,
                                              const QString& url_string,
                                              const QString& filename);
    /// Checks a download request and returns the file name it will be written under; empty, with
    /// @p error_message set, when it cannot proceed.
    [[nodiscard]] static QString resolveFileName(const AiToolCallContext& context,
                                                 const QUrl& url,
                                                 const QString& url_string,
                                                 const QString& filename,
                                                 QString* error_message);

private:
    AiWebFetchDeps m_deps;
    AiDownloadLimits m_limits;
};

}  // namespace sak::ai
