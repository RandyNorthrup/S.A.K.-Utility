// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file panel_sub_tabs.h
/// @brief The one sub-tab row of a panel's page: the theme's sub-tab bar (no icons, inside the
/// page's 12 px margin, as every other panel's), each page added by title, and a page that can
/// be built the first time it is opened rather than with the panel.
///
/// A page's status and footer actions are its own sak::PanelChrome's: the deepest visible
/// chrome wins, so the page on screen speaks in the status bar and the page's Log footer row.

#pragma once

#include <QHash>
#include <QString>
#include <QTabWidget>

#include <functional>

namespace sak {

class PanelSubTabs final : public QTabWidget {
    Q_OBJECT

public:
    /// Builds a page's content into @p page, an empty widget already in the row, and returns it.
    using PageFactory = std::function<QWidget*(QWidget* page)>;

    /// @p name and @p description are what a screen reader says for the row.
    PanelSubTabs(const QString& name, const QString& description, QWidget* parent);
    /// Says nothing while its pages go: QTabWidget reports a current page as each is removed, and
    /// the owner it would tell (and this row's own pending builds) may be partly gone by then.
    ~PanelSubTabs() override;

    PanelSubTabs(const PanelSubTabs&) = delete;
    PanelSubTabs& operator=(const PanelSubTabs&) = delete;
    PanelSubTabs(PanelSubTabs&&) = delete;
    PanelSubTabs& operator=(PanelSubTabs&&) = delete;

    /// Adds @p page under @p title; returns its index.
    int addPage(const QString& title, QWidget* page);
    /// Adds a page under @p title that @p build fills the first time it is selected; until then
    /// an empty page holds its place. Returns its index.
    int addPage(const QString& title, PageFactory build);
    /// Fills the page at @p index now if it is still waiting for its first selection (its own
    /// PageFactory, once), without selecting it; nothing for a page already built.
    void buildPage(int index);

private:
    void buildIfPending(int index);

    /// The pages not built yet, by the empty page that holds each one's place.
    QHash<QWidget*, PageFactory> m_pending;
};

}  // namespace sak
