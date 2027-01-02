// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file eliding_status_bar.h
/// @brief A status bar whose timed message is shortened in its middle when it does not fit, with
///        the whole message in the bar's tooltip.
///
/// QStatusBar draws a timed message from its left edge up to its first permanent widget and cuts
/// whatever is left over: Reset Network's result ended "settings from before the reset saved to
/// C:\SA" at 1280 px, the folder it named lost. A message here keeps its beginning, which says
/// what happened, and its end, which is usually the file or folder it names, with an ellipsis
/// between them. The message itself (currentMessage(), messageChanged) is unchanged.

#include "sak/style_constants.h"
#include "sak/widget_helpers.h"

#include <QEvent>
#include <QPainter>
#include <QPaintEvent>
#include <QSizeGrip>
#include <QStatusBar>
#include <QStyle>
#include <QStyleOption>

namespace sak {

class ElidingStatusBar final : public QStatusBar {
public:
    explicit ElidingStatusBar(QWidget* parent = nullptr) : QStatusBar(parent) {
        connect(this, &QStatusBar::messageChanged, this, [this] { updateToolTip(); });
    }

    /// The message as drawn: the whole message when it fits, else its middle shortened.
    [[nodiscard]] QString displayedMessage() const {
        const QString message = currentMessage();
        return fontMetrics().elidedText(message, Qt::ElideMiddle, messageRect().width());
    }

    /// The room a timed message has: from the left edge up to the first permanent widget shown
    /// beside it, as QStatusBar measures it.
    [[nodiscard]] QRect messageRect() const {
        // Where the text of the panel's own status starts: QStatusBar puts its first widget at 2,
        // and the strip has kMarginTight inside. The text stays put when a message replaces it.
        constexpr int kLeftMargin = ui::kMarginTiny + ui::kMarginTight;
        constexpr int kRightMargin = 12;
        constexpr int kGapBeforeWidget = 2;
        int right = width() - kRightMargin;
        for (const QObject* child : children()) {
            const auto* widget = qobject_cast<const QWidget*>(child);
            // While a timed message shows, QStatusBar hides every widget that is not permanent,
            // so the ones still visible are the permanent ones (and the size grip).
            if (widget != nullptr && widget->isVisible() && !widget->isWindow()) {
                right = qMin(right, widget->x() - kGapBeforeWidget);
            }
        }
        return {kLeftMargin, 0, qMax(0, right - kLeftMargin), height()};
    }

protected:
    void paintEvent(QPaintEvent* event) override {
        if (currentMessage().isEmpty()) {
            QStatusBar::paintEvent(event);
            return;
        }
        QPainter painter(this);
        QStyleOption panel;
        panel.initFrom(this);
        style()->drawPrimitive(QStyle::PE_PanelStatusBar, &panel, &painter, this);
        for (const QObject* child : children()) {
            const auto* widget = qobject_cast<const QWidget*>(child);
            if (widget == nullptr || !widget->isVisible() || widget->isWindow() ||
                qobject_cast<const QSizeGrip*>(widget) != nullptr) {
                continue;
            }
            // QStatusBar frames each widget a little outside its geometry.
            constexpr int kFrameX = 2;
            constexpr int kFrameY = 1;
            QStyleOption frame;
            frame.rect = widget->geometry().adjusted(-kFrameX, -kFrameY, kFrameX, kFrameY);
            frame.palette = palette();
            frame.state = QStyle::State_None;
            style()->drawPrimitive(QStyle::PE_FrameStatusBarItem, &frame, &painter, widget);
        }
        painter.setPen(palette().windowText().color());
        // QPainter takes the alignment and the text flags as one int; they are combined unsigned.
        constexpr auto kMessageFlags = static_cast<int>(static_cast<unsigned>(Qt::AlignLeading) |
                                                        static_cast<unsigned>(Qt::AlignVCenter) |
                                                        static_cast<unsigned>(Qt::TextSingleLine));
        painter.drawText(messageRect(), kMessageFlags, displayedMessage());
    }

    void resizeEvent(QResizeEvent* event) override {
        QStatusBar::resizeEvent(event);
        updateToolTip();
    }

private:
    void updateToolTip() {
        const QString message = currentMessage();
        setToolTip(displayedMessage() == message ? QString() : ui::asLiteralRichText(message));
    }
};

}  // namespace sak
