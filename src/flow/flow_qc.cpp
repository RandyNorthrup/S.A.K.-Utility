// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/flow/flow_qc.h"

#include "sak/ai/ai_secret_redaction.h"
#include "sak/flow/flow_ids.h"
#include "sak/flow/flow_json.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QFile>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <limits>

namespace sak::flow {

namespace {

constexpr int kHashLength = 24;
constexpr int kAnswerLength = 400;
constexpr int kMinClaimWordLength = 4;
constexpr qint64 kMaxFiltersBytes = qint64{1024} * 1024;
QString kBuiltInFilters() {
    return QStringLiteral(":/flows/qc/filters.json");
}
QString kBranchNotTaken() {
    return QStringLiteral("not on the path this run took");
}

using Finder = QStringList (*)(const QJsonObject& filter,
                               const FlowQcDraft& draft,
                               const FlowQcContext& context);

QString hashOf(const QByteArray& bytes) {
    return QString::fromLatin1(
        QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex().left(kHashLength));
}

QStringList strings(const QJsonValue& value) {
    QStringList out;
    for (const QJsonValue item : value.toArray()) {
        out.append(item.toString());
    }
    return out;
}

QRegularExpression phrasePattern(const QString& phrase) {
    // Whole words: "100%" or "virus-free" must not match inside a longer token.
    return QRegularExpression(
        QStringLiteral("(?<![\\w%-])%1(?![\\w%-])").arg(QRegularExpression::escape(phrase)),
        QRegularExpression::CaseInsensitiveOption);
}

// ======================================================================
// The filter types
// ======================================================================

QStringList findPattern(const QJsonObject& filter,
                        const FlowQcDraft& draft,
                        const FlowQcContext& /*context*/) {
    for (const QString& pattern : strings(filter.value(QStringLiteral("patterns")))) {
        const QRegularExpressionMatch match =
            QRegularExpression(pattern, QRegularExpression::CaseInsensitiveOption)
                .match(draft.text);
        if (match.hasMatch()) {
            const QString message = filter.value(QStringLiteral("message")).toString();
            return {QStringLiteral("%1 (\"%2\")").arg(message, match.captured(0))};
        }
    }
    return {};
}

QStringList findNeverSay(const QJsonObject& filter,
                         const FlowQcDraft& draft,
                         const FlowQcContext& /*context*/) {
    QStringList found;
    for (const QString& phrase : strings(filter.value(QStringLiteral("words")))) {
        if (phrasePattern(phrase).match(draft.text).hasMatch()) {
            found.append(phrase);
        }
    }
    if (found.isEmpty()) {
        return {};
    }
    const QString message = filter.value(QStringLiteral("message")).toString();
    return {QStringLiteral("%1: %2").arg(message, found.join(QStringLiteral(", ")))};
}

QStringList findLength(const QJsonObject& filter,
                       const FlowQcDraft& draft,
                       const FlowQcContext& /*context*/) {
    const qsizetype size = draft.text.trimmed().size();
    const int min = filter.value(QStringLiteral("min")).toInt(0);
    const int max = filter.value(QStringLiteral("max")).toInt(std::numeric_limits<int>::max());
    if (size < min || size > max) {
        const QString message = filter.value(QStringLiteral("message")).toString();
        return {QStringLiteral("%1 (%2 characters)").arg(message).arg(size)};
    }
    return {};
}

QStringList findAsk(const QJsonObject& filter,
                    const FlowQcDraft& /*draft*/,
                    const FlowQcContext& /*context*/) {
    return {filter.value(QStringLiteral("message")).toString()};
}

QStringList findSecret(const QJsonObject& filter,
                       const FlowQcDraft& draft,
                       const FlowQcContext& /*context*/) {
    static const QRegularExpression kProductKey(
        QStringLiteral("\\b[A-Z0-9]{5}(?:-[A-Z0-9]{5}){4}\\b"));
    static const QRegularExpression kEmail(QStringLiteral("[\\w.+-]+@[\\w-]+\\.[a-z]{2,}"),
                                           QRegularExpression::CaseInsensitiveOption);
    const QString message = filter.value(QStringLiteral("message")).toString();
    if (kProductKey.match(draft.text).hasMatch()) {
        return {message + QStringLiteral(" (a product key)")};
    }
    if (kEmail.match(draft.text).hasMatch()) {
        return {message + QStringLiteral(" (an email address)")};
    }
    if (ai::redactSecrets(draft.text) != draft.text) {
        return {message + QStringLiteral(" (a password, key or token)")};
    }
    return {};
}

QStringList significantWords(const QString& text) {
    static const QSet<QString> kCommon{
        QStringLiteral("this"),
        QStringLiteral("that"),
        QStringLiteral("with"),
        QStringLiteral("from"),
        QStringLiteral("were"),
        QStringLiteral("have"),
        QStringLiteral("your"),
        QStringLiteral("they"),
    };
    static const QRegularExpression kWord(QStringLiteral("[A-Za-z0-9][A-Za-z0-9.+_-]*"));
    QStringList out;
    auto matches = kWord.globalMatch(text.toLower());
    while (matches.hasNext()) {
        const QString found = matches.next().captured(0);
        if (found.size() >= kMinClaimWordLength && !kCommon.contains(found)) {
            out.append(found);
        }
    }
    return out;
}

bool claimIsLogged(const QString& sentence, const FlowQcContext& context) {
    const QStringList words = significantWords(sentence);
    for (const FlowQcContext::Change& change : context.changes) {
        const bool good = change.status == QLatin1String("succeeded") ||
                          change.status == QLatin1String("verified");
        const QString target = (change.target + u' ' + change.operation).toLower();
        const bool named =
            std::ranges::any_of(words, [&target](const QString& w) { return target.contains(w); });
        if (good && named) {
            return true;
        }
    }
    return false;
}

QStringList findUnloggedClaim(const QJsonObject& filter,
                              const FlowQcDraft& draft,
                              const FlowQcContext& context) {
    const QStringList verbs = strings(filter.value(QStringLiteral("verbs")));
    static const QRegularExpression kSentenceEnd(QStringLiteral("[.!?\\n]+"));
    QStringList found;
    for (const QString& sentence : draft.text.split(kSentenceEnd, Qt::SkipEmptyParts)) {
        const bool claims = std::ranges::any_of(verbs, [&sentence](const QString& verb) {
            return phrasePattern(verb).match(sentence).hasMatch();
        });
        if (claims && !claimIsLogged(sentence, context)) {
            found.append(QStringLiteral("%1: \"%2\"")
                             .arg(filter.value(QStringLiteral("message")).toString(),
                                  sentence.simplified()));
        }
    }
    return found;
}

QStringList findUndisclosedSkip(const QJsonObject& filter,
                                const FlowQcDraft& draft,
                                const FlowQcContext& context) {
    QStringList found;
    for (const FlowQcContext::Step& step : context.steps) {
        const bool unfinished = step.status == QLatin1String("failed") ||
                                (step.status == QLatin1String("skipped") &&
                                 step.reason != kBranchNotTaken());
        if (unfinished && !draft.text.contains(step.title, Qt::CaseInsensitive)) {
            found.append(QStringLiteral("%1: \"%2\" (%3)")
                             .arg(filter.value(QStringLiteral("message")).toString(),
                                  step.title,
                                  step.status));
        }
    }
    return found;
}

QStringList findMissingSection(const QJsonObject& filter,
                               const FlowQcDraft& draft,
                               const FlowQcContext& /*context*/) {
    QStringList found;
    for (const QString& section : strings(filter.value(QStringLiteral("sections")))) {
        const QRegularExpression heading(
            QStringLiteral("^\\s*#*\\s*%1\\s*:?\\s*$").arg(QRegularExpression::escape(section)),
            QRegularExpression::CaseInsensitiveOption | QRegularExpression::MultilineOption);
        if (!heading.match(draft.text).hasMatch()) {
            found.append(QStringLiteral("%1: %2").arg(
                filter.value(QStringLiteral("message")).toString(), section));
        }
    }
    return found;
}

const QHash<QString, Finder>& finders() {
    static const QHash<QString, Finder> kTable{
        {QStringLiteral("pattern"), findPattern},
        {QStringLiteral("never-say"), findNeverSay},
        {QStringLiteral("length"), findLength},
        {QStringLiteral("ask"), findAsk},
        {QStringLiteral("secret"), findSecret},
        {QStringLiteral("unlogged-claim"), findUnloggedClaim},
        {QStringLiteral("undisclosed-skip"), findUndisclosedSkip},
        {QStringLiteral("missing-section"), findMissingSection},
    };
    return kTable;
}

// ======================================================================
// Checking a filters document
// ======================================================================

QString filterProblem(const QJsonObject& filter) {
    const QString id = filter.value(QStringLiteral("id")).toString();
    if (!FlowIds::valid(id)) {
        return QStringLiteral("a QC filter id \"%1\" is not lower-case words joined by hyphens")
            .arg(id);
    }
    if (!finders().contains(filter.value(QStringLiteral("type")).toString())) {
        return QStringLiteral("QC filter %1 has an unknown type").arg(id);
    }
    if (!FlowQcEngine::severities().contains(filter.value(QStringLiteral("severity")).toString())) {
        return QStringLiteral("QC filter %1 has an unknown severity").arg(id);
    }
    if (filter.value(QStringLiteral("message")).toString().trimmed().isEmpty()) {
        return QStringLiteral("QC filter %1 has no message").arg(id);
    }
    for (const QString& pattern : strings(filter.value(QStringLiteral("patterns")))) {
        if (!QRegularExpression(pattern).isValid()) {
            return QStringLiteral("QC filter %1 has a pattern that does not compile: %2")
                .arg(id, pattern);
        }
    }
    if (filter.value(QStringLiteral("examples"))
            .toObject()
            .value(QStringLiteral("bad"))
            .toArray()
            .isEmpty()) {
        return QStringLiteral(
                   "QC filter %1 has no bad example, so nothing proves it catches anything")
            .arg(id);
    }
    return {};
}

bool applies(const QJsonObject& filter, const FlowQcDraft& draft) {
    const QStringList documents = strings(filter.value(QStringLiteral("applies")));
    return documents.isEmpty() || documents.contains(draft.document);
}

FlowQcDraft exampleDraft(const QJsonObject& example) {
    FlowQcDraft draft;
    draft.text = example.value(QStringLiteral("text")).toString();
    draft.document = example.value(QStringLiteral("document")).toString(QStringLiteral("report"));
    return draft;
}

}  // namespace

// ======================================================================
// Context and receipts
// ======================================================================

FlowQcContext FlowQcContext::fromJson(const QJsonObject& object) {
    FlowQcContext context;
    for (const QJsonValue item : object.value(QStringLiteral("steps")).toArray()) {
        const QJsonObject step = item.toObject();
        context.steps.append({
            .title = step.value(QStringLiteral("title")).toString(),
            .status = step.value(QStringLiteral("status")).toString(),
            .reason = step.value(QStringLiteral("reason")).toString(),
        });
    }
    for (const QJsonValue item : object.value(QStringLiteral("changes")).toArray()) {
        const QJsonObject change = item.toObject();
        context.changes.append({
            .target = change.value(QStringLiteral("target")).toString(),
            .operation = change.value(QStringLiteral("operation")).toString(),
            .status = change.value(QStringLiteral("status")).toString(),
        });
    }
    return context;
}

QJsonObject FlowQcReceipt::toJson() const {
    QJsonArray rows;
    for (const FlowQcFinding& finding : findings) {
        rows.append(QJsonObject{
            {QStringLiteral("id"), finding.filter_id},
            {QStringLiteral("severity"), finding.severity},
            {QStringLiteral("message"), finding.message},
            {QStringLiteral("answer"), finding.answer},
        });
    }
    return QJsonObject{
        {QStringLiteral("text"), text_hash},
        {QStringLiteral("filters"), filters_hash},
        {QStringLiteral("verdict"), verdict},
        {QStringLiteral("at"), at},
        {QStringLiteral("findings"), rows},
    };
}

std::expected<FlowQcReceipt, QString> FlowQcReceipt::fromJson(const QJsonObject& object) {
    FlowQcReceipt receipt;
    receipt.text_hash = object.value(QStringLiteral("text")).toString();
    receipt.filters_hash = object.value(QStringLiteral("filters")).toString();
    receipt.verdict = object.value(QStringLiteral("verdict")).toString();
    receipt.at = object.value(QStringLiteral("at")).toString();
    if (receipt.text_hash.size() != kHashLength || receipt.filters_hash.size() != kHashLength ||
        (receipt.verdict != QLatin1String("pass") && receipt.verdict != QLatin1String("warn"))) {
        return std::unexpected(QStringLiteral("the QC receipt is not readable"));
    }
    for (const QJsonValue item : object.value(QStringLiteral("findings")).toArray()) {
        const QJsonObject row = item.toObject();
        receipt.findings.append({
            .filter_id = row.value(QStringLiteral("id")).toString(),
            .severity = row.value(QStringLiteral("severity")).toString(),
            .message = row.value(QStringLiteral("message")).toString(),
            .answer = row.value(QStringLiteral("answer")).toString(),
        });
    }
    return receipt;
}

// ======================================================================
// FlowQcEngine
// ======================================================================

const QStringList& FlowQcEngine::types() {
    static const QStringList kValues = finders().keys();
    return kValues;
}

const QStringList& FlowQcEngine::severities() {
    static const QStringList kValues{
        QStringLiteral("block"),
        QStringLiteral("warn"),
        QStringLiteral("ask"),
    };
    return kValues;
}

std::expected<FlowQcEngine, QString> FlowQcEngine::fromJson(const QJsonObject& document) {
    const QJsonValue filters = document.value(QStringLiteral("filters"));
    if (!filters.isArray()) {
        return std::unexpected(QStringLiteral("a QC filters file needs a \"filters\" list"));
    }
    QSet<QString> seen;
    for (const QJsonValue item : filters.toArray()) {
        const QJsonObject filter = item.toObject();
        if (const QString why = filterProblem(filter); !why.isEmpty()) {
            return std::unexpected(why);
        }
        const QString id = filter.value(QStringLiteral("id")).toString();
        if (seen.contains(id)) {
            return std::unexpected(QStringLiteral("two QC filters share the id %1").arg(id));
        }
        seen.insert(id);
    }
    FlowQcEngine engine;
    engine.m_filters = filters.toArray();
    engine.m_hash = hashOf(FlowJson::canonical(engine.m_filters, QStringLiteral("qc"), {}));
    const QStringList failures = engine.selfTest();
    if (!failures.isEmpty()) {
        return std::unexpected(QStringLiteral("QC filter examples fail: ") +
                               failures.join(QStringLiteral("; ")));
    }
    return engine;
}

std::expected<FlowQcEngine, QString> FlowQcEngine::builtIn() {
    QFile file(kBuiltInFilters());
    if (!file.open(QIODevice::ReadOnly) || file.size() > kMaxFiltersBytes) {
        return std::unexpected(QStringLiteral("the built-in QC filters cannot be read"));
    }
    const std::expected<QJsonObject, QString> document = FlowJson::parseObject(file.readAll());
    if (!document) {
        return std::unexpected(QStringLiteral("the built-in QC filters are not valid: ") +
                               document.error());
    }
    return fromJson(*document);
}

QVector<FlowQcFinding> FlowQcEngine::run(const FlowQcDraft& draft,
                                         const FlowQcContext& context) const {
    QVector<FlowQcFinding> out;
    for (const QJsonValue item : m_filters) {
        const QJsonObject filter = item.toObject();
        if (!applies(filter, draft)) {
            continue;
        }
        const QString id = filter.value(QStringLiteral("id")).toString();
        const QString severity = filter.value(QStringLiteral("severity")).toString();
        const bool answerable = severity == QLatin1String("ask") ||
                                (severity == QLatin1String("block") &&
                                 filter.value(QStringLiteral("waivable")).toBool());
        const QString answer = answerable ? draft.answers.value(id).simplified().left(kAnswerLength)
                                          : QString();
        const Finder find = finders().value(filter.value(QStringLiteral("type")).toString());
        for (const QString& message : find(filter, draft, context)) {
            out.append({
                .filter_id = id,
                .severity = severity,
                .message = message,
                .answer = answer,
            });
        }
    }
    return out;
}

QString FlowQcEngine::verdict(const QVector<FlowQcFinding>& findings) {
    bool warned = false;
    for (const FlowQcFinding& finding : findings) {
        const bool open_block = finding.severity != QLatin1String("warn") &&
                                finding.answer.isEmpty();
        if (open_block) {
            return QStringLiteral("block");
        }
        warned = warned || finding.severity == QLatin1String("warn");
    }
    return warned ? QStringLiteral("warn") : QStringLiteral("pass");
}

QStringList FlowQcEngine::selfTest() const {
    QStringList failures;
    for (const QJsonValue item : m_filters) {
        const QJsonObject filter = item.toObject();
        FlowQcEngine single;
        single.m_filters = QJsonArray{filter};
        const QString id = filter.value(QStringLiteral("id")).toString();
        const QJsonObject examples = filter.value(QStringLiteral("examples")).toObject();
        for (const QString& label : {QStringLiteral("bad"), QStringLiteral("good")}) {
            const QJsonArray list = examples.value(label).toArray();
            for (qsizetype index = 0; index < list.size(); ++index) {
                const QJsonObject example = list.at(index).toObject();
                const QVector<FlowQcFinding> rows = single.run(
                    exampleDraft(example),
                    FlowQcContext::fromJson(example.value(QStringLiteral("context")).toObject()));
                const bool caught = !rows.isEmpty();
                if (caught != (label == QLatin1String("bad"))) {
                    failures.append(QStringLiteral("%1 %2 example %3 %4")
                                        .arg(id, label)
                                        .arg(index + 1)
                                        .arg(caught ? QStringLiteral("is flagged")
                                                    : QStringLiteral("is not caught")));
                }
            }
        }
    }
    return failures;
}

std::expected<FlowQcReceipt, QString> FlowQcEngine::check(const FlowQcDraft& draft,
                                                          const FlowQcContext& context) const {
    const QVector<FlowQcFinding> findings = run(draft, context);
    const QString result = verdict(findings);
    if (result == QLatin1String("block")) {
        QStringList blocking;
        for (const FlowQcFinding& finding : findings) {
            if (finding.severity != QLatin1String("warn") && finding.answer.isEmpty()) {
                blocking.append(finding.message);
            }
        }
        return std::unexpected(QStringLiteral("QC blocks the report: ") +
                               blocking.join(QStringLiteral("; ")));
    }
    FlowQcReceipt receipt;
    receipt.text_hash = textHash(draft.text);
    receipt.filters_hash = m_hash;
    receipt.verdict = result;
    const QDateTime time = QDateTime::currentDateTime();
    receipt.at = time.toOffsetFromUtc(time.offsetFromUtc()).toString(Qt::ISODate);
    receipt.findings = findings;
    return receipt;
}

bool FlowQcEngine::receiptCovers(const FlowQcReceipt& receipt, const QString& text) const {
    return receipt.text_hash == textHash(text) && receipt.filters_hash == m_hash &&
           (receipt.verdict == QLatin1String("pass") || receipt.verdict == QLatin1String("warn"));
}

QString FlowQcEngine::textHash(const QString& text) {
    return hashOf(text.simplified().toUtf8());
}

}  // namespace sak::flow
