// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Exercises BrowserExtensionInstaller against a THROWAWAY HKCU subkey
// (Software\SAK_Test\ExtInstaller) and temp dirs -- never the user's real Chrome
// policy or profiles. Proves: the store force-install entry + native host written,
// the retired extension's entry removed, a copy Chrome already holds reused, foreign
// policy entries preserved, idempotency, uninstall removes only S.A.K.'s, and that
// the vendored shared extension's key derives the store id.

#include "sak/win32mcp/browser_bridge_security.h"
#include "sak/win32mcp/browser_extension_installer.h"

#include "../support/junction_fixture.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <windows.h>

#include <sddl.h>

using namespace sak::win32mcp;

namespace {

const QString kTestBase = QStringLiteral("Software\\SAK_Test\\ExtInstaller");

std::wstring toW(const QString& s) {
    return s.toStdWString();
}

void nukeTestTree() {
    RegDeleteTreeW(HKEY_CURRENT_USER, toW(kTestBase).c_str());
}

// Read a REG_SZ ("" name -> default) from an HKCU subkey; empty QString if absent.
QString readReg(const QString& subkey, const QString& name) {
    HKEY h = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, toW(subkey).c_str(), 0, KEY_READ, &h) != ERROR_SUCCESS) {
        return {};
    }
    QString result;
    DWORD type = 0, bytes = 0;
    const std::wstring nameHolder = toW(name);
    const wchar_t* n = name.isEmpty() ? nullptr : nameHolder.c_str();
    if (RegQueryValueExW(h, n, nullptr, &type, nullptr, &bytes) == ERROR_SUCCESS &&
        (type == REG_SZ || type == REG_EXPAND_SZ)) {
        std::vector<wchar_t> buf(bytes / sizeof(wchar_t) + 1, L'\0');
        DWORD out = bytes;
        if (RegQueryValueExW(h, n, nullptr, &type, reinterpret_cast<BYTE*>(buf.data()), &out) ==
            ERROR_SUCCESS) {
            result = QString::fromWCharArray(buf.data());
        }
    }
    RegCloseKey(h);
    return result;
}

// All (name -> data) string values under an HKCU subkey.
QMap<QString, QString> enumReg(const QString& subkey) {
    QMap<QString, QString> out;
    HKEY h = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, toW(subkey).c_str(), 0, KEY_READ, &h) != ERROR_SUCCESS) {
        return out;
    }
    for (DWORD i = 0;; ++i) {
        wchar_t nameBuf[512];
        DWORD nameLen = static_cast<DWORD>(std::size(nameBuf));
        LSTATUS s = RegEnumValueW(h, i, nameBuf, &nameLen, nullptr, nullptr, nullptr, nullptr);
        if (s == ERROR_NO_MORE_ITEMS) {
            break;
        }
        if (s != ERROR_SUCCESS && s != ERROR_MORE_DATA) {
            break;
        }
        const QString name = QString::fromWCharArray(nameBuf, static_cast<int>(nameLen));
        out.insert(name, readReg(subkey, name));
    }
    RegCloseKey(h);
    return out;
}

// A REG_DWORD from an HKCU subkey, or -1 when it is absent or of another type.
qint64 readDword(const QString& subkey, const QString& name) {
    HKEY h = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, toW(subkey).c_str(), 0, KEY_READ, &h) != ERROR_SUCCESS) {
        return -1;
    }
    DWORD type = 0;
    DWORD value = 0;
    DWORD bytes = sizeof(value);
    const LSTATUS s = RegQueryValueExW(
        h, toW(name).c_str(), nullptr, &type, reinterpret_cast<BYTE*>(&value), &bytes);
    RegCloseKey(h);
    return s == ERROR_SUCCESS && type == REG_DWORD ? qint64{value} : -1;
}

bool keyExists(const QString& subkey) {
    HKEY h = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, toW(subkey).c_str(), 0, KEY_READ, &h) != ERROR_SUCCESS) {
        return false;
    }
    RegCloseKey(h);
    return true;
}

// Give @p subkey the permissions Software\Policies has for a standard user -- read, nothing else --
// or, with @p locked false, everything back. The test owns the key, so it can always put them back.
bool lockKey(const QString& subkey, bool locked) {
    HKEY h = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, toW(subkey).c_str(), 0, WRITE_DAC, &h) != ERROR_SUCCESS) {
        return false;
    }
    PSECURITY_DESCRIPTOR sd = nullptr;
    const bool converted =
        ConvertStringSecurityDescriptorToSecurityDescriptorW(
            locked ? L"D:P(A;;KR;;;WD)" : L"D:(A;;KA;;;WD)", SDDL_REVISION_1, &sd, nullptr) !=
        FALSE;
    const bool set = converted &&
                     RegSetKeySecurity(h, DACL_SECURITY_INFORMATION, sd) == ERROR_SUCCESS;
    if (sd != nullptr) {
        LocalFree(sd);
    }
    RegCloseKey(h);
    return set;
}

void seedDword(const QString& subkey, const QString& name, DWORD value) {
    HKEY h = nullptr;
    RegCreateKeyExW(HKEY_CURRENT_USER,
                    toW(subkey).c_str(),
                    0,
                    nullptr,
                    REG_OPTION_NON_VOLATILE,
                    KEY_SET_VALUE,
                    nullptr,
                    &h,
                    nullptr);
    if (h) {
        RegSetValueExW(h,
                       toW(name).c_str(),
                       0,
                       REG_DWORD,
                       reinterpret_cast<const BYTE*>(&value),
                       sizeof(value));
        RegCloseKey(h);
    }
}

void seedReg(const QString& subkey, const QString& name, const QString& value) {
    HKEY h = nullptr;
    RegCreateKeyExW(HKEY_CURRENT_USER,
                    toW(subkey).c_str(),
                    0,
                    nullptr,
                    REG_OPTION_NON_VOLATILE,
                    KEY_SET_VALUE,
                    nullptr,
                    &h,
                    nullptr);
    if (h) {
        const std::wstring w = toW(value);
        RegSetValueExW(h,
                       toW(name).c_str(),
                       0,
                       REG_SZ,
                       reinterpret_cast<const BYTE*>(w.c_str()),
                       static_cast<DWORD>((w.size() + 1) * sizeof(wchar_t)));
        RegCloseKey(h);
    }
}

}  // namespace

class BrowserExtensionInstallerTest : public QObject {
    Q_OBJECT

    QString forcelistKey() const { return kTestBase + QStringLiteral("\\Forcelist"); }
    QString hostKey() const {
        return kTestBase + QStringLiteral("\\NativeHost\\") + QString::fromLatin1(kNativeHostName);
    }
    QString machineKey() const { return kTestBase + QStringLiteral("\\Machine"); }
    // A browser's policy root under the test key, and the extension's own policy key under it, as
    // Chrome has them under Software\Policies\Google\Chrome.
    QString chromePolicyRoot() const { return kTestBase + QStringLiteral("\\ChromePolicies"); }
    QString edgePolicyRoot() const { return kTestBase + QStringLiteral("\\EdgePolicies"); }
    static QString extensionPolicyTail() {
        return QStringLiteral("\\3rdparty\\extensions\\") +
               QString::fromLatin1(kBrowserExtensionId) + QStringLiteral("\\policy");
    }
    QString chromePolicyKey() const { return chromePolicyRoot() + extensionPolicyTail(); }
    QString edgePolicyKey() const { return edgePolicyRoot() + extensionPolicyTail(); }
    qint64 chromeHostPolicy() const {
        return readDword(chromePolicyKey(), QString::fromLatin1(kSakHostPolicyName));
    }
    qint64 edgeHostPolicy() const {
        return readDword(edgePolicyKey(), QString::fromLatin1(kSakHostPolicyName));
    }
    QString edgeHostKey() const {
        return kTestBase + QStringLiteral("\\EdgeHost\\") + QString::fromLatin1(kNativeHostName);
    }
    QString retiredEntry() const {
        return QString::fromLatin1(kRetiredBrowserExtensionId) +
               QStringLiteral(";file:///C:/old/browser_ext_update.xml");
    }

    // A config wired entirely to throwaway locations: registry keys under kTestBase, and the
    // data folder, legacy folder, Chrome profiles and manual folder inside @p dataDir.
    ExtensionInstallConfig testConfig(const QString& dataDir, const QString& hostExe) const {
        ExtensionInstallConfig c;
        c.data_dir = dataDir;
        c.legacy_dir = QDir(dataDir).filePath(QStringLiteral("legacy"));
        c.host_exe_path = hostExe;
        c.forcelist_key_path = forcelistKey();
        c.host_policy_key_path = chromePolicyKey();
        c.edge_host_policy_key_path = edgePolicyKey();
        c.native_host_key_path = hostKey();
        c.edge_native_host_key_path = edgeHostKey();
        c.sighting_path = QDir(dataDir).filePath(QStringLiteral("bridge/extension_seen.json"));
        c.unpacked_dir = QDir(dataDir).filePath(QStringLiteral("browser-extension"));
        c.chrome_user_data_dir = QDir(dataDir).filePath(QStringLiteral("chrome-user-data"));
        c.edge_user_data_dir = QDir(dataDir).filePath(QStringLiteral("edge-user-data"));
        c.machine_policy_key_path = machineKey();
        c.machine_policy_in_hkcu = true;
        return c;
    }

    static QString makeFile(const QString& path, const QByteArray& bytes) {
        QDir().mkpath(QFileInfo(path).absolutePath());
        QFile f(path);
        if (f.open(QIODevice::WriteOnly)) {
            f.write(bytes);
            f.close();
        }
        return path;
    }

    // A Chrome (or, with @p edge, Edge) profile's preferences file naming the shared extension at
    // @p location.
    static void seedProfile(const ExtensionInstallConfig& c,
                            const QString& profile,
                            const QString& file,
                            int location,
                            bool edge = false) {
        const QJsonObject entry{{QStringLiteral("location"), location}};
        const QJsonObject settings{{QString::fromLatin1(kBrowserExtensionId), entry}};
        const QJsonObject prefs{
            {QStringLiteral("extensions"), QJsonObject{{QStringLiteral("settings"), settings}}}};
        makeFile(QDir(edge ? c.edge_user_data_dir : c.chrome_user_data_dir)
                     .filePath(profile + QStringLiteral("/") + file),
                 QJsonDocument(prefs).toJson());
    }

private Q_SLOTS:
    void init() { nukeTestTree(); }
    void cleanup() { nukeTestTree(); }

    // The vendored shared extension's public key must derive the store id S.A.K. force-installs
    // and its host lets in, and its version must be the one S.A.K. asks for.
    void sharedManifestDerivesTheStoreId() {
        const QString manifestPath = QStringLiteral(SAK_REPO_ROOT) +
                                     QStringLiteral("/browser/shared-extension/manifest.json");
        QFile f(manifestPath);
        QVERIFY2(f.open(QIODevice::ReadOnly), qPrintable(manifestPath));
        const QJsonObject obj = QJsonDocument::fromJson(f.readAll()).object();
        const QString keyB64 = obj.value(QStringLiteral("key")).toString();
        QVERIFY2(!keyB64.isEmpty(), "manifest.json is missing the pinned \"key\"");
        const QByteArray der = QByteArray::fromBase64(keyB64.toLatin1());
        const QByteArray hash = QCryptographicHash::hash(der, QCryptographicHash::Sha256);
        QString id;
        for (int i = 0; i < 16; ++i) {
            id.append(QChar('a' + ((static_cast<quint8>(hash[i]) >> 4) & 0xF)));
            id.append(QChar('a' + (static_cast<quint8>(hash[i]) & 0xF)));
        }
        QCOMPARE(id, QString::fromLatin1(kBrowserExtensionId));
        QCOMPARE(obj.value(QStringLiteral("version")).toString(),
                 QString::fromLatin1(kBrowserExtensionVersion));
    }

    void installWritesTheStorePolicyAndHost() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString exe = makeFile(dir.filePath("sak_utility.exe"), "EXE");
        BrowserExtensionInstaller inst(testConfig(dir.path(), exe));
        const ExtensionInstallResult r = inst.install();
        QVERIFY2(r.ok, qPrintable(r.summary + " / " + r.detail));
        QVERIFY(r.next_step.contains(QStringLiteral("Close Chrome completely")));

        // One value: the store id with the Chrome Web Store's update URL.
        const auto values = enumReg(forcelistKey());
        QCOMPARE(values.size(), 1);
        QCOMPARE(values.first(),
                 QString::fromLatin1(kBrowserExtensionId) +
                     QStringLiteral(";https://clients2.google.com/service/update2/crx"));
        QCOMPARE(values.first(), storeForcelistData());
        QVERIFY(!QFileInfo::exists(QDir(dir.path()).filePath("browser_ext_update.xml")));

        const QString hostManifest = readReg(hostKey(), QString());
        QCOMPARE(hostManifest,
                 QDir(dir.path())
                     .filePath(QString::fromLatin1(kNativeHostName) + QStringLiteral(".json")));
        QFile hm(hostManifest);
        QVERIFY(hm.open(QIODevice::ReadOnly));
        const QJsonObject host = QJsonDocument::fromJson(hm.readAll()).object();
        QCOMPARE(host.value("name").toString(), QString::fromLatin1(kNativeHostName));
        QCOMPARE(host.value("type").toString(), QStringLiteral("stdio"));
        QCOMPARE(host.value("path").toString(), QDir::toNativeSeparators(exe));
        const auto origins = host.value("allowed_origins").toArray();
        QCOMPARE(origins.size(), 1);  // EXACTLY the store id -- no second, wildcard origin
        QCOMPARE(origins.first().toString(),
                 QStringLiteral("chrome-extension://") + QString::fromLatin1(kBrowserExtensionId) +
                     QStringLiteral("/"));
        // The extension's own policy, which lets it reach S.A.K.'s host at all: on, in Chrome's
        // policy key and Edge's.
        QCOMPARE(chromeHostPolicy(), 1);
        QCOMPARE(edgeHostPolicy(), 1);
        QCOMPARE(inst.stateString(), QStringLiteral("installed"));
    }

    // The extension S.A.K. 0.9.3 force-installed is retired: turning on removes its entry, so it
    // is not installed beside the shared one.
    void installRemovesTheRetiredExtensionsEntry() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        seedReg(forcelistKey(), "1", retiredEntry());
        BrowserExtensionInstaller inst(
            testConfig(dir.path(), makeFile(dir.filePath("sak_utility.exe"), "EXE")));
        QVERIFY(inst.install().ok);
        const auto values = enumReg(forcelistKey());
        QCOMPARE(values.size(), 1);
        QCOMPARE(values.first(), storeForcelistData());
    }

    // A profile that already holds the extension (Chrome Control MCP's, from the store): S.A.K.
    // registers its host and writes no policy, and turning off never takes that copy away.
    void installReusesACopyChromeAlreadyHas() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const ExtensionInstallConfig c =
            testConfig(dir.path(), makeFile(dir.filePath("sak_utility.exe"), "EXE"));
        seedProfile(c, QStringLiteral("Default"), QStringLiteral("Secure Preferences"), 1);
        BrowserExtensionInstaller inst(c);
        const ExtensionInstallResult r = inst.install();
        QVERIFY2(r.ok, qPrintable(r.summary));
        QCOMPARE(r.summary, QStringLiteral("Browser extension already in Chrome"));
        QVERIFY(enumReg(forcelistKey()).isEmpty());
        QVERIFY(!readReg(hostKey(), QString()).isEmpty());
        // No force-install entry, but the host policy all the same: without it the copy Chrome
        // already has never connects to S.A.K.
        QCOMPARE(chromeHostPolicy(), 1);
        QCOMPARE(edgeHostPolicy(), 1);
        QCOMPARE(inst.state(), ExtensionInstallState::Installed);

        const ExtensionInstallResult off = inst.uninstall();
        QVERIFY2(off.ok, qPrintable(off.summary));
        QVERIFY(off.next_step.contains(QStringLiteral("stays in Chrome")));
        QCOMPARE(chromeHostPolicy(), -1);
        QCOMPARE(edgeHostPolicy(), -1);
        QCOMPARE(inst.state(), ExtensionInstallState::NotInstalled);
    }

    // The manual install's half: the host, no policy. Partly set up until Chrome holds a copy
    // loaded by hand, then set up.
    void registerHostOnlyWritesNoPolicy() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        seedReg(forcelistKey(), "1", retiredEntry());
        const ExtensionInstallConfig c =
            testConfig(dir.path(), makeFile(dir.filePath("sak_utility.exe"), "EXE"));
        BrowserExtensionInstaller inst(c);
        const ExtensionInstallResult r = inst.registerHostOnly();
        QVERIFY2(r.ok, qPrintable(r.summary));
        QVERIFY(r.next_step.contains(QStringLiteral("Load unpacked")));
        QVERIFY(enumReg(forcelistKey()).isEmpty());  // the retired entry went, none was added
        QVERIFY(!readReg(hostKey(), QString()).isEmpty());
        QCOMPARE(chromeHostPolicy(), 1);  // a copy loaded by hand needs it as much as any
        QCOMPARE(edgeHostPolicy(), 1);
        QCOMPARE(inst.state(), ExtensionInstallState::Partial);
        seedProfile(c, QStringLiteral("Profile 1"), QStringLiteral("Preferences"), 4);
        QCOMPARE(inst.state(), ExtensionInstallState::Installed);
    }

    // The manual install works in Edge too: the host is registered under Edge's key as well, an
    // Edge copy loaded by hand counts as set up, and it is never mistaken for a second copy beside
    // Chrome's store copy. Turning off removes Edge's registration with Chrome's.
    void edgeGetsTheHostAndItsCopyCounts() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const ExtensionInstallConfig c =
            testConfig(dir.path(), makeFile(dir.filePath("sak_utility.exe"), "EXE"));
        BrowserExtensionInstaller inst(c);
        QVERIFY(inst.registerHostOnly().ok);
        QCOMPARE(readReg(edgeHostKey(), QString()), readReg(hostKey(), QString()));
        QVERIFY(!readReg(edgeHostKey(), QString()).isEmpty());
        QCOMPARE(inst.state(), ExtensionInstallState::Partial);
        seedProfile(c, QStringLiteral("Default"), QStringLiteral("Preferences"), 4, true);
        const ExtensionCopies edge_only = inst.installedCopies();
        QVERIFY(edge_only.in_edge && !edge_only.by_hand && !edge_only.from_store);
        QCOMPARE(inst.state(), ExtensionInstallState::Installed);
        seedProfile(c, QStringLiteral("Default"), QStringLiteral("Secure Preferences"), 1);
        const ExtensionCopies with_chrome = inst.installedCopies();  // a Chrome profile added
        QVERIFY(with_chrome.from_store && !with_chrome.by_hand && with_chrome.in_edge);
        QVERIFY(inst.uninstall().ok);
        QVERIFY(readReg(edgeHostKey(), QString()).isEmpty());
        const QString edge = edgeExecutablePath();
        QVERIFY(edge.isEmpty() || QFileInfo(edge).isFile());
    }

    void copiesAreReadFromEveryProfile() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const ExtensionInstallConfig c = testConfig(dir.path(), dir.filePath("sak_utility.exe"));
        const BrowserExtensionInstaller inst(c);
        const ExtensionCopies none = inst.installedCopies();
        QVERIFY(!none.from_store && !none.by_hand && !none.unreadable);
        seedProfile(c, QStringLiteral("Default"), QStringLiteral("Preferences"), 7);
        const ExtensionCopies store = inst.installedCopies();  // read again: a profile was added
        QVERIFY(store.from_store && !store.by_hand);
        seedProfile(c, QStringLiteral("Profile 2"), QStringLiteral("Secure Preferences"), 4);
        const ExtensionCopies both = inst.installedCopies();
        QVERIFY(both.from_store && both.by_hand);
        makeFile(QDir(c.chrome_user_data_dir).filePath(QStringLiteral("Profile 3/Preferences")),
                 "not json");
        QVERIFY(inst.installedCopies().unreadable);
    }

    // Chrome takes the machine's policy over the user's: a machine force-install list, or a
    // machine blocklist of every extension or of this one, means S.A.K.'s entry cannot work.
    void organizationPolicyIsDetected() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const BrowserExtensionInstaller inst(
            testConfig(dir.path(), dir.filePath("sak_utility.exe")));
        QVERIFY(!inst.organizationControlsExtensions());
        seedReg(machineKey() + QStringLiteral("\\ExtensionInstallBlocklist"),
                "1",
                "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb");
        QVERIFY(!inst.organizationControlsExtensions());  // another extension blocked: fine
        seedReg(machineKey() + QStringLiteral("\\ExtensionInstallBlocklist"), "2", "*");
        QVERIFY(inst.organizationControlsExtensions());
        nukeTestTree();
        seedReg(machineKey() + QStringLiteral("\\ExtensionInstallForcelist"),
                "1",
                "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa;https://clients2.google.com/service/update2/crx");
        QVERIFY(inst.organizationControlsExtensions());
    }

    void unpackedFolderNeedsItsManifest() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const ExtensionInstallConfig c = testConfig(dir.path(), dir.filePath("sak_utility.exe"));
        const BrowserExtensionInstaller inst(c);
        QVERIFY(!inst.unpackedExtensionPresent());
        QVERIFY(QDir().mkpath(c.unpacked_dir));
        QVERIFY(!inst.unpackedExtensionPresent());
        makeFile(QDir(c.unpacked_dir).filePath(QStringLiteral("manifest.json")), "{}");
        QVERIFY(inst.unpackedExtensionPresent());
        const QString chrome = chromeExecutablePath();
        QVERIFY(chrome.isEmpty() || QFileInfo(chrome).isFile());
    }

    void installPreservesForeignPolicyEntries() {
        QTemporaryDir dir;
        // Non-contiguous foreign slots: "1" and "3" are taken, so the LOWEST FREE name is "2".
        // A "count + 1" allocator would overwrite the foreign policy entry at "3".
        seedReg(forcelistKey(),
                "1",
                "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa;https://clients2.google.com/x");
        seedReg(forcelistKey(),
                "3",
                "cccccccccccccccccccccccccccccccc;https://clients2.google.com/y");
        BrowserExtensionInstaller inst(
            testConfig(dir.path(), makeFile(dir.filePath("sak_utility.exe"), "EXE")));
        QVERIFY(inst.install().ok);
        const auto values = enumReg(forcelistKey());
        QCOMPARE(values.size(), 3);
        QCOMPARE(values.value("1"),
                 QStringLiteral("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa;https://clients2.google.com/x"));
        QCOMPARE(values.value(QStringLiteral("3")),
                 QStringLiteral("cccccccccccccccccccccccccccccccc;https://clients2.google.com/y"));
        QCOMPARE(values.value(QStringLiteral("2")), storeForcelistData());
    }

    void installIsIdempotent() {
        QTemporaryDir dir;
        BrowserExtensionInstaller inst(
            testConfig(dir.path(), makeFile(dir.filePath("sak_utility.exe"), "EXE")));
        QVERIFY(inst.install().ok);
        QVERIFY(inst.install().ok);  // second install must not add a duplicate slot
        QCOMPARE(enumReg(forcelistKey()).size(), 1);
    }

    void uninstallRemovesOnlyOurs() {
        QTemporaryDir dir;
        seedReg(forcelistKey(), "1", "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb;https://example/upd");
        BrowserExtensionInstaller inst(
            testConfig(dir.path(), makeFile(dir.filePath("sak_utility.exe"), "EXE")));
        QVERIFY(inst.install().ok);
        seedReg(forcelistKey(), "7", retiredEntry());  // a leftover of 0.9.3 goes too
        const QString old_manifest = makeFile(QDir(dir.path()).filePath("browser_ext_update.xml"),
                                              "OLD");

        const ExtensionInstallResult r = inst.uninstall();
        QVERIFY2(r.ok, qPrintable(r.summary + " / " + r.detail));
        QCOMPARE(r.summary, QStringLiteral("Browser extension uninstalled"));
        QVERIFY(r.next_step.contains(QStringLiteral("Chrome removes the extension")));
        QVERIFY(!QFile::exists(old_manifest));
        QVERIFY(!QFile::exists(
            QDir(dir.path())
                .filePath(QString::fromLatin1(kNativeHostName) + QStringLiteral(".json"))));
        const auto values = enumReg(forcelistKey());
        QCOMPARE(values.size(), 1);  // the foreign entry survives
        QCOMPARE(values.value("1"),
                 QStringLiteral("bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb;https://example/upd"));
        QVERIFY(readReg(hostKey(), QString()).isEmpty());
        QCOMPARE(inst.stateString(), QStringLiteral("not_installed"));
    }

    // Turning browser control off also removes the relay's record of the extension, so nothing of
    // it is left behind.
    void uninstallRemovesTheSighting() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const ExtensionInstallConfig c =
            testConfig(dir.path(), makeFile(dir.filePath("sak_utility.exe"), "EXE"));
        BrowserExtensionInstaller inst(c);
        QVERIFY(inst.install().ok);
        QVERIFY(writeExtensionSighting(
            c.sighting_path, {.extension_version = QStringLiteral("1.16.0"), .seen_at_ms = 1}));
        QVERIFY(QFileInfo::exists(c.sighting_path));
        const ExtensionInstallResult off = inst.uninstall();
        QVERIFY2(off.ok, qPrintable(off.summary));
        QVERIFY(!QFileInfo::exists(c.sighting_path));
        QCOMPARE(inst.state(), ExtensionInstallState::NotInstalled);
    }

    void uninstallReportsFailureWhenNativeHostCannotBeRemoved() {
        // B13-03: a failed registry removal must surface as ok=false, not a silent success that
        // leaves the force-install policy / native host in place.
        QTemporaryDir dir;
        BrowserExtensionInstaller inst(
            testConfig(dir.path(), makeFile(dir.filePath("sak_utility.exe"), "EXE")));
        QVERIFY(inst.install().ok);
        // A subkey under the native host key makes RegDeleteKeyExW -- which cannot delete a key
        // that still has subkeys -- fail, so the host key remains after uninstall.
        seedReg(hostKey() + QStringLiteral("\\pinned"), QString(), QStringLiteral("x"));
        const ExtensionInstallResult r = inst.uninstall();
        QVERIFY(!r.ok);
        QCOMPARE(r.summary,
                 QStringLiteral("Browser extension uninstall incomplete: the force-install "
                                "policy or native host could not be fully removed"));
    }

    // S.A.K. 0.9.3 and older wrote the update and host manifests (and the protocol-1 rendezvous
    // record) to %LOCALAPPDATA%/SAK. Install and uninstall both remove exactly those files and
    // nothing else of that folder -- on the owner's machine it also holds a signing key.
    void installAndUninstallRemoveOnlyTheLegacyFiles() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QDir legacy(dir.filePath(QStringLiteral("legacy")));
        const QStringList ours{QStringLiteral("browser_ext_update.xml"),
                               QString::fromLatin1(kNativeHostName) + QStringLiteral(".json"),
                               QStringLiteral("browser_bridge.json")};
        const auto seedLegacy = [&]() {
            QVERIFY(legacy.mkpath(QStringLiteral("keys")));
            for (const QString& name : ours) {
                makeFile(legacy.filePath(name), "OLD");
            }
            makeFile(legacy.filePath(QStringLiteral("keys/signing-key.pem")), "KEY");
            makeFile(legacy.filePath(QStringLiteral("other.txt")), "OTHER");
        };
        const auto onlyOursWent = [&]() {
            for (const QString& name : ours) {
                QVERIFY2(!QFileInfo::exists(legacy.filePath(name)), qPrintable(name));
            }
            QVERIFY(QFileInfo::exists(legacy.filePath(QStringLiteral("keys/signing-key.pem"))));
            QVERIFY(QFileInfo::exists(legacy.filePath(QStringLiteral("other.txt"))));
        };
        BrowserExtensionInstaller inst(
            testConfig(dir.path(), makeFile(dir.filePath("sak_utility.exe"), "EXE")));
        seedLegacy();
        QVERIFY(inst.install().ok);
        onlyOursWent();
        seedLegacy();
        const ExtensionInstallResult r = inst.uninstall();
        QVERIFY2(r.ok, qPrintable(r.summary + " / " + r.detail));
        onlyOursWent();
    }

    // The folder the host manifest goes in may be on a drive other accounts can write to: a
    // junction planted there is refused, nothing lands where it points, and no policy is written.
    void installRefusesADataFolderThatIsAJunction() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString exe = makeFile(dir.filePath("sak_utility.exe"), "EXE");
        const QString canary = dir.filePath(QStringLiteral("canary"));
        const QByteArray bytes("canary");
        QVERIFY(sak::test::createCanary(canary, QStringLiteral("kept.txt"), bytes));
        const QString link = dir.filePath(QStringLiteral("data"));
        QVERIFY(sak::test::createJunction(link, canary));
        BrowserExtensionInstaller inst(testConfig(link, exe));
        const ExtensionInstallResult r = inst.install();
        QVERIFY(!r.ok);
        QCOMPARE(r.summary, QStringLiteral("Could not write native host manifest"));
        QVERIFY(sak::test::canaryIntact(canary, QStringLiteral("kept.txt"), bytes));
        QVERIFY(!QFileInfo::exists(
            QDir(canary).filePath(QString::fromLatin1(kNativeHostName) + QStringLiteral(".json"))));
        QVERIFY(enumReg(forcelistKey()).isEmpty());
    }

    // Turning off removes the host policy and the keys S.A.K.'s write made, and nothing else: a
    // value an organization set for the extension, another extension's policy and the browser's
    // own policy key all stay.
    void uninstallRemovesTheHostPolicyAndOnlyIts() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        seedDword(edgePolicyKey(), QStringLiteral("organizationSetting"), 7);
        const QString other_extension = chromePolicyRoot() +
                                        QStringLiteral("\\3rdparty\\extensions\\") +
                                        QStringLiteral("cccccccccccccccccccccccccccccccc\\policy");
        seedDword(other_extension, QStringLiteral("theirs"), 1);
        BrowserExtensionInstaller inst(
            testConfig(dir.path(), makeFile(dir.filePath("sak_utility.exe"), "EXE")));
        QVERIFY(inst.install().ok);
        QCOMPARE(chromeHostPolicy(), 1);
        QCOMPARE(edgeHostPolicy(), 1);

        const ExtensionInstallResult off = inst.uninstall();
        QVERIFY2(off.ok, qPrintable(off.summary + " / " + off.detail));
        QCOMPARE(chromeHostPolicy(), -1);
        QCOMPARE(edgeHostPolicy(), -1);
        // Chrome's: the extension's keys went (they held only S.A.K.'s value); the other
        // extension's policy, and so the keys above it, stayed.
        QVERIFY(!keyExists(chromePolicyKey()));
        QVERIFY(!keyExists(chromePolicyRoot() + QStringLiteral("\\3rdparty\\extensions\\") +
                           QString::fromLatin1(kBrowserExtensionId)));
        QCOMPARE(readDword(other_extension, QStringLiteral("theirs")), 1);
        // Edge's: the organization's value keeps the key.
        QVERIFY(keyExists(edgePolicyKey()));
        QCOMPARE(readDword(edgePolicyKey(), QStringLiteral("organizationSetting")), 7);
        // A policy root S.A.K. found empty of anything else goes no further than 3rdparty.
        nukeTestTree();
        QVERIFY(inst.install().ok);
        QVERIFY(inst.uninstall().ok);
        QVERIFY(!keyExists(chromePolicyRoot() + QStringLiteral("\\3rdparty")));
        QVERIFY(keyExists(chromePolicyRoot()));
    }

    // Without the host policy the extension never reaches S.A.K., so a setup lacking it -- an
    // interrupted turn-on, or one made before the policy existed -- is only partly set up, and so
    // is the policy on its own.
    void stateNeedsTheHostPolicy() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        BrowserExtensionInstaller inst(
            testConfig(dir.path(), makeFile(dir.filePath("sak_utility.exe"), "EXE")));
        QVERIFY(inst.install().ok);
        QCOMPARE(inst.stateString(), QStringLiteral("installed"));
        seedDword(edgePolicyKey(), QString::fromLatin1(kSakHostPolicyName), 0);
        QCOMPARE(inst.stateString(), QStringLiteral("partial"));  // off in one browser
        QVERIFY(inst.install().ok);                               // Finish setup puts it back
        QCOMPARE(inst.stateString(), QStringLiteral("installed"));

        nukeTestTree();
        seedDword(chromePolicyKey(), QString::fromLatin1(kSakHostPolicyName), 1);
        QCOMPARE(inst.stateString(), QStringLiteral("partial"));  // the policy alone
    }

    // Only an administrator can write under Software\Policies. Without the rights, turning on
    // says so and leaves nothing behind -- no host registration, no files, no force-install
    // entry -- and turning off says so and takes nothing away, so the setup is never left half on
    // or half off.
    void withoutAdministratorRightsNothingIsHalfDone() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const ExtensionInstallConfig c =
            testConfig(dir.path(), makeFile(dir.filePath("sak_utility.exe"), "EXE"));
        BrowserExtensionInstaller inst(c);
        seedDword(chromePolicyKey(), QStringLiteral("placeholder"), 0);
        auto unlock = qScopeGuard([this] { (void)lockKey(chromePolicyKey(), false); });
        QVERIFY(lockKey(chromePolicyKey(), true));

        const ExtensionInstallResult on = inst.install();
        QVERIFY(!on.ok);
        QCOMPARE(on.summary,
                 QStringLiteral("Turning browser control on needs administrator rights"));
        QVERIFY(on.next_step.contains(QStringLiteral("as administrator")));
        QVERIFY(readReg(hostKey(), QString()).isEmpty());
        QVERIFY(enumReg(forcelistKey()).isEmpty());
        QVERIFY(!QFileInfo::exists(
            QDir(dir.path())
                .filePath(QString::fromLatin1(kNativeHostName) + QStringLiteral(".json"))));
        QCOMPARE(chromeHostPolicy(), -1);

        // Set up with the rights, then turned off without them: nothing goes.
        QVERIFY(lockKey(chromePolicyKey(), false));
        QVERIFY(inst.install().ok);
        QVERIFY(lockKey(chromePolicyKey(), true));
        const ExtensionInstallResult off = inst.uninstall();
        QVERIFY(!off.ok);
        QCOMPARE(off.summary,
                 QStringLiteral("Turning browser control off needs administrator rights"));
        QCOMPARE(chromeHostPolicy(), 1);
        QCOMPARE(edgeHostPolicy(), 1);
        QVERIFY(!readReg(hostKey(), QString()).isEmpty());
        QCOMPARE(enumReg(forcelistKey()).size(), 1);
    }

    void statePartialWhenOnlyHostPresent() {
        QTemporaryDir dir;
        seedReg(hostKey(), QString(), "C:/somewhere/host.json");  // host only, no policy
        BrowserExtensionInstaller inst(testConfig(dir.path(), dir.filePath("sak_utility.exe")));
        QCOMPARE(inst.stateString(), QStringLiteral("partial"));  // host present, policy absent

        // Mirror arm of the same OR guard: force-install policy present with the native host
        // ABSENT is ALSO "partial" -- never "not_installed", or the repair path is never offered
        // while Chrome keeps force-installing the extension. The retired entry counts too.
        for (const QString& data : {storeForcelistData(), retiredEntry()}) {
            nukeTestTree();
            seedReg(forcelistKey(), "1", data);
            QCOMPARE(inst.stateString(), QStringLiteral("partial"));
        }
    }
};

QTEST_MAIN(BrowserExtensionInstallerTest)
#include "test_browser_extension_installer.moc"
