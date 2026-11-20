// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/panel_sub_tabs.h"

#include "sak/style_constants.h"
#include "sak/widget_helpers.h"

#include <QVBoxLayout>

#include <utility>

namespace sak {

PanelSubTabs::PanelSubTabs(const QString& name, const QString& description, QWidget* parent)
    : QTabWidget(parent) {
    setAccessible(this, name, description);
    connect(this, &QTabWidget::currentChanged, this, &PanelSubTabs::buildIfPending);
}

PanelSubTabs::~PanelSubTabs() {
    blockSignals(true);
}

int PanelSubTabs::addPage(const QString& title, QWidget* page) {
    Q_ASSERT(page != nullptr);
    return addTab(page, title);
}

int PanelSubTabs::addPage(const QString& title, PageFactory build) {
    Q_ASSERT(build);
    auto* page = new QWidget(this);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(ui::kMarginNone, ui::kMarginNone, ui::kMarginNone, ui::kMarginNone);
    layout->setSpacing(ui::kSpacingNone);
    // Pending before it is added: a first page is selected as it is added, and built then.
    m_pending.insert(page, std::move(build));
    return addTab(page, title);
}

void PanelSubTabs::buildPage(int index) {
    buildIfPending(index);
}

void PanelSubTabs::buildIfPending(int index) {
    QWidget* page = widget(index);
    const auto found = m_pending.find(page);
    if (found == m_pending.end()) {
        return;
    }
    const PageFactory build = std::move(found.value());
    m_pending.erase(found);
    if (QWidget* content = build(page)) {
        page->layout()->addWidget(content);
    }
}

}  // namespace sak
