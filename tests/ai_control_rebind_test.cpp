// POM2 — GPL-3.0-or-later
//
// ai_control_rebind — the AI control server's Stop then Start on the SAME
// port, after it served a connection, on every platform CI builds (it is in
// the portable subset, tests/cmake/Pom2PortableTests.cmake, so the Windows
// job runs it too).
//
// Why Windows matters: the listener is bound with SO_EXCLUSIVEADDRUSE there
// (SocketCompat.h trap 6), and [B] Microsoft, "Using SO_REUSEADDR and
// SO_EXCLUSIVEADDRUSE", says such a port cannot be bound again while a
// connection it accepted is still active; the cure it names is the graceful
// close — shutdown(SD_SEND), then recv until 0 — which the server does since
// 2026-12-22 (`finishSendingAndDrain`, SocketUtil.h). ai_control_server_smoke
// runs the same sequence, but on POSIX only; this one uses SocketCompat.h's
// helpers and nothing else, so the same source builds under MSVC.
//
// Each round: start on the port, one client sends GET /status and reads the
// answer to the server's close (as curl does), stop, and the next round
// starts again at once — no sleep between a stop and the next bind.

#include "AiControlServer.h"
#include "AudioDevice.h"
#include "EmulationController.h"
#include "SocketCompat.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace {
int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); ++g_fail; } } while (0)

// A port free on 127.0.0.1 now: bound, read back, closed. Never connected,
// so it leaves no TIME_WAIT behind on any platform.
uint16_t freeLoopbackPort()
{
    pom2::socket_t s = ::socket(AF_INET, SOCK_STREAM, 0);
    if (!pom2::isValidSocket(s)) return 0;
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    uint16_t port = 0;
    if (::bind(s, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0) {
        pom2::socklen_c len = sizeof a;
        if (::getsockname(s, reinterpret_cast<sockaddr*>(&a), &len) == 0) port = ntohs(a.sin_port);
    }
    pom2::closeHostSocket(s);
    return port;
}

// One request, read to the server's close. The status code, or 0.
int getStatus(uint16_t port)
{
    pom2::socket_t s = ::socket(AF_INET, SOCK_STREAM, 0);
    if (!pom2::isValidSocket(s)) return 0;
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = htons(port);
    if (::connect(s, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) {
        pom2::closeHostSocket(s);
        return 0;
    }
    const std::string req = "GET /status HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n";
    if (pom2::sendSocket(s, req.data(), req.size()) != static_cast<pom2::iolen_t>(req.size())) {
        pom2::closeHostSocket(s);
        return 0;
    }
    std::string reply;
    char buf[4096];
    while (pom2::waitSocket(s, pom2::SocketWait::Read, 5000) == pom2::WaitResult::Ready) {
        const pom2::iolen_t n = pom2::recvSocket(s, buf, sizeof buf);
        if (n <= 0) break;                                  // the server's FIN
        reply.append(buf, static_cast<std::size_t>(n));
    }
    pom2::closeHostSocket(s);
    int code = 0;
    if (reply.compare(0, 9, "HTTP/1.1 ") == 0) code = std::atoi(reply.c_str() + 9);
    return code;
}
}  // namespace

int main()
{
    pom2::ensureSocketStack();
    EmulationController ctrl(AudioDevice::OutputMode::Offline);
    ctrl.setMode(EmulationController::Mode::Stopped);
    pom2::AiControlServer srv;
    srv.attach(&ctrl, nullptr, nullptr, nullptr);

    const uint16_t port = freeLoopbackPort();
    CHECK(port != 0);
    for (int round = 0; port != 0 && round < 3; ++round) {
        const bool bound = srv.start(port);
        CHECK(bound && "the server could not re-bind its own port after a served connection");
        if (!bound) break;
        CHECK(getStatus(port) == 200);
        CHECK(getStatus(port) == 200);                      // two clients a round
        srv.stop();
    }

    if (g_fail) {
        std::fprintf(stderr, "ai_control_rebind: %d failure(s)\n", g_fail);
        return 1;
    }
    std::puts("ai_control_rebind: PASS");
    return 0;
}
