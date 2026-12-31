// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/ai_chat_spend.h"

#include "sak/ai/ai_token_usage_tracker.h"
#include "sak/app_paths.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutexLocker>

#include <algorithm>

namespace sak::ai {

namespace {

constexpr int kFormatVersion = 1;
constexpr qint64 kSettingsMaxBytes = 64LL * 1024;
constexpr qint64 kPicoPerMicro = 1'000'000;
constexpr QLatin1StringView kCapField("chat_cap_usd");

}  // namespace

QString chatSpendSettingsPath() {
    return QDir(sak::app_paths::configDirectory()).filePath(QStringLiteral("ai_chat_spend.json"));
}

std::expected<ChatSpendSettings, QString> loadChatSpendSettings(const QString& path) {
    if (!QFileInfo::exists(path)) {
        return ChatSpendSettings{};
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return std::unexpected(QStringLiteral("The chat cap setting %1 could not be read: %2")
                                   .arg(path, file.errorString()));
    }
    const QByteArray bytes = file.read(kSettingsMaxBytes + 1);
    const QJsonObject root = QJsonDocument::fromJson(bytes).object();
    const QJsonValue cap = root.value(QString(kCapField));
    if (bytes.size() > kSettingsMaxBytes ||
        root.value(QStringLiteral("format_version")).toInt() != kFormatVersion ||
        !(cap.isNull() || cap.isString())) {
        return std::unexpected(
            QStringLiteral("The chat cap setting %1 was not used: it is not the setting")
                .arg(path));
    }
    if (cap.isNull()) {
        return ChatSpendSettings{.cap = std::nullopt};
    }
    // Dollars as a price is written ("1.00"): parsed exactly, as micro-dollars, to pico-dollars.
    const auto dollars = parseUsdPerMillion(cap.toString());
    if (!dollars || *dollars <= 0) {
        return std::unexpected(
            QStringLiteral("The chat cap setting %1 was not used: %2 is not an amount of dollars")
                .arg(path, cap.toString()));
    }
    return ChatSpendSettings{.cap = *dollars * kPicoPerMicro};
}

std::expected<void, QString> saveChatSpendSettings(const QString& path,
                                                   const ChatSpendSettings& settings) {
    if (settings.cap.has_value() && *settings.cap <= 0) {
        return std::unexpected(QStringLiteral("A chat cap is a positive amount of dollars"));
    }
    const QJsonValue cap = settings.cap.has_value()
                               ? QJsonValue(formatUsdPerMillion(*settings.cap / kPicoPerMicro))
                               : QJsonValue(QJsonValue::Null);
    const QJsonObject root{
        {QStringLiteral("format_version"), kFormatVersion},
        {QString(kCapField), cap},
    };
    const auto folder = sak::app_paths::holdFolder(QFileInfo(path).absolutePath(), true);
    if (!folder) {
        return std::unexpected(folder.error());
    }
    return sak::app_paths::saveFile(path, QJsonDocument(root).toJson(QJsonDocument::Indented));
}

std::expected<PicoUsd, QString> chatSpendFromUsage(const QString& usage_path) {
    if (!QFileInfo::exists(usage_path)) {
        return PicoUsd{0};
    }
    QFile file(usage_path);
    if (!file.open(QIODevice::ReadOnly)) {
        return std::unexpected(QStringLiteral("The chat's spend in %1 could not be read: %2")
                                   .arg(usage_path, file.errorString()));
    }
    const QByteArray bytes = file.read(kSettingsMaxBytes + 1);
    const QJsonObject total =
        QJsonDocument::fromJson(bytes).object().value(QStringLiteral("session_total")).toObject();
    const TokenUsage usage = TokenUsageTracker::fromJson(total);
    if (bytes.size() > kSettingsMaxBytes || total.isEmpty() ||
        (total.contains(QStringLiteral("cost_pico_usd")) && !usage.cost_pico_usd.has_value())) {
        return std::unexpected(
            QStringLiteral("The chat's spend in %1 was not used: it is not a usage record")
                .arg(usage_path));
    }
    return PicoUsd{usage.cost_pico_usd.value_or(0)};
}

std::expected<void, QString> resumeChatSpend(ChatSpendLedger& ledger, const QString& usage_path) {
    const auto spent = chatSpendFromUsage(usage_path);
    if (!spent) {
        return std::unexpected(spent.error());
    }
    ledger.startChat(*spent);
    return {};
}

ChatSpendLedger::ChatSpendLedger(std::optional<PicoUsd> cap)
    : m_cap(cap), m_spend(cap.value_or(0)) {}

std::optional<PicoUsd> ChatSpendLedger::cap() const {
    const QMutexLocker locker(&m_mutex);
    return m_cap;
}

void ChatSpendLedger::setCap(std::optional<PicoUsd> cap) {
    const QMutexLocker locker(&m_mutex);
    m_cap = cap;
    m_spend.setCap(cap.value_or(0));
}

bool ChatSpendLedger::counts(const ModelPriceQuote& quote) const {
    const QMutexLocker locker(&m_mutex);
    return m_cap.has_value() && quote.isBilledPerToken();
}

std::expected<ChatSpendLedger::Reservation, QString> ChatSpendLedger::reserve(
    const ModelPriceQuote& quote,
    const QString& model,
    qint64 input_tokens_bound,
    qint64 output_cap_tokens) {
    const QMutexLocker locker(&m_mutex);
    if (!m_cap.has_value() || !quote.isBilledPerToken()) {
        return Reservation{};
    }
    if (!quote.card.has_value()) {
        return std::unexpected(
            QStringLiteral("The price of %1 is not known, so this chat's %2 cap cannot be kept; "
                           "enter its price, choose another model, or turn the cap off.")
                .arg(model, formatUsd(*m_cap)));
    }
    const PicoUsd worst = reserveCost(*quote.card, input_tokens_bound, output_cap_tokens);
    const QString refusal = m_spend.reserve(worst);
    if (!refusal.isEmpty()) {
        return std::unexpected(refusal);
    }
    return Reservation{.amount = worst, .counted = true};
}

void ChatSpendLedger::settle(const Reservation& reservation, std::optional<PicoUsd> cost) {
    if (!reservation.counted) {
        return;
    }
    const QMutexLocker locker(&m_mutex);
    m_spend.settle(cost, reservation.amount);
}

void ChatSpendLedger::noteContextTokens(qint64 tokens) {
    const QMutexLocker locker(&m_mutex);
    m_context_tokens = std::max<qint64>(tokens, 0);
}

qint64 ChatSpendLedger::contextTokens() const {
    const QMutexLocker locker(&m_mutex);
    return m_context_tokens;
}

void ChatSpendLedger::startChat(PicoUsd settled) {
    const QMutexLocker locker(&m_mutex);
    m_spend.restore(settled, 0);
    m_context_tokens = 0;
    ++m_chat;
}

std::uint64_t ChatSpendLedger::chatGeneration() const {
    const QMutexLocker locker(&m_mutex);
    return m_chat;
}

qint64 chatInputTokensBound(const std::optional<ChatInputPoint>& last,
                            const ChatInputRequest& request) {
    const qint64 bytes = std::max<qint64>(request.body_bytes, 0);
    // A token is at least a byte: the bound wherever no count of this conversation is known.
    const qint64 byte_bound =
        bytes + (request.chained ? std::max<qint64>(request.chained_context_tokens, 0) : 0);
    if (!last.has_value() || last->input_tokens <= 0 || last->chat != request.chat ||
        last->vendor_id != request.vendor_id || last->model != request.model) {
        return byte_bound;
    }
    const auto tokens_for = [](qint64 added) {
        return ((added + kChatInputBytesPerToken - 1) / kChatInputBytesPerToken) +
               kChatInputFramingTokens;
    };
    if (request.chained) {
        // The vendor reads the chain: all the last request read and wrote, then this body.
        return std::min(byte_bound,
                        last->input_tokens + std::max<qint64>(last->output_tokens, 0) +
                            tokens_for(bytes));
    }
    if (bytes < last->body_bytes) {
        return byte_bound;  // not the last request grown: no count of it is known
    }
    return std::min(byte_bound, last->input_tokens + tokens_for(bytes - last->body_bytes));
}

std::optional<ChatInputPoint> ChatInputBaseline::last() const {
    const QMutexLocker locker(&m_mutex);
    return m_last;
}

void ChatInputBaseline::record(const ChatInputPoint& point) {
    const QMutexLocker locker(&m_mutex);
    m_last = point;
}

void ChatInputBaseline::forget() {
    const QMutexLocker locker(&m_mutex);
    m_last.reset();
}

PicoUsd ChatSpendLedger::settled() const {
    const QMutexLocker locker(&m_mutex);
    return m_spend.settled();
}

PicoUsd ChatSpendLedger::uncertain() const {
    const QMutexLocker locker(&m_mutex);
    return m_spend.uncertain();
}

PicoUsd ChatSpendLedger::pending() const {
    const QMutexLocker locker(&m_mutex);
    return m_spend.pending();
}

}  // namespace sak::ai
