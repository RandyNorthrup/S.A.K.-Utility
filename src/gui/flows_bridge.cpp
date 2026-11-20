// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/flows_bridge.h"

#include "sak/flow/flow_ids.h"
#include "sak/flow/flow_json.h"
#include "sak/flow/flow_schema.h"
#include "sak/flow/flow_store.h"

#include <QHash>
#include <QJsonValue>
#include <QList>
#include <QRegularExpression>
#include <QSet>

#include <cstdint>
#include <utility>

namespace sak {

namespace {

using flow::FlowCollection;
using flow::FlowStoreErrorCode;

// ======================================================================
// The message table
// ======================================================================

/// What one field of a message holds.
enum class FieldKind : std::uint8_t {
    FlowId,    ///< a workflow id (FlowIds, the workflows collection)
    PartId,    ///< a part id (FlowIds, the parts collection)
    Document,  ///< a workflow's JSON text, at most kMaxDocumentBytes
    Revision,  ///< the revision a save or restore is made over
    Version,   ///< a kept version's name (FlowIds::validVersionName)
    Name,      ///< a new workflow's name, at most FlowLimits::kName characters
    Mode,      ///< a run's mode: "assisted" (Step by step) or "unattended" (Run all)
    Inputs,    ///< a run's inputs: input id -> text, at most FlowLimits::kInputs of them
    CardId,    ///< a run card's id: [a-z0-9-]{1,80}
    Choice,    ///< a card's answer choice, at most kMaxChoiceBytes
    Text,      ///< a card's answer text (a value, evidence or a reason), at most kMaxRunTextBytes
    Reason,    ///< why a run is abandoned: not empty, at most kMaxRunTextBytes
};

struct FieldSpec {
    QString key;
    FieldKind kind{FieldKind::FlowId};
};

/// One field of a message's table row.
FieldSpec field(const char* key, FieldKind kind) {
    return FieldSpec{.key = QString::fromLatin1(key), .kind = kind};
}

/// Every message the page may send, and the fields each takes (all of them required). A type
/// that is not here, or a key a type does not take, is refused.
const QHash<QString, QList<FieldSpec>>& messageTable() {
    static const QHash<QString, QList<FieldSpec>> kTable = [] {
        const QList<FieldSpec> none;
        const QList<FieldSpec> flow_id{field("id", FieldKind::FlowId)};
        const QList<FieldSpec> check{
            field("id", FieldKind::FlowId),
            field("doc", FieldKind::Document),
        };
        const QList<FieldSpec> save{
            field("id", FieldKind::FlowId),
            field("doc", FieldKind::Document),
            field("base", FieldKind::Revision),
        };
        const QList<FieldSpec> restore{
            field("id", FieldKind::FlowId),
            field("version", FieldKind::Version),
            field("base", FieldKind::Revision),
        };
        const QList<FieldSpec> run_start{
            field("id", FieldKind::FlowId),
            field("mode", FieldKind::Mode),
            field("inputs", FieldKind::Inputs),
        };
        const QList<FieldSpec> run_answer{
            field("card", FieldKind::CardId),
            field("choice", FieldKind::Choice),
            field("text", FieldKind::Text),
        };
        return QHash<QString, QList<FieldSpec>>{
            {QStringLiteral("ready"), none},
            {QStringLiteral("list"), none},
            {QStringLiteral("schema"), none},
            {QStringLiteral("parts"), none},
            {QStringLiteral("part"), {field("id", FieldKind::PartId)}},
            {QStringLiteral("open"), flow_id},
            {QStringLiteral("check"), check},
            {QStringLiteral("save"), save},
            {QStringLiteral("duplicate"), flow_id},
            {QStringLiteral("remove"), flow_id},
            {QStringLiteral("history"), flow_id},
            {QStringLiteral("restore"), restore},
            {QStringLiteral("new"), {field("name", FieldKind::Name)}},
            {QStringLiteral("import"), none},
            {QStringLiteral("export"), flow_id},
            {QStringLiteral("run_start"), run_start},
            {QStringLiteral("run_answer"), run_answer},
            {QStringLiteral("run_cancel"), none},
            {QStringLiteral("run_abandon"), {field("reason", FieldKind::Reason)}},
        };
    }();
    return kTable;
}

/// The keys every message carries besides its fields.
const QStringList& envelopeKeys() {
    static const QStringList kKeys{
        QStringLiteral("v"),
        QStringLiteral("type"),
        QStringLiteral("req"),
    };
    return kKeys;
}

const QRegularExpression& requestIdPattern() {
    static const QRegularExpression kPattern(QStringLiteral("^[a-z0-9-]{1,32}$"));
    return kPattern;
}

const QRegularExpression& cardIdPattern() {
    static const QRegularExpression kPattern(
        QStringLiteral("^[a-z0-9-]{1,%1}$").arg(FlowsBridge::kMaxCardIdLength));
    return kPattern;
}

/// Longest workflow input id, as the schema allows one.
constexpr qsizetype kInputIdMaxLength = 40;

/// A workflow input's id, as the schema allows one.
const QRegularExpression& inputIdPattern() {
    static const QRegularExpression kPattern(
        QStringLiteral("^[a-z][a-z0-9_]{0,%1}$").arg(kInputIdMaxLength - 1));
    return kPattern;
}

const QRegularExpression& revisionPattern() {
    static const QRegularExpression kPattern(QStringLiteral("^[a-z0-9-]{1,40}$"));
    return kPattern;
}

/// Why @p value is not text of at most @p max_bytes bytes of UTF-8, or empty.
QString textProblem(const QJsonValue& value, qsizetype max_bytes) {
    if (!value.isString()) {
        return QStringLiteral("must be text");
    }
    if (value.toString().toUtf8().size() > max_bytes) {
        return QStringLiteral("is longer than %1 bytes").arg(max_bytes);
    }
    return {};
}

QString nameProblem(const QJsonValue& value) {
    if (!value.isString()) {
        return QStringLiteral("must be text");
    }
    const QString name = value.toString().simplified();
    if (name.isEmpty()) {
        return QStringLiteral("is empty");
    }
    if (name.size() > flow::FlowLimits::kName) {
        return QStringLiteral("is longer than %1 characters").arg(flow::FlowLimits::kName);
    }
    return {};
}

QString idProblem(const QJsonValue& value, FlowCollection collection) {
    if (!value.isString()) {
        return QStringLiteral("must be text");
    }
    return flow::FlowIds::problem(value.toString(), collection);
}

QString patternProblem(const QJsonValue& value, const QRegularExpression& pattern) {
    if (!value.isString() || !pattern.match(value.toString()).hasMatch()) {
        return QStringLiteral("is not a revision");
    }
    return {};
}

QString modeProblem(const QJsonValue& value) {
    const QString mode = value.toString();
    if (!value.isString() ||
        (mode != QLatin1String("assisted") && mode != QLatin1String("unattended"))) {
        return QStringLiteral("must be assisted or unattended");
    }
    return {};
}

QString inputsProblem(const QJsonValue& value) {
    if (!value.isObject()) {
        return QStringLiteral("must be an object of input ids and their values");
    }
    const QJsonObject inputs = value.toObject();
    if (inputs.size() > flow::FlowLimits::kInputs) {
        return QStringLiteral("has more than %1 inputs").arg(flow::FlowLimits::kInputs);
    }
    for (auto it = inputs.constBegin(); it != inputs.constEnd(); ++it) {
        if (!inputIdPattern().match(it.key()).hasMatch()) {
            return QStringLiteral("names %1, which is not an input id")
                .arg(it.key().left(kInputIdMaxLength));
        }
        if (const QString why = textProblem(it.value(), FlowsBridge::kMaxRunTextBytes);
            !why.isEmpty()) {
            return QStringLiteral("%1 %2").arg(it.key(), why);
        }
    }
    return {};
}

QString cardIdProblem(const QJsonValue& value) {
    if (!value.isString() || !cardIdPattern().match(value.toString()).hasMatch()) {
        return QStringLiteral("is not a card id");
    }
    return {};
}

QString reasonProblem(const QJsonValue& value) {
    if (const QString why = textProblem(value, FlowsBridge::kMaxRunTextBytes); !why.isEmpty()) {
        return why;
    }
    return value.toString().simplified().isEmpty() ? QStringLiteral("is empty") : QString();
}

QString versionProblem(const QJsonValue& value) {
    if (!value.isString() || !flow::FlowIds::validVersionName(value.toString())) {
        return QStringLiteral("is not a version name");
    }
    return {};
}

/// Why @p value is not what a run message's field of @p kind holds, or empty.
QString runFieldProblem(FieldKind kind, const QJsonValue& value) {
    switch (kind) {
    case FieldKind::Mode:
        return modeProblem(value);
    case FieldKind::Inputs:
        return inputsProblem(value);
    case FieldKind::CardId:
        return cardIdProblem(value);
    case FieldKind::Choice:
        return textProblem(value, FlowsBridge::kMaxChoiceBytes);
    case FieldKind::Text:
        return textProblem(value, FlowsBridge::kMaxRunTextBytes);
    case FieldKind::Reason:
        return reasonProblem(value);
    default:
        break;
    }
    return QStringLiteral("is not a known field");
}

/// Why @p value is not what a field of @p kind holds, or empty.
QString fieldProblem(FieldKind kind, const QJsonValue& value) {
    switch (kind) {
    case FieldKind::FlowId:
        return idProblem(value, FlowCollection::Flows);
    case FieldKind::PartId:
        return idProblem(value, FlowCollection::Parts);
    case FieldKind::Document:
        return textProblem(value, FlowsBridge::kMaxDocumentBytes);
    case FieldKind::Revision:
        return patternProblem(value, revisionPattern());
    case FieldKind::Version:
        return versionProblem(value);
    case FieldKind::Name:
        return nameProblem(value);
    default:
        break;
    }
    return runFieldProblem(kind, value);
}

/// The request id of @p message when it is one, else empty.
QString requestIdOf(const QJsonObject& message) {
    const QJsonValue req = message.value(QStringLiteral("req"));
    if (!req.isString() || !requestIdPattern().match(req.toString()).hasMatch()) {
        return {};
    }
    return req.toString();
}

std::expected<void, QString> checkEnvelope(const QJsonObject& message) {
    const QJsonValue version = message.value(QStringLiteral("v"));
    if (!version.isDouble() || version.toDouble() != FlowsBridge::kProtocolVersion) {
        return std::unexpected(
            QStringLiteral("\"v\" must be %1").arg(FlowsBridge::kProtocolVersion));
    }
    if (requestIdOf(message).isEmpty()) {
        return std::unexpected(QStringLiteral("\"req\" must be 1 to %1 of a-z, 0-9 and '-'")
                                   .arg(FlowsBridge::kMaxRequestIdLength));
    }
    return {};
}

std::expected<void, QString> checkFields(const QJsonObject& message,
                                         const QList<FieldSpec>& fields) {
    QSet<QString> allowed(envelopeKeys().cbegin(), envelopeKeys().cend());
    for (const FieldSpec& field : fields) {
        allowed.insert(field.key);
    }
    for (auto it = message.constBegin(); it != message.constEnd(); ++it) {
        if (!allowed.contains(it.key())) {
            return std::unexpected(QStringLiteral("unknown key \"%1\"").arg(it.key()));
        }
    }
    for (const FieldSpec& field : fields) {
        if (!message.contains(field.key)) {
            return std::unexpected(QStringLiteral("missing \"%1\"").arg(field.key));
        }
        if (const QString why = fieldProblem(field.kind, message.value(field.key));
            !why.isEmpty()) {
            return std::unexpected(QStringLiteral("\"%1\" %2").arg(field.key, why));
        }
    }
    return {};
}

// ======================================================================
// Replies
// ======================================================================

/// The reply codes the page acts on.
constexpr auto kCodeRefused = "refused";
constexpr auto kCodeInvalid = "invalid";
constexpr auto kCodeStale = "stale";
constexpr auto kCodeReadOnly = "readonly";
constexpr auto kCodeMissing = "missing";
constexpr auto kCodeReason = "reason";
constexpr auto kCodeCancelled = "cancelled";
constexpr auto kCodeBusy = "busy";
constexpr auto kCodeFailed = "failed";

QJsonObject okReply(QJsonObject fields = {}) {
    fields.insert(QStringLiteral("ok"), true);
    return fields;
}

QJsonObject failReply(const char* code, const QString& error) {
    return QJsonObject{
        {QStringLiteral("ok"), false},
        {QStringLiteral("code"), QLatin1String(code)},
        {QStringLiteral("error"), error},
    };
}

QJsonObject findingJson(const QString& level,
                        const QString& rule,
                        const QString& path,
                        const QString& message) {
    return QJsonObject{
        {QStringLiteral("level"), level},
        {QStringLiteral("rule"), rule},
        {QStringLiteral("path"), path},
        {QStringLiteral("message"), message},
    };
}

QJsonArray lintFindingsJson(const QVector<flow::FlowLintFinding>& findings) {
    QJsonArray out;
    for (const flow::FlowLintFinding& finding : findings) {
        out.append(findingJson(finding.level, finding.rule, finding.path, finding.message));
    }
    return out;
}

QJsonArray schemaFindingsJson(const QVector<flow::FlowFinding>& findings) {
    QJsonArray out;
    for (const flow::FlowFinding& finding : findings) {
        out.append(findingJson(QString::fromLatin1(flow::FlowLint::kError),
                               QStringLiteral("schema"),
                               finding.path,
                               finding.message));
    }
    return out;
}

const char* codeOf(FlowStoreErrorCode code) {
    switch (code) {
    case FlowStoreErrorCode::Invalid:
        return kCodeInvalid;
    case FlowStoreErrorCode::Stale:
        return kCodeStale;
    case FlowStoreErrorCode::BuiltInReadOnly:
        return kCodeReadOnly;
    case FlowStoreErrorCode::NotFound:
        return kCodeMissing;
    case FlowStoreErrorCode::ReasonRequired:
        return kCodeReason;
    case FlowStoreErrorCode::BadId:
        return kCodeRefused;
    case FlowStoreErrorCode::Unreadable:
    case FlowStoreErrorCode::IdClash:
    case FlowStoreErrorCode::Io:
        return kCodeFailed;
    }
    return kCodeFailed;
}

/// A store refusal as the page reads it: the code, the plain message, and for a stale save what
/// is stored now, for an invalid one every finding.
QJsonObject storeFailure(const flow::FlowStoreError& error) {
    QJsonObject reply = failReply(codeOf(error.code), error.message);
    if (error.code == FlowStoreErrorCode::Stale) {
        reply.insert(QStringLiteral("current_revision"), error.current_rev);
    }
    if (!error.findings.isEmpty()) {
        reply.insert(QStringLiteral("findings"), schemaFindingsJson(error.findings));
    }
    return reply;
}

/// The document text of @p message, read strictly (FlowJson: valid UTF-8, no duplicate key).
std::expected<QJsonObject, QString> documentOf(const QJsonObject& message) {
    const QByteArray text = message.value(QStringLiteral("doc")).toString().toUtf8();
    std::expected<QJsonObject, QString> parsed = flow::FlowJson::parseObject(text);
    if (!parsed) {
        return std::unexpected(
            QStringLiteral("the workflow is not valid JSON: %1").arg(parsed.error()));
    }
    return parsed;
}

QJsonArray toolsJson() {
    QJsonArray tools;
    for (const QString& tool : flow::FlowSchema::tools()) {
        tools.append(QJsonObject{
            {QStringLiteral("name"), tool},
            {
                QStringLiteral("operations"),
                QJsonArray::fromStringList(flow::FlowSchema::operationsFor(tool)),
            },
            {QStringLiteral("shell"), flow::FlowSchema::isShellTool(tool)},
        });
    }
    return tools;
}

QJsonObject limitsJson() {
    using flow::FlowLimits;
    return QJsonObject{
        {QStringLiteral("name"), FlowLimits::kName},
        {QStringLiteral("summary"), FlowLimits::kSummary},
        {QStringLiteral("title"), FlowLimits::kTitle},
        {QStringLiteral("sub"), FlowLimits::kSub},
        {QStringLiteral("body"), FlowLimits::kBody},
        {QStringLiteral("check"), FlowLimits::kCheck},
        {QStringLiteral("checks"), FlowLimits::kChecks},
        {QStringLiteral("evidence"), FlowLimits::kEvidence},
        {QStringLiteral("edge_label"), FlowLimits::kEdgeLabel},
        {QStringLiteral("nodes"), FlowLimits::kNodes},
        {QStringLiteral("edges"), FlowLimits::kEdges},
        {QStringLiteral("coord"), FlowLimits::kCoord},
        {QStringLiteral("grid"), FlowLimits::kGrid},
        {QStringLiteral("command"), FlowLimits::kCommand},
        {QStringLiteral("timeout_max"), FlowLimits::kTimeoutSecondsMax},
        {QStringLiteral("order"), FlowLimits::kOrder},
    };
}

}  // namespace

// ======================================================================
// Construction and checks
// ======================================================================

FlowsBridge::FlowsBridge(flow::FlowLibrary& library, FlowsBridgeHooks hooks, QObject* parent)
    : WebHostBridge(parent), m_library(library), m_hooks(std::move(hooks)) {
    connect(this, &WebHostBridge::messageFromPage, this, &FlowsBridge::onMessage);
    connect(this, &WebHostBridge::refused, this, &FlowsBridge::answerRefusal);
}

FlowsBridge::~FlowsBridge() = default;

std::expected<void, QString> FlowsBridge::checkMessage(const QJsonObject& message) {
    const QString type = message.value(QStringLiteral("type")).toString();
    const QList<FieldSpec> fields = messageTable().value(type);
    if (!messageTable().contains(type)) {
        return std::unexpected(QStringLiteral("unknown message type \"%1\"").arg(type));
    }
    if (auto envelope = checkEnvelope(message); !envelope) {
        return envelope;
    }
    return checkFields(message, fields);
}

std::expected<void, QString> FlowsBridge::validate(const QJsonObject& message) const {
    std::expected<void, QString> checked = checkMessage(message);
    // Kept for the refused reply answerRefusal sends, which the base's refusal triggers.
    m_refused_req = checked ? QString() : requestIdOf(message);
    return checked;
}

void FlowsBridge::answerRefusal(const QString& reason) {
    // Every refusal passes here (both directions); only one validate() just made is answered,
    // once. A refused reply that itself cannot be sent ends here with nothing left to answer.
    const QString req = std::exchange(m_refused_req, QString());
    if (req.isEmpty()) {
        return;
    }
    QJsonObject reply = failReply(kCodeRefused, reason);
    reply.insert(QStringLiteral("v"), kProtocolVersion);
    reply.insert(QStringLiteral("type"), QStringLiteral("reply"));
    reply.insert(QStringLiteral("req"), req);
    postToPage(reply);
}

FlowsBridge::Handler FlowsBridge::handlerFor(const QString& type) {
    static const QHash<QString, Handler> kHandlers{
        {QStringLiteral("ready"), &FlowsBridge::onReady},
        {QStringLiteral("list"), &FlowsBridge::onList},
        {QStringLiteral("schema"), &FlowsBridge::onSchema},
        {QStringLiteral("parts"), &FlowsBridge::onParts},
        {QStringLiteral("part"), &FlowsBridge::onPart},
        {QStringLiteral("open"), &FlowsBridge::onOpen},
        {QStringLiteral("check"), &FlowsBridge::onCheck},
        {QStringLiteral("save"), &FlowsBridge::onSave},
        {QStringLiteral("duplicate"), &FlowsBridge::onDuplicate},
        {QStringLiteral("remove"), &FlowsBridge::onRemove},
        {QStringLiteral("history"), &FlowsBridge::onHistory},
        {QStringLiteral("restore"), &FlowsBridge::onRestore},
        {QStringLiteral("new"), &FlowsBridge::onNew},
        {QStringLiteral("import"), &FlowsBridge::onImport},
        {QStringLiteral("export"), &FlowsBridge::onExport},
        {QStringLiteral("run_start"), &FlowsBridge::onRunStart},
        {QStringLiteral("run_answer"), &FlowsBridge::onRunAnswer},
        {QStringLiteral("run_cancel"), &FlowsBridge::onRunCancel},
        {QStringLiteral("run_abandon"), &FlowsBridge::onRunAbandon},
    };
    return kHandlers.value(type, nullptr);
}

void FlowsBridge::onMessage(const QJsonObject& message) {
    const QString type = message.value(QStringLiteral("type")).toString();
    const Handler handler = handlerFor(type);
    // validate() let only a type of the table through, and every type of the table has a
    // handler: a type without one is refused as unknown, never dropped unanswered.
    QJsonObject reply = handler != nullptr
                            ? (this->*handler)(message)
                            : failReply(kCodeRefused,
                                        QStringLiteral("unknown message type \"%1\"").arg(type));
    reply.insert(QStringLiteral("v"), kProtocolVersion);
    reply.insert(QStringLiteral("type"), QStringLiteral("reply"));
    reply.insert(QStringLiteral("req"), requestIdOf(message));
    postToPage(reply);
}

void FlowsBridge::pushSelect(const QString& id) {
    m_selected = id;
    postToPage(QJsonObject{
        {QStringLiteral("v"), kProtocolVersion},
        {QStringLiteral("type"), QStringLiteral("select")},
        {QStringLiteral("id"), id},
    });
}

void FlowsBridge::pushCatalog() {
    postToPage(QJsonObject{
        {QStringLiteral("v"), kProtocolVersion},
        {QStringLiteral("type"), QStringLiteral("catalog")},
    });
}

void FlowsBridge::pushStatusTones(const QJsonObject& tones) {
    m_status_tones = tones;
    postToPage(QJsonObject{
        {QStringLiteral("v"), kProtocolVersion},
        {QStringLiteral("type"), QStringLiteral("theme")},
        {QStringLiteral("tones"), tones},
    });
}

void FlowsBridge::pushRunEvent(const QJsonObject& run) {
    m_run_view = run;
    postToPage(QJsonObject{
        {QStringLiteral("v"), kProtocolVersion},
        {QStringLiteral("type"), QStringLiteral("run_event")},
        {QStringLiteral("run"), run},
    });
}

// ======================================================================
// Reading
// ======================================================================

QJsonObject FlowsBridge::onReady(const QJsonObject& /*message*/) {
    return okReply({
        {QStringLiteral("select"), m_selected},
        {QStringLiteral("can_write"), m_library.canWrite()},
        {QStringLiteral("store_error"), m_library.storeError()},
        {QStringLiteral("tones"), m_status_tones},
        {QStringLiteral("run"), m_run_view},
    });
}

QJsonObject FlowsBridge::onList(const QJsonObject& /*message*/) {
    QJsonArray items;
    for (const flow::FlowLibraryItem& item : m_library.items()) {
        items.append(QJsonObject{
            {QStringLiteral("id"), item.id},
            {QStringLiteral("name"), item.name},
            {QStringLiteral("category"), item.group},
            {QStringLiteral("built_in"), item.built_in},
            {QStringLiteral("check"), item.checkSummary()},
            {QStringLiteral("errors"), item.lint_errors},
            {QStringLiteral("warnings"), item.lint_warnings},
        });
    }
    return okReply(
        {{QStringLiteral("items"), items}, {QStringLiteral("can_write"), m_library.canWrite()}});
}

QJsonObject FlowsBridge::onSchema(const QJsonObject& /*message*/) {
    using flow::FlowSchema;
    return okReply({
        {QStringLiteral("kinds"), QJsonArray::fromStringList(FlowSchema::kinds())},
        {QStringLiteral("side_kinds"), QJsonArray::fromStringList(FlowSchema::sideKinds())},
        {QStringLiteral("groups"), QJsonArray::fromStringList(FlowSchema::groups())},
        {QStringLiteral("icons"), QJsonArray::fromStringList(FlowSchema::icons())},
        {QStringLiteral("risks"), QJsonArray::fromStringList(FlowSchema::risks())},
        {QStringLiteral("edge_types"), QJsonArray::fromStringList(FlowSchema::edgeTypes())},
        {QStringLiteral("from_part"), QJsonArray::fromStringList(FlowSchema::fromPartKeys())},
        {QStringLiteral("tools"), toolsJson()},
        {QStringLiteral("limits"), limitsJson()},
    });
}

QJsonObject FlowsBridge::onParts(const QJsonObject& /*message*/) {
    QJsonArray parts;
    for (const flow::FlowPartItem& part : m_library.parts()) {
        parts.append(QJsonObject{
            {QStringLiteral("id"), part.id},
            {QStringLiteral("title"), part.title},
            {QStringLiteral("kind"), part.kind},
            {QStringLiteral("risk"), part.risk},
            {QStringLiteral("built_in"), part.built_in},
        });
    }
    return okReply({{QStringLiteral("parts"), parts}});
}

QJsonObject FlowsBridge::onPart(const QJsonObject& message) {
    const QString id = message.value(QStringLiteral("id")).toString();
    const auto entry = m_library.catalog().find(FlowCollection::Parts, id);
    if (!entry) {
        return failReply(kCodeMissing, QStringLiteral("there is no part \"%1\"").arg(id));
    }
    return okReply({{QStringLiteral("id"), id}, {QStringLiteral("doc"), entry->document}});
}

QJsonObject FlowsBridge::partsUsedBy(const QJsonObject& document) const {
    QJsonObject parts;
    for (const QJsonValue node : document.value(QStringLiteral("nodes")).toArray()) {
        const QString part = node.toObject().value(QStringLiteral("part")).toString();
        if (part.isEmpty() || parts.contains(part)) {
            continue;
        }
        if (const auto entry = m_library.catalog().find(FlowCollection::Parts, part)) {
            parts.insert(part, entry->document);
        }
    }
    return parts;
}

QJsonObject FlowsBridge::onOpen(const QJsonObject& message) {
    const QString id = message.value(QStringLiteral("id")).toString();
    const std::optional<flow::FlowOpened> opened = m_library.open(id);
    if (!opened) {
        return failReply(kCodeMissing, QStringLiteral("there is no workflow \"%1\"").arg(id));
    }
    const QByteArray text = flow::FlowSchema::canonicalBytes(FlowCollection::Flows,
                                                             opened->document);
    return okReply({
        {QStringLiteral("id"), id},
        {QStringLiteral("doc"), QString::fromUtf8(text)},
        {QStringLiteral("revision"), opened->rev},
        {QStringLiteral("built_in"), opened->built_in},
        {QStringLiteral("parts"), partsUsedBy(opened->document)},
        {QStringLiteral("findings"), lintFindingsJson(m_library.check(id, opened->document))},
    });
}

QJsonObject FlowsBridge::onCheck(const QJsonObject& message) {
    const QString id = message.value(QStringLiteral("id")).toString();
    const std::expected<QJsonObject, QString> document = documentOf(message);
    if (!document) {
        const QJsonArray findings{
            findingJson(QString::fromLatin1(flow::FlowLint::kError),
                        QStringLiteral("unreadable"),
                        QString(),
                        document.error()),
        };
        return okReply({{QStringLiteral("findings"), findings}});
    }
    return okReply({
        {QStringLiteral("findings"), lintFindingsJson(m_library.check(id, *document))},
        {QStringLiteral("parts"), partsUsedBy(*document)},
    });
}

QJsonObject FlowsBridge::onHistory(const QJsonObject& message) {
    const QString id = message.value(QStringLiteral("id")).toString();
    const auto versions = m_library.versions(id);
    if (!versions) {
        return failReply(kCodeFailed,
                         QStringLiteral("the history of \"%1\" cannot be read: %2")
                             .arg(nameOf(id), versions.error()));
    }
    QJsonArray out;
    for (const flow::FlowVersionItem& version : *versions) {
        out.append(QJsonObject{
            {QStringLiteral("version"), version.version},
            {QStringLiteral("when"), version.when},
            {QStringLiteral("by"), version.by},
            {QStringLiteral("reason"), version.reason},
        });
    }
    return okReply({{QStringLiteral("versions"), out}});
}

QString FlowsBridge::nameOf(const QString& id) const {
    const std::optional<flow::FlowLibraryItem> item = m_library.item(id);
    return item ? item->name : id;
}

// ======================================================================
// Changing
// ======================================================================

QJsonObject FlowsBridge::reported(const QJsonObject& reply, const QString& message, bool failed) {
    // The panel logs it and puts it in the status bar (the page draws no status).
    Q_EMIT outcome(message, failed);
    return reply;
}

bool FlowsBridge::runDialog(const std::function<void()>& dialog) {
    if (m_in_dialog) {
        return false;
    }
    m_in_dialog = true;
    dialog();
    m_in_dialog = false;
    return true;
}

QJsonObject FlowsBridge::onSave(const QJsonObject& message) {
    const QString id = message.value(QStringLiteral("id")).toString();
    const QString base_rev = message.value(QStringLiteral("base")).toString();
    const std::expected<QJsonObject, QString> document = documentOf(message);
    if (!document) {
        return reported(
            failReply(kCodeInvalid, document.error()),
            QStringLiteral("\"%1\" was not saved: %2").arg(nameOf(id), document.error()),
            true);
    }
    // The schema first, here: a document that breaks it never reaches the library or the
    // store (nothing is opened or made for it).
    const QVector<flow::FlowFinding> schema =
        flow::FlowSchema::validate(FlowCollection::Flows, id, *document);
    if (!schema.isEmpty()) {
        const QString why = QStringLiteral("the workflow breaks the schema: %1: %2")
                                .arg(schema.first().path, schema.first().message);
        QJsonObject reply = failReply(kCodeInvalid, why);
        reply.insert(QStringLiteral("findings"), schemaFindingsJson(schema));
        return reported(reply,
                        QStringLiteral("\"%1\" was not saved: %2").arg(nameOf(id), why),
                        true);
    }
    return saveDocument(id, *document, base_rev);
}

QJsonObject FlowsBridge::saveDocument(const QString& id,
                                      const QJsonObject& document,
                                      const QString& base_rev) {
    const QString name = nameOf(id);
    auto saved = m_library.save(id, document, base_rev, QString());
    if (!saved && saved.error().code == FlowStoreErrorCode::ReasonRequired) {
        if (!m_hooks.save_reason) {
            return failReply(kCodeFailed, QStringLiteral("no reason can be asked for here"));
        }
        std::optional<QString> reason;
        const QStringList removed = saved.error().removed;
        if (!runDialog([&] { reason = m_hooks.save_reason(name, removed); })) {
            return failReply(kCodeBusy, QStringLiteral("another dialog is open"));
        }
        if (!reason) {
            return failReply(kCodeCancelled,
                             QStringLiteral("not saved: no reason was given for removing steps"));
        }
        saved = m_library.save(id, document, base_rev, *reason);
    }
    if (!saved) {
        return reported(storeFailure(saved.error()),
                        QStringLiteral("\"%1\" was not saved: %2").arg(name, saved.error().message),
                        true);
    }
    Q_EMIT libraryChanged(id);
    return reported(okReply({
                        {QStringLiteral("revision"), saved->rev},
                        {QStringLiteral("changed"), saved->changed},
                    }),
                    QStringLiteral("Saved \"%1\"").arg(nameOf(id)),
                    false);
}

QJsonObject FlowsBridge::onDuplicate(const QJsonObject& message) {
    const QString id = message.value(QStringLiteral("id")).toString();
    const std::expected<QString, QString> copy = m_library.duplicate(id);
    if (!copy) {
        return reported(
            failReply(kCodeFailed, copy.error()),
            QStringLiteral("\"%1\" was not duplicated: %2").arg(nameOf(id), copy.error()),
            true);
    }
    Q_EMIT libraryChanged(*copy);
    return reported(okReply({{QStringLiteral("id"), *copy}}),
                    QStringLiteral("Duplicated \"%1\" as %2").arg(nameOf(id), nameOf(*copy)),
                    false);
}

QJsonObject FlowsBridge::onRemove(const QJsonObject& message) {
    const QString id = message.value(QStringLiteral("id")).toString();
    const std::optional<flow::FlowLibraryItem> item = m_library.item(id);
    if (!item) {
        return failReply(kCodeMissing, QStringLiteral("there is no workflow \"%1\"").arg(id));
    }
    // Refused before any dialog: a built-in is never deleted, so nothing is asked.
    if (item->built_in) {
        return failReply(
            kCodeReadOnly,
            QStringLiteral("\"%1\" is built into S.A.K. and cannot be deleted").arg(item->name));
    }
    if (!m_hooks.delete_reason) {
        return failReply(kCodeFailed, QStringLiteral("no delete dialog is available here"));
    }
    std::optional<QString> reason;
    if (!runDialog([&] { reason = m_hooks.delete_reason(item->name); })) {
        return failReply(kCodeBusy, QStringLiteral("another dialog is open"));
    }
    if (!reason) {
        return failReply(kCodeCancelled, QStringLiteral("not deleted"));
    }
    const std::expected<void, QString> removed = m_library.remove(id, *reason);
    if (!removed) {
        return reported(
            failReply(kCodeFailed, removed.error()),
            QStringLiteral("\"%1\" was not deleted: %2").arg(item->name, removed.error()),
            true);
    }
    Q_EMIT libraryChanged(QString());
    return reported(okReply({{QStringLiteral("removed"), id}}),
                    QStringLiteral("Moved \"%1\" to the workflow trash").arg(item->name),
                    false);
}

QJsonObject FlowsBridge::onRestore(const QJsonObject& message) {
    const QString id = message.value(QStringLiteral("id")).toString();
    const QString version = message.value(QStringLiteral("version")).toString();
    const auto restored =
        m_library.restore(id, version, message.value(QStringLiteral("base")).toString());
    if (!restored) {
        return reported(
            storeFailure(restored.error()),
            QStringLiteral("\"%1\" was not restored: %2").arg(nameOf(id), restored.error().message),
            true);
    }
    Q_EMIT libraryChanged(id);
    return reported(okReply({{QStringLiteral("revision"), restored->rev}}),
                    QStringLiteral("Restored \"%1\" from %2").arg(nameOf(id), version),
                    false);
}

QJsonObject FlowsBridge::onNew(const QJsonObject& message) {
    const QString name = message.value(QStringLiteral("name")).toString().simplified();
    const std::expected<QString, QString> created = m_library.createBlank(name);
    if (!created) {
        return reported(failReply(kCodeFailed, created.error()),
                        QStringLiteral("The workflow was not created: %1").arg(created.error()),
                        true);
    }
    Q_EMIT libraryChanged(*created);
    return reported(okReply({{QStringLiteral("id"), *created}}),
                    QStringLiteral("Created the workflow \"%1\"").arg(name),
                    false);
}

QJsonObject FlowsBridge::onImport(const QJsonObject& /*message*/) {
    if (!m_hooks.import_flow) {
        return failReply(kCodeFailed, QStringLiteral("no import dialog is available here"));
    }
    // The native import reports its own outcome and lists again when it saves.
    if (!runDialog([this] { m_hooks.import_flow(); })) {
        return failReply(kCodeBusy, QStringLiteral("another dialog is open"));
    }
    return okReply();
}

QJsonObject FlowsBridge::onExport(const QJsonObject& message) {
    const QString id = message.value(QStringLiteral("id")).toString();
    if (!m_library.item(id)) {
        return failReply(kCodeMissing, QStringLiteral("there is no workflow \"%1\"").arg(id));
    }
    if (!m_hooks.export_flow) {
        return failReply(kCodeFailed, QStringLiteral("no export dialog is available here"));
    }
    if (!runDialog([this, &id] { m_hooks.export_flow(id); })) {
        return failReply(kCodeBusy, QStringLiteral("another dialog is open"));
    }
    return okReply();
}

// ======================================================================
// A workflow run
// ======================================================================

QJsonObject FlowsBridge::onRunStart(const QJsonObject& message) {
    const QString id = message.value(QStringLiteral("id")).toString();
    if (!m_hooks.run_start) {
        return failReply(kCodeFailed, QStringLiteral("no workflow run can start here"));
    }
    const flow::FlowRunMode mode = message.value(QStringLiteral("mode")).toString() ==
                                           QLatin1String("unattended")
                                       ? flow::FlowRunMode::Unattended
                                       : flow::FlowRunMode::Assisted;
    const QJsonObject inputs = message.value(QStringLiteral("inputs")).toObject();
    std::expected<void, QString> started;
    // Unattended asks its questions in native dialogs: one at a time, never nested.
    if (!runDialog([&] { started = m_hooks.run_start(id, mode, inputs); })) {
        return failReply(kCodeBusy, QStringLiteral("another dialog is open"));
    }
    if (!started) {
        return reported(failReply(kCodeFailed, started.error()),
                        QStringLiteral("\"%1\" did not start: %2").arg(nameOf(id), started.error()),
                        true);
    }
    return okReply();
}

QJsonObject FlowsBridge::onRunAnswer(const QJsonObject& message) {
    if (!m_hooks.run_answer) {
        return failReply(kCodeFailed, QStringLiteral("no workflow run is open here"));
    }
    const std::expected<void, QString> answered =
        m_hooks.run_answer(message.value(QStringLiteral("card")).toString(),
                           message.value(QStringLiteral("choice")).toString(),
                           message.value(QStringLiteral("text")).toString());
    if (!answered) {
        return failReply(kCodeFailed, answered.error());
    }
    return okReply();
}

QJsonObject FlowsBridge::onRunCancel(const QJsonObject& /*message*/) {
    if (!m_hooks.run_cancel) {
        return failReply(kCodeFailed, QStringLiteral("no workflow run is open here"));
    }
    const std::expected<void, QString> cancelled = m_hooks.run_cancel();
    if (!cancelled) {
        return failReply(kCodeFailed, cancelled.error());
    }
    return okReply();
}

QJsonObject FlowsBridge::onRunAbandon(const QJsonObject& message) {
    if (!m_hooks.run_abandon) {
        return failReply(kCodeFailed, QStringLiteral("no workflow run is open here"));
    }
    const std::expected<void, QString> abandoned =
        m_hooks.run_abandon(message.value(QStringLiteral("reason")).toString().simplified());
    if (!abandoned) {
        return failReply(kCodeFailed, abandoned.error());
    }
    return okReply();
}

}  // namespace sak
