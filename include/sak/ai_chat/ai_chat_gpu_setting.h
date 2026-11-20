// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <QWidget>

#include <functional>

class QCheckBox;
class QLabel;

/// @file ai_chat_gpu_setting.h
/// @brief The chat's GPU setting (D-C29): web views draw in software by default, so nothing is
/// written outside S.A.K.'s folder; this switch lets the chat use the graphics card instead, with
/// the plain note that the graphics driver then keeps a cache file in the Windows user folder
/// (web_host::kGpuSettingNote). The value lives in the app folder's settings store
/// (ConfigManager::setWebHostPrefersGpu, never the registry), and main() reads it once at start
/// (WebHostRuntime::applyRenderPreference), so a change takes effect the next time S.A.K. starts.
/// An elevated run draws in software whatever the setting says (renderConfigFor).

namespace sak::ai {

class AiChatGpuSetting final : public QWidget {
    Q_OBJECT

public:
    /// Where the setting is kept; configStore() is the app folder's settings.
    struct Store {
        std::function<bool()> read;
        std::function<void(bool)> write;
    };
    [[nodiscard]] static Store configStore();

    explicit AiChatGpuSetting(Store store, QWidget* parent = nullptr);
    explicit AiChatGpuSetting(QWidget* parent = nullptr);

    [[nodiscard]] QCheckBox* checkBox() const { return m_check; }
    [[nodiscard]] QLabel* note() const { return m_note; }

private:
    Store m_store;
    QCheckBox* m_check{nullptr};
    QLabel* m_note{nullptr};
};

}  // namespace sak::ai
