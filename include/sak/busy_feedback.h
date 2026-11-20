// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <QFutureWatcher>
#include <QString>
#include <QtConcurrent>
#include <QWidget>

#include <cstdint>
#include <functional>
#include <optional>

class QAbstractButton;
class QLabel;
class QProgressBar;
class QPushButton;

/// @file busy_feedback.h
/// @brief The app's one busy pattern (docs/UI_STANDARD.md, "Busy feedback"): the control the
///        person used answers at once, the work runs off the GUI thread, progress counts when the
///        work is countable, anything that can run past a few seconds can be stopped, and a
///        failure is said in place.
namespace sak {

/// A strip that says work is under way where its result will appear: a busy bar (counted when
/// the work is countable), a line saying what is happening, and an optional Stop button. Hidden
/// until start(); finish() hides it again, fail() leaves the reason in view.
class BusyStrip final : public QWidget {
    Q_OBJECT

public:
    explicit BusyStrip(QWidget* parent = nullptr);

    /// Shows the strip at once, busy with no count yet, saying @p text. A non-empty @p stop_text
    /// shows a Stop button with that label, which emits stopRequested().
    void start(const QString& text, const QString& stop_text = {});

    /// Replaces the line of text ("Reading Downloads... 1,204 items").
    void setText(const QString& text);

    /// Counted progress, @p done of @p total. A @p total of 0 or less is busy with no count.
    void setProgress(int done, int total);

    /// The work ended: the strip hides, or, given a @p message ("Stopped: 3 folders were not
    /// read."), keeps that line in view without the bar.
    void finish(const QString& message = {});

    /// The work ended in failure: the bar and Stop go, @p message stays in view in the error style.
    void fail(const QString& message);

    /// True between start() and finish() or fail().
    [[nodiscard]] bool isBusy() const noexcept { return m_busy; }

    /// The line the strip shows now.
    [[nodiscard]] QString text() const;

Q_SIGNALS:
    /// The person pressed Stop. The strip disables the button and says it is stopping; the owner
    /// stops its work and then calls finish() or fail().
    void stopRequested();

private:
    void setErrorLook(bool error);

    QProgressBar* m_bar{nullptr};
    QLabel* m_label{nullptr};
    QPushButton* m_stop{nullptr};
    bool m_busy{false};
};

/// Puts @p button into its busy state at once: disabled, with @p busy_text ("Scanning...") in
/// place of its label. setButtonIdle() gives the label back. Calling either twice is harmless.
void setButtonBusy(QAbstractButton* button, const QString& busy_text);

/// Ends setButtonBusy(): the button's own label back, and enabled again.
void setButtonIdle(QAbstractButton* button);

/// How long a synchronous caller's work may take before runWithBusyDialog() shows its dialog: a
/// quick answer (a small folder listed) shows no dialog, only the busy cursor, which is set at
/// once.
inline constexpr int kBusyDialogDelayMs = 200;

/// How often that first wait looks at the work.
inline constexpr int kBusyDialogPollMs = 2;

/// Whether the person may cancel the wait. Cancelling abandons the work, so work that writes
/// (an export) runs to its end without Cancel, and the dialog says so.
enum class BusyCancel : std::uint8_t {
    Allowed,
    NotAllowed,
};

/// The wait under runWithBusyDialog(): true once @p watcher's work has finished, false when the
/// person cancelled (only when @p cancel allows it). The busy cursor shows at once. Work done
/// within kBusyDialogDelayMs returns as a synchronous call would, with no event handled
/// meanwhile; longer work gets a window-modal busy dialog over @p parent saying @p text, whose own
/// loop keeps the window painting.
[[nodiscard]] bool waitForBusyWork(const QFutureWatcherBase& watcher,
                                   QWidget* parent,
                                   const QString& title,
                                   const QString& text,
                                   BusyCancel cancel);

/// For a caller that has to answer before it returns (QWizardPage::validatePage, a menu action
/// that hands its result to a dialog): runs @p work on a pool thread and returns its result, or
/// nothing when the person cancelled, waiting as waitForBusyWork() says. @p work must hold only
/// copies: after a cancel it runs on, unwatched.
/// The Partition Manager's image fingerprint waits the same way.
template <typename T>
[[nodiscard]] std::optional<T> runWithBusyDialog(QWidget* parent,
                                                 const QString& title,
                                                 const QString& text,
                                                 std::function<T()> work,
                                                 BusyCancel cancel = BusyCancel::Allowed) {
    QFutureWatcher<T> watcher;
    watcher.setFuture(QtConcurrent::run(std::move(work)));
    if (!waitForBusyWork(watcher, parent, title, text, cancel)) {
        return std::nullopt;
    }
    return watcher.result();
}

/// runWithBusyDialog() for work that cannot be abandoned: no Cancel, and the result always comes.
template <typename T>
[[nodiscard]] T runWithBusyDialogToEnd(QWidget* parent,
                                       const QString& title,
                                       const QString& text,
                                       std::function<T()> work) {
    QFutureWatcher<T> watcher;
    watcher.setFuture(QtConcurrent::run(std::move(work)));
    // Without Cancel the wait ends only when the work has.
    static_cast<void>(waitForBusyWork(watcher, parent, title, text, BusyCancel::NotAllowed));
    return watcher.result();
}

}  // namespace sak
