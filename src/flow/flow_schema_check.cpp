// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

// FlowSchema::validate: every rule a single document must keep. The tables live in
// flow_schema.cpp; this file only checks.

#include "sak/ai/ai_execution_broker.h"
#include "sak/flow/flow_schema.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>

#include <cmath>
#include <optional>
#include <utility>

namespace sak::flow {

// A shell step's timeout is checked against the command family's own range: one that drifts
// from it lets a workflow save a timeout its step is refused for when it runs.
static_assert(FlowLimits::kTimeoutSecondsMin == ai::kAiCommandMinTimeoutSeconds);
static_assert(FlowLimits::kTimeoutSecondsMax == ai::kAiCommandMaxTimeoutSeconds);

namespace {

constexpr int kAsciiControlLimit = 32;
constexpr int kAsciiDelete = 127;
constexpr int kMaxArgsDepth = 4;
constexpr int kInputIdMax = 40;
constexpr int kCodePointHexWidth = 4;
constexpr int kHexBase = 16;
/// "result:" before a step id in a decide.
constexpr int kDecidePrefixLength = 7;

QString typeName(const QJsonValue& value) {
    switch (value.type()) {
    case QJsonValue::Bool:
        return QStringLiteral("true/false");
    case QJsonValue::Double:
        return QStringLiteral("a number");
    case QJsonValue::String:
        return QStringLiteral("text");
    case QJsonValue::Array:
        return QStringLiteral("a list");
    case QJsonValue::Object:
        return QStringLiteral("an object");
    default:
        return QStringLiteral("null");
    }
}

QString joined(const QString& path, const QString& key) {
    return path.isEmpty() ? key : path + u'/' + key;
}

QString indexed(const QString& path, const QString& key, qsizetype index) {
    return QStringLiteral("%1[%2]").arg(joined(path, key)).arg(index);
}

QChar firstControlCharacter(const QString& text) {
    for (const QChar ch : text) {
        const bool control = ch.unicode() < kAsciiControlLimit && ch != u'\n' && ch != u'\r' &&
                             ch != u'\t';
        if (control || ch.unicode() == kAsciiDelete) {
            return ch;
        }
    }
    return {};
}

const QRegularExpression& inputIdPattern() {
    static const QRegularExpression kPattern(
        QStringLiteral("^[a-z][a-z0-9_]{0,%1}$").arg(kInputIdMax - 1));
    return kPattern;
}

const QRegularExpression& requireIdPattern() {
    static const QRegularExpression kPattern(QStringLiteral("^[a-z0-9][a-z0-9_.-]{0,63}$"));
    return kPattern;
}

const QRegularExpression& guidancePattern() {
    static const QRegularExpression kPattern(
        QStringLiteral("^(instruction|skill):[a-z0-9][a-z0-9_-]{0,63}$"));
    return kPattern;
}

const QRegularExpression& actionIdPattern() {
    static const QRegularExpression kPattern(QStringLiteral("^[a-z0-9_]+(\\.[a-z0-9_]+)+$"));
    return kPattern;
}

const QRegularExpression& urlPattern() {
    static const QRegularExpression kPattern(QStringLiteral("^https?://\\S+$"));
    return kPattern;
}

/// Input ids the runner fills itself, so an input may not take them.
bool reservedInputId(const QString& id) {
    return id == QLatin1String("user_message") || id == QLatin1String("workflow_id") ||
           id == QLatin1String("flow_id") || id == QLatin1String("run_id") ||
           id.startsWith(QLatin1String("result_"));
}

struct TextRule {
    int max{0};
    int min{0};
    bool required{false};
    bool line{false};
    bool trim{false};
    bool clean{false};
};

struct ListRule {
    int max{0};
    bool required{false};
    int min{0};
};

struct IntRule {
    qint64 low{0};
    qint64 high{0};
    bool required{false};
    int step{1};
};

// ======================================================================
// Checker: the typed field checks every document uses
// ======================================================================

class Checker {
public:
    explicit Checker(QString file) : m_file(std::move(file)) {}

    void add(const QString& path, const QString& message) {
        m_out.append({
            .file = m_file,
            .path = path.isEmpty() ? QStringLiteral("(document)") : path,
            .message = message,
        });
    }

    [[nodiscard]] QVector<FlowFinding> take() { return std::move(m_out); }

    bool present(const QJsonObject& object, const QString& key, const QString& path, bool req) {
        if (object.contains(key)) {
            return true;
        }
        if (req) {
            add(path, QStringLiteral("missing \"%1\"").arg(key));
        }
        return false;
    }

    void keys(const QJsonObject& object, const QString& object_kind, const QString& path) {
        const QStringList allowed = FlowSchema::keysOf(object_kind);
        for (const QString& key : object.keys()) {
            if (!allowed.contains(key)) {
                add(path, QStringLiteral("unknown key \"%1\"").arg(key));
            }
        }
    }

    std::optional<QString> text(const QJsonObject& object,
                                const QString& key,
                                const QString& path,
                                const TextRule& rule) {
        if (!present(object, key, path, rule.required)) {
            return std::nullopt;
        }
        const QJsonValue value = object.value(key);
        const QString where = joined(path, key);
        if (!value.isString()) {
            add(where, QStringLiteral("must be text, not %1").arg(typeName(value)));
            return std::nullopt;
        }
        checkText(value.toString(), where, rule);
        return value.toString();
    }

    void checkText(const QString& text, const QString& where, const TextRule& rule) {
        checkTextShape(text, where, rule);
        checkTextCharacters(text, where, rule);
    }

    void checkTextShape(const QString& text, const QString& where, const TextRule& rule) {
        if (text.size() < rule.min) {
            add(where, QStringLiteral("is empty"));
        }
        if (text.size() > rule.max) {
            add(where,
                QStringLiteral("is %1 characters; the limit is %2").arg(text.size()).arg(rule.max));
        }
        if (rule.line && (text.contains(u'\n') || text.contains(u'\r'))) {
            add(where, QStringLiteral("must be a single line"));
        }
    }

    void checkTextCharacters(const QString& text, const QString& where, const TextRule& rule) {
        if (rule.trim && text != text.trimmed()) {
            add(where, QStringLiteral("starts or ends with a space"));
        }
        if (rule.clean && (text.contains(u'\r') || text.contains(u'\t'))) {
            add(where, QStringLiteral("contains a tab or a carriage return"));
        }
        const QChar control = firstControlCharacter(text);
        if (!control.isNull()) {
            add(where,
                QStringLiteral("contains a control character (U+%1); a backslash sequence was "
                               "probably read as an escape")
                    .arg(static_cast<int>(control.unicode()),
                         kCodePointHexWidth,
                         kHexBase,
                         QLatin1Char('0')));
        }
    }

    std::optional<QString> enumValue(const QJsonObject& object,
                                     const QString& key,
                                     const QString& path,
                                     const QStringList& allowed,
                                     bool required) {
        if (!present(object, key, path, required)) {
            return std::nullopt;
        }
        const QJsonValue value = object.value(key);
        if (!value.isString() || !allowed.contains(value.toString())) {
            const QString shown = value.isString() ? value.toString() : typeName(value);
            add(joined(path, key),
                QStringLiteral("\"%1\" is not one of: %2")
                    .arg(shown, allowed.join(QStringLiteral(", "))));
            return std::nullopt;
        }
        return value.toString();
    }

    std::optional<qint64> integer(const QJsonObject& object,
                                  const QString& key,
                                  const QString& path,
                                  const IntRule& rule) {
        if (!present(object, key, path, rule.required)) {
            return std::nullopt;
        }
        const QJsonValue value = object.value(key);
        const QString where = joined(path, key);
        const double number = value.toDouble();
        if (!value.isDouble() || number != std::floor(number)) {
            add(where, QStringLiteral("must be a whole number, not %1").arg(typeName(value)));
            return std::nullopt;
        }
        const auto whole = static_cast<qint64>(number);
        if (whole < rule.low || whole > rule.high) {
            add(where,
                QStringLiteral("%1 is outside %2 to %3").arg(whole).arg(rule.low).arg(rule.high));
        } else if (rule.step > 1 && whole % rule.step != 0) {
            add(where, QStringLiteral("%1 is not a multiple of %2").arg(whole).arg(rule.step));
        }
        return whole;
    }

    void boolean(const QJsonObject& object, const QString& key, const QString& path, bool req) {
        if (present(object, key, path, req) && !object.value(key).isBool()) {
            add(joined(path, key),
                QStringLiteral("must be true or false, not %1").arg(typeName(object.value(key))));
        }
    }

    void stamp(const QJsonObject& object, const QString& key, const QString& path) {
        if (object.contains(key) && !FlowSchema::realStamp(object.value(key).toString())) {
            add(joined(path, key), QStringLiteral("must be a timestamp like 2026-11-09T14:02:00Z"));
        }
    }

    std::optional<QString> ref(const QJsonObject& object,
                               const QString& key,
                               const QString& path,
                               std::optional<FlowCollection> collection,
                               bool required) {
        if (!present(object, key, path, required)) {
            return std::nullopt;
        }
        const QJsonValue value = object.value(key);
        const QString why =
            value.isString() ? FlowIds::problem(value.toString(), collection)
                             : QStringLiteral("must be an id (text), not %1").arg(typeName(value));
        if (!why.isEmpty()) {
            add(joined(path, key), why);
            return std::nullopt;
        }
        return value.toString();
    }

    std::optional<QJsonArray> items(const QJsonObject& object,
                                    const QString& key,
                                    const QString& path,
                                    const ListRule& rule) {
        if (!present(object, key, path, rule.required)) {
            return std::nullopt;
        }
        const QJsonValue value = object.value(key);
        const QString where = joined(path, key);
        if (!value.isArray()) {
            add(where, QStringLiteral("must be a list, not %1").arg(typeName(value)));
            return std::nullopt;
        }
        QJsonArray list = value.toArray();
        if (list.size() > rule.max) {
            add(where,
                QStringLiteral("has %1 items; the limit is %2").arg(list.size()).arg(rule.max));
        }
        if (list.size() < rule.min) {
            add(where, QStringLiteral("is empty"));
        }
        return list;
    }

    void texts(
        const QJsonObject& object, const QString& key, const QString& path, int max, int item_max) {
        const std::optional<QJsonArray> list = items(object, key, path, {.max = max});
        for (qsizetype index = 0; list && index < list->size(); ++index) {
            const QJsonValue item = list->at(index);
            const QString where = indexed(path, key, index);
            if (!item.isString()) {
                add(where, QStringLiteral("must be text, not %1").arg(typeName(item)));
            } else if (item.toString().trimmed().isEmpty()) {
                add(where, QStringLiteral("is empty"));
            } else {
                checkText(item.toString(), where, {.max = item_max, .line = true});
            }
        }
    }

private:
    QString m_file;
    QVector<FlowFinding> m_out;
};

// ======================================================================
// Shared node and part content
// ======================================================================

void checkLinks(Checker& check, const QJsonObject& object, const QString& path) {
    const std::optional<QJsonArray> links =
        check.items(object, QStringLiteral("links"), path, {.max = FlowLimits::kLinks});
    for (qsizetype index = 0; links && index < links->size(); ++index) {
        const QString where = indexed(path, QStringLiteral("links"), index);
        if (!links->at(index).isObject()) {
            check.add(where, QStringLiteral("must be an object with a label and a url"));
            continue;
        }
        const QJsonObject link = links->at(index).toObject();
        check.keys(link, QStringLiteral("link"), where);
        check.text(link,
                   QStringLiteral("label"),
                   where,
                   {.max = FlowLimits::kLinkLabel, .min = 1, .required = true, .line = true});
        const std::optional<QString> url =
            check.text(link,
                       QStringLiteral("url"),
                       where,
                       {.max = FlowLimits::kUrl, .required = true, .line = true});
        if (url && !urlPattern().match(*url).hasMatch()) {
            check.add(where + QStringLiteral("/url"),
                      QStringLiteral("\"%1\" is not an http(s) link").arg(*url));
        }
    }
}

void checkExtras(Checker& check, const QJsonObject& object, const QString& path) {
    checkLinks(check, object, path);
    check.texts(object, QStringLiteral("src"), path, FlowLimits::kSrc, FlowLimits::kSrcItem);
    check.text(object, QStringLiteral("origin"), path, {.max = FlowLimits::kOrigin});
    check.stamp(object, QStringLiteral("editedAt"), path);
}

/// Argument objects are free-form for some tools, but never unbounded: depth, text length and
/// total size are limited so an imported workflow cannot carry a payload in them.
void checkArgsBounds(Checker& check, const QJsonValue& value, const QString& path, int depth) {
    if (depth > kMaxArgsDepth) {
        check.add(path, QStringLiteral("is nested more than %1 levels deep").arg(kMaxArgsDepth));
        return;
    }
    if (value.isString() && value.toString().size() > FlowLimits::kArgText) {
        check.add(path,
                  QStringLiteral("is %1 characters; an argument's limit is %2")
                      .arg(value.toString().size())
                      .arg(FlowLimits::kArgText));
    }
    if (value.isArray()) {
        const QJsonArray list = value.toArray();
        for (qsizetype index = 0; index < list.size(); ++index) {
            checkArgsBounds(
                check, list.at(index), QStringLiteral("%1[%2]").arg(path).arg(index), depth + 1);
        }
    }
    if (value.isObject()) {
        const QJsonObject object = value.toObject();
        for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
            checkArgsBounds(check, it.value(), joined(path, it.key()), depth + 1);
        }
    }
}

void checkShellArgs(Checker& check, const QJsonObject& args, const QString& path) {
    static const QStringList kAllowed{
        QStringLiteral("command"),
        QStringLiteral("timeout_seconds"),
        QStringLiteral("requires_admin"),
        QStringLiteral("max_output_bytes"),
    };
    for (const QString& key : args.keys()) {
        if (!kAllowed.contains(key)) {
            check.add(path, QStringLiteral("unknown argument \"%1\"").arg(key));
        }
    }
    check.text(args,
               QStringLiteral("command"),
               path,
               {.max = FlowLimits::kCommand, .min = 1, .required = true});
    check.integer(args,
                  QStringLiteral("timeout_seconds"),
                  path,
                  {.low = FlowLimits::kTimeoutSecondsMin, .high = FlowLimits::kTimeoutSecondsMax});
    check.boolean(args, QStringLiteral("requires_admin"), path, false);
    check.integer(args,
                  QStringLiteral("max_output_bytes"),
                  path,
                  {.low = 1, .high = FlowLimits::kMaxOutputBytesMax});
}

void checkAppActionArgs(Checker& check, const QJsonObject& args, const QString& path) {
    for (const QString& key : args.keys()) {
        if (key != QLatin1String("id") && key != QLatin1String("args")) {
            check.add(path, QStringLiteral("unknown argument \"%1\"").arg(key));
        }
    }
    const std::optional<QString> id =
        check.text(args,
                   QStringLiteral("id"),
                   path,
                   {.max = FlowIds::kMaxLength, .min = 1, .required = true, .line = true});
    if (id && !actionIdPattern().match(*id).hasMatch()) {
        check.add(
            joined(path, QStringLiteral("id")),
            QStringLiteral("\"%1\" is not an S.A.K. action id (words joined by dots)").arg(*id));
    }
    if (args.contains(QStringLiteral("args")) && !args.value(QStringLiteral("args")).isObject()) {
        check.add(joined(path, QStringLiteral("args")), QStringLiteral("must be an object"));
    }
}

void checkDownloadArgs(Checker& check, const QJsonObject& args, const QString& path) {
    for (const QString& key : args.keys()) {
        if (key != QLatin1String("url") && key != QLatin1String("filename")) {
            check.add(path, QStringLiteral("unknown argument \"%1\"").arg(key));
        }
    }
    const std::optional<QString> url =
        check.text(args,
                   QStringLiteral("url"),
                   path,
                   {.max = FlowLimits::kUrl, .min = 1, .required = true, .line = true});
    if (url && !urlPattern().match(*url).hasMatch() && !url->contains(QStringLiteral("${"))) {
        check.add(joined(path, QStringLiteral("url")),
                  QStringLiteral("\"%1\" is not an http(s) link").arg(*url));
    }
    const std::optional<QString> name = check.text(
        args, QStringLiteral("filename"), path, {.max = FlowLimits::kFilename, .line = true});
    static const QRegularExpression kSeparators(QStringLiteral("[\\\\/:]|^\\.\\.?$"));
    // An empty or missing file name lets the downloader take the name from the link.
    if (name && !name->isEmpty() && kSeparators.match(*name).hasMatch()) {
        check.add(joined(path, QStringLiteral("filename")),
                  QStringLiteral("must be a file name, not a path"));
    }
}

void checkActionArgs(Checker& check,
                     const QString& tool,
                     const QJsonObject& action,
                     const QString& path) {
    const QString where = joined(path, QStringLiteral("args"));
    const bool needs_args = FlowSchema::isShellTool(tool) ||
                            tool == QLatin1String("sak_app_action") ||
                            tool == QLatin1String("download_file");
    if (!check.present(action, QStringLiteral("args"), path, needs_args)) {
        return;
    }
    const QJsonValue value = action.value(QStringLiteral("args"));
    if (!value.isObject()) {
        check.add(where, QStringLiteral("must be an object, not %1").arg(typeName(value)));
        return;
    }
    const QJsonObject args = value.toObject();
    if (QJsonDocument(args).toJson(QJsonDocument::Compact).size() > FlowLimits::kArgsBytes) {
        check.add(where, QStringLiteral("is larger than %1 bytes").arg(FlowLimits::kArgsBytes));
    }
    if (FlowSchema::isShellTool(tool)) {
        checkShellArgs(check, args, where);
        return;
    }
    checkArgsBounds(check, value, where, 1);
    if (tool == QLatin1String("sak_app_action")) {
        checkAppActionArgs(check, args, where);
    } else if (tool == QLatin1String("download_file")) {
        checkDownloadArgs(check, args, where);
    }
}

void checkAction(Checker& check, const QJsonObject& object, const QString& path) {
    const QString where = joined(path, QStringLiteral("action"));
    const QJsonValue value = object.value(QStringLiteral("action"));
    if (!value.isObject()) {
        check.add(where, QStringLiteral("must be an object, not %1").arg(typeName(value)));
        return;
    }
    const QJsonObject action = value.toObject();
    check.keys(action, QStringLiteral("action"), where);
    const std::optional<QString> tool =
        check.enumValue(action, QStringLiteral("tool"), where, FlowSchema::tools(), true);
    if (!tool) {
        return;
    }
    check.enumValue(
        action, QStringLiteral("operation"), where, FlowSchema::operationsFor(*tool), true);
    checkActionArgs(check, *tool, action, where);
}

void checkEvidenceAndAlways(Checker& check,
                            const QJsonObject& object,
                            const QString& path,
                            const QString& kind);
void checkPin(Checker& check, const QJsonObject& object, const QString& path, bool has_action);

/// The fields only some kinds may carry: an action and its risk, evidence, always, decide.
void checkStepFields(Checker& check,
                     const QJsonObject& object,
                     const QString& path,
                     const QString& kind) {
    const bool is_step = kind == QLatin1String("step");
    const bool has_action = object.contains(QStringLiteral("action"));
    if (has_action && !is_step) {
        check.add(joined(path, QStringLiteral("action")),
                  QStringLiteral("only a step can run an action"));
    } else if (has_action) {
        checkAction(check, object, path);
    }
    if (has_action) {
        check.enumValue(object, QStringLiteral("risk"), path, FlowSchema::risks(), true);
    } else if (object.contains(QStringLiteral("risk"))) {
        check.add(joined(path, QStringLiteral("risk")),
                  QStringLiteral("only a step that runs an action has a risk"));
    }
    checkPin(check, object, path, has_action);
    checkEvidenceAndAlways(check, object, path, kind);
}

/// A pin names the disk a destructive step may touch: the runner checks the live disk against
/// it before the step runs, every time.
void checkPin(Checker& check, const QJsonObject& object, const QString& path, bool has_action) {
    if (!object.contains(QStringLiteral("pin"))) {
        return;
    }
    const QString where = joined(path, QStringLiteral("pin"));
    if (!has_action) {
        check.add(where, QStringLiteral("only a step that runs an action pins a disk"));
        return;
    }
    if (!object.value(QStringLiteral("pin")).isObject()) {
        check.add(where,
                  QStringLiteral("must be an object with disk_number, model and size_bytes"));
        return;
    }
    const QJsonObject pin = object.value(QStringLiteral("pin")).toObject();
    check.keys(pin, QStringLiteral("pin"), where);
    for (const QString& key :
         {QStringLiteral("disk_number"), QStringLiteral("model"), QStringLiteral("size_bytes")}) {
        check.text(pin,
                   key,
                   where,
                   {.max = FlowLimits::kPinField, .min = 1, .required = true, .line = true});
    }
}

void checkEvidenceAndAlways(Checker& check,
                            const QJsonObject& object,
                            const QString& path,
                            const QString& kind) {
    const bool is_step = kind == QLatin1String("step");
    const bool takes_evidence = is_step || kind == QLatin1String("check") ||
                                kind == QLatin1String("output");
    if (object.contains(QStringLiteral("evidence")) && !takes_evidence) {
        check.add(joined(path, QStringLiteral("evidence")),
                  QStringLiteral("only a step, a check or an output asks for evidence"));
    }
    check.text(object, QStringLiteral("evidence"), path, {.max = FlowLimits::kEvidence});
    check.boolean(object, QStringLiteral("always"), path, false);
    if (object.contains(QStringLiteral("always")) && !is_step) {
        check.add(joined(path, QStringLiteral("always")),
                  QStringLiteral("only a step can be marked to always run"));
    }
}

void checkDecide(Checker& check,
                 const QJsonObject& object,
                 const QString& path,
                 const QString& kind,
                 bool in_part) {
    const QString where = joined(path, QStringLiteral("decide"));
    if (kind != QLatin1String("decision")) {
        if (object.contains(QStringLiteral("decide"))) {
            check.add(where, QStringLiteral("only a decision decides"));
        }
        return;
    }
    const std::optional<QString> decide =
        check.text(object,
                   QStringLiteral("decide"),
                   path,
                   {
                       .max = FlowIds::kMaxLength + kDecidePrefixLength,
                       .min = 1,
                       .required = true,
                       .line = true,
                   });
    if (decide && !FlowSchema::validDecide(*decide)) {
        check.add(where,
                  QStringLiteral("\"%1\" must be technician, ai or result:<step id>").arg(*decide));
    } else if (decide && in_part && !FlowSchema::decideResultNode(*decide).isEmpty()) {
        check.add(where,
                  QStringLiteral("a part cannot name a step of a workflow; use technician or ai"));
    }
}

void checkContent(Checker& check, const QJsonObject& object, const QString& path, bool in_part) {
    const QString kind =
        check.enumValue(object, QStringLiteral("kind"), path, FlowSchema::kinds(), true)
            .value_or(QString());
    check.text(object,
               QStringLiteral("title"),
               path,
               {.max = FlowLimits::kTitle, .min = 1, .required = true, .line = true, .trim = true});
    check.text(object, QStringLiteral("sub"), path, {.max = FlowLimits::kSub, .line = true});
    check.text(object, QStringLiteral("body"), path, {.max = FlowLimits::kBody, .clean = true});
    check.texts(object, QStringLiteral("checks"), path, FlowLimits::kChecks, FlowLimits::kCheck);
    if (kind == QLatin1String("goto")) {
        check.ref(object, QStringLiteral("goto"), path, FlowCollection::Flows, true);
    } else if (object.contains(QStringLiteral("goto"))) {
        check.add(joined(path, QStringLiteral("goto")),
                  QStringLiteral("only a go-to step names a workflow to open"));
    }
    checkStepFields(check, object, path, kind);
    checkDecide(check, object, path, kind, in_part);
}

void checkNode(Checker& check, const QJsonObject& node, const QString& path) {
    check.keys(node, QStringLiteral("node"), path);
    if (node.contains(QStringLiteral("part"))) {
        const std::optional<QString> part =
            check.ref(node, QStringLiteral("part"), path, FlowCollection::Parts, false);
        for (const QString& key : FlowSchema::fromPartKeys()) {
            if (node.contains(key)) {
                check.add(joined(path, key),
                          QStringLiteral("comes from the part \"%1\"; remove it here, or detach "
                                         "the part")
                              .arg(part.value_or(QString())));
            }
        }
    } else {
        checkContent(check, node, path, false);
    }
    checkExtras(check, node, path);
    const IntRule coordinate{
        .low = -FlowLimits::kCoord,
        .high = FlowLimits::kCoord,
        .required = true,
        .step = FlowLimits::kGrid,
    };
    check.integer(node, QStringLiteral("x"), path, coordinate);
    check.integer(node, QStringLiteral("y"), path, coordinate);
}

// ======================================================================
// Workflow-level fields
// ======================================================================

void checkInput(Checker& check,
                const QJsonObject& input,
                const QString& path,
                QSet<QString>* seen) {
    check.keys(input, QStringLiteral("input"), path);
    const std::optional<QString> id =
        check.text(input,
                   QStringLiteral("id"),
                   path,
                   {.max = kInputIdMax, .min = 1, .required = true, .line = true});
    if (id && !inputIdPattern().match(*id).hasMatch()) {
        check.add(joined(path, QStringLiteral("id")),
                  QStringLiteral("\"%1\" must be lower-case letters, digits and underscores, "
                                 "starting with a letter")
                      .arg(*id));
    } else if (id && reservedInputId(*id)) {
        check.add(joined(path, QStringLiteral("id")),
                  QStringLiteral("\"%1\" is a name the workflow runner fills itself").arg(*id));
    } else if (id && seen->contains(*id)) {
        check.add(joined(path, QStringLiteral("id")),
                  QStringLiteral("\"%1\" is used by two inputs").arg(*id));
    }
    if (id) {
        seen->insert(*id);
    }
    check.text(input,
               QStringLiteral("label"),
               path,
               {.max = FlowLimits::kInputLabel, .min = 1, .required = true, .line = true});
    const std::optional<QString> type =
        check.enumValue(input, QStringLiteral("type"), path, FlowSchema::inputTypes(), true);
    check.boolean(input, QStringLiteral("required"), path, false);
    const bool is_choice = type == QStringLiteral("choice");
    if (is_choice) {
        check.items(input,
                    QStringLiteral("choices"),
                    path,
                    {.max = FlowLimits::kChoices, .required = true, .min = 1});
        check.texts(
            input, QStringLiteral("choices"), path, FlowLimits::kChoices, FlowLimits::kChoice);
    } else if (input.contains(QStringLiteral("choices"))) {
        check.add(joined(path, QStringLiteral("choices")),
                  QStringLiteral("only a choice input lists choices"));
    }
}

void checkInputs(Checker& check, const QJsonObject& flow) {
    const std::optional<QJsonArray> inputs =
        check.items(flow, QStringLiteral("inputs"), {}, {.max = FlowLimits::kInputs});
    QSet<QString> seen;
    for (qsizetype index = 0; inputs && index < inputs->size(); ++index) {
        const QString path = indexed({}, QStringLiteral("inputs"), index);
        if (!inputs->at(index).isObject()) {
            check.add(path,
                      QStringLiteral("must be an object, not %1").arg(typeName(inputs->at(index))));
            continue;
        }
        checkInput(check, inputs->at(index).toObject(), path, &seen);
    }
}

void checkRequires(Checker& check, const QJsonObject& flow) {
    const std::optional<QJsonArray> list =
        check.items(flow, QStringLiteral("requires"), {}, {.max = FlowLimits::kRequires});
    for (qsizetype index = 0; list && index < list->size(); ++index) {
        const QString path = indexed({}, QStringLiteral("requires"), index);
        if (!list->at(index).isObject()) {
            check.add(path,
                      QStringLiteral("must be an object, not %1").arg(typeName(list->at(index))));
            continue;
        }
        const QJsonObject item = list->at(index).toObject();
        check.keys(item, QStringLiteral("require"), path);
        const std::optional<QString> id =
            check.text(item,
                       QStringLiteral("id"),
                       path,
                       {.max = FlowIds::kMaxLength, .min = 1, .required = true, .line = true});
        if (id && !requireIdPattern().match(*id).hasMatch()) {
            check.add(joined(path, QStringLiteral("id")),
                      QStringLiteral("\"%1\" is not a tool name").arg(*id));
        }
        check.enumValue(item, QStringLiteral("kind"), path, FlowSchema::requireKinds(), true);
        check.boolean(item, QStringLiteral("required"), path, false);
        check.enumValue(item, QStringLiteral("install"), path, FlowSchema::requireInstalls(), true);
    }
}

void checkGuidance(Checker& check, const QJsonObject& flow) {
    check.texts(flow, QStringLiteral("guidance"), {}, FlowLimits::kGuidance, FlowIds::kMaxLength);
    const QJsonArray list = flow.value(QStringLiteral("guidance")).toArray();
    for (qsizetype index = 0; index < list.size(); ++index) {
        const QString reference = list.at(index).toString();
        if (list.at(index).isString() && !guidancePattern().match(reference).hasMatch()) {
            check.add(
                indexed({}, QStringLiteral("guidance"), index),
                QStringLiteral("\"%1\" must be instruction:<name> or skill:<name>").arg(reference));
        }
    }
}

void checkHeader(Checker& check, const QJsonObject& flow) {
    check.keys(flow, QStringLiteral("flow"), {});
    const std::optional<qint64> version =
        check.integer(flow,
                      QStringLiteral("schema"),
                      {},
                      {.low = 0, .high = FlowLimits::kOrder, .required = true});
    if (version && *version != FlowSchema::kVersion) {
        check.add(QStringLiteral("schema"),
                  QStringLiteral("schema %1 is not supported; this S.A.K. reads schema %2")
                      .arg(*version)
                      .arg(FlowSchema::kVersion));
    }
    check.text(flow,
               QStringLiteral("name"),
               {},
               {.max = FlowLimits::kName, .min = 1, .required = true, .line = true, .trim = true});
    check.enumValue(flow, QStringLiteral("group"), {}, FlowSchema::groups(), true);
    check.enumValue(flow, QStringLiteral("icon"), {}, FlowSchema::icons(), true);
    check.text(flow,
               QStringLiteral("summary"),
               {},
               {.max = FlowLimits::kSummary, .required = true, .line = true});
    check.integer(flow,
                  QStringLiteral("order"),
                  {},
                  {.low = 0, .high = FlowLimits::kOrder, .required = true});
    check.text(flow, QStringLiteral("origin"), {}, {.max = FlowLimits::kOrigin});
    check.ref(flow, QStringLiteral("copiedFrom"), {}, std::nullopt, false);
    check.stamp(flow, QStringLiteral("editedAt"), {});
    check.stamp(flow, QStringLiteral("updatedAt"), {});
}

QString nodeIdProblem(const QJsonObject& node) {
    if (!node.contains(QStringLiteral("id"))) {
        return QStringLiteral("missing \"id\"");
    }
    const QJsonValue id = node.value(QStringLiteral("id"));
    if (!id.isString()) {
        return QStringLiteral("an id must be text");
    }
    return FlowIds::problem(id.toString());
}

QSet<QString> checkNodes(Checker& check, const QJsonObject& flow) {
    QSet<QString> node_ids;
    const std::optional<QJsonArray> nodes = check.items(
        flow, QStringLiteral("nodes"), {}, {.max = FlowLimits::kNodes, .required = true, .min = 1});
    for (qsizetype index = 0; nodes && index < nodes->size(); ++index) {
        QString path = indexed({}, QStringLiteral("nodes"), index);
        if (!nodes->at(index).isObject()) {
            check.add(path,
                      QStringLiteral("must be an object, not %1").arg(typeName(nodes->at(index))));
            continue;
        }
        const QJsonObject node = nodes->at(index).toObject();
        const QJsonValue id = node.value(QStringLiteral("id"));
        const QString why = nodeIdProblem(node);
        if (!why.isEmpty()) {
            check.add(path, why);
        } else {
            path = QStringLiteral("nodes/") + id.toString();
            if (node_ids.contains(id.toString())) {
                check.add(path,
                          QStringLiteral("the id \"%1\" is used by two steps").arg(id.toString()));
            }
            node_ids.insert(id.toString());
        }
        checkNode(check, node, path);
    }
    return node_ids;
}

void checkEdgeEnds(Checker& check,
                   const QJsonObject& edge,
                   const QString& path,
                   const QSet<QString>& node_ids,
                   QSet<QString>* pairs) {
    const QString from = edge.value(QStringLiteral("from")).toString();
    const QString to = edge.value(QStringLiteral("to")).toString();
    bool ends_ok = true;
    for (const QString& key : {QStringLiteral("from"), QStringLiteral("to")}) {
        if (!check.present(edge, key, path, true)) {
            ends_ok = false;
        } else if (!node_ids.contains(edge.value(key).toString())) {
            check.add(path,
                      QStringLiteral("\"%1\" points at \"%2\", which is not a step in this "
                                     "workflow")
                          .arg(key, edge.value(key).toString()));
            ends_ok = false;
        }
    }
    if (!ends_ok) {
        return;
    }
    const QString pair = from + u'>' + to;
    if (from == to) {
        check.add(path, QStringLiteral("connects a step to itself"));
    }
    if (pairs->contains(pair)) {
        check.add(path, QStringLiteral("the same connection is listed twice"));
    }
    pairs->insert(pair);
    if (edge.contains(QStringLiteral("id")) &&
        edge.value(QStringLiteral("id")).toString() != pair) {
        check.add(path + QStringLiteral("/id"),
                  QStringLiteral("must be \"%1\" (or be left out)").arg(pair));
    }
}

void checkEdges(Checker& check, const QJsonObject& flow, const QSet<QString>& node_ids) {
    const std::optional<QJsonArray> edges = check.items(
        flow, QStringLiteral("edges"), {}, {.max = FlowLimits::kEdges, .required = true});
    QSet<QString> pairs;
    for (qsizetype index = 0; edges && index < edges->size(); ++index) {
        if (!edges->at(index).isObject()) {
            check.add(indexed({}, QStringLiteral("edges"), index),
                      QStringLiteral("must be an object, not %1").arg(typeName(edges->at(index))));
            continue;
        }
        const QJsonObject edge = edges->at(index).toObject();
        const QJsonValue from = edge.value(QStringLiteral("from"));
        const QJsonValue to = edge.value(QStringLiteral("to"));
        const QString path = from.isString() && to.isString()
                                 ? QStringLiteral("edges/%1>%2").arg(from.toString(), to.toString())
                                 : indexed({}, QStringLiteral("edges"), index);
        check.keys(edge, QStringLiteral("edge"), path);
        checkEdgeEnds(check, edge, path, node_ids, &pairs);
        check.enumValue(edge, QStringLiteral("type"), path, FlowSchema::edgeTypes(), true);
        check.text(
            edge, QStringLiteral("label"), path, {.max = FlowLimits::kEdgeLabel, .line = true});
    }
}

void checkFlow(Checker& check, const QJsonObject& flow) {
    checkHeader(check, flow);
    checkInputs(check, flow);
    checkRequires(check, flow);
    checkGuidance(check, flow);
    const QSet<QString> node_ids = checkNodes(check, flow);
    checkEdges(check, flow, node_ids);
}

void checkPart(Checker& check, const QJsonObject& part) {
    check.keys(part, QStringLiteral("part"), {});
    checkContent(check, part, {}, true);
    checkExtras(check, part, {});
    check.stamp(part, QStringLiteral("updatedAt"), {});
}

}  // namespace

QVector<FlowFinding> FlowSchema::validate(FlowCollection collection,
                                          const QString& id,
                                          const QJsonValue& document,
                                          const QString& file) {
    Checker check(file.isEmpty() ? fileOf(collection, id) : file);
    const QString why = FlowIds::problem(id, collection);
    if (!why.isEmpty()) {
        check.add(QStringLiteral("(file name)"), why);
    }
    if (!document.isObject()) {
        check.add({}, QStringLiteral("must be an object, not %1").arg(typeName(document)));
        return check.take();
    }
    if (collection == FlowCollection::Flows) {
        checkFlow(check, document.toObject());
    } else {
        checkPart(check, document.toObject());
    }
    return check.take();
}

}  // namespace sak::flow
