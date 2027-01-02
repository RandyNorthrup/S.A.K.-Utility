// Copyright (c) 2025-2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file email_calendar_dialog.cpp
/// @brief Full-featured calendar viewer with month/week/day views

#include "sak/email_calendar_dialog.h"

#include "sak/app_paths.h"
#include "sak/busy_feedback.h"
#include "sak/email_constants.h"
#include "sak/email_ics_writer.h"
#include "sak/email_inspector_controller.h"
#include "sak/email_preview_pane.h"
#include "sak/email_safe_text_browser.h"
#include "sak/format_utils.h"
#include "sak/io_write_utils.h"
#include "sak/layout_constants.h"
#include "sak/message_box_helpers.h"
#include "sak/pst_recurrence.h"
#include "sak/style_constants.h"
#include "sak/view_empty_state.h"
#include "sak/widget_helpers.h"

#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QDate>
#include <QEvent>
#include <QFile>
#include <QFileDialog>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPaintEvent>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSet>
#include <QSplitter>
#include <QStackedWidget>
#include <QTableWidget>
#include <QTextBrowser>
#include <QTextStream>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <array>

namespace sak {

namespace {

constexpr double kCalendarDarkTintAlpha = 0.28;
constexpr double kCalendarDarkTodayAlpha = 0.18;

/// @p color at kCalendarDarkTintAlpha over the dark input surface.
QColor calendarTint(const QColor& color, double alpha = kCalendarDarkTintAlpha) {
    const QColor base(QString::fromLatin1(ui::kColorDarkBgInput));
    const auto mix = [alpha](int over, int under) {
        return qRound((alpha * over) + ((1.0 - alpha) * under));
    };
    return {mix(color.red(), base.red()),
            mix(color.green(), base.green()),
            mix(color.blue(), base.blue())};
}

/// A calendar surface for the theme in use. The light values are the calendar's own tokens; in
/// dark each has a dark surface of the same role (they were drawn white under light text).
QColor calendarFill(const char* light) {
    if (!ui::htmlUsingDarkPalette()) {
        return QColor(QString::fromLatin1(light));
    }
    if (qstrcmp(light, email::kCalColorTodayBg) == 0) {
        return calendarTint(QColor(QString::fromLatin1(ui::kColorPrimary)),
                            kCalendarDarkTodayAlpha);
    }
    if (qstrcmp(light, email::kCalColorOutsideMonthBg) == 0) {
        return QColor(QString::fromLatin1(ui::kColorDarkBgPage));
    }
    if (qstrcmp(light, email::kCalColorWeekendBg) == 0 ||
        qstrcmp(light, email::kCalColorOffHoursBg) == 0) {
        return QColor(QString::fromLatin1(ui::kColorDarkBgPanel));
    }
    if (qstrcmp(light, email::kCalColorWorkHoursBg) == 0 ||
        qstrcmp(light, ui::kColorBgWhite) == 0) {
        return QColor(QString::fromLatin1(ui::kColorDarkBgInput));
    }
    return ui::themedColor(light);
}

/// Today's day header text on today's fill, at WCAG AA in both themes. The primary blue read at
/// 3.4:1 on the light fill and 3.8:1 on the dark one (review 2, DF2); the fill marks the day.
QColor todayHeaderText() {
    return QColor(QString::fromLatin1(ui::htmlUsingDarkPalette() ? ui::kColorDarkTextPrimary
                                                                 : ui::kColorPrimaryDark));
}

}  // namespace

// ============================================================================
// Day-of-week column headers
// ============================================================================

static const std::array<QString, 7> kDayHeaders = {{QStringLiteral("Sun"),
                                                    QStringLiteral("Mon"),
                                                    QStringLiteral("Tue"),
                                                    QStringLiteral("Wed"),
                                                    QStringLiteral("Thu"),
                                                    QStringLiteral("Fri"),
                                                    QStringLiteral("Sat")}};

constexpr int kDaysPerWeek = 7;
constexpr int kMonthGridRows = 6;
constexpr int kGeometryHalfDivisor = 2;
constexpr int kTodayCircleInsetPx = 2;
constexpr int kTodayCircleCenterAdjustPx = 2;
constexpr int kDayLabelWidthExtraPx = 4;
constexpr int kHalfHourLineLightness = 130;
constexpr int kNoonHour = 12;
constexpr int kMinutesPerHour = 60;
constexpr int kTimeLabelRightPaddingPx = 4;
constexpr int kEventBarHorizontalInsetPx = 2;
constexpr int kEventBarHorizontalInsetTotalPx = 4;
constexpr int kCurrentTimeLineWidthPx = 2;
constexpr int kSelectedDayBorderWidthPx = 2;
constexpr int kEventDetailAccentBorderWidthPx = 4;
constexpr int kCellPaddingBothSidesFactor = 2;
constexpr int kBarTextLeftExtraPaddingPx = 3;
constexpr int kBarTextRightInsetPx = 2;
constexpr int kWeekViewPreferredWidth = 600;
constexpr int kWeekViewMinimumWidth = 400;
constexpr int kAllDayBarVerticalInsetPx = 2;
constexpr int kAllDayBarVerticalInsetTotalPx = 4;
constexpr int kDefaultEventDurationSec = 3600;
constexpr int kIcsSubjectFilenameMaxChars = 50;

/// The small mark on a repeating event, wherever its title is drawn. The event is drawn on its
/// first date, so this is what says there are more; the detail pane says what they are.
QString repeatMark(const CalendarEvent& evt) {
    return evt.recurrence.state == RecurrenceState::None ? QString() : QStringLiteral("\u21BB ");
}

constexpr int kHighImportanceValue = 2;
constexpr int kMonthButtonId = static_cast<int>(EmailCalendarDialog::ViewMode::Month);
constexpr int kWeekButtonId = static_cast<int>(EmailCalendarDialog::ViewMode::Week);
constexpr int kDayButtonId = static_cast<int>(EmailCalendarDialog::ViewMode::Day);
constexpr int kFirstCalendarMonth = 1;
constexpr int kLastCalendarMonth = 12;

// ============================================================================
// Event table columns for sidebar event list
// ============================================================================

enum DayListColumn {
    DayColTime = 0,
    DayColSubject,
    DayColCount
};

// ============================================================================
// Busy-status label strings
// ============================================================================

static const std::array<const char*, 4> kBusyLabels = {
    "Free", "Tentative", "Busy", "Out of Office"};

// ============================================================================
// CalendarMonthView -- custom-painted month grid
// ============================================================================

class CalendarMonthView : public QWidget {
    Q_OBJECT

public:
    explicit CalendarMonthView(QWidget* parent = nullptr) : QWidget(parent) {
        setMouseTracking(true);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    }

    void setDate(const QDate& date) {
        m_date = date;
        update();
    }

    void setEvents(const QMap<QDate, QVector<const CalendarEvent*>>& events) {
        m_events = events;
        update();
    }

    void setSelectedDate(const QDate& date) {
        m_selected_date = date;
        update();
    }

Q_SIGNALS:
    void dayClicked(const QDate& date);
    void eventClicked(uint64_t node_id);
    void eventContextMenuRequested(const QPoint& global_pos, uint64_t node_id);

protected:
    void paintEvent(QPaintEvent* /*event*/) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        m_event_rects.clear();
        drawHeader(painter);
        drawGrid(painter);
    }

    void mousePressEvent(QMouseEvent* event) override { handleClick(event->pos()); }

    void contextMenuEvent(QContextMenuEvent* event) override {
        for (const auto& hit : m_event_rects) {
            if (hit.rect.contains(event->pos())) {
                Q_EMIT eventContextMenuRequested(event->globalPos(), hit.node_id);
                return;
            }
        }
    }

private:
    void drawHeader(QPainter& painter) {
        const int col_width = width() / kDaysPerWeek;
        painter.setPen(ui::themedColor(ui::kColorTextSecondary));
        QFont header_font = font();
        header_font.setWeight(QFont::DemiBold);
        header_font.setPointSize(ui::kFontSizeBody);
        painter.setFont(header_font);
        for (int col = 0; col < kDaysPerWeek; ++col) {
            const QRect cell(col * col_width, 0, col_width, email::kCalendarDayHeaderHeight);
            painter.drawText(cell, Qt::AlignCenter, kDayHeaders[col]);
        }
    }

    void drawGrid(QPainter& painter) {
        const QDate first_of_month(m_date.year(), m_date.month(), 1);
        const int start_dow = first_of_month.dayOfWeek() % kDaysPerWeek;
        const QDate grid_start = first_of_month.addDays(-start_dow);

        const int col_width = width() / kDaysPerWeek;
        const int avail_height = height() - email::kCalendarDayHeaderHeight;
        const int row_height = avail_height / kMonthGridRows;

        for (int row = 0; row < kMonthGridRows; ++row) {
            for (int col = 0; col < kDaysPerWeek; ++col) {
                const QDate day = grid_start.addDays((row * kDaysPerWeek) + col);
                const int left = col * col_width;
                const int top = email::kCalendarDayHeaderHeight + (row * row_height);
                const QRect cell_rect(left, top, col_width, row_height);
                drawDayCell(painter, cell_rect, day);
            }
        }
    }

    void drawDayCell(QPainter& painter, const QRect& rect, const QDate& day) {
        const bool is_current_month = (day.month() == m_date.month());
        const bool is_today = (day == QDate::currentDate());
        const bool is_selected = (day == m_selected_date);
        const bool is_weekend = (day.dayOfWeek() == Qt::Saturday || day.dayOfWeek() == Qt::Sunday);

        QColor bg_color = calendarFill(ui::kColorBgWhite);
        if (!is_current_month) {
            bg_color = calendarFill(email::kCalColorOutsideMonthBg);
        } else if (is_today) {
            bg_color = calendarFill(email::kCalColorTodayBg);
        } else if (is_weekend) {
            bg_color = calendarFill(email::kCalColorWeekendBg);
        }
        painter.fillRect(rect, bg_color);

        if (is_selected) {
            painter.setPen(QPen(QColor(ui::kColorPrimary), kSelectedDayBorderWidthPx));
        } else {
            painter.setPen(ui::themedColor(ui::kColorBorderDefault));
        }
        // Outline only: today's number circle sets a fill brush, and a drawRect with it still
        // set filled every later cell solid blue.
        painter.setBrush(Qt::NoBrush);
        painter.drawRect(rect);

        drawDayNumber(painter, rect, day, is_current_month, is_today);
        drawEventBars(painter, rect, day);
    }

    void drawDayNumber(
        QPainter& painter, const QRect& rect, const QDate& day, bool is_month, bool is_today) {
        QFont num_font = font();
        num_font.setPointSize(ui::kFontSizeBody);
        num_font.setWeight(is_today ? QFont::Bold : QFont::Normal);
        painter.setFont(num_font);

        QColor text_color = ui::themedColor(ui::kColorTextBody);
        if (!is_month) {
            text_color = ui::themedColor(ui::kColorTextDisabled);
        }
        if (is_today) {
            const int circle_diam = email::kCalendarDayLabelHeight - kTodayCircleInsetPx;
            const int cx = rect.left() + email::kCalendarCellPadding +
                           (circle_diam / kGeometryHalfDivisor) + kTodayCircleCenterAdjustPx;
            const int cy = rect.top() + email::kCalendarCellPadding +
                           (circle_diam / kGeometryHalfDivisor);
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(ui::kColorPrimary));
            painter.drawEllipse(QPoint(cx, cy),
                                circle_diam / kGeometryHalfDivisor,
                                circle_diam / kGeometryHalfDivisor);
            text_color = QColor(ui::kColorButtonTextOnTone);
        }
        painter.setPen(text_color);
        const QRect label_rect(rect.left() + email::kCalendarCellPadding,
                               rect.top() + email::kCalendarCellPadding,
                               email::kCalendarDayLabelHeight + kDayLabelWidthExtraPx,
                               email::kCalendarDayLabelHeight);
        painter.drawText(label_rect, Qt::AlignCenter, QString::number(day.day()));
    }

    void drawEventBars(QPainter& painter, const QRect& rect, const QDate& day) {
        auto iter = m_events.find(day);
        if (iter == m_events.end() || iter->isEmpty()) {
            return;
        }
        const auto& events = *iter;
        const int bar_top = rect.top() + email::kCalendarDayLabelHeight +
                            email::kCalendarCellPadding;
        const int bar_left = rect.left() + email::kCalendarCellPadding;
        const int bar_width = rect.width() -
                              (kCellPaddingBothSidesFactor * email::kCalendarCellPadding);
        int max_bars = std::min(static_cast<int>(events.size()), email::kCalendarMaxVisibleBars);
        const int space_per_bar = email::kCalendarEventBarHeight + email::kCalendarBarGap;

        const bool need_more = (events.size() > email::kCalendarMaxVisibleBars);
        if (need_more && max_bars > 1) {
            --max_bars;
        }

        for (int idx = 0; idx < max_bars; ++idx) {
            const int top = bar_top + (idx * space_per_bar);
            if (top + email::kCalendarEventBarHeight > rect.bottom()) {
                break;
            }
            drawSingleBar(painter,
                          events[idx],
                          QRect(bar_left, top, bar_width, email::kCalendarEventBarHeight));
        }

        if (need_more) {
            const int more_count = static_cast<int>(events.size() - max_bars);
            drawMoreLabel(
                painter, more_count, bar_left, bar_top + (max_bars * space_per_bar), bar_width);
        }
    }

    void drawSingleBar(QPainter& painter, const CalendarEvent* evt, const QRect& bar_rect) {
        const QColor fill = EmailCalendarDialog::fillColorForStatus(evt->busy_status,
                                                                    evt->item_type);
        const QColor border = EmailCalendarDialog::borderColorForStatus(evt->busy_status,
                                                                        evt->item_type);

        QPainterPath path;
        path.addRoundedRect(QRectF(bar_rect),
                            email::kCalendarBarCornerRadius,
                            email::kCalendarBarCornerRadius);
        painter.fillPath(path, fill);

        painter.fillRect(QRect(bar_rect.left(),
                               bar_rect.top(),
                               email::kCalendarBarBorderWidth,
                               bar_rect.height()),
                         border);

        painter.setPen(ui::themedColor(ui::kColorTextBody));
        QFont bar_font = font();
        bar_font.setPointSize(ui::kFontSizeSmall);
        painter.setFont(bar_font);

        const QRect text_rect =
            bar_rect.adjusted(email::kCalendarBarBorderWidth + kBarTextLeftExtraPaddingPx,
                              0,
                              -kBarTextRightInsetPx,
                              0);
        const QString label = buildBarLabel(evt);
        const QString elided =
            painter.fontMetrics().elidedText(label, Qt::ElideRight, text_rect.width());
        painter.drawText(text_rect, Qt::AlignVCenter, elided);

        // Store hit rect for click detection
        m_event_rects.append({.rect = bar_rect, .node_id = evt->node_id});
    }

    static QString buildBarLabel(const CalendarEvent* evt) {
        return EmailCalendarDialog::eventChipLabel(*evt);
    }

    void drawMoreLabel(QPainter& painter, int count, int left, int top, int width) {
        painter.setPen(ui::themedColor(ui::kColorTextMuted));
        QFont more_font = font();
        more_font.setPointSize(ui::kFontSizeSmall);
        more_font.setItalic(true);
        painter.setFont(more_font);
        const QRect label_rect(left, top, width, email::kCalendarEventBarHeight);
        painter.drawText(label_rect, Qt::AlignVCenter, QStringLiteral("+%1 more...").arg(count));
    }

    void handleClick(const QPoint& pos) {
        // Check event bars first
        for (const auto& hit : m_event_rects) {
            if (hit.rect.contains(pos)) {
                Q_EMIT eventClicked(hit.node_id);
                return;
            }
        }
        // Fall back to day click
        const QDate clicked_day = dayAtPosition(pos);
        if (clicked_day.isValid()) {
            Q_EMIT dayClicked(clicked_day);
        }
    }

    [[nodiscard]] QDate dayAtPosition(const QPoint& pos) const {
        if (pos.y() < email::kCalendarDayHeaderHeight) {
            return {};
        }
        const int col_width = width() / kDaysPerWeek;
        const int avail_h = height() - email::kCalendarDayHeaderHeight;
        const int row_height = avail_h / kMonthGridRows;
        if (col_width <= 0 || row_height <= 0) {
            return {};
        }

        const int col = pos.x() / col_width;
        const int row = (pos.y() - email::kCalendarDayHeaderHeight) / row_height;
        if (col < 0 || col >= kDaysPerWeek || row < 0 || row >= kMonthGridRows) {
            return {};
        }

        const QDate first_of_month(m_date.year(), m_date.month(), 1);
        const int start_dow = first_of_month.dayOfWeek() % kDaysPerWeek;
        const QDate grid_start = first_of_month.addDays(-start_dow);
        return grid_start.addDays((row * kDaysPerWeek) + col);
    }

    struct HitRect {
        QRect rect;
        uint64_t node_id{};
    };

    QDate m_date = QDate::currentDate();
    QDate m_selected_date;
    QMap<QDate, QVector<const CalendarEvent*>> m_events;
    QVector<HitRect> m_event_rects;
};

// ============================================================================
// CalendarWeekDayView -- custom-painted week or day time grid
// ============================================================================

class CalendarWeekDayView : public QWidget {
    Q_OBJECT

public:
    explicit CalendarWeekDayView(bool week_mode, QWidget* parent = nullptr)
        : QWidget(parent), m_week_mode(week_mode) {
        setMouseTracking(true);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    }

    void setDate(const QDate& date) {
        m_date = date;
        update();
    }

    void setEvents(const QMap<QDate, QVector<const CalendarEvent*>>& events) {
        m_events = events;
        update();
    }

    [[nodiscard]] int totalHeight() const {
        const int hours = email::kCalendarDayEndHour - email::kCalendarDayStartHour;
        return email::kCalendarDayHeaderHeight + email::kCalendarAllDayRowHeight +
               (hours * email::kCalendarHourHeight);
    }

Q_SIGNALS:
    void dayClicked(const QDate& date);
    void eventClicked(uint64_t node_id);
    void eventContextMenuRequested(const QPoint& global_pos, uint64_t node_id);

protected:
    void paintEvent(QPaintEvent* /*event*/) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        m_event_rects.clear();
        // Work hours first: painted after the grid, they covered its hour and column lines.
        drawWorkHoursBackground(painter,
                                email::kCalendarDayHeaderHeight + email::kCalendarAllDayRowHeight);
        drawColumnHeaders(painter);
        drawTimeGrid(painter);
        drawAllDayEvents(painter);
        drawTimedEvents(painter);
        drawCurrentTimeLine(painter);
    }

    void mousePressEvent(QMouseEvent* event) override {
        for (const auto& hit : m_event_rects) {
            if (hit.rect.contains(event->pos())) {
                Q_EMIT eventClicked(hit.node_id);
                return;
            }
        }
        const QDate clicked = dayAtColumn(event->pos().x());
        if (clicked.isValid()) {
            Q_EMIT dayClicked(clicked);
        }
    }

    void contextMenuEvent(QContextMenuEvent* event) override {
        for (const auto& hit : m_event_rects) {
            if (hit.rect.contains(event->pos())) {
                Q_EMIT eventContextMenuRequested(event->globalPos(), hit.node_id);
                return;
            }
        }
    }

    QSize sizeHint() const override { return {kWeekViewPreferredWidth, totalHeight()}; }

    QSize minimumSizeHint() const override { return {kWeekViewMinimumWidth, totalHeight()}; }

private:
    [[nodiscard]] int columnCount() const { return m_week_mode ? kDaysPerWeek : 1; }

    [[nodiscard]] QDate startDate() const {
        if (!m_week_mode) {
            return m_date;
        }
        const int dow = m_date.dayOfWeek() % kDaysPerWeek;
        return m_date.addDays(-dow);
    }

    [[nodiscard]] int columnWidth() const {
        const int avail = width() - email::kCalendarTimeColumnWidth;
        return avail / columnCount();
    }

    [[nodiscard]] int columnLeft(int col) const {
        return email::kCalendarTimeColumnWidth + (col * columnWidth());
    }

    [[nodiscard]] int timeToY(const QTime& time) const {
        const int top_offset = email::kCalendarDayHeaderHeight + email::kCalendarAllDayRowHeight;
        const int minutes = (time.hour() * kMinutesPerHour) + time.minute() -
                            (email::kCalendarDayStartHour * kMinutesPerHour);
        return top_offset + ((minutes * email::kCalendarHourHeight) / kMinutesPerHour);
    }

    [[nodiscard]] QDate dayAtColumn(int px) const {
        if (px < email::kCalendarTimeColumnWidth) {
            return {};
        }
        const int col = (px - email::kCalendarTimeColumnWidth) / columnWidth();
        if (col < 0 || col >= columnCount()) {
            return {};
        }
        return startDate().addDays(col);
    }

    void drawColumnHeaders(QPainter& painter) {
        QFont header_font = font();
        header_font.setWeight(QFont::DemiBold);
        header_font.setPointSize(ui::kFontSizeBody);
        painter.setFont(header_font);
        const QDate base = startDate();

        for (int col = 0; col < columnCount(); ++col) {
            const QDate day = base.addDays(col);
            const int left = columnLeft(col);
            const QRect header_rect(left, 0, columnWidth(), email::kCalendarDayHeaderHeight);
            const bool is_today = (day == QDate::currentDate());
            if (is_today) {
                painter.fillRect(header_rect, calendarFill(email::kCalColorTodayBg));
            }
            painter.setPen(is_today ? todayHeaderText() : ui::themedColor(ui::kColorTextBody));
            const QString label = day.toString(QStringLiteral("ddd M/d"));
            painter.drawText(header_rect, Qt::AlignCenter, label);

            // Vertical separator between columns
            if (col > 0) {
                painter.setPen(ui::themedColor(ui::kColorBorderDefault));
                painter.drawLine(left, 0, left, height());
            }
        }
        // Bottom border of header row
        painter.setPen(ui::themedColor(ui::kColorBorderDefault));
        const int header_bottom = email::kCalendarDayHeaderHeight;
        painter.drawLine(0, header_bottom, width(), header_bottom);
    }

    void drawTimeGrid(QPainter& painter) {
        const int top_base = email::kCalendarDayHeaderHeight + email::kCalendarAllDayRowHeight;
        const int hours = email::kCalendarDayEndHour - email::kCalendarDayStartHour;
        QFont time_font = font();
        time_font.setPointSize(ui::kFontSizeSmall);
        painter.setFont(time_font);

        for (int hour = 0; hour <= hours; ++hour) {
            const int display_hour = email::kCalendarDayStartHour + hour;
            const int row_y = top_base + (hour * email::kCalendarHourHeight);

            drawHourRow(painter, display_hour, row_y);
        }
    }

    void drawHourRow(QPainter& painter, int hour, int row_y) {
        // Full hour solid line
        painter.setPen(QPen(ui::themedColor(ui::kColorBorderDefault), 1, Qt::SolidLine));
        painter.drawLine(email::kCalendarTimeColumnWidth, row_y, width(), row_y);

        // Half-hour dashed line
        if (hour < email::kCalendarDayEndHour) {
            const int half_y = row_y + (email::kCalendarHourHeight / kGeometryHalfDivisor);
            const QColor half_color =
                ui::themedColor(ui::kColorBorderDefault).lighter(kHalfHourLineLightness);
            painter.setPen(QPen(half_color, 1, Qt::DotLine));
            painter.drawLine(email::kCalendarTimeColumnWidth, half_y, width(), half_y);
        }

        if (hour < email::kCalendarDayEndHour) {
            painter.setPen(ui::themedColor(ui::kColorTextMuted));
            QString time_str;
            if (hour == 0) {
                time_str = QStringLiteral("12 AM");
            } else if (hour < kNoonHour) {
                time_str = QStringLiteral("%1 AM").arg(hour);
            } else if (hour == kNoonHour) {
                time_str = QStringLiteral("12 PM");
            } else {
                time_str = QStringLiteral("%1 PM").arg(hour - kNoonHour);
            }
            const QRect time_rect(0,
                                  row_y,
                                  email::kCalendarTimeColumnWidth - kTimeLabelRightPaddingPx,
                                  email::kCalendarHourHeight);
            painter.drawText(time_rect, Qt::AlignRight | Qt::AlignTop, time_str);
        }
    }

    void drawWorkHoursBackground(QPainter& painter, int top_base) const {
        const int work_top = top_base +
                             ((email::kCalendarWorkStartHour - email::kCalendarDayStartHour) *
                              email::kCalendarHourHeight);
        const int work_bot = top_base +
                             ((email::kCalendarWorkEndHour - email::kCalendarDayStartHour) *
                              email::kCalendarHourHeight);

        for (int col = 0; col < columnCount(); ++col) {
            const int left = columnLeft(col);
            const QRect work_rect(left, work_top, columnWidth(), work_bot - work_top);
            painter.fillRect(work_rect, calendarFill(email::kCalColorWorkHoursBg));
        }
    }

    void drawAllDayEvents(QPainter& painter) {
        const int header_y = email::kCalendarDayHeaderHeight;
        painter.fillRect(QRect(0, header_y, width(), email::kCalendarAllDayRowHeight),
                         ui::themedColor(ui::kColorBgSurface));
        painter.setPen(ui::themedColor(ui::kColorBorderDefault));
        painter.drawLine(0,
                         header_y + email::kCalendarAllDayRowHeight,
                         width(),
                         header_y + email::kCalendarAllDayRowHeight);

        const QDate base = startDate();
        for (int col = 0; col < columnCount(); ++col) {
            const QDate day = base.addDays(col);
            auto iter = m_events.find(day);
            if (iter == m_events.end()) {
                continue;
            }
            drawAllDayForColumn(painter, *iter, col, header_y);
        }
    }

    void drawAllDayForColumn(QPainter& painter,
                             const QVector<const CalendarEvent*>& events,
                             int col,
                             int header_y) {
        const int left = columnLeft(col) + kEventBarHorizontalInsetPx;
        const int bar_width = columnWidth() - kEventBarHorizontalInsetTotalPx;

        for (const auto* evt : events) {
            if (!evt->is_all_day) {
                continue;
            }
            const QColor fill = EmailCalendarDialog::fillColorForStatus(evt->busy_status,
                                                                        evt->item_type);
            const QColor border = EmailCalendarDialog::borderColorForStatus(evt->busy_status,
                                                                            evt->item_type);

            const QRect bar(left,
                            header_y + kAllDayBarVerticalInsetPx,
                            bar_width,
                            email::kCalendarAllDayRowHeight - kAllDayBarVerticalInsetTotalPx);
            QPainterPath path;
            path.addRoundedRect(QRectF(bar),
                                email::kCalendarBarCornerRadius,
                                email::kCalendarBarCornerRadius);
            painter.fillPath(path, fill);
            painter.fillRect(
                QRect(bar.left(), bar.top(), email::kCalendarBarBorderWidth, bar.height()), border);
            drawBarText(painter, bar, evt);
            m_event_rects.append({.rect = bar, .node_id = evt->node_id});
            break;  // Only one all-day bar per column in header
        }
    }

    void drawTimedEvents(QPainter& painter) {
        const QDate base = startDate();
        for (int col = 0; col < columnCount(); ++col) {
            const QDate day = base.addDays(col);
            auto iter = m_events.find(day);
            if (iter == m_events.end()) {
                continue;
            }
            drawTimedEventsForColumn(painter, *iter, col);
        }
    }

    void drawTimedEventsForColumn(QPainter& painter,
                                  const QVector<const CalendarEvent*>& events,
                                  int col) {
        const int left = columnLeft(col) + kEventBarHorizontalInsetPx;
        const int bar_width = columnWidth() - kEventBarHorizontalInsetTotalPx;

        for (const auto* evt : events) {
            if (evt->is_all_day || !evt->start_time.isValid()) {
                continue;
            }
            drawTimedEventBar(painter, evt, left, bar_width);
        }
    }

    void drawTimedEventBar(QPainter& painter, const CalendarEvent* evt, int left, int bar_width) {
        const QTime start = evt->start_time.time();
        const QTime end = evt->end_time.isValid() ? evt->end_time.time()
                                                  : start.addSecs(kDefaultEventDurationSec);

        const int top = timeToY(start);
        int bottom = timeToY(end);
        constexpr int kMinBarHeight = 20;
        if (bottom - top < kMinBarHeight) {
            bottom = top + kMinBarHeight;
        }

        const QColor fill = EmailCalendarDialog::fillColorForStatus(evt->busy_status,
                                                                    evt->item_type);
        const QColor border = EmailCalendarDialog::borderColorForStatus(evt->busy_status,
                                                                        evt->item_type);

        const QRect bar(left, top, bar_width, bottom - top);
        QPainterPath path;
        path.addRoundedRect(QRectF(bar),
                            email::kCalendarBarCornerRadius,
                            email::kCalendarBarCornerRadius);
        painter.fillPath(path, fill);
        painter.fillRect(QRect(bar.left(), bar.top(), email::kCalendarBarBorderWidth, bar.height()),
                         border);
        drawBarText(painter, bar, evt);
        m_event_rects.append({.rect = bar, .node_id = evt->node_id});
    }

    void drawBarText(QPainter& painter, const QRect& bar, const CalendarEvent* evt) {
        painter.setPen(ui::themedColor(ui::kColorTextBody));
        QFont bar_font = font();
        bar_font.setPointSize(ui::kFontSizeSmall);
        painter.setFont(bar_font);

        const QRect text_rect =
            bar.adjusted(email::kCalendarBarBorderWidth + kBarTextLeftExtraPaddingPx,
                         1,
                         -kBarTextRightInsetPx,
                         -1);
        const QString label = EmailCalendarDialog::eventChipLabel(*evt);
        const QString elided =
            painter.fontMetrics().elidedText(label, Qt::ElideRight, text_rect.width());
        painter.drawText(text_rect, Qt::AlignVCenter, elided);
    }

    void drawCurrentTimeLine(QPainter& painter) {
        const QDate today = QDate::currentDate();
        const QDate base = startDate();
        int col = -1;
        for (int idx = 0; idx < columnCount(); ++idx) {
            if (base.addDays(idx) == today) {
                col = idx;
                break;
            }
        }
        if (col < 0) {
            return;
        }
        const QTime now = QTime::currentTime();
        const int line_y = timeToY(now);
        const int left = columnLeft(col);
        constexpr int kTimeDotRadius = 4;

        painter.setPen(QPen(ui::themedColor(ui::kColorError), kCurrentTimeLineWidthPx));
        painter.setBrush(ui::themedColor(ui::kColorError));
        painter.drawEllipse(QPoint(left, line_y), kTimeDotRadius, kTimeDotRadius);
        painter.drawLine(left + kTimeDotRadius, line_y, left + columnWidth(), line_y);
        painter.setBrush(Qt::NoBrush);
    }

    struct HitRect {
        QRect rect;
        uint64_t node_id{};
    };

    bool m_week_mode{true};
    QDate m_date = QDate::currentDate();
    QMap<QDate, QVector<const CalendarEvent*>> m_events;
    QVector<HitRect> m_event_rects;
};

// ============================================================================
// EmailCalendarDialog -- Construction
// ============================================================================

EmailCalendarDialog::EmailCalendarDialog(::EmailInspectorController* controller,
                                         const QVector<uint64_t>& calendar_folder_ids,
                                         QWidget* parent)
    : QDialog(parent)
    , m_controller(controller)
    , m_folder_ids(calendar_folder_ids)
    , m_current_date(QDate::currentDate()) {
    setWindowTitle(tr("Calendar"));
    setModal(true);
    resize(kWizardLargeWidth + email::kCalendarDialogExtraWidth,
           kWizardLargeHeight + email::kCalendarDialogExtraHeight);
    setupUi();
    loadCalendarItems();
}

EmailCalendarDialog::~EmailCalendarDialog() {
    // The read holds nothing of this dialog: ask it to stop and do not wait.
    if (m_reading && m_controller != nullptr) {
        m_controller->stopFolderRead();
    }
}

bool EmailCalendarDialog::eventFilter(QObject* watched, QEvent* event) {
    // Activate the month/year quick-jump on a mouse press OR a keyboard
    // Enter/Return/Space, so the labels are fully keyboard-operable (R5-G20-6).
    const bool activate = event->type() == QEvent::MouseButtonPress ||
                          (event->type() == QEvent::KeyPress &&
                           (static_cast<QKeyEvent*>(event)->key() == Qt::Key_Return ||
                            static_cast<QKeyEvent*>(event)->key() == Qt::Key_Enter ||
                            static_cast<QKeyEvent*>(event)->key() == Qt::Key_Space));
    if (activate) {
        if (watched == m_month_label) {
            onMonthLabelClicked();
            return true;
        }
        if (watched == m_year_label) {
            onYearLabelClicked();
            return true;
        }
    }
    return QDialog::eventFilter(watched, event);
}

// ============================================================================
// UI Setup -- main layout
// ============================================================================

void EmailCalendarDialog::setupUi() {
    auto* root_layout = new QVBoxLayout(this);
    root_layout->setContentsMargins(
        sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone);
    root_layout->setSpacing(sak::ui::kSpacingNone);

    setupToolbar(root_layout);
    setupMainContent(root_layout);
    setupFooter(root_layout);
}

// ============================================================================
// UI Setup -- toolbar (navigation, view switch, search)
// ============================================================================

void EmailCalendarDialog::setupToolbar(QVBoxLayout* parent_layout) {
    auto* toolbar = new QWidget(this);
    toolbar->setObjectName(QStringLiteral("calendarToolbar"));
    toolbar->setStyleSheet(ui::namedBarStyle(
        QStringLiteral("calendarToolbar"), ui::kColorBgSurface, ui::kColorBorderDefault));
    auto* layout = new QHBoxLayout(toolbar);
    layout->setContentsMargins(
        ui::kMarginMedium, ui::kMarginSmall, ui::kMarginMedium, ui::kMarginSmall);
    layout->setSpacing(ui::kSpacingMedium);

    setupNavButtons(layout);
    layout->addStretch();
    setupViewButtons(layout);
    layout->addStretch();
    setupSearchBar(layout);

    parent_layout->addWidget(toolbar);
    updateNavigationLabel();
}

void EmailCalendarDialog::setupNavButtons(QHBoxLayout* layout) {
    const QString nav_style = ui::calendarNavButtonStyle();

    m_prev_button = new QToolButton(this);
    m_prev_button->setIcon(QIcon(ui::themedSelectorChevronLeftIcon()));
    m_prev_button->setIconSize(QSize(ui::kUiIconSmall, ui::kUiIconSmall));
    m_prev_button->setToolButtonStyle(Qt::ToolButtonIconOnly);
    m_prev_button->setToolTip(tr("Previous"));
    m_prev_button->setAccessibleName(tr("Previous calendar period"));
    m_prev_button->setStyleSheet(nav_style);
    connect(m_prev_button, &QToolButton::clicked, this, &EmailCalendarDialog::onNavigatePrevious);
    layout->addWidget(m_prev_button);

    m_today_button = new QPushButton(tr("Today"), this);
    m_today_button->setToolTip(tr("Go to today"));
    m_today_button->setAccessibleName(tr("Go to today"));
    m_today_button->setStyleSheet(ui::kPrimaryButtonStyle);
    connect(m_today_button, &QPushButton::clicked, this, &EmailCalendarDialog::onNavigateToday);
    layout->addWidget(m_today_button);

    m_next_button = new QToolButton(this);
    m_next_button->setIcon(QIcon(ui::themedSelectorChevronRightIcon()));
    m_next_button->setIconSize(QSize(ui::kUiIconSmall, ui::kUiIconSmall));
    m_next_button->setToolButtonStyle(Qt::ToolButtonIconOnly);
    m_next_button->setToolTip(tr("Next"));
    m_next_button->setAccessibleName(tr("Next calendar period"));
    m_next_button->setStyleSheet(nav_style);
    connect(m_next_button, &QToolButton::clicked, this, &EmailCalendarDialog::onNavigateNext);
    layout->addWidget(m_next_button);

    const QString label_style = ui::calendarClickableLabelStyle();

    m_month_label = new QLabel(this);
    m_month_label->setStyleSheet(label_style);
    m_month_label->setCursor(Qt::PointingHandCursor);
    m_month_label->setToolTip(tr("Click or press Enter to select month"));
    // Keyboard operability (R5-G20-6): the quick-jump labels were mouse-only.
    // StrongFocus makes them Tab-reachable; the eventFilter handles Enter/Space.
    m_month_label->setFocusPolicy(Qt::StrongFocus);
    m_month_label->setAccessibleDescription(tr("Select month"));
    m_month_label->installEventFilter(this);
    layout->addWidget(m_month_label);

    m_year_label = new QLabel(this);
    m_year_label->setStyleSheet(label_style);
    m_year_label->setCursor(Qt::PointingHandCursor);
    m_year_label->setToolTip(tr("Click or press Enter to select year"));
    m_year_label->setFocusPolicy(Qt::StrongFocus);
    m_year_label->setAccessibleDescription(tr("Select year"));
    m_year_label->installEventFilter(this);
    layout->addWidget(m_year_label);
}

void EmailCalendarDialog::setupViewButtons(QHBoxLayout* layout) {
    m_view_group = new QButtonGroup(this);
    m_view_group->setExclusive(true);

    const QString toggle_style = ui::calendarViewToggleStyle();

    m_month_button = new QPushButton(tr("Month"), this);
    m_month_button->setCheckable(true);
    m_month_button->setChecked(true);
    m_month_button->setAccessibleName(tr("Month calendar view"));
    m_month_button->setStyleSheet(toggle_style);
    m_view_group->addButton(m_month_button, kMonthButtonId);
    layout->addWidget(m_month_button);

    m_week_button = new QPushButton(tr("Week"), this);
    m_week_button->setCheckable(true);
    m_week_button->setAccessibleName(tr("Week calendar view"));
    m_week_button->setStyleSheet(toggle_style);
    m_view_group->addButton(m_week_button, kWeekButtonId);
    layout->addWidget(m_week_button);

    m_day_button = new QPushButton(tr("Day"), this);
    m_day_button->setCheckable(true);
    m_day_button->setAccessibleName(tr("Day calendar view"));
    m_day_button->setStyleSheet(toggle_style);
    m_view_group->addButton(m_day_button, kDayButtonId);
    layout->addWidget(m_day_button);

    connect(m_view_group, &QButtonGroup::idClicked, this, &EmailCalendarDialog::onViewModeChanged);
}

void EmailCalendarDialog::setupSearchBar(QHBoxLayout* layout) {
    m_search_edit = new QLineEdit(this);
    m_search_edit->setPlaceholderText(tr("\xF0\x9F\x94\x8D Search events..."));
    m_search_edit->setMaximumWidth(email::kCalendarSearchMaxWidth);
    m_search_edit->setClearButtonEnabled(true);
    m_search_edit->setAccessibleName(tr("Search calendar events"));
    m_search_edit->setStyleSheet(ui::calendarSearchStyle());
    connect(
        m_search_edit, &QLineEdit::textChanged, this, &EmailCalendarDialog::onSearchTextChanged);
    layout->addWidget(m_search_edit);

    m_search_timer = new QTimer(this);
    m_search_timer->setSingleShot(true);
    m_search_timer->setInterval(email::kCalendarSearchDebounceMs);
    connect(m_search_timer, &QTimer::timeout, this, &EmailCalendarDialog::onSearchTimerFired);
}

// ============================================================================
// UI Setup -- main content (sidebar + views + detail)
// ============================================================================

void EmailCalendarDialog::setupMainContent(QVBoxLayout* parent_layout) {
    auto* outer_splitter = new QSplitter(Qt::Horizontal, this);
    outer_splitter->setChildrenCollapsible(false);

    setupSidebar(outer_splitter);

    auto* right_splitter = new QSplitter(Qt::Horizontal, this);
    right_splitter->setChildrenCollapsible(false);

    setupCalendarViews(right_splitter);
    setupDetailPanel(right_splitter);

    right_splitter->setSizes(
        {email::kCalendarViewDefaultWidth, email::kCalendarDetailDefaultWidth});
    outer_splitter->addWidget(right_splitter);
    outer_splitter->setSizes(
        {email::kCalendarSidebarDefaultWidth, email::kCalendarContentDefaultWidth});
    parent_layout->addWidget(outer_splitter, 1);
}

// ============================================================================
// UI Setup -- sidebar (filters, day events)
// ============================================================================

void EmailCalendarDialog::setupSidebar(QSplitter* splitter) {
    auto* sidebar = new QWidget(this);
    sidebar->setMaximumWidth(email::kCalendarSidebarMaxWidth);
    sidebar->setMinimumWidth(email::kCalendarSidebarMinWidth);
    auto* layout = new QVBoxLayout(sidebar);
    layout->setContentsMargins(
        ui::kMarginSmall, ui::kMarginSmall, ui::kMarginSmall, ui::kMarginSmall);
    layout->setSpacing(ui::kSpacingMedium);

    setupFilterSection(layout);
    setupDayEventList(layout);
    // The day list has a height limit, so without this the spare height went into the gaps
    // between the sections, 49 to 73 px of them (review 2, F28).
    layout->addStretch(1);

    splitter->addWidget(sidebar);
}

void EmailCalendarDialog::setupFilterSection(QVBoxLayout* layout) {
    auto* filter_label = new QLabel(tr("Filter by Status"), this);
    filter_label->setStyleSheet(ui::sectionLabelStyle());
    layout->addWidget(filter_label);

    m_filter_free = new QCheckBox(tr("\u2B24 Free"), this);
    m_filter_free->setChecked(true);
    m_filter_free->setAccessibleName(tr("Show free calendar events"));
    m_filter_free->setStyleSheet(ui::checkboxColorStyle(ui::kColorSuccess));
    m_filter_tentative = new QCheckBox(tr("\u2B24 Tentative"), this);
    m_filter_tentative->setChecked(true);
    m_filter_tentative->setAccessibleName(tr("Show tentative calendar events"));
    m_filter_tentative->setStyleSheet(ui::checkboxColorStyle(ui::kStatusColorWarning));
    m_filter_busy = new QCheckBox(tr("\u2B24 Busy"), this);
    m_filter_busy->setChecked(true);
    m_filter_busy->setAccessibleName(tr("Show busy calendar events"));
    m_filter_busy->setStyleSheet(ui::checkboxColorStyle(ui::kStatusColorRunning));
    m_filter_oof = new QCheckBox(tr("\u2B24 Out of Office"), this);
    m_filter_oof->setChecked(true);
    m_filter_oof->setAccessibleName(tr("Show out of office calendar events"));
    m_filter_oof->setStyleSheet(ui::checkboxColorStyle(ui::kColorAccentPurple));

    for (auto* cb : {m_filter_free, m_filter_tentative, m_filter_busy, m_filter_oof}) {
        layout->addWidget(cb);
        connect(cb, &QCheckBox::toggled, this, &EmailCalendarDialog::onBusyFilterChanged);
    }

    auto* org_label = new QLabel(tr("Organizer"), this);
    org_label->setStyleSheet(ui::sectionLabelStyle(ui::kColorTextHeading, ui::kSpacingSmall));
    layout->addWidget(org_label);

    m_organizer_filter = new QComboBox(this);
    m_organizer_filter->setAccessibleName(tr("Calendar organizer filter"));
    m_organizer_filter->addItem(tr("All Organizers"));
    connect(m_organizer_filter,
            &QComboBox::currentIndexChanged,
            this,
            &EmailCalendarDialog::onOrganizerFilterChanged);
    layout->addWidget(m_organizer_filter);
}

void EmailCalendarDialog::setupDayEventList(QVBoxLayout* layout) {
    auto* events_label = new QLabel(tr("Events for Selected Date"), this);
    events_label->setStyleSheet(ui::sectionLabelStyle(ui::kColorTextHeading, ui::kSpacingMedium));
    layout->addWidget(events_label);

    m_day_event_list = new QTableWidget(this);
    m_day_event_list->setAccessibleName(tr("Events for selected date"));
    m_day_event_list->setColumnCount(DayColCount);
    m_day_event_list->setHorizontalHeaderLabels({tr("Time"), tr("Subject")});
    configureStandardTable(m_day_event_list, QAbstractItemView::SingleSelection);
    m_day_event_list->horizontalHeader()->setStretchLastSection(true);
    m_day_event_list->setColumnWidth(DayColTime, email::kCalendarDayTimeColumnWidth);
    m_day_event_list->setMaximumHeight(email::kCalendarDayListMaxHeight);
    m_day_event_list->setStyleSheet(ui::calendarEventTableStyle());
    connect(m_day_event_list, &QTableWidget::cellClicked, this, [this](int row, int /*col*/) {
        auto* item = m_day_event_list->item(row, DayColSubject);
        if (item == nullptr) {
            return;
        }
        bool ok = false;
        const uint64_t nid = item->data(Qt::UserRole).toULongLong(&ok);
        if (ok) {
            onEventClicked(nid);
        }
    });
    m_day_event_list->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_day_event_list,
            &QTableWidget::customContextMenuRequested,
            this,
            &EmailCalendarDialog::onDayEventListContextMenu);
    // Empty-only overlay (self-managed, parented to the table): the day list is filled
    // from events already in memory, so it needs no loading state of its own.
    new ui::ViewEmptyState(m_day_event_list, tr("No events on this day"));
    layout->addWidget(m_day_event_list, 1);
}

// ============================================================================
// UI Setup -- calendar views (stacked month/week/day)
// ============================================================================

void EmailCalendarDialog::setupCalendarViews(QSplitter* splitter) {
    m_view_stack = new QStackedWidget(this);

    // Month view
    m_month_view = new CalendarMonthView(this);
    connect(m_month_view, &CalendarMonthView::dayClicked, this, &EmailCalendarDialog::onDayClicked);
    connect(
        m_month_view, &CalendarMonthView::eventClicked, this, &EmailCalendarDialog::onEventClicked);
    connect(m_month_view,
            &CalendarMonthView::eventContextMenuRequested,
            this,
            &EmailCalendarDialog::showEventContextMenu);
    m_view_stack->addWidget(m_month_view);

    // Week view (inside scroll area)
    auto* week_scroll = new QScrollArea(this);
    week_scroll->setWidgetResizable(true);
    m_week_view = new CalendarWeekDayView(true, this);
    connect(
        m_week_view, &CalendarWeekDayView::dayClicked, this, &EmailCalendarDialog::onDayClicked);
    connect(m_week_view,
            &CalendarWeekDayView::eventClicked,
            this,
            &EmailCalendarDialog::onEventClicked);
    connect(m_week_view,
            &CalendarWeekDayView::eventContextMenuRequested,
            this,
            &EmailCalendarDialog::showEventContextMenu);
    week_scroll->setWidget(m_week_view);
    m_view_stack->addWidget(week_scroll);

    // Day view (inside scroll area)
    auto* day_scroll = new QScrollArea(this);
    day_scroll->setWidgetResizable(true);
    m_day_view = new CalendarWeekDayView(false, this);
    connect(m_day_view, &CalendarWeekDayView::dayClicked, this, &EmailCalendarDialog::onDayClicked);
    connect(
        m_day_view, &CalendarWeekDayView::eventClicked, this, &EmailCalendarDialog::onEventClicked);
    connect(m_day_view,
            &CalendarWeekDayView::eventContextMenuRequested,
            this,
            &EmailCalendarDialog::showEventContextMenu);
    day_scroll->setWidget(m_day_view);
    m_view_stack->addWidget(day_scroll);

    m_view_stack->setCurrentIndex(0);
    splitter->addWidget(m_view_stack);
}

// ============================================================================
// UI Setup -- detail panel
// ============================================================================

void EmailCalendarDialog::setupDetailPanel(QSplitter* splitter) {
    // Renders an untrusted appointment body; deny non-data: resource loads and link navigation.
    // An appointment's body is mail-file markup: the same preview pane as the Email Inspector,
    // which shows it only in the web host's UNTRUSTED view and as text otherwise.
    m_detail_pane = new EmailPreviewPane(tr("Select an event to view details"), this);
    m_detail_pane->setAccessibleName(tr("Calendar event details"));
    m_detail_pane->setMinimumWidth(email::kCalendarDetailMinWidth);
    connect(m_detail_pane, &EmailPreviewPane::logOutput, this, [](const QString& message) {
        sak::logInfo("{}", message.toStdString());
    });
    splitter->addWidget(m_detail_pane);
}

// ============================================================================
// UI Setup -- footer (status, export, close)
// ============================================================================

void EmailCalendarDialog::setupFooter(QVBoxLayout* parent_layout) {
    auto* footer = new QWidget(this);
    // Scoped to the bar: written bare, the rule reached every widget in it, and the status label
    // drew its own top border, a stray line above "5 events" (review 2, F28).
    footer->setObjectName(QStringLiteral("calendarFooter"));
    footer->setStyleSheet(ui::namedBarStyle(
        QStringLiteral("calendarFooter"), ui::kColorBgSurface, ui::kColorBorderDefault, "top"));
    auto* layout = new QHBoxLayout(footer);
    layout->setContentsMargins(
        ui::kMarginMedium, ui::kMarginSmall, ui::kMarginMedium, ui::kMarginSmall);
    layout->setSpacing(ui::kSpacingMedium);

    m_status_label = new QLabel(this);
    m_status_label->setStyleSheet(sak::ui::textColorStyle(sak::ui::kColorTextMuted));
    layout->addWidget(m_status_label);
    m_read_strip = new BusyStrip(this);
    connect(m_read_strip, &BusyStrip::stopRequested, this, [this] {
        if (m_controller != nullptr) {
            m_controller->stopFolderRead();
        }
    });
    layout->addWidget(m_read_strip, 1);

    layout->addStretch();

    m_export_ics_button = new QPushButton(tr("Export ICS"), this);
    m_export_ics_button->setToolTip(tr("Export all events as iCalendar (.ics) files"));
    m_export_ics_button->setAccessibleName(tr("Export ICS"));
    m_export_ics_button->setAccessibleDescription(tr("Export calendar as ICS"));
    m_export_ics_button->setStyleSheet(ui::kPrimaryButtonStyle);
    connect(m_export_ics_button,
            &QPushButton::clicked,
            this,
            &EmailCalendarDialog::onExportIcsClicked,
            Qt::QueuedConnection);
    layout->addWidget(m_export_ics_button);

    m_export_csv_button = new QPushButton(tr("Export CSV"), this);
    m_export_csv_button->setToolTip(tr("Export all events as a CSV spreadsheet"));
    m_export_csv_button->setAccessibleName(tr("Export CSV"));
    m_export_csv_button->setAccessibleDescription(tr("Export calendar as CSV"));
    m_export_csv_button->setStyleSheet(ui::kSecondaryButtonStyle);
    connect(m_export_csv_button,
            &QPushButton::clicked,
            this,
            &EmailCalendarDialog::onExportCsvClicked,
            Qt::QueuedConnection);
    layout->addWidget(m_export_csv_button);

    m_close_button = new QPushButton(tr("Close"), this);
    m_close_button->setAccessibleName(tr("Close calendar viewer"));
    m_close_button->setStyleSheet(ui::kSecondaryButtonStyle);
    connect(m_close_button, &QPushButton::clicked, this, &QDialog::accept);
    layout->addWidget(m_close_button);

    parent_layout->addWidget(footer);
}

// ============================================================================
// Data loading
// ============================================================================

void EmailCalendarDialog::loadCalendarItems() {
    // Fail closed on a missing controller instead of dereferencing it below (loadFolderItems):
    // the dialog has no data source, so leave it empty rather than crash at construction.
    if (m_controller == nullptr) {
        m_status_label->setText(tr("No calendar data source available"));
        return;
    }
    if (m_folder_ids.isEmpty()) {
        m_status_label->setText(tr("No calendar folders found"));
        return;
    }

    m_status_label->setText(tr("Loading calendar events..."));
    m_folders_loaded = 0;
    m_load_truncated = false;
    m_all_events.clear();
    m_date_index.clear();
    m_node_index.clear();

    // The folders and every event's record are read on a worker thread, so the dialog opens at
    // once and says what it is reading; the reads are the ones the panel's navigation makes (L15).
    // An event clicked before its record arrived still asks for it through the navigation.
    connect(m_controller,
            &::EmailInspectorController::itemDetailLoaded,
            this,
            &EmailCalendarDialog::onDetailLoaded);
    connect(m_controller,
            &::EmailInspectorController::foldersRead,
            this,
            &EmailCalendarDialog::onFoldersRead);
    connect(m_controller,
            &::EmailInspectorController::foldersReadProgress,
            this,
            &EmailCalendarDialog::onFoldersReadProgress);
    m_reading = true;
    m_read_strip->start(tr("Reading the calendar folders..."), tr("Stop"));
    m_controller->readFoldersWithDetails({
        .folder_ids = m_folder_ids,
        .per_folder_limit = email::kCalendarMaxEventsPerFolder,
        .detail_types = {EmailItemType::Calendar, EmailItemType::MeetingRequest},
        .max_details = 0,
    });
}

void EmailCalendarDialog::onFoldersReadProgress(int done, int total) {
    m_read_strip->setText(tr("Reading calendar events: %1 of %2").arg(done).arg(total));
    m_read_strip->setProgress(done, total);
}

void EmailCalendarDialog::onFoldersRead(const EmailFolderReadResult& result) {
    if (!m_reading) {
        return;  // Another view's read.
    }
    m_reading = false;
    if (!result.error.isEmpty()) {
        m_status_label->setText(tr("Could not read the calendar"));
        m_read_strip->fail(tr("Could not read the calendar: %1").arg(result.error));
        return;
    }
    m_prefetched_details = result.details;
    if (result.stopped) {
        // Stopped part way: what was read is shown as a whole, as if those were all the folders.
        m_folders_loaded = static_cast<int>(m_folder_ids.size() - result.pages.size());
    }
    for (const EmailFolderReadPage& page : result.pages) {
        onItemsLoaded(page.folder_id, page.items, page.total);
    }
    m_prefetched_details.clear();
    m_read_strip->finish(result.stopped ? tr("Stopped: only the events read so far are shown.")
                                        : QString());
}

// ============================================================================
// Index rebuilding
// ============================================================================

void EmailCalendarDialog::rebuildDateIndex() {
    m_date_index.clear();
    m_node_index.clear();

    for (int idx = 0; idx < m_all_events.size(); ++idx) {
        const auto& evt = m_all_events[idx];
        m_node_index[evt.node_id] = idx;
        if (!evt.start_time.isValid()) {
            continue;
        }
        if (!matchesSearch(evt) || !matchesFilter(evt)) {
            continue;
        }
        m_date_index[calendarDate(evt)].append(idx);
    }

    updateStatusLabel();
}

void EmailCalendarDialog::rebuildOrganizerFilter() {
    const QString current = m_organizer_filter->currentText();
    m_organizer_filter->blockSignals(true);
    m_organizer_filter->clear();
    m_organizer_filter->addItem(tr("All Organizers"));

    QSet<QString> organizers;
    for (const auto& evt : m_all_events) {
        if (!evt.sender_name.isEmpty()) {
            organizers.insert(evt.sender_name);
        }
    }
    QStringList sorted(organizers.begin(), organizers.end());
    sorted.sort(Qt::CaseInsensitive);
    m_organizer_filter->addItems(sorted);

    const int restore_idx = m_organizer_filter->findText(current);
    m_organizer_filter->setCurrentIndex(restore_idx > 0 ? restore_idx : 0);
    m_organizer_filter->blockSignals(false);
}

// ============================================================================
// Detail requests
// ============================================================================

void EmailCalendarDialog::requestDetailsForDate(const QDate& date) {
    for (const auto& evt : m_all_events) {
        if (evt.start_time.date() != date || evt.detail_loaded) {
            continue;
        }
        m_controller->loadItemDetail(evt.node_id);
    }
}

// ============================================================================
// Navigation slots
// ============================================================================

void EmailCalendarDialog::onNavigatePrevious() {
    switch (m_view_mode) {
    case ViewMode::Month:
        setCurrentDate(m_current_date.addMonths(-1));
        break;
    case ViewMode::Week:
        setCurrentDate(m_current_date.addDays(-kDaysPerWeek));
        break;
    case ViewMode::Day:
        setCurrentDate(m_current_date.addDays(-1));
        break;
    }
}

void EmailCalendarDialog::onNavigateNext() {
    switch (m_view_mode) {
    case ViewMode::Month:
        setCurrentDate(m_current_date.addMonths(1));
        break;
    case ViewMode::Week:
        setCurrentDate(m_current_date.addDays(kDaysPerWeek));
        break;
    case ViewMode::Day:
        setCurrentDate(m_current_date.addDays(1));
        break;
    }
}

void EmailCalendarDialog::onNavigateToday() {
    setCurrentDate(QDate::currentDate());
}

void EmailCalendarDialog::onViewModeChanged(int mode_index) {
    auto mode = static_cast<ViewMode>(mode_index);
    setViewMode(mode);
}

void EmailCalendarDialog::onMonthLabelClicked() {
    QMenu menu(this);
    for (int month = kFirstCalendarMonth; month <= kLastCalendarMonth; ++month) {
        const QDate sample(m_current_date.year(), month, 1);
        auto* action = menu.addAction(sample.toString(QStringLiteral("MMMM")));
        action->setCheckable(true);
        action->setChecked(month == m_current_date.month());
        connect(action, &QAction::triggered, this, [this, month]() {
            const int day = qMin(m_current_date.day(),
                                 QDate(m_current_date.year(), month, 1).daysInMonth());
            setCurrentDate(QDate(m_current_date.year(), month, day));
        });
    }
    menu.exec(m_month_label->mapToGlobal(QPoint(0, m_month_label->height())));
}

void EmailCalendarDialog::onYearLabelClicked() {
    constexpr int kYearRange = 5;
    const int current_year = m_current_date.year();
    QMenu menu(this);
    for (int year = current_year - kYearRange; year <= current_year + kYearRange; ++year) {
        auto* action = menu.addAction(QString::number(year));
        action->setCheckable(true);
        action->setChecked(year == current_year);
        connect(action, &QAction::triggered, this, [this, year]() {
            const int day = qMin(m_current_date.day(),
                                 QDate(year, m_current_date.month(), 1).daysInMonth());
            setCurrentDate(QDate(year, m_current_date.month(), day));
        });
    }
    menu.exec(m_year_label->mapToGlobal(QPoint(0, m_year_label->height())));
}

// ============================================================================
// Event interaction slots
// ============================================================================

void EmailCalendarDialog::onEventClicked(uint64_t node_id) {
    m_selected_event_id = node_id;
    auto iter = m_node_index.find(node_id);
    if (iter == m_node_index.end()) {
        return;
    }
    const auto& evt = m_all_events[*iter];
    if (evt.detail_loaded) {
        displayEventSummary(evt);
    } else {
        m_controller->loadItemDetail(node_id);
    }
}

void EmailCalendarDialog::onDayClicked(const QDate& date) {
    setCurrentDate(date);
    populateDayEventList(date);
    requestDetailsForDate(date);
}

void EmailCalendarDialog::onEventDoubleClicked(uint64_t node_id) {
    onEventClicked(node_id);
    setViewMode(ViewMode::Day);
}

// ============================================================================
// Search and filter slots
// ============================================================================

void EmailCalendarDialog::onSearchTextChanged(const QString& text) {
    m_search_text = text;
    m_search_timer->start();
}

void EmailCalendarDialog::onSearchTimerFired() {
    rebuildDateIndex();
    refreshAllViews();
    populateDayEventList(m_current_date);
}

void EmailCalendarDialog::onBusyFilterChanged() {
    rebuildDateIndex();
    refreshAllViews();
    populateDayEventList(m_current_date);
}

void EmailCalendarDialog::onOrganizerFilterChanged() {
    rebuildDateIndex();
    refreshAllViews();
    populateDayEventList(m_current_date);
}

// ============================================================================
// Export slots
// ============================================================================

void EmailCalendarDialog::onExportIcsClicked() {
    const QString dir_path =
        QFileDialog::getExistingDirectory(this, tr("Select Export Directory for ICS Files"));
    if (dir_path.isEmpty()) {
        return;
    }
    if (m_controller == nullptr) {
        return;
    }
    sak::EmailExportConfig config;
    config.format = sak::ExportFormat::Ics;
    config.output_path = dir_path;
    // One export pass aggregating every folder: the controller rejects a second
    // export while the first is still running, so a per-folder loop exported only
    // the first folder.
    config.folder_ids = m_folder_ids;
    m_controller->exportItems(config);
}

void EmailCalendarDialog::onExportCsvClicked() {
    // The exporter treats output_path as a directory (it appends its own
    // calendar_export.csv), so ask for a directory, not a file name.
    const QString dir_path =
        QFileDialog::getExistingDirectory(this, tr("Select Export Directory for Calendar CSV"));
    if (dir_path.isEmpty()) {
        return;
    }
    if (m_controller == nullptr) {
        return;
    }
    sak::EmailExportConfig config;
    config.format = sak::ExportFormat::CsvCalendar;
    config.output_path = dir_path;
    config.folder_ids = m_folder_ids;
    m_controller->exportItems(config);
}

// ============================================================================
// Context menus
// ============================================================================

void EmailCalendarDialog::showEventContextMenu(const QPoint& global_pos, uint64_t node_id) {
    auto iter = m_node_index.find(node_id);
    if (iter == m_node_index.end()) {
        return;
    }
    // Copy the event by value. menu.exec() below runs a nested event loop in which a
    // queued folderItemsLoaded can append to m_all_events and reallocate it, leaving any
    // reference into the vector dangling. The action lambdas outlive that loop, so they
    // must own their data or a chosen action would use freed memory.
    const CalendarEvent evt = m_all_events[*iter];

    QMenu menu(this);
    menu.addAction(tr("View Details"), this, [this, node_id]() { onEventClicked(node_id); });
    menu.addAction(tr("View in Day"), this, [this, node_id, evt]() {
        if (evt.start_time.isValid()) {
            setCurrentDate(calendarDate(evt));
        }
        setViewMode(ViewMode::Day);
        onEventClicked(node_id);
    });
    menu.addSeparator();
    menu.addAction(tr("Export Event as ICS"), this, [this, evt]() { exportSingleEventIcs(evt); });
    menu.addAction(tr("Copy Details"), this, [this, evt]() { copyEventDetailsToClipboard(evt); });
    menu.exec(global_pos);
}

void EmailCalendarDialog::onDayEventListContextMenu(const QPoint& pos) {
    auto* item = m_day_event_list->itemAt(pos);
    if (item == nullptr) {
        return;
    }
    const int row = item->row();
    auto* subj_item = m_day_event_list->item(row, DayColSubject);
    if (subj_item == nullptr) {
        return;
    }
    bool ok = false;
    const uint64_t node_id = subj_item->data(Qt::UserRole).toULongLong(&ok);
    if (!ok) {
        return;
    }
    showEventContextMenu(m_day_event_list->viewport()->mapToGlobal(pos), node_id);
}

namespace {

/// What the iCalendar writer needs of an event, which is everything it carries.
sak::PstItemDetail eventAsDetail(const CalendarEvent& evt) {
    sak::PstItemDetail detail;
    detail.node_id = evt.node_id;
    detail.item_type = evt.item_type;
    detail.subject = evt.subject;
    detail.sender_name = evt.sender_name;
    detail.sender_email = evt.sender_email;
    detail.start_time = evt.start_time;
    detail.end_time = evt.end_time;
    detail.location = evt.location;
    detail.is_all_day = evt.is_all_day;
    detail.attendees = evt.attendees;
    detail.attendees_unreadable = evt.attendees_unreadable;
    detail.recurrence = evt.recurrence;
    detail.time_zone = evt.time_zone;
    detail.message_id = evt.message_id;
    detail.body_plain = evt.body_plain;
    return detail;
}

/// Write @p bytes into @p staged and publish it over the name the person chose; the reason when
/// it fails.
std::expected<void, QString> writeAndPublish(sak::no_follow::StagedFile& staged,
                                             const QByteArray& bytes) {
    if (!sak::writeFully(staged.device(), bytes)) {
        return std::unexpected(staged.device().errorString());
    }
    return staged.publish(sak::no_follow::Publish::ReplaceName);
}

}  // namespace

void EmailCalendarDialog::exportSingleEventIcs(const CalendarEvent& evt) {
    const QString file_path = QFileDialog::getSaveFileName(
        this,
        tr("Export Event as ICS"),
        evt.subject.simplified().left(kIcsSubjectFilenameMaxChars) + QStringLiteral(".ics"),
        tr("iCalendar Files (*.ics)"));
    if (file_path.isEmpty()) {
        return;
    }
    if (const auto written = writeEventIcs(evt, file_path); !written) {
        sak::showWarningLogged(this, tr("Export Failed"), written.error());
        return;
    }
    reportExportNotes(eventAsDetail(evt));
}

void EmailCalendarDialog::reportExportNotes(const sak::PstItemDetail& detail) {
    // The notes name the event's subject, which comes from the mail file: shown as written.
    const QStringList notes = sak::icsEventNotes(detail);
    if (!notes.isEmpty()) {
        sak::showPlainMessageLogged(this,
                                    {
                                        .icon = QMessageBox::Warning,
                                        .title = tr("Exported With a Note"),
                                        .text = notes.join(QLatin1Char('\n')),
                                        .log_text = {},
                                    });
    }
}

std::expected<void, QString> EmailCalendarDialog::writeEventIcs(const CalendarEvent& evt,
                                                                const QString& file_path) {
    // Staged under a random name in the chosen folder and renamed over the name only when whole,
    // so a failed write never leaves a truncated .ics in place of a good one, and a link at the
    // folder is refused, never followed.
    auto staged = sak::app_paths::stageFile(file_path);
    if (!staged) {
        return std::unexpected(
            tr("Could not open '%1' for writing:\n%2").arg(file_path, staged.error()));
    }
    const QByteArray ics = sak::buildIcsCalendar({eventAsDetail(evt)},
                                                 QDateTime::currentDateTimeUtc());
    if (const auto published = writeAndPublish(*staged, ics); !published) {
        return std::unexpected(
            tr("Failed while writing '%1':\n%2").arg(file_path, published.error()));
    }
    return {};
}

void EmailCalendarDialog::copyEventDetailsToClipboard(const CalendarEvent& evt) {
    QString text = evt.subject + QStringLiteral("\n");
    if (evt.is_all_day && evt.start_time.isValid()) {
        text += tr("Date: %1 (all day)\n")
                    .arg(calendarDate(evt).toString(QStringLiteral("ddd, MMM d yyyy")));
    } else {
        if (evt.start_time.isValid()) {
            text += tr("Start: %1\n")
                        .arg(evt.start_time.toString(QStringLiteral("ddd, MMM d yyyy h:mm AP")));
        }
        if (evt.end_time.isValid()) {
            text += tr("End: %1\n")
                        .arg(evt.end_time.toString(QStringLiteral("ddd, MMM d yyyy h:mm AP")));
        }
    }
    if (!evt.location.isEmpty()) {
        text += tr("Location: %1\n").arg(evt.location);
    }
    if (!evt.sender_name.isEmpty()) {
        text += tr("Organizer: %1\n").arg(evt.sender_name);
    }
    if (evt.recurrence.state != sak::RecurrenceState::None) {
        text += tr("Repeats: %1\n").arg(evt.recurrence.description);
    }
    QApplication::clipboard()->setText(text);
}

// ============================================================================
// Data loading slots
// ============================================================================

void EmailCalendarDialog::onItemsLoaded(uint64_t /*folder_id*/,
                                        QVector<sak::PstItemSummary> items,
                                        int total) {
    // The folder holds more items than this capped page returned: some (possibly
    // calendar) items were not fetched. Record it so the status label reports a partial
    // view instead of presenting the truncated set as the complete calendar.
    if (total > items.size()) {
        m_load_truncated = true;
    }
    for (const auto& item : items) {
        if (item.item_type != EmailItemType::Calendar &&
            item.item_type != EmailItemType::MeetingRequest) {
            continue;
        }
        CalendarEvent evt;
        evt.node_id = item.node_id;
        evt.item_type = item.item_type;
        evt.subject = item.subject;
        evt.sender_name = item.sender_name;
        m_all_events.append(std::move(evt));
    }

    ++m_folders_loaded;
    if (m_folders_loaded < m_folder_ids.size()) {
        return;
    }

    // An event's day is its start, which only its full record holds. The contents table's date is
    // when the item arrived, so placing events by it put a meeting on the day its invitation was
    // sent. The records were read with the folders, on the worker thread (readFoldersWithDetails).
    rebuildDateIndex();
    m_loading_event_details = true;
    for (const auto& evt : QVector<CalendarEvent>(m_all_events)) {
        if (const auto read = m_prefetched_details.constFind(evt.node_id);
            read != m_prefetched_details.cend()) {
            onDetailLoaded(*read);
        }
    }
    m_loading_event_details = false;

    rebuildDateIndex();
    rebuildOrganizerFilter();
    refreshAllViews();
    populateDayEventList(m_current_date);
}

void EmailCalendarDialog::onDetailLoaded(sak::PstItemDetail detail) {
    if (detail.item_type != EmailItemType::Calendar &&
        detail.item_type != EmailItemType::MeetingRequest) {
        return;
    }

    auto iter = m_node_index.find(detail.node_id);
    if (iter == m_node_index.end()) {
        return;
    }

    auto& evt = m_all_events[*iter];
    evt.detail_loaded = true;
    evt.end_time = detail.end_time;
    evt.location = detail.location;
    evt.is_all_day = detail.is_all_day;
    evt.busy_status = detail.busy_status;
    evt.importance = detail.importance;
    evt.attendees = detail.attendees;
    evt.attendees_unreadable = detail.attendees_unreadable;
    evt.recurrence = detail.recurrence;
    evt.time_zone = detail.time_zone;
    evt.message_id = detail.message_id;
    evt.body_plain = detail.body_plain;
    evt.body_html = detail.body_html;
    evt.sender_email = detail.sender_email;
    // A changed occurrence is stored as a hidden attachment. It is no file anyone attached.
    evt.attachment_count = static_cast<int>(std::ranges::count_if(
        detail.attachments, [](const sak::PstAttachmentInfo& att) { return !att.hidden; }));

    if (detail.start_time.isValid()) {
        evt.start_time = detail.start_time;
    }

    if (m_loading_event_details) {
        return;
    }
    rebuildDateIndex();
    refreshAllViews();

    if (m_selected_event_id == detail.node_id) {
        displayEventSummary(evt);
    }

    populateDayEventList(m_current_date);
}

// ============================================================================
// View management
// ============================================================================

void EmailCalendarDialog::setViewMode(ViewMode mode) {
    m_view_mode = mode;
    m_view_stack->setCurrentIndex(static_cast<int>(mode));
    updateNavigationLabel();
    refreshAllViews();

    m_month_button->setChecked(mode == ViewMode::Month);
    m_week_button->setChecked(mode == ViewMode::Week);
    m_day_button->setChecked(mode == ViewMode::Day);
}

void EmailCalendarDialog::setCurrentDate(const QDate& date) {
    m_current_date = date;
    updateNavigationLabel();
    refreshAllViews();
    populateDayEventList(date);
}

void EmailCalendarDialog::refreshAllViews() {
    QMap<QDate, QVector<const CalendarEvent*>> event_map;
    for (auto it = m_date_index.constBegin(); it != m_date_index.constEnd(); ++it) {
        QVector<const CalendarEvent*> ptrs;
        ptrs.reserve(it->size());
        for (const int idx : *it) {
            ptrs.append(&m_all_events[idx]);
        }
        event_map[it.key()] = std::move(ptrs);
    }

    m_month_view->setDate(m_current_date);
    m_month_view->setSelectedDate(m_current_date);
    m_month_view->setEvents(event_map);

    m_week_view->setDate(m_current_date);
    m_week_view->setEvents(event_map);
    m_week_view->setMinimumHeight(m_week_view->totalHeight());

    m_day_view->setDate(m_current_date);
    m_day_view->setEvents(event_map);
    m_day_view->setMinimumHeight(m_day_view->totalHeight());
}

void EmailCalendarDialog::updateNavigationLabel() {
    m_month_label->setText(m_current_date.toString(QStringLiteral("MMMM")));
    m_year_label->setText(m_current_date.toString(QStringLiteral("yyyy")));
}

void EmailCalendarDialog::updateStatusLabel() {
    const int total = static_cast<int>(m_all_events.size());
    int visible = 0;
    for (const auto& evt : m_all_events) {
        if (matchesSearch(evt) && matchesFilter(evt)) {
            ++visible;
        }
    }
    const QString events = countOf(total, tr("event"), tr("events"));
    QString text = (visible == total) ? events : tr("%1 of %2 (filtered)").arg(visible).arg(events);
    if (m_load_truncated) {
        text += tr(" (partial view: a folder exceeded the display cap)");
    }
    m_status_label->setText(text);
}

// ============================================================================
// Event display -- detail panel
// ============================================================================

void EmailCalendarDialog::displayEventSummary(const CalendarEvent& evt) {
    const QColor fill = fillColorForStatus(evt.busy_status, evt.item_type);
    const QColor border = borderColorForStatus(evt.busy_status, evt.item_type);

    QString html = QString::fromLatin1(ui::kHtmlCalendarEventDetailOpen)
                       .arg(ui::kHtmlDetailPaddingPx)
                       .arg(kEventDetailAccentBorderWidthPx)
                       .arg(border.name())
                       .arg(fill.name())
                       .arg(ui::kSpacingMedium)
                       .arg(ui::kHtmlDetailPaddingPx)
                       .arg(ui::kCssRadiusSmallPx)
                       .arg(ui::kHtmlDetailPaddingPx)
                       .arg(QString::fromLatin1(ui::kColorTextHeading))
                       .arg(ui::kCssPaddingSmallPx)
                       .arg(evt.subject.toHtmlEscaped());

    html += buildDateHtml(evt);
    html += QStringLiteral("</div>");

    if (evt.is_all_day) {
        html += QStringLiteral("<p><b>All Day Event</b></p>");
    }

    appendHtmlField(html, QStringLiteral("Location"), evt.location);

    if (evt.busy_status >= 0 && evt.busy_status < email::kCalBusyStatusCount) {
        html += QStringLiteral("<p><b>Status:</b> %1</p>")
                    .arg(QString::fromLatin1(ui::kHtmlSpanColorWeight)
                             .arg(border.name())
                             .arg(ui::kFontWeightSemibold)
                             .arg(QLatin1String(kBusyLabels[evt.busy_status])));
    }

    appendHtmlField(html, QStringLiteral("Organizer"), evt.sender_name);
    if (!evt.sender_email.isEmpty()) {
        appendHtmlField(html, QStringLiteral("Email"), evt.sender_email);
    }
    html += buildAttendeesHtml(evt);
    appendHtmlField(html, QStringLiteral("Repeats"), evt.recurrence.description);
    if (evt.importance != 1) {
        const QString importance_str = (evt.importance == kHighImportanceValue) ? tr("High")
                                                                                : tr("Low");
        appendHtmlField(html, QStringLiteral("Importance"), importance_str);
    }
    if (evt.attachment_count > 0) {
        appendHtmlField(html, QStringLiteral("Attachments"), QString::number(evt.attachment_count));
    }
    html += QStringLiteral("</div>");
    // The card above is S.A.K.'s, every value escaped; the body is the mail file's markup and goes
    // to the pane, which shows it only in the UNTRUSTED view (an appointment with a text body only
    // keeps the card, with the text escaped under it).
    email_preview::PreviewInput input;
    input.header_html = std::move(html);
    input.body_html = evt.body_html;
    input.body_plain = evt.body_plain;
    m_detail_pane->showMessage(input);
}

QString EmailCalendarDialog::buildDateHtml(const CalendarEvent& evt) {
    if (!evt.start_time.isValid()) {
        return {};
    }
    QString date_str = calendarDate(evt).toString(QStringLiteral("ddd, MMM d yyyy"));
    if (!evt.is_all_day) {
        date_str += QStringLiteral(" at ") +
                    evt.start_time.time().toString(QStringLiteral("h:mm AP"));
    }
    if (evt.end_time.isValid() && !evt.is_all_day) {
        date_str += QStringLiteral(" \u2013 ") +
                    evt.end_time.time().toString(QStringLiteral("h:mm AP"));
    }
    return QString::fromLatin1(ui::kHtmlParagraphColorMargin)
        .arg(QString::fromLatin1(ui::kColorTextSecondary))
        .arg(ui::kCssPaddingTinyPx)
        .arg(date_str);
}

namespace {

/// One attendee in words: the name, the address, what part they have, and their reply.
QString attendeeLine(const sak::PstAttendee& attendee) {
    constexpr int kRoleOptional = 2;
    constexpr int kRoleResource = 3;
    QString line = attendee.name;
    if (!attendee.email.isEmpty()) {
        line += line.isEmpty() ? attendee.email : QStringLiteral(" <%1>").arg(attendee.email);
    }
    QStringList parts;
    if (attendee.organizer) {
        parts.append(QStringLiteral("Organizer"));
    } else if (attendee.role == kRoleOptional) {
        parts.append(QStringLiteral("Optional"));
    } else if (attendee.role == kRoleResource) {
        parts.append(QStringLiteral("Resource"));
    } else {
        parts.append(QStringLiteral("Required"));
    }
    const QString response = sak::attendeeResponseWord(attendee.response);
    if (!response.isEmpty()) {
        parts.append(response);
    }
    return line + QStringLiteral(" (%1)").arg(parts.join(QStringLiteral(", ")));
}

}  // namespace

QString EmailCalendarDialog::buildAttendeesHtml(const CalendarEvent& evt) {
    if (evt.attendees_unreadable) {
        return QStringLiteral("<p><b>Attendees:</b> could not be read</p>");
    }
    if (evt.attendees.isEmpty()) {
        return {};
    }
    QString html = QStringLiteral("<p><b>Attendees:</b></p><ul>");
    for (const auto& attendee : evt.attendees) {
        html += QStringLiteral("<li>%1</li>").arg(attendeeLine(attendee).toHtmlEscaped());
    }
    html += QStringLiteral("</ul>");
    return html;
}

// ============================================================================
// Day event list (sidebar)
// ============================================================================

void EmailCalendarDialog::populateDayEventList(const QDate& date) {
    m_day_event_list->setRowCount(0);
    auto events = eventsForDate(date);

    std::ranges::sort(events, [](const CalendarEvent* lhs, const CalendarEvent* rhs) {
        if (lhs->is_all_day != rhs->is_all_day) {
            return lhs->is_all_day;
        }
        return lhs->start_time < rhs->start_time;
    });

    for (const auto* evt : events) {
        const int row = m_day_event_list->rowCount();
        m_day_event_list->insertRow(row);

        QString time_str;
        if (evt->is_all_day) {
            time_str = tr("All day");
        } else if (evt->start_time.isValid()) {
            time_str = evt->start_time.time().toString(QStringLiteral("h:mm AP"));
        }

        auto* time_item = new QTableWidgetItem(time_str);
        const QColor fill = fillColorForStatus(evt->busy_status, evt->item_type);
        time_item->setBackground(fill);
        m_day_event_list->setItem(row, DayColTime, time_item);

        auto* subj_item = new QTableWidgetItem(repeatMark(*evt) + evt->subject);
        subj_item->setToolTip(plainToolTip(evt->recurrence.description));
        subj_item->setData(Qt::UserRole, QVariant::fromValue(evt->node_id));
        subj_item->setBackground(fill);
        m_day_event_list->setItem(row, DayColSubject, subj_item);
    }
}

// ============================================================================
// Data query helpers
// ============================================================================

QDate calendarDate(const CalendarEvent& event) {
    return event.is_all_day ? pst::allDayDate(event.time_zone, event.start_time)
                            : event.start_time.date();
}

QVector<const CalendarEvent*> EmailCalendarDialog::eventsForDate(const QDate& date) const {
    QVector<const CalendarEvent*> result;
    auto it = m_date_index.find(date);
    if (it == m_date_index.end()) {
        return result;
    }
    result.reserve(it->size());
    for (const int idx : *it) {
        result.append(&m_all_events[idx]);
    }
    return result;
}

QVector<const CalendarEvent*> EmailCalendarDialog::eventsInRange(const QDate& from,
                                                                 const QDate& to) const {
    QVector<const CalendarEvent*> result;
    auto it_begin = m_date_index.lowerBound(from);
    auto it_end = m_date_index.upperBound(to);
    for (auto iter = it_begin; iter != it_end; ++iter) {
        for (const int idx : *iter) {
            result.append(&m_all_events[idx]);
        }
    }
    return result;
}

QVector<const CalendarEvent*> EmailCalendarDialog::filteredEvents() const {
    QVector<const CalendarEvent*> result;
    for (const auto& evt : m_all_events) {
        if (matchesSearch(evt) && matchesFilter(evt)) {
            result.append(&evt);
        }
    }
    return result;
}

bool EmailCalendarDialog::matchesSearch(const CalendarEvent& evt) const {
    if (m_search_text.isEmpty()) {
        return true;
    }
    if (evt.subject.contains(m_search_text, Qt::CaseInsensitive)) {
        return true;
    }
    if (evt.location.contains(m_search_text, Qt::CaseInsensitive)) {
        return true;
    }
    if (evt.sender_name.contains(m_search_text, Qt::CaseInsensitive)) {
        return true;
    }
    for (const auto& attendee : evt.attendees) {
        if (attendee.name.contains(m_search_text, Qt::CaseInsensitive) ||
            attendee.email.contains(m_search_text, Qt::CaseInsensitive)) {
            return true;
        }
    }
    return false;
}

bool EmailCalendarDialog::matchesFilter(const CalendarEvent& evt) const {
    // Organizer filter
    if (m_organizer_filter->currentIndex() > 0) {
        if (evt.sender_name != m_organizer_filter->currentText()) {
            return false;
        }
    }

    // Busy-status filter
    const int status = evt.busy_status;
    if (status == email::kCalBusyStatusUnknown) {
        return true;  // Unknown status always shown
    }
    switch (status) {
    case email::kCalBusyStatusFree:
        return m_filter_free->isChecked();
    case email::kCalBusyStatusTentative:
        return m_filter_tentative->isChecked();
    case email::kCalBusyStatusBusy:
        return m_filter_busy->isChecked();
    case email::kCalBusyStatusOof:
        return m_filter_oof->isChecked();
    default:
        return true;
    }
}

// ============================================================================
// Color helpers
// ============================================================================

QString EmailCalendarDialog::eventChipLabel(const CalendarEvent& event) {
    const QString subject = repeatMark(event) + event.subject.trimmed();
    const QString time = event.start_time.isValid() && !event.is_all_day
                             ? event.start_time.time().toString(QStringLiteral("h:mm AP"))
                             : QString();
    if (subject.trimmed().isEmpty() || time.isEmpty()) {
        return subject.trimmed().isEmpty() ? time : subject;
    }
    return subject + QStringLiteral(", ") + time;
}

QColor EmailCalendarDialog::fillColorForStatus(int busy_status, EmailItemType type) {
    // The dark theme tints its own surface with the status color: the light pastel fills under
    // the dark theme's light text were 1.05:1.
    if (ui::htmlUsingDarkPalette()) {
        return calendarTint(borderColorForStatus(busy_status, type));
    }
    if (type == EmailItemType::MeetingRequest) {
        return QColor(email::kCalColorMeetingFill);
    }
    switch (busy_status) {
    case email::kCalBusyStatusFree:
        return QColor(email::kCalColorFreeFill);
    case email::kCalBusyStatusTentative:
        return QColor(email::kCalColorTentativeFill);
    case email::kCalBusyStatusBusy:
        return QColor(email::kCalColorBusyFill);
    case email::kCalBusyStatusOof:
        return QColor(email::kCalColorOofFill);
    default:
        return QColor(email::kCalColorDefaultFill);
    }
}

QColor EmailCalendarDialog::borderColorForStatus(int busy_status, EmailItemType type) {
    if (type == EmailItemType::MeetingRequest) {
        return QColor(email::kCalColorMeetingBorder);
    }
    switch (busy_status) {
    case email::kCalBusyStatusFree:
        return QColor(email::kCalColorFreeBorder);
    case email::kCalBusyStatusTentative:
        return QColor(email::kCalColorTentativeBorder);
    case email::kCalBusyStatusBusy:
        return QColor(email::kCalColorBusyBorder);
    case email::kCalBusyStatusOof:
        return QColor(email::kCalColorOofBorder);
    default:
        return QColor(email::kCalColorDefaultBorder);
    }
}

void EmailCalendarDialog::appendHtmlField(QString& html,
                                          const QString& label,
                                          const QString& value) {
    if (!value.isEmpty()) {
        html += QStringLiteral("<p><b>%1:</b> %2</p>").arg(label, value.toHtmlEscaped());
    }
}

}  // namespace sak

#include "email_calendar_dialog.moc"
