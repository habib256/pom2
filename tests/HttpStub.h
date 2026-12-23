// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.

// HttpStub — a small HTTP server for tests that download, and the helpers
// around it: environment variables for the curl a resolve starts, a redirect
// answer.

#ifndef POM2_TEST_HTTP_STUB_H
#define POM2_TEST_HTTP_STUB_H

#include "SocketUtil.h"

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <string>
#include <thread>

namespace pom2test {

#if POM2_HAS_SOCKETS
/// An HTTP/1.0 server on 127.0.0.1 answering each request line's path with
/// whatever `answer` returns, and counting the connections it took.
struct HttpStub {
    std::function<std::string(const std::string&)> answer;
    pom2::socket_t listenFd = pom2::kInvalidSocket;
    uint16_t port = 0;
    std::atomic<bool> stop{false};
    std::atomic<int> connections{0};
    std::thread th;

    bool start()
    {
        pom2::ensureSocketStack();
        listenFd = ::socket(AF_INET, SOCK_STREAM, 0);
        if (!pom2::isValidSocket(listenFd)) return false;
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (::bind(listenFd, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) return false;
        pom2::socklen_c al = sizeof a;
        if (::getsockname(listenFd, reinterpret_cast<sockaddr*>(&a), &al) != 0) return false;
        port = ntohs(a.sin_port);
        if (::listen(listenFd, 8) != 0) return false;
        th = std::thread([this] {
            while (!stop.load()) {
                if (pom2::waitSocket(listenFd, pom2::SocketWait::Read, 50) != pom2::WaitResult::Ready)
                    continue;
                pom2::socket_t c = ::accept(listenFd, nullptr, nullptr);
                if (!pom2::isValidSocket(c)) continue;
                connections.fetch_add(1);
                std::string req;
                char buf[1024];
                while (req.find("\r\n\r\n") == std::string::npos && req.size() < 16384) {
                    if (pom2::waitSocket(c, pom2::SocketWait::Read, 2000) != pom2::WaitResult::Ready) break;
                    const auto r = ::recv(c, buf, sizeof buf, 0);
                    if (r <= 0) break;
                    req.append(buf, static_cast<std::size_t>(r));
                }
                const auto sp = req.find(' ');
                const auto sp2 = sp == std::string::npos ? sp : req.find(' ', sp + 1);
                const std::string path = sp2 == std::string::npos ? "" : req.substr(sp + 1, sp2 - sp - 1);
                const std::string out = answer(path);
                pom2::sendNoSignal(c, reinterpret_cast<const uint8_t*>(out.data()), out.size());
                pom2::shutdownSend(c);
                pom2::closeHostSocket(c);
            }
        });
        return true;
    }
    ~HttpStub()
    {
        stop.store(true);
        if (th.joinable()) th.join();
        pom2::closeHostSocket(listenFd);
    }
};

/// An environment variable for the curl the resolve starts ("" = absent to
/// curl and to mediaProxyFor alike).
inline void setVar(const char* name, const std::string& value)
{
#ifdef _WIN32
    _putenv_s(name, value.c_str());
#else
    ::setenv(name, value.c_str(), 1);
#endif
}

inline std::string httpRedirect(const std::string& to)
{
    return "HTTP/1.0 302 Found\r\nLocation: " + to + "\r\nContent-Length: 0\r\n\r\n";
}
#endif

} // namespace pom2test

#endif // POM2_TEST_HTTP_STUB_H
