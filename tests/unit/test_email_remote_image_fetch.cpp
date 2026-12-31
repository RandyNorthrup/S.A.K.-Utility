// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_email_remote_image_fetch.cpp
/// @brief The Images switch's fetch: public addresses only (after resolution, on every redirect),
///        pinned to the checked address with the real host's name, at most three redirects, no
///        cookies or credentials, capped while streaming, timed, and only real images kept.
///
/// Every request goes to a scripted server on 127.0.0.1. The test resolver maps test host names to
/// fixed answers, and the address rule is the product's isPublicAddress plus exactly 127.0.0.1, so
/// the product rule is what refuses every other answer. Nothing reaches the internet.

#include "sak/email_remote_image_fetch.h"

#include <QApplication>
#include <QAuthenticator>
#include <QBuffer>
#include <QElapsedTimer>
#include <QFutureWatcher>
#include <QImage>
#include <QNetworkCookie>
#include <QNetworkCookieJar>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QSslKey>
#include <QSslServer>
#include <QSslSocket>
#include <QtConcurrent/QtConcurrentRun>
#include <QTcpServer>
#include <QTcpSocket>
#include <QtTest/QtTest>

#include <algorithm>
#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <string>

#include <windows.h>

#include <ncrypt.h>
#include <wincrypt.h>

namespace {

using sak::email_remote::RemoteImageFetcher;
using sak::email_remote::RemoteImageFetchHooks;

// Ordinary cases are given room: under a full parallel run a fetch that should succeed must not
// be cut short by its own limits. Only the two slow cases below set tight limits on purpose.
constexpr int kWaitMs = 45'000;
constexpr int kTestTransferTimeoutMs = 20'000;
constexpr int kTestImageTimeoutMs = 30'000;
constexpr int kSlowTransferTimeoutMs = 500;
constexpr int kSlowImageTimeoutMs = 1500;
constexpr int kLongTransferTimeoutMs = 60'000;
constexpr int kLongImageTimeoutMs = 60'000;
// A short limit must end the fetch well before the 60 s one could; loose enough for a loaded PC.
constexpr int kGaveUpWithinMs = 15'000;
constexpr qsizetype kOversizeBytes = 600 * qsizetype{1024};
constexpr int kIdentityTimeoutMs = 30'000;

QByteArray pngBytes() {
    QImage image(8, 8, QImage::Format_RGB32);
    image.fill(Qt::blue);
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    return bytes;
}

/// One request the server read.
struct SeenRequest {
    QByteArray path;
    QHash<QByteArray, QByteArray> headers;  ///< lower-case names
};

/// A scripted HTTP/1.1 server on 127.0.0.1 (plain, or TLS through a QSslServer).
class ScriptedServer : public QObject {
public:
    using Route = std::function<void(QTcpSocket*)>;

    explicit ScriptedServer(std::unique_ptr<QTcpServer> server) : m_server(std::move(server)) {
        connect(m_server.get(), &QTcpServer::pendingConnectionAvailable, this, [this] {
            while (QTcpSocket* socket = m_server->nextPendingConnection()) {
                ++connections;
                socket->setParent(this);
                connect(socket, &QTcpSocket::readyRead, this, [this, socket] { onRead(socket); });
            }
        });
        QVERIFY(m_server->listen(QHostAddress::LocalHost));
    }

    [[nodiscard]] quint16 port() const { return m_server->serverPort(); }

    QHash<QByteArray, Route> routes;
    QList<SeenRequest> requests;
    int connections{0};

    static void respond(QTcpSocket* socket,
                        const QByteArray& status,
                        const QList<QByteArray>& headers,
                        const QByteArray& body,
                        bool declare_length = true) {
        QByteArray out = "HTTP/1.1 " + status + "\r\n";
        for (const QByteArray& header : headers) {
            out += header + "\r\n";
        }
        if (declare_length) {
            out += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
        }
        out += "Connection: close\r\n\r\n" + body;
        socket->write(out);
        connect(socket, &QTcpSocket::bytesWritten, socket, [socket] {
            if (socket->bytesToWrite() == 0) {
                socket->disconnectFromHost();
            }
        });
    }

private:
    void onRead(QTcpSocket* socket) {
        QByteArray& buffer = m_buffers[socket];
        buffer += socket->readAll();
        const qsizetype end = buffer.indexOf("\r\n\r\n");
        if (end < 0) {
            return;
        }
        const QList<QByteArray> lines = buffer.left(end).split('\n');
        buffer.clear();
        SeenRequest request;
        const QList<QByteArray> first = lines.value(0).trimmed().split(' ');
        request.path = first.value(1);
        for (qsizetype i = 1; i < lines.size(); ++i) {
            const qsizetype colon = lines[i].indexOf(':');
            if (colon > 0) {
                request.headers.insert(lines[i].left(colon).trimmed().toLower(),
                                       lines[i].mid(colon + 1).trimmed());
            }
        }
        requests.append(request);
        const Route route = routes.value(request.path);
        if (route) {
            route(socket);
        } else {
            respond(socket, "404 Not Found", {}, "missing");
        }
    }

    std::unique_ptr<QTcpServer> m_server;
    QHash<QTcpSocket*, QByteArray> m_buffers;
};

/// Test host names and what they resolve to.
QList<QHostAddress> answersFor(const QString& host) {
    if (host == QLatin1String("img.test") || host == QLatin1String("other.test")) {
        return {QHostAddress(QHostAddress::LocalHost)};
    }
    if (host == QLatin1String("internal.test")) {
        return {QHostAddress(QStringLiteral("192.168.1.1"))};
    }
    if (host == QLatin1String("mixed.test")) {
        return {QHostAddress(QStringLiteral("127.0.0.1")),
                QHostAddress(QStringLiteral("10.0.0.5"))};
    }
    if (host == QLatin1String("mapped.test")) {
        // CGNAT inside IPv6: only normalizing it to IPv4 lets the CGNAT range refuse it (Qt's own
        // private-range check already sees 10/8 through IPv6).
        return {QHostAddress(QStringLiteral("::ffff:100.64.0.5"))};
    }
    return {};
}

RemoteImageFetchHooks testHooks(int transfer_ms = kTestTransferTimeoutMs,
                                int image_ms = kTestImageTimeoutMs) {
    RemoteImageFetchHooks options;
    options.resolve =
        [](const QString& host, const QObject* context, sak::email_remote::ResolveDone done) {
            if (host == QLatin1String("hang.test")) {
                return;  // a lookup that never answers
            }
            const QList<QHostAddress> answers = answersFor(host);
            QMetaObject::invokeMethod(
                const_cast<QObject*>(context),
                [done, answers] {
                    done(answers, answers.isEmpty() ? QStringLiteral("no such host") : QString());
                },
                Qt::QueuedConnection);
        };
    options.address_allowed = [](const QHostAddress& address) {
        return address == QHostAddress(QHostAddress::LocalHost) ||
               sak::email_remote::isPublicAddress(address);
    };
    options.transfer_timeout_ms = transfer_ms;
    options.image_timeout_ms = image_ms;
    return options;
}

/// The one answer a fetch gives: fetched bytes, or a refusal reason.
struct Outcome {
    bool fetched{false};
    QByteArray bytes;
    QString reason;
};

Outcome fetchOne(RemoteImageFetcher& fetcher, const QString& url) {
    QSignalSpy fetched(&fetcher, &RemoteImageFetcher::imageFetched);
    QSignalSpy refused(&fetcher, &RemoteImageFetcher::imageRefused);
    fetcher.fetch(1, url);
    if (!QTest::qWaitFor([&] { return fetched.count() + refused.count() > 0; }, kWaitMs)) {
        return {.fetched = false, .bytes = {}, .reason = QStringLiteral("NO ANSWER")};
    }
    // Exactly one answer, naming the address as given.
    QTest::qWait(50);
    if (fetched.count() + refused.count() != 1) {
        return {.fetched = false, .bytes = {}, .reason = QStringLiteral("MORE THAN ONE ANSWER")};
    }
    if (!fetched.isEmpty()) {
        return {.fetched = fetched.first().at(1).toString() == url,
                .bytes = fetched.first().at(2).toByteArray(),
                .reason = {}};
    }
    return {.fetched = false, .bytes = {}, .reason = refused.first().at(2).toString()};
}

// --------------------------------------------------------------------------------------
// A test CA and a server certificate for img.test only, both made for this run (no key is kept
// in the repository). The client trusts the CA through the process's default configuration; the
// server presents the leaf with the CA in its chain. (Qt's schannel back end does not accept a
// self-signed leaf as its own trusted root.)
// --------------------------------------------------------------------------------------

struct TestIdentity {
    QSslCertificate ca;
    QSslCertificate certificate;
    QSslKey key;
};

/// An exportable RSA key named @p name in the user's key store (the caller deletes it once the
/// identity is imported). A named key, because PFXExportCertStoreEx exports the private key only
/// through the certificate's key-provider property.
NCRYPT_KEY_HANDLE makeNamedKey(NCRYPT_PROV_HANDLE provider, const std::wstring& name) {
    NCRYPT_KEY_HANDLE key = 0;
    if (NCryptCreatePersistedKey(
            provider, &key, BCRYPT_RSA_ALGORITHM, name.c_str(), 0, NCRYPT_OVERWRITE_KEY_FLAG) !=
        ERROR_SUCCESS) {
        return 0;
    }
    DWORD length = 2048;
    DWORD export_policy = NCRYPT_ALLOW_EXPORT_FLAG | NCRYPT_ALLOW_PLAINTEXT_EXPORT_FLAG;
    NCryptSetProperty(
        key, NCRYPT_LENGTH_PROPERTY, reinterpret_cast<PBYTE>(&length), sizeof(length), 0);
    NCryptSetProperty(key,
                      NCRYPT_EXPORT_POLICY_PROPERTY,
                      reinterpret_cast<PBYTE>(&export_policy),
                      sizeof(export_policy),
                      0);
    if (NCryptFinalizeKey(key, 0) != ERROR_SUCCESS) {
        NCryptDeleteKey(key, 0);
        return 0;
    }
    return key;
}

/// The DER CryptEncodeObject makes of @p value as @p type, or empty.
QByteArray encoded(LPCSTR type, const void* value) {
    DWORD size = 0;
    if (!CryptEncodeObject(X509_ASN_ENCODING, type, value, nullptr, &size)) {
        return {};
    }
    QByteArray bytes(static_cast<qsizetype>(size), Qt::Uninitialized);
    if (!CryptEncodeObject(
            X509_ASN_ENCODING, type, value, reinterpret_cast<BYTE*>(bytes.data()), &size)) {
        return {};
    }
    bytes.resize(static_cast<qsizetype>(size));
    return bytes;
}

/// The DER of "CN=@p common_name", or empty.
QByteArray encodedName(const wchar_t* common_name) {
    const std::wstring subject = std::wstring(L"CN=") + common_name;
    std::array<BYTE, 256> bytes{};
    DWORD size = static_cast<DWORD>(bytes.size());
    if (!CertStrToNameW(X509_ASN_ENCODING,
                        subject.c_str(),
                        CERT_X500_NAME_STR,
                        nullptr,
                        bytes.data(),
                        &size,
                        nullptr)) {
        return {};
    }
    return {reinterpret_cast<const char*>(bytes.data()), static_cast<qsizetype>(size)};
}

/// @p key's public key as a CERT_PUBLIC_KEY_INFO in its own buffer, or empty.
QByteArray publicKeyOf(NCRYPT_KEY_HANDLE key) {
    DWORD size = 0;
    if (!CryptExportPublicKeyInfo(key, 0, X509_ASN_ENCODING, nullptr, &size)) {
        return {};
    }
    QByteArray bytes(static_cast<qsizetype>(size), Qt::Uninitialized);
    if (!CryptExportPublicKeyInfo(key,
                                  0,
                                  X509_ASN_ENCODING,
                                  reinterpret_cast<CERT_PUBLIC_KEY_INFO*>(bytes.data()),
                                  &size)) {
        return {};
    }
    return bytes;
}

/// What one certificate says: its subject, its issuer, its key, who signs it, its extensions.
struct CertificateSpec {
    QByteArray subject;     ///< encodedName
    QByteArray issuer;      ///< encodedName (the subject itself for the CA)
    QByteArray public_key;  ///< publicKeyOf the subject's key
    NCRYPT_KEY_HANDLE signer{0};
    BYTE serial{1};
    QList<CERT_EXTENSION> extensions;
};

/// The certificate @p spec describes, signed by its signer with SHA-256 (CryptSignAndEncode-
/// Certificate: CertCreateSelfSignCertificate hung in a standard-user task), valid for a year.
PCCERT_CONTEXT makeCertificate(CertificateSpec spec) {
    if (spec.subject.isEmpty() || spec.issuer.isEmpty() || spec.public_key.isEmpty()) {
        return nullptr;
    }
    CERT_INFO info{};
    info.dwVersion = CERT_V3;
    info.SerialNumber = {1, &spec.serial};
    info.SignatureAlgorithm.pszObjId = const_cast<LPSTR>(szOID_RSA_SHA256RSA);
    info.Issuer = {static_cast<DWORD>(spec.issuer.size()),
                   reinterpret_cast<BYTE*>(spec.issuer.data())};
    info.Subject = {static_cast<DWORD>(spec.subject.size()),
                    reinterpret_cast<BYTE*>(spec.subject.data())};
    SYSTEMTIME now{};
    GetSystemTime(&now);
    SystemTimeToFileTime(&now, &info.NotBefore);
    now.wYear = static_cast<WORD>(now.wYear + 1);
    SystemTimeToFileTime(&now, &info.NotAfter);
    info.SubjectPublicKeyInfo = *reinterpret_cast<CERT_PUBLIC_KEY_INFO*>(spec.public_key.data());
    info.cExtension = static_cast<DWORD>(spec.extensions.size());
    info.rgExtension = spec.extensions.data();
    CRYPT_ALGORITHM_IDENTIFIER algorithm{const_cast<LPSTR>(szOID_RSA_SHA256RSA), {}};
    DWORD size = 0;
    if (!CryptSignAndEncodeCertificate(spec.signer,
                                       0,
                                       X509_ASN_ENCODING,
                                       X509_CERT_TO_BE_SIGNED,
                                       &info,
                                       &algorithm,
                                       nullptr,
                                       nullptr,
                                       &size)) {
        return nullptr;
    }
    QByteArray der(static_cast<qsizetype>(size), Qt::Uninitialized);
    if (!CryptSignAndEncodeCertificate(spec.signer,
                                       0,
                                       X509_ASN_ENCODING,
                                       X509_CERT_TO_BE_SIGNED,
                                       &info,
                                       &algorithm,
                                       nullptr,
                                       reinterpret_cast<BYTE*>(der.data()),
                                       &size)) {
        return nullptr;
    }
    return CertCreateCertificateContext(X509_ASN_ENCODING,
                                        reinterpret_cast<const BYTE*>(der.constData()),
                                        size);
}

/// Links @p cert to the named key @p name, so a PFX export carries the private key.
bool linkKey(PCCERT_CONTEXT cert, const std::wstring& name) {
    CRYPT_KEY_PROV_INFO info{};
    info.pwszContainerName = const_cast<LPWSTR>(name.c_str());
    info.pwszProvName = const_cast<LPWSTR>(MS_KEY_STORAGE_PROVIDER);
    return CertSetCertificateContextProperty(cert, CERT_KEY_PROV_INFO_PROP_ID, 0, &info) != FALSE;
}

/// @p cert as Qt reads it (no key).
QSslCertificate qtCertificate(PCCERT_CONTEXT cert) {
    return QSslCertificate(QByteArray(reinterpret_cast<const char*>(cert->pbCertEncoded),
                                      static_cast<qsizetype>(cert->cbCertEncoded)),
                           QSsl::Der);
}

/// @p cert with its key, through a PKCS#12 blob Qt imports.
std::optional<TestIdentity> identityOf(PCCERT_CONTEXT cert) {
    HCERTSTORE store = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, 0, nullptr);
    if (store == nullptr) {
        return std::nullopt;
    }
    const auto close_store = qScopeGuard([&] { CertCloseStore(store, 0); });
    if (!CertAddCertificateContextToStore(store, cert, CERT_STORE_ADD_ALWAYS, nullptr)) {
        return std::nullopt;
    }
    constexpr const wchar_t* kPassword = L"sak-test";
    const DWORD flags = EXPORT_PRIVATE_KEYS | REPORT_NOT_ABLE_TO_EXPORT_PRIVATE_KEY;
    CRYPT_DATA_BLOB pfx{};
    if (!PFXExportCertStoreEx(store, &pfx, kPassword, nullptr, flags)) {
        return std::nullopt;
    }
    QByteArray pfx_bytes(static_cast<qsizetype>(pfx.cbData), Qt::Uninitialized);
    pfx.pbData = reinterpret_cast<BYTE*>(pfx_bytes.data());
    if (!PFXExportCertStoreEx(store, &pfx, kPassword, nullptr, flags)) {
        return std::nullopt;
    }
    QBuffer buffer(&pfx_bytes);
    buffer.open(QIODevice::ReadOnly);
    TestIdentity identity;
    QList<QSslCertificate> chain;
    if (!QSslCertificate::importPkcs12(
            &buffer, &identity.key, &identity.certificate, &chain, QByteArrayLiteral("sak-test"))) {
        return std::nullopt;
    }
    return identity;
}

/// A key named for this run, deleted from the user's key store when the holder goes.
struct NamedKey {
    NCRYPT_KEY_HANDLE handle{0};
    std::wstring name;
    NamedKey(NCRYPT_PROV_HANDLE provider, const wchar_t* role)
        : name(std::wstring(L"sak-email-test-") + role + L"-" +
               std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64())) {
        handle = makeNamedKey(provider, name);
    }
    ~NamedKey() {
        if (handle != 0) {
            NCryptDeleteKey(handle, 0);
        }
    }
    NamedKey(const NamedKey&) = delete;
    NamedKey& operator=(const NamedKey&) = delete;
    NamedKey(NamedKey&&) = delete;
    NamedKey& operator=(NamedKey&&) = delete;
};

/// The DER of the three extensions the test certificates carry.
struct ExtensionDers {
    QByteArray ca_constraints;  ///< basicConstraints CA:TRUE (the CA)
    QByteArray alt_name;        ///< subjectAltName DNS:<name> (the server certificate)
    QByteArray server_auth;     ///< extendedKeyUsage serverAuth (the server certificate)
    [[nodiscard]] bool complete() const {
        return !ca_constraints.isEmpty() && !alt_name.isEmpty() && !server_auth.isEmpty();
    }
};

ExtensionDers extensionsFor(const wchar_t* dns_name) {
    CERT_BASIC_CONSTRAINTS2_INFO ca_constraints{TRUE, FALSE, 0};
    CERT_ALT_NAME_ENTRY alt_entry{};
    alt_entry.dwAltNameChoice = CERT_ALT_NAME_DNS_NAME;
    alt_entry.pwszDNSName = const_cast<LPWSTR>(dns_name);
    CERT_ALT_NAME_INFO alt_info{1, &alt_entry};
    LPSTR server_auth = const_cast<LPSTR>(szOID_PKIX_KP_SERVER_AUTH);
    CERT_ENHKEY_USAGE usage{1, &server_auth};
    return {.ca_constraints = encoded(X509_BASIC_CONSTRAINTS2, &ca_constraints),
            .alt_name = encoded(X509_ALTERNATE_NAME, &alt_info),
            .server_auth = encoded(X509_ENHANCED_KEY_USAGE, &usage)};
}

/// One extension of @p der (kept alive by the caller).
CERT_EXTENSION extension(LPCSTR oid, bool critical, QByteArray& der) {
    return {const_cast<LPSTR>(oid),
            critical ? TRUE : FALSE,
            {static_cast<DWORD>(der.size()), reinterpret_cast<BYTE*>(der.data())}};
}

/// The test CA, and a server certificate it signs for @p dns_name only (subject and SAN), made for
/// this run.
std::optional<TestIdentity> makeIdentityFor(const wchar_t* dns_name) {
    NCRYPT_PROV_HANDLE provider = 0;
    qInfo("test identity: opening the key storage provider");
    if (NCryptOpenStorageProvider(&provider, MS_KEY_STORAGE_PROVIDER, 0) != ERROR_SUCCESS) {
        return std::nullopt;
    }
    const auto close_provider = qScopeGuard([&] { NCryptFreeObject(provider); });
    qInfo("test identity: making the keys");
    const NamedKey ca_key(provider, L"ca");
    const NamedKey leaf_key(provider, L"leaf");
    if (ca_key.handle == 0 || leaf_key.handle == 0) {
        return std::nullopt;
    }
    qInfo("test identity: making the CA and the server certificate");
    ExtensionDers ders = extensionsFor(dns_name);
    if (!ders.complete()) {
        return std::nullopt;
    }
    const QByteArray ca_name = encodedName(L"S.A.K. test CA");
    PCCERT_CONTEXT ca = makeCertificate(
        {.subject = ca_name,
         .issuer = ca_name,
         .public_key = publicKeyOf(ca_key.handle),
         .signer = ca_key.handle,
         .serial = 1,
         .extensions = {extension(szOID_BASIC_CONSTRAINTS2, true, ders.ca_constraints)}});
    if (ca == nullptr) {
        return std::nullopt;
    }
    const auto free_ca = qScopeGuard([&] { CertFreeCertificateContext(ca); });
    PCCERT_CONTEXT leaf = makeCertificate(
        {.subject = encodedName(dns_name),
         .issuer = ca_name,
         .public_key = publicKeyOf(leaf_key.handle),
         .signer = ca_key.handle,
         .serial = 2,
         .extensions = {extension(szOID_SUBJECT_ALT_NAME2, false, ders.alt_name),
                        extension(szOID_ENHANCED_KEY_USAGE, false, ders.server_auth)}});
    if (leaf == nullptr) {
        return std::nullopt;
    }
    const auto free_leaf = qScopeGuard([&] { CertFreeCertificateContext(leaf); });
    if (!linkKey(leaf, leaf_key.name)) {
        return std::nullopt;
    }
    qInfo("test identity: exporting and importing the server identity");
    auto identity = identityOf(leaf);
    if (identity) {
        identity->ca = qtCertificate(ca);
    }
    return identity;
}

}  // namespace

class EmailRemoteImageFetchTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void init();
    void cleanup();
    void onlyHttpAndHttpsWithoutUserInfo_data();
    void onlyHttpAndHttpsWithoutUserInfo();
    void refusesEveryNonPublicRange_data();
    void refusesEveryNonPublicRange();
    void servesAPublicImageFromThePinnedAddress();
    void refusesAfterResolution();
    void mixedAnswersAreRefused();
    void aMappedPrivateAnswerIsRefused();
    void aRedirectIsCheckedAgain();
    void atMostThreeRedirects();
    void httpsNeverDowngrades();
    void sendsNoCookies();
    void theJarAloneKeepsNoCookie();
    void theRequestControlsAloneSendNoCookie();
    void aLoginChallengeEndsTheFetch();
    void theRequestControlsAloneSendNoLogin();
    void theCapIsEnforcedWhileStreaming();
    void aDeclaredOversizeStopsEarly();
    void aSlowServerTimesOut();
    void aHangingLookupTimesOut();
    void bytesMustBeAnImage();
    void tlsIsVerifiedAgainstTheRealName();

private:
    std::unique_ptr<ScriptedServer> m_server;
    QString url(const QString& host, const QByteArray& path) const {
        return QStringLiteral("http://%1:%2%3")
            .arg(host)
            .arg(m_server->port())
            .arg(QString::fromLatin1(path));
    }
};

void EmailRemoteImageFetchTests::cleanup() {
    sak::email_remote::clearRemoteImageFetchHooksForTesting();
}

void EmailRemoteImageFetchTests::init() {
    m_server = std::make_unique<ScriptedServer>(std::make_unique<QTcpServer>());
    m_server->routes.insert("/ok.png", [](QTcpSocket* socket) {
        ScriptedServer::respond(socket, "200 OK", {"Content-Type: image/png"}, pngBytes());
    });
}

void EmailRemoteImageFetchTests::onlyHttpAndHttpsWithoutUserInfo_data() {
    QTest::addColumn<QString>("address");
    QTest::addColumn<bool>("allowed");
    QTest::newRow("http") << QStringLiteral("http://img.example/a.png") << true;
    QTest::newRow("https") << QStringLiteral("https://img.example/a.png") << true;
    QTest::newRow("ftp") << QStringLiteral("ftp://img.example/a.png") << false;
    QTest::newRow("file") << QStringLiteral("file:///C:/a.png") << false;
    QTest::newRow("data") << QStringLiteral("data:image/png;base64,AA==") << false;
    QTest::newRow("user") << QStringLiteral("https://user@img.example/a.png") << false;
    QTest::newRow("password") << QStringLiteral("https://u:p@img.example/a.png") << false;
    QTest::newRow("no host") << QStringLiteral("http:///a.png") << false;
}

void EmailRemoteImageFetchTests::onlyHttpAndHttpsWithoutUserInfo() {
    QFETCH(QString, address);
    QFETCH(bool, allowed);
    QCOMPARE(sak::email_remote::urlRefusal(QUrl(address)).isEmpty(), allowed);
}

void EmailRemoteImageFetchTests::refusesEveryNonPublicRange_data() {
    QTest::addColumn<QString>("address");
    QTest::addColumn<bool>("is_public");
    const QList<QPair<const char*, bool>> rows = {
        {"127.0.0.1", false},         {"127.255.0.9", false},       {"::1", false},
        {"0.0.0.0", false},           {"0.1.2.3", false},           {"::", false},
        {"10.1.1.1", false},          {"172.16.5.5", false},        {"172.31.255.255", false},
        {"172.32.0.1", true},         {"192.168.0.1", false},       {"100.64.0.1", false},
        {"100.127.255.255", false},   {"100.128.0.1", true},        {"169.254.1.1", false},
        {"fe80::1", false},           {"fc00::1", false},           {"fd12:3456::1", false},
        {"224.0.0.1", false},         {"ff02::1", false},           {"255.255.255.255", false},
        {"198.18.0.1", false},        {"198.19.255.255", false},    {"198.20.0.1", true},
        {"192.0.0.8", false},         {"240.0.0.1", false},         {"::ffff:10.0.0.5", false},
        {"::ffff:127.0.0.1", false},  {"::ffff:100.64.0.1", false}, {"::ffff:93.184.216.34", true},
        {"64:ff9b::a00:5", false},    {"93.184.216.34", true},      {"8.8.8.8", true},
        {"2606:2800:220:1::1", true},
    };
    for (const auto& [address, is_public] : rows) {
        QTest::newRow(address) << QString::fromLatin1(address) << is_public;
    }
}

void EmailRemoteImageFetchTests::refusesEveryNonPublicRange() {
    QFETCH(QString, address);
    QFETCH(bool, is_public);
    QCOMPARE(sak::email_remote::isPublicAddress(QHostAddress(address)), is_public);
}

void EmailRemoteImageFetchTests::servesAPublicImageFromThePinnedAddress() {
    sak::email_remote::setRemoteImageFetchHooksForTesting(testHooks());
    RemoteImageFetcher fetcher;
    const Outcome outcome = fetchOne(fetcher, url(QStringLiteral("img.test"), "/ok.png"));
    QVERIFY2(outcome.fetched, qPrintable(outcome.reason));
    QCOMPARE(outcome.bytes, pngBytes());
    QCOMPARE(m_server->requests.size(), 1);
    const SeenRequest& seen = m_server->requests.first();
    QCOMPARE(seen.path, QByteArray("/ok.png"));
    // The connection went to the checked address; the server was told the real host.
    QCOMPARE(seen.headers.value("host"), "img.test:" + QByteArray::number(m_server->port()));
    QVERIFY(!seen.headers.contains("cookie"));
    QVERIFY(!seen.headers.contains("authorization"));
}

void EmailRemoteImageFetchTests::refusesAfterResolution() {
    sak::email_remote::setRemoteImageFetchHooksForTesting(testHooks());
    RemoteImageFetcher fetcher;
    const Outcome outcome = fetchOne(fetcher, url(QStringLiteral("internal.test"), "/ok.png"));
    QVERIFY(!outcome.fetched);
    QVERIFY2(outcome.reason.contains(QStringLiteral("local or private")),
             qPrintable(outcome.reason));
    QCOMPARE(m_server->connections, 0);
}

void EmailRemoteImageFetchTests::mixedAnswersAreRefused() {
    sak::email_remote::setRemoteImageFetchHooksForTesting(testHooks());
    RemoteImageFetcher fetcher;
    const Outcome outcome = fetchOne(fetcher, url(QStringLiteral("mixed.test"), "/ok.png"));
    QVERIFY(!outcome.fetched);
    QVERIFY2(outcome.reason.contains(QStringLiteral("local or private")),
             qPrintable(outcome.reason));
    QCOMPARE(m_server->connections, 0);
}

void EmailRemoteImageFetchTests::aMappedPrivateAnswerIsRefused() {
    sak::email_remote::setRemoteImageFetchHooksForTesting(testHooks());
    RemoteImageFetcher fetcher;
    const Outcome outcome = fetchOne(fetcher, url(QStringLiteral("mapped.test"), "/ok.png"));
    QVERIFY(!outcome.fetched);
    QVERIFY2(outcome.reason.contains(QStringLiteral("local or private")),
             qPrintable(outcome.reason));
    QCOMPARE(m_server->connections, 0);
}

void EmailRemoteImageFetchTests::aRedirectIsCheckedAgain() {
    m_server->routes.insert("/to-internal", [](QTcpSocket* socket) {
        ScriptedServer::respond(socket, "302 Found", {"Location: http://internal.test/ok.png"}, {});
    });
    sak::email_remote::setRemoteImageFetchHooksForTesting(testHooks());
    RemoteImageFetcher fetcher;
    const Outcome outcome = fetchOne(fetcher, url(QStringLiteral("img.test"), "/to-internal"));
    QVERIFY(!outcome.fetched);
    QVERIFY2(outcome.reason.contains(QStringLiteral("local or private")),
             qPrintable(outcome.reason));
    QCOMPARE(m_server->requests.size(), 1);
}

void EmailRemoteImageFetchTests::atMostThreeRedirects() {
    for (const auto& [from, to] : {std::pair{"/a1", "/a2"},
                                   std::pair{"/a2", "/a3"},
                                   std::pair{"/a3", "/ok.png"},
                                   std::pair{"/b1", "/b2"},
                                   std::pair{"/b2", "/b3"},
                                   std::pair{"/b3", "/b4"},
                                   std::pair{"/b4", "/ok.png"}}) {
        const QByteArray location = QByteArray("Location: ") + to;
        m_server->routes.insert(from, [location](QTcpSocket* socket) {
            ScriptedServer::respond(socket, "302 Found", {location}, {});
        });
    }
    sak::email_remote::setRemoteImageFetchHooksForTesting(testHooks());
    RemoteImageFetcher fetcher;
    const Outcome three = fetchOne(fetcher, url(QStringLiteral("img.test"), "/a1"));
    QVERIFY2(three.fetched, qPrintable(three.reason));
    const Outcome four = fetchOne(fetcher, url(QStringLiteral("img.test"), "/b1"));
    QVERIFY(!four.fetched);
    QVERIFY2(four.reason.contains(QStringLiteral("more than 3")), qPrintable(four.reason));
    // The fourth redirect's target was never asked for: only the first chain reached the image.
    QCOMPARE(std::ranges::count_if(m_server->requests,
                                   [](const SeenRequest& seen) { return seen.path == "/ok.png"; }),
             1);
}

void EmailRemoteImageFetchTests::httpsNeverDowngrades() {
    QVERIFY(!sak::email_remote::redirectRefusal(QUrl(QStringLiteral("https://a.example/")),
                                                QUrl(QStringLiteral("http://a.example/x")),
                                                0)
                 .isEmpty());
    QVERIFY(sak::email_remote::redirectRefusal(QUrl(QStringLiteral("http://a.example/")),
                                               QUrl(QStringLiteral("https://a.example/x")),
                                               0)
                .isEmpty());
    QVERIFY(!sak::email_remote::redirectRefusal(
                 QUrl(QStringLiteral("http://a.example/")), QUrl(QStringLiteral("file:///C:/x")), 0)
                 .isEmpty());
}

void EmailRemoteImageFetchTests::sendsNoCookies() {
    m_server->routes.insert("/set", [](QTcpSocket* socket) {
        ScriptedServer::respond(socket,
                                "200 OK",
                                {"Content-Type: image/png", "Set-Cookie: sid=tracker; Path=/"},
                                pngBytes());
    });
    sak::email_remote::setRemoteImageFetchHooksForTesting(testHooks());
    RemoteImageFetcher fetcher;
    QVERIFY(fetchOne(fetcher, url(QStringLiteral("img.test"), "/set")).fetched);
    QVERIFY(fetchOne(fetcher, url(QStringLiteral("img.test"), "/ok.png")).fetched);
    QCOMPARE(m_server->requests.size(), 2);
    for (const SeenRequest& seen : m_server->requests) {
        QVERIFY2(!seen.headers.contains("cookie"), seen.headers.value("cookie").constData());
    }
}

void EmailRemoteImageFetchTests::theJarAloneKeepsNoCookie() {
    // The request controls taken away: the jar alone must keep the server's cookie from coming
    // back.
    m_server->routes.insert("/set", [](QTcpSocket* socket) {
        ScriptedServer::respond(socket,
                                "200 OK",
                                {"Content-Type: image/png", "Set-Cookie: sid=tracker; Path=/"},
                                pngBytes());
    });
    RemoteImageFetchHooks options = testHooks();
    options.manual_cookies = false;
    sak::email_remote::setRemoteImageFetchHooksForTesting(options);
    RemoteImageFetcher fetcher;
    QVERIFY(fetchOne(fetcher, url(QStringLiteral("img.test"), "/set")).fetched);
    QVERIFY(fetchOne(fetcher, url(QStringLiteral("img.test"), "/ok.png")).fetched);
    QCOMPARE(m_server->requests.size(), 2);
    QVERIFY2(!m_server->requests.at(1).headers.contains("cookie"),
             m_server->requests.at(1).headers.value("cookie").constData());
}

void EmailRemoteImageFetchTests::theRequestControlsAloneSendNoCookie() {
    // A jar that already holds a cookie for the address: the request controls alone must keep it
    // from being sent.
    const quint16 port = m_server->port();
    RemoteImageFetchHooks options = testHooks();
    options.make_cookie_jar = [port](QObject* parent) {
        auto* jar = new QNetworkCookieJar(parent);
        QNetworkCookie cookie(QByteArrayLiteral("sid"), QByteArrayLiteral("seeded"));
        cookie.setPath(QStringLiteral("/"));
        jar->setCookiesFromUrl({cookie}, QUrl(QStringLiteral("http://127.0.0.1:%1/").arg(port)));
        return jar;
    };
    sak::email_remote::setRemoteImageFetchHooksForTesting(options);
    RemoteImageFetcher fetcher;
    QVERIFY(fetchOne(fetcher, url(QStringLiteral("img.test"), "/ok.png")).fetched);
    QCOMPARE(m_server->requests.size(), 1);
    QVERIFY2(!m_server->requests.first().headers.contains("cookie"),
             m_server->requests.first().headers.value("cookie").constData());
}

void EmailRemoteImageFetchTests::aLoginChallengeEndsTheFetch() {
    m_server->routes.insert("/auth", [](QTcpSocket* socket) {
        ScriptedServer::respond(
            socket, "401 Unauthorized", {"WWW-Authenticate: Basic realm=\"x\""}, "no");
    });
    sak::email_remote::setRemoteImageFetchHooksForTesting(testHooks());
    RemoteImageFetcher fetcher;
    const Outcome outcome = fetchOne(fetcher, url(QStringLiteral("img.test"), "/auth"));
    QVERIFY(!outcome.fetched);
    QVERIFY2(outcome.reason.contains(QStringLiteral("asked for a login")),
             qPrintable(outcome.reason));
    QVERIFY(QApplication::activeModalWidget() == nullptr);
    for (const SeenRequest& seen : m_server->requests) {
        QVERIFY(!seen.headers.contains("authorization"));
    }
    QCOMPARE(m_server->requests.size(), 1);
}

void EmailRemoteImageFetchTests::theRequestControlsAloneSendNoLogin() {
    // Ending the fetch taken away, and an answer that gives a user name and password every time:
    // the request's AuthenticationReuseAttribute (Manual) alone must keep any login from being
    // sent.
    m_server->routes.insert("/auth", [](QTcpSocket* socket) {
        ScriptedServer::respond(
            socket, "401 Unauthorized", {"WWW-Authenticate: Basic realm=\"x\""}, "no");
    });
    int answered = 0;
    RemoteImageFetchHooks options = testHooks();
    options.answer_login = [&answered](QNetworkReply* /*reply*/, QAuthenticator* authenticator) {
        ++answered;
        authenticator->setUser(QStringLiteral("someone"));
        authenticator->setPassword(QStringLiteral("secret"));
    };
    sak::email_remote::setRemoteImageFetchHooksForTesting(options);
    RemoteImageFetcher fetcher;
    const Outcome outcome = fetchOne(fetcher, url(QStringLiteral("img.test"), "/auth"));
    QVERIFY(!outcome.fetched);
    QVERIFY(!m_server->requests.isEmpty());
    for (const SeenRequest& seen : m_server->requests) {
        QVERIFY2(!seen.headers.contains("authorization"), seen.path.constData());
    }
}

void EmailRemoteImageFetchTests::theCapIsEnforcedWhileStreaming() {
    m_server->routes.insert("/big", [](QTcpSocket* socket) {
        // No length declared and the connection left open: only counting the bytes as they
        // arrive stops it; without that the fetch would wait for the end of a body that never
        // ends.
        QByteArray body = pngBytes();
        body.append(QByteArray(kOversizeBytes, 'x'));
        socket->write(QByteArrayLiteral("HTTP/1.1 200 OK\r\nContent-Type: image/png\r\n\r\n") +
                      body);
    });
    sak::email_remote::setRemoteImageFetchHooksForTesting(testHooks());
    RemoteImageFetcher fetcher;
    const Outcome outcome = fetchOne(fetcher, url(QStringLiteral("img.test"), "/big"));
    QVERIFY(!outcome.fetched);
    QVERIFY2(outcome.reason.contains(QStringLiteral("larger than 512.0 KB")),
             qPrintable(outcome.reason));
}

void EmailRemoteImageFetchTests::aDeclaredOversizeStopsEarly() {
    m_server->routes.insert("/biglen", [](QTcpSocket* socket) {
        QByteArray body = pngBytes();
        body.append(QByteArray(kOversizeBytes, 'x'));
        ScriptedServer::respond(socket, "200 OK", {"Content-Type: image/png"}, body);
    });
    sak::email_remote::setRemoteImageFetchHooksForTesting(testHooks());
    RemoteImageFetcher fetcher;
    const Outcome outcome = fetchOne(fetcher, url(QStringLiteral("img.test"), "/biglen"));
    QVERIFY(!outcome.fetched);
    QVERIFY2(outcome.reason.contains(QStringLiteral("larger than 512.0 KB")),
             qPrintable(outcome.reason));
}

void EmailRemoteImageFetchTests::aSlowServerTimesOut() {
    m_server->routes.insert("/slow", [](QTcpSocket* socket) {
        // Headers, then nothing: the transfer must be given up, not waited on for ever.
        socket->write("HTTP/1.1 200 OK\r\nContent-Type: image/png\r\nContent-Length: 1000\r\n\r\n");
    });
    // Only the transfer's own limit can end this one: the per-image limit is far away.
    sak::email_remote::setRemoteImageFetchHooksForTesting(
        testHooks(kSlowTransferTimeoutMs, kLongImageTimeoutMs));
    RemoteImageFetcher fetcher;
    QElapsedTimer timer;
    timer.start();
    const Outcome outcome = fetchOne(fetcher, url(QStringLiteral("img.test"), "/slow"));
    QVERIFY(!outcome.fetched);
    QVERIFY2(outcome.reason != QStringLiteral("NO ANSWER"), "the fetch never gave up");
    QVERIFY2(timer.elapsed() < kGaveUpWithinMs, qPrintable(QString::number(timer.elapsed())));
}

void EmailRemoteImageFetchTests::aHangingLookupTimesOut() {
    // No transfer ever starts, so only the per-image limit can end it.
    sak::email_remote::setRemoteImageFetchHooksForTesting(
        testHooks(kLongTransferTimeoutMs, kSlowImageTimeoutMs));
    RemoteImageFetcher fetcher;
    QElapsedTimer timer;
    timer.start();
    const Outcome outcome = fetchOne(fetcher, url(QStringLiteral("hang.test"), "/ok.png"));
    QVERIFY(!outcome.fetched);
    QVERIFY2(outcome.reason.contains(QStringLiteral("did not arrive within")),
             qPrintable(outcome.reason));
    QVERIFY2(timer.elapsed() < kGaveUpWithinMs, qPrintable(QString::number(timer.elapsed())));
}

void EmailRemoteImageFetchTests::bytesMustBeAnImage() {
    m_server->routes.insert("/fake.png", [](QTcpSocket* socket) {
        ScriptedServer::respond(socket,
                                "200 OK",
                                {"Content-Type: image/png"},
                                "<html><body>not an image</body></html>");
    });
    sak::email_remote::setRemoteImageFetchHooksForTesting(testHooks());
    RemoteImageFetcher fetcher;
    const Outcome outcome = fetchOne(fetcher, url(QStringLiteral("img.test"), "/fake.png"));
    QVERIFY(!outcome.fetched);
    QVERIFY2(outcome.reason.contains(QStringLiteral("not a png")), qPrintable(outcome.reason));
}

void EmailRemoteImageFetchTests::tlsIsVerifiedAgainstTheRealName() {
    if (!QSslSocket::supportsSsl()) {
        QFAIL("this Qt has no TLS back end");
    }
    QFutureWatcher<std::optional<TestIdentity>> made;
    made.setFuture(QtConcurrent::run([] { return makeIdentityFor(L"img.test"); }));
    QVERIFY2(QTest::qWaitFor([&made] { return made.isFinished(); }, kIdentityTimeoutMs),
             "making the test certificate took more than 30 s");
    const auto identity = made.result();
    QVERIFY2(identity.has_value(), "could not make the test certificate");

    // Trust the test CA for this process only, through the default configuration every request
    // starts from; the product code is unchanged.
    QSslConfiguration trusted = QSslConfiguration::defaultConfiguration();
    trusted.addCaCertificate(identity->ca);
    QSslConfiguration::setDefaultConfiguration(trusted);

    auto tls = std::make_unique<QSslServer>();
    QSslConfiguration server_config = QSslConfiguration::defaultConfiguration();
    server_config.setLocalCertificate(identity->certificate);
    server_config.setPrivateKey(identity->key);
    server_config.setLocalCertificateChain({identity->certificate, identity->ca});
    server_config.setPeerVerifyMode(QSslSocket::VerifyNone);
    tls->setSslConfiguration(server_config);
    qInfo("tls: server starting");
    ScriptedServer server(std::move(tls));
    server.routes.insert("/ok.png", [](QTcpSocket* socket) {
        ScriptedServer::respond(socket, "200 OK", {"Content-Type: image/png"}, pngBytes());
    });

    sak::email_remote::setRemoteImageFetchHooksForTesting(testHooks());
    RemoteImageFetcher fetcher;
    qInfo("tls: fetching under the real name");
    // The request goes to 127.0.0.1, whose name the certificate does not carry: it is verified
    // against img.test (setPeerVerifyName, also the TLS server name), and served.
    const Outcome real = fetchOne(fetcher,
                                  QStringLiteral("https://img.test:%1/ok.png").arg(server.port()));
    QVERIFY2(real.fetched, qPrintable(real.reason));
    QCOMPARE(real.bytes, pngBytes());
    qInfo("tls: fetching under another name");
    // The same address under a name the certificate does not carry is refused.
    const Outcome other =
        fetchOne(fetcher, QStringLiteral("https://other.test:%1/ok.png").arg(server.port()));
    QVERIFY(!other.fetched);
}

QTEST_MAIN(EmailRemoteImageFetchTests)
#include "test_email_remote_image_fetch.moc"
