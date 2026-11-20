// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai_chat/ai_chat_gpu_setting.h"

#include <QDialog>

#include <functional>

class QCheckBox;
class QDialogButtonBox;
class QLabel;
class QSpinBox;
class QVBoxLayout;

/// @file ai_chat_settings_dialog.h
/// @brief The chat's settings dialog, opened from the chat page's settings gear: the GPU setting
/// (AiChatGpuSetting, reused as is) and how long the chat waits on an unanswered question before
/// it moves the question to open questions (questions.deferAfterSeconds: 0 never moves it, else
/// kAiQuestionDeferMinSeconds..kAiQuestionDeferMaxSeconds). Nothing is written while the dialog
/// is open: OK writes both values through their stores once, and Cancel or closing writes nothing.

namespace sak::ai {

class AiChatSettingsDialog final : public QDialog {
    Q_OBJECT

public:
    /// Where questions.deferAfterSeconds is kept, in seconds (0 = never).
    struct DeferStore {
        std::function<int()> read;
        std::function<void(int)> write;
    };

    /// The app folder's settings, the one place the setting is kept: read is
    /// aiQuestionDeferSecondsSetting() (clamped, the default for a value that is not a number) and
    /// write is aiStoreQuestionDeferSeconds() (clamped), the same functions the chat's question
    /// registry reads through the session factory.
    [[nodiscard]] static DeferStore configDeferStore();

    /// Both stores must have read and write; the caller passes them explicitly.
    AiChatSettingsDialog(AiChatGpuSetting::Store gpu_store,
                         DeferStore defer_store,
                         QWidget* parent = nullptr);

    [[nodiscard]] AiChatGpuSetting* gpuSetting() const { return m_gpu; }
    [[nodiscard]] QCheckBox* deferCheckBox() const { return m_defer_check; }
    [[nodiscard]] QSpinBox* deferSpinBox() const { return m_defer_spin; }
    [[nodiscard]] QLabel* deferNote() const { return m_defer_note; }
    [[nodiscard]] QDialogButtonBox* buttonBox() const { return m_buttons; }

    /// The value OK writes: kAiQuestionDeferNeverSeconds when moving is off, else the seconds
    /// shown, which the spin box keeps within kAiQuestionDeferMinSeconds..MaxSeconds.
    [[nodiscard]] int deferSeconds() const;

    /// Writes both settings through their stores, then closes the dialog as accepted.
    void accept() override;

private:
    void buildDeferRow(QVBoxLayout* layout);
    void showStoredDefer();
    void enableDeferWait(bool enabled);

    AiChatGpuSetting::Store m_gpu_store;
    DeferStore m_defer_store;
    AiChatGpuSetting* m_gpu{nullptr};
    QCheckBox* m_defer_check{nullptr};
    QLabel* m_defer_wait_label{nullptr};
    QSpinBox* m_defer_spin{nullptr};
    QLabel* m_defer_note{nullptr};
    QDialogButtonBox* m_buttons{nullptr};
};

}  // namespace sak::ai
