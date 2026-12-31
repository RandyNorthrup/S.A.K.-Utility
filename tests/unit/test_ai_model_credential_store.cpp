// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_model_credential_store.cpp
/// @brief The app folder's key vault, the only place a model credential is stored (owner ruling
///        D15, docs/AI_PROVIDERS_AND_SIGN_IN_PLAN.md 4.3): plain by default and readable with no
///        user-bound material, optionally passphrase-protected (versioned header, 600,000
///        iterations, a wrong passphrase refused with no hint), both modes round-tripping and
///        switching both ways, the buffers wiped on lock, Reset, never written through a link
///        (junction canary), session-only keys, a key bound to its origin, the one-time move of
///        S.A.K. 0.9.3's DPAPI key file (moved, foreign, a failed vault write), and nothing written
///        outside the app folder. Compiles the vault and CredentialStore with SAK_AI_TEST_HOOKS for
///        the wipe observer and the failing user-bound APIs.

#include "sak/ai/ai_credential_store.h"
#include "sak/ai/ai_model_credential_source.h"
#include "sak/ai/ai_model_credential_store.h"
#include "sak/ai/ai_model_endpoint.h"
#include "sak/ai/ai_model_vendor.h"
#include "sak/ai/ai_secret_redaction.h"

#include "../support/junction_fixture.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>
#include <QStringEncoder>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <algorithm>
#include <array>
#include <cstdio>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

#include <windows.h>

#include <shlobj.h>
#include <wincred.h>

using sak::ai::CredentialStore;
using sak::ai::ModelCredentialKind;
using sak::ai::ModelCredentialPlace;
using sak::ai::ModelCredentialSource;
using sak::ai::ModelCredentialStore;
using sak::ai::ModelCredentialVault;
using sak::ai::ModelVendorPreset;

namespace {

const QString kPassphrase = QStringLiteral("correct horse battery");
constexpr int kSnapshotDepth = 2;
constexpr DWORD kRegistryNameChars = 256;
constexpr qint64 kKeyScanMaxBytes = 1024 * 1024;  // the vault and its records are far smaller
constexpr int kClockSlackSeconds = 2;             // a file's write time against the clock

QString testKey(QChar fill) {
    return QStringLiteral("test-key-") + QString(32, fill);
}

const ModelVendorPreset& vendor(const char* id) {
    static const ModelVendorPreset kNone;
    const auto& registry = sak::ai::ModelVendorRegistry::builtin();
    const ModelVendorPreset* found = registry ? registry->vendor(QString::fromLatin1(id)) : nullptr;
    return found != nullptr ? *found : kNone;
}

QByteArray fileBytes(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

bool writeBytes(const QString& path, const QByteArray& bytes) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
           file.write(bytes) == bytes.size();
}

QJsonObject header(const QString& path) {
    return QJsonDocument::fromJson(fileBytes(path)).object();
}

/// Makes every user-bound API fail for the scope (DPAPI, the current-user DACL).
struct UserBoundApisFail {
    UserBoundApisFail() { CredentialStore::setUserBoundApisFailForTesting(true); }
    ~UserBoundApisFail() { CredentialStore::setUserBoundApisFailForTesting(false); }
    UserBoundApisFail(const UserBoundApisFail&) = delete;
    UserBoundApisFail& operator=(const UserBoundApisFail&) = delete;
};

// ======================================================================================
// What S.A.K. could leave outside its folder
// ======================================================================================

const QRegularExpression& sakNames() {
    static const QRegularExpression kNames(
        QStringLiteral(R"(s\.?a\.?k|model_vault|openai_api_key|dpapi\.json)"),
        QRegularExpression::CaseInsensitiveOption);
    return kNames;
}

QString cleanFolder(const QString& folder) {
    const QFileInfo info(folder);
    const QString canonical = info.canonicalFilePath();
    return QDir::cleanPath(canonical.isEmpty() ? info.absoluteFilePath() : canonical);
}

bool isInside(const QString& path, const QString& root) {
    return !path.isEmpty() &&
           cleanFolder(path).startsWith(cleanFolder(root) + QLatin1Char('/'), Qt::CaseInsensitive);
}

QStringList entriesOf(const QString& folder) {
    return QDir(folder).entryList(QDir::AllEntries | QDir::Hidden | QDir::System |
                                  QDir::NoDotAndDotDot);
}

/// The child run's sandbox. Every variable the environment can point a location at gets a folder
/// of its own under one root the test owns, next to the app folder; the child is this program,
/// started with that environment and kSandboxRootVariable naming the root.
constexpr char kSandboxRootVariable[] = "SAK_TEST_CREDENTIAL_SANDBOX";
constexpr std::array kSandboxedVariables{"TEMP", "TMP", "LOCALAPPDATA", "APPDATA", "USERPROFILE"};
constexpr int kChildTimeoutMs = 120'000;
constexpr int kExitNotSandboxed = 3;
constexpr int kExitStepFailed = 4;

QString sandboxFolder(const QString& root, const char* variable) {
    return QDir(root).filePath(QString::fromLatin1(variable).toLower());
}

QString sandboxAppFolder(const QString& root) {
    return QDir(root).filePath(QStringLiteral("app"));
}

/// A step of the child run; a failure is named on stderr for the parent's message.
bool check(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "sandboxed run: %s failed\n", what);
    }
    return ok;
}

/// In the child: every variable, QDir::tempPath() and QStandardPaths' temp location land in the
/// sandbox (Qt reads TMP and TEMP on each call, through GetTempPath).
bool environmentIsSandboxed(const QString& root) {
    for (const char* variable : kSandboxedVariables) {
        if (!check(isInside(qEnvironmentVariable(variable), root), variable)) {
            return false;
        }
    }
    return check(isInside(QDir::tempPath(), root), "QDir::tempPath() in the sandbox") &&
           check(isInside(QStandardPaths::writableLocation(QStandardPaths::TempLocation), root),
                 "QStandardPaths::TempLocation in the sandbox");
}

/// The child: a full run with saved keys -- both modes, the move of an old key, unlock, lock,
/// forget -- with the app folder in the sandbox.
int runSandboxedScenario(const QString& root) {
    if (!environmentIsSandboxed(root)) {
        return kExitNotSandboxed;
    }
    const QString app = sandboxAppFolder(root);
    {
        auto source = std::make_shared<ModelCredentialSource>();
        ModelCredentialStore store(source, app);
        const std::vector<std::pair<const char*, std::function<bool()>>> steps{
            {"writing the 0.9.3 key file",
             [&store] {
                 QString error;
                 return CredentialStore::saveApiKeyAt(store.legacyOpenAiKeyPath(),
                                                      testKey(u'k'),
                                                      &error);
             }},
            {"moving it",
             [&store] { return store.migrateLegacyOpenAiKey(vendor("openai")).has_value(); }},
            {"a vault key",
             [&store] {
                 return store
                     .saveApiKey(vendor("anthropic"), testKey(u'a'), ModelCredentialPlace::Vault)
                     .has_value();
             }},
            {"a session key",
             [&store] {
                 return store
                     .saveApiKey(vendor("meta"), testKey(u'm'), ModelCredentialPlace::Session)
                     .has_value();
             }},
            {"the passphrase on",
             [&store] { return store.setVaultPassphrase(kPassphrase).has_value(); }},
            {"lock and unlock",
             [&store] {
                 store.lockVault();
                 return store.unlockVault(kPassphrase).has_value();
             }},
            {"the passphrase off",
             [&store] { return store.removeVaultPassphrase(kPassphrase).has_value(); }},
            {"forget",
             [&store] { return store.forgetApiKey(QStringLiteral("anthropic")).has_value(); }},
        };
        for (const auto& [what, step] : steps) {
            if (!check(step(), what)) {
                return kExitStepFailed;
            }
        }
    }
    auto source = std::make_shared<ModelCredentialSource>();
    ModelCredentialStore later(source, app);
    const bool reopened = check(later.openVault().has_value(), "reopening the vault");
    return reopened && check(source->hasApiKey(QStringLiteral("openai")), "the moved key")
               ? 0
               : kExitStepFailed;
}

QProcessEnvironment sandboxEnvironment(const QString& root) {
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    for (const char* variable : kSandboxedVariables) {
        environment.insert(QString::fromLatin1(variable),
                           QDir::toNativeSeparators(sandboxFolder(root, variable)));
    }
    environment.insert(QString::fromLatin1(kSandboxRootVariable), QDir::toNativeSeparators(root));
    return environment;
}

// --- The fallback for what ignores the environment ---------------------------------------
// The known-folder API (SHGetKnownFolderPath) does not read the environment. The code under test
// reaches it through QStandardPaths::writableLocation(AppLocalDataLocation), which
// app_paths::initializeDataRoot reads for a packaged install (a path only, never written for a
// portable one), and Windows' DPAPI keeps its own master keys under the profile it finds that way.
// So the real LocalAppData and RoamingAppData are searched by content: no file written there
// during the run may hold one of the run's keys.

QString knownFolder(REFKNOWNFOLDERID id) {
    PWSTR raw = nullptr;
    const HRESULT result = SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &raw);
    const QString path = SUCCEEDED(result) && raw != nullptr ? QString::fromWCharArray(raw)
                                                             : QString();
    CoTaskMemFree(raw);
    return path;
}

/// What collectKeyFiles looks for: a file written since @c since, outside the @c own folder, that
/// holds one of @c keys as UTF-8 or UTF-16.
struct KeyScan {
    QString own;
    QDateTime since;
    QStringList keys;

    [[nodiscard]] bool holdsKey(const QFileInfo& file) const {
        if (file.lastModified() < since || file.size() > kKeyScanMaxBytes) {
            return false;
        }
        const QByteArray bytes = fileBytes(file.absoluteFilePath());
        return std::any_of(keys.cbegin(), keys.cend(), [&bytes](const QString& key) {
            QStringEncoder utf16(QStringConverter::Utf16LE);
            const QByteArray wide = utf16.encode(key);
            return bytes.contains(key.toUtf8()) || bytes.contains(wide);
        });
    }
};

/// The files under @p folder (to @p depth) that @p scan finds.
void collectKeyFiles(const QString& folder, int depth, const KeyScan& scan, QSet<QString>* found) {
    const QFileInfoList entries = QDir(folder).entryInfoList(QDir::AllEntries | QDir::Hidden |
                                                             QDir::System | QDir::NoDotAndDotDot);
    for (const QFileInfo& entry : entries) {
        const QString path = QDir::cleanPath(entry.absoluteFilePath());
        if (QString::compare(path, scan.own, Qt::CaseInsensitive) == 0 || entry.isSymLink() ||
            entry.isJunction()) {
            continue;
        }
        if (entry.isDir()) {
            if (depth > 0) {
                collectKeyFiles(path, depth - 1, scan, found);
            }
        } else if (scan.holdsKey(entry)) {
            found->insert(path);
        }
    }
}

QSet<QString> credentialManagerTargets() {
    QSet<QString> targets;
    DWORD count = 0;
    PCREDENTIALW* credentials = nullptr;
    if (CredEnumerateW(nullptr, 0, &count, &credentials) == FALSE) {
        return targets;  // ERROR_NOT_FOUND: the user has none
    }
    for (DWORD index = 0; index < count; ++index) {
        targets.insert(QString::fromWCharArray(credentials[index]->TargetName));
    }
    CredFree(credentials);
    return targets;
}

QSet<QString> sakRegistryKeys() {
    QSet<QString> keys;
    HKEY software = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software", 0, KEY_READ, &software) != ERROR_SUCCESS) {
        return keys;
    }
    for (DWORD index = 0;; ++index) {
        wchar_t name[kRegistryNameChars] = {};
        DWORD length = kRegistryNameChars;
        if (RegEnumKeyExW(software, index, name, &length, nullptr, nullptr, nullptr, nullptr) !=
            ERROR_SUCCESS) {
            break;
        }
        const QString key = QString::fromWCharArray(name, static_cast<int>(length));
        if (sakNames().match(key).hasMatch()) {
            keys.insert(key);
        }
    }
    RegCloseKey(software);
    return keys;
}

}  // namespace

class AiModelCredentialStoreTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void plainVaultIsTheDefaultAndRoundTripsEveryKind();
    void plainVaultLoadsWithNoUserBoundMaterial();
    void protectedVaultNeedsItsPassphrase();
    void wrongPassphraseIsRefusedWithNoHint();
    void switchingModesBothWays();
    void aChangedHeaderIsRefused();
    void lockWipesTheBuffersAndTheKeys();
    void resetDeletesTheVault();
    void vaultIsNeverWrittenThroughAJunction();
    void sessionKeysWriteNothing();
    void aSessionKeyTakesTheSavedOneOut();
    void aKeyIsSentOnlyToTheOriginItWasSavedFor();
    void forgetRemovesTheKey();
    void legacyKeyThatDecryptsIsMoved();
    void legacyKeyFromAnotherPcIsKeptForItsOwnPc();
    void aNewKeyRetiresAForeignLegacyFile();
    void legacyKeyIsKeptWhenTheVaultCannotTakeIt();
    void everyUserFacingTextPassesRedactionUnchanged_data();
    void everyUserFacingTextPassesRedactionUnchanged();
    void nothingIsWrittenOutsideTheAppFolder();
};

void AiModelCredentialStoreTests::plainVaultIsTheDefaultAndRoundTripsEveryKind() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    auto source = std::make_shared<ModelCredentialSource>();
    {
        ModelCredentialStore store(source, dir.path());
        QVERIFY(!store.vault().exists());
        QVERIFY(store.saveApiKey(vendor("anthropic"), testKey(u'a'), ModelCredentialPlace::Vault));
        QVERIFY(
            store.saveRecord(QStringLiteral("openai"),
                             ModelCredentialKind::OAuth,
                             QJsonObject{{QStringLiteral("refresh_token"), QStringLiteral("rt")}}));
        QVERIFY(store.saveRecord(QStringLiteral("openai"),
                                 ModelCredentialKind::Registration,
                                 QJsonObject{
                                     {QStringLiteral("client_id"), QStringLiteral("oaiapp_1")}}));
        QVERIFY(store.saveRecord(QStringLiteral("openai"),
                                 ModelCredentialKind::HostId,
                                 QJsonObject{{QStringLiteral("host_id"), QStringLiteral("h1")}}));
    }  // the store goes away: its keys leave the source
    QVERIFY(!source->hasApiKey(QStringLiteral("anthropic")));
    const QString path = QDir(dir.path()).filePath(QStringLiteral("model_vault.sakvault"));
    // No passphrase: the key is in the file as it is (D15: nothing pretends to hide it).
    QCOMPARE(header(path).value(QStringLiteral("protection")).toString(), QStringLiteral("none"));
    QVERIFY(fileBytes(path).contains(testKey(u'a').toUtf8()));
    QVERIFY(!QString::fromLatin1(sak::ai::kModelVaultPlainWarning).isEmpty());
    ModelCredentialStore later(source, dir.path());
    QCOMPARE(later.apiKeyPlace(QStringLiteral("anthropic")), ModelCredentialPlace::Vault);
    QVERIFY(later.openVault());
    QCOMPARE(source->apiKeyPlace(QStringLiteral("anthropic")), ModelCredentialPlace::Vault);
    const auto credential = source->credentialFor(vendor("anthropic"));
    QVERIFY2(credential, qPrintable(credential ? QString() : credential.error()));
    QCOMPARE(credential->origin, QStringLiteral("https://api.anthropic.com"));
    const auto oauth = later.loadRecord(QStringLiteral("openai"), ModelCredentialKind::OAuth);
    QVERIFY(oauth && oauth->has_value());
    QCOMPARE((*oauth)->value(QStringLiteral("refresh_token")).toString(), QStringLiteral("rt"));
    QVERIFY((*later.loadRecord(QStringLiteral("openai"), ModelCredentialKind::HostId))
                ->contains(QStringLiteral("host_id")));
    // Nothing else is written in the folder: the vault is the one file.
    QCOMPARE(QDir(dir.path()).entryList(QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot),
             QStringList{QStringLiteral("model_vault.sakvault")});
}

// The stand-in for "a second machine profile": a plain vault opens and its keys work with every
// user-bound API (DPAPI, the current-user DACL) failing, as on a PC it was not written on.
void AiModelCredentialStoreTests::plainVaultLoadsWithNoUserBoundMaterial() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    {
        auto source = std::make_shared<ModelCredentialSource>();
        ModelCredentialStore store(source, dir.path());
        QVERIFY(store.saveApiKey(vendor("gemini"), testKey(u'g'), ModelCredentialPlace::Vault));
    }
    const UserBoundApisFail no_user_material;
    QVERIFY(
        !CredentialStore::protectCurrentUserData(QByteArrayLiteral("x"), QByteArrayLiteral("p")));
    auto source = std::make_shared<ModelCredentialSource>();
    ModelCredentialStore store(source, dir.path());
    QVERIFY(store.openVault());
    QVERIFY(source->credentialFor(vendor("gemini")));
}

void AiModelCredentialStoreTests::protectedVaultNeedsItsPassphrase() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = QDir(dir.path()).filePath(QStringLiteral("model_vault.sakvault"));
    {
        auto source = std::make_shared<ModelCredentialSource>();
        ModelCredentialStore store(source, dir.path());
        QVERIFY(store.saveApiKey(vendor("mistral"), testKey(u'm'), ModelCredentialPlace::Vault));
        QVERIFY(!store.setVaultPassphrase(QStringLiteral("short")));  // under the minimum
        QVERIFY(store.setVaultPassphrase(kPassphrase));
        QVERIFY(store.vault().hasPassphrase());
    }
    const QJsonObject protected_header = header(path);
    QCOMPARE(protected_header.value(QStringLiteral("protection")).toString(),
             QStringLiteral("passphrase"));
    QCOMPARE(protected_header.value(QStringLiteral("iterations")).toInt(), 600'000);
    QCOMPARE(protected_header.value(QStringLiteral("version")).toInt(),
             sak::ai::kModelVaultFormatVersion);
    QVERIFY(!fileBytes(path).contains(testKey(u'm').toUtf8()));
    QVERIFY(!fileBytes(path).contains(kPassphrase.toUtf8()));
    // Unreadable without the passphrase: nothing loads, the record is refused, the index says
    // the vendor is set up.
    auto source = std::make_shared<ModelCredentialSource>();
    ModelCredentialStore store(source, dir.path());
    QVERIFY(store.openVault());
    QVERIFY(!source->hasApiKey(QStringLiteral("mistral")));
    QVERIFY(!store.loadRecord(QStringLiteral("mistral"), ModelCredentialKind::ApiKey));
    QVERIFY(!store.vault().open());
    QCOMPARE(store.apiKeyPlace(QStringLiteral("mistral")), ModelCredentialPlace::Vault);
    QVERIFY(store.unlockVault(kPassphrase));
    QVERIFY(source->credentialFor(vendor("mistral")));
    // A key saved while unlocked is encrypted with the others.
    QVERIFY(store.saveApiKey(vendor("groq"), testKey(u'q'), ModelCredentialPlace::Vault));
    QVERIFY(!fileBytes(path).contains(testKey(u'q').toUtf8()));
}

void AiModelCredentialStoreTests::wrongPassphraseIsRefusedWithNoHint() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    {
        auto source = std::make_shared<ModelCredentialSource>();
        ModelCredentialStore store(source, dir.path());
        QVERIFY(store.saveApiKey(vendor("xai"), testKey(u'x'), ModelCredentialPlace::Vault));
        QVERIFY(store.setVaultPassphrase(kPassphrase));
    }
    auto source = std::make_shared<ModelCredentialSource>();
    ModelCredentialStore store(source, dir.path());
    for (const QString& wrong : {QStringLiteral("correct horse battery!"),
                                 QStringLiteral("x"),
                                 QStringLiteral("Correct horse battery")}) {
        const auto refused = store.unlockVault(wrong);
        QVERIFY(!refused);
        QCOMPARE(refused.error(), QString::fromLatin1(sak::ai::kModelVaultWrongPassphrase));
        QVERIFY(!store.vault().isOpen());
        QVERIFY(!source->hasApiKey(QStringLiteral("xai")));
    }
    QVERIFY(store.unlockVault(kPassphrase));
}

void AiModelCredentialStoreTests::switchingModesBothWays() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = QDir(dir.path()).filePath(QStringLiteral("model_vault.sakvault"));
    auto source = std::make_shared<ModelCredentialSource>();
    ModelCredentialStore store(source, dir.path());
    QVERIFY(store.saveApiKey(vendor("deepseek"), testKey(u'd'), ModelCredentialPlace::Vault));
    QVERIFY(store.setVaultPassphrase(kPassphrase));   // on: the existing key re-encrypted
    QVERIFY(!fileBytes(path).contains(testKey(u'd').toUtf8()));
    QVERIFY(!store.setVaultPassphrase(kPassphrase));  // already on
    const auto wrong = store.removeVaultPassphrase(QStringLiteral("not the passphrase"));
    QVERIFY(!wrong);
    QCOMPARE(wrong.error(), QString::fromLatin1(sak::ai::kModelVaultWrongPassphrase));
    QCOMPARE(header(path).value(QStringLiteral("protection")).toString(),
             QStringLiteral("passphrase"));
    QVERIFY(store.removeVaultPassphrase(kPassphrase));  // off: stored plainly again
    QCOMPARE(header(path).value(QStringLiteral("protection")).toString(), QStringLiteral("none"));
    QVERIFY(fileBytes(path).contains(testKey(u'd').toUtf8()));
    auto next = std::make_shared<ModelCredentialSource>();
    ModelCredentialStore later(next, dir.path());
    QVERIFY(later.openVault());
    QVERIFY(next->credentialFor(vendor("deepseek")));
}

void AiModelCredentialStoreTests::aChangedHeaderIsRefused() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = QDir(dir.path()).filePath(QStringLiteral("model_vault.sakvault"));
    {
        auto source = std::make_shared<ModelCredentialSource>();
        ModelCredentialStore store(source, dir.path());
        QVERIFY(store.saveApiKey(vendor("zai"), testKey(u'z'), ModelCredentialPlace::Vault));
        QVERIFY(store.setVaultPassphrase(kPassphrase));
    }
    const QJsonObject original = header(path);
    // The refusal, or empty when the changed vault unlocked.
    const auto refusalWith = [&path, &original](const QString& field, const QJsonValue& value) {
        QJsonObject changed = original;
        changed.insert(field, value);
        if (!writeBytes(path, QJsonDocument(changed).toJson())) {
            return QStringLiteral("TEST: could not write the vault");
        }
        ModelCredentialVault vault(path);
        const auto unlocked = vault.unlock(kPassphrase);
        return unlocked ? QString() : unlocked.error();
    };
    // Weakened or made to hang, the header itself is refused before any key is derived.
    QVERIFY(refusalWith(QStringLiteral("iterations"), 1000).contains(QStringLiteral("iterations")));
    QVERIFY(refusalWith(QStringLiteral("iterations"), 2'000'000'000)
                .contains(QStringLiteral("iterations")));
    QVERIFY(!refusalWith(QStringLiteral("version"), 2).isEmpty());
    QVERIFY(!refusalWith(QStringLiteral("format"), QStringLiteral("other")).isEmpty());
    QVERIFY(!refusalWith(QStringLiteral("protection"), QStringLiteral("obfuscated")).isEmpty());
    QVERIFY(writeBytes(path, QJsonDocument(original).toJson()));
    ModelCredentialVault vault(path);
    QVERIFY(vault.unlock(kPassphrase));
}

void AiModelCredentialStoreTests::lockWipesTheBuffersAndTheKeys() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    auto source = std::make_shared<ModelCredentialSource>();
    ModelCredentialStore store(source, dir.path());
    QVERIFY(store.saveApiKey(vendor("openrouter"), testKey(u'o'), ModelCredentialPlace::Vault));
    QVERIFY(store.setVaultPassphrase(kPassphrase));
    // The passphrase is redacted by value while the vault is open, and forgotten after.
    QVERIFY(!sak::ai::redactSecrets(kPassphrase).contains(kPassphrase));
    QVector<QByteArray> wiped;
    ModelCredentialVault::setWipeObserverForTesting(
        [&wiped](const QByteArray& buffer) { wiped.append(buffer); });
    store.lockVault();
    ModelCredentialVault::setWipeObserverForTesting({});
    QCOMPARE(wiped.size(), qsizetype{2});
    for (const QByteArray& buffer : wiped) {
        QVERIFY(!buffer.isEmpty());
        QVERIFY(std::ranges::all_of(buffer, [](char byte) { return byte == '\0'; }));
    }
    QVERIFY(!store.vault().isOpen());
    QVERIFY(!source->hasApiKey(QStringLiteral("openrouter")));  // in memory only while open
    QCOMPARE(sak::ai::redactSecrets(kPassphrase), kPassphrase);
    QVERIFY(!store.loadRecord(QStringLiteral("openrouter"), ModelCredentialKind::ApiKey));
}

void AiModelCredentialStoreTests::resetDeletesTheVault() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    auto source = std::make_shared<ModelCredentialSource>();
    ModelCredentialStore store(source, dir.path());
    QVERIFY(store.saveApiKey(vendor("meta"), testKey(u'e'), ModelCredentialPlace::Vault));
    QVERIFY(store.setVaultPassphrase(kPassphrase));
    QVERIFY(store.resetVault());
    QVERIFY(!store.vault().exists());
    QVERIFY(!source->hasApiKey(QStringLiteral("meta")));
    QCOMPARE(store.apiKeyPlace(QStringLiteral("meta")), ModelCredentialPlace::None);
    QVERIFY(!store.unlockVault(kPassphrase));
    QVERIFY(store.saveApiKey(vendor("meta"), testKey(u'f'), ModelCredentialPlace::Vault));
}

void AiModelCredentialStoreTests::vaultIsNeverWrittenThroughAJunction() {
    QTemporaryDir dir;
    QTemporaryDir outside;
    QVERIFY(dir.isValid());
    QVERIFY(outside.isValid());
    const QString canary_name = QStringLiteral("keep.txt");
    const QByteArray canary_bytes("the canary must survive");
    QVERIFY(sak::test::createCanary(outside.path(), canary_name, canary_bytes));
    const QString credentials = QDir(dir.path()).filePath(QStringLiteral("credentials"));
    QVERIFY(sak::test::createJunction(credentials, outside.path()));
    auto source = std::make_shared<ModelCredentialSource>();
    ModelCredentialStore store(source, credentials);
    QVERIFY(!store.saveApiKey(vendor("anthropic"), testKey(u'j'), ModelCredentialPlace::Vault));
    QVERIFY(!source->hasApiKey(QStringLiteral("anthropic")));
    QCOMPARE(QDir(outside.path())
                 .entryList(QDir::Files | QDir::Hidden | QDir::Dirs | QDir::NoDotAndDotDot),
             QStringList{canary_name});
    QVERIFY(sak::test::canaryIntact(outside.path(), canary_name, canary_bytes));
}

void AiModelCredentialStoreTests::sessionKeysWriteNothing() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    auto source = std::make_shared<ModelCredentialSource>();
    ModelCredentialStore store(source, dir.path());
    QVERIFY(store.saveApiKey(vendor("meta"), testKey(u'm'), ModelCredentialPlace::Session));
    QVERIFY(
        QDir(dir.path()).entryList(QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot).isEmpty());
    QCOMPARE(store.apiKeyPlace(QStringLiteral("meta")), ModelCredentialPlace::Session);
    QVERIFY(!store.saveApiKey(vendor("meta"),
                              QStringLiteral("test-key has a space-") + QString(24, u'x'),
                              ModelCredentialPlace::Session));
    QVERIFY(
        !store.saveApiKey(vendor("meta"), QStringLiteral("short"), ModelCredentialPlace::Session));
    QVERIFY(!store.saveApiKey(vendor("meta"), testKey(u'n'), ModelCredentialPlace::None));
}

void AiModelCredentialStoreTests::aSessionKeyTakesTheSavedOneOut() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    auto source = std::make_shared<ModelCredentialSource>();
    ModelCredentialStore store(source, dir.path());
    QVERIFY(store.saveApiKey(vendor("groq"), testKey(u'q'), ModelCredentialPlace::Vault));
    QVERIFY(store.setVaultPassphrase(kPassphrase));
    // A locked vault cannot let go of its copy: refused before anything changes.
    store.lockVault();
    QVERIFY(!store.saveApiKey(vendor("groq"), testKey(u'r'), ModelCredentialPlace::Session));
    QVERIFY(!source->hasApiKey(QStringLiteral("groq")));
    QVERIFY(store.unlockVault(kPassphrase));
    QVERIFY(store.saveApiKey(vendor("groq"), testKey(u'r'), ModelCredentialPlace::Session));
    QCOMPARE(source->apiKeyPlace(QStringLiteral("groq")), ModelCredentialPlace::Session);
    const auto index = store.vault().index();
    QVERIFY(index && index->isEmpty());
}

// A key is bound to the origin its endpoint had when it was saved: a local server moved elsewhere
// is not sent the key until it is saved again.
void AiModelCredentialStoreTests::aKeyIsSentOnlyToTheOriginItWasSavedFor() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    auto source = std::make_shared<ModelCredentialSource>();
    ModelCredentialStore store(source, dir.path());
    const ModelVendorPreset& lmstudio = vendor("lmstudio");
    QVERIFY(store.saveApiKey(lmstudio, testKey(u'l'), ModelCredentialPlace::Vault));
    QVERIFY(source->credentialFor(lmstudio));
    sak::ai::ModelEndpointSettings moved;
    QVERIFY(moved.setUrl(QStringLiteral("lmstudio"), QStringLiteral("http://127.0.0.1:4321")));
    source->setEndpointSettings(moved);
    const auto refused = source->credentialFor(lmstudio);
    QVERIFY(!refused);
    QVERIFY(refused.error().contains(QStringLiteral("save the key again")));
    QVERIFY(store.saveApiKey(lmstudio, testKey(u'l'), ModelCredentialPlace::Vault));
    QVERIFY(source->credentialFor(lmstudio));
}

void AiModelCredentialStoreTests::forgetRemovesTheKey() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    auto source = std::make_shared<ModelCredentialSource>();
    ModelCredentialStore store(source, dir.path());
    QVERIFY(store.saveApiKey(vendor("deepseek"), testKey(u'd'), ModelCredentialPlace::Vault));
    QVERIFY(store.forgetApiKey(QStringLiteral("deepseek")));
    QVERIFY(!source->hasApiKey(QStringLiteral("deepseek")));
    QCOMPARE(store.apiKeyPlace(QStringLiteral("deepseek")), ModelCredentialPlace::None);
    QVERIFY(!fileBytes(store.vault().path()).contains(testKey(u'd').toUtf8()));
    QCOMPARE(sak::ai::redactSecrets(testKey(u'd')), testKey(u'd'));
}

void AiModelCredentialStoreTests::legacyKeyThatDecryptsIsMoved() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    auto source = std::make_shared<ModelCredentialSource>();
    ModelCredentialStore store(source, dir.path());
    QString error;
    QVERIFY2(CredentialStore::saveApiKeyAt(store.legacyOpenAiKeyPath(), testKey(u'k'), &error),
             qPrintable(error));
    const auto moved = store.migrateLegacyOpenAiKey(vendor("openai"));
    QVERIFY2(moved, qPrintable(moved ? QString() : moved.error()));
    // The vault has no passphrase (the default), so the notice says plainly that anyone with the
    // drive can read the moved key now, and where to set the passphrase that encrypts it (D21).
    QCOMPARE(*moved, QString::fromLatin1(sak::ai::kModelVaultLegacyKeyMovedPlain));
    const QString plain = QString::fromLatin1(sak::ai::kModelVaultLegacyKeyMovedPlain);
    QVERIFY(plain.contains(QStringLiteral("anyone with the drive can read that key")));
    QVERIFY(plain.contains(QStringLiteral("Set a passphrase in AI Accounts")));
    QVERIFY(!QFileInfo::exists(store.legacyOpenAiKeyPath()));
    QCOMPARE(source->apiKeyPlace(QStringLiteral("openai")), ModelCredentialPlace::Vault);
    QVERIFY(source->credentialFor(vendor("openai")));
    QVERIFY(fileBytes(store.vault().path()).contains(testKey(u'k').toUtf8()));
    const auto again = store.migrateLegacyOpenAiKey(vendor("openai"));
    QVERIFY(again && again->isEmpty());  // nothing left to move
}

// On another PC (DPAPI faked to fail, as for another user or PC) the 0.9.3 file is kept byte for
// byte and mentioned once a run; back on its own PC it moves and goes.
void AiModelCredentialStoreTests::legacyKeyFromAnotherPcIsKeptForItsOwnPc() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QString error;
    const QString legacy = QDir(dir.path()).filePath(QStringLiteral("openai_api_key.dpapi.json"));
    QVERIFY(CredentialStore::saveApiKeyAt(legacy, testKey(u'k'), &error));
    const QByteArray original = fileBytes(legacy);
    {
        auto source = std::make_shared<ModelCredentialSource>();
        ModelCredentialStore store(source, dir.path());
        const UserBoundApisFail another_pc;
        const auto notice = store.migrateLegacyOpenAiKey(vendor("openai"));
        QVERIFY2(notice, qPrintable(notice ? QString() : notice.error()));
        QVERIFY(notice->contains(QStringLiteral("saved on another PC")));
        const auto again = store.migrateLegacyOpenAiKey(vendor("openai"));
        QVERIFY(again && again->isEmpty());  // once per run
        QCOMPARE(fileBytes(legacy), original);
        QVERIFY(!source->hasApiKey(QStringLiteral("openai")));
        QVERIFY(!store.vault().exists());
    }
    auto source = std::make_shared<ModelCredentialSource>();
    ModelCredentialStore home(source, dir.path());
    const auto moved = home.migrateLegacyOpenAiKey(vendor("openai"));
    QVERIFY2(moved, qPrintable(moved ? QString() : moved.error()));
    QVERIFY(moved->contains(QStringLiteral("moved")));
    QVERIFY(!QFileInfo::exists(legacy));
    QVERIFY(source->credentialFor(vendor("openai")));
}

// A new OpenAI key saved in the vault while the old file is foreign wins, and the file goes once
// the vault write is read back.
void AiModelCredentialStoreTests::aNewKeyRetiresAForeignLegacyFile() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    auto source = std::make_shared<ModelCredentialSource>();
    ModelCredentialStore store(source, dir.path());
    QString error;
    QVERIFY(CredentialStore::saveApiKeyAt(store.legacyOpenAiKeyPath(), testKey(u'k'), &error));
    {
        const UserBoundApisFail another_pc;
        QVERIFY(store.migrateLegacyOpenAiKey(vendor("openai")));
    }
    QVERIFY(QFileInfo::exists(store.legacyOpenAiKeyPath()));
    // Another vendor's key leaves it alone; a new OpenAI key retires it.
    QVERIFY(store.saveApiKey(vendor("anthropic"), testKey(u'a'), ModelCredentialPlace::Vault));
    QVERIFY(QFileInfo::exists(store.legacyOpenAiKeyPath()));
    QVERIFY(store.saveApiKey(vendor("openai"), testKey(u'n'), ModelCredentialPlace::Vault));
    QVERIFY(!QFileInfo::exists(store.legacyOpenAiKeyPath()));
    const auto credential = source->credentialFor(vendor("openai"));
    QVERIFY(credential && credential->value.contains(testKey(u'n').toUtf8()));
}

void AiModelCredentialStoreTests::legacyKeyIsKeptWhenTheVaultCannotTakeIt() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    auto source = std::make_shared<ModelCredentialSource>();
    ModelCredentialStore store(source, dir.path());
    QString error;
    QVERIFY(CredentialStore::saveApiKeyAt(store.legacyOpenAiKeyPath(), testKey(u'k'), &error));
    // The vault's name is taken by a folder, so it cannot be written.
    QVERIFY(QDir().mkpath(store.vault().path()));
    const auto refused = store.migrateLegacyOpenAiKey(vendor("openai"));
    QVERIFY(!refused);
    QVERIFY(!refused.error().isEmpty());
    QVERIFY(QFileInfo::exists(store.legacyOpenAiKeyPath()));
    QVERIFY(!source->hasApiKey(QStringLiteral("openai")));
    QVERIFY(QDir().rmdir(store.vault().path()));
    // A locked vault cannot take it either; once unlocked, it can.
    QVERIFY(store.saveApiKey(vendor("gemini"), testKey(u'g'), ModelCredentialPlace::Vault));
    QVERIFY(store.setVaultPassphrase(kPassphrase));
    store.lockVault();
    QVERIFY(!store.migrateLegacyOpenAiKey(vendor("openai")));
    QVERIFY(QFileInfo::exists(store.legacyOpenAiKeyPath()));
    QVERIFY(store.unlockVault(kPassphrase));
    QVERIFY(store.migrateLegacyOpenAiKey(vendor("openai")));
    QVERIFY(!QFileInfo::exists(store.legacyOpenAiKeyPath()));
}

// Every user-facing text of ai_model_credential_store.h, one row each.
void AiModelCredentialStoreTests::everyUserFacingTextPassesRedactionUnchanged_data() {
    QTest::addColumn<QString>("text");
    QTest::newRow("kModelVaultWrongPassphrase")
        << QString::fromLatin1(sak::ai::kModelVaultWrongPassphrase);
    QTest::newRow("kModelVaultPlainWarning")
        << QString::fromLatin1(sak::ai::kModelVaultPlainWarning);
    QTest::newRow("kModelVaultLegacyKeyMovedPlain")
        << QString::fromLatin1(sak::ai::kModelVaultLegacyKeyMovedPlain);
    QTest::newRow("kModelVaultLegacyKeyMovedProtected")
        << QString::fromLatin1(sak::ai::kModelVaultLegacyKeyMovedProtected);
    QTest::newRow("kModelVaultTravelsNote") << QString::fromLatin1(sak::ai::kModelVaultTravelsNote);
}

// Each text comes out of redactSecrets as it went in. The key move's two reach the AI tab's log
// (appendLocalEvent) and the chat page's notice (handOverLegacyKeyNotice) through it, and the
// others may: whatever reads as a secret's assignment is rewritten there. The plain notice once
// said "no passphrase: anyone with the drive", and the technician would have read "no
// passphrase=[redacted] with the drive". The cases above compare the constants themselves, which
// nothing redacts, so they could not see it; this compares what redaction leaves.
void AiModelCredentialStoreTests::everyUserFacingTextPassesRedactionUnchanged() {
    QFETCH(QString, text);
    QCOMPARE(CredentialStore::redactSecrets(text), text);
}

// The same full run in a child process whose TEMP, TMP, LOCALAPPDATA, APPDATA and USERPROFILE
// name empty folders of its own (the child asserts that QDir::tempPath() and QStandardPaths' temp
// location land there too): afterwards every one of those folders is still empty -- no file or
// folder of any kind -- and the app folder holds the vault. Other processes on the PC use the real
// folders, never these. Also: no file written to the real LocalAppData or RoamingAppData during
// the run holds one of its keys (the fallback for the known-folder API, which ignores the
// environment), no Credential Manager entry and no HKCU\Software key named for S.A.K. (read only).
void AiModelCredentialStoreTests::nothingIsWrittenOutsideTheAppFolder() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    QVERIFY(QDir().mkpath(sandboxAppFolder(root.path())));
    for (const char* variable : kSandboxedVariables) {
        QVERIFY(QDir().mkpath(sandboxFolder(root.path(), variable)));
    }
    const QDateTime started = QDateTime::currentDateTimeUtc().addSecs(-kClockSlackSeconds);
    const QSet<QString> credentials = credentialManagerTargets();
    const QSet<QString> registry = sakRegistryKeys();

    QProcess child;
    child.setProcessEnvironment(sandboxEnvironment(root.path()));
    child.setProcessChannelMode(QProcess::MergedChannels);
    child.start(QCoreApplication::applicationFilePath(), QStringList());
    QVERIFY(child.waitForFinished(kChildTimeoutMs));
    const QByteArray said = child.readAll();
    QVERIFY2(child.exitStatus() == QProcess::NormalExit && child.exitCode() == 0, said.constData());

    QVERIFY(!entriesOf(sandboxAppFolder(root.path())).isEmpty());
    for (const char* variable : kSandboxedVariables) {
        const QStringList left = entriesOf(sandboxFolder(root.path(), variable));
        QVERIFY2(left.isEmpty(),
                 qPrintable(
                     QStringLiteral("%1 holds: %2")
                         .arg(QString::fromLatin1(variable), left.join(QStringLiteral("; ")))));
    }
    const KeyScan scan{cleanFolder(root.path()),
                       started,
                       {testKey(u'k'), testKey(u'a'), testKey(u'm')}};
    QSet<QString> key_files;
    for (const QString& folder :
         {knownFolder(FOLDERID_LocalAppData), knownFolder(FOLDERID_RoamingAppData)}) {
        QVERIFY(!folder.isEmpty());
        collectKeyFiles(cleanFolder(folder), kSnapshotDepth, scan, &key_files);
    }
    QVERIFY2(key_files.isEmpty(),
             qPrintable(QStringList(key_files.values()).join(QStringLiteral("; "))));
    QVERIFY(credentialManagerTargets() == credentials);
    QVERIFY(sakRegistryKeys() == registry);
}

int main(int argc, char* argv[]) {
    QCoreApplication application(argc, argv);
    const QString sandbox = qEnvironmentVariable(kSandboxRootVariable);
    if (!sandbox.isEmpty()) {
        return runSandboxedScenario(sandbox);
    }
    AiModelCredentialStoreTests tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "test_ai_model_credential_store.moc"
