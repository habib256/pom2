// Real loopback sockets for the built-in NAT's tests: a listener on a port the
// host chose, and a pump that waits on a condition.
#pragma once

#include "NetworkBackend.h"
#include "SocketCompat.h"

#include <chrono>
#include <cstdint>
#include <thread>

namespace pom2test {

using namespace pom2;

#if POM2_HAS_SOCKETS

struct Listener {
    socket_t fd = kInvalidSocket;
    uint16_t port = 0;
    Listener()
    {
        ensureSocketStack();
        fd = ::socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in a{};
        a.sin_family      = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        socklen_c n = sizeof(a);
        if (!isValidSocket(fd) || ::bind(fd, reinterpret_cast<sockaddr*>(&a), n) != 0 ||
            ::listen(fd, 4) != 0 ||
            ::getsockname(fd, reinterpret_cast<sockaddr*>(&a), &n) != 0) {
            closeHostSocket(fd);
            return;
        }
        setNonBlocking(fd);
        port = netToHost16(a.sin_port);
    }
    ~Listener() { closeHostSocket(fd); }
    socket_t accept() const { return ::accept(fd, nullptr, nullptr); }
};

/// Pump the backend, real time, until `done`; only a hang reaches the bound.
template <class Fn> bool until(NetworkBackend& net, Fn done)
{
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    do {
        net.poll();
        if (done()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    } while (std::chrono::steady_clock::now() < end);
    return false;
}

#endif  // POM2_HAS_SOCKETS

}  // namespace pom2test
