// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file flow_qc.h
/// @brief The QC gate a customer report (or a technician's notes) passes before it leaves S.A.K.
///
/// A filter is data: an id, a type, a severity, its parameters, its message, and examples it must
/// catch (bad) and must pass (good). selfTest() runs every example, so a filter that stops
/// catching what it was written for fails; a technician's own filter whose examples fail cannot
/// be saved.
///
/// Severities:
///   block  the report cannot be exported (a waivable block takes a reason)
///   warn   it can; the warning is on the receipt and in the run's record
///   ask    a judgment a script cannot make: the technician answers it with evidence;
///          unanswered, it blocks
///
/// Types: pattern, never-say, length, ask, secret, unlogged-claim (the report says something was
/// removed, fixed, installed... with no successful change-log item for it), undisclosed-skip (a
/// failed, skipped or refused step the report does not mention), missing-section.

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

#include <expected>

namespace sak::flow {

/// What a report is checked against: the run's checklist and the changes S.A.K. logged.
struct FlowQcContext {
    struct Step {
        QString title;
        QString status;  ///< done, failed, skipped
        QString reason;
    };
    struct Change {
        QString target;
        QString operation;
        QString status;  ///< succeeded, failed, verified, reverted
    };
    QVector<Step> steps;
    QVector<Change> changes;

    [[nodiscard]] static FlowQcContext fromJson(const QJsonObject& object);
};

struct FlowQcDraft {
    QString text;
    QString document{QStringLiteral("report")};  ///< "report" or "notes"
    QHash<QString, QString> answers;             ///< filter id -> evidence or waiver reason
};

struct FlowQcFinding {
    QString filter_id;
    QString severity;
    QString message;
    QString answer;  ///< the evidence (ask) or the reason (waived block), when given
};

/// A record that a text passed the gate: matched on the text's words, so a later edit needs a
/// new receipt.
struct FlowQcReceipt {
    QString text_hash;
    QString filters_hash;
    QString verdict;  ///< pass, warn
    QString at;
    QVector<FlowQcFinding> findings;

    [[nodiscard]] QJsonObject toJson() const;
    [[nodiscard]] static std::expected<FlowQcReceipt, QString> fromJson(const QJsonObject& object);
};

class FlowQcEngine {
public:
    /// Every filter type, every severity.
    [[nodiscard]] static const QStringList& types();
    [[nodiscard]] static const QStringList& severities();

    /// Load and check a filters document ({"filters": [...]}).
    [[nodiscard]] static std::expected<FlowQcEngine, QString> fromJson(const QJsonObject& document);
    /// The filters compiled into the program.
    [[nodiscard]] static std::expected<FlowQcEngine, QString> builtIn();

    /// Every filter that applies and finds something.
    [[nodiscard]] QVector<FlowQcFinding> run(const FlowQcDraft& draft,
                                             const FlowQcContext& context) const;
    /// "block", "warn" or "pass".
    [[nodiscard]] static QString verdict(const QVector<FlowQcFinding>& findings);
    /// A bad example its filter does not catch, or a good one it flags.
    [[nodiscard]] QStringList selfTest() const;

    /// The receipt for @p draft, or the reason it is blocked.
    [[nodiscard]] std::expected<FlowQcReceipt, QString> check(const FlowQcDraft& draft,
                                                              const FlowQcContext& context) const;
    /// True when @p receipt was issued for exactly @p text by these filters, and did not block.
    [[nodiscard]] bool receiptCovers(const FlowQcReceipt& receipt, const QString& text) const;

    /// The words of @p text, whitespace collapsed, hashed: what a receipt is matched on.
    [[nodiscard]] static QString textHash(const QString& text);
    [[nodiscard]] const QString& filtersHash() const { return m_hash; }
    [[nodiscard]] int filterCount() const { return static_cast<int>(m_filters.size()); }

private:
    QJsonArray m_filters;
    QString m_hash;
};

}  // namespace sak::flow
