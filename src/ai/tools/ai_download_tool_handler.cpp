// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/tools/ai_download_tool_handler.h"

#include "sak/ai/ai_artifact_store.h"
#include "sak/app_paths.h"
#include "sak/logger.h"
#include "sak/no_follow_fs.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QStorageInfo>
#include <QStringList>
#include <QUrl>

#include <algorithm>
#include <memory>
#include <optional>
#include <utility>

namespace sak::ai {

namespace {

constexpr QLatin1StringView kDownloadToolName{"download_file"};
/// Code points below this are C0 controls, refused in a download file name.
constexpr char16_t kUnsafeNameControlCharUpper = 0x20;

// Windows resolves a reserved device name in every directory and with any extension,
// ':' opens an alternate data stream instead of a file, and a trailing dot or space is
// silently stripped into a different name. A download target that is any of those is
// refused outright rather than repaired into something that writes somewhere else.
bool isUnsafeWindowsFileName(const QString& name) {
    if (name.isEmpty() || name.endsWith(QLatin1Char('.')) || name.endsWith(QLatin1Char(' '))) {
        return true;
    }
    for (const QChar character : name) {
        if (character.unicode() < kUnsafeNameControlCharUpper ||
            QStringLiteral("<>:\"/\\|?*").contains(character)) {
            return true;
        }
    }
    const QString stem = name.section(QLatin1Char('.'), 0, 0).trimmed().toUpper();
    return QStringList{
        QStringLiteral("CON"),  QStringLiteral("PRN"),  QStringLiteral("AUX"),
        QStringLiteral("NUL"),  QStringLiteral("COM1"), QStringLiteral("COM2"),
        QStringLiteral("COM3"), QStringLiteral("COM4"), QStringLiteral("COM5"),
        QStringLiteral("COM6"), QStringLiteral("COM7"), QStringLiteral("COM8"),
        QStringLiteral("COM9"), QStringLiteral("LPT1"), QStringLiteral("LPT2"),
        QStringLiteral("LPT3"), QStringLiteral("LPT4"), QStringLiteral("LPT5"),
        QStringLiteral("LPT6"), QStringLiteral("LPT7"), QStringLiteral("LPT8"),
        QStringLiteral("LPT9"),
    }
        .contains(stem);
}

// Empty means "refuse this download": the caller surfaces it as a failed tool call.
QString safeDownloadFileName(const QUrl& url, const QString& filename) {
    // Reduce to a bare filename: a download must never create or escape into other
    // directories, so strip any path components the model supplied (defense in depth;
    // ConversationStore::artifactPath also confines the result to the downloads dir).
    QString safe_name = QFileInfo(filename.trimmed()).fileName();
    if (safe_name.isEmpty()) {
        safe_name = QFileInfo(url.path()).fileName();
    }
    if (safe_name == QStringLiteral("..") || safe_name == QStringLiteral(".")) {
        safe_name.clear();
    }
    if (safe_name.isEmpty()) {
        safe_name = QStringLiteral("download_%1.bin")
                        .arg(QDateTime::currentDateTimeUtc().toString(
                            QStringLiteral("yyyyMMdd_HHmmsszzz")));
    }
    if (isUnsafeWindowsFileName(safe_name)) {
        return {};
    }
    return safe_name;
}

/// The download's file inside its work folder.
constexpr QLatin1StringView kWorkFileName{"download.bin"};
/// The work folder's name in this run's temporary folder: this prefix and random hex.
constexpr QLatin1StringView kWorkFolderPrefix{"download-"};
/// Never seen in practice: create() stages the file before it hands a download out.
constexpr QLatin1StringView kWorkFileNotOpen{"the download's work file is not open"};

/// download_file's body, streamed into a new file in a new folder of this run's temporary folder
/// (app_paths::establishSessionTempDirectory, held and written through no_follow), hashed as it
/// arrives: never held whole in memory, never beside anything of the person's. The folder and
/// what is left in it are removed when this goes away.
class DownloadFile final : public IAiWebFetchBodySink {
public:
    explicit DownloadFile(no_follow::HeldDirectory folder)
        : m_folder(std::move(folder)), m_folder_path(m_folder->path()) {}

    ~DownloadFile() override {
        // An unpublished file is deleted by its own handle; then the folder's hold goes, so the
        // folder itself can be removed.
        m_file.reset();
        m_folder.reset();
        if (const std::expected<void, QString> removed = no_follow::removeTree(m_folder_path);
            !removed) {
            sak::logWarning("download_file could not remove its work folder {}: {}",
                            m_folder_path.toStdString(),
                            removed.error().toStdString());
        }
    }

    DownloadFile(const DownloadFile&) = delete;
    DownloadFile& operator=(const DownloadFile&) = delete;
    DownloadFile(DownloadFile&&) = delete;
    DownloadFile& operator=(DownloadFile&&) = delete;

    /// A new work folder in this run's temporary folder, with its file staged in it.
    [[nodiscard]] static std::expected<std::unique_ptr<DownloadFile>, QString> create() {
        const std::expected<QString, QString> temp = app_paths::establishSessionTempDirectory();
        if (!temp) {
            return std::unexpected(temp.error());
        }
        const auto run_folder = no_follow::HeldDirectory::open(*temp);
        if (!run_folder) {
            return std::unexpected(run_folder.error());
        }
        auto folder = run_folder->createUniqueChild(QString(kWorkFolderPrefix), QString());
        if (!folder) {
            return std::unexpected(folder.error());
        }
        auto download = std::make_unique<DownloadFile>(std::move(*folder));
        if (const std::expected<void, QString> staged = download->stage(); !staged) {
            return std::unexpected(staged.error());
        }
        return download;
    }

    /// Refuses a declared length the work folder's drive has no room for.
    [[nodiscard]] std::expected<void, QString> begin(const AiWebFetchResponse& head) override {
        const std::optional<qint64> declared = aiWebFetchDeclaredLength(head);
        if (!declared) {
            return {};
        }
        const qint64 free_bytes = QStorageInfo(m_folder_path).bytesAvailable();
        if (free_bytes < 0) {
            return std::unexpected(
                QStringLiteral("the free space of this run's temporary folder could not be read"));
        }
        if (*declared > free_bytes) {
            return std::unexpected(
                QStringLiteral("this run's temporary folder has %1 bytes free, too few for %2")
                    .arg(free_bytes)
                    .arg(*declared));
        }
        return {};
    }

    [[nodiscard]] std::expected<void, QString> write(QByteArrayView bytes) override {
        if (!m_file) {
            return std::unexpected(QString(kWorkFileNotOpen));
        }
        QFile& device = m_file->device();
        if (device.write(bytes.data(), bytes.size()) != bytes.size()) {
            return std::unexpected(
                QStringLiteral("writing the download failed: %1").arg(device.errorString()));
        }
        m_hash.addData(bytes);
        return {};
    }

    /// The finished file, flushed and named in the work folder: the path to copy into the chat.
    [[nodiscard]] std::expected<QString, QString> finish() {
        if (!m_file || !m_folder) {
            return std::unexpected(QString(kWorkFileNotOpen));
        }
        if (const std::expected<void, QString> published =
                m_file->publish(no_follow::Publish::NoReplace);
            !published) {
            return std::unexpected(published.error());
        }
        return m_folder->filePath(QString(kWorkFileName));
    }

    [[nodiscard]] QString sha256Hex() const { return QString::fromLatin1(m_hash.result().toHex()); }

private:
    /// The work file, staged in the work folder.
    [[nodiscard]] std::expected<void, QString> stage() {
        if (!m_folder) {
            return std::unexpected(QString(kWorkFileNotOpen));
        }
        auto staged = no_follow::StagedFile::create(*m_folder, QString(kWorkFileName));
        if (!staged) {
            return std::unexpected(staged.error());
        }
        m_file.emplace(std::move(*staged));
        return {};
    }

    std::optional<no_follow::HeldDirectory> m_folder;
    std::optional<no_follow::StagedFile> m_file;
    QString m_folder_path;
    QCryptographicHash m_hash{QCryptographicHash::Sha256};
};

QJsonObject failedResult(const QString& error_message, const QString& refusal = {}) {
    QJsonObject result{
        {QStringLiteral("success"), false},
        {QStringLiteral("error_message"), error_message},
    };
    if (!refusal.isEmpty()) {
        result.insert(QStringLiteral("refusal"), refusal);
    }
    return result;
}

/// @p limits, each cut to the product's: a test may lower them, nothing raises them.
AiWebFetchBytesLimits bytesLimitsOf(const AiDownloadLimits& limits) {
    return AiWebFetchBytesLimits{
        .max_bytes = std::clamp<qint64>(limits.max_bytes, 1, kAiDownloadMaxBytes),
        .timeout_ms = std::clamp(limits.timeout_ms, 1, kAiDownloadTimeoutMs),
        .max_redirects = kAiDownloadMaxRedirects,
    };
}

/// The finished download copied into the call's own chat (whatever chat is open now), with the
/// result the tool has always given.
QJsonObject placedDownload(const AiToolCallContext& context,
                           DownloadFile& file,
                           const QString& safe_name,
                           const QString& url_string,
                           qint64 bytes) {
    const std::expected<QString, QString> finished = file.finish();
    if (!finished) {
        return failedResult(
            QStringLiteral("The download could not be finished: %1").arg(finished.error()));
    }
    QString error;
    const std::shared_ptr<const IAiArtifactStore> artifacts = aiToolArtifactStore(context);
    if (!artifacts) {
        return failedResult(QStringLiteral("No active AI session for download"));
    }
    const QString destination =
        artifacts->copyArtifactFile(QStringLiteral("downloads"), safe_name, *finished, &error);
    if (destination.isEmpty()) {
        return failedResult(error);
    }
    context.reportArtifact(destination);
    return QJsonObject{
        {QStringLiteral("success"), true},
        {QStringLiteral("path"), destination},
        {QStringLiteral("size_bytes"), static_cast<double>(bytes)},
        {QStringLiteral("sha256"), file.sha256Hex()},
        {QStringLiteral("source_url"), url_string},
    };
}

}  // namespace

AiDownloadToolHandler::AiDownloadToolHandler() : m_deps(aiSystemWebFetchDeps()) {}

AiDownloadToolHandler::AiDownloadToolHandler(AiWebFetchDeps deps, AiDownloadLimits limits)
    : m_deps(std::move(deps)), m_limits(limits) {}

QStringList AiDownloadToolHandler::toolNames() const {
    return {QString(kDownloadToolName)};
}

AiToolCallRequest AiDownloadToolHandler::policyRequest(const QString& tool_name,
                                                       const QJsonObject& arguments) const {
    AiToolCallRequest request;
    request.tool_name = tool_name;
    request.operation = QStringLiteral("download");
    request.command_preview = arguments.value(QStringLiteral("url")).toString();
    return request;
}

void AiDownloadToolHandler::prepare(const QString& /*tool_name*/,
                                    const QJsonObject& arguments,
                                    const AiToolCallContext& context,
                                    AiToolPreparation* preparation) const {
    const QString url_string = arguments.value(QStringLiteral("url")).toString();
    const QUrl url(url_string);
    QString error;
    const QString file_name = resolveFileName(
        context, url, url_string, arguments.value(QStringLiteral("filename")).toString(), &error);
    if (file_name.isEmpty()) {
        preparation->refusal = std::move(error);
        return;
    }
    preparation->subject.kind = QStringLiteral("download");
    preparation->subject.host = url.host();
    preparation->subject.target = file_name;
}

QJsonObject AiDownloadToolHandler::execute(const QString& /*tool_name*/,
                                           const AiToolCallContext& context,
                                           const QJsonObject& arguments,
                                           const AiToolPolicyDecision& /*decision*/) const {
    return download(m_deps,
                    m_limits,
                    context,
                    arguments.value(QStringLiteral("url")).toString(),
                    arguments.value(QStringLiteral("filename")).toString());
}

QString AiDownloadToolHandler::resolveFileName(const AiToolCallContext& context,
                                               const QUrl& url,
                                               const QString& url_string,
                                               const QString& filename,
                                               QString* error_message) {
    if (!aiToolArtifactStore(context)) {
        *error_message = QStringLiteral("No active AI session for download");
        return {};
    }
    // The URL's own checks are web_fetch's (checkAiWebFetchUrl): https, no credentials, no local
    // or reserved name, no literal address that is not public. Every DNS answer is judged when
    // the download resolves it.
    const AiWebFetchUrlCheck checked = checkAiWebFetchUrl(url_string);
    if (checked.failure && checked.failure->kind == AiWebFetchRefusal::NotHttps) {
        *error_message = QStringLiteral("Only https URLs are accepted; got '%1'").arg(url_string);
        return {};
    }
    if (checked.failure) {
        *error_message =
            QStringLiteral("Download URL is not allowed: %1").arg(checked.failure->reason);
        return {};
    }
    QString safe_name = safeDownloadFileName(url, filename);
    if (safe_name.isEmpty()) {
        *error_message = QStringLiteral("Download filename '%1' is not a usable Windows file name")
                             .arg(filename);
        return {};
    }
    return safe_name;
}

QJsonObject AiDownloadToolHandler::download(const AiToolCallContext& context,
                                            const QString& url_string,
                                            const QString& filename) {
    return download(aiSystemWebFetchDeps(), AiDownloadLimits(), context, url_string, filename);
}

QJsonObject AiDownloadToolHandler::download(const AiWebFetchDeps& deps,
                                            const AiDownloadLimits& limits,
                                            const AiToolCallContext& context,
                                            const QString& url_string,
                                            const QString& filename) {
    QString error;
    const QString safe_name =
        resolveFileName(context, QUrl(url_string), url_string, filename, &error);
    if (safe_name.isEmpty()) {
        return failedResult(error);
    }
    const auto file = DownloadFile::create();
    if (!file) {
        sak::logError("download_file could not make its work folder: {}",
                      file.error().toStdString());
        return failedResult(
            QStringLiteral("The download has no work folder in this run's temporary folder: %1")
                .arg(file.error()));
    }
    const std::function<bool()> cancel_requested = context.cancelCheck();
    const AiWebFetchBytesOutcome fetched = AiWebFetcher(deps).fetchBytes(
        url_string,
        bytesLimitsOf(limits),
        **file,
        cancel_requested,
        [&context](const QString& text) { context.reportNote(text); });
    if (fetched.failure) {
        return failedResult(fetched.failure->reason, aiWebFetchRefusalId(fetched.failure->kind));
    }
    // Stop between the transfer and the copy must neither leave a file behind nor be reported
    // as a completed download.
    if (cancel_requested()) {
        return failedResult(QStringLiteral("Download cancelled"));
    }
    return placedDownload(context, **file, safe_name, url_string, fetched.bytes);
}

}  // namespace sak::ai
