// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_web_host_manifest.cpp
/// @brief A TRUSTED bundle's manifest.json and the policy built from it (W-D10, hash sources):
///        the builder's exact text, the manifest's format and its refusals, the fixture bundles
///        accepted, and a bundle with a changed file refused before anything loads. No QtWebEngine.

#include "sak/web_host_manifest.h"
#include "sak/web_host_policy.h"

#include <QCryptographicHash>
#include <QFile>
#include <QtTest/QtTest>

#include <array>

using namespace sak;
using namespace sak::web_host;

namespace {

/// The digest of the chat bundle's main.js in the bundle format's worked example (the reference
/// build's manifest), and the policy the host must build for it, character for character.
constexpr auto kExampleMainJsSha256 =
    "16968cbe071f51c3028952024a4f70d04e562fa4a269de6679df205cd55193fb";
constexpr auto kExampleCsp =
    "default-src 'none'; script-src 'sha256-FpaMvgcfUcMCiVICSk9w0E5WL6Siad5med8gXNVRk/s='; "
    "style-src qrc:; img-src qrc: data:; font-src qrc:; connect-src 'none'; frame-src 'none'; "
    "worker-src 'none'; media-src 'none'; manifest-src 'none'; object-src 'none'; base-uri 'none'; "
    "form-action 'none'; require-trusted-types-for 'script'; trusted-types sak-highlight";
constexpr auto kAnySha256 = "0000000000000000000000000000000000000000000000000000000000000000";

WebHostBundle bundleNamed(const char* name) {
    return {.qrc_prefix = QStringLiteral("/web/%1/").arg(QLatin1String(name)),
            .entry = QStringLiteral("index.html")};
}

QByteArray manifestJson(const QByteArray& files,
                        const QByteArray& scripts = R"(["main.js"])",
                        const QByteArray& extra = {}) {
    return R"({"format": 1, "files": )" + files + R"(, "scripts": )" + scripts + R"(, "csp": "")" +
           extra + "}";
}

QByteArray fileJson(const char* path, const char* sha256 = kAnySha256, const char* bytes = "1") {
    return QByteArray(R"({"path": ")") + path + R"(", "bytes": )" + bytes + R"(, "sha256": ")" +
           sha256 + R"("})";
}

}  // namespace

class WebHostManifestTest : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void csp_isTheBundleFormatsExample();
    void csp_listsEveryScriptInOrder();
    void manifest_readsTheFormat();
    void manifest_refusesWhatIsNotTheFormat();
    void file_mustBeTheListedBytes();
    void bundle_acceptsTheFixtures();
    void bundle_refusesAChangedFile();
    void bundle_refusesAManifestWhosePolicyDrifted();
    void bundle_refusesAnEntryWithoutThePolicy();
};

void WebHostManifestTest::csp_isTheBundleFormatsExample() {
    const auto manifest =
        parseBundleManifest(manifestJson("[" + fileJson("index.html") + ", " +
                                         fileJson("main.js", kExampleMainJsSha256) + "]"),
                            bundleNamed("chat"));
    QVERIFY2(manifest.has_value(), manifest.has_value() ? "" : qPrintable(manifest.error()));
    QCOMPARE(trustedCspFromManifest(*manifest), QString::fromLatin1(kExampleCsp));
}

void WebHostManifestTest::csp_listsEveryScriptInOrder() {
    const QByteArray first = QCryptographicHash::hash("a", QCryptographicHash::Sha256);
    const QByteArray second = QCryptographicHash::hash("b", QCryptographicHash::Sha256);
    const QString csp = trustedCsp({second, first});
    QVERIFY(csp.contains(
        QStringLiteral("; script-src 'sha256-%1' 'sha256-%2'; ")
            .arg(QString::fromLatin1(second.toBase64()), QString::fromLatin1(first.toBase64()))));
    for (const char* reach : {"script-src qrc:",
                              "'unsafe-inline'",
                              "'unsafe-eval'",
                              "nonce",
                              "*",
                              "http",
                              "blob:",
                              "allow-duplicates"}) {
        QVERIFY2(!csp.contains(QLatin1String(reach)), reach);
    }
}

void WebHostManifestTest::manifest_readsTheFormat() {
    const auto manifest = parseBundleManifest(
        manifestJson("[" + fileJson("a/b.css", kAnySha256, "7") + ", " + fileJson("main.js") + "]"),
        bundleNamed("chat"));
    QVERIFY2(manifest.has_value(), manifest.has_value() ? "" : qPrintable(manifest.error()));
    QCOMPARE(manifest->files.size(), 2);
    QCOMPARE(manifest->files.at(0).path, QStringLiteral("a/b.css"));
    QCOMPARE(manifest->files.at(0).bytes, 7);
    QCOMPARE(manifest->files.at(0).sha256, QByteArray(kSha256Bytes, '\0'));
    QCOMPARE(manifest->scripts, QStringList{QStringLiteral("main.js")});
}

void WebHostManifestTest::manifest_refusesWhatIsNotTheFormat() {
    const QByteArray main = fileJson("main.js");
    const auto refused = std::to_array<QByteArray>({
        "not json",
        "[]",
        R"({"format": 1, "files": [], "scripts": ["main.js"]})",
        R"({"format": 2, "files": [)" + main + R"(], "scripts": ["main.js"], "csp": ""})",
        R"({"format": "1", "files": [)" + main + R"(], "scripts": ["main.js"], "csp": ""})",
        manifestJson("[" + main + "]", R"(["main.js"])", R"(, "extra": 1)"),
        manifestJson("[]"),
        manifestJson("[" + main + ", " + fileJson("a.css") + "]"),
        manifestJson("[" + main + ", " + main + "]"),
        manifestJson("[" + fileJson("../other/secret.js") + ", " + main + "]"),
        manifestJson("[" + fileJson(".hidden.js") + ", " + main + "]"),
        manifestJson("[" + main + ", " + fileJson("manifest.json") + "]"),
        manifestJson("[" + fileJson("main.exe") + "]", R"(["main.exe"])"),
        manifestJson("[" +
                     fileJson("main.js",
                              "16968CBE071F51C3028952024A4F70D04E562FA4A269DE6679DF"
                              "205CD55193FB") +
                     "]"),
        manifestJson("[" + fileJson("main.js", "16968cbe") + "]"),
        manifestJson("[" + fileJson("main.js", kAnySha256, "-1") + "]"),
        manifestJson("[" + fileJson("main.js", kAnySha256, "1.5") + "]"),
        manifestJson("[" + fileJson("main.js", kAnySha256, "\"1\"") + "]"),
        manifestJson(R"([{"path": "main.js", "bytes": 1, "sha256": ")" + QByteArray(kAnySha256) +
                     R"(", "mode": 1}])"),
        manifestJson("[" + main + "]", "[]"),
        manifestJson("[" + main + "]", R"(["app.js"])"),
        manifestJson("[" + main + "]", R"(["main.js", "main.js"])"),
        R"({"format": 1, "files": [)" + main + R"(], "scripts": ["main.js"], "csp": 1})",
    });
    for (const QByteArray& json : refused) {
        const auto manifest = parseBundleManifest(json, bundleNamed("chat"));
        QVERIFY2(!manifest.has_value(), json.constData());
        QVERIFY2(manifest.error().startsWith(QStringLiteral("The chat page's manifest.json ")),
                 qPrintable(manifest.error()));
    }
}

void WebHostManifestTest::file_mustBeTheListedBytes() {
    const QByteArray bytes = "console.log(1);\n";
    const QByteArray digest = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256);
    const BundleManifest manifest{.files = {BundleFile{.path = QStringLiteral("main.js"),
                                                       .bytes = bytes.size(),
                                                       .sha256 = digest}},
                                  .scripts = {QStringLiteral("main.js")},
                                  .csp = {}};
    QVERIFY(checkBundleFile(manifest, QStringLiteral("main.js"), bytes).has_value());
    QVERIFY(!checkBundleFile(manifest, QStringLiteral("main.js"), bytes + " ").has_value());
    QByteArray same_size = bytes;
    same_size[0] = 'C';
    const auto changed = checkBundleFile(manifest, QStringLiteral("main.js"), same_size);
    QVERIFY(!changed.has_value());
    QVERIFY2(changed.error().contains(
                 QStringLiteral("is not the file its page's manifest.json lists")),
             qPrintable(changed.error()));
    QVERIFY(!checkBundleFile(manifest, QStringLiteral("other.js"), bytes).has_value());
}

void WebHostManifestTest::bundle_acceptsTheFixtures() {
    for (const char* name : {"test", "other"}) {
        const auto csp = checkTrustedBundle(bundleNamed(name));
        QVERIFY2(csp.has_value(), csp.has_value() ? name : qPrintable(csp.error()));
        QFile entry(bundleEntryResource(bundleNamed(name)));
        QVERIFY(entry.open(QIODevice::ReadOnly));
        QVERIFY2(entry.readAll().contains(cspMetaElement(*csp)), name);
        QVERIFY2(!csp->contains(QStringLiteral("script-src qrc:")), name);
    }
}

void WebHostManifestTest::bundle_refusesAChangedFile() {
    // The tampered bundle is consistent but for app.js, whose bytes are not the ones its manifest
    // (and so its entry's policy) pins: the page is refused before anything loads.
    const auto csp = checkTrustedBundle(bundleNamed("tampered"));
    QVERIFY(!csp.has_value());
    QVERIFY2(csp.error().startsWith(QStringLiteral(
                 "The tampered page cannot load: app.js is not the file its page's manifest.json "
                 "lists")),
             qPrintable(csp.error()));
}

void WebHostManifestTest::bundle_refusesAManifestWhosePolicyDrifted() {
    // Files and entry agree, but the manifest's csp is not the policy its scripts' hashes make (the
    // old qrc: policy): the manifest and the entry must not drift apart.
    const auto csp = checkTrustedBundle(bundleNamed("drifted"));
    QVERIFY(!csp.has_value());
    QCOMPARE(csp.error(),
             QStringLiteral("The drifted page's manifest.json carries a csp other than "
                            "the one its scripts' hashes make."));
}

void WebHostManifestTest::bundle_refusesAnEntryWithoutThePolicy() {
    // Files of the test bundle, listed with their bytes, but no entry carrying the built policy:
    // one has no CSP meta element, the other an inline script and the old policy.
    for (const char* entry : {"no-markers.html", "inline-script.html"}) {
        WebHostBundle bundle = bundleNamed("test");
        bundle.entry = QLatin1String(entry);
        QVERIFY2(!checkTrustedBundle(bundle).has_value(), entry);
    }
}

QTEST_GUILESS_MAIN(WebHostManifestTest)
#include "test_web_host_manifest.moc"
