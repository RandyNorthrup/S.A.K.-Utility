// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file ai_vendor_fixture.h
/// @brief Recorded vendor captures (tests/fixtures/ai_vendors) replayed through a model wire.
///
/// The fixtures are in the plan-6 schema (docs/AI_PROVIDERS_AND_SIGN_IN_PLAN.md 6): {provider,
/// step, capturedAt, billed, request {headers, body}, response {status, headers, events[] |
/// body}}. A stream's events are written back as the bytes a server sends ("event:" where the
/// capture names one, "data:" with the compact JSON or the raw text such as [DONE]) and fed to the
/// SSE decoder in small chunks, then to the wire's assembler, so a replay runs the path the
/// transport runs. Ollama's captures hold the raw newline-delimited JSON body as one string, which
/// replayJsonLines() feeds through JsonLinesDecoder the same way. A test that includes this defines
/// SAK_AI_VENDOR_FIXTURE_DIR.

#pragma once

#include "sak/ai/ai_model_vendor.h"
#include "sak/ai/ai_model_wire.h"
#include "sak/ai/ai_models_dev_catalogue.h"
#include "sak/ai/ai_sse_decoder.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <expected>

namespace sak::test {

inline constexpr qsizetype kVendorReplayChunkBytes = 97;

/// tests/fixtures/ai_vendors/<vendor>/<step>.json; empty when it cannot be read.
[[nodiscard]] inline QJsonObject vendorCapture(const QString& vendor, const QString& step) {
    QFile file(QString::fromUtf8(SAK_AI_VENDOR_FIXTURE_DIR) + QLatin1Char('/') + vendor +
               QLatin1Char('/') + step + QStringLiteral(".json"));
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QJsonDocument::fromJson(file.readAll()).object();
}

[[nodiscard]] inline QJsonObject captureResponse(const QJsonObject& capture) {
    return capture.value(QStringLiteral("response")).toObject();
}

[[nodiscard]] inline QJsonArray captureEvents(const QJsonObject& capture) {
    return captureResponse(capture).value(QStringLiteral("events")).toArray();
}

/// A whole (non-streamed) body as the server sent it, compact; a body recorded as text (Ollama's)
/// is that text.
[[nodiscard]] inline QByteArray captureBody(const QJsonObject& capture) {
    const QJsonValue body = captureResponse(capture).value(QStringLiteral("body"));
    if (body.isString()) {
        return body.toString().toUtf8();
    }
    if (body.isArray()) {
        return QJsonDocument(body.toArray()).toJson(QJsonDocument::Compact);
    }
    return QJsonDocument(body.toObject()).toJson(QJsonDocument::Compact);
}

/// The bytes a server sends for @p events.
[[nodiscard]] inline QByteArray captureStreamBytes(const QJsonArray& events) {
    QByteArray bytes;
    for (const QJsonValue& value : events) {
        const QJsonObject event = value.toObject();
        const QString name = event.value(QStringLiteral("event")).toString();
        if (!name.isEmpty()) {
            bytes += "event: " + name.toUtf8() + "\n";
        }
        const QJsonValue data = event.value(QStringLiteral("data"));
        bytes += "data: ";
        bytes += data.isString() ? data.toString().toUtf8()
                                 : QJsonDocument(data.toObject()).toJson(QJsonDocument::Compact);
        bytes += "\n\n";
    }
    return bytes;
}

struct WireReplay {
    std::expected<sak::ai::OpenAIResponseResult, QString> result{std::unexpected(QString())};
    QStringList deltas;
};

/// Feeds @p bytes through @p decoder (SseDecoder or JsonLinesDecoder) and @p wire's assembler,
/// a few bytes at a time. @p accept_output_limited opts the assembler in to a reply cut short at
/// its output limit (the turn engine's continuation); every other caller leaves it off.
template <typename Decoder>
[[nodiscard]] inline WireReplay replayFramed(const sak::ai::IModelWire& wire,
                                             const QByteArray& bytes,
                                             Decoder decoder,
                                             bool accept_output_limited = false) {
    auto assembler = wire.streamAssembler();
    assembler->acceptOutputLimited(accept_output_limited);
    WireReplay out;
    QVector<sak::ai::SseEvent> events;
    for (qsizetype at = 0; at < bytes.size(); at += kVendorReplayChunkBytes) {
        const qsizetype length = qMin(kVendorReplayChunkBytes, bytes.size() - at);
        if (!decoder.feed(QByteArrayView(bytes).sliced(at, length), &events)) {
            out.result = std::unexpected(QStringLiteral("decoder refused"));
            return out;
        }
    }
    if (!decoder.finish(&events)) {
        out.result = std::unexpected(QStringLiteral("decoder refused at the end"));
        return out;
    }
    for (const sak::ai::SseEvent& event : events) {
        if (auto fed = assembler->feed(event, &out.deltas); !fed) {
            out.result = std::unexpected(fed.error());
            return out;
        }
    }
    out.result = assembler->finish();
    return out;
}

/// Feeds @p bytes through the SSE decoder and @p wire's assembler, a few bytes at a time.
[[nodiscard]] inline WireReplay replayStream(const sak::ai::IModelWire& wire,
                                             const QByteArray& bytes,
                                             bool accept_output_limited = false) {
    return replayFramed(wire, bytes, sak::ai::SseDecoder(), accept_output_limited);
}

/// Feeds newline-delimited JSON @p bytes through JsonLinesDecoder and @p wire's assembler.
[[nodiscard]] inline WireReplay replayJsonLines(const sak::ai::IModelWire& wire,
                                                const QByteArray& bytes,
                                                bool accept_output_limited = false) {
    return replayFramed(wire, bytes, sak::ai::JsonLinesDecoder(), accept_output_limited);
}

/// The built-in catalogue (resources/ai.qrc, which the test links) with @p vendor_id reached at
/// @p origin as a loopback server, for ModelClient tests against a scripted server. Its rows get
/// the vendored models.dev snapshot's facts and prices, as the built-in catalogue's do.
[[nodiscard]] inline std::expected<sak::ai::ModelVendorRegistry, QString> catalogueWithVendorAt(
    const QString& vendor_id, const QString& origin) {
    QFile file(QStringLiteral(":/ai/model_vendors.json"));
    if (!file.open(QIODevice::ReadOnly)) {
        return std::unexpected(QStringLiteral("TEST: no catalogue"));
    }
    QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();
    QJsonArray vendors = root.value(QStringLiteral("vendors")).toArray();
    for (qsizetype index = 0; index < vendors.size(); ++index) {
        QJsonObject row = vendors.at(index).toObject();
        if (row.value(QStringLiteral("id")).toString() == vendor_id) {
            row.insert(QStringLiteral("origin"),
                       QJsonObject{{QStringLiteral("kind"), QStringLiteral("loopback")},
                                   {QStringLiteral("default_url"), origin}});
            vendors.replace(index, row);
        }
    }
    root.insert(QStringLiteral("vendors"), vendors);
    const auto& models_dev = sak::ai::builtinModelsDevSnapshot();
    if (!models_dev) {
        return std::unexpected(models_dev.error());
    }
    return sak::ai::ModelVendorRegistry::fromJson(QJsonDocument(root).toJson(), &*models_dev);
}

/// The capture @p step of @p vendor, streamed through @p wire.
[[nodiscard]] inline WireReplay replayCapture(const sak::ai::IModelWire& wire,
                                              const QString& vendor,
                                              const QString& step) {
    return replayStream(wire, captureStreamBytes(captureEvents(vendorCapture(vendor, step))));
}

}  // namespace sak::test
