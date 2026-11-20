// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/tools/ai_tool_family_handler.h"

#include <QByteArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <expected>
#include <functional>

/// @file ai_screenshot_tool_handler.h
/// @brief take_screenshot, headless: one capture of the primary screen written into the call's
/// own chat artifacts (screenshots/) as a PNG. The capture itself is a GUI-thread job (QScreen
/// and QPixmap are GUI-affine), so the family takes it through a ScreenGrab its owner supplies
/// and never marshals to the GUI thread itself: execute() runs on a worker and calls the grab
/// there, and the owner's grab gets the capture done on the GUI thread
/// (sak::grabPrimaryScreenPng is the app's capture).

namespace sak::ai {

class AiScreenshotToolHandler final : public IAiToolFamilyHandler {
public:
    /// One capture of the screen, already encoded.
    struct ScreenCapture {
        QByteArray png;
        int width{0};
        int height{0};
    };
    /// Captures the primary screen; the error says why it could not. Called on the call's
    /// worker thread, so it must be safe to call there.
    using ScreenGrab = std::function<std::expected<ScreenCapture, QString>()>;

    /// @p grab may be empty: every capture is then refused.
    explicit AiScreenshotToolHandler(ScreenGrab grab);

    [[nodiscard]] QStringList toolNames() const override;
    [[nodiscard]] AiToolCallRequest policyRequest(const QString& tool_name,
                                                  const QJsonObject& arguments) const override;
    void prepare(const QString& tool_name,
                 const QJsonObject& arguments,
                 const AiToolCallContext& context,
                 AiToolPreparation* preparation) const override;
    [[nodiscard]] QJsonObject execute(const QString& tool_name,
                                      const AiToolCallContext& context,
                                      const QJsonObject& arguments,
                                      const AiToolPolicyDecision& decision) const override;

    /// Captures the screen into the call's chat and returns the tool's result: the file's path,
    /// the capture's size and @p reason. The written file is reported through @p context.
    [[nodiscard]] QJsonObject capture(const AiToolCallContext& context,
                                      const QString& reason) const;

private:
    ScreenGrab m_grab;
};

}  // namespace sak::ai
