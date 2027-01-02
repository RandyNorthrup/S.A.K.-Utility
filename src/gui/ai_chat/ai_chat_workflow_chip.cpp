// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai_chat/ai_chat_workflow_chip.h"

#include "sak/combo_add_entry.h"
#include "sak/panel_chrome.h"
#include "sak/style_constants.h"

#include <QComboBox>
#include <QEvent>
#include <QKeyEvent>
#include <QPushButton>
#include <QSignalBlocker>
#include <QWidget>

#include <functional>
#include <utility>

namespace sak::ai {

namespace {

/// The picker reads the catalog again each time it opens, so a workflow deleted or added in the
/// Workflows tab since is never offered stale.
class CatalogPicker final : public QComboBox {
public:
    CatalogPicker(QWidget* parent, std::function<void()> before_popup)
        : QComboBox(parent), m_before_popup(std::move(before_popup)) {}

    void showPopup() override {
        m_before_popup();
        QComboBox::showPopup();
    }

private:
    std::function<void()> m_before_popup;
};

}  // namespace

AiChatWorkflowChip::AiChatWorkflowChip(QWidget* view, AiChatWorkflowCatalogSource catalog)
    : QObject(view)
    , m_catalog(std::move(catalog))
    , m_picker(new CatalogPicker(view, [this] { refreshCatalog(); }))
    , m_chip(new QPushButton(view))
    , m_remove(new QPushButton(tr("Remove"), view)) {
    m_picker->setAccessibleName(tr("Attach a workflow"));
    m_picker->setToolTip(tr("Attach a workflow from the Workflows tab to your next message"));
    m_picker->setPlaceholderText(tr("Workflow..."));
    m_picker->setFocusPolicy(Qt::StrongFocus);
    // D-C24: the Add action is the drop-down's top entry. It only opens the Workflows tab's
    // import and create; it never attaches anything.
    ui::ComboAddEntry::install(m_picker, tr("+ Add workflow..."), [this] {
        Q_EMIT addWorkflowRequested();
    });
    m_chip->setToolTip(tr("Attached to your next message. Press Delete to remove it."));
    m_chip->setStyleSheet(ui::kSecondaryButtonStyle);
    m_chip->setFocusPolicy(Qt::StrongFocus);
    m_chip->installEventFilter(this);
    m_remove->setAccessibleName(tr("Remove the attached workflow"));
    m_remove->setToolTip(tr("Take the workflow off your next message"));
    m_remove->setStyleSheet(ui::kSecondaryButtonStyle);
    m_remove->setFocusPolicy(Qt::StrongFocus);
    PanelChrome* chrome = PanelChrome::of(view);
    // The view's one footer row, by the route the report actions take (no container of its own):
    // another native control can join the row the same way.
    chrome->addFooterWidget(m_picker, FooterRole::Action);
    chrome->addFooterWidget(m_chip, FooterRole::Action);
    chrome->addFooterWidget(m_remove, FooterRole::Action);
    // Tab reaches the picker, then the chip, then its Remove button.
    QWidget::setTabOrder(m_picker, m_chip);
    QWidget::setTabOrder(m_chip, m_remove);
    // activated: the user's own pick only, never a refill choosing its first row.
    connect(m_picker, &QComboBox::activated, this, &AiChatWorkflowChip::onPicked);
    connect(m_remove, &QPushButton::clicked, this, &AiChatWorkflowChip::removeRequested);
    refreshCatalog();
    showAttached(std::nullopt);
}

void AiChatWorkflowChip::showAttached(const std::optional<AiChatWorkflowEntry>& entry) {
    m_shown_flow_id.clear();
    if (entry.has_value()) {
        m_shown_flow_id = entry->flow_id;
        m_chip->setText(entry->name);
        m_chip->setAccessibleName(tr("Attached workflow: %1").arg(entry->name));
    }
    m_chip->setVisible(!m_shown_flow_id.isEmpty());
    m_remove->setVisible(!m_shown_flow_id.isEmpty());
}

void AiChatWorkflowChip::refreshCatalog() {
    // Refilling the list is not the user's pick.
    const QSignalBlocker blocker(m_picker);
    m_picker->clear();
    const QList<AiChatWorkflowEntry> entries = m_catalog ? m_catalog()
                                                         : QList<AiChatWorkflowEntry>{};
    for (const AiChatWorkflowEntry& entry : entries) {
        m_picker->addItem(entry.name, entry.flow_id);
    }
    m_picker->setCurrentIndex(-1);
}

bool AiChatWorkflowChip::eventFilter(QObject* watched, QEvent* event) {
    if (watched == m_chip && event->type() == QEvent::KeyPress) {
        const auto* key = dynamic_cast<const QKeyEvent*>(event);
        if (key != nullptr && (key->key() == Qt::Key_Delete || key->key() == Qt::Key_Backspace)) {
            Q_EMIT removeRequested();
            return true;
        }
    }
    return QObject::eventFilter(watched, event);
}

void AiChatWorkflowChip::onPicked(int index) {
    const ui::ComboAddEntry* actions = ui::ComboAddEntry::of(m_picker);
    if (actions != nullptr && actions->isActionRow(index)) {
        return;  // "+ Add workflow..." runs its own action
    }
    const QString flow_id = m_picker->itemData(index).toString();
    // Back to the placeholder: the picker is a list to pick from, not a setting it keeps.
    m_picker->setCurrentIndex(-1);
    if (!flow_id.isEmpty()) {
        Q_EMIT attachRequested(flow_id);
    }
}

}  // namespace sak::ai
