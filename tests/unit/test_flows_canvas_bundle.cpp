// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_flows_canvas_bundle.cpp
/// @brief The Workflows canvas page as compiled in (qrc:/web/flows/, resources/web_flows.qrc),
/// read without a browser: no file uses an HTML sink, eval of any kind, an inline handler, a
/// style attribute, a Trusted Types policy of its own, the network, a worker or storage; the
/// bundle is the one its manifest.json (format 1, W-D10) pins, as the web host checks it before
/// it loads the page (checkTrustedBundle): every file with its size and SHA-256, the entry's
/// scripts in load order, each with its integrity attribute, and the entry's CSP built from their
/// hashes, first and once, with no inline script; every file is a type the web host's
/// interceptor lets the page load; every file is 7-bit ASCII; and the files compiled in are
/// exactly those in the source folder. Each checker is first shown to catch what it looks for.

#include "sak/web_host_manifest.h"
#include "sak/web_host_policy.h"

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QHash>
#include <QList>
#include <QRegularExpression>
#include <QSet>
#include <QTest>

#include <algorithm>
#include <expected>

namespace {

constexpr auto kResourceRoot = ":/web/flows";
constexpr auto kManifestName = "manifest.json";
constexpr auto kSourceFolder = "resources/web/flows";
constexpr unsigned char kHighestAscii = 0x7F;

sak::WebHostBundle flowsBundle() {
    sak::WebHostBundle bundle;
    bundle.qrc_prefix = QStringLiteral("/web/flows/");
    bundle.entry = QStringLiteral("index.html");
    return bundle;
}

QByteArray readAll(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return file.readAll();
}

/// Every file compiled in below kResourceRoot, by name, with its bytes.
QHash<QString, QByteArray> compiledFiles() {
    QHash<QString, QByteArray> files;
    QDirIterator it(QString::fromLatin1(kResourceRoot), QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        files.insert(path.mid(QString::fromLatin1(kResourceRoot).size() + 1), readAll(path));
    }
    return files;
}

QString sourceFolder() {
    return QDir(QStringLiteral(SAK_REPO_ROOT)).filePath(QString::fromLatin1(kSourceFolder));
}

QByteArray sha256Of(const QByteArray& bytes) {
    return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256);
}

// ======================================================================
// The checkers
// ======================================================================

/// What no file of the page may contain: an HTML sink, eval in any form, a style attribute set
/// from script, a Trusted Types policy of the page's own, the network, a worker, storage, or the
/// web channel itself (the page reaches S.A.K. only through the bridge world's events).
const QStringList& forbiddenTokens() {
    static const QStringList kTokens{QStringLiteral("innerHTML"),
                                     QStringLiteral("outerHTML"),
                                     QStringLiteral("insertAdjacentHTML"),
                                     QStringLiteral("document.write"),
                                     QStringLiteral("eval("),
                                     QStringLiteral("new Function"),
                                     QStringLiteral("srcdoc"),
                                     QStringLiteral("javascript:"),
                                     QStringLiteral("createPolicy"),
                                     QStringLiteral("trustedTypes"),
                                     QStringLiteral(".cssText"),
                                     QStringLiteral("setAttribute('style'"),
                                     QStringLiteral("setAttribute(\"style\""),
                                     QStringLiteral("fetch("),
                                     QStringLiteral("XMLHttpRequest"),
                                     QStringLiteral("WebSocket"),
                                     QStringLiteral("EventSource"),
                                     QStringLiteral("Worker("),
                                     QStringLiteral("WebAssembly"),
                                     QStringLiteral("import("),
                                     QStringLiteral("localStorage"),
                                     QStringLiteral("sessionStorage"),
                                     QStringLiteral("indexedDB"),
                                     QStringLiteral("webChannelTransport"),
                                     QStringLiteral("QWebChannel")};
    return kTokens;
}

/// Patterns no file may match: an inline handler or style attribute in markup, a handler set as
/// an attribute from script, a timer given a string to evaluate, and a <style> element.
const QList<QRegularExpression>& forbiddenPatterns() {
    static const QList<QRegularExpression> kPatterns{
        QRegularExpression(QStringLiteral(R"(<[a-zA-Z][^>]*\son[a-zA-Z]+\s*=)")),
        QRegularExpression(QStringLiteral(R"(<[a-zA-Z][^>]*\sstyle\s*=)")),
        // \x27, \x22 and \x60 are the single quote, double quote and backtick: written literally
        // inside a raw string they desynchronize moc's tokenizer (a quote starts a literal it
        // never closes), and moc then fails on a later macro in this file.
        QRegularExpression(QStringLiteral(R"(setAttribute\(\s*[\x27\x22]on)")),
        QRegularExpression(QStringLiteral(R"(set(Timeout|Interval)\(\s*[\x27\x22\x60])")),
        QRegularExpression(QStringLiteral(R"(<style[\s>])"))};
    return kPatterns;
}

/// Everything forbidden that @p text holds.
QStringList forbiddenIn(const QString& text) {
    QStringList found;
    for (const QString& token : forbiddenTokens()) {
        if (text.contains(token)) {
            found.append(token);
        }
    }
    for (const QRegularExpression& pattern : forbiddenPatterns()) {
        if (pattern.match(text).hasMatch()) {
            found.append(pattern.pattern());
        }
    }
    return found;
}

/// The script elements of @p page that are not a file (no src attribute, or text inside).
int inlineScripts(const QString& page) {
    static const QRegularExpression kScript(QStringLiteral(R"(<script\b([^>]*)>(.*?)</script>)"),
                                            QRegularExpression::DotMatchesEverythingOption |
                                                QRegularExpression::CaseInsensitiveOption);
    int count = 0;
    for (auto match = kScript.globalMatch(page); match.hasNext();) {
        const QRegularExpressionMatch script = match.next();
        if (!script.captured(1).contains(QLatin1String("src=")) ||
            !script.captured(2).trimmed().isEmpty()) {
            ++count;
        }
    }
    return count;
}

/// The manifest compiled in beside the page, read as the web host reads it.
std::expected<sak::web_host::BundleManifest, QString> compiledManifest() {
    return sak::web_host::parseBundleManifest(
        compiledFiles().value(QString::fromLatin1(kManifestName)), flowsBundle());
}

/// One script element of an entry page: its src and its integrity attribute.
struct EntryScript {
    QString src;
    QString integrity;
};

/// The script elements of @p page in document order.
QList<EntryScript> entryScripts(const QString& page) {
    static const QRegularExpression kScript(QStringLiteral("<script\\b([^>]*)>"),
                                            QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression kSource(QStringLiteral("\\ssrc=\\x22([^\\x22]*)\\x22"));
    static const QRegularExpression kIntegrity(
        QStringLiteral("\\sintegrity=\\x22([^\\x22]*)\\x22"));
    QList<EntryScript> scripts;
    for (auto match = kScript.globalMatch(page); match.hasNext();) {
        const QString attributes = match.next().captured(1);
        EntryScript script;
        script.src = kSource.match(attributes).captured(1);
        script.integrity = kIntegrity.match(attributes).captured(1);
        scripts.append(script);
    }
    return scripts;
}

}  // namespace

class FlowsCanvasBundleTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void pageFilesHoldNoForbiddenSink();
    void bundleIsTheOneItsManifestPins();
    void entryPageIsFitToLoad();
    void entryScriptsAreTheManifestsInOrderWithTheirIntegrity();
    void entryPageCheckRefusesWithAReason();
    void manifestListsEveryFileWithItsHash();
    void sourceFolderIsWhatIsCompiledIn();
    void everyFilePassesTheInterceptor();
    void everyFileIsSevenBitAscii();
};

void FlowsCanvasBundleTests::pageFilesHoldNoForbiddenSink() {
    // The checker first: each way into script or markup a page could take, planted in a line
    // of its own, is caught.
    for (const char* planted : {"box.innerHTML = text;",
                                "box.outerHTML = text;",
                                "box.insertAdjacentHTML('beforeend', text);",
                                "document.write(text);",
                                "eval(text);",
                                "const run = new Function(text);",
                                "trustedTypes.createPolicy('mine', {});",
                                "box.style.cssText = text;",
                                "box.setAttribute('style', text);",
                                "fetch('https://example.invalid/');",
                                "new Worker('work.js');",
                                "localStorage.setItem('a', text);",
                                "<div onclick=\"go()\">",
                                "<p style=\"color:red\">",
                                "box.setAttribute('onload', f);",
                                "setTimeout('run()', 5);",
                                "<style>p{}</style>"}) {
        QVERIFY2(!forbiddenIn(QString::fromLatin1(planted)).isEmpty(), planted);
    }
    const QHash<QString, QByteArray> files = compiledFiles();
    QVERIFY(!files.isEmpty());
    for (auto it = files.cbegin(); it != files.cend(); ++it) {
        const QStringList found = forbiddenIn(QString::fromUtf8(it.value()));
        QVERIFY2(found.isEmpty(), qPrintable(it.key() + QStringLiteral(": ") + found.join(u' ')));
    }
}

// What WebHostView runs before it loads a TRUSTED page: the manifest parses, its csp is the one
// its scripts' hashes make, every listed file is the listed bytes, and the entry carries that
// policy. The policy it returns is the manifest's.
void FlowsCanvasBundleTests::bundleIsTheOneItsManifestPins() {
    const auto policy = sak::web_host::checkTrustedBundle(flowsBundle());
    // QVERIFY2 evaluates its message even when the check passes, so the error is read only when
    // there is one.
    QVERIFY2(policy.has_value(), qPrintable(policy ? QString() : policy.error()));
    const auto manifest = compiledManifest();
    QVERIFY2(manifest.has_value(), qPrintable(manifest ? QString() : manifest.error()));
    QCOMPARE(*policy, manifest->csp);
    QCOMPARE(*policy, sak::web_host::trustedCspFromManifest(*manifest));
    // Hash sources only: no qrc: script source.
    QVERIFY(policy->contains(QLatin1String("script-src 'sha256-")));
    QVERIFY(!policy->contains(QLatin1String("script-src qrc:")));
}

void FlowsCanvasBundleTests::entryPageIsFitToLoad() {
    const QByteArray entry = compiledFiles().value(flowsBundle().entry);
    QVERIFY(!entry.isEmpty());
    QVERIFY(sak::web_host::checkBundle(flowsBundle()).has_value());
    const auto manifest = compiledManifest();
    QVERIFY2(manifest.has_value(), qPrintable(manifest ? QString() : manifest.error()));
    const auto fit = sak::web_host::checkEntryPage(entry, manifest->csp);
    // QVERIFY2 evaluates its message even when the check passes, so the error is read only when
    // there is one (reading it from a value is undefined; it threw now and then on testpc1).
    QVERIFY2(fit.has_value(), qPrintable(fit ? QString() : fit.error()));
    // The checker first: an inline script, and a script element with text, are counted.
    QCOMPARE(inlineScripts(QStringLiteral("<script>go()</script>")), 1);
    QCOMPARE(inlineScripts(QStringLiteral("<script src=\"a.js\">go()</script>")), 1);
    QCOMPARE(inlineScripts(QStringLiteral("<script src=\"a.js\"></script>")), 0);
    QCOMPARE(inlineScripts(QString::fromUtf8(entry)), 0);
    // Every file the entry names is one of the bundle's own.
    static const QRegularExpression kReference(
        QStringLiteral(R"re((?:src|href)=\x22([^\x22]+)\x22)re"));
    const QHash<QString, QByteArray> files = compiledFiles();
    for (auto match = kReference.globalMatch(QString::fromUtf8(entry)); match.hasNext();) {
        const QString name = match.next().captured(1);
        QVERIFY2(files.contains(name), qPrintable(name));
    }
}

// The policy DLL's answers reach this module as values: a reason it made is read, copied and freed
// here, and a page it accepts or refuses is told apart by has_value() alone.
void FlowsCanvasBundleTests::entryPageCheckRefusesWithAReason() {
    const QByteArray app = QByteArrayLiteral("go();\n");
    const QString csp = sak::web_host::trustedCsp({sha256Of(app)});
    QVERIFY(csp.contains(QStringLiteral("'sha256-") +
                         QString::fromLatin1(sha256Of(app).toBase64()) + QLatin1Char('\'')));
    const QByteArray meta = sak::web_host::cspMetaElement(csp);
    const QByteArray script = QByteArrayLiteral("<script src=\"app.js\" integrity=\"sha256-") +
                              sha256Of(app).toBase64() + QByteArrayLiteral("\"></script>");
    const QByteArray head = QByteArrayLiteral("<!doctype html><html><head>");
    const QByteArray tail = QByteArrayLiteral("</head></html>");
    QVERIFY(sak::web_host::checkEntryPage(head + meta + script + tail, csp).has_value());
    // Read only when it is there: has_value() decides first.
    const auto refused_with_reason = [&csp](const QByteArray& page) {
        const auto checked = sak::web_host::checkEntryPage(page, csp);
        return !checked.has_value() && !checked.error().isEmpty();
    };
    QVERIFY(refused_with_reason(head + script + tail));
    QVERIFY(refused_with_reason(head + script + meta + tail));
    QVERIFY(refused_with_reason(head + meta + meta + script + tail));
    QVERIFY(refused_with_reason(head + meta + QByteArrayLiteral("<script>go()</script>") + tail));
    // A page carrying the policy of other scripts' hashes is refused under this one.
    const QString other = sak::web_host::trustedCsp({sha256Of(QByteArrayLiteral("stop();\n"))});
    QVERIFY(refused_with_reason(head + sak::web_host::cspMetaElement(other) + script + tail));
    sak::WebHostBundle wrong = flowsBundle();
    wrong.qrc_prefix = QStringLiteral("/web/Flows/");
    const auto bundle = sak::web_host::checkBundle(wrong);
    QVERIFY(!bundle.has_value());
    QVERIFY(bundle.error().contains(QStringLiteral("/web/Flows/")));
}

// Each script the entry loads is the manifest's, in the manifest's order, and carries
// integrity="sha256-<its hash>", which the CSP's hash sources match.
void FlowsCanvasBundleTests::entryScriptsAreTheManifestsInOrderWithTheirIntegrity() {
    // The checker first: a script element's src and integrity are read, in order.
    const QList<EntryScript> planted =
        entryScripts(QStringLiteral("<script src=\"a.js\" integrity=\"sha256-AA==\"></script>"
                                    "<script src=\"b.js\"></script>"));
    QCOMPARE(planted.size(), 2);
    QCOMPARE(planted.at(0).src, QStringLiteral("a.js"));
    QCOMPARE(planted.at(0).integrity, QStringLiteral("sha256-AA=="));
    QCOMPARE(planted.at(1).src, QStringLiteral("b.js"));
    QVERIFY(planted.at(1).integrity.isEmpty());

    const auto manifest = compiledManifest();
    QVERIFY2(manifest.has_value(), qPrintable(manifest ? QString() : manifest.error()));
    const QHash<QString, QByteArray> files = compiledFiles();
    const QList<EntryScript> scripts =
        entryScripts(QString::fromUtf8(files.value(flowsBundle().entry)));
    QStringList sources;
    for (const EntryScript& script : scripts) {
        sources.append(script.src);
        QVERIFY2(files.contains(script.src), qPrintable(script.src));
        const QString pinned = QStringLiteral("sha256-") +
                               QString::fromLatin1(sha256Of(files.value(script.src)).toBase64());
        QVERIFY2(script.integrity == pinned,
                 qPrintable(script.src + QStringLiteral(": ") + script.integrity));
    }
    QCOMPARE(sources, manifest->scripts);
}

void FlowsCanvasBundleTests::manifestListsEveryFileWithItsHash() {
    const auto manifest = compiledManifest();
    QVERIFY2(manifest.has_value(), qPrintable(manifest ? QString() : manifest.error()));
    const QHash<QString, QByteArray> files = compiledFiles();
    QVERIFY(files.contains(QString::fromLatin1(kManifestName)));
    // The checker first: the entry with one byte added, and a file the manifest does not list,
    // are refused.
    const QByteArray entry = files.value(flowsBundle().entry);
    QVERIFY(sak::web_host::checkBundleFile(*manifest, flowsBundle().entry, entry).has_value());
    QVERIFY(
        !sak::web_host::checkBundleFile(*manifest, flowsBundle().entry, entry + ' ').has_value());
    QVERIFY(!sak::web_host::checkBundleFile(*manifest, QStringLiteral("extra.js"), QByteArray())
                 .has_value());

    // Every file compiled in but the manifest itself is listed with its size and SHA-256, and
    // nothing else is listed.
    QSet<QString> listed;
    for (const sak::web_host::BundleFile& file : manifest->files) {
        listed.insert(file.path);
    }
    QSet<QString> compiled;
    for (auto it = files.cbegin(); it != files.cend(); ++it) {
        if (it.key() == QLatin1String(kManifestName)) {
            continue;
        }
        compiled.insert(it.key());
        const auto same = sak::web_host::checkBundleFile(*manifest, it.key(), it.value());
        QVERIFY2(same.has_value(), qPrintable(same ? QString() : same.error()));
    }
    QCOMPARE(listed, compiled);
}

void FlowsCanvasBundleTests::sourceFolderIsWhatIsCompiledIn() {
    // A file added to the page's folder but left out of the .qrc would never ship.
    QSet<QString> on_disk;
    QDirIterator it(sourceFolder(), QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        on_disk.insert(QDir(sourceFolder()).relativeFilePath(it.next()));
    }
    const QList<QString> compiled = compiledFiles().keys();
    QCOMPARE(on_disk, QSet<QString>(compiled.cbegin(), compiled.cend()));
}

void FlowsCanvasBundleTests::everyFilePassesTheInterceptor() {
    const QHash<QString, QByteArray> files = compiledFiles();
    for (auto it = files.cbegin(); it != files.cend(); ++it) {
        const QUrl url(QStringLiteral("qrc:/web/flows/") + it.key());
        const auto passed =
            sak::web_host::checkTrustedRequest(url, QByteArrayLiteral("GET"), flowsBundle());
        QVERIFY2(passed.has_value(),
                 qPrintable(it.key() + QStringLiteral(": ") +
                            (passed ? QString() : passed.error())));
    }
}

void FlowsCanvasBundleTests::everyFileIsSevenBitAscii() {
    // The manifest is compiled in with the page, so it is read here too.
    const QHash<QString, QByteArray> files = compiledFiles();
    for (auto it = files.cbegin(); it != files.cend(); ++it) {
        const bool ascii = std::ranges::all_of(it.value(), [](char byte) {
            return static_cast<unsigned char>(byte) <= kHighestAscii;
        });
        QVERIFY2(ascii, qPrintable(it.key()));
    }
}

QTEST_GUILESS_MAIN(FlowsCanvasBundleTests)
#include "test_flows_canvas_bundle.moc"
