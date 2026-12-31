// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file oauth_browser.h
/// @brief Plays the browser at the end of a test's sign-in: a GET to the flow's loopback callback,
///        as the vendor's page would redirect it, on the test's own event loop (the callback
///        server is a QTcpServer on the same thread).

#include <QElapsedTimer>
#include <QHostAddress>
#include <QTcpSocket>
#include <QtTest/QtTest>
#include <QUrl>
#include <QUrlQuery>

namespace sak::test {

/// GETs @p callback (http://127.0.0.1:<port>/path?query) and waits for the answer; returns the
/// raw answer, empty when nothing came back within @p wait_ms.
[[nodiscard]] inline QByteArray visitLoopbackCallback(const QUrl& callback, int wait_ms = 5000) {
    QTcpSocket socket;
    QByteArray answer;
    bool done = false;
    const QByteArray target = callback.toEncoded(QUrl::RemoveScheme | QUrl::RemoveAuthority);
    QObject::connect(&socket, &QTcpSocket::connected, &socket, [&] {
        socket.write("GET " + target + " HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
    });
    QObject::connect(&socket, &QTcpSocket::readyRead, &socket, [&] { answer += socket.readAll(); });
    QObject::connect(&socket, &QTcpSocket::disconnected, &socket, [&] { done = true; });
    QObject::connect(&socket,
                     &QTcpSocket::errorOccurred,
                     &socket,
                     [&](QAbstractSocket::SocketError) { done = true; });
    socket.connectToHost(QHostAddress(QHostAddress::LocalHost),
                         static_cast<quint16>(callback.port()));
    QElapsedTimer timer;
    timer.start();
    while (!done && timer.elapsed() < wait_ms) {
        QTest::qWait(10);
    }
    return answer + socket.readAll();
}

/// The callback a vendor's page would send the browser to: @p redirect_uri with the code and
/// the state the authorize address carried in @p state_param.
[[nodiscard]] inline QUrl vendorRedirect(const QString& redirect_uri,
                                         const QString& code,
                                         const QString& state) {
    QUrl url(redirect_uri);
    QUrlQuery query(url);
    query.addQueryItem(QStringLiteral("code"), code);
    query.addQueryItem(QStringLiteral("state"), state);
    url.setQuery(query);
    return url;
}

/// One query value of @p url.
[[nodiscard]] inline QString queryValue(const QUrl& url, const QString& name) {
    return QUrlQuery(url).queryItemValue(name, QUrl::FullyDecoded);
}

}  // namespace sak::test
