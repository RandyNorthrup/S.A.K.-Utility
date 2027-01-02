// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_app_paths_run_folder.cpp
/// @brief The folders S.A.K. keeps below its data folder for one run: the run folder under
///        data\temp and the web host's empty working folder in it, webwd (W-D7).
///
/// - Who may write, exactly: every ACE of each folder's DACL is read. The DACL is protected and
///   holds one full-access allow entry for each allowed account (SYSTEM and Administrators, plus
///   the person running it when not elevated) and NO other entry at all: no deny entry, no read
///   entry for anyone else. SYSTEM and Administrators stay in the standard user's DACL.
/// - Exit: with the working directory inside the run folder (where the web host could leave it),
///   removeSessionTempDirectory still removes the folder, nothing of it is left, and the working
///   directory is the Windows system folder again.
/// - webwd is made new and empty in this run's folder, goes with it and comes back new. A name
///   already taken there, or a link, is refused. A data\webwd another account left does not matter.
/// - childWorkingDirectory is the working directory captured once at start, whatever follows.

#include "sak/app_paths.h"
#include "sak/elevation_manager.h"
#include "sak/web_host_policy.h"

#include "../support/junction_fixture.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStringList>
#include <QtTest/QtTest>

#include <array>
#include <expected>
#include <string>
#include <vector>

#include <windows.h>

#include <aclapi.h>
#include <sddl.h>

namespace {

/// Every right that writes, deletes, or changes attributes, owner or permissions.
constexpr ACCESS_MASK kWriteCapable = FILE_WRITE_DATA | FILE_APPEND_DATA | FILE_WRITE_EA |
                                      FILE_DELETE_CHILD | FILE_WRITE_ATTRIBUTES | DELETE |
                                      WRITE_DAC | WRITE_OWNER | GENERIC_WRITE | GENERIC_ALL;

QString sidText(PSID sid) {
    LPWSTR text = nullptr;
    if (ConvertSidToStringSidW(sid, &text) == 0) {
        return {};
    }
    const QString result = QString::fromWCharArray(text);
    LocalFree(text);
    return result;
}

QString currentUserSid() {
    HANDLE token = nullptr;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token) == 0) {
        return {};
    }
    DWORD size = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    std::vector<unsigned char> buffer(size);
    QString sid;
    if (size != 0 && GetTokenInformation(token, TokenUser, buffer.data(), size, &size) != 0) {
        sid = sidText(reinterpret_cast<const TOKEN_USER*>(buffer.data())->User.Sid);
    }
    CloseHandle(token);
    return sid;
}

struct AceEntry {
    BYTE type{0};
    QString sid;
    ACCESS_MASK mask{0};
};

struct FolderDacl {
    bool readable{false};
    bool is_protected{false};
    std::vector<AceEntry> entries;
};

/// Every ACE of @p path's DACL, as written.
FolderDacl readDacl(const QString& path) {
    FolderDacl result;
    PACL dacl = nullptr;
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    const std::wstring native = QDir::toNativeSeparators(path).toStdWString();
    if (GetNamedSecurityInfoW(native.c_str(),
                              SE_FILE_OBJECT,
                              DACL_SECURITY_INFORMATION,
                              nullptr,
                              nullptr,
                              &dacl,
                              nullptr,
                              &descriptor) != ERROR_SUCCESS) {
        return result;
    }
    SECURITY_DESCRIPTOR_CONTROL control = 0;
    DWORD revision = 0;
    if (GetSecurityDescriptorControl(descriptor, &control, &revision) != 0 && dacl != nullptr) {
        result.readable = true;
        result.is_protected = (control & SE_DACL_PROTECTED) != 0;
        for (DWORD index = 0; index < dacl->AceCount; ++index) {
            void* ace = nullptr;
            if (GetAce(dacl, index, &ace) == 0) {
                result.readable = false;
                break;
            }
            const auto* header = static_cast<const ACE_HEADER*>(ace);
            AceEntry entry{.type = header->AceType, .sid = {}, .mask = 0};
            if (header->AceType == ACCESS_ALLOWED_ACE_TYPE ||
                header->AceType == ACCESS_DENIED_ACE_TYPE) {
                auto* allowed = static_cast<ACCESS_ALLOWED_ACE*>(ace);
                entry.sid = sidText(reinterpret_cast<PSID>(&allowed->SidStart));
                entry.mask = allowed->Mask;
            }
            result.entries.push_back(entry);
        }
    }
    LocalFree(descriptor);
    return result;
}

/// SYSTEM and Administrators, and the person running it when not elevated.
QStringList allowedWriters() {
    QStringList writers{QStringLiteral("S-1-5-18"), QStringLiteral("S-1-5-32-544")};
    if (!sak::ElevationManager::isElevated()) {
        writers.append(currentUserSid());
    }
    return writers;
}

/// The failure, if any, of one allow ACE: anything but full access for an allowed writer, and
/// any entry at all for another account, even one that only reads.
QString aceProblem(const AceEntry& entry, const QStringList& writers) {
    if (!writers.contains(entry.sid)) {
        const bool writes = (entry.mask & kWriteCapable) != 0;
        return QStringLiteral("%1 has an entry (mask 0x%2%3)")
            .arg(entry.sid)
            .arg(entry.mask, 0, 16)
            .arg(writes ? QStringLiteral(", may write") : QString());
    }
    if (entry.mask != FILE_ALL_ACCESS) {
        return QStringLiteral("%1 has mask 0x%2, not full access")
            .arg(entry.sid)
            .arg(entry.mask, 0, 16);
    }
    return {};
}

/// The failures in @p dacl: not protected, an ACE that is not an allow entry, an allowed writer
/// missing or listed twice, or any ACE aceProblem names. Every ACE is enumerated.
QStringList daclProblems(const FolderDacl& dacl, const QStringList& writers) {
    if (!dacl.readable) {
        return {QStringLiteral("the DACL could not be read")};
    }
    QStringList problems;
    if (!dacl.is_protected) {
        problems.append(QStringLiteral("the DACL inherits from the folder above"));
    }
    QStringList seen;
    for (const AceEntry& entry : dacl.entries) {
        if (entry.type != ACCESS_ALLOWED_ACE_TYPE) {
            problems.append(QStringLiteral("an ACE of type %1 (%2)")
                                .arg(static_cast<int>(entry.type))
                                .arg(entry.sid));
            continue;
        }
        if (seen.contains(entry.sid)) {
            problems.append(QStringLiteral("%1 has two entries").arg(entry.sid));
        }
        seen.append(entry.sid);
        if (const QString problem = aceProblem(entry, writers); !problem.isEmpty()) {
            problems.append(problem);
        }
    }
    for (const QString& expected : writers) {
        if (!seen.contains(expected)) {
            problems.append(QStringLiteral("%1 is missing").arg(expected));
        }
    }
    return problems;
}

/// The folder @p path made with the DACL @p sddl, as another account's run would have left it.
bool makeFolderWithDacl(const QString& path, const QString& sddl) {
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(
            sddl.toStdWString().c_str(), SDDL_REVISION_1, &descriptor, nullptr) == 0) {
        return false;
    }
    SECURITY_ATTRIBUTES attributes{.nLength = sizeof(SECURITY_ATTRIBUTES),
                                   .lpSecurityDescriptor = descriptor,
                                   .bInheritHandle = FALSE};
    const bool made = CreateDirectoryW(QDir::toNativeSeparators(path).toStdWString().c_str(),
                                       &attributes) != 0;
    LocalFree(descriptor);
    return made;
}

/// Take @p path, a folder this account owns but may not open, back and remove it.
bool giveToEveryoneAndRemove(const QString& path) {
    std::wstring native = QDir::toNativeSeparators(path).toStdWString();
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"D:(A;OICI;FA;;;WD)", SDDL_REVISION_1, &descriptor, nullptr) == 0) {
        return false;
    }
    const bool opened = SetFileSecurityW(native.c_str(), DACL_SECURITY_INFORMATION, descriptor) !=
                        0;
    LocalFree(descriptor);
    return opened && RemoveDirectoryW(native.c_str()) != 0;
}

constexpr auto kEverything = QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot;

/// The web host's folder, asked for exactly as webHostServices() does.
std::expected<QString, QString> engineFolder() {
    return sak::app_paths::establishRunSubfolder(QLatin1String(sak::web_host::kEngineFolderName),
                                                 sak::web_host::engineFolderReaderAces());
}

QString systemFolder() {
    std::array<wchar_t, MAX_PATH> system{};
    const UINT length = GetSystemDirectoryW(system.data(), static_cast<UINT>(system.size()));
    return QDir::cleanPath(QString::fromWCharArray(system.data(), static_cast<qsizetype>(length)));
}

}  // namespace

class AppPathsRunFolderTest : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void runFolder_onlyAllowedAccountsMayWrite();
    void runFolder_goneAfterShutdownEvenAsWorkingDirectory();
    void engineFolder_isEmptyInTheRunFolderWithItsDacl();
    void engineFolder_goesWithTheRunFolderAndComesBackNew();
    void engineFolder_oneAnotherAccountLeftIsNoObstacle();
    void engineFolder_refusesATakenNameAndALink();
    void childWorkingDirectory_isTheOneCapturedAtStart();
    void cleanupTestCase();
};

void AppPathsRunFolderTest::initTestCase() {
    QVERIFY2(sak::app_paths::initializeDataRoot().has_value(), "no data folder for the test");
}

void AppPathsRunFolderTest::runFolder_onlyAllowedAccountsMayWrite() {
    const auto run = sak::app_paths::establishSessionTempDirectory();
    QVERIFY2(run.has_value(), run.has_value() ? "" : qPrintable(run.error()));
    const QStringList problems = daclProblems(readDacl(*run), allowedWriters());
    QVERIFY2(problems.isEmpty(), qPrintable(problems.join(QStringLiteral("; "))));
}

void AppPathsRunFolderTest::runFolder_goneAfterShutdownEvenAsWorkingDirectory() {
    const auto run = sak::app_paths::establishSessionTempDirectory();
    QVERIFY2(run.has_value(), run.has_value() ? "" : qPrintable(run.error()));
    const QString folder = *run;
    QVERIFY(QDir::setCurrent(folder));
    sak::app_paths::removeSessionTempDirectory();
    QVERIFY2(!QFileInfo::exists(folder), qPrintable(folder));
    QCOMPARE(QDir::cleanPath(QDir::currentPath()).toLower(), systemFolder().toLower());
    const QString prefix = QStringLiteral("run-%1-").arg(QCoreApplication::applicationPid());
    const QStringList left =
        QDir(QFileInfo(folder).absolutePath())
            .entryList({prefix + QLatin1Char('*')},
                       QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
    QVERIFY2(left.isEmpty(), qPrintable(left.join(QLatin1Char(' '))));
}

void AppPathsRunFolderTest::engineFolder_isEmptyInTheRunFolderWithItsDacl() {
    const auto folder = engineFolder();
    QVERIFY2(folder.has_value(), folder.has_value() ? "" : qPrintable(folder.error()));
    QVERIFY(QDir(*folder).isEmpty(kEverything));
    QCOMPARE(QFileInfo(*folder).absolutePath().toLower(),
             QDir::cleanPath(sak::app_paths::sessionTempDirectory()).toLower());
    const QStringList problems = daclProblems(readDacl(*folder), allowedWriters());
    QVERIFY2(problems.isEmpty(), qPrintable(problems.join(QStringLiteral("; "))));
    QCOMPARE(engineFolder().value_or(QString()), *folder);
}

void AppPathsRunFolderTest::engineFolder_goesWithTheRunFolderAndComesBackNew() {
    const auto first = engineFolder();
    QVERIFY2(first.has_value(), first.has_value() ? "" : qPrintable(first.error()));
    const QString run = sak::app_paths::sessionTempDirectory();
    QVERIFY(QDir::setCurrent(*first));
    sak::app_paths::removeSessionTempDirectory();
    QVERIFY2(!QFileInfo::exists(*first), qPrintable(*first));
    QVERIFY2(!QFileInfo::exists(run), qPrintable(run));
    const auto second = engineFolder();
    QVERIFY2(second.has_value(), second.has_value() ? "" : qPrintable(second.error()));
    QVERIFY(*second != *first);
    QVERIFY(QFileInfo(*second).isDir());
}

// A run as administrator, by another account or on another PC leaves folders this account cannot
// open. None of them may keep the chat from starting (found on the signed 0.10.0-rc.1, 2027-01-01:
// data\webwd outlived an administrator's run, and the chat never started again for anybody else).
void AppPathsRunFolderTest::engineFolder_oneAnotherAccountLeftIsNoObstacle() {
    const QString name = QLatin1String(sak::web_host::kEngineFolderName);
    const QString foreign = QDir(sak::app_paths::dataRoot()).filePath(name);
    QVERIFY2(!QFileInfo::exists(foreign), qPrintable(foreign));
    QVERIFY(makeFolderWithDacl(foreign, QStringLiteral("D:P(A;OICI;FA;;;SY)")));
    const auto folder = engineFolder();
    const bool untouched = QFileInfo(foreign).isDir();
    QVERIFY(giveToEveryoneAndRemove(foreign));
    QVERIFY2(folder.has_value(), folder.has_value() ? "" : qPrintable(folder.error()));
    QVERIFY(untouched);
    QVERIFY(QDir::cleanPath(*folder).compare(QDir::cleanPath(foreign), Qt::CaseInsensitive) != 0);
}

void AppPathsRunFolderTest::engineFolder_refusesATakenNameAndALink() {
    const auto run = sak::app_paths::establishSessionTempDirectory();
    QVERIFY2(run.has_value(), run.has_value() ? "" : qPrintable(run.error()));
    const QDir run_folder(*run);
    const QString full = QStringLiteral("webwd-test-full");
    QVERIFY(run_folder.mkpath(full));
    QFile planted(run_folder.filePath(full + QStringLiteral("/planted.txt")));
    QVERIFY(planted.open(QIODevice::WriteOnly));
    planted.write("x");
    planted.close();
    QVERIFY(!sak::app_paths::establishRunSubfolder(full, {}).has_value());
    QVERIFY(planted.exists());

    const QString target = run_folder.filePath(QStringLiteral("webwd-test-canary"));
    QVERIFY(run_folder.mkpath(QStringLiteral("webwd-test-canary")));
    QFile canary(target + QStringLiteral("/canary.txt"));
    QVERIFY(canary.open(QIODevice::WriteOnly));
    canary.write("canary");
    canary.close();
    const QString link = QStringLiteral("webwd-test-link");
    QVERIFY(sak::test::createJunction(run_folder.filePath(link), target));
    QVERIFY(!sak::app_paths::establishRunSubfolder(link, {}).has_value());
    QVERIFY(QFileInfo(run_folder.filePath(link)).isJunction());
    QVERIFY(canary.exists());

    QVERIFY(run_folder.rmdir(link));  // the junction itself, not its target
}

void AppPathsRunFolderTest::cleanupTestCase() {
    sak::app_paths::removeSessionTempDirectory();
}

void AppPathsRunFolderTest::childWorkingDirectory_isTheOneCapturedAtStart() {
    const QString start = QDir::currentPath();
    QCOMPARE(QDir::cleanPath(QDir::fromNativeSeparators(sak::app_paths::childWorkingDirectory()))
                 .toLower(),
             systemFolder().toLower());  // nothing captured yet
    // Not the system folder, so the captured value cannot be mistaken for the default.
    const QString program_folder = QCoreApplication::applicationDirPath();
    QVERIFY(QDir::setCurrent(program_folder));
    sak::app_paths::captureChildWorkingDirectory();
    const QString captured = QDir::cleanPath(program_folder).toLower();
    QVERIFY(captured != systemFolder().toLower());
    QVERIFY(QDir::setCurrent(sak::app_paths::dataRoot()));
    sak::app_paths::captureChildWorkingDirectory();  // a later call changes nothing
    const QString child =
        QDir::cleanPath(QDir::fromNativeSeparators(sak::app_paths::childWorkingDirectory()));
    QVERIFY(QDir::setCurrent(start));
    QCOMPARE(child.toLower(), captured);
}

QTEST_GUILESS_MAIN(AppPathsRunFolderTest)
#include "test_app_paths_run_folder.moc"
