// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file field_label_policy.cpp
/// @brief A field's label is dimmed while its field is.

#include "sak/field_label_policy.h"

#include <QAbstractSlider>
#include <QAbstractSpinBox>
#include <QApplication>
#include <QBoxLayout>
#include <QComboBox>
#include <QEvent>
#include <QFormLayout>
#include <QGridLayout>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QScrollBar>
#include <QWidget>

namespace sak::ui {

namespace {

/// The layout in @p root's tree that holds @p widget itself.
QLayout* layoutHolding(QLayout* root, const QWidget* widget) {
    if (root == nullptr || root->indexOf(widget) >= 0) {
        return root;
    }
    for (int index = 0; index < root->count(); ++index) {
        QLayout* found = layoutHolding(root->itemAt(index)->layout(), widget);
        if (found != nullptr) {
            return found;
        }
    }
    return nullptr;
}

/// The field @p item is, or the first one in the row it holds.
QWidget* firstFieldIn(QLayoutItem* item) {
    if (item == nullptr) {
        return nullptr;
    }
    if (isLabeledField(item->widget())) {
        return item->widget();
    }
    const QLayout* row = item->layout();
    for (int index = 0; row != nullptr && index < row->count(); ++index) {
        if (QWidget* field = firstFieldIn(row->itemAt(index)); field != nullptr) {
            return field;
        }
    }
    return nullptr;
}

QLayoutItem* itemAfter(const QGridLayout& grid, int index) {
    int row = 0;
    int column = 0;
    int row_span = 0;
    int column_span = 0;
    grid.getItemPosition(index, &row, &column, &row_span, &column_span);
    return grid.itemAtPosition(row, column + column_span);
}

/// What stands where the field of @p label would, in the layout that holds the label.
QLayoutItem* fieldPlace(const QLayout& layout, const QLabel& label) {
    const int index = layout.indexOf(&label);
    if (const auto* form = qobject_cast<const QFormLayout*>(&layout)) {
        int row = 0;
        QFormLayout::ItemRole role = QFormLayout::SpanningRole;
        form->getItemPosition(index, &row, &role);
        return role == QFormLayout::LabelRole ? form->itemAt(row, QFormLayout::FieldRole) : nullptr;
    }
    if (!label.text().endsWith(QLatin1Char(':'))) {
        return nullptr;
    }
    if (const auto* grid = qobject_cast<const QGridLayout*>(&layout)) {
        return itemAfter(*grid, index);
    }
    const auto* row = qobject_cast<const QBoxLayout*>(&layout);
    const bool across = row != nullptr && row->direction() == QBoxLayout::LeftToRight;
    return across ? row->itemAt(index + 1) : nullptr;
}

void matchField(QLabel& label, const QWidget& field) {
    const QWidget* parent = label.parentWidget();
    // With a page or a group disabled, both are; what counts is which of them is by itself.
    label.setEnabled(parent != nullptr && parent->isAncestorOf(&field) ? field.isEnabledTo(parent)
                                                                       : field.isEnabled());
}

class FieldLabelPolicy final : public QObject {
public:
    using QObject::QObject;

    bool eventFilter(QObject* watched, QEvent* event) override {
        if (event->type() == QEvent::Polish) {
            if (auto* label = qobject_cast<QLabel*>(watched)) {
                adopt(*label);
            }
        } else if (event->type() == QEvent::EnabledChange) {
            const auto* field = qobject_cast<QWidget*>(watched);
            if (isLabeledField(field)) {
                matchLabelsOf(*field);
            }
        }
        return false;
    }

private:
    static void adopt(QLabel& label) {
        QWidget* field = fieldOf(&label);
        if (!isLabeledField(field)) {
            return;
        }
        // With a buddy, an "&" in a label's text is its shortcut's mark and is not drawn.
        if (label.buddy() == nullptr && !label.text().contains(QLatin1Char('&'))) {
            label.setBuddy(field);
        }
        matchField(label, *field);
    }

    static void matchLabelsOf(const QWidget& field) {
        const QWidget* parent = field.parentWidget();
        if (parent == nullptr) {
            return;
        }
        const auto labels = parent->findChildren<QLabel*>(Qt::FindDirectChildrenOnly);
        for (QLabel* label : labels) {
            if (label->buddy() == &field) {
                matchField(*label, field);
            }
        }
    }
};

}  // namespace

bool isLabeledField(const QWidget* widget) {
    if (qobject_cast<const QLineEdit*>(widget) != nullptr) {
        const QWidget* parent = widget->parentWidget();
        return qobject_cast<const QComboBox*>(parent) == nullptr &&
               qobject_cast<const QAbstractSpinBox*>(parent) == nullptr;
    }
    return qobject_cast<const QComboBox*>(widget) != nullptr ||
           qobject_cast<const QAbstractSpinBox*>(widget) != nullptr ||
           (qobject_cast<const QAbstractSlider*>(widget) != nullptr &&
            qobject_cast<const QScrollBar*>(widget) == nullptr);
}

QWidget* fieldOf(const QLabel* label) {
    if (label == nullptr || label->buddy() != nullptr) {
        return label == nullptr ? nullptr : label->buddy();
    }
    const QWidget* parent = label->parentWidget();
    const QLayout* layout = parent == nullptr ? nullptr : layoutHolding(parent->layout(), label);
    return layout == nullptr ? nullptr : firstFieldIn(fieldPlace(*layout, *label));
}

void installFieldLabelPolicy(QApplication& app) {
    app.installEventFilter(new FieldLabelPolicy(&app));
}

}  // namespace sak::ui
