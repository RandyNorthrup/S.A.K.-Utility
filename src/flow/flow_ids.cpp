// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/flow/flow_ids.h"

#include <QRegularExpression>

namespace sak::flow {

namespace {

constexpr int kWindowsNumberedDevices = 9;

const QRegularExpression& idPattern() {
    static const QRegularExpression kPattern(QStringLiteral("^[a-z0-9]+(?:-[a-z0-9]+)*$"));
    return kPattern;
}

const QRegularExpression& versionPattern() {
    static const QRegularExpression kPattern(QStringLiteral("^\\d{8}-\\d{6}-\\d{6}-[0-9a-f]{8}$"));
    return kPattern;
}

bool isWindowsDeviceName(const QString& id) {
    static const QStringList kPlain{
        QStringLiteral("con"),
        QStringLiteral("prn"),
        QStringLiteral("aux"),
        QStringLiteral("nul"),
    };
    if (kPlain.contains(id)) {
        return true;
    }
    for (int index = 1; index <= kWindowsNumberedDevices; ++index) {
        if (id == QStringLiteral("com%1").arg(index) || id == QStringLiteral("lpt%1").arg(index)) {
            return true;
        }
    }
    return false;
}

}  // namespace

QString collectionName(FlowCollection collection) {
    return collection == FlowCollection::Flows ? QStringLiteral("flows") : QStringLiteral("parts");
}

std::optional<FlowCollection> collectionFromName(const QString& name) {
    if (name == QStringLiteral("flows")) {
        return FlowCollection::Flows;
    }
    if (name == QStringLiteral("parts")) {
        return FlowCollection::Parts;
    }
    return std::nullopt;
}

QList<FlowCollection> allCollections() {
    return {FlowCollection::Flows, FlowCollection::Parts};
}

const QStringList& FlowIds::reservedWords() {
    static const QStringList kWords{
        QStringLiteral("home"),
        QStringLiteral("parts"),
        QStringLiteral("history"),
        QStringLiteral("settings"),
        QStringLiteral("runs"),
        QStringLiteral("new"),
        QStringLiteral("import"),
        QStringLiteral("export"),
    };
    return kWords;
}

QString FlowIds::problem(const QString& id, std::optional<FlowCollection> collection) {
    if (id.isEmpty()) {
        return QStringLiteral("the id is empty");
    }
    if (id.size() > kMaxLength) {
        return QStringLiteral("the id is %1 characters; the limit is %2")
            .arg(id.size())
            .arg(kMaxLength);
    }
    if (!idPattern().match(id).hasMatch()) {
        return QStringLiteral(
                   "the id \"%1\" must be lower-case letters and digits joined by "
                   "single hyphens")
            .arg(id);
    }
    if (isWindowsDeviceName(id)) {
        return QStringLiteral("the id \"%1\" is a reserved device name on Windows").arg(id);
    }
    if (collection == FlowCollection::Flows && reservedWords().contains(id)) {
        return QStringLiteral("the id \"%1\" is a page name in the workflow editor").arg(id);
    }
    if (collection == FlowCollection::Parts && !id.startsWith(QLatin1String(kPartPrefix))) {
        return QStringLiteral("a part id starts with \"%1\"").arg(QLatin1String(kPartPrefix));
    }
    return {};
}

bool FlowIds::valid(const QString& id, std::optional<FlowCollection> collection) {
    return problem(id, collection).isEmpty();
}

bool FlowIds::validVersionName(const QString& name) {
    return versionPattern().match(name).hasMatch();
}

}  // namespace sak::flow
