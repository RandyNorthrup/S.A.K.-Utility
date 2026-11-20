// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/busy_feedback.h"

#include "sak/style_constants.h"

#include <QAbstractButton>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QProgressBar>
#include <QProgressDialog>
#include <QPushButton>
#include <QThread>
#include <QVariant>

namespace sak {

namespace {

/// The busy bar's width: enough for Qt's moving block to read as motion, short enough to leave
/// the line of text most of the strip.
constexpr int kBusyBarWidthPx = 140;

/// The property a busy button keeps its own label in while it shows its busy text.
constexpr const char* kIdleLabelProperty = "sakIdleLabel";

}  // namespace

BusyStrip::BusyStrip(QWidget* parent)
    : QWidget(parent)
    , m_bar(new QProgressBar(this))
    , m_label(new QLabel(this))
    , m_stop(new QPushButton(tr("Stop"), this)) {
    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(ui::kMarginNone, ui::kMarginTiny, ui::kMarginNone, ui::kMarginTiny);
    layout->setSpacing(ui::kSpacingMedium);

    m_bar->setTextVisible(false);
    m_bar->setFixedWidth(kBusyBarWidthPx);
    m_bar->setFixedHeight(ui::kUiProgressBarHeight);
    m_bar->setAccessibleName(tr("Progress"));
    layout->addWidget(m_bar);

    m_label->setTextFormat(Qt::PlainText);
    m_label->setWordWrap(true);
    layout->addWidget(m_label, 1);

    m_stop->setStyleSheet(ui::kDangerButtonStyle);
    m_stop->setVisible(false);
    connect(m_stop, &QPushButton::clicked, this, [this] {
        m_stop->setEnabled(false);
        m_label->setText(tr("Stopping..."));
        Q_EMIT stopRequested();
    });
    layout->addWidget(m_stop);

    setVisible(false);
}

void BusyStrip::start(const QString& text, const QString& stop_text) {
    m_busy = true;
    setErrorLook(false);
    m_bar->setRange(0, 0);
    m_bar->setTextVisible(false);
    m_bar->setVisible(true);
    m_label->setText(text);
    if (!stop_text.isEmpty()) {
        m_stop->setText(stop_text);
    }
    m_stop->setEnabled(true);
    m_stop->setVisible(!stop_text.isEmpty());
    setVisible(true);
}

void BusyStrip::setText(const QString& text) {
    if (m_busy && !m_stop->isHidden() && !m_stop->isEnabled()) {
        return;  // Stopping: keep saying so until the owner ends the work.
    }
    m_label->setText(text);
}

void BusyStrip::setProgress(int done, int total) {
    // UI standard section 19: a counted job shows its percentage; a busy bar shows none.
    if (total <= 0) {
        m_bar->setRange(0, 0);
        m_bar->setTextVisible(false);
        return;
    }
    m_bar->setRange(0, total);
    m_bar->setValue(qBound(0, done, total));
    m_bar->setTextVisible(true);
}

void BusyStrip::finish(const QString& message) {
    m_busy = false;
    setErrorLook(false);
    m_bar->setVisible(false);
    m_stop->setVisible(false);
    m_label->setText(message);
    setVisible(!message.isEmpty());
}

void BusyStrip::fail(const QString& message) {
    m_busy = false;
    m_bar->setVisible(false);
    m_stop->setVisible(false);
    m_label->setText(message);
    setErrorLook(true);
    setVisible(true);
}

QString BusyStrip::text() const {
    return m_label->text();
}

void BusyStrip::setErrorLook(bool error) {
    m_label->setStyleSheet(error ? ui::warningPanelStyle() : QString());
}

void setButtonBusy(QAbstractButton* button, const QString& busy_text) {
    Q_ASSERT(button);
    if (!button->property(kIdleLabelProperty).isValid()) {
        button->setProperty(kIdleLabelProperty, button->text());
    }
    button->setText(busy_text);
    button->setEnabled(false);
}

void setButtonIdle(QAbstractButton* button) {
    Q_ASSERT(button);
    const QVariant idle = button->property(kIdleLabelProperty);
    if (idle.isValid()) {
        button->setText(idle.toString());
        button->setProperty(kIdleLabelProperty, QVariant());
    }
    button->setEnabled(true);
}

bool waitForBusyWork(const QFutureWatcherBase& watcher,
                     QWidget* parent,
                     const QString& title,
                     const QString& text,
                     BusyCancel cancel) {
    QGuiApplication::setOverrideCursor(Qt::BusyCursor);
    // A quick answer flashes nothing and handles no event, as the synchronous call it replaces
    // did: no timer or click can re-enter the caller while it waits this long at most.
    QElapsedTimer waited;
    waited.start();
    while (!watcher.isFinished() && waited.elapsed() < kBusyDialogDelayMs) {
        QThread::msleep(kBusyDialogPollMs);
    }
    QGuiApplication::restoreOverrideCursor();
    if (watcher.isFinished()) {
        return true;
    }
    const bool can_cancel = cancel == BusyCancel::Allowed;
    QProgressDialog busy(text, can_cancel ? QObject::tr("Cancel") : QString(), 0, 0, parent);
    if (!can_cancel) {
        busy.setCancelButton(nullptr);
    }
    busy.setWindowTitle(title);
    busy.setWindowModality(Qt::WindowModal);
    busy.setMinimumDuration(0);
    // The finished signal is delivered by this dialog's own loop, so it cannot be missed here.
    QObject::connect(&watcher, &QFutureWatcherBase::finished, &busy, &QProgressDialog::accept);
    while (busy.exec() != QDialog::Accepted) {
        if (can_cancel) {
            return false;
        }
        // Escape or the close box on work that cannot be abandoned: keep waiting.
    }
    return true;
}

}  // namespace sak
