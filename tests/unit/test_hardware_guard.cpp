// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_hardware_guard.cpp
/// @brief A test binary is refused a real drive, by each route there is.
///
/// Each route below is harmless if the guard has been broken: it names a drive number no PC has,
/// or a volume that does not exist, or a command that only prints a word. So the suite can be
/// drilled on a person's PC, and a broken guard shows up as a child that was not refused.

#include "../support/test_hardware_guard.h"

#include <QCoreApplication>
#include <QFile>
#include <QProcess>
#include <QProcessEnvironment>
#include <QtTest/QtTest>

#include <algorithm>
#include <array>
#include <string_view>

#include <windows.h>

#include <crtdbg.h>
#include <shellapi.h>

namespace {

constexpr auto kRouteVariable = "SAK_HARDWARE_GUARD_ROUTE";
constexpr auto kLiveUupOptIn = "SAK_RUN_LIVE_UUP_BUILD";
constexpr int kChildTimeoutMs = 60'000;
// A route reports back through its exit code.
constexpr int kReachedIt = 0;
constexpr int kRefused = 10;
constexpr int kUnknownRoute = 2;
const QString kGuardLine = QStringLiteral("SAK TEST HARDWARE GUARD");
// Below the guard's floor for "no PC has this many drives", and in practice no PC does either.
constexpr auto kAbsentDrivePath = L"\\\\.\\PhysicalDrive31";
static_assert(std::wstring_view(kAbsentDrivePath) == L"\\\\.\\PhysicalDrive31",
              "a route let through the guard opens only the drive no PC has");
const QString kPrintsAWord = QStringLiteral("Write-Output Get-PhysicalDisk");
// A child given SAK_TEST_ALLOW_REAL_HARDWARE or the live UUP opt-in may take only a route listed
// here, each harmless when it is let through; runChild() refuses any other before it starts.
constexpr std::array<std::string_view, 4> kLetThroughRoutes{
    "win32-drive",           // a query-only open (access 0) of the drive no PC has
    "qprocess-drive-query",  // PowerShell printing one word
    "dism-image-file",       // DISM reading a WIM file that does not exist
    "dism-online",           // a read-only DISM query, which the guard refuses even opted in
};
constexpr int kNotLetThrough = -2;
constexpr DWORD kShareBoth = FILE_SHARE_READ | FILE_SHARE_WRITE;

int openWithWin32(const wchar_t* path, DWORD access = 0, DWORD share = kShareBoth) {
    HANDLE handle = CreateFileW(path, access, share, nullptr, OPEN_EXISTING, 0, nullptr);
    const DWORD error = GetLastError();
    if (handle != INVALID_HANDLE_VALUE) {
        CloseHandle(handle);
        return kReachedIt;
    }
    // Windows says "not found" for a drive that does not exist. Only the guard says this.
    return error == ERROR_ACCESS_DENIED ? kRefused : kReachedIt;
}

int openWithQt() {
    QFile drive(QString::fromWCharArray(kAbsentDrivePath));
    return drive.open(QIODevice::ReadOnly) ? kReachedIt : kRefused;
}

int startWithQProcess(const QString& script) {
    QProcess process;
    process.start(QStringLiteral("powershell.exe"),
                  {QStringLiteral("-NoProfile"),
                   QStringLiteral("-NonInteractive"),
                   QStringLiteral("-Command"),
                   script});
    (void)process.waitForFinished(kChildTimeoutMs);
    return process.error() == QProcess::FailedToStart ? kRefused : kReachedIt;
}

// A file that is not there, so a broken guard shows no prompt: Windows says "not found".
int askForElevation() {
    SHELLEXECUTEINFOW info{};
    info.cbSize = sizeof(info);
    info.lpVerb = L"runas";
    info.lpFile = L"C:\\no_such_file_for_the_hardware_guard_test.exe";
    info.nShow = SW_HIDE;
    info.fMask = SEE_MASK_FLAG_NO_UI;
    const bool started = ShellExecuteExW(&info) != 0;
    return (!started && GetLastError() == ERROR_ACCESS_DENIED) ? kRefused : kReachedIt;
}

// A hive file that is not there, under a name no PC uses: a broken guard gets "not found" or "a
// privilege is not held", never access denied.
int loadAHive() {
    const LSTATUS rc = RegLoadKeyW(HKEY_USERS,
                                   L"SAK_hardware_guard_test",
                                   L"C:\\no_such_hive_for_the_hardware_guard_test.dat");
    return rc == ERROR_ACCESS_DENIED ? kRefused : kReachedIt;
}

// DISM on an image file that is not there: let through, it prints an error and stops (without
// elevation it stops sooner). /Online with a read-only query: what the exception must never pass.
int startDism(const QStringList& args) {
    (void)sak::test::allowImageFileDismForLiveUupBuild();
    QProcess process;
    process.start(QStringLiteral("dism.exe"), args);
    (void)process.waitForFinished(kChildTimeoutMs);
    return process.error() == QProcess::FailedToStart ? kRefused : kReachedIt;
}

int openThisFile() {
    QFile self(QCoreApplication::applicationFilePath());
    return self.open(QIODevice::ReadOnly) ? kReachedIt : kRefused;
}

int runDismRoute(const QByteArray& route) {
    if (route == "dism-image-file") {
        return startDism({QStringLiteral("/English"),
                          QStringLiteral("/Get-WimInfo"),
                          QStringLiteral("/WimFile:C:\\no_such_folder_for_the_guard_test\\x.wim")});
    }
    if (route == "dism-online") {
        return startDism({QStringLiteral("/English"),
                          QStringLiteral("/Online"),
                          QStringLiteral("/Get-Features")});
    }
    return kUnknownRoute;
}

// What the guard must let through: this program's own file and an ordinary process.
int runOrdinaryRoute(const QByteArray& route) {
    if (route == "ordinary-file") {
        return openThisFile();
    }
    if (route == "ordinary-process") {
        return startWithQProcess(QStringLiteral("Write-Output hello"));
    }
    return kUnknownRoute;
}

// The routes a child process takes.
int runRoute(const QByteArray& route) {
    if (route == "win32-drive") {
        return openWithWin32(kAbsentDrivePath);
    }
    if (route == "win32-drive-for-write") {
        return openWithWin32(kAbsentDrivePath, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ);
    }
    if (route == "win32-volume") {
        return openWithWin32(L"\\\\?\\Volume{00000000-0000-0000-0000-000000000000}\\");
    }
    if (route == "qt-drive") {
        return openWithQt();
    }
    if (route == "qprocess-drive-query") {
        return startWithQProcess(kPrintsAWord);
    }
    if (route == "elevation") {
        return askForElevation();
    }
    if (route == "hive-load") {
        return loadAHive();
    }
    if (route.startsWith("dism-")) {
        return runDismRoute(route);
    }
    if (route.startsWith("ordinary-")) {
        return runOrdinaryRoute(route);
    }
    return kUnknownRoute;
}

struct ChildResult {
    int exit_code{-1};
    QString std_err;
};

bool isLetThrough(const QByteArray& route) {
    const std::string_view name(route.constData(), static_cast<size_t>(route.size()));
    return std::ranges::find(kLetThroughRoutes, name) != kLetThroughRoutes.end();
}

// Owner rule: no test on a test PC reaches a real drive. The variable lives only in this child's
// own copy of the environment, and only for a route on kLetThroughRoutes.
ChildResult runChild(const QByteArray& route,
                     bool allow_real_hardware,
                     bool live_uup_opt_in = false) {
    if ((allow_real_hardware || live_uup_opt_in) && !isLetThrough(route)) {
        return {kNotLetThrough,
                QStringLiteral("route %1 is not on kLetThroughRoutes, so it was not started")
                    .arg(QString::fromLatin1(route))};
    }
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QString::fromLatin1(kRouteVariable), QString::fromLatin1(route));
    environment.remove(QStringLiteral("SAK_TEST_ALLOW_REAL_HARDWARE"));
    environment.remove(QString::fromLatin1(kLiveUupOptIn));
    if (allow_real_hardware) {
        environment.insert(QStringLiteral("SAK_TEST_ALLOW_REAL_HARDWARE"), QStringLiteral("1"));
    }
    if (live_uup_opt_in) {
        environment.insert(QString::fromLatin1(kLiveUupOptIn), QStringLiteral("1"));
    }
    QProcess child;
    child.setProcessEnvironment(environment);
    child.start(QCoreApplication::applicationFilePath());
    if (!child.waitForFinished(kChildTimeoutMs)) {
        child.kill();
        child.waitForFinished();
        return {};
    }
    return {child.exitCode(), QString::fromUtf8(child.readAllStandardError())};
}

}  // namespace

class HardwareGuardTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void stopsEveryRoute_data();
    void stopsEveryRoute();
    void sayWhatEachOpenAskedFor_data();
    void sayWhatEachOpenAskedFor();
    void leavesOrdinaryWorkAlone_data();
    void leavesOrdinaryWorkAlone();
    void standsDownOnlyWhenTheMachineSaysSo();
    void nothingWaitsOnABox();
    void devicePaths_data();
    void devicePaths();
    void systemVolumeWrites_data();
    void systemVolumeWrites();
    void commands_data();
    void commands();
    void theDismExceptionIsOffWithoutTheLiveUupOptIn();
    void theDismExceptionCoversImageFilesOnly();
    void imageFileDismCommands_data();
    void imageFileDismCommands();
};

void HardwareGuardTests::stopsEveryRoute_data() {
    QTest::addColumn<QByteArray>("route");
    QTest::newRow("CreateFileW on a physical drive") << QByteArray("win32-drive");
    QTest::newRow("CreateFileW on a drive, for write") << QByteArray("win32-drive-for-write");
    QTest::newRow("CreateFileW on a volume") << QByteArray("win32-volume");
    QTest::newRow("QFile on a physical drive") << QByteArray("qt-drive");
    QTest::newRow("QProcess running a drive query") << QByteArray("qprocess-drive-query");
    QTest::newRow("ShellExecuteEx asking for elevation") << QByteArray("elevation");
    QTest::newRow("RegLoadKeyW loading a hive") << QByteArray("hive-load");
}

void HardwareGuardTests::stopsEveryRoute() {
    QFETCH(QByteArray, route);
    const ChildResult child = runChild(route, false);
    QCOMPARE(child.exit_code, kRefused);
    QVERIFY2(child.std_err.contains(kGuardLine), qPrintable(child.std_err));
}

// A run's logs have to answer whether anything asked to write, not just what it tried to reach.
void HardwareGuardTests::sayWhatEachOpenAskedFor_data() {
    QTest::addColumn<QByteArray>("route");
    QTest::addColumn<QString>("asked");
    QTest::newRow("a query") << QByteArray("win32-drive")
                             << QStringLiteral("access=0x00000000 share=0x00000003");
    QTest::newRow("a write") << QByteArray("win32-drive-for-write")
                             << QStringLiteral("access=0xC0000000 share=0x00000001");
    QTest::newRow("a read through Qt")
        << QByteArray("qt-drive") << QStringLiteral("access=0x80000000 share=0x00000003");
}

void HardwareGuardTests::sayWhatEachOpenAskedFor() {
    QFETCH(QByteArray, route);
    QFETCH(QString, asked);
    const ChildResult child = runChild(route, false);
    QCOMPARE(child.exit_code, kRefused);
    const QString line = child.std_err.trimmed();
    QVERIFY2(line.contains(QString::fromWCharArray(kAbsentDrivePath), Qt::CaseInsensitive),
             qPrintable(line));
    QVERIFY2(line.endsWith(asked), qPrintable(line));
}

void HardwareGuardTests::leavesOrdinaryWorkAlone_data() {
    QTest::addColumn<QByteArray>("route");
    QTest::newRow("a file") << QByteArray("ordinary-file");
    QTest::newRow("a process") << QByteArray("ordinary-process");
}

void HardwareGuardTests::leavesOrdinaryWorkAlone() {
    QFETCH(QByteArray, route);
    const ChildResult child = runChild(route, false);
    QCOMPARE(child.exit_code, kReachedIt);
    QVERIFY2(child.std_err.isEmpty(), qPrintable(child.std_err));
}

// CI sets the variable, so the suite there keeps running what it always ran. The route is one that
// reaches nothing even when it is let through.
void HardwareGuardTests::standsDownOnlyWhenTheMachineSaysSo() {
    for (const QByteArray& route :
         {QByteArray("win32-drive"), QByteArray("qprocess-drive-query")}) {
        const ChildResult child = runChild(route, true);
        QCOMPARE(child.exit_code, kReachedIt);
        QVERIFY2(!child.std_err.contains(kGuardLine), qPrintable(child.std_err));
    }
}

// A box waits for someone to close it, and the test waits with it. ctest's non-interactive mode
// sets the first two flags itself, and never SEM_NOOPENFILEERRORBOX, so that one proves the guard
// ran.
void HardwareGuardTests::nothingWaitsOnABox() {
    const UINT mode = GetErrorMode();
    QVERIFY((mode & SEM_FAILCRITICALERRORS) != 0);
    QVERIFY((mode & SEM_NOGPFAULTERRORBOX) != 0);
    QVERIFY((mode & SEM_NOOPENFILEERRORBOX) != 0);
#ifdef _DEBUG
    QCOMPARE(_CrtSetReportMode(_CRT_ASSERT, _CRTDBG_REPORT_MODE), _CRTDBG_MODE_FILE);
#endif
}

void HardwareGuardTests::devicePaths_data() {
    QTest::addColumn<QString>("path");
    QTest::addColumn<bool>("blocked");
    QTest::newRow("first drive") << QStringLiteral("\\\\.\\PhysicalDrive0") << true;
    QTest::newRow("other prefix") << QStringLiteral("\\\\?\\PHYSICALDRIVE1") << true;
    QTest::newRow("forward slashes") << QStringLiteral("//./PhysicalDrive2") << true;
    QTest::newRow("no number") << QStringLiteral("\\\\.\\PhysicalDrive") << true;
    QTest::newRow("highest real") << QStringLiteral("\\\\.\\PhysicalDrive31") << true;
    QTest::newRow("no PC has it") << QStringLiteral("\\\\.\\PhysicalDrive32") << false;
    QTest::newRow("the flash suites' absent drive")
        << QStringLiteral("\\\\.\\PhysicalDrive1023") << false;
    QTest::newRow("a USB drive's letter") << QStringLiteral("\\\\.\\Q:") << true;
    QTest::newRow("a letter, other prefix") << QStringLiteral("\\\\?\\Q:") << true;
    // With the separator it is the drive's root directory, not the volume: a SUBST drive's held
    // root was refused while it was read as the volume.
    QTest::newRow("a letter's root directory") << QStringLiteral("\\\\.\\Q:\\") << false;
    QTest::newRow("its root, other prefix") << QStringLiteral("\\\\?\\Q:\\") << false;
    QTest::newRow("a file on it") << QStringLiteral("\\\\?\\Q:\\folder\\file.txt") << false;
    QTest::newRow("a volume") << QStringLiteral("\\\\?\\Volume{1234}\\") << true;
    QTest::newRow("a partition") << QStringLiteral("\\\\.\\Harddisk1\\Partition1") << true;
    QTest::newRow("a volume number") << QStringLiteral("\\\\.\\HarddiskVolume3") << true;
    QTest::newRow("globalroot") << QStringLiteral("\\\\?\\GLOBALROOT\\Device\\X") << true;
    QTest::newRow("a SCSI port") << QStringLiteral("\\\\.\\Scsi0:") << true;
    QTest::newRow("an optical drive") << QStringLiteral("\\\\.\\CdRom0") << true;
    // test_mbox_parser failed now and then: Qt's random temporary name held a device's name.
    QTest::newRow("a temporary file named like a device")
        << QStringLiteral("\\\\?\\C:\\Temp\\test_mbox_parser.KQSCsi") << false;
    QTest::newRow("a file with a device word in its folder")
        << QStringLiteral("\\\\?\\C:\\Images\\cdrom\\harddisk.img") << false;
    QTest::newRow("a pipe") << QStringLiteral("\\\\.\\pipe\\sak") << false;
    QTest::newRow("a plain file") << QStringLiteral("C:\\Temp\\disk.img") << false;
    QTest::newRow("a UNC share") << QStringLiteral("\\\\server\\share\\file") << false;
}

void HardwareGuardTests::devicePaths() {
    QFETCH(QString, path);
    QFETCH(bool, blocked);
    QCOMPARE(!sak::test::blockedDevicePath(path.toStdWString()).empty(), blocked);
}

// Decided here and never opened: a broken guard would otherwise reach this PC's own volume.
void HardwareGuardTests::systemVolumeWrites_data() {
    QTest::addColumn<QString>("path");
    QTest::addColumn<qulonglong>("access");
    QTest::addColumn<bool>("blocked");
    const QString drive = qEnvironmentVariable("SystemDrive");
    const QString volume = QStringLiteral("\\\\.\\") + drive;
    QTest::newRow("for write") << volume << qulonglong(GENERIC_WRITE) << true;
    QTest::newRow("for both") << volume << qulonglong(GENERIC_READ | GENERIC_WRITE) << true;
    QTest::newRow("its root directory")
        << volume + QLatin1Char('\\') << qulonglong(GENERIC_WRITE) << false;
    QTest::newRow("write data only") << volume << qulonglong(FILE_WRITE_DATA) << true;
    QTest::newRow("delete") << volume << qulonglong(DELETE) << true;
    QTest::newRow("all access") << volume << qulonglong(GENERIC_ALL) << true;
    QTest::newRow("read") << volume << qulonglong(GENERIC_READ) << false;
    QTest::newRow("a query") << volume << qulonglong(0) << false;
    QTest::newRow("a file on it") << volume + QStringLiteral("\\folder\\file.txt")
                                  << qulonglong(GENERIC_WRITE) << false;
    QTest::newRow("not a device path") << drive << qulonglong(GENERIC_WRITE) << false;
}

void HardwareGuardTests::systemVolumeWrites() {
    QFETCH(QString, path);
    QFETCH(qulonglong, access);
    QFETCH(bool, blocked);
    QCOMPARE(sak::test::writesToSystemVolume(path.toStdWString(),
                                             static_cast<unsigned long>(access)),
             blocked);
}

void HardwareGuardTests::commands_data() {
    QTest::addColumn<QString>("command");
    QTest::addColumn<bool>("blocked");
    const auto powershell = [](const char* script) {
        return QStringLiteral("powershell.exe -NoProfile -Command \"%1\"")
            .arg(QString::fromLatin1(script));
    };
    QTest::newRow("reliability") << powershell("$_|Get-StorageReliabilityCounter") << true;
    QTest::newRow("disks") << powershell("Get-PhysicalDisk") << true;
    QTest::newRow("disk") << powershell("get-disk -Number 1") << true;
    QTest::newRow("volumes") << powershell("Get-Volume") << true;
    QTest::newRow("WMI disks") << powershell("Get-CimInstance Win32_DiskDrive") << true;
    QTest::newRow("Repair-Volume") << powershell("Repair-Volume -DriveLetter C -Scan") << true;
    QTest::newRow("SMART") << QStringLiteral("C:\\Tools\\smartctl.exe -a /dev/sda") << true;
    QTest::newRow("sfc") << QStringLiteral("C:\\Windows\\System32\\sfc.exe /scannow") << true;
    QTest::newRow("dism") << QStringLiteral("dism /online /cleanup-image") << true;
    QTest::newRow("chkdsk") << QStringLiteral("chkdsk C:") << true;
    QTest::newRow("the application") << QStringLiteral("D:\\b\\sak_utility.exe --flag") << true;
    QTest::newRow("flush DNS") << QStringLiteral("ipconfig.exe /flushdns") << true;
    QTest::newRow("a firewall rule")
        << QStringLiteral("netsh.exe advfirewall firewall add rule name=x dir=in") << true;
    QTest::newRow("removing one") << QStringLiteral(
                                         "netsh.exe advfirewall firewall delete rule name=x")
                                  << true;
    QTest::newRow("reading the rules")
        << QStringLiteral("netsh.exe advfirewall firewall show rule name=all dir=in") << false;
    QTest::newRow("a script read from standard input")
        << powershell("[Console]::OpenStandardInput()") << true;
    QTest::newRow("an echo") << powershell("Write-Output hello") << false;
    QTest::newRow("a word inside a name") << QStringLiteral("tool.exe sfcdata dismiss") << false;
    QTest::newRow("CPU heat") << powershell("Get-CimInstance MSAcpi_ThermalZone") << false;
    QTest::newRow("the test itself") << QStringLiteral("test_thermal_monitor.exe") << false;
}

void HardwareGuardTests::commands() {
    QFETCH(QString, command);
    QFETCH(bool, blocked);
    QCOMPARE(!sak::test::blockedCommand(command.toStdWString()).empty(), blocked);
}

// The live UUP test's exception: without SAK_RUN_LIVE_UUP_BUILD=1 the whole guard is on, so a
// plain run of that binary, ctest's included, is refused DISM like every other test.
void HardwareGuardTests::theDismExceptionIsOffWithoutTheLiveUupOptIn() {
    qunsetenv(kLiveUupOptIn);
    QVERIFY(!sak::test::allowImageFileDismForLiveUupBuild());
    QVERIFY(!sak::test::imageFileDismAllowed());
    const ChildResult refused = runChild("dism-image-file", false);
    QCOMPARE(refused.exit_code, kRefused);
    QVERIFY2(refused.std_err.contains(kGuardLine), qPrintable(refused.std_err));
    const ChildResult opted_in = runChild("dism-image-file", false, true);
    QCOMPARE(opted_in.exit_code, kReachedIt);
    QVERIFY2(!opted_in.std_err.contains(kGuardLine), qPrintable(opted_in.std_err));
}

// Opted in, DISM on the running Windows is still refused.
void HardwareGuardTests::theDismExceptionCoversImageFilesOnly() {
    const ChildResult child = runChild("dism-online", false, true);
    QCOMPARE(child.exit_code, kRefused);
    QVERIFY2(child.std_err.contains(kGuardLine), qPrintable(child.std_err));
}

void HardwareGuardTests::imageFileDismCommands_data() {
    QTest::addColumn<QString>("command");
    QTest::addColumn<bool>("image_files");
    const QString dism = QStringLiteral("\"W:\\l11\\data\\temp\\run-1\\dism\\dism.exe\" /English ");
    QTest::newRow("mount") << dism + QStringLiteral(
                                         "/Mount-Image /ImageFile:W:\\r\\a.wim /Index:1 "
                                         "/MountDir:W:\\r\\mount /ReadOnly")
                           << true;
    QTest::newRow("add a package")
        << dism + QStringLiteral(
                      "/Image:W:\\r\\mount /Add-Package /PackagePath:W:\\u\\kb.msu "
                      "/ScratchDir:W:\\r\\scratch")
        << true;
    QTest::newRow("read a WIM") << dism + QStringLiteral("/Get-WimInfo /WimFile:W:\\r\\a.wim")
                                << true;
    QTest::newRow("the proof's packages")
        << dism + QStringLiteral("/Image:W:\\r\\mount /Get-Packages") << true;
    QTest::newRow("online") << dism + QStringLiteral("/Online /Cleanup-Image /RestoreHealth")
                            << false;
    QTest::newRow("apply") << dism + QStringLiteral(
                                         "/Apply-Image /ImageFile:W:\\r\\a.wim /Index:1 "
                                         "/ApplyDir:D:\\")
                           << false;
    QTest::newRow("a drive") << dism + QStringLiteral("/Get-WimInfo /WimFile:\\\\.\\PhysicalDrive1")
                             << false;
    QTest::newRow("a volume") << dism +
                                     QStringLiteral("/Get-WimInfo /WimFile:\\\\?\\Volume{1}\\a.wim")
                              << false;
    QTest::newRow("no command") << dism + QStringLiteral("/Get-Help") << false;
    QTest::newRow("sfc riding along")
        << dism + QStringLiteral("/Get-WimInfo /WimFile:W:\\r\\a.wim & sfc /scannow") << false;
    QTest::newRow("not DISM") << QStringLiteral("tool.exe /Get-WimInfo") << false;
}

void HardwareGuardTests::imageFileDismCommands() {
    QFETCH(QString, command);
    QFETCH(bool, image_files);
    QCOMPARE(sak::test::isImageFileDism(command.toStdWString()), image_files);
}

int main(int argc, char** argv) {
    const QByteArray route = qgetenv(kRouteVariable);
    if (!route.isEmpty()) {
        const QCoreApplication app(argc, argv);
        return runRoute(route);
    }
    const QCoreApplication app(argc, argv);
    HardwareGuardTests tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "test_hardware_guard.moc"
