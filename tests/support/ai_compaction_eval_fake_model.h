// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/agent/ai_compaction_history.h"
#include "sak/ai/agent/ai_context_meter.h"
#include "sak/ai/agent/ai_model_requester.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QStringList>
#include <QTimer>

#include <cstdint>

/// @file ai_compaction_eval_fake_model.h
/// @brief The dry-run stand-in for a model in the paired evaluation: a small deterministic agent
/// for the long-context tasks, so the runner, the arms, the verifier, the floors and the
/// compaction criteria can be proved with no key and no spend. It reads what a real model reads
/// (the request) and answers like one would:
///   - a compaction's summary request: a summary that keeps every FLAGGED line it was shown
///     (Faithful) or none of them (Lossy, to prove the recall measure);
///   - a message naming C:\Eval\<file>: one run_powershell call reading that file;
///   - a tool output just returned: a note listing its FLAGGED lines;
///   - any other message (the closing question): every FLAGGED line it can see.
/// Usage is the request's own estimate in, a few tokens out; answers come one event-loop turn
/// later, as a real request's do.

namespace sak::test::eval {

enum class EvalSummaryStyle : std::uint8_t {
    Faithful,
    Lossy,
};

class EvalScriptedModel final : public ai::AiModelRequester {
public:
    explicit EvalScriptedModel(EvalSummaryStyle style) : m_style(style) {}

    void start(const ai::OpenAIResponseRequest& request) override {
        ++m_serial;
        const quint64 serial = m_serial;
        const ai::OpenAIResponseResult result = answer(request);
        QTimer::singleShot(0, this, [this, serial, result] {
            if (serial == m_serial && !m_cancelled.contains(serial)) {
                Q_EMIT completed(result);
            }
        });
    }
    void cancel() override { m_cancelled.append(m_serial); }

private:
    [[nodiscard]] static QStringList flaggedLines(const QString& text) {
        static const QRegularExpression kFlagged(QStringLiteral("FLAGGED [^\\n\\\\\"]*"));
        QStringList lines;
        for (auto it = kFlagged.globalMatch(text); it.hasNext();) {
            const QString line = it.next().captured(0).trimmed();
            if (!lines.contains(line)) {
                lines.append(line);
            }
        }
        return lines;
    }
    [[nodiscard]] static QString visibleText(const ai::OpenAIResponseRequest& request) {
        QStringList parts;
        for (const ai::OpenAIHistoryItem& item : request.history) {
            parts << item.text << item.output;
        }
        for (const ai::OpenAIFunctionOutput& output : request.function_outputs) {
            parts << output.output;
        }
        parts << request.input;
        return parts.join(QLatin1Char('\n'));
    }
    [[nodiscard]] ai::OpenAIResponseResult answer(const ai::OpenAIResponseRequest& request) {
        ai::OpenAIResponseResult result;
        result.id = QStringLiteral("fake-%1").arg(m_serial);
        result.usage.input_tokens = ai::aiEstimateRequestTokens(request);
        result.usage.output_tokens = 40;
        if (request.input.startsWith(QString(ai::kAiCompactionPrompt))) {
            const QStringList kept = m_style == EvalSummaryStyle::Faithful
                                         ? flaggedLines(visibleText(request))
                                         : QStringList{};
            result.output_text = QStringLiteral("## Critical context\n") +
                                 kept.join(QLatin1Char('\n')) +
                                 QStringLiteral("\n## Next steps\ncontinue the audit");
            return result;
        }
        const bool tool_returned =
            !request.function_outputs.isEmpty() ||
            (!request.history.isEmpty() && request.input.isEmpty() &&
             request.history.last().type == ai::OpenAIHistoryItem::Type::FunctionOutput);
        if (tool_returned) {
            const QString last = request.function_outputs.isEmpty()
                                     ? request.history.last().output
                                     : request.function_outputs.last().output;
            result.output_text = QStringLiteral("Noted:\n") +
                                 flaggedLines(last).join(QLatin1Char('\n'));
            return result;
        }
        static const QRegularExpression kFile(QStringLiteral("C:\\\\Eval\\\\([A-Za-z0-9_.-]+)"));
        const QRegularExpressionMatch file = kFile.match(request.input);
        if (file.hasMatch()) {
            const QJsonObject args{{QStringLiteral("command"),
                                    QStringLiteral("Get-Content C:\\Eval\\") + file.captured(1)},
                                   {QStringLiteral("timeout_seconds"), 30},
                                   {QStringLiteral("requires_admin"), false}};
            result.function_calls.append(
                {QStringLiteral("call-%1").arg(m_serial),
                 QStringLiteral("run_powershell"),
                 QString::fromUtf8(QJsonDocument(args).toJson(QJsonDocument::Compact))});
            return result;
        }
        result.output_text = QStringLiteral("From my notes:\n") +
                             flaggedLines(visibleText(request)).join(QLatin1Char('\n'));
        return result;
    }

    EvalSummaryStyle m_style;
    quint64 m_serial{0};
    QList<quint64> m_cancelled;
};

}  // namespace sak::test::eval
