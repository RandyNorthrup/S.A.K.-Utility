// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_fuzz_html_scanner.cpp
/// @brief Mutation-fuzz of the tag scanner for untrusted html (sak::html::sanitizeHtml).
///
/// An email body is attacker-controlled, and the scanner is the web host's last word on its tags
/// before Chromium parses them (behind the CSP meta, JavaScript off and refused navigation). The
/// seeds are the table's hard cases: tags in comments, mixed case, unquoted and unclosed
/// attributes, split and malformed meta, a base without '>'. Every input, malformed or not, must
/// keep the invariants of html_scanner_invariants.h: every '<' starts a tag, no forbidden
/// element and no on... attribute survive, the output grows at most linearly, and a second pass
/// changes nothing. "No crash / no hang" is implicit: a fault never returns, and a hang trips the
/// CTest timeout with the fixed seed of fuzz_harness.h.

#include "sak/html_scanner.h"

#include "../fuzz/fuzz_harness.h"
#include "../support/html_scanner_invariants.h"

#include <QByteArray>
#include <QString>
#include <QtTest/QtTest>

#include <vector>

namespace {

std::vector<QByteArray> sanitizerCorpus() {
    return {
        QByteArray(),
        QByteArray("<p>Hello, technician. Your ticket is resolved.</p>"),
        QByteArray("<script>alert(1)</script>"),
        QByteArray("<SCRIPT type=x>a</ScRiPt>b"),
        QByteArray("<!-- <script>x</script> -->text"),
        QByteArray("a<!-- never closed <script>"),
        QByteArray("<scr<script>ipt>alert(1)</script>"),
        QByteArray("<img src=x onerror=alert(1)>"),
        QByteArray("<div onclick = \"x\" ONMOUSEOVER='y' data-on=\"z\">"),
        QByteArray("<meta http-equiv=\"refresh\" content=\"0;url=https://x\">"),
        QByteArray("<meta http-equiv=\"refresh<p>x</p>"),
        QByteArray("<me<meta>ta http-equiv=refresh>"),
        QByteArray("a<base href=\"https://evil/\""),
        QByteArray("<link rel=stylesheet href=x><iframe src=x></iframe><object data=x></object>"),
        QByteArray("<embed src=x></IFRAME><frameset><frame src=x><applet code=x><portal src=x>"),
        QByteArray("<style>x<y</style><style>@import url(http://x)</style>"),
        QByteArray("<a href=\"https://example.com/?a=1&amp;b=2\" title='q\"x' b=`x`>x</a>"),
        QByteArray("<!DOCTYPE html><?xml version=\"1.0\"?><html><body>t</body></html>"),
        QByteArray("</>x</ y><p \"x\"=1 a/b><br/><br />"),
        QByteArray("<img src=\"cid:a@x\"><div style=\"background:url(cid:b)\">"),
        QByteArray("plain text with < and > and & but no tags at all"),
    };
}

QString sanitizerInvariant(const QByteArray& bytes) {
    const QString input = QString::fromUtf8(bytes);
    return sak::html::test::sanitizerInvariantBroken(input, sak::html::sanitizeHtml(input));
}

QByteArray failureBanner(const sak::fuzz::FuzzOutcome& outcome) {
    return QStringLiteral("fuzz failed after %1 inputs: %2\n  reproducer bytes (hex): %3")
        .arg(outcome.iterations_run)
        .arg(outcome.failure_detail, sak::fuzz::reproducerHex(outcome.failing_input))
        .toUtf8();
}

}  // namespace

class HtmlScannerFuzzTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void everyInputKeepsTheInvariants() {
        const std::vector<QByteArray> corpus = sanitizerCorpus();
        const sak::fuzz::FuzzOutcome outcome = sak::fuzz::run(
            corpus, sanitizerInvariant, sak::fuzz::iterationsFromEnv(), sak::fuzz::seedFromEnv());
        if (!outcome.ok) {
            const QByteArray banner = failureBanner(outcome);
            QVERIFY2(false, banner.constData());
        }
        // A harness that silently ran nothing cannot pass: the seeds, then every mutant.
        QCOMPARE(outcome.iterations_run,
                 static_cast<int>(corpus.size()) + sak::fuzz::iterationsFromEnv());
    }
};

QTEST_GUILESS_MAIN(HtmlScannerFuzzTests)
#include "test_fuzz_html_scanner.moc"
