// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file loopback_http_server.h
/// @brief A one-response HTTP/1.1 server on 127.0.0.1, for tests of real downloads.
///
/// runNetworkTransfer blocks the thread that calls it, so a QTcpServer on that thread could never
/// answer. This one is plain Winsock on its own thread. Its body is generated a block at a time as
/// blocking send() drains, so serving 64 MiB holds one 64 KiB block and allocates nothing through
/// Qt: a LargeAllocationCounter around a download sees only the client's allocations.

#pragma once

#include <QByteArray>
#include <QCryptographicHash>
#include <QString>
#include <QUrl>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <winsock2.h>
#include <ws2tcpip.h>

namespace sak::test {

/// Sends all of @p data; false when the client hung up (as one that hit its cap does).
inline bool loopbackSendAll(SOCKET client, const char* data, size_t size) {
    while (size > 0) {
        const int sent = send(client, data, static_cast<int>(size), 0);
        if (sent <= 0) {
            return false;
        }
        data += sent;
        size -= static_cast<size_t>(sent);
    }
    return true;
}

class LoopbackHttpServer {
public:
    /// The byte at @p offset of every body this server sends: a fixed pattern, so a test can hash
    /// the expected content without holding it.
    [[nodiscard]] static char byteAt(qint64 offset) {
        constexpr qint64 kStride = 31;
        constexpr qint64 kOffset = 7;
        constexpr qint64 kByteMask = 0xFF;
        return static_cast<char>((offset * kStride + kOffset) & kByteMask);
    }

    /// SHA-256 of the first @p bytes of the pattern, computed a block at a time.
    [[nodiscard]] static QByteArray patternSha256(qint64 bytes) {
        QCryptographicHash hasher(QCryptographicHash::Sha256);
        QByteArray block;
        for (qint64 done = 0; done < bytes; done += block.size()) {
            block.resize(static_cast<qsizetype>(std::min<qint64>(kBlockBytes, bytes - done)));
            for (qsizetype index = 0; index < block.size(); ++index) {
                block[index] = byteAt(done + index);
            }
            hasher.addData(block);
        }
        return hasher.result();
    }

    explicit LoopbackHttpServer(qint64 body_bytes) {
        WSADATA data{};
        m_started = WSAStartup(MAKEWORD(2, 2), &data) == 0;
        m_listen = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        int length = sizeof(address);
        if (m_listen == INVALID_SOCKET ||
            bind(m_listen, reinterpret_cast<sockaddr*>(&address), length) != 0 ||
            listen(m_listen, 1) != 0 ||
            getsockname(m_listen, reinterpret_cast<sockaddr*>(&address), &length) != 0) {
            return;
        }
        m_port = ntohs(address.sin_port);
        m_thread = std::thread([this, body_bytes]() { serveOne(body_bytes); });
    }

    ~LoopbackHttpServer() {
        if (m_listen != INVALID_SOCKET) {
            closesocket(m_listen);  // ends an accept() still waiting
        }
        if (m_thread.joinable()) {
            m_thread.join();
        }
        if (m_started) {
            WSACleanup();
        }
    }

    LoopbackHttpServer(const LoopbackHttpServer&) = delete;
    LoopbackHttpServer& operator=(const LoopbackHttpServer&) = delete;
    LoopbackHttpServer(LoopbackHttpServer&&) = delete;
    LoopbackHttpServer& operator=(LoopbackHttpServer&&) = delete;

    [[nodiscard]] bool listening() const { return m_port != 0; }

    [[nodiscard]] QUrl url(const QString& name) const {
        return QUrl(QStringLiteral("http://127.0.0.1:%1/%2").arg(m_port).arg(name));
    }

private:
    static constexpr qsizetype kBlockBytes = 64 * 1024;
    static constexpr size_t kMaxRequestBytes = 64 * 1024;

    static bool readRequest(SOCKET client) {
        std::string request;
        char buffer[1024];
        while (request.find("\r\n\r\n") == std::string::npos && request.size() < kMaxRequestBytes) {
            const int got = recv(client, buffer, sizeof(buffer), 0);
            if (got <= 0) {
                return false;
            }
            request.append(buffer, static_cast<size_t>(got));
        }
        return true;
    }

    void serveOne(qint64 body_bytes) {
        const SOCKET client = accept(m_listen, nullptr, nullptr);
        if (client == INVALID_SOCKET) {
            return;
        }
        if (readRequest(client)) {
            const std::string header =
                "HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\nContent-Length: " +
                std::to_string(body_bytes) + "\r\nConnection: close\r\n\r\n";
            std::vector<char> block(static_cast<size_t>(kBlockBytes));
            bool open = loopbackSendAll(client, header.data(), header.size());
            for (qint64 sent = 0; open && sent < body_bytes;) {
                const auto count =
                    static_cast<size_t>(std::min<qint64>(kBlockBytes, body_bytes - sent));
                for (size_t index = 0; index < count; ++index) {
                    block[index] = byteAt(sent + static_cast<qint64>(index));
                }
                open = loopbackSendAll(client, block.data(), count);
                sent += static_cast<qint64>(count);
            }
        }
        shutdown(client, SD_SEND);
        closesocket(client);
    }

    bool m_started{false};
    SOCKET m_listen{INVALID_SOCKET};
    quint16 m_port{0};
    std::thread m_thread;
};

/// One scripted answer: the status line and headers (each line ending "\r\n"; the server adds
/// "Connection: close" and the blank line), then the body in pieces with a pause before each, then
/// an optional hold with the connection open and silent (a stalled server).
struct LoopbackHttpReply {
    std::string head;
    std::vector<std::string> pieces;
    int pause_ms{0};
    int hold_ms{0};
    /// When set, the reply actually sent, made at the moment the request is answered (a reply
    /// that carries what the client sent earlier, such as an OpenID nonce).
    std::function<LoopbackHttpReply()> deferred{};
};

/// A loopback HTTP/1.1 server that answers successive requests from a script, one reply per
/// connection, and records each request it read (head and body), for tests of a client's retries,
/// redirects, deadlines and headers. Plain Winsock on its own thread, like LoopbackHttpServer.
///
/// A reply goes to the connection that sends a request, whichever that is: a client may open a
/// connection it does not use (Qt's network access manager does now and then), and until
/// 2026-11-18 the server took the next accepted connection as the next request, so a spare
/// connection closed unused spent a reply (the following request got the one after its own) and a
/// spare connection held open stalled the script. Connections are watched together and one that
/// closes without a request is dropped without spending a reply (test_ai_live_run, five requests
/// per run, failed about one run in ten that way).
class ScriptedLoopbackHttpServer {
public:
    explicit ScriptedLoopbackHttpServer(std::vector<LoopbackHttpReply> replies)
        : ScriptedLoopbackHttpServer(
              [script = std::move(replies)](quint16) mutable { return std::move(script); }) {}

    /// The script made once the port is known (a reply that names the server's own address,
    /// such as an OpenID discovery document).
    explicit ScriptedLoopbackHttpServer(
        const std::function<std::vector<LoopbackHttpReply>(quint16 port)>& make_replies) {
        WSADATA data{};
        m_started = WSAStartup(MAKEWORD(2, 2), &data) == 0;
        m_listen = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        int length = sizeof(address);
        if (m_listen == INVALID_SOCKET ||
            bind(m_listen, reinterpret_cast<sockaddr*>(&address), length) != 0 ||
            listen(m_listen, SOMAXCONN) != 0 ||
            getsockname(m_listen, reinterpret_cast<sockaddr*>(&address), &length) != 0) {
            return;
        }
        m_port = ntohs(address.sin_port);
        m_thread = std::thread([this, script = make_replies(m_port)]() { serve(script); });
    }

    ~ScriptedLoopbackHttpServer() {
        m_stop = true;
        if (m_listen != INVALID_SOCKET) {
            closesocket(m_listen);  // ends an accept() still waiting
        }
        if (m_thread.joinable()) {
            m_thread.join();
        }
        if (m_started) {
            WSACleanup();
        }
    }

    ScriptedLoopbackHttpServer(const ScriptedLoopbackHttpServer&) = delete;
    ScriptedLoopbackHttpServer& operator=(const ScriptedLoopbackHttpServer&) = delete;
    ScriptedLoopbackHttpServer(ScriptedLoopbackHttpServer&&) = delete;
    ScriptedLoopbackHttpServer& operator=(ScriptedLoopbackHttpServer&&) = delete;

    [[nodiscard]] bool listening() const { return m_port != 0; }
    [[nodiscard]] quint16 port() const { return m_port; }
    [[nodiscard]] QString origin() const {
        return QStringLiteral("http://127.0.0.1:%1").arg(m_port);
    }
    [[nodiscard]] QUrl url(const QString& path) const { return QUrl(origin() + path); }

    /// Every request read so far, head and body, in order.
    [[nodiscard]] std::vector<std::string> requests() const {
        const std::lock_guard<std::mutex> lock(m_mutex);
        return m_requests;
    }

private:
    static constexpr size_t kMaxRequestBytes = 1024 * 1024;
    static constexpr int kSleepStepMs = 10;
    static constexpr long kSelectStepUs = 50'000;  // how often the stop flag is looked at
    static constexpr size_t kHeadEndBytes = 4;     // the blank line: CR LF CR LF
    static constexpr std::string_view kLengthField = "\r\ncontent-length:";
    static constexpr int kDecimal = 10;

    /// The request's head and as much body as its Content-Length names.
    static std::string readRequest(SOCKET client) {
        std::string request;
        char buffer[4096];
        size_t wanted = std::string::npos;
        while (request.size() < kMaxRequestBytes) {
            const size_t head_end = request.find("\r\n\r\n");
            if (head_end != std::string::npos && wanted == std::string::npos) {
                wanted = head_end + kHeadEndBytes + contentLength(request.substr(0, head_end));
            }
            if (wanted != std::string::npos && request.size() >= wanted) {
                break;
            }
            const int got = recv(client, buffer, sizeof(buffer), 0);
            if (got <= 0) {
                break;
            }
            request.append(buffer, static_cast<size_t>(got));
        }
        return request;
    }

    static size_t contentLength(const std::string& head) {
        std::string lower = head;
        std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char ch) {
            return static_cast<char>(std::tolower(ch));
        });
        const size_t at = lower.find(kLengthField);
        if (at == std::string::npos) {
            return 0;
        }
        return static_cast<size_t>(
            std::strtoull(lower.c_str() + at + kLengthField.size(), nullptr, kDecimal));
    }

    void sleepFor(int milliseconds) const {
        for (int slept = 0; slept < milliseconds && !m_stop; slept += kSleepStepMs) {
            std::this_thread::sleep_for(std::chrono::milliseconds(kSleepStepMs));
        }
    }

    void answer(SOCKET client, const LoopbackHttpReply& scripted) const {
        const LoopbackHttpReply reply = scripted.deferred ? scripted.deferred() : scripted;
        const std::string head = reply.head + "Connection: close\r\n\r\n";
        bool open = loopbackSendAll(client, head.data(), head.size());
        for (const std::string& piece : reply.pieces) {
            sleepFor(reply.pause_ms);
            if (!open || m_stop) {
                break;
            }
            open = loopbackSendAll(client, piece.data(), piece.size());
        }
        sleepFor(reply.hold_ms);
    }

    /// @p sockets as a readable-set for select() (FD_SET's do-while trips C4127 under /W4).
    static fd_set readSet(const std::vector<SOCKET>& sockets) {
        fd_set set{};
        set.fd_count = 0;
        for (const SOCKET socket_handle : sockets) {
            if (set.fd_count < static_cast<u_int>(FD_SETSIZE)) {
                set.fd_array[set.fd_count++] = socket_handle;
            }
        }
        return set;
    }

    /// Serves each readable connection: one that sent a request gets the next reply; one that
    /// closed without a request is dropped. Returns how many replies were spent.
    size_t serveReadable(const std::vector<LoopbackHttpReply>& script,
                         size_t next,
                         fd_set* readable,
                         std::vector<SOCKET>* waiting) {
        size_t spent = 0;
        for (auto it = waiting->begin(); it != waiting->end();) {
            const SOCKET client = *it;
            if (!__WSAFDIsSet(client, readable)) {
                ++it;
                continue;
            }
            it = waiting->erase(it);
            const std::string request = readRequest(client);
            if (!request.empty() && next + spent < script.size()) {
                {
                    const std::lock_guard<std::mutex> lock(m_mutex);
                    m_requests.push_back(request);
                }
                answer(client, script[next + spent]);
                ++spent;
                shutdown(client, SD_SEND);
            }
            closesocket(client);
        }
        return spent;
    }

    void serve(const std::vector<LoopbackHttpReply>& script) {
        std::vector<SOCKET> waiting;
        size_t next = 0;
        while (next < script.size() && !m_stop) {
            std::vector<SOCKET> watched = waiting;
            watched.push_back(m_listen);
            fd_set readable = readSet(watched);
            timeval step{0, kSelectStepUs};
            if (select(0, &readable, nullptr, nullptr, &step) == SOCKET_ERROR) {
                break;  // the listening socket was closed: the server is going away
            }
            if (__WSAFDIsSet(m_listen, &readable)) {
                const SOCKET client = accept(m_listen, nullptr, nullptr);
                if (client != INVALID_SOCKET &&
                    waiting.size() + 1 < static_cast<size_t>(FD_SETSIZE)) {
                    waiting.push_back(client);
                } else if (client != INVALID_SOCKET) {
                    closesocket(client);
                }
            }
            next += serveReadable(script, next, &readable, &waiting);
        }
        for (const SOCKET client : waiting) {
            closesocket(client);
        }
    }

    bool m_started{false};
    SOCKET m_listen{INVALID_SOCKET};
    quint16 m_port{0};
    std::atomic<bool> m_stop{false};
    mutable std::mutex m_mutex;
    std::vector<std::string> m_requests;
    std::thread m_thread;
};

}  // namespace sak::test
