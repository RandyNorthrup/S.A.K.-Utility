// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai_screen_grab.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QPixmap>
#include <QScreen>
#include <QThread>

namespace sak {

std::expected<ai::AiScreenshotToolHandler::ScreenCapture, QString> grabPrimaryScreenPng() {
    // QScreen/QPixmap are GUI-affine: grabbing and encoding off the GUI thread is undefined
    // behavior (a crash), so a worker's call must have been marshalled here by its owner.
    Q_ASSERT(QCoreApplication::instance() != nullptr &&
             QThread::currentThread() == QCoreApplication::instance()->thread());
    QScreen* screen = QGuiApplication::primaryScreen();
    if (screen == nullptr) {
        return std::unexpected(QStringLiteral("No primary screen available"));
    }
    const QPixmap pixmap = screen->grabWindow(0);
    if (pixmap.isNull()) {
        return std::unexpected(QStringLiteral("Screen capture returned empty image"));
    }
    ai::AiScreenshotToolHandler::ScreenCapture capture;
    {
        QBuffer png_buffer(&capture.png);
        if (!png_buffer.open(QIODevice::WriteOnly) || !pixmap.save(&png_buffer, "PNG")) {
            return std::unexpected(QStringLiteral("Failed to encode screenshot as PNG"));
        }
    }
    capture.width = pixmap.width();
    capture.height = pixmap.height();
    return capture;
}

}  // namespace sak
