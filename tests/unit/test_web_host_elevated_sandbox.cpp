// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_web_host_elevated_sandbox.cpp
/// @brief An elevated S.A.K.'s renderer still runs in Chromium's sandbox (W-D4; label
///        web-runtime, W0): each renderer child of this elevated process has a restricted token
///        at low or untrusted integrity.
///
/// Only an elevated run proves it, so a standard-user run skips (tests/skip_site_inventory.txt);
/// W0 runs it elevated on the test PC.

#include "sak/app_paths.h"
#include "sak/elevation_manager.h"
#include "sak/web_host_loader.h"
#include "sak/web_host_view.h"
#include "sak/windows11_theme.h"

#include "../support/web_host_page_suite.h"

#include <QApplication>
#include <QSignalSpy>
#include <QtTest/QtTest>
#include <QVBoxLayout>

#include <cstdio>
#include <memory>
#include <vector>

#include <windows.h>

#include <tlhelp32.h>
#include <winternl.h>

using namespace sak;

namespace {

constexpr int kLoadTimeoutMs = 30'000;
constexpr int kChildTimeoutMs = 10'000;
/// NtQueryInformationProcess's ProcessCommandLineInformation (Windows 8.1 and later).
constexpr ULONG kProcessCommandLineInformation = 60;
constexpr auto kRendererSwitch = "--type=renderer";
constexpr auto kWebEngineProcess = "QtWebEngineProcess.exe";

struct HandleCloser {
    void operator()(HANDLE handle) const {
        if (handle != nullptr && handle != INVALID_HANDLE_VALUE) {
            CloseHandle(handle);
        }
    }
};
using UniqueHandle = std::unique_ptr<void, HandleCloser>;

bool tokenIsElevated(HANDLE token) {
    TOKEN_ELEVATION elevation{};
    DWORD size = 0;
    return GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &size) != 0 &&
           elevation.TokenIsElevated != 0;
}

bool processIsElevated() {
    HANDLE token = nullptr;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token) == 0) {
        return false;
    }
    const UniqueHandle hold(token);
    return tokenIsElevated(token);
}

std::vector<DWORD> webEngineChildren() {
    std::vector<DWORD> children;
    const UniqueHandle snapshot(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL more = Process32FirstW(snapshot.get(), &entry); more != 0;
         more = Process32NextW(snapshot.get(), &entry)) {
        if (entry.th32ParentProcessID == GetCurrentProcessId() &&
            QString::fromWCharArray(entry.szExeFile)
                    .compare(QLatin1String(kWebEngineProcess), Qt::CaseInsensitive) == 0) {
            children.push_back(entry.th32ProcessID);
        }
    }
    return children;
}

QString commandLineOf(HANDLE process) {
    using QueryFn = LONG(NTAPI*)(HANDLE, ULONG, PVOID, ULONG, PULONG);
    const auto query = reinterpret_cast<QueryFn>(
        GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationProcess"));
    if (query == nullptr) {
        return {};
    }
    ULONG needed = 0;
    query(process, kProcessCommandLineInformation, nullptr, 0, &needed);
    if (needed == 0) {
        return {};
    }
    std::vector<unsigned char> buffer(needed);
    if (query(process, kProcessCommandLineInformation, buffer.data(), needed, &needed) < 0) {
        return {};
    }
    const auto* text = reinterpret_cast<const UNICODE_STRING*>(buffer.data());
    return QString::fromWCharArray(text->Buffer, text->Length / sizeof(wchar_t));
}

/// The integrity RID of @p token, or SECURITY_MANDATORY_SYSTEM_RID when it cannot be read (so a
/// token that cannot be read never passes as sandboxed).
DWORD integrityOf(HANDLE token) {
    DWORD size = 0;
    GetTokenInformation(token, TokenIntegrityLevel, nullptr, 0, &size);
    std::vector<unsigned char> buffer(size);
    if (size == 0 ||
        GetTokenInformation(token, TokenIntegrityLevel, buffer.data(), size, &size) == 0) {
        return SECURITY_MANDATORY_SYSTEM_RID;
    }
    const auto* label = reinterpret_cast<const TOKEN_MANDATORY_LABEL*>(buffer.data());
    const UCHAR count = *GetSidSubAuthorityCount(label->Label.Sid);
    return *GetSidSubAuthority(label->Label.Sid, count - 1U);
}

struct Child {
    DWORD pid{0};
    QString command_line;
    DWORD integrity{SECURITY_MANDATORY_SYSTEM_RID};
    bool restricted{false};
};

Child inspect(DWORD pid) {
    Child child{.pid = pid, .command_line = {}};
    const UniqueHandle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    if (!process) {
        return child;
    }
    child.command_line = commandLineOf(process.get());
    HANDLE token = nullptr;
    if (OpenProcessToken(process.get(), TOKEN_QUERY, &token) != 0) {
        const UniqueHandle hold(token);
        child.integrity = integrityOf(token);
        child.restricted = IsTokenRestricted(token) != 0;
    }
    return child;
}

std::vector<Child> renderers() {
    std::vector<Child> found;
    for (const DWORD pid : webEngineChildren()) {
        Child child = inspect(pid);
        if (child.command_line.contains(QLatin1String(kRendererSwitch))) {
            found.push_back(child);
        }
    }
    return found;
}

class QuietBridge final : public WebHostBridge {
    Q_OBJECT

public:
    using WebHostBridge::WebHostBridge;

protected:
    std::expected<void, QString> validate(const QJsonObject& /*message*/) const override {
        return {};
    }
};

}  // namespace

class WebHostElevatedSandboxTest : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void elevatedRun_rendererIsSandboxed();
};

void WebHostElevatedSandboxTest::elevatedRun_rendererIsSandboxed() {
    if (!processIsElevated()) {
        QSKIP(
            "standard-user token: only an elevated run proves the elevated sandbox; W0 runs it "
            "elevated");
    }
    QWidget window;
    auto* layout = new QVBoxLayout(&window);
    auto* view = new WebHostView(WebHostProfile::Trusted, sak::webHostServices(), &window);
    layout->addWidget(view);
    window.show();
    QSignalSpy loaded(view, &WebHostView::loadFinished);
    QuietBridge bridge;
    QVERIFY(view->loadBundle({.qrc_prefix = QStringLiteral("/web/test/"),
                              .entry = QStringLiteral("index.html")},
                             &bridge)
                .has_value());
    QTRY_COMPARE_WITH_TIMEOUT(loaded.count(), 1, kLoadTimeoutMs);
    QTRY_VERIFY_WITH_TIMEOUT(!renderers().empty(), kChildTimeoutMs);
    for (const Child& child : renderers()) {
        const QString what = QStringLiteral("renderer %1 integrity 0x%2 restricted %3")
                                 .arg(child.pid)
                                 .arg(child.integrity, 0, 16)
                                 .arg(child.restricted ? QStringLiteral("yes")
                                                       : QStringLiteral("no"));
        QVERIFY2(child.integrity <= SECURITY_MANDATORY_LOW_RID, qPrintable(what));
        QVERIFY2(child.restricted, qPrintable(what));
    }
}

int main(int argc, char** argv) {
    const auto prepared =
        WebHostRuntime::prepareBeforeApplication(sak::ElevationManager::isElevated());
    if (!prepared) {
        std::fprintf(stderr, "web host not prepared: %s\n", qPrintable(prepared.error()));
        return 1;
    }
    QApplication app(argc, argv);
    // Software rendering, settled and checked (tests/support/web_host_page_suite.h, H4).
    if (const auto software = sak::test::settleSoftwareRendering(); !software) {
        std::fprintf(stderr, "not software rendering: %s\n", qPrintable(software.error()));
        return 1;
    }
    // As the application starts: its data folder, then this run's folder under data\temp (the
    // web host starts QtWebEngine in a folder there, W-D7).
    if (!app_paths::initializeDataRoot() || !app_paths::establishSessionTempDirectory()) {
        std::fprintf(stderr, "no data folder or run folder\n");
        return 1;
    }
    ui::applyWindows11Theme(app, ui::AppThemeMode::Light);
    WebHostElevatedSandboxTest test;
    const int result = QTest::qExec(&test, argc, argv);
    app_paths::removeSessionTempDirectory();
    return result;
}

#include "test_web_host_elevated_sandbox.moc"
