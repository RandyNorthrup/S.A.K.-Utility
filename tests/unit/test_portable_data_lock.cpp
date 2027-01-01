// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_portable_data_lock.cpp
/// @brief Every test that reaches the portable data tree carries its RESOURCE_LOCK.
///
/// Every test executable runs from the one Release output directory, so all of them share
/// <exe dir>/data: data/config/Utility.ini (ConfigManager) and data/config/ui_state.ini
/// (PortableSettings) among it. Two tests that write there at once overwrite each other: on
/// 2026-11-29 test_organizer_panel, unlocked, built a real explorer panel beside
/// test_file_management_explorer_panel and wrote back the favorites the explorer test had just
/// reordered. This reads tests/CMakeLists.txt and the sources, and fails for any registered test
/// whose executable reaches that tree while the test is in neither _sak_lock_portable_data_root
/// nor _sak_run_serial.
///
/// The tree holds the chat store's default root too, data/ai_sessions
/// (sak::ai::sessionRootDirectory), where a ConversationStore built without a root writes its
/// sessions and manifests. Until 2026-12-02 this check did not see it: AiAssistantPanel builds its
/// stores there and names none of the ini writers, so the two suites that reach it were locked
/// only by hand, and dropping either from the lock passed.
///
/// "Reaches" is decided from the text, in two steps:
///  - a source of the executable names PortableSettings, ConfigManager, uiStateFilePath or a
///    theme-preference function (initializeAppTheme, setThemePreference, savedThemePreference),
///    or uses the default chat store root (defaultStoreUse);
///  - or it includes sak/<module>.h or sak/<folders>/<module>.h, and src/.../<module>.cpp names
///    PortableSettings, ConfigManager::instance or uiStateFilePath, or uses the default chat
///    store root (one hop; kExemptModules lists the modules whose use never reaches a test that
///    only includes them, each with its reason).
/// A source is the executable's .cpp and every file under tests/ it includes with
/// #include "..." (support/..., or a name beside the including file), transitively: a suite that
/// reaches the tree only through a support header is seen, and the reason names that header
/// ("through support/<name>.h"). Until 2026-12-05 only the .cpp files were read.
/// Line comments are left out of the match.
///
/// Known limits, both of reading text: a root that is empty only at run time (a variable that
/// happens to hold "") is not seen as the default root, and a test that redirects the default root
/// (ConversationStore::setDefaultRootDirectoryForTesting) still counts when it includes a module
/// that builds a store there. theRuleSeesTheChatStore fails if the panel stops being seen as a
/// writer, for example when its store moves to a module that takes its root from the caller.

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QRegularExpression>
#include <QSet>
#include <QStringList>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <array>
#include <initializer_list>
#include <utility>

namespace {

struct Exemption {
    const char* module;
    const char* reason;
};

/// Product modules that name the data tree's writers without a test that merely includes them
/// reaching those writers. Keep it short; every entry says why.
constexpr std::array kExemptModules{
    Exemption{"app_paths",
              "defines the data tree's paths (uiStateFilePath among them) and writes neither "
              "ini file; the writers that use those paths are what this check follows"},
    Exemption{"windows11_theme",
              "only initializeAppTheme, setThemePreference and savedThemePreference touch the "
              "configuration, and a test that calls one names it, which the direct rule catches"},
    Exemption{"ai_paths",
              "defines the chat store's default root (sessionRootDirectory) and writes nothing; "
              "the store built on it is what this check follows"},
    Exemption{"ai_conversation_store",
              "the store writes where its caller roots it; a test that builds one on the default "
              "root names that use, which the direct rule catches, and the AI suites that only "
              "include it root their stores in temporary folders"},
};

/// What a test's own source names when it reaches the tree itself.
const QRegularExpression& testReaches() {
    static const QRegularExpression pattern(
        QStringLiteral(R"(\b(PortableSettings|ConfigManager|uiStateFilePath|initializeAppTheme|)"
                       R"(setThemePreference|savedThemePreference)\b)"));
    return pattern;
}

/// What a product module names when it writes the tree.
const QRegularExpression& moduleWrites() {
    static const QRegularExpression pattern(
        QStringLiteral(R"(\b(PortableSettings|ConfigManager::instance|uiStateFilePath)\b)"));
    return pattern;
}

/// A use of the chat store's default root, data/ai_sessions: naming sessionRootDirectory or
/// ConversationStore::defaultRootDirectory, or building a ConversationStore with no root (none,
/// QString() or {}), which falls back to it. A store given a root, a declaration and a pointer type
/// do not match.
const QRegularExpression& defaultStoreUse() {
    static const QRegularExpression pattern(QStringLiteral(
        R"re(\b(?:sessionRootDirectory|ConversationStore::defaultRootDirectory)\b|)re"
        R"re(make_(?:unique|shared)<(?:sak::)?(?:ai::)?ConversationStore>\(\s*)re"
        R"re((?:QString\s*(?:\(\s*\)|\{\s*\})|\{\s*\})?\s*\)|)re"
        R"re(\bConversationStore\s+\w+\s*;|)re"
        R"re(\bConversationStore(?:\s+\w+)?\s*[({]\s*(?:QString\s*(?:\(\s*\)|\{\s*\})|\{\s*\})?)re"
        R"re(\s*[)}])re"));
    return pattern;
}

QString repoPath(const QString& relative) {
    return QDir(QStringLiteral(SAK_REPO_ROOT)).filePath(relative);
}

QString readText(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QString::fromUtf8(file.readAll());
}

QString withoutLineComments(QString text) {
    static const QRegularExpression line_comment(QStringLiteral(R"(//[^\n]*)"));
    return text.remove(line_comment);
}

/// The names in `set(<variable> ...)` and in every `list(APPEND <variable> ...)` (a test registered
/// only in some builds, such as the web host's, is appended where it is registered), or an empty
/// set when the variable is not set there.
QSet<QString> listedIn(const QString& cmake, const QString& variable) {
    const QString name = QRegularExpression::escape(variable);
    const QRegularExpression set_call(QStringLiteral(R"(set\(%1\s([^)]*)\))").arg(name));
    const QRegularExpression append_call(QStringLiteral(R"(list\(APPEND %1\s([^)]*)\))").arg(name));
    const QRegularExpressionMatch match = set_call.match(cmake);
    if (!match.hasMatch()) {
        return {};
    }
    static const QRegularExpression spaces(QStringLiteral(R"(\s+)"));
    QStringList names = match.captured(1).split(spaces, Qt::SkipEmptyParts);
    for (auto it = append_call.globalMatch(cmake); it.hasNext();) {
        names.append(it.next().captured(1).split(spaces, Qt::SkipEmptyParts));
    }
    return {names.cbegin(), names.cend()};
}

/// Every test executable and its .cpp sources, as paths relative to tests/.
QHash<QString, QStringList> executableSources(const QString& cmake) {
    QHash<QString, QStringList> sources;
    static const QRegularExpression add_executable(
        QStringLiteral(R"(add_executable\((test_\w+)\s([^)]*)\))"));
    for (auto it = add_executable.globalMatch(cmake); it.hasNext();) {
        const QRegularExpressionMatch match = it.next();
        QStringList cpp;
        const QStringList words = match.captured(2).split(
            QRegularExpression(QStringLiteral(R"(\s+)")), Qt::SkipEmptyParts);
        for (const QString& word : words) {
            if (word.endsWith(QStringLiteral(".cpp"))) {
                cpp.append(word);
            }
        }
        sources.insert(match.captured(1), cpp);
    }
    return sources;
}

/// Every registered test and the executable it runs.
QList<std::pair<QString, QString>> registeredTests(const QString& cmake) {
    QList<std::pair<QString, QString>> tests;
    static const QRegularExpression add_test(
        QStringLiteral(R"(add_test\(\s*NAME\s+(\w+)\s+COMMAND\s+(?:\$<TARGET_FILE:)?(\w+))"));
    for (auto it = add_test.globalMatch(cmake); it.hasNext();) {
        const QRegularExpressionMatch match = it.next();
        tests.append({match.captured(1), match.captured(2)});
    }
    return tests;
}

bool isExempt(const QString& module) {
    for (const Exemption& exemption : kExemptModules) {
        if (module == QLatin1String(exemption.module)) {
            return true;
        }
    }
    return false;
}

/// Product modules (by base name) whose .cpp writes the data tree.
QSet<QString> writingModules() {
    QSet<QString> modules;
    QDirIterator it(repoPath(QStringLiteral("src")),
                    {QStringLiteral("*.cpp")},
                    QDir::Files,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        const QString module = QFileInfo(path).completeBaseName();
        if (isExempt(module)) {
            continue;
        }
        const QString text = withoutLineComments(readText(path));
        if (text.contains(moduleWrites()) || text.contains(defaultStoreUse())) {
            modules.insert(module);
        }
    }
    return modules;
}

/// The tests/ file an #include "@p name" in @p from resolves to, relative to @p tests_root: beside
/// the including file first, then from tests/ (the include directory every test target has).
/// Empty for a file outside tests/ or one that does not exist (a generated .moc, say).
QString includedTestFile(const QDir& tests_root, const QString& from, const QString& name) {
    for (const QString& candidate :
         {QDir::cleanPath(QFileInfo(from).path() + QLatin1Char('/') + name),
          QDir::cleanPath(name)}) {
        if (!candidate.startsWith(QStringLiteral("../")) &&
            QFileInfo::exists(tests_root.filePath(candidate))) {
            return candidate;
        }
    }
    return {};
}

/// @p source and every tests/ file it includes with #include "...", transitively, each once. A
/// product source a test builds (../src/...) is read but not followed: its includes are product
/// headers, which the sak/ hop covers.
QStringList filesOfSource(const QDir& tests_root, const QString& source) {
    // \x22 is the closing quote's class: a third literal quote here would leave moc out of step
    // (it reads raw strings as plain ones) and hide the test class from it.
    static const QRegularExpression local_include(
        QStringLiteral(R"re(#include "((?!sak/)[^\x22]+)")re"));
    QStringList files{QDir::cleanPath(source)};
    for (qsizetype index = 0; index < files.size(); ++index) {
        if (files.at(index).startsWith(QStringLiteral("../"))) {
            continue;
        }
        const QString text = withoutLineComments(readText(tests_root.filePath(files.at(index))));
        for (auto it = local_include.globalMatch(text); it.hasNext();) {
            const QString file =
                includedTestFile(tests_root, files.at(index), it.next().captured(1));
            if (!file.isEmpty() && !files.contains(file)) {
                files.append(file);
            }
        }
    }
    return files;
}

/// What one file's text reaches; @p through names the header it came through, or is empty.
void addReasons(const QString& text,
                const QSet<QString>& writers,
                const QString& through,
                QSet<QString>& reasons) {
    // Any header under sak/, in a subfolder too (sak/ai/agent/..., sak/ai_chat/...): the module is
    // the header's own name, the last part of its path.
    static const QRegularExpression include(
        QStringLiteral(R"(#include "sak/((?:\w+/)*(\w+))\.h")"));
    for (auto it = testReaches().globalMatch(text); it.hasNext();) {
        reasons.insert(QStringLiteral("names %1").arg(it.next().captured(1)) + through);
    }
    for (auto it = defaultStoreUse().globalMatch(text); it.hasNext();) {
        reasons.insert(QStringLiteral("uses the default chat store root (%1)")
                           .arg(it.next().captured(0).simplified()) +
                       through);
    }
    for (auto it = include.globalMatch(text); it.hasNext();) {
        const QRegularExpressionMatch match = it.next();
        if (writers.contains(match.captured(2))) {
            reasons.insert(QStringLiteral("includes sak/%1.h").arg(match.captured(1)) + through);
        }
    }
}

/// Why the executable built from @p sources (paths relative to @p tests_root) reaches the tree;
/// empty when it does not.
QStringList reasonsToLock(const QStringList& sources,
                          const QSet<QString>& writers,
                          const QDir& tests_root = QDir(repoPath(QStringLiteral("tests")))) {
    QSet<QString> reasons;
    for (const QString& source : sources) {
        for (const QString& file : filesOfSource(tests_root, source)) {
            const QString through = file == QDir::cleanPath(source)
                                        ? QString()
                                        : QStringLiteral(" (through %1)").arg(file);
            addReasons(withoutLineComments(readText(tests_root.filePath(file))),
                       writers,
                       through,
                       reasons);
        }
    }
    QStringList sorted(reasons.cbegin(), reasons.cend());
    sorted.sort();
    return sorted;
}

}  // namespace

class PortableDataLockTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void theRuleSeesTheTreeItGuards();
    void theRuleSeesTheChatStore();
    void theRuleSeesThroughATestsOwnHeaders();
    void everyTestThatReachesTheDataTreeCarriesTheLock();
    void everyExemptionNamesAModuleThatExists();

private:
    QString m_cmake;
    QSet<QString> m_locked;
    QSet<QString> m_serial;
    QHash<QString, QStringList> m_sources;
    QList<std::pair<QString, QString>> m_tests;
    QSet<QString> m_writers;
};

void PortableDataLockTests::initTestCase() {
    m_cmake = readText(repoPath(QStringLiteral("tests/CMakeLists.txt")));
    QVERIFY2(!m_cmake.isEmpty(), "tests/CMakeLists.txt could not be read");
    m_locked = listedIn(m_cmake, QStringLiteral("_sak_lock_portable_data_root"));
    m_serial = listedIn(m_cmake, QStringLiteral("_sak_run_serial"));
    m_sources = executableSources(m_cmake);
    m_tests = registeredTests(m_cmake);
    m_writers = writingModules();
}

/// A parse that found nothing would pass the real check vacuously: these hold for the tree as it
/// is, and fail the moment the parsing stops seeing it.
void PortableDataLockTests::theRuleSeesTheTreeItGuards() {
    QVERIFY2(m_locked.contains(QStringLiteral("test_file_management_explorer_panel")),
             "the portable_data_root lock list was not read");
    // A test registered only with the web host is appended to the lock where it is registered.
    QVERIFY2(m_locked.contains(QStringLiteral("test_ai_panel_web_mount")),
             "a test appended to the portable_data_root lock list (list(APPEND ...)) is not read");
    QVERIFY2(m_serial.contains(QStringLiteral("test_startup_budget")),
             "the run-serial list was not read");
    QVERIFY2(m_writers.contains(QStringLiteral("file_management_explorer_panel")),
             "the explorer panel (PortableSettings) is not seen as a writer");
    QVERIFY2(m_writers.contains(QStringLiteral("config_manager")),
             "ConfigManager is not seen as a writer");
    QVERIFY2(!reasonsToLock(m_sources.value(QStringLiteral("test_file_management_explorer_panel")),
                            m_writers)
                  .isEmpty(),
             "the explorer panel's test, which writes ui_state.ini, is not seen to reach it");
    // A header in a subfolder is seen too (2026-12-01: the rule read only sak/<module>.h, and six
    // tests that reached the tree through sak/ai/... or sak/ai_chat/... headers went unseen).
    QVERIFY2(reasonsToLock(m_sources.value(QStringLiteral("test_ai_session_questions")), m_writers)
                 .contains(QStringLiteral("includes sak/ai/agent/ai_question_cards.h")),
             "a test that reaches the tree through a header in a subfolder is not seen");
    QVERIFY2(!QStringLiteral("EthernetConfigManager").contains(testReaches()),
             "a longer name that only ends in ConfigManager counts as ConfigManager");
    bool explorer_registered = false;
    for (const auto& test : m_tests) {
        explorer_registered = explorer_registered ||
                              test.first == QLatin1String("test_file_management_explorer_panel");
    }
    QVERIFY2(explorer_registered, "the registered tests were not read");
}

/// The chat store's default root is seen, in product modules and in tests, and a store given a
/// root of its own is not.
void PortableDataLockTests::theRuleSeesTheChatStore() {
    QVERIFY2(
        m_writers.contains(QStringLiteral("ai_assistant_panel")),
        "AiAssistantPanel, which builds its chat stores on the default root (data/ai_sessions), "
        "is not seen as a writer");
    QVERIFY2(reasonsToLock(m_sources.value(QStringLiteral("test_ai_assistant_panel_tool_dispatch")),
                           m_writers)
                 .contains(QStringLiteral("includes sak/ai_assistant_panel.h")),
             "the panel's tool dispatch suite, which reaches the panel's stores, is not seen");
    for (const char* default_root : {"ai::ConversationStore store;",
                                     "ConversationStore store{};",
                                     "ConversationStore store(QString());",
                                     "std::make_unique<ai::ConversationStore>()",
                                     "auto root = ai::sessionRootDirectory();"}) {
        QVERIFY2(QString::fromLatin1(default_root).contains(defaultStoreUse()), default_root);
    }
    for (const char* own_root :
         {"ai::ConversationStore store(dir.path());",
          "std::make_unique<ai::ConversationStore>(root)",
          "class ConversationStore;",
          "std::shared_ptr<const ConversationStore> sessionSnapshot() const;",
          "ConversationStore::setDefaultRootDirectoryForTesting(dir.path());"}) {
        QVERIFY2(!QString::fromLatin1(own_root).contains(defaultStoreUse()), own_root);
    }
}

/// A suite that reaches the tree only through a header of its own (tests/support/...) is seen: in
/// a planted tests/ tree, a .cpp includes support/planted_rig.h, which includes planted_store.h
/// beside it, which builds a store on the default root and includes a writer. Both reasons are
/// found, through the header that holds them.
void PortableDataLockTests::theRuleSeesThroughATestsOwnHeaders() {
    QTemporaryDir tree;
    QVERIFY2(tree.isValid(), qPrintable(tree.errorString()));
    const QDir root(tree.path());
    QVERIFY(root.mkpath(QStringLiteral("unit")) && root.mkpath(QStringLiteral("support")));
    const std::array<std::pair<const char*, QByteArray>, 3> files{{
        {"unit/test_planted.cpp",
         "#include \"support/planted_rig.h\"\n#include \"test_planted.moc\"\n"},
        {"support/planted_rig.h", "#pragma once\n#include \"planted_store.h\"\n"},
        {"support/planted_store.h",
         "#pragma once\n#include \"sak/ai_assistant_panel.h\"\n"
         "inline void plantStore() { sak::ai::ConversationStore store; }\n"},
    }};
    for (const auto& [path, text] : files) {
        QFile file(root.filePath(QLatin1String(path)));
        QVERIFY2(file.open(QIODevice::WriteOnly) && file.write(text) == text.size(), path);
    }
    const QStringList reasons =
        reasonsToLock({QStringLiteral("unit/test_planted.cpp")}, m_writers, root);
    QVERIFY2(reasons.contains(QStringLiteral("uses the default chat store root (ConversationStore "
                                             "store;) (through support/planted_store.h)")),
             qPrintable(reasons.join(QStringLiteral("; "))));
    QVERIFY2(reasons.contains(QStringLiteral(
                 "includes sak/ai_assistant_panel.h (through support/planted_store.h)")),
             qPrintable(reasons.join(QStringLiteral("; "))));
}

void PortableDataLockTests::everyTestThatReachesTheDataTreeCarriesTheLock() {
    QStringList offenders;
    for (const auto& [name, executable] : m_tests) {
        // This test names the writers in order to look for them; it reads sources only.
        const bool this_test = executable == QLatin1String("test_portable_data_lock");
        if (this_test || m_locked.contains(name) || m_serial.contains(name)) {
            continue;
        }
        const QStringList reasons = reasonsToLock(m_sources.value(executable), m_writers);
        if (!reasons.isEmpty()) {
            offenders.append(QStringLiteral("%1 (runs %2; %3)")
                                 .arg(name, executable, reasons.join(QStringLiteral(", "))));
        }
    }
    QVERIFY2(offenders.isEmpty(),
             qPrintable(QStringLiteral(
                            "These tests reach the portable data tree (data/config/Utility.ini, "
                            "data/config/ui_state.ini, data/ai_sessions) without its lock: %1. "
                            "Add each to "
                            "_sak_lock_portable_data_root in tests/CMakeLists.txt, or, if the "
                            "module it includes never writes there for it, add that module to "
                            "kExemptModules in tests/unit/test_portable_data_lock.cpp with the "
                            "reason.")
                            .arg(offenders.join(QStringLiteral("; ")))));
}

void PortableDataLockTests::everyExemptionNamesAModuleThatExists() {
    for (const Exemption& exemption : kExemptModules) {
        QDirIterator it(repoPath(QStringLiteral("src")),
                        {QStringLiteral("%1.cpp").arg(QLatin1String(exemption.module))},
                        QDir::Files,
                        QDirIterator::Subdirectories);
        QVERIFY2(it.hasNext(),
                 qPrintable(
                     QStringLiteral("kExemptModules names %1, which no src/ file is: "
                                    "remove the stale exemption (its reason was: %2)")
                         .arg(QLatin1String(exemption.module), QLatin1String(exemption.reason))));
    }
}

QTEST_GUILESS_MAIN(PortableDataLockTests)
#include "test_portable_data_lock.moc"
