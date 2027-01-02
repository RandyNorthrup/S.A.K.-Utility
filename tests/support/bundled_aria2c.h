// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file bundled_aria2c.h
/// @brief Checks of the aria2c this repository ships, run with the arguments the app gives it.
///
/// Two places start aria2c (UupIsoBuilder and the image download) and each writes its own argument
/// list. aria2c ends at once, with nothing downloaded, when it does not know an argument, and it is
/// built here without the protocols S.A.K. does not use (tools/uup/aria2/BUILD-NOTES.md), which
/// takes their options away too. SAK_ARIA2C_PATH is tools/uup/aria2c.exe of this checkout.

#include "sak/process_runner.h"

#include "loopback_http_server.h"

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QRegularExpression>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>

#include <string>

namespace sak::test {

inline constexpr int kAria2cCheckTimeoutMs = 60'000;

inline QString bundledAria2cPath() {
    return QDir::cleanPath(QStringLiteral(SAK_ARIA2C_PATH));
}

/// Empty when the shipped aria2c knows every one of @p args; else what it said. With --version it
/// reads the whole command line, prints its version and ends, so nothing is downloaded.
inline QString bundledAria2cRefuses(const QStringList& args) {
    const sak::ProcessResult run = sak::runProcess(bundledAria2cPath(),
                                                   args + QStringList{QStringLiteral("--version")},
                                                   kAria2cCheckTimeoutMs);
    if (run.exit_code == 0 && run.std_out.startsWith(QStringLiteral("aria2 version "))) {
        return {};
    }
    return QStringLiteral("exit code %1: %2").arg(run.exit_code).arg(run.std_out + run.std_err);
}

/// What the shipped aria2c can do, in its own words ("HTTPS", "GZip", ...).
inline QStringList bundledAria2cFeatures() {
    const sak::ProcessResult run =
        sak::runProcess(bundledAria2cPath(), {QStringLiteral("--version")}, kAria2cCheckTimeoutMs);
    static const QRegularExpression line(QStringLiteral("Enabled Features: ([^\r\n]*)"));
    return line.match(run.std_out).captured(1).split(QStringLiteral(", "), Qt::SkipEmptyParts);
}

/// A Metalink document that names one more file, other.bin, on this PC's @p port. An aria2c that
/// follows Metalinks saves the document and then other.bin beside it, a file nobody asked for.
inline QByteArray metalinkNamingAnotherFile(quint16 port) {
    return "<?xml version=\"1.0\"?><metalink xmlns=\"urn:ietf:params:xml:ns:metalink\">"
           "<file name=\"other.bin\"><url>http://127.0.0.1:" +
           QByteArray::number(port) + "/other.bin</url></file></metalink>";
}

/// The reply that serves @p content as a Metalink.
inline LoopbackHttpReply metalinkReply(const QByteArray& content) {
    return {.head =
                "HTTP/1.1 200 OK\r\nContent-Type: application/metalink4+xml\r\n"
                "Content-Length: " +
                std::to_string(content.size()) + "\r\n",
            .pieces = {content.toStdString()}};
}

/// A home folder whose aria2.conf says dry-run, for as long as it lives: an aria2c that reads the
/// user's configuration then reports success and writes no file. That file can also name programs
/// for aria2c to start, and S.A.K. starts aria2c elevated.
class PlantedAria2Config {
public:
    PlantedAria2Config() : m_had_home(qEnvironmentVariableIsSet("HOME")), m_home(qgetenv("HOME")) {
        QFile config(m_folder.filePath(QStringLiteral(".aria2/aria2.conf")));
        m_ready = m_folder.isValid() && QDir(m_folder.path()).mkpath(QStringLiteral(".aria2")) &&
                  config.open(QIODevice::WriteOnly) && config.write("dry-run=true\n") > 0 &&
                  qputenv("HOME", QDir::toNativeSeparators(m_folder.path()).toLocal8Bit());
    }

    ~PlantedAria2Config() {
        if (m_had_home) {
            qputenv("HOME", m_home);
        } else {
            qunsetenv("HOME");
        }
    }

    PlantedAria2Config(const PlantedAria2Config&) = delete;
    PlantedAria2Config& operator=(const PlantedAria2Config&) = delete;
    PlantedAria2Config(PlantedAria2Config&&) = delete;
    PlantedAria2Config& operator=(PlantedAria2Config&&) = delete;

    [[nodiscard]] bool ready() const { return m_ready; }

private:
    QTemporaryDir m_folder;
    bool m_had_home{false};
    QByteArray m_home;
    bool m_ready{false};
};

}  // namespace sak::test
