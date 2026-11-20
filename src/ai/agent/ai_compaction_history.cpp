// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/agent/ai_compaction_history.h"

#include "sak/ai/ai_harness_constants.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QStringList>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <ranges>

namespace sak::ai {

namespace {

constexpr QLatin1StringView kTodoCompleted{"completed"};

bool isTaggedTurn(const QString& turn_id) {
    return !turn_id.isEmpty() && turn_id != kAiCompactionTurnId;
}

/// The tagged turns of @p items, by first appearance.
QStringList turnOrder(const QVector<TurnItem>& items) {
    QStringList order;
    QSet<QString> seen;
    for (const TurnItem& item : items) {
        if (isTaggedTurn(item.turn_id) && !seen.contains(item.turn_id)) {
            seen.insert(item.turn_id);
            order.append(item.turn_id);
        }
    }
    return order;
}

/// The turns from @p kept_from on, in @p items' order; none for an empty or unknown turn.
QSet<QString> keptTurns(const QVector<TurnItem>& items, const QString& kept_from) {
    if (kept_from.isEmpty()) {
        return {};
    }
    const QStringList order = turnOrder(items);
    const qsizetype index = order.indexOf(kept_from);
    if (index < 0) {
        return {};
    }
    const QStringList kept = order.mid(index);
    return {kept.cbegin(), kept.cend()};
}

TurnItem summaryMessage(const TurnItem& record) {
    TurnItem message;
    message.kind = TurnItemKind::UserMessage;
    message.text = record.text;
    message.turn_id = QString(kAiCompactionTurnId);
    return message;
}

/// What @p current becomes at @p record: its summary, then the kept turns' items.
QVector<TurnItem> applyRecord(const QVector<TurnItem>& current, const TurnItem& record) {
    const QSet<QString> kept = keptTurns(current, record.kept_from_turn_id);
    QVector<TurnItem> next{summaryMessage(record)};
    for (const TurnItem& item : current) {
        if (kept.contains(item.turn_id)) {
            next.append(item);
        }
    }
    return next;
}

qsizetype lastCompactionIndex(const QVector<TurnItem>& items) {
    for (qsizetype index = items.size() - 1; index >= 0; --index) {
        if (items.at(index).kind == TurnItemKind::Compaction) {
            return index;
        }
    }
    return -1;
}

/// The tokens of @p items from @p from (inclusive) to @p to (exclusive), or -1 when an item there
/// belongs to another turn than @p turn_id (the turn is not whole there).
qint64 wholeTurnTokens(const QVector<TurnItem>& items,
                       qsizetype from,
                       qsizetype to,
                       const QString& turn_id) {
    qint64 tokens = 0;
    for (qsizetype index = from; index < to; ++index) {
        if (items.at(index).turn_id != turn_id) {
            return -1;
        }
        tokens += aiTurnItemTokens(items.at(index));
    }
    return tokens;
}

qsizetype firstIndexOf(const QVector<TurnItem>& items, const QString& turn_id) {
    const auto found = std::ranges::find_if(items, [&turn_id](const TurnItem& item) {
        return item.turn_id == turn_id;
    });
    return found == items.cend() ? -1 : std::distance(items.cbegin(), found);
}

qint64 windowShare(qint64 window_tokens, double fraction) {
    return static_cast<qint64>(std::floor(static_cast<double>(window_tokens) * fraction));
}

QString todosJson(const QList<AiCompactTodo>& todos, bool open_only) {
    QJsonArray array;
    for (const AiCompactTodo& todo : todos) {
        if (open_only && todo.status == kTodoCompleted) {
            continue;
        }
        array.append(QJsonObject{
            {QStringLiteral("text"), todo.text},
            {QStringLiteral("status"), todo.status},
        });
    }
    return QString::fromUtf8(QJsonDocument(array).toJson(QJsonDocument::Compact));
}

QString tailPrompt(qsizetype turns) {
    return QStringLiteral(
               "The last %1 whole turns will remain verbatim after this summary. Summarize the "
               "earlier context; use the recent turns only to update its progress and decisions.")
        .arg(turns);
}

}  // namespace

AiCompactedHistory aiCompactedTurnItems(const QVector<TurnItem>& items) {
    AiCompactedHistory history;
    for (const TurnItem& item : items) {
        if (item.kind != TurnItemKind::Compaction) {
            history.items.append(item);
            continue;
        }
        history.items = applyRecord(history.items, item);
        history.compacted = true;
        history.fresh_from = history.items.size();
    }
    return history;
}

qint64 aiTurnItemTokens(const TurnItem& item) {
    const qsizetype chars =
        QString::fromUtf8(QJsonDocument(item.toJson()).toJson(QJsonDocument::Compact)).size();
    return (chars + kAiObsPackCharsPerToken - 1) / kAiObsPackCharsPerToken;
}

QString aiCompactionTailStart(const AiCompactedHistory& history, qint64 window_tokens) {
    if (window_tokens <= 0) {
        return {};
    }
    const qint64 max_tokens = std::min(kAiCompactionTailMaxTokens,
                                       windowShare(window_tokens, kAiCompactionTailWindowFraction));
    const QStringList order = turnOrder(history.items);
    // Before the first compaction the oldest turn is never kept: one older turn must be replaced.
    const QStringList candidates = history.compacted ? order : order.mid(1);
    qsizetype start = history.items.size();
    qint64 tokens = 0;
    QString kept_from;
    for (const QString& turn : std::views::reverse(candidates)) {
        const qsizetype index = firstIndexOf(history.items, turn);
        const qint64 turn_tokens = wholeTurnTokens(history.items, index, start, turn);
        if (turn_tokens < 0) {
            break;
        }
        tokens += turn_tokens;
        if (tokens > max_tokens) {
            break;
        }
        start = index;
        kept_from = turn;
    }
    return kept_from;
}

bool aiHasCompactableHistory(const QVector<TurnItem>& items) {
    const qsizetype last = lastCompactionIndex(items);
    if (last < 0) {
        return !items.isEmpty();
    }
    return last < items.size() - 1;
}

qint64 aiCompactionSummaryBudget(qint64 window_tokens) {
    if (window_tokens <= 0) {
        return kAiCompactionSummaryMaxTokens;
    }
    return std::max(kAiCompactionSummaryMinTokens,
                    std::min(kAiCompactionSummaryMaxTokens,
                             windowShare(window_tokens, kAiCompactionSummaryWindowFraction)));
}

std::expected<void, QString> aiCompactionForkCut(const QVector<TurnItem>& items,
                                                 const QString& cut_turn_id) {
    const qsizetype record = lastCompactionIndex(items);
    if (record < 0) {
        return {};
    }
    // The summary stands for every turn recorded before it, the one it ran in included.
    QString through;
    for (qsizetype index = record - 1; index >= 0 && through.isEmpty(); --index) {
        if (isTaggedTurn(items.at(index).turn_id)) {
            through = items.at(index).turn_id;
        }
    }
    const QStringList order = turnOrder(items);
    const qsizetype cut = order.indexOf(cut_turn_id);
    if (through.isEmpty() || cut < 0 || cut >= order.indexOf(through)) {
        return {};
    }
    return std::unexpected(
        QStringLiteral("This chat cannot be forked or rewound to before its latest compaction: "
                       "the summary stands for the turns after that point too."));
}

std::expected<AiCompactionPlan, QString> aiPlanCompaction(const QVector<TurnItem>& items,
                                                          qint64 window_tokens,
                                                          const QList<AiCompactTodo>& todos) {
    if (!aiHasCompactableHistory(items)) {
        return std::unexpected(QString(kAiNothingToCompact));
    }
    const AiCompactedHistory history = aiCompactedTurnItems(items);
    AiCompactionPlan plan;
    plan.history = history.items;
    plan.is_update = history.compacted;
    plan.kept_from_turn_id = aiCompactionTailStart(history, window_tokens);
    const QSet<QString> kept = keptTurns(history.items, plan.kept_from_turn_id);
    plan.tail_turns = kept.size();
    for (const TurnItem& item : history.items) {
        if (!kept.contains(item.turn_id)) {
            plan.removable_tokens += aiTurnItemTokens(item);
        }
    }
    plan.snapshot = QString(kAiCompactionTodosLabel) + QLatin1Char('\n') + todosJson(todos, true);
    plan.prompt = QString(kAiCompactionPrompt) + QStringLiteral("\n\n") +
                  (plan.is_update ? QString(kAiCompactionUpdatePrompt) : QString()) +
                  QLatin1Char('\n') + tailPrompt(plan.tail_turns) + QStringLiteral("\n\n") +
                  plan.snapshot;
    plan.summary_budget_tokens = aiCompactionSummaryBudget(window_tokens);
    return plan;
}

TurnItem aiCompactionRecord(const AiCompactionPlan& plan, const QString& summary) {
    TurnItem record;
    record.kind = TurnItemKind::Compaction;
    record.text = QString(kAiCompactionPrefix) + QStringLiteral("\n\n") + summary +
                  QStringLiteral("\n\n") + plan.snapshot;
    record.turn_id = QString(kAiCompactionTurnId);
    record.kept_from_turn_id = plan.kept_from_turn_id;
    return record;
}

TurnItem aiAutoCompactionFollowupItem(const QString& turn_id, const QList<AiCompactTodo>& todos) {
    TurnItem item;
    item.kind = TurnItemKind::UserMessage;
    item.text = QString(kAiAutoCompactionFollowup) + QStringLiteral("\n{\"todos\":") +
                todosJson(todos, false) + QLatin1Char('}');
    item.turn_id = turn_id;
    return item;
}

}  // namespace sak::ai
