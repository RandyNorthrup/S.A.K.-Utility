// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/ai_trace_store.h"

#include "../support/junction_fixture.h"
#include "../support/large_allocation_counter.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <io.h>

namespace {

constexpr qint64 kJsonlLineCapBytes = 4LL * 1024LL * 1024LL;
constexpr qint64 kJsonlLoadCapBytes = 128LL * 1024LL * 1024LL;
constexpr qsizetype kRotationPaddingChars = 900;
constexpr qint64 kCapSlackDivisor = 2;

QByteArray activityLine(const QString& run_id) {
    return QJsonDocument(QJsonObject{{QStringLiteral("schema_version"), 1},
                                     {QStringLiteral("session_id"), QStringLiteral("session_2")},
                                     {QStringLiteral("run_id"), run_id},
                                     {QStringLiteral("kind"), QStringLiteral("phase")},
                                     {QStringLiteral("state"), QStringLiteral("running")},
                                     {QStringLiteral("summary"), QStringLiteral("diagnose")}})
               .toJson(QJsonDocument::Compact) +
           '\n';
}

sak::ai::AiActivityEvent paddedActivityEvent(int index) {
    QJsonObject metadata;
    metadata.insert(QStringLiteral("padding"), QString(kRotationPaddingChars, QLatin1Char('x')));
    auto event = sak::ai::TraceStore::activityEvent({QStringLiteral("session_1"),
                                                     QStringLiteral("run_%1").arg(index),
                                                     QStringLiteral("phase"),
                                                     QStringLiteral("running"),
                                                     QStringLiteral("diagnose"),
                                                     metadata});
    event.timestamp_utc = QDateTime::fromString(QStringLiteral("2026-09-01T12:00:00.000Z"),
                                                Qt::ISODateWithMs);
    event.activity_id = QStringLiteral("act_fixed");
    return event;
}

qint64 serializedLineSize(const sak::ai::AiActivityEvent& event) {
    return QJsonDocument(event.toJson()).toJson(QJsonDocument::Compact).size() + 1;
}

QString firstRunId(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return {};
    }
    return QJsonDocument::fromJson(file.readLine().trimmed())
        .object()
        .value(QStringLiteral("run_id"))
        .toString();
}

}  // namespace

class AiTraceStoreTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void appendNeverGoesThroughAJunctionedSessionFolder();
    void appendActivityEvent_writesActivityJsonl();
    void loadActivityEvents_setsAsideOneLineBufferNotOnePerLine();
    void largeAllocationCounter_seesWhatQtSetsAside();
    void loadActivityEvents_rejectsMalformedLine();
    void loadActivityEvents_rejectsUnsupportedSchema();
    void loadActivityEvents_rejectsTruncatedLine();
    void loadActivityEvents_rejectsOversizedLine();
    void loadActivityEvents_rejectsAggregateCapWithoutPartialData();
    void loadActivityEvents_reportsReadFailureWithoutPartialData();
    void activityEvent_roundTripsContractFields();
    void activityMetadata_isRedacted();
    void activityLogIsTheOnlyStream();
    void appendActivityEvent_rotatesBeforeWriteWouldExceedCap();
    void appendActivityEvent_rejectsRecordLargerThanFileCap();
    void appendActivityEvent_rejectsRecordLargerThanLineCap();
    void rotation_keepsBoundedRingAndNewestLive();
};

void AiTraceStoreTests::appendActivityEvent_writesActivityJsonl() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());

    sak::ai::TraceStore store(temp.path());
    QJsonObject metadata;
    metadata[QStringLiteral("workflow_id")] = QStringLiteral("download_offline_installer");
    auto event = sak::ai::TraceStore::activityEvent({QStringLiteral("session_1"),
                                                     QStringLiteral("run_1"),
                                                     QStringLiteral("tool_call"),
                                                     QStringLiteral("running_tool"),
                                                     QStringLiteral("Downloading installer"),
                                                     metadata});

    QString error;
    QVERIFY2(store.appendActivityEvent(event, &error), qPrintable(error));

    QFile file(store.activityPath());
    QVERIFY(file.open(QIODevice::ReadOnly | QIODevice::Text));
    const auto doc = QJsonDocument::fromJson(file.readLine().trimmed());
    QVERIFY(doc.isObject());
    const auto obj = doc.object();
    QCOMPARE(obj.value(QStringLiteral("session_id")).toString(), QStringLiteral("session_1"));
    QCOMPARE(obj.value(QStringLiteral("state")).toString(), QStringLiteral("running_tool"));
    QCOMPARE(obj.value(QStringLiteral("run_id")).toString(), QStringLiteral("run_1"));
    QCOMPARE(obj.value(QStringLiteral("kind")).toString(), QStringLiteral("tool_call"));
    QCOMPARE(obj.value(QStringLiteral("summary")).toString(),
             QStringLiteral("Downloading installer"));
    QCOMPARE(obj.value(QStringLiteral("workflow_id")).toString(),
             QStringLiteral("download_offline_installer"));
    QCOMPARE(obj.value(QStringLiteral("schema_version")).toInt(), 1);
    // appendActivityEvent stamps a generated activity id: "act_" + 12 uuid chars.
    const QString activity_id = obj.value(QStringLiteral("activity_id")).toString();
    QVERIFY(activity_id.startsWith(QStringLiteral("act_")));
    QCOMPARE(activity_id.size(), static_cast<qsizetype>(16));
}

// QFile::readLine(max) allocates all of max for every line, here 4 MB for each short audit line.
void AiTraceStoreTests::loadActivityEvents_setsAsideOneLineBufferNotOnePerLine() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    sak::ai::TraceStore store(temp.path());
    QFile file(store.activityPath());
    QVERIFY(file.open(QIODevice::WriteOnly));
    constexpr int kLines = 200;
    for (int line = 0; line < kLines; ++line) {
        file.write(activityLine(QStringLiteral("run_%1").arg(line)));
    }
    file.close();

    const sak::test::LargeAllocationCounter large_allocations;
    QString error;
    const auto events = store.loadActivityEvents(&error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(events.size(), kLines);
    QVERIFY2(sak::test::LargeAllocationCounter::count() <= sak::test::kFewLargeAllocations,
             qPrintable(QString::number(sak::test::LargeAllocationCounter::count())));
}

// The tests above mean nothing unless the counter can see an allocation at all.
void AiTraceStoreTests::largeAllocationCounter_seesWhatQtSetsAside() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    QFile file(temp.filePath(QStringLiteral("lines.txt")));
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("one\ntwo\nthree\n");
    file.close();
    QVERIFY(file.open(QIODevice::ReadOnly));
    constexpr qint64 kReadLineMax = 4LL * 1024 * 1024;
    const sak::test::LargeAllocationCounter large_allocations;
    while (!file.atEnd()) {
        QVERIFY(!file.readLine(kReadLineMax).isEmpty());
    }
    QCOMPARE(sak::test::LargeAllocationCounter::count(), 3);
}

void AiTraceStoreTests::loadActivityEvents_rejectsMalformedLine() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());

    sak::ai::TraceStore store(temp.path());
    QFile file(store.activityPath());
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
    file.write(activityLine(QStringLiteral("run_1")));
    file.write("not json\n");
    file.write(activityLine(QStringLiteral("run_2")));
    file.close();

    QString error;
    const auto events = store.loadActivityEvents(&error);
    QVERIFY(events.isEmpty());
    QCOMPARE(error, QStringLiteral("Activity audit line 2 does not contain a valid JSON object"));
}

void AiTraceStoreTests::loadActivityEvents_rejectsUnsupportedSchema() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    sak::ai::TraceStore store(temp.path());
    QFile file(store.activityPath());
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("{\"schema_version\":99}\n");
    file.close();

    QString error;
    const auto events = store.loadActivityEvents(&error);
    QVERIFY(events.isEmpty());
    QCOMPARE(error, QStringLiteral("Activity audit line 1 has unsupported schema_version"));
}

void AiTraceStoreTests::loadActivityEvents_rejectsTruncatedLine() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    sak::ai::TraceStore store(temp.path());
    QFile file(store.activityPath());
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(activityLine(QStringLiteral("run_1")));
    QByteArray truncated = activityLine(QStringLiteral("run_2"));
    truncated.chop(1);
    file.write(truncated);
    file.close();

    QString error;
    const auto events = store.loadActivityEvents(&error);
    QVERIFY(events.isEmpty());
    QCOMPARE(error, QStringLiteral("Activity audit line 2 is truncated (missing newline)"));
}

void AiTraceStoreTests::loadActivityEvents_rejectsOversizedLine() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    sak::ai::TraceStore store(temp.path());
    QFile file(store.activityPath());
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(activityLine(QStringLiteral("run_1")));
    file.write("{");
    QVERIFY(file.resize(file.pos() + kJsonlLineCapBytes));
    file.close();

    QString error;
    const auto events = store.loadActivityEvents(&error);
    QVERIFY(events.isEmpty());
    QCOMPARE(error, QStringLiteral("Activity audit line 2 exceeds the 4194304-byte line cap"));
}

void AiTraceStoreTests::loadActivityEvents_rejectsAggregateCapWithoutPartialData() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    sak::ai::TraceStore store(temp.path());
    QFile file(store.activityPath());
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(activityLine(QStringLiteral("run_1")));
    QVERIFY(file.resize(kJsonlLoadCapBytes + 1));
    file.close();

    QString error;
    const auto events = store.loadActivityEvents(&error);
    QVERIFY(events.isEmpty());
    QCOMPARE(error, QStringLiteral("Activity audit file exceeds the 134217728-byte load cap"));
}

void AiTraceStoreTests::loadActivityEvents_reportsReadFailureWithoutPartialData() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    sak::ai::TraceStore store(temp.path());
    QFile file(store.activityPath());
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(activityLine(QStringLiteral("run_1")));
    file.close();

    QFile locked_file(store.activityPath());
    QVERIFY(locked_file.open(QIODevice::ReadWrite));
    OVERLAPPED overlap{};
    QVERIFY(LockFileEx(reinterpret_cast<HANDLE>(_get_osfhandle(locked_file.handle())),
                       LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY,
                       0,
                       MAXDWORD,
                       MAXDWORD,
                       &overlap));

    QString error;
    const auto events = store.loadActivityEvents(&error);
    QVERIFY(events.isEmpty());
    QVERIFY2(error.startsWith(QStringLiteral("Could not read activity audit line 1: ")),
             qPrintable(error));
}

void AiTraceStoreTests::activityEvent_roundTripsContractFields() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());

    sak::ai::TraceStore store(temp.path());
    QJsonObject metadata;
    metadata[QStringLiteral("workflow_id")] = QStringLiteral("install_app_now");
    metadata[QStringLiteral("phase_id")] = QStringLiteral("install");
    metadata[QStringLiteral("agent_id")] = QStringLiteral("package_agent");
    metadata[QStringLiteral("tool_name")] = QStringLiteral("sak_package_manager");
    metadata[QStringLiteral("artifact_refs")] =
        QJsonArray{QStringLiteral("artifacts/My Chat/logs/install.txt")};
    metadata[QStringLiteral("evidence_refs")] = QJsonArray{QStringLiteral("trace:span_123")};
    metadata[QStringLiteral("error_message")] = QStringLiteral("none");

    auto event = sak::ai::TraceStore::activityEvent({QStringLiteral("session_3"),
                                                     QStringLiteral("run_3"),
                                                     QStringLiteral("tool_call"),
                                                     QStringLiteral("complete"),
                                                     QStringLiteral("Installed app"),
                                                     metadata});
    event.token_usage.total_tokens = 42;

    QString error;
    QVERIFY2(store.appendActivityEvent(event, &error), qPrintable(error));

    const auto events = store.loadActivityEvents(&error);
    QCOMPARE(events.size(), 1);
    const auto& loaded = events.first();
    QCOMPARE(loaded.session_id, QStringLiteral("session_3"));
    QCOMPARE(loaded.run_id, QStringLiteral("run_3"));
    QCOMPARE(loaded.kind, QStringLiteral("tool_call"));
    QCOMPARE(loaded.state, QStringLiteral("complete"));
    QCOMPARE(loaded.summary, QStringLiteral("Installed app"));
    QCOMPARE(loaded.workflow_id, QStringLiteral("install_app_now"));
    QCOMPARE(loaded.phase_id, QStringLiteral("install"));
    QCOMPARE(loaded.agent_id, QStringLiteral("package_agent"));
    QCOMPARE(loaded.tool_name, QStringLiteral("sak_package_manager"));
    QCOMPARE(loaded.token_usage.total_tokens, 42);
    // activityEvent() maps metadata "error_message" onto the event's error field.
    QCOMPARE(loaded.error, QStringLiteral("none"));
    QCOMPARE(loaded.artifact_refs,
             (QStringList{QStringLiteral("artifacts/My Chat/logs/install.txt")}));
    QCOMPARE(loaded.evidence_refs, (QStringList{QStringLiteral("trace:span_123")}));

    // Second arm of the artifact_refs guard: legacy metadata carries the list under
    // "artifacts" instead of "artifact_refs".
    QJsonObject legacy_metadata;
    legacy_metadata[QStringLiteral("artifacts")] =
        QJsonArray{QStringLiteral("artifacts/My Chat/logs/legacy.txt")};
    const auto legacy = sak::ai::TraceStore::activityEvent({QStringLiteral("session_3"),
                                                            QStringLiteral("run_4"),
                                                            QStringLiteral("tool_call"),
                                                            QStringLiteral("complete"),
                                                            QStringLiteral("Installed app"),
                                                            legacy_metadata});
    QCOMPARE(legacy.artifact_refs,
             (QStringList{QStringLiteral("artifacts/My Chat/logs/legacy.txt")}));
    QCOMPARE(legacy.evidence_refs, QStringList());
    QCOMPARE(loaded.artifact_refs,
             (QStringList{QStringLiteral("artifacts/My Chat/logs/install.txt")}));
    QCOMPARE(loaded.evidence_refs, (QStringList{QStringLiteral("trace:span_123")}));
}

void AiTraceStoreTests::activityMetadata_isRedacted() {
    // P08-16: the activity log must redact secrets, not persist workflow input values /
    // previews in cleartext.
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    sak::ai::TraceStore store(temp.path());

    const QString secret = QStringLiteral("ctx7") + QStringLiteral("s") +
                           QStringLiteral("k-fc513191-580d-40c0-b244-17ea71f182b9");
    QJsonObject metadata;
    metadata[QStringLiteral("model")] = QStringLiteral("gpt-5.5");
    metadata[QStringLiteral("api_key")] = secret;
    metadata[QStringLiteral("authorization")] = QStringLiteral("Bearer ") +
                                                QStringLiteral("abcdef") +
                                                QStringLiteral("ghijklmnopqrstuvwxyz");
    // The trace store now asks the SAME catalogue as the conversation store's redactor
    // (keyNamesASecret). Its old substring list agreed with that redactor on neither side: it
    // blanked a usage count because the word "token" appears in it, which a technician reading
    // the activity log needs.
    metadata[QStringLiteral("access_token")] = QStringLiteral("Fx") + QStringLiteral("9q2Lm7Rw");
    metadata[QStringLiteral("token_count")] = 17;

    QString error;
    auto activity = sak::ai::TraceStore::activityEvent({QStringLiteral("session_5"),
                                                        QStringLiteral("run_5"),
                                                        QStringLiteral("tool_call"),
                                                        QStringLiteral("complete"),
                                                        QStringLiteral("done ") + secret,
                                                        metadata});
    QVERIFY2(store.appendActivityEvent(activity, &error), qPrintable(error));

    const auto activity_events = store.loadActivityEvents(&error);
    QCOMPARE(activity_events.size(), 1);
    QCOMPARE(activity_events.first().metadata.value(QStringLiteral("api_key")).toString(),
             QStringLiteral("[redacted]"));
    QCOMPARE(activity_events.first().metadata.value(QStringLiteral("authorization")).toString(),
             QStringLiteral("[redacted]"));
    QCOMPARE(activity_events.first().metadata.value(QStringLiteral("model")).toString(),
             QStringLiteral("gpt-5.5"));
    QCOMPARE(activity_events.first().metadata.value(QStringLiteral("access_token")).toString(),
             QStringLiteral("[redacted]"));
    QCOMPARE(activity_events.first().metadata.value(QStringLiteral("token_count")), QJsonValue(17));
    // Free-text summary runs through the same redactor: the key is rewritten IN PLACE and the
    // surrounding text is kept, so a redactor that blanked the whole field is caught too.
    QCOMPARE(activity_events.first().summary, QStringLiteral("done [redacted-context7-key]"));

    QFile activity_file(store.activityPath());
    QVERIFY(activity_file.open(QIODevice::ReadOnly | QIODevice::Text));
    const QString raw = QString::fromUtf8(activity_file.readAll());
    QVERIFY(!raw.contains(secret));
    QVERIFY(!raw.contains(QStringLiteral("abcdefghijklmnopqrstuvwxyz")));
}

// The activity log is the only AI audit stream: trace.jsonl and turn_replay.jsonl were written
// on every event and read by nothing, so an append leaves exactly one file in the session.
void AiTraceStoreTests::activityLogIsTheOnlyStream() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    sak::ai::TraceStore store(temp.path());
    QString error;
    QVERIFY2(store.appendActivityEvent(paddedActivityEvent(0), &error), qPrintable(error));
    QCOMPARE(QDir(temp.path()).entryList(QDir::Files),
             (QStringList{QStringLiteral("activity.jsonl")}));
}

void AiTraceStoreTests::appendActivityEvent_rotatesBeforeWriteWouldExceedCap() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());

    sak::ai::TraceStore store(temp.path());
    const qint64 line_size = serializedLineSize(paddedActivityEvent(0));
    const qint64 cap = line_size + (line_size / kCapSlackDivisor);
    store.setMaxJsonlBytes(cap);
    QCOMPARE(store.maxJsonlBytes(), cap);

    QString error;
    for (int i = 0; i < 4; ++i) {
        QVERIFY2(store.appendActivityEvent(paddedActivityEvent(i), &error), qPrintable(error));
    }

    QCOMPARE(firstRunId(store.activityPath()), QStringLiteral("run_3"));
    QCOMPARE(firstRunId(store.activityPath() + QStringLiteral(".1")), QStringLiteral("run_2"));
    QCOMPARE(firstRunId(store.activityPath() + QStringLiteral(".2")), QStringLiteral("run_1"));
    QCOMPARE(firstRunId(store.activityPath() + QStringLiteral(".3")), QStringLiteral("run_0"));
    for (int i = 0; i <= 3; ++i) {
        const QString path = i == 0 ? store.activityPath()
                                    : store.activityPath() + QStringLiteral(".%1").arg(i);
        QVERIFY(QFileInfo(path).size() <= cap);
    }
}

void AiTraceStoreTests::appendActivityEvent_rejectsRecordLargerThanFileCap() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    sak::ai::TraceStore store(temp.path());
    const auto event = paddedActivityEvent(0);
    const qint64 cap = serializedLineSize(event) - 1;
    store.setMaxJsonlBytes(cap);

    QString error;
    QVERIFY(!store.appendActivityEvent(event, &error));
    QCOMPARE(error,
             QStringLiteral("Could not append activity: audit record exceeds the %1-byte file cap")
                 .arg(cap));
    QVERIFY(!QFile::exists(store.activityPath()));
    QVERIFY(!QFile::exists(store.activityPath() + QStringLiteral(".1")));
}

void AiTraceStoreTests::appendActivityEvent_rejectsRecordLargerThanLineCap() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    sak::ai::TraceStore store(temp.path());
    auto event = sak::ai::TraceStore::activityEvent({QStringLiteral("session_1"),
                                                     QStringLiteral("run_1"),
                                                     QStringLiteral("tool_call"),
                                                     QStringLiteral("running"),
                                                     QStringLiteral("diagnose"),
                                                     {}});
    event.artifact_refs.append(QString(kJsonlLineCapBytes, QLatin1Char('x')));

    QString error;
    QVERIFY(!store.appendActivityEvent(event, &error));
    QCOMPARE(error,
             QStringLiteral(
                 "Could not append activity: audit record exceeds the 4194304-byte line cap"));
    QVERIFY(!QFile::exists(store.activityPath()));
}

void AiTraceStoreTests::rotation_keepsBoundedRingAndNewestLive() {
    // Many appends past the cap keep only a bounded ring of rolled files, and the
    // live file always holds the newest event.
    QTemporaryDir temp;
    QVERIFY(temp.isValid());

    sak::ai::TraceStore store(temp.path());
    const qint64 line_size = serializedLineSize(paddedActivityEvent(0));
    const qint64 cap = line_size + (line_size / kCapSlackDivisor);
    store.setMaxJsonlBytes(cap);

    QString error;
    constexpr int kEvents = 8;
    for (int i = 0; i < kEvents; ++i) {
        QVERIFY2(store.appendActivityEvent(paddedActivityEvent(i), &error), qPrintable(error));
    }

    // Ring is bounded AND it actually rolls: the three rolled files hold the three
    // generations immediately before the live one, and .4 never exists.
    QCOMPARE(firstRunId(store.activityPath() + QStringLiteral(".1")), QStringLiteral("run_6"));
    QCOMPARE(firstRunId(store.activityPath() + QStringLiteral(".2")), QStringLiteral("run_5"));
    QCOMPARE(firstRunId(store.activityPath() + QStringLiteral(".3")), QStringLiteral("run_4"));
    QVERIFY(!QFile::exists(store.activityPath() + QStringLiteral(".4")));

    // The live file holds the newest event.
    QFile live(store.activityPath());
    QVERIFY(live.open(QIODevice::ReadOnly | QIODevice::Text));
    const auto doc = QJsonDocument::fromJson(live.readLine().trimmed());
    QVERIFY(doc.isObject());
    QCOMPARE(doc.object().value(QStringLiteral("run_id")).toString(),
             QStringLiteral("run_%1").arg(kEvents - 1));
}


namespace {

/// A session folder that is a junction to a canary folder holding one file.
struct JunctionedSession {
    QTemporaryDir temp;
    QString session;
    QString canary;
};

bool makeJunctionedSession(JunctionedSession& fixture) {
    if (!fixture.temp.isValid()) {
        return false;
    }
    fixture.canary = fixture.temp.filePath(QStringLiteral("canary"));
    fixture.session = fixture.temp.filePath(QStringLiteral("session"));
    return sak::test::createCanary(fixture.canary,
                                   QStringLiteral("keep.txt"),
                                   QByteArrayLiteral("survive")) &&
           sak::test::createJunction(fixture.session, fixture.canary);
}

bool canaryUntouched(const JunctionedSession& fixture) {
    return sak::test::canaryIntact(fixture.canary,
                                   QStringLiteral("keep.txt"),
                                   QByteArrayLiteral("survive")) &&
           QDir(fixture.canary)
                   .entryList(QDir::Files | QDir::Hidden | QDir::Dirs | QDir::NoDotAndDotDot) ==
               QStringList{QStringLiteral("keep.txt")};
}

}  // namespace

// F-L4-1 (owner ruling 2026-11-11). The session folder lives in the data folder, which on a flash
// drive other accounts may write to. When it is a junction, the store's write is refused and
// nothing lands where the junction points.
void AiTraceStoreTests::appendNeverGoesThroughAJunctionedSessionFolder() {
    JunctionedSession fixture;
    QVERIFY(makeJunctionedSession(fixture));
    const sak::ai::TraceStore store(fixture.session);
    QString error;
    QVERIFY(!store.appendActivityEvent(paddedActivityEvent(1), &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(canaryUntouched(fixture));
}

QTEST_GUILESS_MAIN(AiTraceStoreTests)
#include "test_ai_trace_store.moc"
