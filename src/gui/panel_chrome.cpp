// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file panel_chrome.cpp
/// @brief A panel's status section in the main window's status bar and its actions in the Log
///        footer row of its page (include/sak/panel_chrome.h).

#include "sak/panel_chrome.h"

#include "sak/rich_text_safety.h"
#include "sak/style_constants.h"

#include <QCoreApplication>
#include <QEvent>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QHelpEvent>
#include <QPainter>
#include <QPaintEvent>
#include <QPen>
#include <QResizeEvent>
#include <QSizePolicy>
#include <QStringList>
#include <QTimer>
#include <QToolTip>
#include <QVariant>

#include <algorithm>
#include <ranges>

namespace sak {

namespace {

// The room the primary keeps at the narrowest, as the main status label keeps (ElidingLabel):
// a few characters and the ellipsis.
constexpr int kPrimaryFewestCharacters = 8;
// A legend dot: small enough beside its label to read as a key, not as an icon.
constexpr int kLegendDotDiameter = ui::kSpacingMedium;
// The dot's outline is the bar's text color at this alpha, so a pale key color still shows on
// the light bar and a dark one on the dark bar.
constexpr int kLegendOutlineAlpha = 140;
// The primary, the legend and the secondaries stand further apart than the items inside them.
constexpr int kGroupGap = ui::kSpacingLarge;
constexpr int kItemGap = ui::kSpacingMedium;
constexpr int kDotLabelGap = ui::kSpacingTight;
// drawText takes the alignment and text flags OR-ed into one int; the OR is done unsigned.
constexpr int kTextFlags = static_cast<int>(
    static_cast<unsigned>(Qt::AlignLeading) | static_cast<unsigned>(Qt::AlignVCenter) |
    static_cast<unsigned>(Qt::TextSingleLine) | static_cast<unsigned>(Qt::TextDontClip));

// A chrome's footer container, so a footer row finds the containers it holds, and the chrome it
// belongs to, so the row can hand it back.
constexpr const char* kFooterContainerName = "sakPanelFooterActions";
constexpr const char* kFooterChromeProperty = "sakFooterChrome";

void notifyHub() {
    // A chrome destroyed after the application has gone has nobody left to tell.
    if (QCoreApplication::instance() != nullptr && !QCoreApplication::closingDown()) {
        PanelChromeHub::instance()->notify();
    }
}

int depthBelow(const QWidget* widget, const QWidget* root) {
    int depth = 0;
    for (const QWidget* up = widget; up != nullptr && up != root; up = up->parentWidget()) {
        ++depth;
    }
    return depth;
}

/// Of the chromes on visible widgets at or under @p root that @p accept takes, the deepest.
template <typename Accept>
PanelChrome* deepestShown(const QWidget* root, Accept accept) {
    PanelChrome* best = nullptr;
    int best_depth = 0;
    for (PanelChrome* chrome : root->findChildren<PanelChrome*>()) {
        const QWidget* owner = chrome->owner();
        if (owner == nullptr || !owner->isVisible() ||
            (owner != root && !root->isAncestorOf(owner)) || !accept(*chrome)) {
            continue;
        }
        const int depth = depthBelow(owner, root);
        if (best == nullptr || depth > best_depth) {
            best = chrome;
            best_depth = depth;
        }
    }
    return best;
}

/// The footer row nearest above @p widget: the first widget, from @p widget up to its window,
/// that holds a footer host as a direct child (addLogFooter puts one on the page it is given).
const PanelFooterHost* nearestFooterHost(const QWidget* widget) {
    for (const QWidget* up = widget; up != nullptr; up = up->parentWidget()) {
        if (const auto* host = up->findChild<PanelFooterHost*>(QString(),
                                                               Qt::FindDirectChildrenOnly)) {
            return host;
        }
        if (up->isWindow()) {
            break;
        }
    }
    return nullptr;
}

QString itemToolTip(const QString& text, const QString& tool_tip) {
    return (tool_tip.isEmpty() || tool_tip == text) ? text : text + QLatin1Char('\n') + tool_tip;
}

}  // namespace

QColor statusToneColour(StatusTone tone, const QColor& normal) {
    // The status text tokens the panels colored their own status lines with; themedColor gives
    // each its dark-theme counterpart (kDarkStatusTextAliases), so each reads at 4.5:1 on the bar.
    switch (tone) {
    case StatusTone::Success:
        return ui::themedColor(ui::kColorSuccess);
    case StatusTone::Warning:
        return ui::themedColor(ui::kColorWarning);
    case StatusTone::Error:
        return ui::themedColor(ui::kColorError);
    case StatusTone::Normal:
        break;
    }
    return normal;
}

// ---- PanelChrome ----

PanelChrome* PanelChrome::of(QWidget* owner) {
    Q_ASSERT(owner != nullptr);
    if (PanelChrome* found = find(owner)) {
        return found;
    }
    return new PanelChrome(owner);
}

PanelChrome* PanelChrome::find(const QWidget* owner) {
    return owner == nullptr ? nullptr
                            : owner->findChild<PanelChrome*>(QString(), Qt::FindDirectChildrenOnly);
}

PanelChrome::PanelChrome(QWidget* owner) : QObject(owner), m_owner(owner) {
    owner->installEventFilter(this);
    notifyHub();
}

PanelChrome::~PanelChrome() {
    delete m_footer_actions.data();
    notifyHub();
}

QWidget* PanelChrome::owner() const {
    return m_owner.data();
}

bool PanelChrome::eventFilter(QObject* watched, QEvent* event) {
    const QEvent::Type type = event->type();
    if (watched == m_owner.data() &&
        (type == QEvent::Show || type == QEvent::Hide || type == QEvent::ParentChange)) {
        notifyHub();
    }
    return QObject::eventFilter(watched, event);
}

void PanelChrome::statusWasChanged() {
    Q_EMIT statusChanged();
    notifyHub();
}

void PanelChrome::setPrimary(const QString& text, const QString& tool_tip, StatusTone tone) {
    if (m_primary == text && m_primary_tool_tip == tool_tip && m_primary_tone == tone) {
        return;
    }
    m_primary = text;
    m_primary_tool_tip = tool_tip;
    m_primary_tone = tone;
    statusWasChanged();
}

void PanelChrome::setSecondary(const QString& key,
                               const QString& text,
                               const QString& tool_tip,
                               StatusTone tone) {
    const auto found = std::ranges::find_if(m_secondaries, [&key](const StatusSecondaryItem& item) {
        return item.key == key;
    });
    if (found == m_secondaries.end()) {
        if (text.isEmpty()) {
            return;
        }
        m_secondaries.append(
            StatusSecondaryItem{.key = key, .text = text, .tool_tip = tool_tip, .tone = tone});
    } else if (text.isEmpty()) {
        m_secondaries.erase(found);
    } else if (found->text != text || found->tool_tip != tool_tip || found->tone != tone) {
        found->text = text;
        found->tool_tip = tool_tip;
        found->tone = tone;
    } else {
        return;
    }
    statusWasChanged();
}

void PanelChrome::setLegend(const QList<StatusLegendEntry>& entries) {
    if (entries.isEmpty() && m_legend.isEmpty()) {
        return;
    }
    m_legend = entries;
    statusWasChanged();
}

void PanelChrome::clearStatus() {
    if (!hasStatus()) {
        return;
    }
    m_primary.clear();
    m_primary_tool_tip.clear();
    m_primary_tone = StatusTone::Normal;
    m_secondaries.clear();
    m_legend.clear();
    statusWasChanged();
}

QString PanelChrome::primary() const {
    return m_primary;
}

QString PanelChrome::primaryToolTip() const {
    return m_primary_tool_tip.isEmpty() ? m_primary : m_primary_tool_tip;
}

StatusTone PanelChrome::primaryTone() const {
    return m_primary_tone;
}

QList<StatusSecondaryItem> PanelChrome::secondaries() const {
    return m_secondaries;
}

QList<StatusLegendEntry> PanelChrome::legend() const {
    return m_legend;
}

bool PanelChrome::hasStatus() const {
    return !m_primary.isEmpty() || !m_secondaries.isEmpty() || !m_legend.isEmpty();
}

void PanelChrome::createFooterContainer() {
    auto* container = new QWidget(m_owner.data());
    container->setObjectName(QString::fromLatin1(kFooterContainerName));
    container->setProperty(kFooterChromeProperty, QVariant::fromValue(static_cast<QObject*>(this)));
    // Only a footer row shows it; left on the owner it would be drawn over the panel's corner.
    container->hide();
    m_footer_layout = new QHBoxLayout(container);
    m_footer_layout->setContentsMargins(
        ui::kMarginNone, ui::kMarginNone, ui::kMarginNone, ui::kMarginNone);
    m_footer_layout->setSpacing(ui::kSpacingMedium);
    m_footer_actions = container;
}

void PanelChrome::addFooterWidget(QWidget* widget, FooterRole role) {
    if (widget == nullptr) {
        return;
    }
    if (m_footer_actions.isNull()) {
        createFooterContainer();
    }
    if (m_footer_layout->indexOf(widget) >= 0) {
        return;
    }
    // After every widget of this role or an earlier one: role order, and the order added within
    // a role. Read off the widgets themselves, so one the panel deletes leaves nothing stale.
    const int rank = static_cast<int>(role);
    const auto rank_at = [this](int at) {
        const QWidget* placed = m_footer_layout->itemAt(at)->widget();
        return placed == nullptr ? 0 : placed->property(kFooterRoleProperty).toInt();
    };
    int index = 0;
    while (index < m_footer_layout->count() && rank_at(index) <= rank) {
        ++index;
    }
    widget->setProperty(kFooterRoleProperty, rank);
    m_footer_layout->insertWidget(index, widget);
    Q_EMIT footerChanged();
    notifyHub();
}

QWidget* PanelChrome::footerActions() const {
    return m_footer_actions.data();
}

PanelChrome* activePanelChrome(const QWidget* root) {
    if (root == nullptr) {
        return nullptr;
    }
    return deepestShown(root, [](const PanelChrome& /*chrome*/) { return true; });
}

// ---- PanelChromeHub ----

PanelChromeHub* PanelChromeHub::instance() {
    // Owned by the application, so it goes with it; a later test application gets a new one.
    static QPointer<PanelChromeHub> hub;
    if (hub.isNull()) {
        hub = new PanelChromeHub();
        hub->setParent(QCoreApplication::instance());
    }
    return hub.data();
}

void PanelChromeHub::notify() {
    // A tab switch shows one page and hides another, each with its chromes: one look afterwards.
    if (m_pending) {
        return;
    }
    m_pending = true;
    QTimer::singleShot(0, this, [this] {
        m_pending = false;
        Q_EMIT activeChromeMayHaveChanged();
    });
}

// ---- PanelStatusStrip ----

PanelStatusStrip::PanelStatusStrip(QWidget* parent) : QWidget(parent) {
    setAccessibleName(tr("Panel status"));
    setContentsMargins(ui::kMarginTight, ui::kMarginNone, ui::kMarginTight, ui::kMarginNone);
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
}

void PanelStatusStrip::showChrome(PanelChrome* chrome) {
    if (chrome != m_chrome.data()) {
        disconnect(m_status_connection);
        m_chrome = chrome;
        if (chrome != nullptr) {
            m_status_connection = connect(chrome, &PanelChrome::statusChanged, this, [this] {
                updateGeometry();
                relayout();
            });
        }
    }
    updateGeometry();
    relayout();
}

PanelChrome* PanelStatusStrip::chrome() const {
    return m_chrome.data();
}

bool PanelStatusStrip::legendShown() const {
    return m_legend_shown;
}

bool PanelStatusStrip::secondariesShown() const {
    return m_secondaries_shown;
}

QString PanelStatusStrip::displayedPrimary() const {
    return m_displayed_primary;
}

int PanelStatusStrip::legendGap() const {
    // A legend alone starts where the primary would.
    return m_chrome->primary().isEmpty() ? 0 : kGroupGap;
}

int PanelStatusStrip::legendWidth() const {
    if (m_chrome.isNull() || m_chrome->legend().isEmpty()) {
        return 0;
    }
    const QFontMetrics metrics = fontMetrics();
    int width = legendGap() - kItemGap;
    const QList<StatusLegendEntry> entries = m_chrome->legend();
    for (const StatusLegendEntry& entry : entries) {
        width += kItemGap + kLegendDotDiameter + kDotLabelGap +
                 metrics.horizontalAdvance(entry.label);
    }
    return width;
}

int PanelStatusStrip::secondariesWidth() const {
    if (m_chrome.isNull() || m_chrome->secondaries().isEmpty()) {
        return 0;
    }
    const QFontMetrics metrics = fontMetrics();
    int width = kGroupGap - kItemGap;
    const QList<StatusSecondaryItem> items = m_chrome->secondaries();
    for (const StatusSecondaryItem& item : items) {
        width += kItemGap + metrics.horizontalAdvance(item.text);
    }
    return width;
}

int PanelStatusStrip::stripHeight() const {
    const QMargins margins = contentsMargins();
    return std::max(fontMetrics().height(), kLegendDotDiameter) + margins.top() + margins.bottom();
}

QSize PanelStatusStrip::sizeHint() const {
    const int primary = m_chrome.isNull() ? 0
                                          : fontMetrics().horizontalAdvance(m_chrome->primary());
    const int content = primary + legendWidth() + secondariesWidth();
    const QMargins margins = contentsMargins();
    return {content == 0 ? 0 : content + margins.left() + margins.right(), stripHeight()};
}

QSize PanelStatusStrip::minimumSizeHint() const {
    if (m_chrome.isNull() || m_chrome->primary().isEmpty()) {
        return {0, stripHeight()};
    }
    // A short, shortened primary: everything else drops before it, so a narrow window keeps it.
    const QFontMetrics metrics = fontMetrics();
    const int primary = std::min(metrics.horizontalAdvance(m_chrome->primary()),
                                 metrics.averageCharWidth() * kPrimaryFewestCharacters);
    const QMargins margins = contentsMargins();
    return {primary + margins.left() + margins.right(), stripHeight()};
}

void PanelStatusStrip::relayout() {
    const QString primary = m_chrome.isNull() ? QString() : m_chrome->primary();
    const QFontMetrics metrics = fontMetrics();
    const QRect area = contentsRect();
    const int room = area.width();
    const int primary_width = metrics.horizontalAdvance(primary);
    const int legend = legendWidth();
    const int secondaries = secondariesWidth();
    // The budget: the legend drops first, then the secondaries, and only then does the primary
    // shorten (in its middle, keeping a path's drive and its last folder or count).
    m_legend_shown = legend > 0 && primary_width + legend + secondaries <= room;
    m_secondaries_shown = secondaries > 0 && primary_width + secondaries <= room;
    const int primary_room = room - (m_legend_shown ? legend : 0) -
                             (m_secondaries_shown ? secondaries : 0);
    m_displayed_primary =
        primary_width <= primary_room
            ? primary
            : metrics.elidedText(primary, Qt::ElideMiddle, std::max(0, primary_room));
    m_primary_rect = QRect(
        area.left(), area.top(), metrics.horizontalAdvance(m_displayed_primary), area.height());
    refreshToolTip();
    update();
}

void PanelStatusStrip::refreshToolTip() {
    // Everything the section holds, whatever the budget dropped.
    QStringList lines;
    if (!m_chrome.isNull()) {
        if (!m_chrome->primary().isEmpty()) {
            lines << itemToolTip(m_chrome->primary(), m_chrome->primaryToolTip());
        }
        const QList<StatusSecondaryItem> items = m_chrome->secondaries();
        for (const StatusSecondaryItem& item : items) {
            lines << itemToolTip(item.text, item.tool_tip);
        }
        const QList<StatusLegendEntry> entries = m_chrome->legend();
        for (const StatusLegendEntry& entry : entries) {
            lines << itemToolTip(entry.label, entry.tool_tip);
        }
    }
    const QString all = lines.join(QLatin1Char('\n'));
    setToolTip(ui::asLiteralRichText(all));
    setAccessibleDescription(lines.join(QStringLiteral("; ")));
}

void PanelStatusStrip::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    relayout();
}

void PanelStatusStrip::paintLegend(QPainter& painter, int left) const {
    const QFontMetrics metrics = fontMetrics();
    const QRect area = contentsRect();
    const QColor text = palette().color(QPalette::WindowText);
    QColor outline = text;
    outline.setAlpha(kLegendOutlineAlpha);
    int x = left + legendGap();
    const QList<StatusLegendEntry> entries = m_chrome->legend();
    for (const StatusLegendEntry& entry : entries) {
        QRect dot(0, 0, kLegendDotDiameter, kLegendDotDiameter);
        dot.moveCenter(QRect(x, area.top(), kLegendDotDiameter, area.height()).center());
        painter.setPen(QPen(outline, 1));
        painter.setBrush(entry.colour);
        painter.drawEllipse(dot);
        x += kLegendDotDiameter + kDotLabelGap;
        const int label_width = metrics.horizontalAdvance(entry.label);
        painter.setPen(text);
        painter.drawText(QRect(x, area.top(), label_width, area.height()), kTextFlags, entry.label);
        x += label_width + kItemGap;
    }
}

void PanelStatusStrip::paintSecondaries(QPainter& painter) const {
    const QFontMetrics metrics = fontMetrics();
    const QRect area = contentsRect();
    const QList<StatusSecondaryItem> items = m_chrome->secondaries();
    const QColor normal = palette().color(QPalette::WindowText);
    int right = area.left() + area.width();
    for (const StatusSecondaryItem& item : std::views::reverse(items)) {
        const int width = metrics.horizontalAdvance(item.text);
        painter.setPen(statusToneColour(item.tone, normal));
        painter.drawText(QRect(right - width, area.top(), width, area.height()),
                         kTextFlags,
                         item.text);
        right -= width + kItemGap;
    }
}

void PanelStatusStrip::paintEvent(QPaintEvent* /*event*/) {
    if (m_chrome.isNull()) {
        return;
    }
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    // The status bar's own text color, so the section reads in either theme; a warning or an
    // error in the theme's status color for it.
    painter.setPen(
        statusToneColour(m_chrome->primaryTone(), palette().color(QPalette::WindowText)));
    painter.drawText(m_primary_rect, kTextFlags, m_displayed_primary);
    if (m_legend_shown) {
        paintLegend(painter, m_primary_rect.left() + m_primary_rect.width());
    }
    if (m_secondaries_shown) {
        paintSecondaries(painter);
    }
}

bool PanelStatusStrip::event(QEvent* event) {
    if (event->type() == QEvent::ToolTip && !m_chrome.isNull() && !m_chrome->primary().isEmpty()) {
        const auto* help = dynamic_cast<const QHelpEvent*>(event);
        if (help != nullptr && m_primary_rect.contains(help->pos())) {
            // Over the primary: its own whole text (or the tooltip the panel gave it).
            QToolTip::showText(help->globalPos(),
                               ui::asLiteralRichText(m_chrome->primaryToolTip()),
                               this,
                               m_primary_rect);
            return true;
        }
    }
    const bool handled = QWidget::event(event);
    if (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange) {
        updateGeometry();
        relayout();
    }
    return handled;
}

// ---- PanelFooterHost ----

PanelFooterHost::PanelFooterHost(QWidget* parent)
    : QWidget(parent), m_layout(new QHBoxLayout(this)) {
    setObjectName(QStringLiteral("sakPanelFooterHost"));
    m_layout->setContentsMargins(
        ui::kMarginNone, ui::kMarginNone, ui::kMarginNone, ui::kMarginNone);
    m_layout->setSpacing(ui::kSpacingMedium);
    // Shown while it holds a panel's actions: empty, it would still cost the row a gap.
    hide();
    connect(PanelChromeHub::instance(),
            &PanelChromeHub::activeChromeMayHaveChanged,
            this,
            &PanelFooterHost::refresh);
    PanelChromeHub::instance()->notify();
}

PanelFooterHost::~PanelFooterHost() {
    const auto held = findChildren<QWidget*>(QString::fromLatin1(kFooterContainerName),
                                             Qt::FindDirectChildrenOnly);
    for (QWidget* container : held) {
        const auto* chrome = qobject_cast<PanelChrome*>(
            container->property(kFooterChromeProperty).value<QObject*>());
        QWidget* owner = chrome == nullptr ? nullptr : chrome->owner();
        // An owner that is this row's page, or holds it, is going too, and its chrome with it.
        if (owner != nullptr && owner != parentWidget() && !owner->isAncestorOf(this)) {
            container->hide();
            container->setParent(owner);
        }
    }
}

PanelChrome* PanelFooterHost::shownChrome() const {
    return m_shown.data();
}

PanelChrome* PanelFooterHost::chooseChrome() const {
    const QWidget* page = parentWidget();
    if (page == nullptr) {
        return nullptr;
    }
    // A sub-tab with a footer row of its own keeps its actions there.
    return deepestShown(page, [this](const PanelChrome& chrome) {
        return nearestFooterHost(chrome.owner()) == this;
    });
}

void PanelFooterHost::showContainer(QWidget* container) {
    const auto held = findChildren<QWidget*>(QString::fromLatin1(kFooterContainerName),
                                             Qt::FindDirectChildrenOnly);
    for (QWidget* other : held) {
        if (other != container) {
            other->hide();
        }
    }
    if (container != nullptr) {
        if (container->parentWidget() != this) {
            m_layout->addWidget(container);
        }
        container->show();
    }
    // Never shown without a page: a parentless host would open as a window of its own.
    if (parentWidget() != nullptr) {
        setVisible(container != nullptr);
    }
}

void PanelFooterHost::refresh() {
    PanelChrome* chosen = chooseChrome();
    m_shown = chosen;
    showContainer(chosen == nullptr ? nullptr : chosen->footerActions());
}

}  // namespace sak
