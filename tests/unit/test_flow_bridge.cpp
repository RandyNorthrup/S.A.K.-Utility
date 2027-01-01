// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_flow_bridge.cpp
/// @brief The Workflows canvas's bridge, without a page: every message is fed to the bridge as
/// the page's JSON text and its reply read back. An unknown type, an unknown key, an oversized
/// document and an id the id rule refuses are refused with a reply; a document that is not valid
/// JSON or breaks the schema never reaches the store; a save over a revision that is no longer
/// stored is refused and names what is; a built-in is never saved or deleted; a delete and a save
/// that removes steps ask the panel's native dialogs; a missing hook refuses; and each reply has
/// the shape the page reads. Every library sits on temporary folders.

#include "sak/color_constants.h"
#include "sak/flow/flow_library.h"
#include "sak/flows_bridge.h"

#include "flow_test_support.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <algorithm>
#include <expected>
#include <memory>
#include <optional>

using namespace sak;
using namespace sak::flow;
using namespace sak::flow::test;

namespace {

constexpr auto kDiskCheck = "disk-check";
constexpr auto kMine = "my-check";
/// A revision no document has.
constexpr auto kOtherRevision = "0123456789abcdef";

QString text(const char* value) {
    return QString::fromLatin1(value);
}

QString compact(const QJsonObject& object) {
    return QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact));
}

QString canonicalText(const QJsonObject& flow) {
    return QString::fromUtf8(FlowSchema::canonicalBytes(FlowCollection::Flows, flow));
}

/// A message the page would send: {"v":1,"type":...,"req":...} and @p fields.
QJsonObject message(const char* type, const char* req, QJsonObject fields = {}) {
    fields.insert(QStringLiteral("v"), 1);
    fields.insert(QStringLiteral("type"), text(type));
    fields.insert(QStringLiteral("req"), text(req));
    return fields;
}

/// The store in flows/ under @p data, opened as the program opens data/flows (nothing there until
/// the first change).
FlowStoreLocation storeIn(const QString& data) {
    const QString native = QDir::toNativeSeparators(data);
    FlowStoreLocation where;
    where.folder = QDir(data).filePath(QStringLiteral("flows"));
    where.open = [native]() -> std::expected<FlowStore, QString> {
        auto parent = sak::no_follow::HeldDirectory::open(native);
        if (!parent) {
            return std::unexpected(parent.error());
        }
        auto root = parent->child(QStringLiteral("flows"), true);
        if (!root) {
            return std::unexpected(root.error());
        }
        return FlowStore::open(std::move(*root));
    };
    return where;
}

/// A built-in folder holding kDiskCheck, a data folder with no store yet, a library over both,
/// and a bridge over the library whose hooks the test sets.
struct Rig {
    QTemporaryDir built_in;
    QTemporaryDir data;
    std::unique_ptr<FlowLibrary> library;
    std::unique_ptr<FlowsBridge> bridge;
    std::unique_ptr<QSignalSpy> sent;
    std::unique_ptr<QSignalSpy> refused;
    int delete_asked{0};
    int save_asked{0};
    int imports{0};
    QStringList exports;
    QStringList removed_shown;
    std::optional<QString> delete_answer{QStringLiteral("no longer used")};
    std::optional<QString> save_answer{QStringLiteral("those steps were wrong")};
    /// What the run hooks were given, one line per call.
    QStringList run_calls;
    QJsonObject run_inputs;
    bool ready{false};

    explicit Rig(bool with_hooks = true) {
        if (!built_in.isValid() || !data.isValid() ||
            !QDir(built_in.path()).mkpath(QStringLiteral("flows"))) {
            return;
        }
        QFile file(built_in.filePath(QStringLiteral("flows/%1.json").arg(text(kDiskCheck))));
        const QByteArray bytes = FlowSchema::canonicalBytes(FlowCollection::Flows, minimalFlow());
        if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size()) {
            return;
        }
        file.close();
        library = FlowLibrary::openAt(built_in.path(), storeIn(data.path()), {});
        bridge = std::make_unique<FlowsBridge>(*library, with_hooks ? hooks() : FlowsBridgeHooks{});
        sent = std::make_unique<QSignalSpy>(bridge.get(), &WebHostBridge::hostMessage);
        refused = std::make_unique<QSignalSpy>(bridge.get(), &WebHostBridge::refused);
        ready = true;
    }

    FlowsBridgeHooks hooks() {
        FlowsBridgeHooks out;
        out.delete_reason = [this](const QString&) {
            ++delete_asked;
            return delete_answer;
        };
        out.save_reason = [this](const QString&, const QStringList& removed) {
            ++save_asked;
            removed_shown = removed;
            return save_answer;
        };
        out.import_flow = [this] {
            ++imports;
        };
        out.export_flow = [this](const QString& id) {
            exports.append(id);
        };
        out.run_start = [this](const QString& id, FlowRunMode mode, const QJsonObject& inputs) {
            run_calls.append(QStringLiteral("start %1 %2")
                                 .arg(id,
                                      mode == FlowRunMode::Unattended
                                          ? QStringLiteral("unattended")
                                          : QStringLiteral("assisted")));
            run_inputs = inputs;
            return std::expected<void, QString>();
        };
        out.run_answer = [this](const QString& card, const QString& choice, const QString& said) {
            run_calls.append(QStringLiteral("answer %1 %2 %3").arg(card, choice, said));
            return std::expected<void, QString>();
        };
        out.run_cancel = [this] {
            run_calls.append(QStringLiteral("cancel"));
            return std::expected<void, QString>();
        };
        out.run_abandon = [this](const QString& reason) {
            run_calls.append(QStringLiteral("abandon %1").arg(reason));
            return std::expected<void, QString>();
        };
        return out;
    }

    [[nodiscard]] QString storeFolder() const {
        return QDir(data.path()).filePath(QStringLiteral("flows"));
    }

    /// Feeds @p json to the bridge as the page's text; returns the reply it sent (empty when it
    /// sent none).
    QJsonObject sendText(const QString& json) {
        const qsizetype before = sent->count();
        bridge->receive(json);
        if (sent->count() == before) {
            return {};
        }
        return QJsonDocument::fromJson(sent->last().at(0).toString().toUtf8()).object();
    }

    QJsonObject send(const QJsonObject& object) { return sendText(compact(object)); }

    /// Saves workflow @p id as the technician's own, through the library (no bridge involved).
    bool plantMine(const char* id, const QJsonObject& flow) {
        return library->save(text(id), flow, QString::fromLatin1(FlowBase::kNew), QString())
            .has_value();
    }

    /// The revision the bridge's open gives @p id.
    QString revisionOf(const char* id) {
        return send(message("open", "rev", {{QStringLiteral("id"), text(id)}}))
            .value(QStringLiteral("revision"))
            .toString();
    }
};

/// The name the library lists for @p id; empty when it has no such workflow.
QString nameOf(const FlowLibrary& library, const QString& id) {
    return library.item(id).value_or(FlowLibraryItem{}).name;
}

/// How many steps workflow @p id has as stored; 0 when there is no such workflow.
qsizetype stepCount(const FlowLibrary& library, const QString& id) {
    return library.open(id)
        .value_or(FlowOpened{})
        .document.value(QStringLiteral("nodes"))
        .toArray()
        .size();
}

bool isReplyTo(const QJsonObject& reply, const char* req) {
    return reply.value(QStringLiteral("v")).toInt() == 1 &&
           reply.value(QStringLiteral("type")).toString() == QLatin1String("reply") &&
           reply.value(QStringLiteral("req")).toString() == QLatin1String(req);
}

bool isRefusal(const QJsonObject& reply, const char* req) {
    return isReplyTo(reply, req) && !reply.value(QStringLiteral("ok")).toBool() &&
           reply.value(QStringLiteral("code")).toString() == QLatin1String("refused") &&
           !reply.value(QStringLiteral("error")).toString().isEmpty();
}

bool hasKeys(const QJsonObject& object, const QStringList& keys) {
    return std::ranges::all_of(keys,
                               [&object](const QString& key) { return object.contains(key); });
}

/// minimalFlow() renamed: a change a save can carry.
QJsonObject renamed(const QString& name) {
    QJsonObject flow = minimalFlow();
    flow.insert(QStringLiteral("name"), name);
    return flow;
}

/// minimalFlow() without its scan step: a save that removes a step.
QJsonObject withoutTheScan() {
    return flowWith(
        QJsonArray{
            node(QStringLiteral("begin"), QStringLiteral("start"), QStringLiteral("Begin"), 0),
            node(QStringLiteral("report"),
                 QStringLiteral("output"),
                 QStringLiteral("Write the report"),
                 2)},
        QJsonArray{edge(QStringLiteral("begin"), QStringLiteral("report"))});
}

QJsonObject saveMessage(const char* req, const char* id, const QString& doc, const QString& base) {
    return message("save",
                   req,
                   {{QStringLiteral("id"), text(id)},
                    {QStringLiteral("doc"), doc},
                    {QStringLiteral("base"), base}});
}

}  // namespace

class FlowBridgeTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void unknownTypeIsRefusedWithAReply();
    void unknownKeyIsRefused();
    void oversizedDocumentIsRefused();
    void badIdIsRefused();
    void malformedEnvelopeIsRefused();
    void invalidDocumentNeverReachesTheStore();
    void staleBaseIsRefusedAndNamesWhatIsStored();
    void builtInIsNeverSavedOrDeleted();
    void deleteAsksTheNativeDialog();
    void saveThatRemovesStepsAsksForAReason();
    void missingHooksRefuse();
    void readingRepliesHaveThePagesShape();
    void openAndCheckRepliesHaveThePagesShape();
    void changingRepliesHaveThePagesShape();
    void pushesSelectAndCatalog();
    void pushesTheStatusTonesAndRepliesWithThem();
    void runMessagesReachTheRunHooks();
    void runMessagesAreCheckedLikeEveryOther();
    void runMessagesWithoutHooksFail();
    void pushesTheRunViewAndRepliesWithIt();
};

// ======================================================================
// Refusals
// ======================================================================

void FlowBridgeTests::unknownTypeIsRefusedWithAReply() {
    Rig rig;
    QVERIFY(rig.ready);
    QSignalSpy changed(rig.bridge.get(), &FlowsBridge::libraryChanged);
    // A workflow is data: nothing the page sends changes a mode, a gate or an approval, and a run
    // starts only through run_start (the panel's, after its native questions).
    int index = 0;
    for (const char* type : {"run_step", "set_mode", "approve", "answer", "eval"}) {
        const QByteArray req = QByteArrayLiteral("u") + QByteArray::number(++index);
        const QJsonObject reply = rig.send(message(type, req.constData()));
        QVERIFY2(isRefusal(reply, req.constData()), type);
        QVERIFY2(reply.value(QStringLiteral("error")).toString().contains(QLatin1String(type)),
                 type);
    }
    QCOMPARE(rig.refused->count(), index);
    QCOMPARE(changed.count(), 0);
}

void FlowBridgeTests::unknownKeyIsRefused() {
    Rig rig;
    QVERIFY(rig.ready);
    QJsonObject list = message("list", "k1");
    list.insert(QStringLiteral("extra"), 1);
    QVERIFY(isRefusal(rig.send(list), "k1"));
    QJsonObject open = message("open", "k2", {{QStringLiteral("id"), text(kDiskCheck)}});
    open.insert(QStringLiteral("path"), QStringLiteral("C:\\Windows"));
    const QJsonObject reply = rig.send(open);
    QVERIFY(isRefusal(reply, "k2"));
    QVERIFY(reply.value(QStringLiteral("error")).toString().contains(QLatin1String("path")));
    // A field the type takes but left out is refused too.
    QVERIFY(isRefusal(rig.send(message("open", "k3")), "k3"));
    QCOMPARE(rig.refused->count(), 3);
}

void FlowBridgeTests::oversizedDocumentIsRefused() {
    Rig rig;
    QVERIFY(rig.ready);
    const QString huge(FlowsBridge::kMaxDocumentBytes + 1, u'x');
    const QJsonObject reply = rig.send(message(
        "check", "o1", {{QStringLiteral("id"), text(kDiskCheck)}, {QStringLiteral("doc"), huge}}));
    QVERIFY(isRefusal(reply, "o1"));
    // Past the web host's own cap the base refuses before the bridge reads a request id, so no
    // reply can be addressed: refused, and nothing sent.
    const QString past_cap(WebHostBridge::kMaxMessageBytes + 1, u'x');
    QVERIFY(rig.sendText(compact(message("check",
                                         "o2",
                                         {{QStringLiteral("id"), text(kDiskCheck)},
                                          {QStringLiteral("doc"), past_cap}})))
                .isEmpty());
    QCOMPARE(rig.refused->count(), 2);
}

void FlowBridgeTests::badIdIsRefused() {
    Rig rig;
    QVERIFY(rig.ready);
    int index = 0;
    for (const char* id : {"..", "../secret", "..\\secret", "C:", "Disk-Check", "a/b", ""}) {
        const QByteArray req = QByteArrayLiteral("i") + QByteArray::number(++index);
        QVERIFY2(isRefusal(
                     rig.send(message("open", req.constData(), {{QStringLiteral("id"), text(id)}})),
                     req.constData()),
                 id);
    }
    // A part id is checked by the parts rule: a workflow id is not a part's.
    QVERIFY(isRefusal(rig.send(message("part", "p1", {{QStringLiteral("id"), text(kDiskCheck)}})),
                      "p1"));
    QCOMPARE(rig.refused->count(), index + 1);
}

void FlowBridgeTests::malformedEnvelopeIsRefused() {
    Rig rig;
    QVERIFY(rig.ready);
    QJsonObject wrong_version = message("list", "e1");
    wrong_version.insert(QStringLiteral("v"), 2);
    QVERIFY(isRefusal(rig.send(wrong_version), "e1"));
    // No usable request id: refused, and no reply can be addressed.
    for (const char* req : {"", "R1", "has space", "x123456789012345678901234567890123"}) {
        QVERIFY2(rig.send(message("list", req)).isEmpty(), req);
    }
    const QJsonObject revision =
        saveMessage("e2", kDiskCheck, canonicalText(minimalFlow()), QString());
    QVERIFY(isRefusal(rig.send(revision), "e2"));
    QCOMPARE(rig.refused->count(), 6);
}

void FlowBridgeTests::invalidDocumentNeverReachesTheStore() {
    Rig rig;
    QVERIFY(rig.ready);
    QVERIFY(!QFileInfo::exists(rig.storeFolder()));
    // A step with a key the schema does not list: a typo cannot hide as data.
    QJsonObject flow = minimalFlow();
    QJsonArray nodes = flow.value(QStringLiteral("nodes")).toArray();
    QJsonObject scan = nodes.at(1).toObject();
    scan.insert(QStringLiteral("condtion"), QStringLiteral("always"));
    nodes.replace(1, scan);
    flow.insert(QStringLiteral("nodes"), nodes);
    const QJsonObject reply =
        rig.send(saveMessage("s1", "fresh-one", compact(flow), text(kOtherRevision)));
    QVERIFY(isReplyTo(reply, "s1"));
    QCOMPARE(reply.value(QStringLiteral("code")).toString(), QStringLiteral("invalid"));
    QVERIFY(!reply.value(QStringLiteral("findings")).toArray().isEmpty());
    // Duplicated keys: QJsonDocument would keep the last; the strict reader refuses.
    const QString twice = QStringLiteral("{\"name\":\"a\",\"name\":\"b\"}");
    const QJsonObject dup = rig.send(saveMessage("s2", "fresh-one", twice, text(kOtherRevision)));
    QCOMPARE(dup.value(QStringLiteral("code")).toString(), QStringLiteral("invalid"));
    // Nothing was opened or made for either.
    QVERIFY(!QFileInfo::exists(rig.storeFolder()));
    QVERIFY(!rig.library->item(QStringLiteral("fresh-one")).has_value());
}

void FlowBridgeTests::staleBaseIsRefusedAndNamesWhatIsStored() {
    Rig rig;
    QVERIFY(rig.ready);
    QVERIFY(rig.plantMine(kMine, minimalFlow()));
    const QString opened = rig.revisionOf(kMine);
    QVERIFY(!opened.isEmpty());
    const QJsonObject first =
        rig.send(saveMessage("t1", kMine, canonicalText(renamed(QStringLiteral("First"))), opened));
    QVERIFY2(first.value(QStringLiteral("ok")).toBool(),
             qPrintable(first.value(QStringLiteral("error")).toString()));
    const QString now = first.value(QStringLiteral("revision")).toString();
    QVERIFY(!now.isEmpty() && now != opened);
    // A second save over the revision first opened: what is stored is no longer that.
    const QJsonObject stale = rig.send(
        saveMessage("t2", kMine, canonicalText(renamed(QStringLiteral("Second"))), opened));
    QVERIFY(isReplyTo(stale, "t2"));
    QCOMPARE(stale.value(QStringLiteral("code")).toString(), QStringLiteral("stale"));
    QCOMPARE(stale.value(QStringLiteral("current_revision")).toString(), now);
    QCOMPARE(nameOf(*rig.library, text(kMine)), QStringLiteral("First"));
}

void FlowBridgeTests::builtInIsNeverSavedOrDeleted() {
    Rig rig;
    QVERIFY(rig.ready);
    const QString revision = rig.revisionOf(kDiskCheck);
    const QJsonObject saved = rig.send(saveMessage(
        "b1", kDiskCheck, canonicalText(renamed(QStringLiteral("Mine now"))), revision));
    QCOMPARE(saved.value(QStringLiteral("code")).toString(), QStringLiteral("readonly"));
    const QJsonObject removed =
        rig.send(message("remove", "b2", {{QStringLiteral("id"), text(kDiskCheck)}}));
    QCOMPARE(removed.value(QStringLiteral("code")).toString(), QStringLiteral("readonly"));
    // Refused before any dialog, and before any folder is made.
    QCOMPARE(rig.delete_asked, 0);
    QVERIFY(!QFileInfo::exists(rig.storeFolder()));
    QCOMPARE(nameOf(*rig.library, text(kDiskCheck)),
             minimalFlow().value(QStringLiteral("name")).toString());
}

// ======================================================================
// The native dialogs
// ======================================================================

void FlowBridgeTests::deleteAsksTheNativeDialog() {
    Rig rig;
    QVERIFY(rig.ready);
    QVERIFY(rig.plantMine(kMine, minimalFlow()));
    QSignalSpy changed(rig.bridge.get(), &FlowsBridge::libraryChanged);
    rig.delete_answer = std::nullopt;
    const QJsonObject cancelled =
        rig.send(message("remove", "d1", {{QStringLiteral("id"), text(kMine)}}));
    QCOMPARE(cancelled.value(QStringLiteral("code")).toString(), QStringLiteral("cancelled"));
    QCOMPARE(rig.delete_asked, 1);
    QVERIFY(rig.library->item(text(kMine)).has_value());
    rig.delete_answer = QStringLiteral("replaced by a better one");
    const QJsonObject removed =
        rig.send(message("remove", "d2", {{QStringLiteral("id"), text(kMine)}}));
    QVERIFY(removed.value(QStringLiteral("ok")).toBool());
    QCOMPARE(removed.value(QStringLiteral("removed")).toString(), text(kMine));
    QCOMPARE(rig.delete_asked, 2);
    QVERIFY(!rig.library->item(text(kMine)).has_value());
    QCOMPARE(changed.count(), 1);
    QCOMPARE(changed.first().at(0).toString(), QString());
}

void FlowBridgeTests::saveThatRemovesStepsAsksForAReason() {
    Rig rig;
    QVERIFY(rig.ready);
    QVERIFY(rig.plantMine(kMine, minimalFlow()));
    rig.save_answer = std::nullopt;
    const QJsonObject cancelled =
        rig.send(saveMessage("r1", kMine, canonicalText(withoutTheScan()), rig.revisionOf(kMine)));
    QCOMPARE(cancelled.value(QStringLiteral("code")).toString(), QStringLiteral("cancelled"));
    QCOMPARE(rig.save_asked, 1);
    QVERIFY(rig.removed_shown.join(u' ').contains(QLatin1String("scan")));
    rig.save_answer = QStringLiteral("the scan moved to its own workflow");
    const QJsonObject saved =
        rig.send(saveMessage("r2", kMine, canonicalText(withoutTheScan()), rig.revisionOf(kMine)));
    QVERIFY2(saved.value(QStringLiteral("ok")).toBool(),
             qPrintable(saved.value(QStringLiteral("error")).toString()));
    QCOMPARE(rig.save_asked, 2);
    QCOMPARE(stepCount(*rig.library, text(kMine)), 2);
}

void FlowBridgeTests::missingHooksRefuse() {
    Rig rig(false);
    QVERIFY(rig.ready);
    QVERIFY(rig.plantMine(kMine, minimalFlow()));
    const QJsonObject removed =
        rig.send(message("remove", "h1", {{QStringLiteral("id"), text(kMine)}}));
    QCOMPARE(removed.value(QStringLiteral("code")).toString(), QStringLiteral("failed"));
    QVERIFY(rig.library->item(text(kMine)).has_value());
    const QJsonObject reasonless =
        rig.send(saveMessage("h2", kMine, canonicalText(withoutTheScan()), rig.revisionOf(kMine)));
    QCOMPARE(reasonless.value(QStringLiteral("code")).toString(), QStringLiteral("failed"));
    QCOMPARE(stepCount(*rig.library, text(kMine)), 3);
    QCOMPARE(rig.send(message("import", "h3")).value(QStringLiteral("code")).toString(),
             QStringLiteral("failed"));
    QCOMPARE(rig.send(message("export", "h4", {{QStringLiteral("id"), text(kMine)}}))
                 .value(QStringLiteral("code"))
                 .toString(),
             QStringLiteral("failed"));
}

// ======================================================================
// Reply shapes and pushes
// ======================================================================

void FlowBridgeTests::readingRepliesHaveThePagesShape() {
    Rig rig;
    QVERIFY(rig.ready);
    const QJsonObject ready = rig.send(message("ready", "a1"));
    QVERIFY(isReplyTo(ready, "a1") && ready.value(QStringLiteral("ok")).toBool());
    QVERIFY(hasKeys(
        ready,
        {QStringLiteral("select"), QStringLiteral("can_write"), QStringLiteral("store_error")}));

    const QJsonObject list = rig.send(message("list", "a2"));
    const QJsonArray items = list.value(QStringLiteral("items")).toArray();
    QCOMPARE(items.size(), 1);
    QVERIFY(hasKeys(items.first().toObject(),
                    {QStringLiteral("id"),
                     QStringLiteral("name"),
                     QStringLiteral("category"),
                     QStringLiteral("built_in"),
                     QStringLiteral("check"),
                     QStringLiteral("errors"),
                     QStringLiteral("warnings")}));

    const QJsonObject schema = rig.send(message("schema", "a3"));
    QVERIFY(hasKeys(schema,
                    {QStringLiteral("kinds"),
                     QStringLiteral("side_kinds"),
                     QStringLiteral("groups"),
                     QStringLiteral("icons"),
                     QStringLiteral("risks"),
                     QStringLiteral("edge_types"),
                     QStringLiteral("from_part"),
                     QStringLiteral("tools"),
                     QStringLiteral("limits")}));
    QCOMPARE(schema.value(QStringLiteral("kinds")).toArray().size(), FlowSchema::kinds().size());
    QVERIFY(
        hasKeys(schema.value(QStringLiteral("tools")).toArray().first().toObject(),
                {QStringLiteral("name"), QStringLiteral("operations"), QStringLiteral("shell")}));

    const QJsonObject parts = rig.send(message("parts", "a4"));
    QVERIFY(parts.value(QStringLiteral("ok")).toBool());
    QVERIFY(parts.value(QStringLiteral("parts")).isArray());
    QCOMPARE(rig.send(message("part", "a5", {{QStringLiteral("id"), QStringLiteral("part-none")}}))
                 .value(QStringLiteral("code"))
                 .toString(),
             QStringLiteral("missing"));
}

void FlowBridgeTests::openAndCheckRepliesHaveThePagesShape() {
    Rig rig;
    QVERIFY(rig.ready);
    const QJsonObject open =
        rig.send(message("open", "a6", {{QStringLiteral("id"), text(kDiskCheck)}}));
    QVERIFY(hasKeys(open,
                    {QStringLiteral("id"),
                     QStringLiteral("doc"),
                     QStringLiteral("revision"),
                     QStringLiteral("built_in"),
                     QStringLiteral("parts"),
                     QStringLiteral("findings")}));
    QVERIFY(open.value(QStringLiteral("built_in")).toBool());
    QCOMPARE(open.value(QStringLiteral("doc")).toString(), canonicalText(minimalFlow()));
    QCOMPARE(rig.send(message("open", "a7", {{QStringLiteral("id"), QStringLiteral("not-there")}}))
                 .value(QStringLiteral("code"))
                 .toString(),
             QStringLiteral("missing"));

    // A step that claims less risk than its command has: the check names it, at that step.
    QJsonObject risky = minimalFlow();
    QJsonArray nodes = risky.value(QStringLiteral("nodes")).toArray();
    nodes.replace(1,
                  actionStep(QStringLiteral("scan"),
                             QStringLiteral("Remove-Item C:\\Temp\\x"),
                             QStringLiteral("read_only"),
                             1));
    risky.insert(QStringLiteral("nodes"), nodes);
    const QJsonObject check = rig.send(
        message("check",
                "a8",
                {{QStringLiteral("id"), text(kMine)}, {QStringLiteral("doc"), compact(risky)}}));
    const QJsonArray findings = check.value(QStringLiteral("findings")).toArray();
    QVERIFY(!findings.isEmpty());
    QVERIFY(hasKeys(findings.first().toObject(),
                    {QStringLiteral("level"),
                     QStringLiteral("rule"),
                     QStringLiteral("path"),
                     QStringLiteral("message")}));
    QVERIFY(std::any_of(findings.begin(), findings.end(), [](const QJsonValue& finding) {
        return finding.toObject()
            .value(QStringLiteral("path"))
            .toString()
            .startsWith(QLatin1String("nodes/scan"));
    }));
    const QJsonObject unreadable = rig.send(message(
        "check",
        "a9",
        {{QStringLiteral("id"), text(kMine)}, {QStringLiteral("doc"), QStringLiteral("{")}}));
    QCOMPARE(unreadable.value(QStringLiteral("findings")).toArray().size(), 1);
}

void FlowBridgeTests::changingRepliesHaveThePagesShape() {
    Rig rig;
    QVERIFY(rig.ready);
    QSignalSpy outcomes(rig.bridge.get(), &FlowsBridge::outcome);
    const QJsonObject created =
        rig.send(message("new", "c1", {{QStringLiteral("name"), QStringLiteral("Shop check")}}));
    QVERIFY(created.value(QStringLiteral("ok")).toBool());
    const QString id = created.value(QStringLiteral("id")).toString();
    QCOMPARE(id, QStringLiteral("shop-check"));

    const QJsonObject copy =
        rig.send(message("duplicate", "c2", {{QStringLiteral("id"), text(kDiskCheck)}}));
    QVERIFY(copy.value(QStringLiteral("ok")).toBool());
    QVERIFY(rig.library->item(copy.value(QStringLiteral("id")).toString()).has_value());

    // Two saves, then the version the second replaced is put back.
    const QByteArray mine = id.toLatin1();
    const QJsonObject saved =
        rig.send(saveMessage("c3",
                             mine.constData(),
                             canonicalText(renamed(QStringLiteral("Shop check, edited"))),
                             rig.revisionOf(mine.constData())));
    QVERIFY2(saved.value(QStringLiteral("ok")).toBool(),
             qPrintable(saved.value(QStringLiteral("error")).toString()));
    QVERIFY(hasKeys(saved, {QStringLiteral("revision"), QStringLiteral("changed")}));
    const QJsonObject history = rig.send(message("history", "c4", {{QStringLiteral("id"), id}}));
    const QJsonArray versions = history.value(QStringLiteral("versions")).toArray();
    QVERIFY(!versions.isEmpty());
    QVERIFY(hasKeys(versions.first().toObject(),
                    {QStringLiteral("version"),
                     QStringLiteral("when"),
                     QStringLiteral("by"),
                     QStringLiteral("reason")}));
    const QJsonObject restored = rig.send(message(
        "restore",
        "c5",
        {{QStringLiteral("id"), id},
         {QStringLiteral("version"), versions.first().toObject().value(QStringLiteral("version"))},
         {QStringLiteral("base"), saved.value(QStringLiteral("revision"))}}));
    QVERIFY2(restored.value(QStringLiteral("ok")).toBool(),
             qPrintable(restored.value(QStringLiteral("error")).toString()));
    QVERIFY(restored.contains(QStringLiteral("revision")));
    QCOMPARE(nameOf(*rig.library, id), QStringLiteral("Shop check"));

    QVERIFY(rig.send(message("import", "c6")).value(QStringLiteral("ok")).toBool());
    QCOMPARE(rig.imports, 1);
    QVERIFY(rig.send(message("export", "c7", {{QStringLiteral("id"), id}}))
                .value(QStringLiteral("ok"))
                .toBool());
    QCOMPARE(rig.exports, QStringList{id});
    // Each change says what it did, for the status bar; none failed.
    QCOMPARE(outcomes.count(), 4);
    QVERIFY(std::ranges::none_of(outcomes,
                                 [](const QList<QVariant>& call) { return call.at(1).toBool(); }));
}

void FlowBridgeTests::pushesSelectAndCatalog() {
    Rig rig;
    QVERIFY(rig.ready);
    rig.bridge->pushSelect(text(kDiskCheck));
    const QJsonObject select =
        QJsonDocument::fromJson(rig.sent->last().at(0).toString().toUtf8()).object();
    QCOMPARE(select.value(QStringLiteral("type")).toString(), QStringLiteral("select"));
    QCOMPARE(select.value(QStringLiteral("id")).toString(), text(kDiskCheck));
    QCOMPARE(rig.send(message("ready", "q1")).value(QStringLiteral("select")).toString(),
             text(kDiskCheck));
    rig.bridge->pushCatalog();
    const QJsonObject catalog =
        QJsonDocument::fromJson(rig.sent->last().at(0).toString().toUtf8()).object();
    QCOMPARE(catalog.value(QStringLiteral("type")).toString(), QStringLiteral("catalog"));
    QCOMPARE(rig.refused->count(), 0);
}

// The panel gives the bridge its status bar's tones (test_flows_panel checks which); the page
// gets them as a "theme" push, and a page that loads later in its "ready" reply.
void FlowBridgeTests::pushesTheStatusTonesAndRepliesWithThem() {
    Rig rig;
    QVERIFY(rig.ready);
    const QJsonObject tones{
        {QStringLiteral("error"), text(sak::ui::kColorError)},
        {QStringLiteral("warning"), text(sak::ui::kColorWarning)},
    };
    rig.bridge->pushStatusTones(tones);
    const QJsonObject theme =
        QJsonDocument::fromJson(rig.sent->last().at(0).toString().toUtf8()).object();
    QCOMPARE(theme.value(QStringLiteral("v")).toInt(), 1);
    QCOMPARE(theme.value(QStringLiteral("type")).toString(), QStringLiteral("theme"));
    QCOMPARE(theme.value(QStringLiteral("tones")).toObject(), tones);
    QCOMPARE(rig.send(message("ready", "t1")).value(QStringLiteral("tones")).toObject(), tones);
    QCOMPARE(rig.refused->count(), 0);
}

// ======================================================================
// A workflow run
// ======================================================================

namespace {

QJsonObject runStart(const char* req, const char* mode, const QJsonObject& inputs = {}) {
    return message("run_start",
                   req,
                   {
                       {QStringLiteral("id"), text(kDiskCheck)},
                       {QStringLiteral("mode"), text(mode)},
                       {QStringLiteral("inputs"), inputs},
                   });
}

QJsonObject runAnswer(const char* req, const QString& card, const QString& said) {
    return message("run_answer",
                   req,
                   {
                       {QStringLiteral("card"), card},
                       {QStringLiteral("choice"), QStringLiteral("allow_once")},
                       {QStringLiteral("text"), said},
                   });
}

bool isOk(const QJsonObject& reply, const char* req) {
    return isReplyTo(reply, req) && reply.value(QStringLiteral("ok")).toBool();
}

}  // namespace

// run_start, run_answer, run_cancel and run_abandon reach the panel's run hooks with what the
// page sent, and each is answered once.
void FlowBridgeTests::runMessagesReachTheRunHooks() {
    Rig rig;
    QVERIFY(rig.ready);
    const QJsonObject inputs{{QStringLiteral("disk_number"), QStringLiteral("3")}};
    QVERIFY(isOk(rig.send(runStart("r1", "unattended", inputs)), "r1"));
    QCOMPARE(rig.run_inputs, inputs);
    QVERIFY(isOk(rig.send(runStart("r2", "assisted")), "r2"));
    QVERIFY(isOk(rig.send(runAnswer("r3",
                                    QStringLiteral("question-20261124-0a1b-3"),
                                    QStringLiteral("looks right"))),
                 "r3"));
    QVERIFY(isOk(rig.send(message("run_cancel", "r4")), "r4"));
    QVERIFY(isOk(rig.send(message("run_abandon",
                                  "r5",
                                  {{QStringLiteral("reason"), QStringLiteral("customer left")}})),
                 "r5"));
    QCOMPARE(rig.run_calls,
             QStringList({
                 QStringLiteral("start disk-check unattended"),
                 QStringLiteral("start disk-check assisted"),
                 QStringLiteral("answer question-20261124-0a1b-3 allow_once looks right"),
                 QStringLiteral("cancel"),
                 QStringLiteral("abandon customer left"),
             }));
    QCOMPARE(rig.refused->count(), 0);
}

// Every run message is checked before anything acts: an unknown key, a mode that is not one, an
// input that is not an input id or not text, a card id the rule refuses, oversized text and an
// empty reason are refused with a reply, and no hook is called.
void FlowBridgeTests::runMessagesAreCheckedLikeEveryOther() {
    Rig rig;
    QVERIFY(rig.ready);
    QJsonObject extra = runStart("c1", "assisted");
    extra.insert(QStringLiteral("extra"), 1);
    QVERIFY(isRefusal(rig.send(extra), "c1"));
    QJsonObject gate = runStart("c2", "assisted");
    gate.insert(QStringLiteral("approve"), true);
    QVERIFY(isRefusal(rig.send(gate), "c2"));
    QVERIFY(isRefusal(rig.send(runStart("c3", "full_access")), "c3"));
    QVERIFY(isRefusal(
        rig.send(runStart("c4", "assisted", {{QStringLiteral("Bad Key"), QStringLiteral("x")}})),
        "c4"));
    QVERIFY(isRefusal(rig.send(runStart("c5", "assisted", {{QStringLiteral("disk"), 3}})), "c5"));
    QVERIFY(isRefusal(rig.send(runAnswer("c6", QStringLiteral("../card"), QString())), "c6"));
    const QString oversized(static_cast<int>(FlowsBridge::kMaxRunTextBytes) + 1, u'x');
    QVERIFY(isRefusal(rig.send(runAnswer("c7", QStringLiteral("card-1"), oversized)), "c7"));
    QJsonObject cancel = message("run_cancel", "c8");
    cancel.insert(QStringLiteral("reason"), QStringLiteral("no"));
    QVERIFY(isRefusal(rig.send(cancel), "c8"));
    QVERIFY(isRefusal(
        rig.send(message("run_abandon", "c9", {{QStringLiteral("reason"), QStringLiteral("  ")}})),
        "c9"));
    QVERIFY(isRefusal(rig.send(message("run_answer",
                                       "c10",
                                       {{QStringLiteral("card"), QStringLiteral("card-1")}})),
                      "c10"));
    QCOMPARE(rig.refused->count(), 10);
    QVERIFY(rig.run_calls.isEmpty());
}

void FlowBridgeTests::runMessagesWithoutHooksFail() {
    Rig rig(false);
    QVERIFY(rig.ready);
    const QList<QJsonObject> messages{
        runStart("h1", "assisted"),
        runAnswer("h2", QStringLiteral("card-1"), QString()),
        message("run_cancel", "h3"),
        message("run_abandon", "h4", {{QStringLiteral("reason"), QStringLiteral("gone")}}),
    };
    for (const QJsonObject& sent : messages) {
        const QJsonObject reply = rig.send(sent);
        QVERIFY(
            isReplyTo(reply, sent.value(QStringLiteral("req")).toString().toLatin1().constData()));
        QVERIFY(!reply.value(QStringLiteral("ok")).toBool());
        QCOMPARE(reply.value(QStringLiteral("code")).toString(), QStringLiteral("failed"));
    }
}

// The run view is a push the page draws from, and a page that loads later has it in its
// "ready" reply.
void FlowBridgeTests::pushesTheRunViewAndRepliesWithIt() {
    Rig rig;
    QVERIFY(rig.ready);
    const QJsonObject view{
        {QStringLiteral("run_id"), QStringLiteral("20261124-101500-0a1b2c3d")},
        {QStringLiteral("state"), QStringLiteral("open")},
        {QStringLiteral("cards"), QJsonArray()},
    };
    rig.bridge->pushRunEvent(view);
    const QJsonObject pushed =
        QJsonDocument::fromJson(rig.sent->last().at(0).toString().toUtf8()).object();
    QCOMPARE(pushed.value(QStringLiteral("v")).toInt(), 1);
    QCOMPARE(pushed.value(QStringLiteral("type")).toString(), QStringLiteral("run_event"));
    QCOMPARE(pushed.value(QStringLiteral("run")).toObject(), view);
    QCOMPARE(rig.send(message("ready", "v1")).value(QStringLiteral("run")).toObject(), view);
    QCOMPARE(rig.refused->count(), 0);
}

QTEST_GUILESS_MAIN(FlowBridgeTests)
#include "test_flow_bridge.moc"
