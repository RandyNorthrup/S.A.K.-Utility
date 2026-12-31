// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/ai_model_credential_store.h"

#include "sak/ai/ai_credential_store.h"
#include "sak/ai/ai_paths.h"
#include "sak/ai/ai_secret_redaction.h"
#include "sak/encryption.h"
#include "sak/secure_memory.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QScopeGuard>

#include <algorithm>
#include <array>
#include <utility>

namespace sak::ai {

namespace {

constexpr QLatin1StringView kVaultFormat("sak-model-vault");
constexpr QLatin1StringView kProtectionNone("none");
constexpr QLatin1StringView kProtectionPassphrase("passphrase");
constexpr QLatin1StringView kVaultKdf("pbkdf2-hmac-sha256");
constexpr QLatin1StringView kVaultCipher("aes-256-cbc-hmac-sha256");
constexpr QLatin1StringView kVaultFileName("model_vault.sakvault");
constexpr QLatin1StringView kLegacyOpenAiFileName("openai_api_key.dpapi.json");
constexpr QLatin1StringView kOpenAiVendor("openai");
/// A vendor id that is safe as a record name.
constexpr QLatin1StringView kVendorIdPattern("^[a-z0-9][a-z0-9-]{0,63}$");
constexpr char16_t kFirstPrintable = 0x21;  // a key holds no space and no control character
constexpr char16_t kAsciiDelete = 0x7F;
constexpr QLatin1StringView kVaultLocked(
    "The key vault is locked; unlock it with its passphrase first");

#ifdef SAK_AI_TEST_HOOKS
std::function<void(const QByteArray&)> g_vault_wipe_observer;
#endif  // SAK_AI_TEST_HOOKS

struct KindName {
    ModelCredentialKind kind;
    const char* name;
};

constexpr std::array<KindName, 4> kKindNames{
    {
        {
            .kind = ModelCredentialKind::ApiKey,
            .name = "api_key",
        },
        {
            .kind = ModelCredentialKind::OAuth,
            .name = "oauth",
        },
        {
            .kind = ModelCredentialKind::Registration,
            .name = "registration",
        },
        {
            .kind = ModelCredentialKind::HostId,
            .name = "host_id",
        },
    },
};

bool isVendorId(const QString& vendor_id) {
    static const QRegularExpression kPattern{QString(kVendorIdPattern)};
    return kPattern.match(vendor_id).hasMatch();
}

void wipe(QByteArray* bytes) {
    if (!bytes->isEmpty()) {
        bytes->detach();
        sak::secure_wiper::wipe(bytes->data(), static_cast<std::size_t>(bytes->size()));
    }
}

void wipe(QString* text) {
    if (!text->isEmpty()) {
        text->detach();
        sak::secure_wiper::wipe(text->data(),
                                static_cast<std::size_t>(text->size()) * sizeof(QChar));
    }
}

/// A key as a request header can carry it: printable, no spaces, no control characters.
bool isCleanKey(const QString& key) {
    return ModelCredentialSource::isUsableApiKey(key) && std::ranges::all_of(key, [](QChar ch) {
               return ch.unicode() >= kFirstPrintable && ch.unicode() != kAsciiDelete;
           });
}

/// Why @p key cannot be saved in @p place; empty when it can.
QString saveRefusal(const QString& key, ModelCredentialPlace place) {
    if (!isCleanKey(key)) {
        return QStringLiteral(
            "That is not an API key: it is too short or holds a space or a control character");
    }
    if (place != ModelCredentialPlace::Vault && place != ModelCredentialPlace::Session) {
        return QStringLiteral("A key is kept in the vault or for this session");
    }
    return {};
}

QJsonObject recordEntry(const QString& vendor_id, ModelCredentialKind kind) {
    return {
        {QStringLiteral("vendor"), vendor_id},
        {QStringLiteral("kind"), modelCredentialKindName(kind)},
    };
}

bool entryIs(const QJsonObject& entry, const QString& vendor_id, ModelCredentialKind kind) {
    return entry.value(QStringLiteral("vendor")).toString() == vendor_id &&
           entry.value(QStringLiteral("kind")).toString() == modelCredentialKindName(kind);
}

QJsonObject emptyDocument() {
    return {
        {QStringLiteral("version"), kModelVaultFormatVersion},
        {QStringLiteral("records"), QJsonArray()},
    };
}

/// The index of @p document: each record's vendor and kind, nothing secret.
QJsonArray indexOf(const QJsonObject& document) {
    QJsonArray index;
    for (const QJsonValue value : document.value(QStringLiteral("records")).toArray()) {
        const QJsonObject entry = value.toObject();
        index.append(QJsonObject{
            {QStringLiteral("vendor"), entry.value(QStringLiteral("vendor"))},
            {QStringLiteral("kind"), entry.value(QStringLiteral("kind"))},
        });
    }
    return index;
}

QJsonArray withoutRecord(const QJsonObject& document,
                         const QString& vendor_id,
                         ModelCredentialKind kind) {
    QJsonArray records;
    for (const QJsonValue value : document.value(QStringLiteral("records")).toArray()) {
        if (!entryIs(value.toObject(), vendor_id, kind)) {
            records.append(value);
        }
    }
    return records;
}

// ======================================================================================
// The vault file
// ======================================================================================

struct VaultFile {
    bool protected_by_passphrase{false};
    int iterations{0};
    QByteArray ciphertext;
    /// A plain vault's records (the whole document); a protected one's index.
    QJsonArray records;
};

std::expected<void, QString> parseProtectedHeader(const QJsonObject& root, VaultFile* file) {
    if (root.value(QStringLiteral("kdf")).toString() != kVaultKdf ||
        root.value(QStringLiteral("cipher")).toString() != kVaultCipher) {
        return std::unexpected(QStringLiteral("The vault's cipher is not one this S.A.K. reads"));
    }
    file->iterations = root.value(QStringLiteral("iterations")).toInt(-1);
    if (file->iterations < kModelVaultPbkdf2Iterations ||
        file->iterations > kModelVaultMaxPbkdf2Iterations) {
        return std::unexpected(QStringLiteral("The vault's header asks for %1 PBKDF2 iterations")
                                   .arg(file->iterations));
    }
    const auto decoded = QByteArray::fromBase64Encoding(
        root.value(QStringLiteral("ciphertext")).toString().toLatin1(),
        QByteArray::Base64Encoding | QByteArray::AbortOnBase64DecodingErrors);
    if (!decoded || decoded.decoded.isEmpty()) {
        return std::unexpected(QStringLiteral("The vault's ciphertext is damaged"));
    }
    file->ciphertext = decoded.decoded;
    return {};
}

std::expected<VaultFile, QString> parseVaultFile(const QByteArray& bytes) {
    const QJsonObject root = QJsonDocument::fromJson(bytes).object();
    if (root.value(QStringLiteral("format")).toString() != kVaultFormat) {
        return std::unexpected(QStringLiteral("The file is not an S.A.K. key vault"));
    }
    if (root.value(QStringLiteral("version")).toInt(-1) != kModelVaultFormatVersion) {
        return std::unexpected(QStringLiteral("The vault's format is not one this S.A.K. reads"));
    }
    VaultFile file;
    file.records = root.value(QStringLiteral("records")).toArray();
    const QString protection = root.value(QStringLiteral("protection")).toString();
    if (protection == kProtectionNone) {
        return file;
    }
    if (protection != kProtectionPassphrase) {
        return std::unexpected(
            QStringLiteral("The vault's protection is not one this S.A.K. reads"));
    }
    file.protected_by_passphrase = true;
    if (auto header = parseProtectedHeader(root, &file); !header) {
        return std::unexpected(header.error());
    }
    return file;
}

std::expected<std::optional<VaultFile>, QString> readVaultFile(const QString& path) {
    auto bytes = CredentialStore::readCredentialFile(path, kModelVaultMaxBytes);
    if (!bytes) {
        return std::unexpected(bytes.error());
    }
    if (!bytes->has_value()) {
        return std::optional<VaultFile>{};
    }
    auto file = parseVaultFile(**bytes);
    wipe(&**bytes);
    if (!file) {
        return std::unexpected(file.error());
    }
    return std::optional<VaultFile>(std::move(*file));
}

/// The document a vault file holds: a plain file's records, or the protected file decrypted with
/// @p passphrase (a wrong one, or a changed file, fails the same tag check and is told no more).
std::expected<QByteArray, QString> documentOf(const VaultFile& file, const QString& passphrase) {
    if (!file.protected_by_passphrase) {
        QJsonObject document = emptyDocument();
        document.insert(QStringLiteral("records"), file.records);
        return QJsonDocument(document).toJson(QJsonDocument::Compact);
    }
    sak::EncryptionParams params;
    params.iterations = file.iterations;
    auto plaintext = sak::decryptData(file.ciphertext, passphrase, params);
    if (!plaintext) {
        return std::unexpected(QString::fromLatin1(kModelVaultWrongPassphrase));
    }
    if (QJsonDocument::fromJson(*plaintext).object().value(QStringLiteral("version")).toInt(-1) !=
        kModelVaultFormatVersion) {
        wipe(&*plaintext);
        return std::unexpected(QStringLiteral("The vault opened but its contents are damaged"));
    }
    return std::move(*plaintext);
}

/// The file's bytes for @p document: plain, or encrypted under @p passphrase.
std::expected<QByteArray, QString> fileBytesFor(const QJsonObject& document,
                                                const QByteArray& passphrase) {
    QJsonObject root{
        {QStringLiteral("format"), QString(kVaultFormat)},
        {QStringLiteral("version"), kModelVaultFormatVersion},
    };
    if (passphrase.isEmpty()) {
        root.insert(QStringLiteral("protection"), QString(kProtectionNone));
        root.insert(QStringLiteral("records"), document.value(QStringLiteral("records")));
        return QJsonDocument(root).toJson(QJsonDocument::Indented);
    }
    QByteArray plaintext = QJsonDocument(document).toJson(QJsonDocument::Compact);
    QString secret = QString::fromUtf8(passphrase);
    const auto cleanup = qScopeGuard([&plaintext, &secret] {
        wipe(&plaintext);
        wipe(&secret);
    });
    sak::EncryptionParams params;
    params.iterations = kModelVaultPbkdf2Iterations;
    const auto ciphertext = sak::encryptData(plaintext, secret, params);
    if (!ciphertext) {
        return std::unexpected(QStringLiteral("The vault could not be encrypted"));
    }
    root.insert(QStringLiteral("protection"), QString(kProtectionPassphrase));
    root.insert(QStringLiteral("kdf"), QString(kVaultKdf));
    root.insert(QStringLiteral("iterations"), kModelVaultPbkdf2Iterations);
    root.insert(QStringLiteral("cipher"), QString(kVaultCipher));
    root.insert(QStringLiteral("records"), indexOf(document));
    root.insert(QStringLiteral("ciphertext"), QString::fromLatin1(ciphertext->toBase64()));
    return QJsonDocument(root).toJson(QJsonDocument::Indented);
}

}  // namespace

QString modelCredentialKindName(ModelCredentialKind kind) {
    for (const KindName& entry : kKindNames) {
        if (entry.kind == kind) {
            return QString::fromLatin1(entry.name);
        }
    }
    return {};
}

std::optional<ModelCredentialKind> modelCredentialKindFromName(const QString& name) {
    for (const KindName& entry : kKindNames) {
        if (name == QLatin1String(entry.name)) {
            return entry.kind;
        }
    }
    return std::nullopt;
}

// ======================================================================================
// ModelCredentialVault
// ======================================================================================

ModelCredentialVault::ModelCredentialVault(QString path) : m_path(std::move(path)) {}

ModelCredentialVault::~ModelCredentialVault() {
    lock();
}

QString ModelCredentialVault::defaultPath() {
    return QDir(credentialDirectory()).filePath(QString(kVaultFileName));
}

bool ModelCredentialVault::exists() const {
    return QFileInfo::exists(m_path);
}

std::expected<bool, QString> ModelCredentialVault::isProtected() const {
    const auto file = readVaultFile(m_path);
    if (!file) {
        return std::unexpected(file.error());
    }
    return file->has_value() && (*file)->protected_by_passphrase;
}

bool ModelCredentialVault::isOpen() const {
    const QMutexLocker locker(&m_mutex);
    return m_open;
}

bool ModelCredentialVault::hasPassphrase() const {
    const QMutexLocker locker(&m_mutex);
    return m_open && !m_passphrase.isEmpty();
}

std::expected<void, QString> ModelCredentialVault::open() {
    const auto file = readVaultFile(m_path);
    if (!file) {
        return std::unexpected(file.error());
    }
    if (file->has_value() && (*file)->protected_by_passphrase) {
        return std::unexpected(QString(kVaultLocked));
    }
    QByteArray document = file->has_value()
                              ? *documentOf(**file, QString())
                              : QJsonDocument(emptyDocument()).toJson(QJsonDocument::Compact);
    const QMutexLocker locker(&m_mutex);
    wipeLocked();
    m_plaintext = std::move(document);
    m_open = true;
    return {};
}

std::expected<void, QString> ModelCredentialVault::unlock(const QString& passphrase) {
    const auto file = readVaultFile(m_path);
    if (!file) {
        return std::unexpected(file.error());
    }
    if (!file->has_value() || !(*file)->protected_by_passphrase) {
        return std::unexpected(QStringLiteral("The key vault has no passphrase to unlock"));
    }
    auto document = documentOf(**file, passphrase);
    if (!document) {
        return std::unexpected(document.error());
    }
    const QMutexLocker locker(&m_mutex);
    wipeLocked();
    m_plaintext = std::move(*document);
    m_passphrase = passphrase.toUtf8();
    m_open = true;
    registerSecretValue(passphrase);
    return {};
}

void ModelCredentialVault::lock() {
    const QMutexLocker locker(&m_mutex);
    wipeLocked();
}

std::expected<void, QString> ModelCredentialVault::reset() {
    const QMutexLocker locker(&m_mutex);
    wipeLocked();
    return CredentialStore::removeCredentialFile(m_path);
}

std::expected<void, QString> ModelCredentialVault::protect(const QString& passphrase) {
    if (passphrase.size() < kModelVaultMinPassphraseChars) {
        return std::unexpected(QStringLiteral("The vault passphrase must be at least %1 characters")
                                   .arg(kModelVaultMinPassphraseChars));
    }
    const QMutexLocker locker(&m_mutex);
    if (!m_open) {
        return std::unexpected(QString(kVaultLocked));
    }
    if (!m_passphrase.isEmpty()) {
        return std::unexpected(QStringLiteral("The key vault already has a passphrase"));
    }
    const QByteArray secret = passphrase.toUtf8();
    if (auto saved = saveLocked(documentLocked(), secret); !saved) {
        return saved;
    }
    m_passphrase = secret;
    registerSecretValue(passphrase);
    return {};
}

std::expected<void, QString> ModelCredentialVault::unprotect(const QString& passphrase) {
    const auto file = readVaultFile(m_path);
    if (!file) {
        return std::unexpected(file.error());
    }
    if (!file->has_value() || !(*file)->protected_by_passphrase) {
        return std::unexpected(QStringLiteral("The key vault has no passphrase to remove"));
    }
    auto document = documentOf(**file, passphrase);
    if (!document) {
        return std::unexpected(document.error());
    }
    const QMutexLocker locker(&m_mutex);
    wipeLocked();
    m_plaintext = std::move(*document);
    m_open = true;
    return saveLocked(documentLocked(), QByteArray());
}

std::expected<QVector<std::pair<QString, ModelCredentialKind>>, QString>
ModelCredentialVault::index() const {
    QJsonArray entries;
    bool open = false;
    {
        const QMutexLocker locker(&m_mutex);
        open = m_open;
        if (open) {
            entries = indexOf(documentLocked());
        }
    }
    if (!open) {
        const auto file = readVaultFile(m_path);
        if (!file) {
            return std::unexpected(file.error());
        }
        entries = file->has_value() ? (*file)->records : QJsonArray();
    }
    QVector<std::pair<QString, ModelCredentialKind>> out;
    for (const QJsonValue value : entries) {
        const QJsonObject entry = value.toObject();
        const auto kind =
            modelCredentialKindFromName(entry.value(QStringLiteral("kind")).toString());
        if (kind.has_value()) {
            out.append({entry.value(QStringLiteral("vendor")).toString(), *kind});
        }
    }
    return out;
}

std::expected<std::optional<QJsonObject>, QString> ModelCredentialVault::record(
    const QString& vendor_id, ModelCredentialKind kind) const {
    const QMutexLocker locker(&m_mutex);
    if (!m_open) {
        return std::unexpected(QString(kVaultLocked));
    }
    for (const QJsonValue value : documentLocked().value(QStringLiteral("records")).toArray()) {
        const QJsonObject entry = value.toObject();
        if (entryIs(entry, vendor_id, kind)) {
            return std::optional<QJsonObject>(entry.value(QStringLiteral("fields")).toObject());
        }
    }
    return std::optional<QJsonObject>{};
}

std::expected<void, QString> ModelCredentialVault::putRecord(const QString& vendor_id,
                                                             ModelCredentialKind kind,
                                                             const QJsonObject& fields) {
    const QMutexLocker locker(&m_mutex);
    if (!m_open) {
        return std::unexpected(QString(kVaultLocked));
    }
    QJsonObject document = documentLocked();
    QJsonArray records = withoutRecord(document, vendor_id, kind);
    QJsonObject entry = recordEntry(vendor_id, kind);
    entry.insert(QStringLiteral("fields"), fields);
    records.append(entry);
    document.insert(QStringLiteral("records"), records);
    return saveLocked(document, m_passphrase);
}

std::expected<void, QString> ModelCredentialVault::removeRecord(const QString& vendor_id,
                                                                ModelCredentialKind kind) {
    const QMutexLocker locker(&m_mutex);
    if (!m_open) {
        return std::unexpected(QString(kVaultLocked));
    }
    QJsonObject document = documentLocked();
    document.insert(QStringLiteral("records"), withoutRecord(document, vendor_id, kind));
    return saveLocked(document, m_passphrase);
}

std::expected<void, QString> ModelCredentialVault::confirmOnDisk(const QString& vendor_id,
                                                                 ModelCredentialKind kind,
                                                                 const QJsonObject& fields) const {
    QString passphrase;
    {
        const QMutexLocker locker(&m_mutex);
        passphrase = QString::fromUtf8(m_passphrase);
    }
    const auto cleanup = qScopeGuard([&passphrase] { wipe(&passphrase); });
    const auto file = readVaultFile(m_path);
    if (!file || !file->has_value()) {
        return std::unexpected(QStringLiteral("The key vault could not be read back"));
    }
    auto document = documentOf(**file, passphrase);
    if (!document) {
        return std::unexpected(QStringLiteral("The key vault could not be read back"));
    }
    const QJsonObject root = QJsonDocument::fromJson(*document).object();
    wipe(&*document);
    for (const QJsonValue value : root.value(QStringLiteral("records")).toArray()) {
        const QJsonObject entry = value.toObject();
        if (entryIs(entry, vendor_id, kind) &&
            entry.value(QStringLiteral("fields")).toObject() == fields) {
            return {};
        }
    }
    return std::unexpected(QStringLiteral("The key vault read back without the saved record"));
}

QJsonObject ModelCredentialVault::documentLocked() const {
    return QJsonDocument::fromJson(m_plaintext).object();
}

std::expected<void, QString> ModelCredentialVault::saveLocked(const QJsonObject& document,
                                                              const QByteArray& passphrase) {
    auto bytes = fileBytesFor(document, passphrase);
    if (!bytes) {
        return std::unexpected(bytes.error());
    }
    const auto written = CredentialStore::writeCredentialFile(m_path, *bytes);
    wipe(&*bytes);
    if (!written) {
        return written;
    }
    wipe(&m_plaintext);
    m_plaintext = QJsonDocument(document).toJson(QJsonDocument::Compact);
    return {};
}

void ModelCredentialVault::wipeLocked() {
    if (!m_passphrase.isEmpty()) {
        QString passphrase = QString::fromUtf8(m_passphrase);
        forgetSecretValue(passphrase);
        wipe(&passphrase);
    }
    wipe(&m_plaintext);
    wipe(&m_passphrase);
#ifdef SAK_AI_TEST_HOOKS
    if (g_vault_wipe_observer) {
        g_vault_wipe_observer(m_plaintext);
        g_vault_wipe_observer(m_passphrase);
    }
#endif  // SAK_AI_TEST_HOOKS
    m_plaintext.clear();
    m_passphrase.clear();
    m_open = false;
}

#ifdef SAK_AI_TEST_HOOKS
void ModelCredentialVault::setWipeObserverForTesting(
    std::function<void(const QByteArray&)> observer) {
    g_vault_wipe_observer = std::move(observer);
}
#endif  // SAK_AI_TEST_HOOKS

// ======================================================================================
// ModelCredentialStore
// ======================================================================================

ModelCredentialStore::ModelCredentialStore(std::shared_ptr<ModelCredentialSource> source,
                                           QString directory)
    : m_source(std::move(source))
    , m_directory(directory.isEmpty() ? credentialDirectory() : std::move(directory))
    , m_vault(QDir(m_directory).filePath(QString(kVaultFileName))) {
    Q_ASSERT(m_source);
}

ModelCredentialStore::~ModelCredentialStore() {
    lockVault();
}

QString ModelCredentialStore::legacyOpenAiKeyPath() const {
    return QDir(m_directory).filePath(QString(kLegacyOpenAiFileName));
}

ModelCredentialPlace ModelCredentialStore::apiKeyPlace(const QString& vendor_id) const {
    const ModelCredentialPlace loaded = m_source->apiKeyPlace(vendor_id);
    if (loaded != ModelCredentialPlace::None) {
        return loaded;
    }
    const auto index = m_vault.index();
    return index && index->contains(std::pair{vendor_id, ModelCredentialKind::ApiKey})
               ? ModelCredentialPlace::Vault
               : ModelCredentialPlace::None;
}

std::expected<void, QString> ModelCredentialStore::ensureVaultOpen() {
    if (m_vault.isOpen()) {
        return {};
    }
    return m_vault.open();  // a protected vault refuses: it must be unlocked
}

std::expected<void, QString> ModelCredentialStore::saveRecord(const QString& vendor_id,
                                                              ModelCredentialKind kind,
                                                              const QJsonObject& fields) {
    if (!isVendorId(vendor_id)) {
        return std::unexpected(QStringLiteral("\"%1\" is not a vendor id").arg(vendor_id));
    }
    if (auto opened = ensureVaultOpen(); !opened) {
        return opened;
    }
    return m_vault.putRecord(vendor_id, kind, fields);
}

std::expected<std::optional<QJsonObject>, QString> ModelCredentialStore::loadRecord(
    const QString& vendor_id, ModelCredentialKind kind) const {
    return m_vault.record(vendor_id, kind);
}

std::expected<void, QString> ModelCredentialStore::saveApiKey(const ModelVendorPreset& vendor,
                                                              const QString& api_key,
                                                              ModelCredentialPlace place) {
    const QString key = api_key.trimmed();
    if (const QString refused = saveRefusal(key, place); !refused.isEmpty()) {
        return std::unexpected(refused);
    }
    const std::expected<QString, QString> origin = m_source->resolvedOrigin(vendor);
    if (!origin) {
        return std::unexpected(origin.error());
    }
    // The vault is opened (or refuses, locked) before anything changes, whichever place the key
    // goes to: a session key takes a saved one out of the vault, and writes nothing otherwise.
    if (auto opened = ensureVaultOpen(); !opened) {
        return opened;
    }
    if (place == ModelCredentialPlace::Vault) {
        const QJsonObject fields{{QStringLiteral("key"), key}, {QStringLiteral("origin"), *origin}};
        if (auto saved = m_vault.putRecord(vendor.id, ModelCredentialKind::ApiKey, fields);
            !saved) {
            return saved;
        }
        if (auto superseded = retireLegacyKey(vendor.id, fields); !superseded) {
            return superseded;
        }
    } else if (auto removed = removeSavedKey(vendor.id); !removed) {
        return removed;
    }
    if (!m_source->setApiKey(vendor.id, key, place, *origin)) {
        return std::unexpected(QStringLiteral("The %1 key could not be loaded").arg(vendor.label));
    }
    return {};
}

std::expected<void, QString> ModelCredentialStore::forgetApiKey(const QString& vendor_id) {
    if (!isVendorId(vendor_id)) {
        return std::unexpected(QStringLiteral("\"%1\" is not a vendor id").arg(vendor_id));
    }
    m_source->clear(vendor_id);
    if (auto opened = ensureVaultOpen(); !opened) {
        return opened;
    }
    return removeSavedKey(vendor_id);
}

std::expected<void, QString> ModelCredentialStore::retireLegacyKey(
    const QString& vendor_id, const QJsonObject& fields) const {
    // A new OpenAI key in the vault wins over S.A.K. 0.9.3's file (D15): the file goes once the
    // vault write is read back, never before.
    if (vendor_id != kOpenAiVendor || !QFileInfo::exists(legacyOpenAiKeyPath())) {
        return {};
    }
    if (auto confirmed = m_vault.confirmOnDisk(vendor_id, ModelCredentialKind::ApiKey, fields);
        !confirmed) {
        return confirmed;
    }
    return CredentialStore::removeCredentialFile(legacyOpenAiKeyPath());
}

std::expected<void, QString> ModelCredentialStore::removeSavedKey(const QString& vendor_id) {
    const auto index = m_vault.index();
    if (!index) {
        return std::unexpected(index.error());
    }
    if (!index->contains(std::pair{vendor_id, ModelCredentialKind::ApiKey})) {
        return {};  // nothing saved, so nothing is written
    }
    return m_vault.removeRecord(vendor_id, ModelCredentialKind::ApiKey);
}

std::expected<void, QString> ModelCredentialStore::loadVaultKeys() {
    const auto index = m_vault.index();
    if (!index) {
        return std::unexpected(index.error());
    }
    QStringList unusable;
    for (const auto& [vendor_id, kind] : *index) {
        if (kind != ModelCredentialKind::ApiKey) {
            continue;
        }
        const auto record = m_vault.record(vendor_id, kind);
        const QJsonObject fields = record && record->has_value() ? **record : QJsonObject();
        const QString key = fields.value(QStringLiteral("key")).toString();
        if (!isCleanKey(key) ||
            !m_source->setApiKey(vendor_id,
                                 key,
                                 ModelCredentialPlace::Vault,
                                 fields.value(QStringLiteral("origin")).toString())) {
            unusable.append(vendor_id);
        }
    }
    if (!unusable.isEmpty()) {
        return std::unexpected(QStringLiteral("The key vault's keys for %1 are not usable")
                                   .arg(unusable.join(QStringLiteral(", "))));
    }
    return {};
}

std::expected<void, QString> ModelCredentialStore::openVault() {
    const auto is_protected = m_vault.isProtected();
    if (!is_protected) {
        return std::unexpected(is_protected.error());
    }
    if (*is_protected) {
        return {};  // unlocked the first time AI needs it (unlockVault)
    }
    if (auto opened = m_vault.open(); !opened) {
        return opened;
    }
    return loadVaultKeys();
}

std::expected<void, QString> ModelCredentialStore::unlockVault(const QString& passphrase) {
    if (auto unlocked = m_vault.unlock(passphrase); !unlocked) {
        return unlocked;
    }
    return loadVaultKeys();
}

void ModelCredentialStore::clearVaultKeys() {
    for (const QString& vendor_id : m_source->vendorsWithKeysIn(ModelCredentialPlace::Vault)) {
        m_source->clear(vendor_id);
    }
    // The sign-in tokens came from the vault too (they are kept nowhere else, D15).
    m_source->clearSignInTokens();
}

void ModelCredentialStore::lockVault() {
    clearVaultKeys();
    m_vault.lock();
}

std::expected<void, QString> ModelCredentialStore::resetVault() {
    clearVaultKeys();
    return m_vault.reset();
}

std::expected<void, QString> ModelCredentialStore::setVaultPassphrase(const QString& passphrase) {
    if (auto opened = ensureVaultOpen(); !opened) {
        return opened;
    }
    return m_vault.protect(passphrase);
}

std::expected<void, QString> ModelCredentialStore::removeVaultPassphrase(
    const QString& passphrase) {
    return m_vault.unprotect(passphrase);
}

std::expected<QString, QString> ModelCredentialStore::migrateLegacyOpenAiKey(
    const ModelVendorPreset& openai) {
    const QString path = legacyOpenAiKeyPath();
    const CredentialStore::LegacyApiKey legacy = CredentialStore::readLegacyApiKey(path);
    using State = CredentialStore::LegacyApiKey::State;
    if (legacy.state == State::Missing) {
        return QString();
    }
    if (legacy.state == State::Unusable) {
        return std::unexpected(
            QStringLiteral("The OpenAI key file S.A.K. 0.9.3 saved (%1) was kept, not moved: %2")
                .arg(QString(kLegacyOpenAiFileName), legacy.error));
    }
    if (legacy.state == State::Foreign) {
        // The file stays on the drive as it is: it moves the next time S.A.K. runs where it
        // decrypts, or goes once a new OpenAI key is saved in the vault. Said once per run.
        if (std::exchange(m_foreign_legacy_noticed, true)) {
            return QString();
        }
        return QStringLiteral(
            "The OpenAI key S.A.K. 0.9.3 saved was saved on another PC or for another Windows "
            "user and cannot be read here; it is kept for that PC, or enter a key to use here.");
    }
    const QString origin = openai.origin_url;
    const QJsonObject fields{
        {QStringLiteral("key"), legacy.key},
        {QStringLiteral("origin"), origin},
    };
    if (auto saved = saveRecord(QString(kOpenAiVendor), ModelCredentialKind::ApiKey, fields);
        !saved) {
        return std::unexpected(
            QStringLiteral("The OpenAI key S.A.K. 0.9.3 saved was kept in its old file: %1")
                .arg(saved.error()));
    }
    if (auto retired = retireLegacyKey(QString(kOpenAiVendor), fields); !retired) {
        return std::unexpected(
            QStringLiteral("The OpenAI key S.A.K. 0.9.3 saved was kept in its old file: %1")
                .arg(retired.error()));
    }
    (void)m_source->setApiKey(
        QString(kOpenAiVendor), legacy.key, ModelCredentialPlace::Vault, origin);
    // Said plainly (D21): with no passphrase the moved key is now readable by anyone with the
    // drive; with one, the passphrase protects it.
    if (m_vault.hasPassphrase()) {
        return QString::fromLatin1(kModelVaultLegacyKeyMovedProtected);
    }
    return QString::fromLatin1(kModelVaultLegacyKeyMovedPlain);
}

}  // namespace sak::ai
