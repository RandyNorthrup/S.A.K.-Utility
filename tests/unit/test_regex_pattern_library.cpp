// Copyright (c) 2025-2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_regex_pattern_library.cpp
/// @brief Unit tests for RegexPatternLibrary built-in and custom pattern management

#include "sak/app_paths.h"
#include "sak/no_follow_fs.h"
#include "sak/regex_pattern_library.h"

#include "../support/junction_fixture.h"

#include <QDir>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest/QtTest>

class RegexPatternLibraryTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void init();  // Runs before each test method to reset persistent state

    // -- Built-in Patterns --
    void builtinPatterns_count();
    void builtinPatterns_haveExpectedKeys();
    void builtinPatterns_startDisabled();
    void builtinPatterns_validRegex();

    // -- Enable / Disable --
    void setPatternEnabled_builtin();
    void setPatternEnabled_emitsSignal();
    void setPatternEnabled_unknownKeyNoOp();

    // -- Combined Pattern --
    void combinedPattern_emptyWhenNoneActive();
    void combinedPattern_singleActive();
    void combinedPattern_multipleActive();

    // -- Active Count --
    void activeCount_initiallyZero();
    void activeCount_increments();
    void activeCount_decrements();

    // -- Clear All --
    void clearAll_disablesEverything();
    void clearAll_emitsSignal();

    // -- Custom Pattern CRUD --
    void addCustomPattern_basic();
    void addCustomPattern_duplicateKeyRejected();
    void addCustomPattern_builtinKeyConflictRejected();
    void addCustomPattern_invalidRegexRejected();
    void addCustomPattern_emitsSignal();

    void removeCustomPattern_existing();
    void removeCustomPattern_nonExistent();
    void removeCustomPattern_emitsSignal();

    void updateCustomPattern_existing();
    void updateCustomPattern_invalidRegexRejected();
    void updateCustomPattern_nonExistent();
    void updateCustomPattern_emitsSignal();

    // -- Custom Pattern Enable/Disable --
    void customPattern_enableDisable();
    void customPattern_inCombinedPattern();

    // -- Pattern Validation Helpers --
    void builtinEmailPattern_matchesEmail();
    void builtinUrlPattern_matchesUrl();
    void builtinIpv4Pattern_matchesIp();

    // -- Persistence (regression: inverted-assert crash + atomic save) --
    void construction_withNoSavedPatternsDoesNotAbort();
    void persistence_roundTripSavesAndLoads();
    void persistence_saveEmptyListDoesNotAbort();
    void persistence_refusesAJunctionAtItsName();
    void persistence_isNeverWrittenThroughAJunctionedFolder();
};

// -- Per-test Cleanup ---------------------------------------------------------

void RegexPatternLibraryTests::init() {
    // Remove any persisted custom patterns file before each test to avoid
    // cross-contamination between test methods.  Mirror the same path logic
    // that RegexPatternLibrary's constructor uses.
    const QString appDir = QCoreApplication::applicationDirPath();
    QFile::remove(appDir + "/custom_regex_patterns.json");
    QFile::remove(QDir(appDir).filePath(QStringLiteral("data/config/custom_regex_patterns.json")));
    // removeTree, not QFile::remove: a crashed run of the junction test can leave a junction
    // here, and removeTree removes the link itself, never what it points at.
    (void)sak::no_follow::removeTree(QDir(sak::app_paths::configDirectory())
                                         .filePath(QStringLiteral("custom_regex_patterns.json")));
}

// -- Built-in Patterns -------------------------------------------------------

void RegexPatternLibraryTests::builtinPatterns_count() {
    sak::RegexPatternLibrary lib(nullptr);
    QCOMPARE(lib.builtinPatterns().size(), 8);
}

void RegexPatternLibraryTests::builtinPatterns_haveExpectedKeys() {
    sak::RegexPatternLibrary lib(nullptr);
    const auto patterns = lib.builtinPatterns();

    QSet<QString> keys;
    for (const auto& p : patterns) {
        keys.insert(p.key);
    }

    QVERIFY(keys.contains("emails"));
    QVERIFY(keys.contains("urls"));
    QVERIFY(keys.contains("ipv4"));
    QVERIFY(keys.contains("phone"));
    QVERIFY(keys.contains("dates"));
    QVERIFY(keys.contains("numbers"));
    QVERIFY(keys.contains("hex"));
    QVERIFY(keys.contains("words"));
}

void RegexPatternLibraryTests::builtinPatterns_startDisabled() {
    sak::RegexPatternLibrary lib(nullptr);
    const auto patterns = lib.builtinPatterns();

    for (const auto& p : patterns) {
        QVERIFY2(!p.enabled, qPrintable(QString("Built-in '%1' should start disabled").arg(p.key)));
    }
}

void RegexPatternLibraryTests::builtinPatterns_validRegex() {
    sak::RegexPatternLibrary lib(nullptr);
    const auto patterns = lib.builtinPatterns();

    for (const auto& p : patterns) {
        QRegularExpression regex(p.pattern);
        QVERIFY2(regex.isValid(),
                 qPrintable(QString("Built-in '%1' pattern should be valid regex: %2")
                                .arg(p.key, regex.errorString())));
    }
}

// -- Enable / Disable --------------------------------------------------------

void RegexPatternLibraryTests::setPatternEnabled_builtin() {
    sak::RegexPatternLibrary lib(nullptr);

    lib.setPatternEnabled("emails", true);

    const auto patterns = lib.builtinPatterns();
    for (const auto& p : patterns) {
        if (p.key == "emails") {
            QVERIFY(p.enabled);
        } else {
            QVERIFY(!p.enabled);
        }
    }
}

void RegexPatternLibraryTests::setPatternEnabled_emitsSignal() {
    sak::RegexPatternLibrary lib(nullptr);
    QSignalSpy spy(&lib, &sak::RegexPatternLibrary::patternsChanged);

    lib.setPatternEnabled("emails", true);

    QCOMPARE(spy.count(), 1);
}

void RegexPatternLibraryTests::setPatternEnabled_unknownKeyNoOp() {
    sak::RegexPatternLibrary lib(nullptr);
    QSignalSpy spy(&lib, &sak::RegexPatternLibrary::patternsChanged);

    lib.setPatternEnabled("nonexistent_key", true);

    // No signal emitted for unknown keys
    QCOMPARE(spy.count(), 0);
}

// -- Combined Pattern --------------------------------------------------------

void RegexPatternLibraryTests::combinedPattern_emptyWhenNoneActive() {
    sak::RegexPatternLibrary lib(nullptr);
    QVERIFY(lib.combinedPattern().isEmpty());
}

void RegexPatternLibraryTests::combinedPattern_singleActive() {
    sak::RegexPatternLibrary lib(nullptr);
    lib.setPatternEnabled("emails", true);

    const QString combined = lib.combinedPattern();
    QVERIFY(!combined.isEmpty());
    // The single active builtin, wrapped as (?:%1); pin the whole deterministic pattern.
    // (Escaped string, not R"(...)", so lizard tokenizes past the {2,} braces correctly.)
    QCOMPARE(combined, QStringLiteral("(?:\\b[A-Za-z0-9._%+-]+@[A-Za-z0-9.-]+\\.[A-Za-z]{2,}\\b)"));

    // The combined pattern should be a valid regex
    QRegularExpression regex(combined);
    QVERIFY(regex.isValid());
}

void RegexPatternLibraryTests::combinedPattern_multipleActive() {
    sak::RegexPatternLibrary lib(nullptr);
    lib.setPatternEnabled("emails", true);
    lib.setPatternEnabled("urls", true);

    const QString combined = lib.combinedPattern();
    QVERIFY(!combined.isEmpty());
    // Both builtins in declaration order (emails then urls), each wrapped, joined by one '|'.
    QCOMPARE(combined,
             QStringLiteral("(?:\\b[A-Za-z0-9._%+-]+@[A-Za-z0-9.-]+\\.[A-Za-z]{2,}\\b)|"
                            "(?:https?://[^\\s]+)"));

    QRegularExpression regex(combined);
    QVERIFY(regex.isValid());
}

// -- Active Count ------------------------------------------------------------

void RegexPatternLibraryTests::activeCount_initiallyZero() {
    sak::RegexPatternLibrary lib(nullptr);
    QCOMPARE(lib.activeCount(), 0);
}

void RegexPatternLibraryTests::activeCount_increments() {
    sak::RegexPatternLibrary lib(nullptr);

    lib.setPatternEnabled("emails", true);
    QCOMPARE(lib.activeCount(), 1);

    lib.setPatternEnabled("urls", true);
    QCOMPARE(lib.activeCount(), 2);
}

void RegexPatternLibraryTests::activeCount_decrements() {
    sak::RegexPatternLibrary lib(nullptr);

    lib.setPatternEnabled("emails", true);
    lib.setPatternEnabled("urls", true);
    QCOMPARE(lib.activeCount(), 2);

    lib.setPatternEnabled("emails", false);
    QCOMPARE(lib.activeCount(), 1);
}

// -- Clear All ---------------------------------------------------------------

void RegexPatternLibraryTests::clearAll_disablesEverything() {
    sak::RegexPatternLibrary lib(nullptr);

    lib.setPatternEnabled("emails", true);
    lib.setPatternEnabled("urls", true);
    lib.setPatternEnabled("ipv4", true);

    lib.clearAll();

    QCOMPARE(lib.activeCount(), 0);
    QVERIFY(lib.combinedPattern().isEmpty());
}

void RegexPatternLibraryTests::clearAll_emitsSignal() {
    sak::RegexPatternLibrary lib(nullptr);
    QSignalSpy spy(&lib, &sak::RegexPatternLibrary::patternsChanged);

    lib.clearAll();

    QCOMPARE(spy.count(), 1);
}

// -- Custom Pattern CRUD -----------------------------------------------------

void RegexPatternLibraryTests::addCustomPattern_basic() {
    sak::RegexPatternLibrary lib(nullptr);

    lib.addCustomPattern("test_custom", "Test Custom", R"(\btest\b)");

    const auto customs = lib.customPatterns();
    QCOMPARE(customs.size(), 1);
    QCOMPARE(customs[0].key, "test_custom");
    QCOMPARE(customs[0].label, "Test Custom");
    QCOMPARE(customs[0].pattern, R"(\btest\b)");
    QCOMPARE(customs[0].enabled, false);  // Starts disabled
}

void RegexPatternLibraryTests::addCustomPattern_duplicateKeyRejected() {
    sak::RegexPatternLibrary lib(nullptr);

    lib.addCustomPattern("my_pattern", "Pattern 1", R"(abc)");
    lib.addCustomPattern("my_pattern", "Pattern 2", R"(def)");

    // Only the first should be added
    QCOMPARE(lib.customPatterns().size(), 1);
    QCOMPARE(lib.customPatterns()[0].label, "Pattern 1");
}

void RegexPatternLibraryTests::addCustomPattern_builtinKeyConflictRejected() {
    sak::RegexPatternLibrary lib(nullptr);

    // "emails" is a built-in key
    lib.addCustomPattern("emails", "My emails", R"(test@test\.com)");

    QCOMPARE(lib.customPatterns().size(), 0);
}

void RegexPatternLibraryTests::addCustomPattern_invalidRegexRejected() {
    sak::RegexPatternLibrary lib(nullptr);

    // Both are invalid PCRE: "(unclosed" has an unclosed group and "[invalid" an
    // unterminated character class. Confirm the invalidity is real (control) before
    // asserting the effect, so the test cannot pass because the inputs were accidentally
    // valid.
    QVERIFY(!QRegularExpression(QStringLiteral("(unclosed")).isValid());
    QVERIFY(!QRegularExpression(QStringLiteral("[invalid")).isValid());

    // addCustomPattern rejects an invalid regex (its isValid() gate), so neither reaches
    // the custom set. The prior body checked `size() >= 0` inside a branch that never ran
    // -- a double tautology; pin that NOTHING was added.
    lib.addCustomPattern("bad_regex", "Bad", QStringLiteral("(unclosed"));
    lib.addCustomPattern("bad2", "Bad2", QStringLiteral("[invalid"));
    QCOMPARE(lib.customPatterns().size(), 0);
}

void RegexPatternLibraryTests::addCustomPattern_emitsSignal() {
    sak::RegexPatternLibrary lib(nullptr);
    QSignalSpy spy(&lib, &sak::RegexPatternLibrary::patternsChanged);

    lib.addCustomPattern("sig_test", "Signal Test", R"(test)");

    QCOMPARE(spy.count(), 1);
}

void RegexPatternLibraryTests::removeCustomPattern_existing() {
    sak::RegexPatternLibrary lib(nullptr);
    lib.addCustomPattern("removable", "Removable", R"(remove)");

    QCOMPARE(lib.customPatterns().size(), 1);

    lib.removeCustomPattern("removable");

    QCOMPARE(lib.customPatterns().size(), 0);
}

void RegexPatternLibraryTests::removeCustomPattern_nonExistent() {
    sak::RegexPatternLibrary lib(nullptr);

    // Should not crash or emit
    QSignalSpy spy(&lib, &sak::RegexPatternLibrary::patternsChanged);
    lib.removeCustomPattern("nonexistent");

    QCOMPARE(spy.count(), 0);
}

void RegexPatternLibraryTests::removeCustomPattern_emitsSignal() {
    sak::RegexPatternLibrary lib(nullptr);
    lib.addCustomPattern("to_remove", "To Remove", R"(test)");

    QSignalSpy spy(&lib, &sak::RegexPatternLibrary::patternsChanged);
    lib.removeCustomPattern("to_remove");

    QCOMPARE(spy.count(), 1);
}

void RegexPatternLibraryTests::updateCustomPattern_existing() {
    sak::RegexPatternLibrary lib(nullptr);
    lib.addCustomPattern("updatable", "Original", R"(original)");

    lib.updateCustomPattern("updatable", "Updated", R"(updated)");

    const auto customs = lib.customPatterns();
    QCOMPARE(customs.size(), 1);
    QCOMPARE(customs[0].label, "Updated");
    QCOMPARE(customs[0].pattern, R"(updated)");
}

void RegexPatternLibraryTests::updateCustomPattern_invalidRegexRejected() {
    sak::RegexPatternLibrary lib(nullptr);
    lib.addCustomPattern("stable", "Stable", R"(valid)");

    // Attempt update with invalid regex
    lib.updateCustomPattern("stable", "Bad", "[invalid");

    // Pattern should remain unchanged
    const auto customs = lib.customPatterns();
    QCOMPARE(customs[0].pattern, R"(valid)");
}

void RegexPatternLibraryTests::updateCustomPattern_nonExistent() {
    sak::RegexPatternLibrary lib(nullptr);
    QSignalSpy spy(&lib, &sak::RegexPatternLibrary::patternsChanged);

    // Should not crash, should not emit patternsChanged
    lib.updateCustomPattern("ghost", "Ghost", R"(ghost)");

    QCOMPARE(spy.count(), 0);
}

void RegexPatternLibraryTests::updateCustomPattern_emitsSignal() {
    sak::RegexPatternLibrary lib(nullptr);
    lib.addCustomPattern("emitter", "Emitter", R"(emit)");

    QSignalSpy spy(&lib, &sak::RegexPatternLibrary::patternsChanged);
    lib.updateCustomPattern("emitter", "Emitted", R"(emitted)");

    QCOMPARE(spy.count(), 1);
}

// -- Custom Pattern Enable/Disable -------------------------------------------

void RegexPatternLibraryTests::customPattern_enableDisable() {
    sak::RegexPatternLibrary lib(nullptr);
    lib.addCustomPattern("toggleable", "Toggleable", R"(toggle)");

    // Enable
    lib.setPatternEnabled("toggleable", true);
    QCOMPARE(lib.activeCount(), 1);

    // Disable
    lib.setPatternEnabled("toggleable", false);
    QCOMPARE(lib.activeCount(), 0);
}

void RegexPatternLibraryTests::customPattern_inCombinedPattern() {
    sak::RegexPatternLibrary lib(nullptr);
    lib.addCustomPattern("custom_active", "Custom Active", R"(custom_match)");

    lib.setPatternEnabled("custom_active", true);
    const QString combined = lib.combinedPattern();

    QVERIFY(!combined.isEmpty());
    QCOMPARE(combined, QStringLiteral("(?:custom_match)"));

    QRegularExpression regex(combined);
    QVERIFY(regex.isValid());
}

// -- Pattern Validation Helpers ----------------------------------------------

void RegexPatternLibraryTests::builtinEmailPattern_matchesEmail() {
    sak::RegexPatternLibrary lib(nullptr);
    const auto patterns = lib.builtinPatterns();

    QString emailPattern;
    for (const auto& p : patterns) {
        if (p.key == "emails") {
            emailPattern = p.pattern;
            break;
        }
    }
    QVERIFY(!emailPattern.isEmpty());

    QRegularExpression regex(emailPattern);
    QVERIFY(regex.match("user@example.com").hasMatch());
    QVERIFY(regex.match("first.last@domain.org").hasMatch());
    QVERIFY(!regex.match("not-an-email").hasMatch());
}

void RegexPatternLibraryTests::builtinUrlPattern_matchesUrl() {
    sak::RegexPatternLibrary lib(nullptr);
    const auto patterns = lib.builtinPatterns();

    QString urlPattern;
    for (const auto& p : patterns) {
        if (p.key == "urls") {
            urlPattern = p.pattern;
            break;
        }
    }
    QVERIFY(!urlPattern.isEmpty());

    QRegularExpression regex(urlPattern);
    QVERIFY(regex.match("https://example.com").hasMatch());
    QVERIFY(regex.match("http://test.org/path").hasMatch());
    QVERIFY(!regex.match("ftp://files.net").hasMatch());
}

void RegexPatternLibraryTests::builtinIpv4Pattern_matchesIp() {
    sak::RegexPatternLibrary lib(nullptr);
    const auto patterns = lib.builtinPatterns();

    QString ipPattern;
    for (const auto& p : patterns) {
        if (p.key == "ipv4") {
            ipPattern = p.pattern;
            break;
        }
    }
    QVERIFY(!ipPattern.isEmpty());

    QRegularExpression regex(ipPattern);
    QVERIFY(regex.match("192.168.1.1").hasMatch());
    QVERIFY(regex.match("10.0.0.255").hasMatch());
    QVERIFY(!regex.match("abc.def.ghi.jkl").hasMatch());
}

// -- Persistence -------------------------------------------------------------

void RegexPatternLibraryTests::construction_withNoSavedPatternsDoesNotAbort() {
    // init() has removed any persisted file, so the constructor's
    // loadCustomPatterns() runs against an empty list. This must not abort
    // (a prior inverted Q_ASSERT(!m_custom_patterns.empty()) crashed every
    // debug-build construction of the library).
    sak::RegexPatternLibrary lib(nullptr);
    QCOMPARE(lib.customPatterns().size(), 0);
}

void RegexPatternLibraryTests::persistence_roundTripSavesAndLoads() {
    {
        sak::RegexPatternLibrary lib(nullptr);
        lib.addCustomPattern("persisted", "Persisted", R"(persist\d+)");
        QCOMPARE(lib.customPatterns().size(), 1);
    }
    // A fresh instance must reload the pattern saved by the previous one.
    sak::RegexPatternLibrary reloaded(nullptr);
    const auto customs = reloaded.customPatterns();
    QCOMPARE(customs.size(), 1);
    QCOMPARE(customs[0].key, QStringLiteral("persisted"));
    QCOMPARE(customs[0].pattern, QStringLiteral(R"(persist\d+)"));
}

void RegexPatternLibraryTests::persistence_saveEmptyListDoesNotAbort() {
    {
        sak::RegexPatternLibrary lib(nullptr);
        lib.addCustomPattern("temp", "Temp", R"(temp)");
        // Removing the last pattern persists an empty list; the old inverted
        // assert in saveCustomPatterns() aborted on exactly this path.
        lib.removeCustomPattern("temp");
        QCOMPARE(lib.customPatterns().size(), 0);
    }
    sak::RegexPatternLibrary reloaded(nullptr);
    QCOMPARE(reloaded.customPatterns().size(), 0);
}

// Owner ruling 2026-11-11: the custom patterns file is in the data folder, which an elevated
// process writes, so it is staged in the held config folder and published by name. A junction
// planted at its name is never written through: NTFS will not rename a file over a folder, so
// the save fails and the add is not applied, the junction stays, nothing is left staged, and the
// folder it points at is untouched.
void RegexPatternLibraryTests::persistence_refusesAJunctionAtItsName() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString canary = root.filePath(QStringLiteral("canary"));
    const QString canary_name = QStringLiteral("canary.txt");
    const QByteArray canary_bytes = QByteArrayLiteral("must stay exactly this");
    QVERIFY(sak::test::createCanary(canary, canary_name, canary_bytes));
    const QString config = sak::app_paths::configDirectory();
    QVERIFY(!config.isEmpty() && QDir().mkpath(config));
    const QString stored = QDir(config).filePath(QStringLiteral("custom_regex_patterns.json"));
    QVERIFY(sak::test::createJunction(stored, canary));
    const auto cleanup = qScopeGuard([&stored] { (void)sak::no_follow::removeTree(stored); });

    sak::RegexPatternLibrary lib(nullptr);
    const QSignalSpy changed(&lib, &sak::RegexPatternLibrary::patternsChanged);
    lib.addCustomPattern("linked", "Linked", R"(linked\d+)");

    QCOMPARE(lib.customPatterns().size(), 0);
    QCOMPARE(changed.count(), 0);
    QVERIFY2(sak::no_follow::entryKind(stored) == sak::no_follow::EntryKind::Link,
             "the junction at the patterns file is gone");
    QVERIFY(QDir(config)
                .entryList({QStringLiteral("*.sakpart")}, QDir::Files | QDir::Hidden)
                .isEmpty());
    QVERIFY2(sak::test::canaryIntact(canary, canary_name, canary_bytes),
             "the patterns were written through the junction");
    QCOMPARE(QDir(canary)
                 .entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System)
                 .size(),
             1);
}

// The patterns file is staged in its folder held without following a link. The folder is an
// ordinary one when the library opens it and is swapped for a junction to another folder before
// a pattern is added: the save is refused, the add is not applied, and nothing lands where the
// junction points (QSaveFile wrote through it).
void RegexPatternLibraryTests::persistence_isNeverWrittenThroughAJunctionedFolder() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString canary = root.filePath(QStringLiteral("canary"));
    const QString canary_name = QStringLiteral("canary.txt");
    const QByteArray canary_bytes = QByteArrayLiteral("must stay exactly this");
    QVERIFY(sak::test::createCanary(canary, canary_name, canary_bytes));
    const QString folder = root.filePath(QStringLiteral("cfg"));

    sak::RegexPatternLibrary lib(
        QDir(folder).filePath(QStringLiteral("custom_regex_patterns.json")));
    QVERIFY(QFileInfo(folder).isDir());
    QVERIFY(sak::no_follow::removeTree(folder).has_value());
    QVERIFY(sak::test::createJunction(folder, canary));

    const QSignalSpy changed(&lib, &sak::RegexPatternLibrary::patternsChanged);
    lib.addCustomPattern("linked", "Linked", R"(linked\d+)");

    QCOMPARE(lib.customPatterns().size(), 0);
    QCOMPARE(changed.count(), 0);
    QVERIFY2(sak::test::canaryIntact(canary, canary_name, canary_bytes),
             "the patterns were written through the junction");
    QCOMPARE(QDir(canary)
                 .entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System)
                 .size(),
             1);
}

QTEST_GUILESS_MAIN(RegexPatternLibraryTests)
#include "test_regex_pattern_library.moc"
