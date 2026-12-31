// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/win32mcp/browser_bridge_security.h"
#include "sak/win32mcp/native_ipc.h"

#include "../support/junction_fixture.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <sddl.h>

using sak::win32mcp::browserBridgeDirectory;
using sak::win32mcp::browserBridgePipeName;
using sak::win32mcp::browserBridgeRendezvousPath;
using sak::win32mcp::browserBridgeRendezvousRecordsIn;
using sak::win32mcp::buildBridgePipeSecurity;
using sak::win32mcp::currentProcessId;
using sak::win32mcp::currentUserSidString;
using sak::win32mcp::ExtensionSighting;
using sak::win32mcp::generateBridgeToken;
using sak::win32mcp::readExtensionSighting;
using sak::win32mcp::readRendezvousRecord;
using sak::win32mcp::removeRendezvousRecord;
using sak::win32mcp::RendezvousRecord;
using sak::win32mcp::writeExtensionSighting;
using sak::win32mcp::writeRendezvousRecord;

namespace {

// Round-trip the built descriptor back to SDDL so the test can assert on the DACL/SACL.
QString descriptorToSddl(PSECURITY_DESCRIPTOR descriptor) {
    LPWSTR sddl = nullptr;
    const SECURITY_INFORMATION info = DACL_SECURITY_INFORMATION | LABEL_SECURITY_INFORMATION;
    if (ConvertSecurityDescriptorToStringSecurityDescriptorW(
            descriptor, SDDL_REVISION_1, info, &sddl, nullptr) == FALSE) {
        return {};
    }
    const QString result = QString::fromWCharArray(sddl);
    LocalFree(sddl);
    return result;
}

// The trustee text SDDL writes for this SID. Well-known accounts render as an alias rather than
// as their S-1-... string -- the built-in Administrator (RID 500, which a hosted CI runner's
// account is) renders as "LA" -- so a DACL assertion has to compare in the same form.
QString sddlTrusteeFor(const QString& sid) {
    PSECURITY_DESCRIPTOR owner_only = nullptr;
    const QString owner_sddl = QStringLiteral("O:") + sid;
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(
            reinterpret_cast<LPCWSTR>(owner_sddl.utf16()), SDDL_REVISION_1, &owner_only, nullptr) ==
        FALSE) {
        return {};
    }
    LPWSTR rendered = nullptr;
    QString result;
    if (ConvertSecurityDescriptorToStringSecurityDescriptorW(
            owner_only, SDDL_REVISION_1, OWNER_SECURITY_INFORMATION, &rendered, nullptr) != FALSE) {
        result = QString::fromWCharArray(rendered);
        LocalFree(rendered);
    }
    LocalFree(owner_only);
    return result.startsWith(QStringLiteral("O:")) ? result.mid(2) : QString();
}

// This machine's built-in Administrator account SID: the local account domain SID plus RID 500.
QString builtInAdministratorSid() {
    wchar_t computer[MAX_COMPUTERNAME_LENGTH + 1] = {};
    DWORD computer_length = MAX_COMPUTERNAME_LENGTH + 1;
    if (GetComputerNameW(computer, &computer_length) == FALSE) {
        return {};
    }
    BYTE domain_sid[SECURITY_MAX_SID_SIZE] = {};
    DWORD domain_sid_size = sizeof(domain_sid);
    wchar_t domain[MAX_COMPUTERNAME_LENGTH + 1] = {};
    DWORD domain_length = MAX_COMPUTERNAME_LENGTH + 1;
    SID_NAME_USE use{};
    if (LookupAccountNameW(
            nullptr, computer, domain_sid, &domain_sid_size, domain, &domain_length, &use) ==
            FALSE ||
        use != SidTypeDomain) {
        return {};
    }
    LPWSTR text = nullptr;
    if (ConvertSidToStringSidW(domain_sid, &text) == FALSE) {
        return {};
    }
    const QString result = QString::fromWCharArray(text) + QStringLiteral("-500");
    LocalFree(text);
    return result;
}

}  // namespace

class BrowserBridgeSecurityTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void currentUserSid_isAWellFormedUserSid();
    void pipeName_isScopedNoncedAndUnique();
    void token_is128BitHexAndUnique();
    void rendezvous_roundTripsAllFields();
    void rendezvous_readMissingFileFails();
    void rendezvous_invalidAppPidFailsClosed();
    void rendezvous_overCapFileFailsClosed();    // R5-G10-9
    void rendezvous_malformedJsonFailsClosed();  // R5-G10-9
    void security_daclIsCurrentUserOnlyWithMediumLabel();
    void security_userTrusteeMatchesSddlAliases();
    void rendezvous_livesInTheProgramsOwnDataFolder();
    void rendezvous_writeThroughAJunctionIsRefusedAndTheCanaryKept();
    void rendezvous_removeTakesTheLinkNotItsTarget();
    void rendezvous_recordIsNamedForItsPublisher();
    void rendezvous_recordsListsEveryPublisher();
    void sighting_roundTripsAndSharesTheBridgeFolder();
    void sighting_notOneThisProgramWroteReadsAsNone();
    void sighting_writeThroughAJunctionIsRefusedAndTheCanaryKept();
};

// The DACL assertion above once searched the SDDL for the user's S-1-... string, which fails for
// the built-in Administrator (a hosted CI runner's account) because SDDL writes that SID as "LA".
// Pin the comparison form on every machine with this machine's RID-500 SID, SYSTEM, and an
// ordinary account SID that has no alias.
void BrowserBridgeSecurityTests::security_userTrusteeMatchesSddlAliases() {
    const QString administrator = builtInAdministratorSid();
    QVERIFY2(administrator.startsWith(QStringLiteral("S-1-5-21-")), qPrintable(administrator));
    QCOMPARE(sddlTrusteeFor(administrator), QStringLiteral("LA"));
    QCOMPARE(sddlTrusteeFor(QStringLiteral("S-1-5-18")), QStringLiteral("SY"));
    const QString ordinary = QStringLiteral("S-1-5-21-1111111111-2222222222-3333333333-1001");
    QCOMPARE(sddlTrusteeFor(ordinary), ordinary);

    PSECURITY_DESCRIPTOR descriptor = nullptr;
    const QString dacl = QStringLiteral("D:P(A;;GA;;;%1)(A;;GA;;;SY)").arg(administrator);
    QVERIFY(ConvertStringSecurityDescriptorToSecurityDescriptorW(
                reinterpret_cast<LPCWSTR>(dacl.utf16()), SDDL_REVISION_1, &descriptor, nullptr) !=
            FALSE);
    const QString rendered = descriptorToSddl(descriptor);
    LocalFree(descriptor);
    QVERIFY2(!rendered.contains(administrator), qPrintable(rendered));
    QVERIFY2(rendered.contains(QStringLiteral("(A;;GA;;;%1)").arg(sddlTrusteeFor(administrator))),
             qPrintable(rendered));
}

void BrowserBridgeSecurityTests::currentUserSid_isAWellFormedUserSid() {
    QString error;
    const QString sid = currentUserSidString(&error);
    QVERIFY2(!sid.isEmpty(), qPrintable(error));
    QVERIFY(sid.startsWith(QStringLiteral("S-1-")));
}

void BrowserBridgeSecurityTests::pipeName_isScopedNoncedAndUnique() {
    QString error;
    const QString sid = currentUserSidString(&error);
    const QString a = browserBridgePipeName(&error);
    const QString b = browserBridgePipeName(&error);
    QVERIFY2(!a.isEmpty(), qPrintable(error));
    QVERIFY(a.startsWith(QStringLiteral("\\\\.\\pipe\\SAK_BrowserBridge_")));
    QVERIFY(a.contains(sid));  // scoped to this user
    QVERIFY(a != b);           // nonce makes each name unique
}

void BrowserBridgeSecurityTests::token_is128BitHexAndUnique() {
    const QString a = generateBridgeToken();
    const QString b = generateBridgeToken();
    QCOMPARE(a.size(), 32);  // 128 bits as hex
    QVERIFY(a != b);
    for (const QChar c : a) {
        QVERIFY(c.isDigit() || (c >= QLatin1Char('a') && c <= QLatin1Char('f')));
    }
}

void BrowserBridgeSecurityTests::rendezvous_roundTripsAllFields() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("sub/browser_bridge.json"));  // nested: mkpath
    const RendezvousRecord in{QStringLiteral("\\\\.\\pipe\\SAK_BrowserBridge_x"),
                              QStringLiteral("deadbeefdeadbeefdeadbeefdeadbeef"),
                              1,
                              4242};
    QString error;
    QVERIFY2(writeRendezvousRecord(path, in, &error), qPrintable(error));

    RendezvousRecord out;
    QVERIFY2(readRendezvousRecord(path, &out, &error), qPrintable(error));
    QCOMPARE(out.pipe_name, in.pipe_name);
    QCOMPARE(out.token, in.token);
    QCOMPARE(out.protocol, in.protocol);
    QCOMPARE(out.app_pid, in.app_pid);
}

void BrowserBridgeSecurityTests::rendezvous_readMissingFileFails() {
    RendezvousRecord out;
    QString error;
    QVERIFY(!readRendezvousRecord(QStringLiteral("Z:/nope/does_not_exist.json"), &out, &error));
    // Pin the file-open guard specifically (the errorString() tail is OS/locale-variant).
    QVERIFY(error.startsWith(QStringLiteral("Cannot open Z:/nope/does_not_exist.json: ")));
}

void BrowserBridgeSecurityTests::rendezvous_invalidAppPidFailsClosed() {
    // F26: app_pid must be a positive integer within the exact-integer double range. A record
    // carrying an out-of-range app_pid must FAIL the read (casting such a double to qint64 is
    // UB) rather than yielding a garbage pid the relay would then try to bind against.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("bad.json"));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    // 1e19 is beyond both int64 and the exact-integer double range.
    file.write(R"({"pipe_name":"\\\\.\\pipe\\x","token":"deadbeef","protocol":1,"app_pid":1e19})");
    file.close();

    RendezvousRecord out;
    QString error;
    QVERIFY(!readRendezvousRecord(path, &out, &error));
    QCOMPARE(error, QStringLiteral("Rendezvous record has an invalid app_pid."));
}

void BrowserBridgeSecurityTests::rendezvous_overCapFileFailsClosed() {
    // The on-disk rendezvous record is untrusted: a hostile same-user process can rewrite it.
    // readRendezvousRecord bounds the read at 64 KiB and refuses an over-cap file BEFORE the JSON
    // parse, so a multi-megabyte record cannot force an unbounded allocation. The existing tests
    // cover a missing file and an out-of-range app_pid, never an over-cap file.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("oversized.json"));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    // 65 KiB > the 64 KiB cap. The size check fires before any parse, so the content need not be
    // valid JSON.
    file.write(QByteArray(65 * 1024, 'x'));
    file.close();

    RendezvousRecord out;
    QString error;
    QVERIFY(!readRendezvousRecord(path, &out, &error));
    QCOMPARE(error, QStringLiteral("Rendezvous record is too large."));
}

void BrowserBridgeSecurityTests::rendezvous_malformedJsonFailsClosed() {
    // A size-legal (<= 64 KiB) but malformed record body must fail closed at the parse guard,
    // BEFORE pipe_name/token/app_pid (which steer where the relay connects and what token it
    // presents) are trusted. Covers both a JSON parse error and a valid-but-non-object document.
    // The existing tests stop earlier: missing-file at open, over-cap at the size check (before the
    // parse), and invalid-app_pid on a well-formed object.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    RendezvousRecord out;
    for (const QByteArray& body :
         {QByteArray("{\"pipe_name\":"),       // truncated write: parse error
          QByteArray("[1,2,3]"),               // valid JSON, but not object
          QByteArray("\"just-a-string\"")}) {  // valid JSON, but not object
        const QString path = dir.filePath(QStringLiteral("malformed.json"));
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        file.write(body);
        file.close();
        QString error;
        QVERIFY2(!readRendezvousRecord(path, &out, &error), body.constData());
        // The code-controlled prefix incl. the ": " separator is deterministic (the tail is Qt's
        // locale-variant QJsonParseError text); anchor at the start so dropping ": " is caught.
        QVERIFY2(error.startsWith(QStringLiteral("Malformed rendezvous record: ")),
                 qPrintable(error));
    }
}

void BrowserBridgeSecurityTests::security_daclIsCurrentUserOnlyWithMediumLabel() {
    SECURITY_ATTRIBUTES attributes{};
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    QString error;
    QVERIFY2(buildBridgePipeSecurity(&attributes, &descriptor, &error), qPrintable(error));
    QVERIFY(descriptor != nullptr);
    QCOMPARE(attributes.bInheritHandle, FALSE);
    // nLength is set to sizeof(SECURITY_ATTRIBUTES); dropping that assignment leaves the zero-init
    // value and survives the rest of the test (CreateNamedPipe does not validate it).
    QCOMPARE(attributes.nLength, static_cast<DWORD>(sizeof(SECURITY_ATTRIBUTES)));

    const QString sid = currentUserSidString(&error);
    const QString sddl = descriptorToSddl(descriptor);
    QVERIFY(!sddl.isEmpty());
    QVERIFY(sddl.contains(QStringLiteral("D:P")));  // DACL is protected
    // The fixed SYSTEM ACE (SY/GA are OS-invariant abbreviations); dropping it survives every
    // other check here, so pin its presence explicitly.
    QVERIFY(sddl.contains(QStringLiteral("(A;;GA;;;SY)")));  // SYSTEM full-access ACE present
    // The current user's full-access ACE, in the form SDDL writes that SID (see sddlTrusteeFor).
    const QString user_trustee = sddlTrusteeFor(sid);
    QVERIFY2(!user_trustee.isEmpty(), qPrintable(sid));
    QVERIFY2(sddl.contains(QStringLiteral("(A;;GA;;;%1)").arg(user_trustee)), qPrintable(sddl));
    QVERIFY(sddl.contains(QStringLiteral("NR")));  // NO_READ_UP mandatory-label bit
    QVERIFY(sddl.contains(QStringLiteral("NW")));  // NO_WRITE_UP mandatory-label bit
    // No BUILTIN\Users, Everyone, or Authenticated Users (well-knowns render as SDDL
    // abbreviations BU / WD / AU, not raw SIDs).
    QVERIFY(!sddl.contains(QStringLiteral(";BU)")));
    QVERIFY(!sddl.contains(QStringLiteral(";WD)")));
    QVERIFY(!sddl.contains(QStringLiteral(";AU)")));

    // The descriptor must be one the OS actually accepts on a first-instance,
    // remote-rejecting pipe (a convertible SDDL is not proof CreateNamedPipe accepts
    // it -- the Medium mandatory label in particular must be settable at our own IL).
    const std::wstring name = browserBridgePipeName(&error).toStdWString();
    HANDLE pipe =
        CreateNamedPipeW(name.c_str(),
                         PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
                         PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_REJECT_REMOTE_CLIENTS,
                         1,
                         4096,
                         4096,
                         0,
                         &attributes);
    QVERIFY2(pipe != INVALID_HANDLE_VALUE,
             qPrintable(QStringLiteral("CreateNamedPipe rejected the descriptor (err=%1)")
                            .arg(GetLastError())));
    CloseHandle(pipe);
    LocalFree(descriptor);
}

// Nothing of S.A.K.'s lives outside its folder: the record goes in
// data\browser_bridge beside the running program, which the server and the
// relay Chrome starts (the same executable) both find.
void BrowserBridgeSecurityTests::rendezvous_livesInTheProgramsOwnDataFolder() {
    QString error;
    const QString record = browserBridgeRendezvousPath(&error);
    QVERIFY2(!record.isEmpty(), qPrintable(error));
    const QDir expected(QDir(QCoreApplication::applicationDirPath())
                            .filePath(QStringLiteral("data/browser_bridge")));
    QVERIFY2(QFileInfo(record).absoluteDir() == expected, qPrintable(record));
    QVERIFY(expected.exists());
}

// The folder may be one other accounts can write: a junction planted where the
// record's folder should be is refused, and what it points at is untouched.
void BrowserBridgeSecurityTests::rendezvous_writeThroughAJunctionIsRefusedAndTheCanaryKept() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString canary = dir.filePath(QStringLiteral("canary"));
    const QByteArray bytes("canary");
    QVERIFY(sak::test::createCanary(canary, QStringLiteral("kept.txt"), bytes));
    const QString link = dir.filePath(QStringLiteral("bridge"));
    QVERIFY(sak::test::createJunction(link, canary));
    const RendezvousRecord record{QStringLiteral("endpoint"), QStringLiteral("token"), 2, 4242};
    QString error;
    QVERIFY(!writeRendezvousRecord(
        QDir(link).filePath(QStringLiteral("browser_bridge-4242.json")), record, &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(sak::test::canaryIntact(canary, QStringLiteral("kept.txt"), bytes));
    QVERIFY(!QFileInfo::exists(QDir(canary).filePath(QStringLiteral("browser_bridge-4242.json"))));
}

// Removing a record that is really a link removes the link, never its target.
void BrowserBridgeSecurityTests::rendezvous_removeTakesTheLinkNotItsTarget() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString canary = dir.filePath(QStringLiteral("canary"));
    const QByteArray bytes("canary");
    QVERIFY(sak::test::createCanary(canary, QStringLiteral("kept.txt"), bytes));
    const QString link = dir.filePath(QStringLiteral("browser_bridge-4242.json"));
    QVERIFY(sak::test::createJunction(link, canary));
    QVERIFY(removeRendezvousRecord(link));
    QVERIFY(!QFileInfo::exists(link));
    QVERIFY(sak::test::canaryIntact(canary, QStringLiteral("kept.txt"), bytes));
}

// One file per server, named for the process that published it. A shared name
// meant a second server could only advertise by overwriting the first.
void BrowserBridgeSecurityTests::rendezvous_recordIsNamedForItsPublisher() {
    const QString record = browserBridgeRendezvousPath();
    const QString name = QFileInfo(record).fileName();
    QCOMPARE(name, QStringLiteral("browser_bridge-%1.json").arg(currentProcessId()));
}

void BrowserBridgeSecurityTests::rendezvous_recordsListsEveryPublisher() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString root = QDir::cleanPath(dir.path());

    // Nothing published yet is not a failure; it is an empty answer.
    QString error;
    QVERIFY(browserBridgeRendezvousRecordsIn(root).isEmpty());
    QVERIFY(error.isEmpty());

    const RendezvousRecord first{QStringLiteral("endpoint-a"), QStringLiteral("token-a"), 1, 4242};
    const RendezvousRecord second{QStringLiteral("endpoint-b"), QStringLiteral("token-b"), 1, 4243};
    const QString path_a = QDir(root).filePath(QStringLiteral("browser_bridge-4242.json"));
    const QString path_b = QDir(root).filePath(QStringLiteral("browser_bridge-4243.json"));
    QVERIFY2(writeRendezvousRecord(path_a, first, &error), qPrintable(error));
    QVERIFY2(writeRendezvousRecord(path_b, second, &error), qPrintable(error));

    // Files that are not records must not be offered to a relay to try.
    QFile stray(QDir(root).filePath(QStringLiteral("browser_bridge.json")));
    QVERIFY(stray.open(QIODevice::WriteOnly));
    stray.write("{}");
    stray.close();
    QVERIFY(QDir().mkpath(QDir(root).filePath(QStringLiteral("notes"))));

    const QStringList found = browserBridgeRendezvousRecordsIn(root);
    QCOMPARE(found.size(), 2);
    QVERIFY(found.contains(QDir::cleanPath(path_a)));
    QVERIFY(found.contains(QDir::cleanPath(path_b)));
}

// The relay's record of the extension answering: written and read back whole, and kept in the
// same data\browser_bridge folder as the rendezvous records, where the app looks for it.
void BrowserBridgeSecurityTests::sighting_roundTripsAndSharesTheBridgeFolder() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("bridge/extension_seen.json"));
    QString error;
    QVERIFY2(writeExtensionSighting(path,
                                    {.extension_version = QStringLiteral("0.4.0"),
                                     .seen_at_ms = 1'800'000'000'000},
                                    &error),
             qPrintable(error));
    const std::optional<ExtensionSighting> read = readExtensionSighting(path);
    QVERIFY(read.has_value());
    QCOMPARE(read->extension_version, QStringLiteral("0.4.0"));
    QCOMPARE(read->seen_at_ms, qint64{1'800'000'000'000});

    const QString folder = browserBridgeDirectory(&error);
    QVERIFY2(!folder.isEmpty(), qPrintable(error));
    QCOMPARE(QDir::cleanPath(folder),
             QDir::cleanPath(QFileInfo(browserBridgeRendezvousPath()).absolutePath()));
    // The sighting is never mistaken for a server's record.
    QVERIFY(!browserBridgeRendezvousRecordsIn(QFileInfo(path).absolutePath()).contains(path));
}

void BrowserBridgeSecurityTests::sighting_notOneThisProgramWroteReadsAsNone() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(!readExtensionSighting(dir.filePath(QStringLiteral("missing.json"))).has_value());
    const auto readBytes = [&dir](const QByteArray& bytes) {
        const QString path = dir.filePath(QStringLiteral("sighting.json"));
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            return std::optional<ExtensionSighting>{ExtensionSighting{}};
        }
        file.write(bytes);
        file.close();
        return readExtensionSighting(path);
    };
    QVERIFY(!readBytes("not json").has_value());
    QVERIFY(!readBytes(R"({"seen_at_ms": 5})").has_value());
    QVERIFY(!readBytes(R"({"extension_version": "0.4.0"})").has_value());
    QVERIFY(!readBytes(R"({"extension_version": "0.4.0", "seen_at_ms": -3})").has_value());
    QVERIFY(!readBytes(R"({"extension_version": "0.4.0", "seen_at_ms": 2.5})").has_value());
    QVERIFY(!readBytes(QByteArray(70 * 1024, ' ')).has_value());
    QVERIFY(readBytes(R"({"extension_version": "0.4.0", "seen_at_ms": 5})").has_value());
}

// The relay may run from a folder other accounts can write: a junction where the sighting's
// folder should be is refused, and what it points at is untouched.
void BrowserBridgeSecurityTests::sighting_writeThroughAJunctionIsRefusedAndTheCanaryKept() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString canary = dir.filePath(QStringLiteral("canary"));
    const QByteArray bytes("canary");
    QVERIFY(sak::test::createCanary(canary, QStringLiteral("kept.txt"), bytes));
    const QString link = dir.filePath(QStringLiteral("bridge"));
    QVERIFY(sak::test::createJunction(link, canary));
    QString error;
    QVERIFY(!writeExtensionSighting(QDir(link).filePath(QStringLiteral("extension_seen.json")),
                                    {.extension_version = QStringLiteral("0.4.0"), .seen_at_ms = 5},
                                    &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(sak::test::canaryIntact(canary, QStringLiteral("kept.txt"), bytes));
    QVERIFY(!QFileInfo::exists(QDir(canary).filePath(QStringLiteral("extension_seen.json"))));
}

QTEST_MAIN(BrowserBridgeSecurityTests)
#include "test_browser_bridge_security.moc"
