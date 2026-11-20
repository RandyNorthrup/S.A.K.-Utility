// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file windows_image_servicer.cpp
/// @brief Installs a UUP set's update packages into the ISO UUPMediaConverter built, and refuses
///        an ISO whose images do not report the chosen build.

#include "sak/windows_image_servicer.h"

#include "sak/iso_analyzer.h"
#include "sak/logger.h"
#include "sak/no_follow_fs.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QMap>
#include <QRandomGenerator>
#include <QRegularExpression>

#include <algorithm>
#include <array>
#include <cstdint>
#include <exception>
#include <functional>
#include <tuple>
#include <vector>

#include <windows.h>

#pragma comment(lib, "version.lib")
#include <initializer_list>

namespace sak::windows_image {

namespace {

constexpr int kToolTimeoutMs = 60 * 60 * 1000;  ///< Unpacking or mastering a whole ISO
constexpr int kQueryTimeoutMs = 10 * 60 * 1000;
constexpr int kMillisecondsPerSecond = 1000;
constexpr qint64 kMountAndScratchBytes = 12LL * 1024 * 1024 * 1024;
constexpr int kSetupBootIndex = 2;               ///< boot.wim's Windows Setup image
constexpr int kKbGroup = 1;                      ///< The first capture: a KB number, or a build
constexpr int kNdpGroup = 2;                     ///< The second: the .NET suffix, or a revision
constexpr qsizetype kSeveralEditions = 2;
constexpr qint64 kCopiesOfTheSet = 2;            ///< The base ISO with its media, and the new ISO
constexpr qsizetype kListingSeparatorChars = 2;  ///< expand -D's ": " before each name
constexpr int kOutputTailChars = 600;
/// DISM's "the specified module could not be found" while adding the cumulative update to WinRE,
/// which Microsoft's media dynamic update guidance says to ignore.
QString kWinReIgnorableError() {
    return QStringLiteral("0x8007007e");
}
// The servicing folder's name ("s" + 4 hex digits) and the mount folder in it: short, so DISM's
// paths stay inside Windows' limit (kMaxMountPathChars).
QString kServicingFolderPrefix() {
    return QStringLiteral("s");
}
constexpr int kServicingFolderIdDigits = 4;
constexpr quint32 kServicingFolderIds = 0x10000;
constexpr int kHexBase = 16;

using Step = std::expected<void, QString>;

QString tailOf(const ProcessResult& result) {
    const QString all = (result.std_out + QLatin1Char('\n') + result.std_err).trimmed();
    return all.right(kOutputTailChars);
}

/// One run of a tool; the error names the tool and the end of what it said.
std::expected<ProcessResult, QString> runTool(const QString& program,
                                              const QStringList& args,
                                              int timeout_ms,
                                              const ServicingCallbacks& callbacks,
                                              bool children_leave_job = false) {
    ProcessStreamingRequest request;
    request.program = program;
    request.args = args;
    request.timeout_ms = timeout_ms;
    request.should_cancel = callbacks.cancelled;
    request.options = {
        .child_policy = ChildProcessPolicy::WaitForJobEmpty,
        .job_wait_ms = callbacks.helper_wait_ms,
        .children_leave_job = children_leave_job,
    };
    ProcessResult result = runProcessStreaming(request);
    if (result.cancelled) {
        return std::unexpected(QStringLiteral("Cancelled."));
    }
    if (result.timed_out) {
        return std::unexpected(
            QStringLiteral("%1 did not finish in time.").arg(QFileInfo(program).fileName()));
    }
    return result;
}

Step runChecked(const QString& program,
                const QStringList& args,
                int timeout_ms,
                const ServicingCallbacks& callbacks,
                bool children_leave_job = false) {
    const auto result = runTool(program, args, timeout_ms, callbacks, children_leave_job);
    if (!result) {
        return std::unexpected(result.error());
    }
    if (result->descendants_stopped) {
        return std::unexpected(
            QStringLiteral(
                "%1 %2 left processes running %3 s after it finished; they were stopped.")
                .arg(QFileInfo(program).fileName(), args.value(1))
                .arg(std::max(1, callbacks.helper_wait_ms / kMillisecondsPerSecond)));
    }
    if (result->exit_code != 0) {
        return std::unexpected(QStringLiteral("%1 %2 failed (exit %3): %4")
                                   .arg(QFileInfo(program).fileName(),
                                        args.value(1),
                                        QString::number(result->exit_code),
                                        tailOf(*result)));
    }
    return {};
}

int kbOf(const QString& text) {
    static const QRegularExpression kKb(QStringLiteral("KB(\\d+)"),
                                        QRegularExpression::CaseInsensitiveOption);
    const auto match = kKb.match(text);
    return match.hasMatch() ? match.captured(1).toInt() : 0;
}

/// The KBs the metadata names, by kind.
struct MetadataKbs {
    QList<int> lcus;
    QList<int> enablement;
    int safe_os{0};
    int setup_du{0};
};

MetadataKbs readMetadata(const QStringList& metadata_names) {
    MetadataKbs kbs;
    for (const QString& name : metadata_names) {
        if (name.startsWith(QStringLiteral("outer.AggregatedMetadata_KB"), Qt::CaseInsensitive)) {
            kbs.lcus.append(kbOf(name));
        } else if (name.startsWith(QStringLiteral("EKBUpdateCompDB_KB"), Qt::CaseInsensitive)) {
            kbs.enablement.append(kbOf(name));
        } else if (name.startsWith(QStringLiteral("SafeOSDUCompDB_KB"), Qt::CaseInsensitive)) {
            kbs.safe_os = kbOf(name);
        } else if (name.startsWith(QStringLiteral("SetupDUCompDB_KB"), Qt::CaseInsensitive)) {
            kbs.setup_du = kbOf(name);
        }
    }
    std::ranges::sort(kbs.lcus);
    return kbs;
}

/// The set's Windows update files by KB, and its .NET ones.
struct SetFiles {
    QMap<int, QString> by_kb;
    QStringList dotnet;
};

SetFiles readSetFiles(const QStringList& uup_files) {
    static const QRegularExpression kUpdate(
        QStringLiteral("^Windows1[01]\\.0-KB(\\d+)-x64(-NDP\\d+)?\\.(msu|cab)$"),
        QRegularExpression::CaseInsensitiveOption);
    SetFiles files;
    for (const QString& path : uup_files) {
        const auto match = kUpdate.match(QFileInfo(path).fileName());
        if (!match.hasMatch()) {
            continue;
        }
        if (!match.captured(kNdpGroup).isEmpty()) {
            files.dotnet.append(path);
        } else {
            files.by_kb.insert(match.captured(kKbGroup).toInt(), path);
        }
    }
    return files;
}

/// Take KB @p kb's file of type @p suffix out of @p files.
std::expected<QString, QString> take(SetFiles& files, int kb, const QString& suffix) {
    QString path = files.by_kb.take(kb);
    if (path.isEmpty() || !path.endsWith(suffix, Qt::CaseInsensitive)) {
        return std::unexpected(
            QStringLiteral("The UUP set's metadata names KB%1, but the set has no %2 for it.")
                .arg(QString::number(kb), suffix));
    }
    return path;
}

/// A "Field : value" line of DISM's image details. The space before the colon matters: DISM's own
/// banner line "Version: 10.0.26100.5074" (no space) is the tool's version, not the image's.
QString wimField(const QString& text, const QString& field) {
    const QRegularExpression line(
        QStringLiteral("^\\s*%1\\s+:\\s*(.*?)\\s*$").arg(QRegularExpression::escape(field)),
        QRegularExpression::MultilineOption);
    const auto match = line.match(text);
    return match.hasMatch() ? match.captured(1) : QString();
}

/// What follows an option's colon.
enum class DismValue : std::uint8_t {
    None,
    Path,
    PackagePath,
    Number,
    Compression,
};

/// The DISM commands servicing runs: image files only.
const QStringList& dismCommands() {
    static const QStringList kCommands{
        QStringLiteral("mount-image"),
        QStringLiteral("unmount-image"),
        QStringLiteral("add-package"),
        QStringLiteral("cleanup-image"),
        QStringLiteral("export-image"),
        QStringLiteral("get-wiminfo"),
        QStringLiteral("get-mountedwiminfo"),
    };
    return kCommands;
}

/// Every option servicing passes, and what it takes. Anything else, /Online and /Apply-Image
/// among them, is refused.
const QMap<QString, DismValue>& dismOptions() {
    static const QMap<QString, DismValue> kOptions{
        {QStringLiteral("image"), DismValue::Path},
        {QStringLiteral("imagefile"), DismValue::Path},
        {QStringLiteral("wimfile"), DismValue::Path},
        {QStringLiteral("mountdir"), DismValue::Path},
        {QStringLiteral("scratchdir"), DismValue::Path},
        {QStringLiteral("logpath"), DismValue::Path},
        {QStringLiteral("sourceimagefile"), DismValue::Path},
        {QStringLiteral("destinationimagefile"), DismValue::Path},
        {QStringLiteral("packagepath"), DismValue::PackagePath},
        {QStringLiteral("index"), DismValue::Number},
        {QStringLiteral("sourceindex"), DismValue::Number},
        {QStringLiteral("compress"), DismValue::Compression},
        {QStringLiteral("commit"), DismValue::None},
        {QStringLiteral("discard"), DismValue::None},
        {QStringLiteral("readonly"), DismValue::None},
        {QStringLiteral("startcomponentcleanup"), DismValue::None},
        {QStringLiteral("resetbase"), DismValue::None},
    };
    return kOptions;
}

/// True when @p candidate is an ordinary absolute path below @p root: never a device or volume
/// name (a path that starts with two separators), and never above it through "..".
bool isBelow(const QString& candidate, const QString& root) {
    if (root.isEmpty() || candidate.isEmpty()) {
        return false;
    }
    const QString clean = QDir::cleanPath(QDir::fromNativeSeparators(candidate));
    const QString base = QDir::cleanPath(QDir::fromNativeSeparators(root));
    return !clean.startsWith(QStringLiteral("//")) && QDir::isAbsolutePath(clean) &&
           clean.startsWith(base + QLatin1Char('/'), Qt::CaseInsensitive);
}

struct DismFolders {
    QString work;
    QString uup;
    QString mount;  ///< This run's own mount folder, data\temp\m<4 hex>: allowed as itself only
};

bool samePath(const QString& a, const QString& b) {
    return !b.isEmpty() && QDir::cleanPath(QDir::fromNativeSeparators(a))
                                   .compare(QDir::cleanPath(QDir::fromNativeSeparators(b)),
                                            Qt::CaseInsensitive) == 0;
}

/// Why the path @p value is not one servicing may name, or empty: inside the work folder, or for
/// a package (@p package) also the UUP set.
QString dismPathProblem(bool package, const QString& value, const DismFolders& folders) {
    const bool inside = isBelow(value, folders.work) || (package && isBelow(value, folders.uup)) ||
                        samePath(value, folders.mount);
    return inside ? QString() : QStringLiteral("is outside the servicing folder");
}

/// Why @p value is wrong for an option that takes @p kind, or empty when it is right.
QString dismValueProblem(DismValue kind, const QString& value, const DismFolders& folders) {
    static const QRegularExpression kImageNumber(QStringLiteral("^[1-9][0-9]{0,2}$"));
    switch (kind) {
    case DismValue::None:
        return value.isNull() ? QString() : QStringLiteral("takes no value");
    case DismValue::Number:
        return kImageNumber.match(value).hasMatch() ? QString()
                                                    : QStringLiteral("is not an image number");
    case DismValue::Compression:
        return value == QStringLiteral("max") ? QString() : QStringLiteral("is not max");
    case DismValue::PackagePath:
    case DismValue::Path:
        return dismPathProblem(kind == DismValue::PackagePath, value, folders);
    }
    return QStringLiteral("is not understood");
}

/// Why @p arg is not one servicing may pass, or empty. Collects the commands it names and whether
/// it is a scratch folder.
QString dismArgumentProblem(const QString& arg,
                            const DismFolders& folders,
                            QStringList* commands,
                            bool* scratch) {
    if (!arg.startsWith(QLatin1Char('/'))) {
        return QStringLiteral("is not a DISM option");
    }
    const qsizetype colon = arg.indexOf(QLatin1Char(':'));
    const QString name = arg.mid(1, colon < 0 ? -1 : colon - 1).toLower();
    if (dismCommands().contains(name)) {
        commands->append(name);
        return colon < 0 ? QString() : QStringLiteral("takes no value");
    }
    if (!dismOptions().contains(name)) {
        return QStringLiteral("is not a command or option servicing uses");
    }
    *scratch = *scratch || name == QStringLiteral("scratchdir");
    const QString value = colon < 0 ? QString() : arg.mid(colon + 1);
    return dismValueProblem(dismOptions().value(name), value, folders);
}

}  // namespace

std::expected<QStringList, QString> dismArguments(const QStringList& args,
                                                  const QString& work_folder,
                                                  const QString& uup_folder,
                                                  const QString& mount_folder) {
    const DismFolders folders{.work = work_folder, .uup = uup_folder, .mount = mount_folder};
    QStringList commands;
    bool scratch = false;
    for (const QString& arg : args) {
        if (const QString problem = dismArgumentProblem(arg, folders, &commands, &scratch);
            !problem.isEmpty()) {
            return std::unexpected(
                QStringLiteral("Refused DISM argument %1: it %2.").arg(arg, problem));
        }
    }
    if (commands.size() != 1) {
        return std::unexpected(
            QStringLiteral("Refused DISM command line: it must name exactly one command (%1).")
                .arg(args.join(QLatin1Char(' '))));
    }
    // value(0), not first(): a mistake in the check above must refuse or pass, never crash.
    const QString command = commands.value(0);
    const bool services = command == QStringLiteral("add-package") ||
                          command == QStringLiteral("cleanup-image");
    if (services && !scratch) {
        return std::unexpected(
            QStringLiteral("Refused DISM /%1: it needs a /ScratchDir in the servicing folder.")
                .arg(command));
    }
    return QStringList{QStringLiteral("/English")} + args +
           QStringList{QStringLiteral("/LogPath:%1").arg(dismLogFile(work_folder))};
}

// ============================================================================
// Pure parts
// ============================================================================

QString Build::text() const {
    return QStringLiteral("%1.%2").arg(build).arg(revision);
}

std::optional<Build> parseBuild(const QString& text) {
    static const QRegularExpression kBuild(QStringLiteral("^(\\d{4,6})\\.(\\d{1,6})$"));
    const auto match = kBuild.match(text.trimmed());
    if (!match.hasMatch()) {
        return std::nullopt;
    }
    return Build{
        .build = match.captured(kKbGroup).toInt(),
        .revision = match.captured(kNdpGroup).toInt(),
    };
}

int baseBuildOf(int build) {
    struct Enablement {
        int release;
        int base;
    };
    static constexpr std::array<Enablement, 6> kEnablement{
        {
            {.release = 26'300, .base = 26'100},
            {.release = 26'200, .base = 26'100},
            {.release = 22'631, .base = 22'621},
            {.release = 19'045, .base = 19'041},
            {.release = 19'044, .base = 19'041},
            {.release = 19'043, .base = 19'041},
        },
    };
    for (const Enablement& row : kEnablement) {
        if (row.release == build) {
            return row.base;
        }
    }
    return build;
}

namespace {

QStringList setupDismFiles() {
    // dism.exe, its providers, and the System32 libraries it loads that the host may hold in an
    // older version (from the ADK's own DISM folder: DISM's API, imaging and logging libraries).
    return {
        QStringLiteral("dism.exe"),
        QStringLiteral("dismapi.dll"),
        QStringLiteral("wimgapi.dll"),
        QStringLiteral("wdscore.dll"),
        QStringLiteral("ssshim.dll"),
        QStringLiteral("cmiv2.dll"),
        QStringLiteral("Dism"),
    };
}

}  // namespace

std::expected<void, QString> copySetupDism(const QString& system32, const QString& into) {
    for (const QString& name : setupDismFiles()) {
        const QFileInfo from(QDir(system32).filePath(name));
        if (!from.exists()) {
            if (name == QStringLiteral("dism.exe") || name == QStringLiteral("Dism")) {
                return std::unexpected(QStringLiteral("Windows Setup's image has no %1").arg(name));
            }
            continue;  // a library this build does not have beside DISM
        }
        const QString target = QDir(into).filePath(name);
        if (from.isDir()) {
            QDirIterator it(from.absoluteFilePath(), QDir::Files, QDirIterator::Subdirectories);
            while (it.hasNext()) {
                const QString file = it.next();
                const QString relative = QDir(from.absoluteFilePath()).relativeFilePath(file);
                const QString to = QDir(target).filePath(relative);
                QDir().mkpath(QFileInfo(to).absolutePath());
                if (auto copied = no_follow::copyFileTo(file, to, no_follow::Publish::NoReplace);
                    !copied) {
                    return copied;
                }
            }
            continue;
        }
        if (auto copied = no_follow::copyFileTo(
                from.absoluteFilePath(), target, no_follow::Publish::NoReplace);
            !copied) {
            return copied;
        }
    }
    return {};
}

bool UpdatePackages::isEmpty() const {
    return target_lcu.isEmpty() && checkpoint_lcus.isEmpty() && enablement.isEmpty() &&
           safe_os.isEmpty() && setup_du.isEmpty() && dotnet.isEmpty();
}

std::expected<UpdatePackages, QString> classifyUpdates(const QStringList& uup_files,
                                                       const QStringList& metadata_names) {
    const MetadataKbs kbs = readMetadata(metadata_names);
    SetFiles files = readSetFiles(uup_files);
    UpdatePackages packages;
    packages.dotnet = files.dotnet;
    for (const int kb : kbs.lcus) {
        const auto msu = take(files, kb, QStringLiteral(".msu"));
        if (!msu) {
            return std::unexpected(msu.error());
        }
        if (kb == kbs.lcus.last()) {
            packages.target_lcu = *msu;  // the newest cumulative update is the build
        } else {
            packages.checkpoint_lcus.append(*msu);
        }
    }
    for (const int kb : kbs.enablement) {
        const auto cab = take(files, kb, QStringLiteral(".cab"));
        if (!cab) {
            return std::unexpected(cab.error());
        }
        packages.enablement.append(*cab);
    }
    for (const auto& [kb, slot] :
         {std::pair{kbs.safe_os, &packages.safe_os}, std::pair{kbs.setup_du, &packages.setup_du}}) {
        if (kb == 0) {
            continue;
        }
        const auto cab = take(files, kb, QStringLiteral(".cab"));
        if (!cab) {
            return std::unexpected(cab.error());
        }
        *slot = *cab;
    }
    if (!files.by_kb.isEmpty()) {
        return std::unexpected(QStringLiteral("The UUP set has %1, which its metadata does not "
                                              "explain, so S.A.K. does not guess what it is.")
                                   .arg(QFileInfo(files.by_kb.first()).fileName()));
    }
    return packages;
}

std::optional<WimImage> parseWimImage(const QString& dism_output) {
    WimImage image;
    bool index_ok = false;
    bool sp_ok = false;
    image.index = wimField(dism_output, QStringLiteral("Index")).toInt(&index_ok);
    image.name = wimField(dism_output, QStringLiteral("Name"));
    image.edition = wimField(dism_output, QStringLiteral("Edition"));
    image.version = wimField(dism_output, QStringLiteral("Version"));
    image.sp_build = wimField(dism_output, QStringLiteral("ServicePack Build")).toInt(&sp_ok);
    if (!index_ok || !sp_ok || image.version.isEmpty() || image.edition.isEmpty()) {
        return std::nullopt;
    }
    return image;
}

QList<int> parseWimIndexes(const QString& dism_output) {
    static const QRegularExpression kIndex(QStringLiteral("^\\s*Index\\s*:\\s*(\\d+)\\s*$"),
                                           QRegularExpression::MultilineOption);
    QList<int> indexes;
    for (auto it = kIndex.globalMatch(dism_output); it.hasNext();) {
        indexes.append(it.next().captured(1).toInt());
    }
    return indexes;
}

std::expected<void, QString> buildMatches(const QList<WimImage>& images, const Build& expected) {
    if (images.isEmpty()) {
        return std::unexpected(QStringLiteral("The ISO's install image has no images to check."));
    }
    const QString version = QStringLiteral("10.0.%1").arg(expected.build);
    for (const WimImage& image : images) {
        if (image.version != version || image.sp_build != expected.revision) {
            return std::unexpected(
                QStringLiteral("The finished ISO is not the build that was chosen: image %1 (%2) "
                               "is %3.%4, not %5. It was not saved.")
                    .arg(QString::number(image.index),
                         image.name,
                         image.version,
                         QString::number(image.sp_build),
                         version + QLatin1Char('.') + QString::number(expected.revision)));
        }
    }
    return {};
}

QList<int> imagesToRemove(const QList<WimImage>& images, const QStringList& chosen) {
    QList<int> remove;
    if (chosen.size() < kSeveralEditions) {
        return remove;
    }
    for (const WimImage& image : images) {
        const bool wanted = std::ranges::any_of(chosen, [&image](const QString& edition) {
            return image.edition.compare(edition, Qt::CaseInsensitive) == 0;
        });
        if (!wanted) {
            remove.append(image.index);
        }
    }
    std::ranges::sort(remove, std::greater<>());
    return remove;
}

std::expected<void, QString> editionsMatch(const QList<WimImage>& images,
                                           const QStringList& chosen) {
    for (const QString& edition : chosen) {
        const bool present = std::ranges::any_of(images, [&edition](const WimImage& image) {
            return image.edition.compare(edition, Qt::CaseInsensitive) == 0;
        });
        if (!present) {
            QStringList found;
            for (const WimImage& image : images) {
                found.append(image.edition);
            }
            return std::unexpected(QStringLiteral("The finished ISO has no %1 edition (it has %2). "
                                                  "It was not saved.")
                                       .arg(edition, found.join(QStringLiteral(", "))));
        }
    }
    return {};
}

std::expected<void, QString> hostDismCanService(int host_dism_build, int image_build) {
    if (host_dism_build > 0 && host_dism_build >= image_build) {
        return {};
    }
    return std::unexpected(
        QStringLiteral("This PC's DISM is build %1, older than the Windows image (build %2), so "
                       "it cannot install the image's updates. Build this ISO on a PC running "
                       "Windows 11 version 24H2 (build 26100) or later.")
            .arg(QString::number(host_dism_build), QString::number(image_build)));
}

int executableBuild(const QString& path) {
    const std::wstring file = QDir::toNativeSeparators(path).toStdWString();
    DWORD ignored = 0;
    const DWORD size = GetFileVersionInfoSizeW(file.c_str(), &ignored);
    if (size == 0) {
        return 0;
    }
    std::vector<char> data(size);
    VS_FIXEDFILEINFO* info = nullptr;
    UINT length = 0;
    if ((GetFileVersionInfoW(file.c_str(), 0, size, data.data()) == 0) ||
        (VerQueryValueW(data.data(), L"\\", reinterpret_cast<void**>(&info), &length) == 0) ||
        info == nullptr) {
        return 0;
    }
    return static_cast<int>(HIWORD(info->dwFileVersionLS));
}

qint64 servicingScratchBytes(qint64 uup_set_bytes) {
    // The base ISO and its unpacked media (each about two thirds of the set), the new ISO, and a
    // mounted image with DISM's scratch.
    return (kCopiesOfTheSet * std::max<qint64>(uup_set_bytes, 0)) + kMountAndScratchBytes;
}

QString newServicingFolder(const QString& run_folder) {
    const QDir run(run_folder);
    for (;;) {
        const QString name =
            kServicingFolderPrefix() +
            QStringLiteral("%1").arg(QRandomGenerator::system()->bounded(kServicingFolderIds),
                                     kServicingFolderIdDigits,
                                     kHexBase,
                                     QLatin1Char('0'));
        if (!run.exists(name)) {
            return run.filePath(name);
        }
    }
}

QString longestMountFolder(const QString& temp_root) {
    const QString longest_id(app_paths::kMountFolderRandomHexDigits, QLatin1Char('f'));
    return QDir::toNativeSeparators(
        QDir(temp_root).filePath(QString::fromLatin1(app_paths::kMountFolderPrefix) + longest_id));
}

QString mountPathRefusal(const QString& temp_root) {
    const qsizetype length = longestMountFolder(temp_root).size();
    if (length <= kMaxMountPathChars) {
        return {};
    }
    return QStringLiteral(
               "S.A.K. runs from a folder too deep for Windows to install this build's updates: "
               "the image would be mounted at a path of %1 characters, and Windows' path limit "
               "leaves room for %2 at most. Move the S.A.K. folder closer to the drive root, for "
               "example D:\\SAK, and start again. Nothing was downloaded.")
        .arg(length)
        .arg(kMaxMountPathChars);
}

QString fileSystemRefusal(const QString& file_system) {
    if (file_system.compare(QStringLiteral("NTFS"), Qt::CaseInsensitive) == 0) {
        return {};
    }
    const QString named = file_system.isEmpty()
                              ? QStringLiteral(
                                    "a drive whose file system could "
                                    "not be read")
                              : QStringLiteral("a drive formatted %1").arg(file_system);
    return QStringLiteral(
               "UUP image building needs S.A.K. on an NTFS drive: this copy runs from %1, "
               "where Windows cannot hold the converter's virtual disk or mount the "
               "images the build services. Move the S.A.K. folder to an NTFS drive and "
               "start again. Nothing was downloaded.")
        .arg(named);
}

QStringList parseMountedImageFolders(const QString& dism_output) {
    static const QRegularExpression kMountDir(QStringLiteral("^\\s*Mount Dir\\s*:\\s*(.+?)\\s*$"),
                                              QRegularExpression::MultilineOption);
    QStringList folders;
    for (auto it = kMountDir.globalMatch(dism_output); it.hasNext();) {
        folders.append(it.next().captured(1));
    }
    return folders;
}

QString dismLogFile(const QString& work_folder) {
    return QDir::toNativeSeparators(QDir(work_folder).filePath(QStringLiteral("servicing.log")));
}

std::expected<QStringList, QString> staleMountDiscardArguments(const QString& mount_folder,
                                                               const QString& temp_root,
                                                               const QString& work_folder) {
    if (!isBelow(mount_folder, temp_root)) {
        return std::unexpected(
            QStringLiteral("%1 is not a mount S.A.K. made; it is left alone.").arg(mount_folder));
    }
    return QStringList{
        QStringLiteral("/English"),
        QStringLiteral("/Unmount-Image"),
        QStringLiteral("/MountDir:%1").arg(QDir::toNativeSeparators(mount_folder)),
        QStringLiteral("/Discard"),
        QStringLiteral("/LogPath:%1").arg(dismLogFile(work_folder)),
    };
}

QStringList cdimageArguments(const QString& media, const QString& iso, const QString& label) {
    const QString root = QDir::toNativeSeparators(media);
    return {
        QStringLiteral("-bootdata:2#p0,e,b%1\\boot\\etfsboot.com"
                       "#pEF,e,b%1\\efi\\microsoft\\boot\\efisys_noprompt.bin")
            .arg(root),
        QStringLiteral("-o"),
        QStringLiteral("-h"),
        QStringLiteral("-m"),
        QStringLiteral("-u2"),
        QStringLiteral("-udfver102"),
        QStringLiteral("-l%1").arg(label),
        root,
        QDir::toNativeSeparators(iso),
    };
}

// ============================================================================
// The run
// ============================================================================

namespace {

using StepFn = std::function<Step()>;

/// Run @p steps in order; the first failure ends the run and is the result.
Step inOrder(std::initializer_list<StepFn> steps) {
    for (const StepFn& step : steps) {
        if (auto done = step(); !done) {
            return done;
        }
    }
    return {};
}

/// One servicing run's folders and tools.
class Servicer {
public:
    Servicer(const ServicingJob& job, const ServicingCallbacks& callbacks)
        : m_job(job)
        , m_callbacks(callbacks)
        , m_media(QDir(job.work_folder).filePath(QStringLiteral("media")))
        , m_mount(job.mount_folder)
        , m_scratch(QDir(job.work_folder).filePath(QStringLiteral("t")))
        , m_winre(QDir(job.work_folder).filePath(QStringLiteral("winre.wim")))
        , m_dism(job.tools.dism) {}
    ~Servicer() {
        // A destructor must not throw (only an allocation can fail here); a mount left behind is
        // discarded by the next run as a stale mount of its own.
        try {
            discardMount();
        } catch (const std::exception& error) {
            sak::logError("Windows image servicing: discarding the mount at teardown failed: {}",
                          error.what());
        } catch (...) {
            sak::logError(
                "Windows image servicing: discarding the mount at teardown failed "
                "(non-standard exception)");
        }
    }
    Servicer(const Servicer&) = delete;
    Servicer& operator=(const Servicer&) = delete;
    Servicer(Servicer&&) = delete;
    Servicer& operator=(Servicer&&) = delete;

    std::expected<ServicingReport, QString> run();

private:
    [[nodiscard]] QString media(const QString& relative) const {
        return QDir(m_media).filePath(relative);
    }
    [[nodiscard]] QString inImage(const QString& relative) const {
        return QDir(m_mount).filePath(relative);
    }
    [[nodiscard]] QString imageArg() const {
        return QStringLiteral("/Image:%1").arg(QDir::toNativeSeparators(m_mount));
    }
    Step say(const QString& status, int percent) const;
    Step makeFolders() const;
    Step unpack(bool whole_iso) const;
    std::expected<UpdatePackages, QString> packagesInSet() const;
    std::expected<QStringList, QString> metadataNames(const QDir& set) const;
    std::expected<QList<WimImage>, QString> imagesOf(const QString& wim) const;
    [[nodiscard]] std::expected<QStringList, QString> dismLine(const QStringList& args) const;
    Step dism(const QStringList& args) const;
    Step dismMount(const QStringList& args) const;
    Step recoverStaleMounts(QStringList* recovered) const;
    std::expected<ProcessResult, QString> dismQuery(const QStringList& args) const;
    Step mount(const QString& wim, int index);
    Step unmount(bool commit);
    Step addPackage(const QString& package);
    std::expected<QString, QString> stagedAlone(const QString& package) const;
    Step addCumulativeUpdates(const UpdatePackages& packages);
    Step addPackages(const QStringList& packages);
    Step cleanup(bool reset_base) const;
    Step takeWinRe();
    Step serviceWinRe(const UpdatePackages& packages);
    Step serviceInstallImage(const UpdatePackages& packages, int index);
    Step serviceInstallImages(const UpdatePackages& packages);
    Step serviceBootImage(const UpdatePackages& packages, int index);
    Step copySetupBack() const;
    Step expandSetupUpdate(const UpdatePackages& packages) const;
    Step exportAll(const QString& wim) const;
    Step exportImages(const QString& wim, const QList<WimImage>& images) const;
    Step checkHostDism();
    Step borrowSetupDism();
    Step keepChosenEditions(bool* removed_any) const;
    Step applyUpdates(const UpdatePackages& packages);
    Step master() const;
    void discardMount();

    const ServicingJob& m_job;
    const ServicingCallbacks& m_callbacks;
    QString m_media;
    QString m_mount;
    QString m_scratch;
    QString m_winre;
    QString m_dism;  ///< The host's dism.exe, or the build's own (borrowSetupDism)
    bool m_mounted{false};
    QStringList m_installed;
};

Step Servicer::say(const QString& status, int percent) const {
    if (m_callbacks.cancelled && m_callbacks.cancelled()) {
        return std::unexpected(QStringLiteral("Cancelled."));
    }
    sak::logInfo("Windows image servicing: {}", status.toStdString());
    if (m_callbacks.progress) {
        m_callbacks.progress(status, percent);
    }
    return {};
}

Step Servicer::makeFolders() const {
    for (const QString& folder : {m_media, m_mount, m_scratch}) {
        if (!QDir().mkpath(folder)) {
            return std::unexpected(QStringLiteral("Could not create %1").arg(folder));
        }
    }
    return {};
}

Step Servicer::unpack(bool whole_iso) const {
    QStringList args{
        QStringLiteral("x"),
        QStringLiteral("-y"),
        QStringLiteral("-o%1").arg(QDir::toNativeSeparators(m_media)),
        m_job.base_iso,
    };
    if (!whole_iso) {
        args.append(QStringLiteral("sources\\install.wim"));  // only what the gate reads
    }
    if (auto done = runChecked(m_job.tools.seven_zip, args, kToolTimeoutMs, m_callbacks); !done) {
        return done;
    }
    if (!QFileInfo(media(QStringLiteral("sources/install.wim"))).isFile()) {
        return std::unexpected(
            QStringLiteral("The converter's ISO has no sources\\install.wim to "
                           "update or check."));
    }
    return {};
}

std::expected<QStringList, QString> Servicer::dismLine(const QStringList& args) const {
    // The mount folder of the moment: a new one after every unmount (next_mount_folder).
    return dismArguments(args, m_job.work_folder, m_job.uup_folder, m_mount);
}

Step Servicer::dism(const QStringList& args) const {
    const auto line = dismLine(args);
    if (!line) {
        return std::unexpected(line.error());
    }
    return runChecked(m_dism, *line, kDismCallTimeoutMs, m_callbacks);
}

std::expected<ProcessResult, QString> Servicer::dismQuery(const QStringList& args) const {
    const auto line = dismLine(args);
    if (!line) {
        return std::unexpected(line.error());
    }
    return runTool(m_dism, *line, kQueryTimeoutMs, m_callbacks);
}

// DISM /Mount-Image starts wimserv.exe, which serves the mounted image until /Unmount-Image and so
// must outlive dism.exe: this run alone lets dism.exe's children leave its Job (dism.exe stays in
// it). Servicing always unmounts (discardMount), and recovers its own stale mounts first.
Step Servicer::dismMount(const QStringList& args) const {
    if (args.value(0) != QStringLiteral("/Mount-Image")) {
        return std::unexpected(QStringLiteral("Only /Mount-Image may let DISM's children go."));
    }
    const auto line = dismLine(args);
    if (!line) {
        return std::unexpected(line.error());
    }
    return runChecked(m_dism, *line, kDismCallTimeoutMs, m_callbacks, true);
}

Step Servicer::mount(const QString& wim, int index) {
    // S.A.K.'s hold on the mount folder goes first: DISM cannot unmount from a folder S.A.K. holds
    // open. The folder is checked to still be the one this run made.
    if (m_callbacks.before_mount) {
        if (auto released = m_callbacks.before_mount(m_mount); !released) {
            return std::unexpected(released.error());
        }
    }
    sak::logInfo("Windows image servicing: mounting at {} ({} characters, limit {})",
                 QDir::toNativeSeparators(m_mount).toStdString(),
                 QDir::toNativeSeparators(m_mount).size(),
                 kMaxMountPathChars);
    auto mounted = dismMount({
        QStringLiteral("/Mount-Image"),
        QStringLiteral("/ImageFile:%1").arg(QDir::toNativeSeparators(wim)),
        QStringLiteral("/Index:%1").arg(index),
        QStringLiteral("/MountDir:%1").arg(QDir::toNativeSeparators(m_mount)),
    });
    // Even a mount that reported a failure may be mounted (testpc2: DISM finished the mount, then
    // its helpers outlived it), so discardMount always tries; a discard of nothing just fails.
    m_mounted = true;
    if (mounted && m_callbacks.after_mount) {
        // The folder was not held for the mount: it must still be the one this run made.
        if (auto same = m_callbacks.after_mount(m_mount); !same) {
            discardMount();
            return std::unexpected(same.error());
        }
    }
    return mounted;
}

Step Servicer::unmount(bool commit) {
    auto done = dism({
        QStringLiteral("/Unmount-Image"),
        QStringLiteral("/MountDir:%1").arg(QDir::toNativeSeparators(m_mount)),
        commit ? QStringLiteral("/Commit") : QStringLiteral("/Discard"),
    });
    m_mounted = m_mounted && !done;
    if (done && m_callbacks.next_mount_folder) {
        // The folder an image was mounted at is never used again.
        auto next = m_callbacks.next_mount_folder(m_mount);
        if (!next) {
            return std::unexpected(next.error());
        }
        m_mount = *next;
    }
    return done;
}

void Servicer::discardMount() {
    if (!m_mounted) {
        return;
    }
    // Whatever went wrong, the image is not left mounted: it is discarded. (DISM's
    // /Cleanup-Mountpoints would reach every mount on the PC, other programs' too, so it is not
    // among the commands servicing runs.)
    const ServicingCallbacks uncancellable{
        .progress = m_callbacks.progress,
        .cancelled = {},
        .helper_wait_ms = m_callbacks.helper_wait_ms,
        .before_mount = nullptr,
        .after_mount = nullptr,
        .next_mount_folder = nullptr,
    };
    const auto line = dismLine({
        QStringLiteral("/Unmount-Image"),
        QStringLiteral("/MountDir:%1").arg(QDir::toNativeSeparators(m_mount)),
        QStringLiteral("/Discard"),
    });
    if (line) {
        // A discard that fails leaves the image mounted below this run's folder; the next run
        // discards it as a stale mount of its own (recoverStaleMounts), so it is logged here.
        if (auto discarded = runChecked(m_dism, *line, kQueryTimeoutMs, uncancellable);
            !discarded) {
            sak::logError("Windows image servicing: could not discard the mount at {}: {}",
                          QDir::toNativeSeparators(m_mount).toStdString(),
                          discarded.error().toStdString());
        }
    }
    m_mounted = false;
}

Step Servicer::addPackage(const QString& package) {
    auto added = dism({
        imageArg(),
        QStringLiteral("/Add-Package"),
        QStringLiteral("/PackagePath:%1").arg(QDir::toNativeSeparators(package)),
        QStringLiteral("/ScratchDir:%1").arg(QDir::toNativeSeparators(m_scratch)),
    });
    const QString kb = QStringLiteral("KB%1").arg(kbOf(QFileInfo(package).fileName()));
    if (added && !m_installed.contains(kb)) {
        m_installed.append(kb);
    }
    return added;
}

/// @p package copied alone into a folder of its own in the work folder, so DISM sees no other
/// update beside it (copied once per run).
std::expected<QString, QString> Servicer::stagedAlone(const QString& package) const {
    const QString name = QFileInfo(package).fileName();
    const QString folder =
        QDir(m_job.work_folder).filePath(QStringLiteral("lcu-KB%1").arg(kbOf(name)));
    if (!QDir().mkpath(folder)) {
        return std::unexpected(QStringLiteral("Could not create %1").arg(folder));
    }
    QString copy = QDir(folder).filePath(name);
    if (!QFileInfo::exists(copy)) {
        if (auto copied = no_follow::copyFileTo(package, copy, no_follow::Publish::NoReplace);
            !copied) {
            return std::unexpected(copied.error());
        }
    }
    return copy;
}

// testpc2's live 26300 run: handed the target update with the checkpoint beside it, DISM staged
// the target's drivers into the 26100.1 image during the checkpoint and failed (helloface.inf,
// 0x8007000d, "no longer serviceable"). Microsoft allows separate calls, checkpoint first, when no
// language or feature is being added; abbodi1406's W10UI adds KB5043080 alone from a folder of its
// own for the same reason. So each checkpoint goes in alone, oldest first, then the target alone.
Step Servicer::addCumulativeUpdates(const UpdatePackages& packages) {
    QStringList checkpoints = packages.checkpoint_lcus;
    std::ranges::sort(checkpoints, [](const QString& a, const QString& b) {
        return kbOf(QFileInfo(a).fileName()) < kbOf(QFileInfo(b).fileName());
    });
    for (const QString& update : checkpoints + QStringList{packages.target_lcu}) {
        const auto staged = stagedAlone(update);
        if (!staged) {
            return std::unexpected(staged.error());
        }
        if (auto added = addPackage(*staged); !added) {
            return added;
        }
    }
    return {};
}

Step Servicer::addPackages(const QStringList& packages) {
    for (const QString& package : packages) {
        if (auto added = addPackage(package); !added) {
            return added;
        }
    }
    return {};
}

Step Servicer::cleanup(bool reset_base) const {
    QStringList args{
        imageArg(),
        QStringLiteral("/Cleanup-Image"),
        QStringLiteral("/StartComponentCleanup"),
        QStringLiteral("/ScratchDir:%1").arg(QDir::toNativeSeparators(m_scratch)),
    };
    if (reset_base) {
        args.append(QStringLiteral("/ResetBase"));
    }
    return dism(args);
}

std::expected<QList<WimImage>, QString> Servicer::imagesOf(const QString& wim) const {
    const QString file = QStringLiteral("/WimFile:%1").arg(QDir::toNativeSeparators(wim));
    const auto listing = dismQuery({QStringLiteral("/Get-WimInfo"), file});
    if (!listing || listing->exit_code != 0) {
        return std::unexpected(listing ? tailOf(*listing) : listing.error());
    }
    QList<WimImage> images;
    for (const int index : parseWimIndexes(listing->std_out)) {
        const auto details = dismQuery(
            {QStringLiteral("/Get-WimInfo"), file, QStringLiteral("/Index:%1").arg(index)});
        const auto image = details ? parseWimImage(details->std_out) : std::nullopt;
        if (!image) {
            return std::unexpected(QStringLiteral("DISM did not describe image %1 of %2")
                                       .arg(QString::number(index), QFileInfo(wim).fileName()));
        }
        images.append(*image);
    }
    return images;
}

std::expected<QStringList, QString> Servicer::metadataNames(const QDir& set) const {
    const QStringList metadata = set.entryList({QStringLiteral("*.AggregatedMetadata.cab")},
                                               QDir::Files);
    if (metadata.isEmpty()) {
        return QStringList();
    }
    const auto listing = runTool(m_job.tools.expand,
                                 {QStringLiteral("-D"), set.filePath(metadata.first())},
                                 kQueryTimeoutMs,
                                 m_callbacks);
    if (!listing || listing->exit_code != 0) {
        return std::unexpected(QStringLiteral("Could not read the UUP set's metadata: %1")
                                   .arg(listing ? tailOf(*listing) : listing.error()));
    }
    QStringList names;
    for (const QString& line : listing->std_out.split(QLatin1Char('\n'))) {
        const qsizetype colon = line.lastIndexOf(QStringLiteral(": "));
        if (colon > 0) {
            names.append(line.mid(colon + kListingSeparatorChars).trimmed());
        }
    }
    return names;
}

std::expected<UpdatePackages, QString> Servicer::packagesInSet() const {
    const QDir set(m_job.uup_folder);
    QStringList files;
    for (const QString& name : set.entryList(QDir::Files)) {
        files.append(set.filePath(name));
    }
    const auto names = metadataNames(set);
    if (!names) {
        return std::unexpected(names.error());
    }
    return classifyUpdates(files, *names);
}

Step Servicer::takeWinRe() {
    return inOrder({
        [this] { return mount(media(QStringLiteral("sources/install.wim")), 1); },
        [this] {
            return no_follow::copyFileTo(inImage(
                                             QStringLiteral("Windows/System32/Recovery/Winre.wim")),
                                         m_winre,
                                         no_follow::Publish::NoReplace);
        },
        [this] { return unmount(false); },
    });
}

Step Servicer::serviceWinRe(const UpdatePackages& packages) {
    return inOrder({
        [this] { return takeWinRe(); },
        [this] { return mount(m_winre, 1); },
        [this, &packages] -> Step {
            const Step lcu = addPackage(packages.target_lcu);
            const bool ignorable = !lcu && lcu.error().contains(kWinReIgnorableError(),
                                                                Qt::CaseInsensitive);
            return ignorable ? Step{} : lcu;
        },
        [this, &packages] {
            return packages.safe_os.isEmpty() ? Step{} : addPackage(packages.safe_os);
        },
        [this] { return cleanup(true); },
        [this] { return unmount(true); },
    });
}

Step Servicer::serviceInstallImage(const UpdatePackages& packages, int index) {
    return inOrder({
        [this, index] { return mount(media(QStringLiteral("sources/install.wim")), index); },
        [this, &packages] { return addCumulativeUpdates(packages); },
        [this, &packages] { return addPackages(packages.enablement); },
        [this] {
            return no_follow::copyFileTo(m_winre,
                                         inImage(
                                             QStringLiteral("Windows/System32/Recovery/Winre.wim")),
                                         no_follow::Publish::ReplaceName);
        },
        [this] { return cleanup(false); },
        [this, &packages] { return addPackages(packages.dotnet); },
        [this] { return unmount(true); },
    });
}

Step Servicer::serviceInstallImages(const UpdatePackages& packages) {
    constexpr int kFirstPercent = 10;
    constexpr int kSpanPercent = 60;
    const auto images = imagesOf(media(QStringLiteral("sources/install.wim")));
    if (!images) {
        return std::unexpected(images.error());
    }
    const qsizetype count = images->size();
    for (qsizetype i = 0; i < count; ++i) {
        const WimImage& image = images->at(i);
        const QString status = QStringLiteral("Installing the updates into %1 (%2 of %3)...")
                                   .arg(image.name, QString::number(i + 1), QString::number(count));
        auto step = inOrder({
            [&] { return say(status, kFirstPercent + static_cast<int>(kSpanPercent * i / count)); },
            [&] { return serviceInstallImage(packages, image.index); },
        });
        if (!step) {
            return step;
        }
    }
    return {};
}

Step Servicer::copySetupBack() const {
    // Setup on the media must match the updated Setup image.
    for (const QString& file : {QStringLiteral("setup.exe"), QStringLiteral("setuphost.exe")}) {
        const QString from = inImage(QStringLiteral("sources/") + file);
        if (!QFileInfo::exists(from)) {
            continue;
        }
        auto copied = no_follow::copyFileTo(from,
                                            media(QStringLiteral("sources/") + file),
                                            no_follow::Publish::ReplaceName);
        if (!copied) {
            return copied;
        }
    }
    return {};
}

Step Servicer::serviceBootImage(const UpdatePackages& packages, int index) {
    return inOrder({
        [this, index] { return mount(media(QStringLiteral("sources/boot.wim")), index); },
        [this, &packages] { return addCumulativeUpdates(packages); },
        [this] { return cleanup(false); },
        [this, index] { return index == kSetupBootIndex ? copySetupBack() : Step{}; },
        [this] { return unmount(true); },
    });
}

Step Servicer::expandSetupUpdate(const UpdatePackages& packages) const {
    if (packages.setup_du.isEmpty()) {
        return {};
    }
    return runChecked(m_job.tools.expand,
                      {
                          packages.setup_du,
                          QStringLiteral("-F:*"),
                          QDir::toNativeSeparators(media(QStringLiteral("sources"))),
                      },
                      kToolTimeoutMs,
                      m_callbacks);
}

Step Servicer::exportAll(const QString& wim) const {
    // Exporting drops what the updates superseded; the image shrinks back towards its first size.
    const auto images = imagesOf(wim);
    if (!images) {
        return std::unexpected(images.error());
    }
    return exportImages(wim, *images);
}

Step Servicer::exportImages(const QString& wim, const QList<WimImage>& images) const {
    const QString exported = wim + QStringLiteral(".export");
    for (const WimImage& image : images) {
        auto step = dism({
            QStringLiteral("/Export-Image"),
            QStringLiteral("/SourceImageFile:%1").arg(QDir::toNativeSeparators(wim)),
            QStringLiteral("/SourceIndex:%1").arg(image.index),
            QStringLiteral("/DestinationImageFile:%1").arg(QDir::toNativeSeparators(exported)),
            QStringLiteral("/Compress:max"),
        });
        if (!step) {
            return step;
        }
    }
    return no_follow::moveTo(exported, wim, no_follow::Publish::ReplaceName);
}

Step Servicer::keepChosenEditions(bool* removed_any) const {
    // Without -e the converter builds every edition it can (Enterprise, Education and more from a
    // Pro set): only the chosen ones stay, so none is serviced or shipped for nothing.
    const QString install = media(QStringLiteral("sources/install.wim"));
    const auto images = imagesOf(install);
    if (!images) {
        return std::unexpected(images.error());
    }
    const QList<int> unwanted = imagesToRemove(*images, m_job.editions);
    if (unwanted.isEmpty()) {
        return {};
    }
    // The chosen images are exported into a new install.wim and the rest are left behind (DISM's
    // /Delete-Image is not among the commands servicing runs).
    QList<WimImage> chosen;
    for (const WimImage& image : *images) {
        if (!unwanted.contains(image.index)) {
            chosen.append(image);
        }
    }
    *removed_any = true;
    return exportImages(install, chosen);
}

Step Servicer::checkHostDism() {
    const auto images = imagesOf(media(QStringLiteral("sources/install.wim")));
    if (!images || images->isEmpty()) {
        return std::unexpected(images ? QStringLiteral("The ISO's install image is empty.")
                                      : images.error());
    }
    // "10.0.26100" -> 26100: the build the image is before its updates.
    const int image_build = images->first().version.section(QLatin1Char('.'), 2, 2).toInt();
    if (hostDismCanService(m_job.tools.dism_build, image_build)) {
        return {};
    }
    // This PC's DISM is older than the image (a Windows 10 host and a 24H2 image): use the DISM of
    // the build itself, from its Windows Setup image, as Microsoft's newer-DISM guidance describes.
    if (auto borrowed = borrowSetupDism(); !borrowed) {
        return std::unexpected(
            hostDismCanService(m_job.tools.dism_build, image_build).error() +
            QStringLiteral(" Using the DISM of the build itself did not work either: %1")
                .arg(borrowed.error()));
    }
    return hostDismCanService(executableBuild(m_dism), image_build);
}

Step Servicer::borrowSetupDism() {
    // boot.wim image 2 is Windows Setup's WinPE, the same build as the image: its dism.exe, the
    // Dism folder beside it, and the System32 libraries DISM loads are copied into this run's
    // folder, the image is let go, and every later DISM step runs from the copy.
    const QString pe = QDir(m_job.work_folder).filePath(QStringLiteral("pe"));
    const QString copy = QDir(m_job.work_folder).filePath(QStringLiteral("dism"));
    if (!QDir().mkpath(pe) || !QDir().mkpath(copy)) {
        return std::unexpected(QStringLiteral("Could not create the DISM folders"));
    }
    auto step = dismMount({
        QStringLiteral("/Mount-Image"),
        QStringLiteral("/ImageFile:%1")
            .arg(QDir::toNativeSeparators(media(QStringLiteral("sources/boot.wim")))),
        QStringLiteral("/Index:%1").arg(kSetupBootIndex),
        QStringLiteral("/MountDir:%1").arg(QDir::toNativeSeparators(pe)),
        QStringLiteral("/ReadOnly"),
    });
    if (step) {
        step = copySetupDism(QDir(pe).filePath(QStringLiteral("Windows/System32")), copy);
    }
    // Discarded even when the mount reported a failure: DISM may have mounted it all the same.
    if (auto unmounted = dism({
            QStringLiteral("/Unmount-Image"),
            QStringLiteral("/MountDir:%1").arg(QDir::toNativeSeparators(pe)),
            QStringLiteral("/Discard"),
        });
        !unmounted) {
        sak::logWarning(
            "Windows image servicing: discarding the setup image's mount at {} "
            "failed: {}",
            QDir::toNativeSeparators(pe).toStdString(),
            unmounted.error().toStdString());
    }
    if (step) {
        m_dism = QDir(copy).filePath(QStringLiteral("dism.exe"));
        sak::logInfo("Windows image servicing: using the build's own DISM, build {}",
                     executableBuild(m_dism));
    }
    return step;
}

Step Servicer::applyUpdates(const UpdatePackages& packages) {
    constexpr int kWinRePercent = 5;
    constexpr int kBootPercent = 70;
    constexpr int kExportPercent = 80;
    return inOrder({
        [&] { return checkHostDism(); },
        [&] {
            return say(QStringLiteral("Updating the recovery image (WinRE)..."), kWinRePercent);
        },
        [&] { return serviceWinRe(packages); },
        [&] { return serviceInstallImages(packages); },
        [&] { return say(QStringLiteral("Updating Windows Setup (boot.wim)..."), kBootPercent); },
        [&] { return serviceBootImage(packages, 1); },
        [&] { return serviceBootImage(packages, kSetupBootIndex); },
        [&] { return expandSetupUpdate(packages); },
        [&] { return say(QStringLiteral("Compacting the images..."), kExportPercent); },
        [&] { return exportAll(media(QStringLiteral("sources/install.wim"))); },
        [&] { return exportAll(media(QStringLiteral("sources/boot.wim"))); },
    });
}

Step Servicer::master() const {
    constexpr int kMasterPercent = 90;
    constexpr qsizetype kMaxLabelChars = 32;
    // The volume label is kept from the converter's ISO ("CCSA_X64FRE_EN-US_DV9" and the like).
    QString label = IsoAnalyzer::analyze(m_job.base_iso).volume_label.trimmed();
    if (label.isEmpty()) {
        label = QStringLiteral("WIN_%1").arg(m_job.expected.build);
    }
    return inOrder({
        [&] { return say(QStringLiteral("Writing the updated ISO..."), kMasterPercent); },
        [&] {
            return runChecked(
                m_job.tools.cdimage,
                cdimageArguments(m_media, m_job.serviced_iso, label.left(kMaxLabelChars)),
                kToolTimeoutMs,
                m_callbacks);
        },
    });
}

Step Servicer::recoverStaleMounts(QStringList* recovered) const {
    // A mount an earlier S.A.K. run left (a crash, a power cut) is discarded before this run
    // mounts anything. Only mounts below the program's own data\temp; other programs' are left.
    const auto listing = dismQuery({QStringLiteral("/Get-MountedWimInfo")});
    if (!listing || listing->exit_code != 0) {
        return std::unexpected(QStringLiteral("Could not list the mounted images: %1")
                                   .arg(listing ? tailOf(*listing) : listing.error()));
    }
    const ServicingCallbacks uncancellable{
        .progress = m_callbacks.progress,
        .cancelled = {},
        .helper_wait_ms = m_callbacks.helper_wait_ms,
        .before_mount = nullptr,
        .after_mount = nullptr,
        .next_mount_folder = nullptr,
    };
    for (const QString& folder : parseMountedImageFolders(listing->std_out)) {
        const auto line = staleMountDiscardArguments(folder, m_job.temp_root, m_job.work_folder);
        if (!line) {
            continue;
        }
        if (auto done = runChecked(m_dism, *line, kQueryTimeoutMs, uncancellable); !done) {
            return std::unexpected(
                QStringLiteral("A mount an earlier S.A.K. run left at %1 could not be discarded: "
                               "%2")
                    .arg(folder, done.error()));
        }
        recovered->append(folder);
        // Only a status line: the recovery runs to its end, and the next step sees a cancel.
        std::ignore = say(QStringLiteral("Discarded a mount an earlier S.A.K. run left behind: %1")
                              .arg(QDir::toNativeSeparators(folder)),
                          0);
    }
    return {};
}

std::expected<ServicingReport, QString> Servicer::run() {
    ServicingReport report;
    const auto packages = packagesInSet();
    if (!packages) {
        return std::unexpected(packages.error());
    }
    report.updated = !packages->isEmpty();
    const bool several_editions = m_job.editions.size() > 1;
    bool trimmed = false;
    // The servicing folder first: every DISM call writes its log there (dismLogFile), and DISM
    // fails the whole command when that folder does not exist (testpc2, 2026-11-17: "Error: 3, an
    // error occurred while creating the log file" from the stale-mount check).
    const Step step = inOrder({
        [&] { return makeFolders(); },
        [&] { return recoverStaleMounts(&report.recovered_mounts); },
        [&] { return say(QStringLiteral("Unpacking the ISO..."), 0); },
        [&] { return unpack(report.updated || several_editions); },
        [&] { return several_editions ? keepChosenEditions(&trimmed) : Step{}; },
        [&] { return report.updated ? applyUpdates(*packages) : Step{}; },
        [&] {
            discardMount();
            report.remastered = report.updated || trimmed;
            return report.remastered ? master() : Step{};
        },
    });
    if (!step) {
        return std::unexpected(step.error());
    }
    const auto images = imagesOf(media(QStringLiteral("sources/install.wim")));
    if (!images) {
        return std::unexpected(images.error());
    }
    report.images = *images;
    report.packages = m_installed;
    return report;
}

}  // namespace

std::expected<ServicingReport, QString> serviceIso(const ServicingJob& job,
                                                   const ServicingCallbacks& callbacks) {
    if (job.mount_folder.isEmpty() || job.work_folder.isEmpty()) {
        return std::unexpected(QStringLiteral("Servicing needs its mount and work folders."));
    }
    Servicer servicer(job, callbacks);
    auto report = servicer.run();
    if (!report) {
        return report;
    }
    // The gate: the images must be the chosen build and editions, or nothing is placed.
    if (auto matches = buildMatches(report->images, job.expected); !matches) {
        return std::unexpected(matches.error());
    }
    if (auto editions = editionsMatch(report->images, job.editions); !editions) {
        return std::unexpected(editions.error());
    }
    return report;
}

}  // namespace sak::windows_image
