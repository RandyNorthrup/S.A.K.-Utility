// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai_chat/ai_chat_gpu_setting.h"

#include "sak/config_manager.h"
#include "sak/style_constants.h"
#include "sak/web_host_policy.h"

#include <QCheckBox>
#include <QLabel>
#include <QPalette>
#include <QVBoxLayout>

#include <utility>

namespace sak::ai {

AiChatGpuSetting::Store AiChatGpuSetting::configStore() {
    return Store{
        .read = [] { return ConfigManager::instance().getWebHostPrefersGpu(); },
        .write =
            [](bool prefers_gpu) { ConfigManager::instance().setWebHostPrefersGpu(prefers_gpu); },
    };
}

AiChatGpuSetting::AiChatGpuSetting(QWidget* parent) : AiChatGpuSetting(configStore(), parent) {}

AiChatGpuSetting::AiChatGpuSetting(Store store, QWidget* parent)
    : QWidget(parent), m_store(std::move(store)) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(ui::kMarginNone, ui::kMarginNone, ui::kMarginNone, ui::kMarginNone);
    layout->setSpacing(ui::kSpacingTight);
    m_check = new QCheckBox(tr("Draw the AI chat with the graphics card"), this);
    m_check->setChecked(m_store.read && m_store.read());
    m_note = new QLabel(tr(web_host::kGpuSettingNote), this);
    m_note->setWordWrap(true);
    m_note->setTextFormat(Qt::PlainText);
    m_note->setForegroundRole(QPalette::PlaceholderText);
    m_check->setAccessibleDescription(m_note->text());
    layout->addWidget(m_check);
    layout->addWidget(m_note);
    connect(m_check, &QCheckBox::toggled, this, [this](bool on) {
        if (m_store.write) {
            m_store.write(on);
        }
    });
}

}  // namespace sak::ai
