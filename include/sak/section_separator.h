// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file section_separator.h
/// @brief Section headers and 1 px separator lines: the one way a sidebar, list or page divides
///        its sections (UI standard sections 11 and 12).

#pragma once

#include "sak/style_constants.h"

#include <QFont>
#include <QStyledItemDelegate>

#include <cstdint>

class QBoxLayout;
class QListWidget;
class QListWidgetItem;
class QWidget;

namespace sak::ui {

/// What a row of a sectioned list is, in kSectionRowKindRole. A row without the role is an item.
enum class SectionRowKind : std::uint8_t {
    Item = 0,
    Header = 1,
};

/// Roles a sectioned list's rows carry. High in the user range, clear of the roles the lists that
/// use them keep for themselves (the File Explorer sidebar's run to Qt::UserRole + 97).
inline constexpr int kSectionRowKindRole = Qt::UserRole + 120;
/// True on a header after the first: it draws the separator line above its title.
inline constexpr int kSectionRowSeparatorAboveRole = Qt::UserRole + 121;
/// An item's badge, a short muted word at the row's right end ("Read-only"). Only the exception
/// is badged; the state itself stays in the row's tooltip and accessible description.
inline constexpr int kSectionRowBadgeRole = Qt::UserRole + 122;

/// Space between the last item of a section and the separator line over the next header.
inline constexpr int kSectionSeparatorSpaceAbove = kSpacingTight;
/// Space between the separator line and the header's title, and under the title (section 11).
inline constexpr int kSectionHeaderSpaceAbove = kSpacingLarge;
inline constexpr int kSectionHeaderSpaceBelow = kSpacingSmall;
/// A header's title and an item's badge are the notes size, a step under the body text of items.
inline constexpr int kSectionHeaderFontSize = kFontSizeNote;
inline constexpr int kSectionBadgeFontSize = kFontSizeNote;
/// Space kept between an item's label and its badge.
inline constexpr int kSectionBadgeGap = kSpacingMedium;

/// A 1 px separator line in the border colour (kUiSeparatorWidth, kColorBorderDefault) that fills
/// its layout's width (Qt::Horizontal) or height (Qt::Vertical). It paints itself, so no style
/// sheet's background rule can turn it transparent.
[[nodiscard]] QWidget* makeSeparatorLine(QWidget* parent = nullptr,
                                         Qt::Orientation orientation = Qt::Horizontal);
/// Adds a horizontal separator line to @p layout and returns it.
QWidget* addSeparatorLine(QBoxLayout* layout);

/// The font a section header is drawn in: @p list_font, semibold, at kSectionHeaderFontSize.
[[nodiscard]] QFont sectionHeaderFont(const QFont& list_font);

/// Draws a sectioned list: headers small, semibold and muted, indented less than the items, with
/// space above and a separator line over every header after the first; each item's badge muted
/// at its right end. Every item row is one height and every header row another, whatever the
/// row's icon or text, so no row is taller than its neighbours.
class SectionedListDelegate : public QStyledItemDelegate {
public:
    SectionedListDelegate(int item_row_height, int header_indent, QObject* parent = nullptr);

    void paint(QPainter* painter,
               const QStyleOptionViewItem& option,
               const QModelIndex& index) const override;
    [[nodiscard]] QSize sizeHint(const QStyleOptionViewItem& option,
                                 const QModelIndex& index) const override;

    /// A header row's height in a list drawn in @p list_font.
    [[nodiscard]] static int headerRowHeight(const QFont& list_font);
    [[nodiscard]] int headerIndent() const { return m_header_indent; }

private:
    void paintHeader(QPainter* painter, const QStyleOptionViewItem& option) const;
    void paintItem(QPainter* painter,
                   const QStyleOptionViewItem& option,
                   const QString& badge) const;

    int m_item_row_height{0};
    int m_header_indent{0};
};

/// Draws @p list with a SectionedListDelegate: item rows @p item_row_height tall, header titles
/// @p header_indent from the row's left edge. Rows are sized by kind, so not uniformly.
void useSectionedRows(QListWidget* list, int item_row_height, int header_indent);

/// Appends a section header to @p list. It has no item flags, so it is neither selectable nor
/// enabled: keyboard navigation and the row painter skip it. When rows precede it, it carries
/// kSectionRowSeparatorAboveRole and draws the separator line between the two sections.
QListWidgetItem* addSectionHeader(QListWidget* list, const QString& text);

/// True for a section header row of a sectioned list.
[[nodiscard]] bool isSectionHeader(const QListWidgetItem* item);

}  // namespace sak::ui
