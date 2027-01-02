// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file item_view_rows.h
/// @brief One full-width row band for hover, selection and alternate rows in every item view.

#pragma once

class QAbstractItemView;
class QApplication;
class QColor;
class QModelIndex;

namespace sak::ui {

/// Dynamic property: a row view that draws each item itself, as a card or a tile with its own
/// hover and selection (File Explorer's Cards view), sets it to true and gets no band.
inline constexpr const char* kNoRowBandProperty = "sakNoRowBand";

/// Dynamic property: a pick-a-set check-box view that keeps a selection mode yet shows no
/// selection sets it to true before the view is first shown. The theme then draws its selected
/// rows as unselected ones, and the band gives them no selection fill. A pick-a-set view with no
/// use for a selection takes QAbstractItemView::NoSelection instead, so nothing selects at all;
/// one whose code uses the selection sets neither and gets the subtle band (hasSubtleSelection).
inline constexpr const char* kCheckBoxSelectionProperty = "sakCheckBoxSelection";

/// Dynamic property the band painter keeps on every view, true while hasSubtleSelection() holds
/// for it (the view is re-polished when it changes). The theme draws such a view's selected cells
/// transparent, in the view's normal text color, over the band's subtle selection shade.
inline constexpr const char* kSubtleSelectionProperty = "sakSubtleSelection";

/// Dynamic property: a view whose check boxes mirror its selection (File Explorer's item check
/// boxes: ticking a row selects it) sets it to true. A selected row there is a checked one, so it
/// keeps the theme's selection band.
inline constexpr const char* kCheckBoxesFollowSelectionProperty = "sakCheckBoxesFollowSelection";

/// True for a view the band is drawn in: a table, a tree (QTreeWidget too) or a list laid out as
/// one column of rows (list mode, top to bottom, no wrapping). Not an icon or wrapping list, whose
/// items are tiles, not a header view, not the day grid of a calendar (its rows are weeks), and
/// not a view carrying kNoRowBandProperty.
[[nodiscard]] bool hasRowBands(const QAbstractItemView* view);

/// True for a check-box view, whose check boxes are its selection (a pick-a-set list): one in
/// QAbstractItemView::NoSelection mode, or carrying kCheckBoxSelectionProperty. It shows the hover
/// band and never a selection band.
[[nodiscard]] bool isCheckBoxView(const QAbstractItemView* view);

/// True when the view's rows carry a check box the user ticks: the first row of its root that
/// is not a header (isHoverableRow) is user-checkable and has a check state, in column 0 (a
/// list's model column). ItemIsUserCheckable alone says nothing, as every QListWidgetItem,
/// QTreeWidgetItem and QTableWidgetItem has it by default; a check box is drawn only for an item
/// with a check state.
[[nodiscard]] bool hasCheckableRows(const QAbstractItemView* view);

/// True for a check-box view whose code also uses the row selection (to drive a details pane):
/// a banded view with checkable rows (hasCheckableRows) that is not a check-box view
/// (isCheckBoxView) and does not carry kCheckBoxesFollowSelectionProperty. Its selection band is
/// rowSubtleSelectionColor(), not the accent, so a selected row is not mistaken for a ticked one
/// (owner, 2026-11-20). Detected from the model, not opted into: it is followed as the model is
/// set, reset, filled or its check states change, and again whenever the view paints.
[[nodiscard]] bool hasSubtleSelection(const QAbstractItemView* view);

/// True for a row the pointer may light: enabled, and selectable or user-checkable. A section
/// header (no flags, or enabled only, as File Explorer's sidebar and group headers are) is not.
/// A row with no flags at all (a sectioned list's header, sak/section_separator.h) takes no band
/// of any kind, not even a stripe, so the separator line its delegate draws stays the only fill.
[[nodiscard]] bool isHoverableRow(const QModelIndex& row);

/// The band colors of the current theme. Hover is the theme's item hover token
/// (kColorBgPageHover, kColorDarkBgHover), the stripe is the palette's AlternateBase, and the
/// selection is itemSelectionColor(): every one opaque, so a band reads the same however the
/// cells over it are drawn. The subtle selection (hasSubtleSelection) is the hover color one
/// step stronger: as far again from the palette's Base as the hover color is (#dde5ef light,
/// #374c67 dark), a neutral shade apart from hover, from an unselected row and from the accent.
[[nodiscard]] QColor rowHoverColor();
[[nodiscard]] QColor rowStripeColor();
[[nodiscard]] QColor rowSelectionColor();
[[nodiscard]] QColor rowSubtleSelectionColor();
/// The subtle selection over a view of color @p base whose hover band is @p hover.
[[nodiscard]] QColor subtleSelectionColor(const QColor& hover, const QColor& base);

/// Installs the band for every QTableView, QTreeView and QListView in the application.
///
/// Qt draws an item view's states per cell. A table sets the hover state on the hovered cell only
/// (a tree sets it on the whole row), a selection is drawn in the cells and never reaches the empty
/// area past the last column, and an alternate row is an opaque fill under each cell. Under the
/// application style sheet those cells are drawn by QStyleSheetStyle's statically bound parent
/// style, so no QProxyStyle could change them; and a delegate per view is not one mechanism.
///
/// So at Polish of every such view a painter is put on its viewport. Before the view paints, it
/// fills each visible row's band, from the viewport's left edge to its right (a tree's
/// indentation and branch area, the cells and the empty area past the last column): the
/// alternate stripe when alternatingRowColors is on, over it the hover band on the row under the
/// pointer (hoverable rows only), and over that the selection band on every row with a selected
/// index (not in a check-box view; the subtle shade in a view with hasSubtleSelection()). The
/// theme makes the cells' alternate fill transparent and draws a selected cell in the same opaque
/// color as the band (with the normal text color in a view carrying kSubtleSelectionProperty), so
/// the band is the row's one fill. Only the rows in the area being painted are visited.
void installItemViewRows(QApplication& app);

}  // namespace sak::ui
