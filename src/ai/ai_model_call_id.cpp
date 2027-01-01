// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/ai_model_call_id.h"

#include <QLatin1StringView>
#include <QList>

#include <algorithm>

namespace sak::ai {

namespace {

constexpr std::uint32_t kFnvOffsetBasis = 0x81'1C'9D'C5U;
constexpr std::uint32_t kFnvPrime = 0x01'00'01'93U;
constexpr qsizetype kChatCallIdMaxLength = 64;
constexpr int kMistralCallIdLength = 9;
constexpr int kMistralStreamCount = 2;
constexpr std::uint32_t kBase62 = 62;
constexpr int kHexDigits = 8;
constexpr int kHexBase = 16;
constexpr QLatin1StringView kBase62Alphabet(
    "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz");

/// FNV-1a over Unicode code points, as prior research hashes a JavaScript string.
std::uint32_t fnv1a32(const QString& text, std::uint32_t seed) {
    std::uint32_t hash = seed;
    for (const char32_t code_point : text.toUcs4()) {
        hash ^= static_cast<std::uint32_t>(code_point);
        hash *= kFnvPrime;
    }
    return hash;
}

QString toHex8(std::uint32_t hash) {
    return QStringLiteral("%1").arg(hash, kHexDigits, kHexBase, QLatin1Char('0'));
}

bool isWordCharacter(QChar ch) {
    return (ch >= u'A' && ch <= u'Z') || (ch >= u'a' && ch <= u'z') || (ch >= u'0' && ch <= u'9') ||
           ch == u'_' || ch == u'-';
}

bool isAlphanumeric(QChar ch) {
    return (ch >= u'A' && ch <= u'Z') || (ch >= u'a' && ch <= u'z') || (ch >= u'0' && ch <= u'9');
}

template <typename Predicate>
bool allOf(const QString& text, Predicate predicate) {
    return std::ranges::all_of(text, predicate);
}

/// Nine base-62 digits drawn alternately from two FNV-1a streams.
QString mistralCallId(const QString& call_id) {
    std::uint32_t first = fnv1a32(call_id, kFnvOffsetBasis);
    std::uint32_t second = fnv1a32(call_id, kFnvPrime);
    QString out;
    for (int index = 0; index < kMistralCallIdLength; ++index) {
        // Even digits from the first stream, odd digits from the second.
        std::uint32_t& stream = (index % kMistralStreamCount == 0) ? first : second;
        out += kBase62Alphabet.at(static_cast<qsizetype>(stream % kBase62));
        stream /= kBase62;
    }
    return out;
}

/// Anthropic: [A-Za-z0-9_-]+ passes; otherwise every other UTF-16 unit becomes '_' and the hash
/// of the whole id is appended, so two ids that differ only in punctuation stay apart.
QString anthropicCallId(const QString& call_id) {
    if (!call_id.isEmpty() && allOf(call_id, isWordCharacter)) {
        return call_id;
    }
    QString stem = call_id;
    for (QChar& ch : stem) {
        if (!isWordCharacter(ch)) {
            ch = u'_';
        }
    }
    return stem + QLatin1Char('-') + toHex8(fnv1a32(call_id, kFnvOffsetBasis));
}

QString chatCallId(const QString& call_id) {
    if (!call_id.isEmpty() && call_id.size() <= kChatCallIdMaxLength &&
        allOf(call_id, isWordCharacter)) {
        return call_id;
    }
    return QStringLiteral("chat-") + toHex8(fnv1a32(call_id, kFnvOffsetBasis));
}

QString mistralWireCallId(const QString& call_id) {
    if (call_id.size() == kMistralCallIdLength && allOf(call_id, isAlphanumeric)) {
        return call_id;
    }
    return mistralCallId(call_id);
}

}  // namespace

QString nativeCallId(const QString& call_id, ModelCallIdFormat format) {
    switch (format) {
    case ModelCallIdFormat::Anthropic:
        return anthropicCallId(call_id);
    case ModelCallIdFormat::Chat:
        return chatCallId(call_id);
    case ModelCallIdFormat::Mistral:
        return mistralWireCallId(call_id);
    }
    return call_id;
}

}  // namespace sak::ai
