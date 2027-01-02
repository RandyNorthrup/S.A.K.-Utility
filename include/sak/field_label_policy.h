// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file field_label_policy.h
/// @brief A field's label is dimmed while its field is.

#pragma once

class QApplication;
class QLabel;
class QWidget;

namespace sak::ui {

/// True for a control a label names: a line edit, a combo box, a number, date or time box, or a
/// slider. Not a scroll bar, and not a line edit inside a combo or number box.
[[nodiscard]] bool isLabeledField(const QWidget* widget);

/// The field @p label names, or null: its buddy, or else the field that follows it in its own
/// layout. In a form layout that is the row's field, or the first field of a row with more in it
/// (a path and its Browse button). In a row or a grid it is the next item, and only for a label
/// that ends with a colon: another text before a field may be about something else.
[[nodiscard]] QWidget* fieldOf(const QLabel* label);

/// Installs the policy: a label is made its field's buddy when it is first polished (a screen
/// reader then names the field by it), and is disabled and enabled with the field from then on.
/// Each dialog was left to do that itself, and most did not: "Start offset:", "Donor partition:"
/// and "Key" stood bright beside gray fields (screen check, 2027-01-01).
void installFieldLabelPolicy(QApplication& app);

}  // namespace sak::ui
