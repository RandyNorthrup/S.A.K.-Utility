// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

// Where a tool call's files go (IAiArtifactStore): a Workflows-tab run's own folder
// (AiRunArtifactStore, <root>/<run id>/<subdir>/) or its chat's artifacts (AiChatArtifactStore);
// a folder that leaves the run, a run id that is not one folder and a taken name are refused, and
// aiToolArtifactStore() picks the call's own store over its chat's.

#include "sak/ai/ai_artifact_store.h"
#include "sak/ai/ai_conversation_store.h"
#include "sak/ai/ai_tool_call_context.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <memory>

using namespace sak::ai;

namespace {

QByteArray readAll(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

}  // namespace

class TestAiArtifactStore : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void aRunsFilesLandInItsOwnFolder() {
        QTemporaryDir runs;
        QVERIFY(runs.isValid());
        const AiRunArtifactStore store(runs.path(), QStringLiteral("run_1"));
        QString error;
        const QString written = store.writeArtifactFile(
            QStringLiteral("reports"), QStringLiteral("summary.txt"), "checked", &error);
        QVERIFY2(!written.isEmpty(), qPrintable(error));
        QCOMPARE(QFileInfo(written).canonicalFilePath(),
                 QFileInfo(runs.path() + QStringLiteral("/run_1/reports/summary.txt"))
                     .canonicalFilePath());
        QCOMPARE(readAll(written), QByteArray("checked"));

        QTemporaryDir source;
        QVERIFY(source.isValid());
        const QString source_file = source.filePath(QStringLiteral("tool.bin"));
        QFile out(source_file);
        QVERIFY(out.open(QIODevice::WriteOnly));
        QCOMPARE(out.write("tool bytes"), qint64{10});
        out.close();
        const QString copied = store.copyArtifactFile(
            QStringLiteral("downloads"), QStringLiteral("tool.bin"), source_file, &error);
        QVERIFY2(!copied.isEmpty(), qPrintable(error));
        QCOMPARE(QFileInfo(copied).canonicalFilePath(),
                 QFileInfo(runs.path() + QStringLiteral("/run_1/downloads/tool.bin"))
                     .canonicalFilePath());
        QCOMPARE(readAll(copied), QByteArray("tool bytes"));

        const QString nested = store.artifactSubdir(QStringLiteral("downloads/offline_bundle_1"),
                                                    &error);
        QVERIFY2(QFileInfo(nested).isDir(), qPrintable(error));
        QCOMPARE(QFileInfo(store.artifactRootDirectory(&error)).canonicalFilePath(),
                 QFileInfo(runs.path() + QStringLiteral("/run_1")).canonicalFilePath());
    }

    void aTakenNameIsRefusedAndLeftAlone() {
        QTemporaryDir runs;
        QVERIFY(runs.isValid());
        const AiRunArtifactStore store(runs.path(), QStringLiteral("run_1"));
        QString error;
        const QString first = store.writeArtifactFile(
            QStringLiteral("reports"), QStringLiteral("a.txt"), "first", &error);
        QVERIFY2(!first.isEmpty(), qPrintable(error));
        const QString second = store.writeArtifactFile(
            QStringLiteral("reports"), QStringLiteral("a.txt"), "second", &error);
        QVERIFY(second.isEmpty());
        QVERIFY(!error.isEmpty());
        QCOMPARE(readAll(first), QByteArray("first"));
    }

    void aFolderOutsideTheRunIsRefused_data() {
        QTest::addColumn<QString>("subdir");
        QTest::newRow("parent") << QStringLiteral("../other_run");
        QTest::newRow("nested parent") << QStringLiteral("downloads/../../x");
        QTest::newRow("absolute") << QStringLiteral("C:/Windows");
        QTest::newRow("stream") << QStringLiteral("downloads:hidden");
        QTest::newRow("empty") << QStringLiteral("  ");
    }

    void aFolderOutsideTheRunIsRefused() {
        QFETCH(QString, subdir);
        QTemporaryDir runs;
        QVERIFY(runs.isValid());
        const AiRunArtifactStore store(runs.path(), QStringLiteral("run_1"));
        QString error;
        QVERIFY(store.artifactSubdir(subdir, &error).isEmpty());
        QVERIFY(!error.isEmpty());
        error.clear();
        QVERIFY(store.writeArtifactFile(subdir, QStringLiteral("a.txt"), "x", &error).isEmpty());
        QVERIFY(!error.isEmpty());
        QVERIFY(QDir(runs.path()).entryList(QDir::NoDotAndDotDot | QDir::AllEntries).size() <= 1);
    }

    void aRunIdThatIsNotOneFolderIsRefused_data() {
        QTest::addColumn<QString>("run_id");
        QTest::newRow("empty") << QString();
        QTest::newRow("parent") << QStringLiteral("..");
        QTest::newRow("nested") << QStringLiteral("run_1/../x");
        QTest::newRow("backslash") << QStringLiteral("run_1\\x");
        QTest::newRow("drive") << QStringLiteral("C:");
    }

    void aRunIdThatIsNotOneFolderIsRefused() {
        QFETCH(QString, run_id);
        QTemporaryDir runs;
        QVERIFY(runs.isValid());
        const AiRunArtifactStore store(runs.path(), run_id);
        QString error;
        QVERIFY(store.artifactRootDirectory(&error).isEmpty());
        QVERIFY(!error.isEmpty());
        QVERIFY(QDir(runs.path()).entryList(QDir::NoDotAndDotDot | QDir::AllEntries).isEmpty());
    }

    // The call's own store wins; else its chat's; else none.
    void theCallsOwnStoreComesFirst() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        QTemporaryDir runs;
        QVERIFY(runs.isValid());
        {
            AiToolCallContext context;
            QVERIFY(aiToolArtifactStore(context) == nullptr);

            ConversationStore chat(root.path());
            QString error;
            QVERIFY2(chat.startSession(QStringLiteral("Artifacts"), &error), qPrintable(error));
            context.session_store = chat.sessionSnapshot();
            const auto chat_store = aiToolArtifactStore(context);
            QVERIFY(chat_store != nullptr);
            QCOMPARE(chat_store->artifactRootDirectory(&error), chat.artifactRootDirectory(&error));

            auto run_store = std::make_shared<const AiRunArtifactStore>(runs.path(),
                                                                        QStringLiteral("r"));
            context.artifacts = run_store;
            QCOMPARE(aiToolArtifactStore(context).get(), run_store.get());
        }
        // The call's context and the stores are gone, and with them whatever held the chat's
        // folders open: both folders go now, not left behind in TEMP.
        QVERIFY2(root.remove(), qPrintable(root.path()));
        QVERIFY2(runs.remove(), qPrintable(runs.path()));
    }
};

QTEST_GUILESS_MAIN(TestAiArtifactStore)
#include "test_ai_artifact_store.moc"
