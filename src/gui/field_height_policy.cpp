// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file field_height_policy.cpp
/// @brief One height for every single-line field in the application.

#include "sak/field_height_policy.h"

#include "sak/button_label_layout.h"
#include "sak/style_constants.h"

#include <QAbstractButton>
#include <QAbstractItemView>
#include <QAbstractSpinBox>
#include <QApplication>
#include <QBoxLayout>
#include <QCalendarWidget>
#include <QComboBox>
#include <QCommandLinkButton>
#include <QDateTimeEdit>
#include <QEvent>
#include <QLayout>
#include <QLineEdit>
#include <QMargins>
#include <QPushButton>
#include <QRect>
#include <QSize>
#include <QStyle>
#include <QStyleOptionFrame>
#include <QStyleOptionSpinBox>
#include <QTabBar>
#include <QToolBar>
#include <QToolButton>
#include <QWidget>

#include <algorithm>

namespace sak::ui {

namespace {

constexpr int kNoMinimumHeight = 0;
/// Any width with room for a value and the arrows: only the left edges are read.
constexpr int kSpinBoxProbeWidthPx = 100;

bool isFieldClass(const QWidget* widget) {
    return qobject_cast<const QLineEdit*>(widget) != nullptr ||
           qobject_cast<const QComboBox*>(widget) != nullptr ||
           qobject_cast<const QAbstractSpinBox*>(widget) != nullptr;
}

/// Inside something that sizes it: a combo's or spin box's own line edit, a cell editor, the
/// calendar popup's month and year controls.
bool isSizedByItsContainer(const QWidget* widget) {
    const QWidget* parent = widget->parentWidget();
    if (qobject_cast<const QLineEdit*>(widget) != nullptr &&
        (qobject_cast<const QComboBox*>(parent) != nullptr ||
         qobject_cast<const QAbstractSpinBox*>(parent) != nullptr)) {
        return true;
    }
    for (const QWidget* ancestor = parent; ancestor != nullptr;
         ancestor = ancestor->parentWidget()) {
        if (qobject_cast<const QAbstractItemView*>(ancestor) != nullptr ||
            qobject_cast<const QCalendarWidget*>(ancestor) != nullptr) {
            return true;
        }
    }
    return false;
}

/// The calendar popup's year box: the calendar lays it out over its own year button.
bool isInACalendar(const QWidget* widget) {
    for (const QWidget* ancestor = widget->parentWidget(); ancestor != nullptr;
         ancestor = ancestor->parentWidget()) {
        if (qobject_cast<const QCalendarWidget*>(ancestor) != nullptr) {
            return true;
        }
    }
    return false;
}

/// The code gave it a height before the policy saw it (a taller readable combo, a fixed box).
bool hasOwnHeight(const QWidget* widget) {
    const bool policy_set = widget->property("sakFieldHeight").toBool();
    return !policy_set && (widget->minimumHeight() != kNoMinimumHeight ||
                           widget->maximumHeight() != QWIDGETSIZE_MAX);
}

/// The layout that holds @p widget directly, searched from @p layout down.
QLayout* layoutHolding(QLayout* layout, const QWidget* widget) {
    for (int i = 0; i < layout->count(); ++i) {
        QLayoutItem* item = layout->itemAt(i);
        if (item->widget() == widget) {
            return layout;
        }
        if (QLayout* inner = item->layout(); inner != nullptr) {
            if (QLayout* found = layoutHolding(inner, widget); found != nullptr) {
                return found;
            }
        }
    }
    return nullptr;
}

/// A horizontal box layout with a standard field among its items.
bool rowHoldsAStandardField(const QBoxLayout* row) {
    if (row == nullptr || (row->direction() != QBoxLayout::LeftToRight &&
                           row->direction() != QBoxLayout::RightToLeft)) {
        return false;
    }
    for (int i = 0; i < row->count(); ++i) {
        if (isStandardField(row->itemAt(i)->widget())) {
            return true;
        }
    }
    return false;
}

/// Draws text: a push button with text (not a command link, which lays out a title and a
/// description of its own), or a tool button with text beside its icon, text alone, or text
/// because it has no icon. Not a tool button whose text only names it, nor a tile with its text
/// under the icon.
bool showsText(const QWidget* widget) {
    if (const auto* push = qobject_cast<const QPushButton*>(widget); push != nullptr) {
        return !push->text().isEmpty() &&
               qobject_cast<const QCommandLinkButton*>(widget) == nullptr;
    }
    const auto* tool = qobject_cast<const QToolButton*>(widget);
    if (tool == nullptr || tool->text().isEmpty()) {
        return false;
    }
    const Qt::ToolButtonStyle style = tool->toolButtonStyle();
    return style == Qt::ToolButtonTextOnly || style == Qt::ToolButtonTextBesideIcon ||
           (style == Qt::ToolButtonIconOnly && tool->icon().isNull());
}

/// A tool bar or tab bar lays out its own buttons.
bool isInABarThatSizesIt(const QWidget* widget) {
    const QWidget* parent = widget->parentWidget();
    return qobject_cast<const QToolBar*>(parent) != nullptr ||
           qobject_cast<const QTabBar*>(parent) != nullptr;
}

}  // namespace

void markActionLink(QAbstractButton* button) {
    button->setProperty(kActionLinkProperty, true);
}

bool isActionLink(const QWidget* widget) {
    return widget != nullptr && widget->property(kActionLinkProperty).toBool();
}

bool isStandardTextButton(const QWidget* widget) {
    return widget != nullptr && showsText(widget) && !isActionLink(widget) &&
           !isSizedByItsContainer(widget) && !isInABarThatSizesIt(widget) && !hasOwnHeight(widget);
}

bool isFieldRowButton(const QWidget* widget) {
    const bool is_button = qobject_cast<const QPushButton*>(widget) != nullptr ||
                           qobject_cast<const QToolButton*>(widget) != nullptr;
    if (!is_button || hasOwnHeight(widget) || widget->parentWidget() == nullptr ||
        widget->parentWidget()->layout() == nullptr) {
        return false;
    }
    return rowHoldsAStandardField(
        qobject_cast<const QBoxLayout*>(layoutHolding(widget->parentWidget()->layout(), widget)));
}

namespace {

/// Both sides of a box: the border counted twice, the leftover split in two.
constexpr int kBothSides = 2;
/// Inside the theme's kCssBorderWidthDefaultPx button border (actionButtonStyle), this padding on
/// every side leaves exactly a kUiIconSmall box in the middle of the kUiFieldHeight square.
constexpr int kFieldRowIconOnlyButtonPaddingPx =
    (kUiFieldHeight - (kBothSides * kCssBorderWidthDefaultPx) - kUiIconSmall) / kBothSides;
static_assert((kUiFieldHeight - (kBothSides * kCssBorderWidthDefaultPx) - kUiIconSmall) %
                      kBothSides ==
                  0,
              "a field-row icon button's icon sits the same distance from every edge");

/// Shows only its icon: a tool button's text is not drawn in Qt::ToolButtonIconOnly.
bool showsOnlyAnIcon(const QAbstractButton* button) {
    if (button->icon().isNull()) {
        return false;
    }
    if (const auto* tool = qobject_cast<const QToolButton*>(button); tool != nullptr) {
        return tool->text().isEmpty() || tool->toolButtonStyle() == Qt::ToolButtonIconOnly;
    }
    return button->text().isEmpty();
}

/// The field height square, with the icon size the padding is worked out for. The style sheet
/// matches the property when it polishes, which it has just done: polish again so it applies.
void squareFieldRowIconButton(QAbstractButton* button) {
    button->setIconSize(QSize(kUiIconSmall, kUiIconSmall));
    button->setFixedSize(kUiFieldHeight, kUiFieldHeight);
    button->setProperty(kFieldRowIconOnlyButtonProperty, true);
    button->style()->unpolish(button);
    button->style()->polish(button);
}

}  // namespace

bool isFieldRowIconOnlyButton(const QWidget* widget) {
    const auto* button = qobject_cast<const QAbstractButton*>(widget);
    return button != nullptr && showsOnlyAnIcon(button) &&
           buttonLabelKind(button) != ButtonLabelKind::IconAndChevron && isFieldRowButton(widget);
}

QString fieldRowIconOnlyButtonStyles() {
    return propertyButtonPaddingStyle(kFieldRowIconOnlyButtonProperty,
                                      kFieldRowIconOnlyButtonPaddingPx);
}

void alignSpinBoxText(QAbstractSpinBox* box) {
    const auto* date_box = qobject_cast<const QDateTimeEdit*>(box);
    auto* edit = box->findChild<QLineEdit*>(Qt::FindDirectChildrenOnly);
    if (edit == nullptr || (date_box != nullptr && date_box->calendarPopup())) {
        return;
    }
    // Measured, not assumed: the styles differ in what they leave at the edge, and a Qt that keeps
    // the padding then needs nothing added.
    const QRect probe(0, 0, kSpinBoxProbeWidthPx, kUiFieldHeight);
    QStyleOptionSpinBox box_option;
    box_option.initFrom(box);
    box_option.rect = probe;
    box_option.buttonSymbols = box->buttonSymbols();
    box_option.subControls = QStyle::SC_All;
    const int field_left =
        box->style()
            ->subControlRect(QStyle::CC_SpinBox, &box_option, QStyle::SC_SpinBoxEditField, box)
            .left();
    QStyleOptionFrame edit_option;
    edit_option.initFrom(edit);
    edit_option.rect = probe;
    const int contents_left =
        edit->style()->subElementRect(QStyle::SE_LineEditContents, &edit_option, edit).left();
    const QMargins margins = edit->textMargins();
    edit->setTextMargins(std::max(0, kUiFieldTextInsetPx - field_left - contents_left),
                         margins.top(),
                         margins.right(),
                         margins.bottom());
}

namespace {

class FieldHeightPolicy final : public QObject {
public:
    using QObject::QObject;

    bool eventFilter(QObject* watched, QEvent* event) override {
        if (event->type() != QEvent::Polish) {
            return false;
        }
        auto* widget = qobject_cast<QWidget*>(watched);
        if (widget != nullptr &&
            (isStandardField(widget) || isFieldRowButton(widget) || isStandardTextButton(widget))) {
            widget->setProperty("sakFieldHeight", true);
            widget->setFixedHeight(kUiFieldHeight);
        }
        if (isFieldRowIconOnlyButton(widget)) {
            squareFieldRowIconButton(qobject_cast<QAbstractButton*>(widget));
        }
        if (auto* box = qobject_cast<QAbstractSpinBox*>(widget);
            box != nullptr && !isInACalendar(box)) {
            alignSpinBoxText(box);
        }
        return false;
    }
};

}  // namespace

bool isStandardField(const QWidget* widget) {
    return widget != nullptr && isFieldClass(widget) && !isSizedByItsContainer(widget) &&
           !hasOwnHeight(widget);
}

void installFieldHeightPolicy(QApplication& app) {
    app.installEventFilter(new FieldHeightPolicy(&app));
}

}  // namespace sak::ui
