// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file image_discovery.cpp
/// @brief Finding a vendor's current release from its own listing: regex and JSON steps,
///        mirror failover for the listing, natural version order, template variables.

#include "sak/image_release_resolver.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

#include <algorithm>

namespace sak::image_catalog {

namespace {

using Vars = QMap<QString, QString>;
using FetchFn = std::function<FetchResult(const QString&)>;

/// A JSON value reached by an items path, with the member name it was reached through.
struct JsonItem {
    QJsonValue value;
    QString key;
};

constexpr qsizetype kMaxJsonItems = 100'000;
constexpr int kMaxJsonDepth = 64;
constexpr int kIndexedNameGroup = 1;
constexpr int kIndexedIndexGroup = 2;
const QStringList& kDefaultOrder() {
    static const QStringList kList{
        QStringLiteral("version"),
        QStringLiteral("rank"),
    };
    return kList;
}

/// "a[3]" splits into ("a", 3); a plain "a" gives index -1.
std::pair<QString, int> splitIndex(const QString& segment) {
    static const QRegularExpression kIndexed(QStringLiteral("^(.*)\\[(\\d+)\\]$"));
    const auto match = kIndexed.match(segment);
    if (!match.hasMatch()) {
        return {segment, -1};
    }
    return {match.captured(kIndexedNameGroup), match.captured(kIndexedIndexGroup).toInt()};
}

QJsonValue member(const QJsonValue& value, const QString& segment) {
    const auto [name, index] = splitIndex(segment);
    QJsonValue reached = name.isEmpty() ? value : value.toObject().value(name);
    if (index >= 0) {
        reached = reached.toArray().at(index);
    }
    return reached;
}

void collectObjects(const QJsonValue& value, QList<JsonItem>& out, int depth) {
    if (depth > kMaxJsonDepth || out.size() >= kMaxJsonItems) {
        return;
    }
    if (value.isObject()) {
        out.append({.value = value, .key = {}});
        for (const QJsonValue child : value.toObject()) {
            collectObjects(child, out, depth + 1);
        }
    } else if (value.isArray()) {
        for (const QJsonValue child : value.toArray()) {
            collectObjects(child, out, depth + 1);
        }
    }
}

/// Apply one items-path segment to every current item.
QList<JsonItem> stepItems(const QList<JsonItem>& current, const QString& segment) {
    QList<JsonItem> next;
    for (const JsonItem& item : current) {
        if (segment == QStringLiteral("**")) {
            collectObjects(item.value, next, 0);
        } else if (segment == QStringLiteral("*")) {
            const QJsonObject object = item.value.toObject();
            for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
                next.append({.value = it.value(), .key = it.key()});
            }
        } else if (segment.endsWith(QStringLiteral("[]"))) {
            const QJsonValue array = member(item.value, segment.chopped(2));
            for (const QJsonValue element : array.toArray()) {
                next.append({.value = element, .key = item.key});
            }
        } else {
            next.append({.value = member(item.value, segment), .key = item.key});
        }
    }
    return next;
}

QList<JsonItem> itemsAt(const QJsonValue& root, const QString& path) {
    QList<JsonItem> current{{.value = root, .key = {}}};
    for (const QString& segment : path.split(QLatin1Char('.'), Qt::SkipEmptyParts)) {
        current = stepItems(current, segment);
    }
    return current;
}

/// A scalar field as text; nullopt when the field is missing or not a scalar.
std::optional<QString> scalarAt(const QJsonValue& item, const QString& path) {
    QJsonValue value = item;
    for (const QString& segment : path.split(QLatin1Char('.'), Qt::SkipEmptyParts)) {
        value = member(value, segment);
    }
    if (value.isString()) {
        return value.toString();
    }
    if (value.isBool()) {
        return value.toBool() ? QStringLiteral("true") : QStringLiteral("false");
    }
    if (value.isDouble()) {
        const double number = value.toDouble();
        const auto whole = static_cast<qint64>(number);
        return static_cast<double>(whole) == number ? QString::number(whole)
                                                    : QString::number(number);
    }
    return std::nullopt;
}

void addNamedGroups(const QRegularExpression& regex,
                    const QRegularExpressionMatch& match,
                    Vars& vars) {
    for (const QString& name : regex.namedCaptureGroups()) {
        if (!name.isEmpty()) {
            vars.insert(name, match.captured(name));
        }
    }
}

std::optional<Vars> jsonCandidate(const DiscoveryStep& step, const JsonItem& item) {
    Vars vars;
    for (const auto& [field, pattern] : step.match) {
        const auto value = scalarAt(item.value, field);
        const QRegularExpression regex(pattern);
        const auto match = value ? regex.match(*value) : QRegularExpressionMatch();
        if (!value || !match.hasMatch()) {
            return std::nullopt;
        }
        addNamedGroups(regex, match, vars);
    }
    for (const auto& [name, field] : step.vars) {
        if (field == QStringLiteral("{key}")) {
            vars.insert(name, item.key);
        } else if (const auto value = scalarAt(item.value, field)) {
            vars.insert(name, *value);
        }
    }
    return vars;
}

std::expected<QList<Vars>, QString> jsonCandidates(const DiscoveryStep& step,
                                                   const QByteArray& body) {
    QJsonParseError error;
    const QJsonDocument document = QJsonDocument::fromJson(body, &error);
    if (error.error != QJsonParseError::NoError) {
        return std::unexpected(QStringLiteral("not valid JSON (%1)").arg(error.errorString()));
    }
    const QJsonValue root = document.isArray() ? QJsonValue(document.array())
                                               : QJsonValue(document.object());
    QList<Vars> candidates;
    for (const JsonItem& item : itemsAt(root, step.items)) {
        if (auto candidate = jsonCandidate(step, item)) {
            candidates.append(std::move(*candidate));
        }
    }
    return candidates;
}

QList<Vars> regexCandidates(const QString& pattern, const QString& text) {
    const QRegularExpression regex(pattern);
    QList<Vars> candidates;
    auto matches = regex.globalMatch(text);
    while (matches.hasNext()) {
        Vars vars;
        addNamedGroups(regex, matches.next(), vars);
        candidates.append(std::move(vars));
    }
    return candidates;
}

QString hostOf(const QString& url) {
    const QString host = QUrl(url).host();
    return host.isEmpty() ? url : host;
}

/// Fetch the step's listing from the first of its URLs that answers and yields a release.
std::expected<QList<Vars>, QString> runListingStep(const DiscoveryStep& step,
                                                   const Vars& known,
                                                   const FetchFn& fetch) {
    QStringList problems;
    for (const QString& url_template : step.urls) {
        const auto url = expandTemplate(url_template, known);
        if (!url) {
            return std::unexpected(url.error());
        }
        const FetchResult result = fetch(*url);
        if (!result.ok) {
            problems.append(QStringLiteral("%1: %2").arg(hostOf(*url), result.error));
            continue;
        }
        QString text = QString::fromUtf8(result.body);
        text.remove(QLatin1Char('\r'));
        auto candidates =
            step.kind == DiscoveryStep::Kind::Json
                ? jsonCandidates(step, result.body)
                : std::expected<QList<Vars>, QString>(regexCandidates(step.pattern, text));
        if (!candidates) {
            problems.append(QStringLiteral("%1: %2").arg(*url, candidates.error()));
        } else if (candidates->isEmpty()) {
            problems.append(QStringLiteral("%1: no release in it matched, so its format may have "
                                           "changed")
                                .arg(*url));
        } else {
            return candidates;
        }
    }
    return std::unexpected(QStringLiteral("Could not read the release listing: %1")
                               .arg(problems.join(QStringLiteral("; "))));
}

std::expected<QList<Vars>, QString> runStep(const DiscoveryStep& step,
                                            const Vars& known,
                                            const FetchFn& fetch) {
    if (step.kind == DiscoveryStep::Kind::AnyOf) {
        QStringList problems;
        for (const DiscoveryStep& alternative : step.alternatives) {
            auto found = runStep(alternative, known, fetch);
            if (found) {
                return found;
            }
            problems.append(found.error());
        }
        return std::unexpected(problems.join(QStringLiteral("; ")));
    }
    if (step.kind == DiscoveryStep::Kind::Derive) {
        const auto value = expandTemplate(step.value, known);
        if (!value) {
            return std::unexpected(value.error());
        }
        QList<Vars> found = regexCandidates(step.pattern, *value);
        if (found.isEmpty()) {
            return std::unexpected(
                QStringLiteral("\"%1\" does not have the expected form").arg(*value));
        }
        return found;
    }
    return runListingStep(step, known, fetch);
}

int compareBy(const Vars& left, const Vars& right, const QStringList& order) {
    for (const QString& name : order) {
        if (const int result = compareVersions(left.value(name), right.value(name)); result != 0) {
            return result;
        }
    }
    return 0;
}

Vars selectBest(const QList<Vars>& candidates, const QStringList& order_by) {
    Q_ASSERT(!candidates.isEmpty());
    const QStringList& order = order_by.isEmpty() ? kDefaultOrder() : order_by;
    Vars best = candidates.first();
    for (const Vars& candidate : candidates) {
        if (compareBy(candidate, best, order) > 0) {
            best = candidate;
        }
    }
    return best;
}

/// One run of digits or of other characters.
QStringList versionTokens(const QString& version) {
    static const QRegularExpression kToken(QStringLiteral("\\d+|\\D+"));
    QStringList tokens;
    auto matches = kToken.globalMatch(version);
    while (matches.hasNext()) {
        tokens.append(matches.next().captured());
    }
    return tokens;
}

QString withoutLeadingZeros(QString digits) {
    while (digits.size() > 1 && digits.front() == QLatin1Char('0')) {
        digits.remove(0, 1);
    }
    return digits;
}

int compareTokens(const QString& left, const QString& right) {
    const bool left_digits = !left.isEmpty() && left.front().isDigit();
    const bool right_digits = !right.isEmpty() && right.front().isDigit();
    if (!left_digits || !right_digits) {
        return left.compare(right);
    }
    const QString a = withoutLeadingZeros(left);
    const QString b = withoutLeadingZeros(right);
    if (a.size() != b.size()) {
        return a.size() < b.size() ? -1 : 1;
    }
    return a.compare(b);
}

}  // namespace

int compareVersions(const QString& left, const QString& right) {
    const QStringList a = versionTokens(left);
    const QStringList b = versionTokens(right);
    const qsizetype common = std::min(a.size(), b.size());
    for (qsizetype i = 0; i < common; ++i) {
        if (const int result = compareTokens(a.at(i), b.at(i)); result != 0) {
            return result < 0 ? -1 : 1;
        }
    }
    if (a.size() == b.size()) {
        return 0;
    }
    return a.size() < b.size() ? -1 : 1;
}

std::expected<QString, QString> expandTemplate(const QString& text, const Vars& vars) {
    static const QRegularExpression kVariable(QStringLiteral("\\{([a-z_0-9]+)\\}"));
    QString result;
    qsizetype last = 0;
    auto matches = kVariable.globalMatch(text);
    while (matches.hasNext()) {
        const auto match = matches.next();
        const QString name = match.captured(1);
        if (!vars.contains(name)) {
            return std::unexpected(
                QStringLiteral("the catalog names {%1}, which the release did not provide")
                    .arg(name));
        }
        result.append(text.mid(last, match.capturedStart() - last));
        result.append(vars.value(name));
        last = match.capturedEnd();
    }
    result.append(text.mid(last));
    return result;
}

std::expected<Vars, QString> ReleaseResolver::discover(const Entry& entry) {
    const FetchFn fetch_fn = [this](const QString& url) {
        return fetch(url);
    };
    Vars vars;
    for (const DiscoveryStep& step : entry.discovery) {
        auto found = runStep(step, vars, fetch_fn);
        if (!found) {
            return std::unexpected(found.error());
        }
        vars.insert(selectBest(*found, step.order_by));
    }
    if (vars.value(QStringLiteral("version")).isEmpty()) {
        return std::unexpected(QStringLiteral("The listing named no version"));
    }
    return vars;
}

}  // namespace sak::image_catalog
