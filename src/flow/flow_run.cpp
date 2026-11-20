// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/flow/flow_run.h"

#include "sak/flow/flow_json.h"

#include <QCryptographicHash>
#include <QJsonArray>

#include <algorithm>
#include <array>
#include <utility>

namespace sak::flow {

namespace {

constexpr int kSealLength = 32;

constexpr auto kStatusNames = std::to_array<std::pair<FlowItemStatus, const char*>>({
    {FlowItemStatus::Todo, "todo"},
    {FlowItemStatus::Running, "running"},
    {FlowItemStatus::Waiting, "waiting"},
    {FlowItemStatus::Done, "done"},
    {FlowItemStatus::Failed, "failed"},
    {FlowItemStatus::Skipped, "skipped"},
});

QString modeName(FlowRunMode mode) {
    return mode == FlowRunMode::Unattended ? QStringLiteral("unattended")
                                           : QStringLiteral("assisted");
}

QString driverName(FlowRunDriver driver) {
    return driver == FlowRunDriver::Ai ? QStringLiteral("ai") : QStringLiteral("technician");
}

QString stateName(FlowRunState state) {
    switch (state) {
    case FlowRunState::Finished:
        return QStringLiteral("finished");
    case FlowRunState::Abandoned:
        return QStringLiteral("abandoned");
    default:
        return QStringLiteral("open");
    }
}

std::optional<FlowRunState> stateFromName(const QString& name) {
    for (const FlowRunState state :
         {FlowRunState::Open, FlowRunState::Finished, FlowRunState::Abandoned}) {
        if (stateName(state) == name) {
            return state;
        }
    }
    return std::nullopt;
}

QString sealOf(const QJsonObject& unsealed) {
    const QByteArray bytes = FlowJson::canonical(unsealed, QStringLiteral("run"), {});
    return QString::fromLatin1(
        QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex().left(kSealLength));
}

QJsonObject itemToJson(const FlowRunItem& item) {
    return QJsonObject{
        {QStringLiteral("node"), item.node_id},
        {QStringLiteral("kind"), item.kind},
        {QStringLiteral("title"), item.title},
        {QStringLiteral("status"), flowItemStatusName(item.status)},
        {QStringLiteral("outcome"), item.outcome},
        {QStringLiteral("evidence"), item.evidence},
        {QStringLiteral("reason"), item.reason},
        {QStringLiteral("result"), item.result},
        {QStringLiteral("always"), item.always},
        {QStringLiteral("started"), item.started_at},
        {QStringLiteral("ended"), item.ended_at},
    };
}

std::expected<FlowRunItem, QString> itemFromJson(const QJsonValue& value) {
    const QJsonObject object = value.toObject();
    const std::optional<FlowItemStatus> status =
        flowItemStatusFromName(object.value(QStringLiteral("status")).toString());
    if (!value.isObject() || !status || object.value(QStringLiteral("node")).toString().isEmpty()) {
        return std::unexpected(QStringLiteral("a checklist line of the run is not readable"));
    }
    FlowRunItem item;
    item.node_id = object.value(QStringLiteral("node")).toString();
    item.kind = object.value(QStringLiteral("kind")).toString();
    item.title = object.value(QStringLiteral("title")).toString();
    item.status = *status;
    item.outcome = object.value(QStringLiteral("outcome")).toString();
    item.evidence = object.value(QStringLiteral("evidence")).toString();
    item.reason = object.value(QStringLiteral("reason")).toString();
    item.result = object.value(QStringLiteral("result")).toObject();
    item.always = object.value(QStringLiteral("always")).toBool();
    item.started_at = object.value(QStringLiteral("started")).toString();
    item.ended_at = object.value(QStringLiteral("ended")).toString();
    return item;
}

QJsonObject unsealedJson(const FlowRun& run) {
    QJsonArray items;
    for (const FlowRunItem& item : run.items) {
        items.append(itemToJson(item));
    }
    return QJsonObject{
        {QStringLiteral("format"), FlowRun::kFormat},
        {QStringLiteral("run"), run.run_id},
        {QStringLiteral("flow"), run.flow_id},
        {QStringLiteral("name"), run.flow_name},
        {QStringLiteral("rev"), run.flow_rev},
        {QStringLiteral("mode"), modeName(run.mode)},
        {QStringLiteral("driver"), driverName(run.driver)},
        {QStringLiteral("state"), stateName(run.state)},
        {QStringLiteral("inputs"), run.inputs},
        {QStringLiteral("message"), run.user_message},
        {QStringLiteral("current"), run.current},
        {QStringLiteral("stopping"), run.stopping},
        {QStringLiteral("stopReason"), run.stop_reason},
        {QStringLiteral("items"), items},
        {QStringLiteral("notices"), QJsonArray::fromStringList(run.notices)},
        {QStringLiteral("created"), run.created_at},
        {QStringLiteral("updated"), run.updated_at},
        {QStringLiteral("endReason"), run.end_reason},
    };
}

void readHeader(const QJsonObject& object, FlowRun* run) {
    run->run_id = object.value(QStringLiteral("run")).toString();
    run->flow_id = object.value(QStringLiteral("flow")).toString();
    run->flow_name = object.value(QStringLiteral("name")).toString();
    run->flow_rev = object.value(QStringLiteral("rev")).toString();
    run->mode = object.value(QStringLiteral("mode")).toString() == QLatin1String("unattended")
                    ? FlowRunMode::Unattended
                    : FlowRunMode::Assisted;
    run->driver = object.value(QStringLiteral("driver")).toString() == QLatin1String("ai")
                      ? FlowRunDriver::Ai
                      : FlowRunDriver::Technician;
    run->inputs = object.value(QStringLiteral("inputs")).toObject();
    run->user_message = object.value(QStringLiteral("message")).toString();
    run->current = object.value(QStringLiteral("current")).toString();
    run->stopping = object.value(QStringLiteral("stopping")).toBool();
    run->stop_reason = object.value(QStringLiteral("stopReason")).toString();
    for (const QJsonValue notice : object.value(QStringLiteral("notices")).toArray()) {
        run->notices.append(notice.toString());
    }
    run->created_at = object.value(QStringLiteral("created")).toString();
    run->updated_at = object.value(QStringLiteral("updated")).toString();
    run->end_reason = object.value(QStringLiteral("endReason")).toString();
}

}  // namespace

QString flowItemStatusName(FlowItemStatus status) {
    for (const auto& [value, name] : kStatusNames) {
        if (value == status) {
            return QString::fromLatin1(name);
        }
    }
    return {};
}

std::optional<FlowItemStatus> flowItemStatusFromName(const QString& name) {
    for (const auto& [value, text] : kStatusNames) {
        if (name == QLatin1String(text)) {
            return value;
        }
    }
    return std::nullopt;
}

bool FlowRunItem::open() const {
    return status == FlowItemStatus::Todo || status == FlowItemStatus::Running ||
           status == FlowItemStatus::Waiting;
}

FlowRunItem* FlowRun::item(const QString& node_id) {
    for (FlowRunItem& line : items) {
        if (line.node_id == node_id) {
            return &line;
        }
    }
    return nullptr;
}

const FlowRunItem* FlowRun::item(const QString& node_id) const {
    for (const FlowRunItem& line : items) {
        if (line.node_id == node_id) {
            return &line;
        }
    }
    return nullptr;
}

bool FlowRun::hasOpenItems() const {
    return std::ranges::any_of(items, [](const FlowRunItem& line) { return line.open(); });
}

QJsonObject FlowRun::toJson() const {
    QJsonObject object = unsealedJson(*this);
    object.insert(QStringLiteral("seal"), sealOf(object));
    return object;
}

std::expected<FlowRun, QString> FlowRun::fromJson(const QJsonObject& object) {
    if (object.value(QStringLiteral("format")).toInt() != kFormat) {
        return std::unexpected(QStringLiteral("the file is not a workflow run S.A.K. can read"));
    }
    QJsonObject unsealed = object;
    const QString seal = unsealed.take(QStringLiteral("seal")).toString();
    if (seal.isEmpty() || seal != sealOf(unsealed)) {
        return std::unexpected(
            QStringLiteral("the run file was changed outside S.A.K. (its seal "
                           "does not match), so it is not resumed"));
    }
    const std::optional<FlowRunState> state =
        stateFromName(object.value(QStringLiteral("state")).toString());
    if (!state) {
        return std::unexpected(QStringLiteral("the run's state is not readable"));
    }
    FlowRun run;
    readHeader(object, &run);
    run.state = *state;
    for (const QJsonValue value : object.value(QStringLiteral("items")).toArray()) {
        std::expected<FlowRunItem, QString> item = itemFromJson(value);
        if (!item) {
            return std::unexpected(item.error());
        }
        run.items.append(std::move(*item));
    }
    return run;
}

}  // namespace sak::flow
