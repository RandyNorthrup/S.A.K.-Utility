// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file chocolatey_layout.cpp
/// @brief The bundled Chocolatey's install root lives in data\chocolatey, never in tools\.

#include "sak/chocolatey_layout.h"

#include "sak/no_follow_fs.h"

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QList>
#include <QPair>
#include <QRegularExpression>
#include <QSet>

namespace sak::chocolatey_layout {

namespace {

constexpr qint64 kMaxHelperBytes = 64LL * 1024 * 1024;

QString fileSha256(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > kMaxHelperBytes) {
        return {};
    }
    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData(&file);
    return QString::fromLatin1(hash.result().toHex());
}

/// Every file name under @p folder (any depth), lower case.
QStringList fileNamesUnder(const QString& folder) {
    QStringList names;
    QDirIterator it(folder,
                    QDir::Files | QDir::Hidden | QDir::System,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        names.append(QFileInfo(it.next()).fileName().toLower());
    }
    return names;
}

/// Move @p name from @p from into @p to; a folder whose name is taken there is merged entry by
/// entry.
void moveEntry(const no_follow::HeldDirectory& from,
               const no_follow::HeldDirectory& to,
               const QString& name,
               const QString& relative,
               Migration& result) {
    const QString source = from.filePath(name);
    if (!QFileInfo::exists(to.filePath(name))) {
        if (auto moved = no_follow::moveInto(source, to, name, no_follow::Publish::NoReplace)) {
            result.moved.append(relative);
        } else {
            result.failed.append(relative + QStringLiteral(": ") + moved.error());
        }
        return;
    }
    const QFileInfo info(source);
    if (!info.isDir() || info.isSymLink() || info.isJunction()) {
        result.failed.append(relative + QStringLiteral(": already in the install root"));
        return;
    }
    auto inner_from = from.child(name, false);
    auto inner_to = to.child(name, false);
    if (!inner_from || !inner_to) {
        result.failed.append(relative + QStringLiteral(": could not be opened to merge"));
        return;
    }
    const QStringList children = QDir(source).entryList(QDir::AllEntries | QDir::NoDotAndDotDot |
                                                        QDir::Hidden | QDir::System);
    for (const QString& child : children) {
        moveEntry(*inner_from, *inner_to, child, relative + QLatin1Char('\\') + child, result);
    }
}

/// @p path held, made (with what is missing above it) when it is not there: the nearest folder
/// that exists is opened strictly and the rest is made below it, none of it through a link.
std::expected<no_follow::HeldDirectory, QString> openOrCreate(const QString& path) {
    QString existing = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
    QStringList missing;
    while (!QFileInfo(existing).isDir()) {
        const QFileInfo info(existing);
        if (info.absolutePath() == existing) {
            return std::unexpected(QStringLiteral("no folder of %1 exists").arg(path));
        }
        missing.prepend(info.fileName());
        existing = info.absolutePath();
    }
    auto anchor = no_follow::HeldDirectory::open(existing);
    if (!anchor || missing.isEmpty()) {
        return anchor;
    }
    return anchor->descend(missing.join(QLatin1Char('/')), true);
}

/// Copy @p sourceDir's files into @p target (recursively) where the bytes differ.
QString refreshFolder(const QString& source_dir, const no_follow::HeldDirectory& target) {
    const QDir source(source_dir);
    for (const QFileInfo& entry : source.entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot |
                                                       QDir::Hidden | QDir::System)) {
        if (entry.isDir()) {
            auto child = target.child(entry.fileName(), true);
            if (!child) {
                return child.error();
            }
            if (QString failed = refreshFolder(entry.absoluteFilePath(), *child);
                !failed.isEmpty()) {
                return failed;
            }
            continue;
        }
        const QString existing = target.filePath(entry.fileName());
        if (QFileInfo::exists(existing) &&
            fileSha256(existing) == fileSha256(entry.absoluteFilePath())) {
            continue;
        }
        auto copied = no_follow::copyFileInto(
            entry.absoluteFilePath(), target, entry.fileName(), no_follow::Publish::ReplaceName);
        if (!copied) {
            return copied.error();
        }
    }
    return {};
}

/// refreshFolder from the bundle's @p relative folder into the same folder of @p root.
QString refreshFromBundle(const QString& bundle_dir,
                          const no_follow::HeldDirectory& root,
                          const QString& relative) {
    const QString source = bundle_dir + QLatin1Char('/') + relative;
    if (!QFileInfo(source).isDir()) {
        return {};
    }
    auto target = root.descend(relative, true);
    if (!target) {
        return target.error();
    }
    return refreshFolder(source, *target);
}

}  // namespace

const QStringList& stateFolderNames() {
    static const QStringList kNames = {
        QStringLiteral("lib"),
        QStringLiteral("lib-bad"),
        QStringLiteral("lib-bkp"),
        QStringLiteral(".chocolatey"),
        QStringLiteral("extensions"),
        QStringLiteral(".cache"),
        QStringLiteral("logs"),
    };
    return kNames;
}

QStringList legacyShims(const QStringList& bin_names, const QStringList& lib_file_names) {
    QSet<QString> programs;
    for (const QString& name : lib_file_names) {
        programs.insert(name.toLower());
    }
    QStringList shims;
    for (const QString& name : bin_names) {
        const QString lower = name.toLower();
        if (lower.endsWith(QStringLiteral(".exe")) && lower != QLatin1String("choco.exe") &&
            programs.contains(lower)) {
            shims.append(name);
        }
    }
    return shims;
}

QStringList binFilesDeclaredIn(const QString& script) {
    static const QRegularExpression kCall(QStringLiteral(R"(\bInstall-BinFile\b(.*))"),
                                          QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression kNamed(QStringLiteral(R"(-Name\s+['"]?([\w.+-]+))"),
                                           QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression kFirst(QStringLiteral(R"(^\s+['"]?([\w.+-]+))"));
    QStringList names;
    for (const QString& line : script.split(QLatin1Char('\n'))) {
        const QRegularExpressionMatch call = kCall.match(line);
        if (!call.hasMatch()) {
            continue;
        }
        const QString rest = call.captured(1);
        QRegularExpressionMatch name = kNamed.match(rest);
        if (!name.hasMatch()) {
            name = kFirst.match(rest);
        }
        if (!name.hasMatch() || name.captured(1).startsWith(QLatin1Char('-'))) {
            continue;
        }
        QString file = name.captured(1).toLower();
        if (!file.endsWith(QLatin1String(".exe"))) {
            file += QLatin1String(".exe");
        }
        names.append(file);
    }
    return names;
}

namespace {

constexpr qint64 kMaxPackageScriptBytes = 1024LL * 1024;

/// Every shim the packages under @p libFolder declare in their PowerShell scripts.
QStringList binFilesDeclaredUnder(const QString& lib_folder) {
    QStringList names;
    QDirIterator it(
        lib_folder, {QStringLiteral("*.ps1")}, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        QFile script(it.next());
        if (script.size() > kMaxPackageScriptBytes || !script.open(QIODevice::ReadOnly)) {
            continue;
        }
        names.append(binFilesDeclaredIn(QString::fromUtf8(script.readAll())));
    }
    return names;
}

/// What of Chocolatey's making is in a legacy install root.
struct LegacyState {
    QList<QPair<QString, QString>> entries;  ///< (state folder, entry in it) Chocolatey made
    QStringList shims;                       ///< bin\ shims of the programs its packages hold
};

/// Whether @p entry of state folder @p folder came with the bundle: its own package in lib\.
bool shippedWithBundle(const QString& folder, const QString& entry) {
    return folder.compare(QLatin1String("lib"), Qt::CaseInsensitive) == 0 &&
           entry.compare(QLatin1String("chocolatey"), Qt::CaseInsensitive) == 0;
}

LegacyState findLegacyState(const QString& bundle_dir, const QString& install_root) {
    LegacyState state;
    const QStringList present =
        QDir(bundle_dir).entryList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden);
    for (const QString& folder : present) {
        if (!stateFolderNames().contains(folder, Qt::CaseInsensitive)) {
            continue;
        }
        const QStringList inside =
            QDir(bundle_dir + QLatin1Char('/') + folder)
                .entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
        for (const QString& entry : inside) {
            if (!shippedWithBundle(folder, entry)) {
                state.entries.append({folder, entry});
            }
        }
    }
    // The programs the packages hold, and the shims they ask for by name: 7zip.install's 7z.exe
    // is in Program Files, and only its install script names it (the live run, 2026-11-17).
    QStringList programs;
    for (const QString& lib :
         {bundle_dir + QStringLiteral("/lib"), install_root + QStringLiteral("/lib")}) {
        programs.append(fileNamesUnder(lib));
        programs.append(binFilesDeclaredUnder(lib));
    }
    state.shims = legacyShims(QDir(bundle_dir + QStringLiteral("/bin")).entryList(QDir::Files),
                              programs);
    return state;
}

void moveShims(const no_follow::HeldDirectory& bundle,
               const no_follow::HeldDirectory& root,
               const QStringList& shims,
               Migration& result) {
    if (shims.isEmpty()) {
        return;
    }
    auto bin_to = root.child(QStringLiteral("bin"), true);
    auto bin_from = bundle.child(QStringLiteral("bin"), false);
    if (!bin_to || !bin_from) {
        result.failed.append(QStringLiteral("bin: could not be opened"));
        return;
    }
    for (const QString& shim : shims) {
        moveEntry(*bin_from, *bin_to, shim, QStringLiteral("bin\\") + shim, result);
    }
}

/// Move each of @p entries into the same state folder of the install root. The bundle's folders
/// themselves stay: an older package ships some of them, empty or with its own package.
void moveStateEntries(const no_follow::HeldDirectory& bundle,
                      const no_follow::HeldDirectory& root,
                      const QList<QPair<QString, QString>>& entries,
                      Migration& result) {
    for (const auto& [folder, entry] : entries) {
        auto from = bundle.child(folder, false);
        auto to = root.child(folder, true);
        if (!from || !to) {
            result.failed.append(folder + QStringLiteral(": could not be opened"));
            continue;
        }
        moveEntry(*from, *to, entry, folder + QLatin1Char('\\') + entry, result);
    }
}

}  // namespace

Migration migrateLegacyState(const QString& bundle_dir, const QString& install_root) {
    Migration result;
    if (!QFileInfo(bundle_dir).isDir()) {
        return result;
    }
    const LegacyState state = findLegacyState(bundle_dir, install_root);
    if (state.entries.isEmpty() && state.shims.isEmpty()) {
        return result;  // a clean bundle: nothing Chocolatey made is in it
    }
    auto bundle = no_follow::HeldDirectory::open(bundle_dir);
    auto root = openOrCreate(install_root);
    if (!bundle || !root) {
        result.failed.append(QStringLiteral("the folders could not be opened: ") +
                             (bundle ? root.error() : bundle.error()));
        return result;
    }
    // The shims first: which are Chocolatey's is told by the packages still in lib\.
    moveShims(*bundle, *root, state.shims, result);
    moveStateEntries(*bundle, *root, state.entries, result);
    return result;
}

std::expected<QProcessEnvironment, QString> chocoRunEnvironment(const QString& bundle_dir,
                                                                const QString& data_root,
                                                                QProcessEnvironment base) {
    if (data_root.isEmpty()) {
        return std::unexpected(QStringLiteral("no data folder"));
    }
    const auto root = prepareInstallRoot(bundle_dir, installRootFor(data_root));
    if (!root) {
        return std::unexpected(root.error());
    }
    base.insert(QStringLiteral("ChocolateyInstall"), *root);
    return base;
}

QString installRootFor(const QString& data_root) {
    return QDir::toNativeSeparators(QDir(data_root).filePath(QStringLiteral("chocolatey")));
}

namespace {

/// What the install root gets from the bundle only once, being Chocolatey's to change after: the
/// configuration (sources, features) and Chocolatey's own package, which other packages name as
/// a dependency and Chocolatey upgrades. Empty on success, otherwise why not.
QString copyFirstTimeOnly(const QString& bundle_dir, const no_follow::HeldDirectory& root) {
    if (!QFileInfo::exists(root.filePath(QStringLiteral("lib/chocolatey")))) {
        if (QString failed = refreshFromBundle(bundle_dir, root, QStringLiteral("lib/chocolatey"));
            !failed.isEmpty()) {
            return failed;
        }
    }
    auto config = root.child(QStringLiteral("config"), true);
    if (!config) {
        return config.error();
    }
    const QString bundled_config = bundle_dir + QStringLiteral("/config/chocolatey.config");
    if (QFileInfo::exists(config->filePath(QStringLiteral("chocolatey.config"))) ||
        !QFileInfo::exists(bundled_config)) {
        return {};
    }
    auto copied = no_follow::copyFileInto(bundled_config,
                                          *config,
                                          QStringLiteral("chocolatey.config"),
                                          no_follow::Publish::NoReplace);
    return copied ? QString() : copied.error();
}

}  // namespace

std::expected<QString, QString> prepareInstallRoot(const QString& bundle_dir,
                                                   const QString& install_root) {
    auto root = openOrCreate(install_root);
    if (!root) {
        return std::unexpected(root.error());
    }
    // What choco.exe and a package's install script run from the install root (the helper
    // scripts; shimgen, 7z and checksum in tools\) is always the bundle's.
    for (const QString& name : {QStringLiteral("helpers"), QStringLiteral("tools")}) {
        if (const QString failed = refreshFromBundle(bundle_dir, *root, name); !failed.isEmpty()) {
            return std::unexpected(failed);
        }
    }
    if (const QString failed = copyFirstTimeOnly(bundle_dir, *root); !failed.isEmpty()) {
        return std::unexpected(failed);
    }
    return root->path();
}

QString manualMoveAdvice(const QString& bundle_dir, const QString& install_root) {
    return QStringLiteral(
               "Chocolatey left files in S.A.K.'s own folder that could not be moved. Close "
               "S.A.K. and, from %1 to the same folders in %2, move what is inside lib (all but "
               "lib\\chocolatey), lib-bkp, lib-bad, extensions, .chocolatey, .cache and logs, "
               "and every shim in bin (each .exe but choco.exe); then start S.A.K. again.")
        .arg(QDir::toNativeSeparators(bundle_dir), QDir::toNativeSeparators(install_root));
}

}  // namespace sak::chocolatey_layout
