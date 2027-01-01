// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file web_host_workdir_policy.cpp
/// @brief The folder QtWebEngine starts in (never the system folder), and the one scope it is the
///        working directory for (W-D7).

#include "sak/web_host_policy.h"

#include <QCoreApplication>
#include <QDir>
#include <QRegularExpression>
#include <QThread>

#include <utility>

namespace sak::web_host {

namespace {

/// Sets the working directory back to its folder when it goes out of scope, unless restore()
/// already did: the one place W-D7's window closes, whatever ended it.
class WorkingDirectoryRestorer {
public:
    explicit WorkingDirectoryRestorer(QString folder) : m_folder(std::move(folder)) {}
    ~WorkingDirectoryRestorer() { (void)restore(); }
    WorkingDirectoryRestorer(const WorkingDirectoryRestorer&) = delete;
    WorkingDirectoryRestorer& operator=(const WorkingDirectoryRestorer&) = delete;
    WorkingDirectoryRestorer(WorkingDirectoryRestorer&&) = delete;
    WorkingDirectoryRestorer& operator=(WorkingDirectoryRestorer&&) = delete;

    /// Set it back now; false when Windows refused.
    bool restore() {
        if (m_restored) {
            return true;
        }
        m_restored = true;
        return QDir::setCurrent(m_folder);
    }

private:
    QString m_folder;
    bool m_restored{false};
};

}  // namespace

std::expected<QString, QString> engineWorkingDirectory(const QString& candidate,
                                                       const QString& system_directory) {
    if (candidate.isEmpty() || QDir::isRelativePath(candidate)) {
        return std::unexpected(QStringLiteral(
            "The web host has no folder of this run to start in, so no page is shown."));
    }
    const QString chosen = QDir::cleanPath(QDir::fromNativeSeparators(candidate));
    const QString system = QDir::cleanPath(QDir::fromNativeSeparators(system_directory));
    // Chromium stops in a CHECK during start-up (breakpoint, exit 0x80000003; Qt WebEngine 6.11.3,
    // Qt6WebEngineCore.dll +0x60558bc on every run) when it starts in the system folder.
    const bool in_system = !system.isEmpty() &&
                           (chosen.compare(system, Qt::CaseInsensitive) == 0 ||
                            chosen.startsWith(system + QLatin1Char('/'), Qt::CaseInsensitive));
    if (in_system) {
        return std::unexpected(
            QStringLiteral("The web host was asked to start in the Windows system folder (%1), "
                           "where Chromium stops; no page is shown.")
                .arg(QDir::toNativeSeparators(chosen)));
    }
    return QDir::toNativeSeparators(chosen);
}

std::expected<void, QString> runInEngineWorkingDirectory(
    const QString& candidate,
    const QString& system_directory,
    const QString& restore_to,
    const std::function<std::expected<void, QString>()>& create) {
    const auto chosen = engineWorkingDirectory(candidate, system_directory);
    if (!chosen) {
        return std::unexpected(chosen.error());
    }
    if (restore_to.isEmpty()) {
        return std::unexpected(QStringLiteral(
            "The web host has no working directory to return to, so no page is shown."));
    }
    const QCoreApplication* application = QCoreApplication::instance();
    if (application != nullptr && QThread::currentThread() != application->thread()) {
        return std::unexpected(
            QStringLiteral("The web host starts a page only on the application's own thread."));
    }
    // From here every way out, an exception included, passes the restorer.
    WorkingDirectoryRestorer restorer(restore_to);
    if (!QDir::setCurrent(*chosen)) {
        return std::unexpected(
            QStringLiteral("The web host could not start in %1, so no page is shown.")
                .arg(*chosen));
    }
    auto created = create();
    if (!restorer.restore()) {
        return std::unexpected(
            QStringLiteral("The web host could not set the working directory back to %1 after "
                           "starting its page.")
                .arg(QDir::toNativeSeparators(restore_to)));
    }
    return created;
}

QStringList engineFolderReaderAces() {
    // None: the renderer starts and stays up with data\webwd's DACL exactly the run folder's
    // (P0, 2026-11-20). A page that ever needs a reader adds it here, read-only, e.g.
    // "(A;OICI;0x1200a9;;;AC)" (list, read and traverse for ALL APPLICATION PACKAGES).
    return {};
}

std::optional<quint32> sddlAllowMask(const QString& ace) {
    static const QRegularExpression kAllowAce(
        QStringLiteral("^\\(A;[A-Z]*;(0x[0-9A-Fa-f]+|[A-Z]+);;;[A-Za-z0-9-]+\\)$"));
    const auto match = kAllowAce.match(ace);
    if (!match.hasMatch()) {
        return std::nullopt;
    }
    const QString rights = match.captured(1);
    if (!rights.startsWith(QLatin1String("0x"))) {
        return std::nullopt;  // an alias (FA, FR, ...): only explicit masks are written here
    }
    bool parsed = false;
    constexpr int kHexBase = 16;
    const quint32 mask = rights.mid(2).toUInt(&parsed, kHexBase);
    return parsed ? std::optional<quint32>(mask) : std::nullopt;
}

}  // namespace sak::web_host
