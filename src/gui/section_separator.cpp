// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file section_separator.cpp
/// @brief Section headers and 1 px separator lines for sidebars, lists and pages.

#include "sak/section_separator.h"

#include "sak/color_constants.h"
#include "sak/style_constants.h"

#include <QApplication>
#include <QBoxLayout>
#include <QFontMetrics>
#include <QListWidget>
#include <QListWidgetItem>
#include <QPainter>
#include <QPaintEvent>
#include <QStyle>
#include <QWidget>

#include <algorithm>

namespace sak::ui {

namespace {

/// The line paints itself in the border color: the theme's style sheet gives every QFrame a
/// transparent background, which would hide a frame or a filled background role.
class SeparatorLine final : public QWidget {
public:
    SeparatorLine(QWidget* parent, Qt::Orientation orientation) : QWidget(parent) {
        setObjectName(QStringLiteral("sakSeparatorLine"));
        if (orientation == Qt::Horizontal) {
            setFixedHeight(kUiSeparatorWidth);
            setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        } else {
            setFixedWidth(kUiSeparatorWidth);
            // As tall as its row, and no reason for the row to grow: Expanding made the bar that
            // holds it ask for the page's spare height.
            setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
        }
    }

protected:
    void paintEvent(QPaintEvent* /*event*/) override {
        QPainter painter(this);
        painter.fillRect(rect(), themedColor(kColorBorderDefault));
    }
};

/// A header's title: muted, so the places under it read first.
QColor sectionHeaderColor() {
    return themedColor(kColorTextMuted);
}

SectionRowKind rowKind(const QModelIndex& index) {
    return static_cast<SectionRowKind>(index.data(kSectionRowKindRole).toInt());
}

}  // namespace

QWidget* makeSeparatorLine(QWidget* parent, const Qt::Orientation orientation) {
    return new SeparatorLine(parent, orientation);
}

QWidget* addSeparatorLine(QBoxLayout* layout) {
    QWidget* line = makeSeparatorLine(layout->parentWidget(), Qt::Horizontal);
    layout->addWidget(line);
    return line;
}

QFont sectionHeaderFont(const QFont& list_font) {
    QFont font = list_font;
    font.setPointSize(kSectionHeaderFontSize);
    font.setWeight(QFont::DemiBold);
    return font;
}

SectionedListDelegate::SectionedListDelegate(const int item_row_height,
                                             const int header_indent,
                                             QObject* parent)
    : QStyledItemDelegate(parent)
    , m_item_row_height(item_row_height)
    , m_header_indent(header_indent) {}

int SectionedListDelegate::headerRowHeight(const QFont& list_font) {
    // Every header is this tall, the first one too (it only leaves its line out), so all header
    // rows are one height.
    return kSectionSeparatorSpaceAbove + kUiSeparatorWidth + kSectionHeaderSpaceAbove +
           QFontMetrics(sectionHeaderFont(list_font)).height() + kSectionHeaderSpaceBelow;
}

QSize SectionedListDelegate::sizeHint(const QStyleOptionViewItem& option,
                                      const QModelIndex& index) const {
    QSize size = QStyledItemDelegate::sizeHint(option, index);
    if (rowKind(index) == SectionRowKind::Header) {
        size.setHeight(headerRowHeight(option.font));
        return size;
    }
    const QString badge = index.data(kSectionRowBadgeRole).toString();
    if (!badge.isEmpty()) {
        QFont badge_font = option.font;
        badge_font.setPointSize(kSectionBadgeFontSize);
        size.rwidth() += kSectionBadgeGap + QFontMetrics(badge_font).horizontalAdvance(badge);
    }
    size.setHeight(m_item_row_height);
    return size;
}

void SectionedListDelegate::paint(QPainter* painter,
                                  const QStyleOptionViewItem& option,
                                  const QModelIndex& index) const {
    QStyleOptionViewItem opt = option;
    initStyleOption(&opt, index);
    if (rowKind(index) == SectionRowKind::Header) {
        if (index.data(kSectionRowSeparatorAboveRole).toBool()) {
            // The full row width, which in a list is the width of its viewport.
            painter->fillRect(QRect(opt.rect.left(),
                                    opt.rect.top() + kSectionSeparatorSpaceAbove,
                                    opt.rect.width(),
                                    kUiSeparatorWidth),
                              themedColor(kColorBorderDefault));
        }
        paintHeader(painter, opt);
        return;
    }
    paintItem(painter, opt, index.data(kSectionRowBadgeRole).toString());
}

void SectionedListDelegate::paintHeader(QPainter* painter,
                                        const QStyleOptionViewItem& option) const {
    // No hover or selection paint: a header is a title, not a place to go.
    const QFont font = sectionHeaderFont(option.font);
    const QFontMetrics metrics(font);
    const int top = option.rect.top() + kSectionSeparatorSpaceAbove + kUiSeparatorWidth +
                    kSectionHeaderSpaceAbove;
    const QRect text_rect(option.rect.left() + m_header_indent,
                          top,
                          std::max(0, option.rect.width() - m_header_indent),
                          metrics.height());
    painter->save();
    painter->setFont(font);
    painter->setPen(sectionHeaderColor());
    painter->drawText(text_rect,
                      Qt::AlignLeft | Qt::AlignVCenter,
                      metrics.elidedText(option.text, Qt::ElideRight, text_rect.width()));
    painter->restore();
}

void SectionedListDelegate::paintItem(QPainter* painter,
                                      const QStyleOptionViewItem& option,
                                      const QString& badge) const {
    const QWidget* widget = option.widget;
    const QStyle* style = widget != nullptr ? widget->style() : QApplication::style();
    if (badge.isEmpty() || option.text.isEmpty()) {
        style->drawControl(QStyle::CE_ItemViewItem, &option, painter, widget);
        return;
    }
    // The label gives way to the badge: it is elided short of the badge's width, and the style
    // draws the row (hover, selection, icon, label) as for any other item.
    QFont badge_font = option.font;
    badge_font.setPointSize(kSectionBadgeFontSize);
    const QFontMetrics badge_metrics(badge_font);
    const int badge_width = badge_metrics.horizontalAdvance(badge);
    const QRect text_rect = style->subElementRect(QStyle::SE_ItemViewItemText, &option, widget);
    QStyleOptionViewItem opt = option;
    opt.text = option.fontMetrics.elidedText(
        option.text,
        Qt::ElideRight,
        std::max(0, text_rect.width() - badge_width - kSectionBadgeGap));
    style->drawControl(QStyle::CE_ItemViewItem, &opt, painter, widget);
    painter->save();
    painter->setFont(badge_font);
    painter->setPen(themedColor(kColorTextMuted));
    painter->drawText(QRect(text_rect.right() - badge_width + 1,
                            text_rect.top(),
                            badge_width,
                            text_rect.height()),
                      Qt::AlignRight | Qt::AlignVCenter,
                      badge);
    painter->restore();
}

void useSectionedRows(QListWidget* list, const int item_row_height, const int header_indent) {
    // Headers and items differ in height, which uniform item sizes would flatten to the first
    // row's.
    list->setUniformItemSizes(false);
    list->setItemDelegate(new SectionedListDelegate(item_row_height, header_indent, list));
}

QListWidgetItem* addSectionHeader(QListWidget* list, const QString& text) {
    const bool follows_a_section = list->count() > 0;
    auto* item = new QListWidgetItem(text, list);
    item->setData(kSectionRowKindRole, static_cast<int>(SectionRowKind::Header));
    item->setData(kSectionRowSeparatorAboveRole, follows_a_section);
    item->setFlags(Qt::NoItemFlags);
    item->setToolTip(text);
    return item;
}

bool isSectionHeader(const QListWidgetItem* item) {
    return item != nullptr &&
           static_cast<SectionRowKind>(item->data(kSectionRowKindRole).toInt()) ==
               SectionRowKind::Header;
}

}  // namespace sak::ui
