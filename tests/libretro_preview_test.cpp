// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
//
// libretro_preview — the Disk Library's hover thumbnail (LibretroPreview.h)
// lets go of a download when its owner goes away. The window's destructor
// waits for the job's future; before the cancel flag, quitting after a hover
// on a slow network waited for curl's own time-out (6 s a download, two
// downloads a disk). The slow network is a local proxy that takes the
// connection and never answers: nothing leaves the machine.
//
// POSIX only (a loopback listener and https_proxy; registered under UNIX);
// skipped (77) where curl is not installed or never reached the proxy.

#define STB_IMAGE_IMPLEMENTATION
#include "LibretroPreview.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>

#ifdef _WIN32
int main() { return 77; }
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

int main()
{
    namespace fs = std::filesystem;
    using Clock = std::chrono::steady_clock;
    const int listener = ::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t length = sizeof address;
    if (listener < 0 || ::bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof address) != 0 ||
        ::listen(listener, 4) != 0 ||
        ::getsockname(listener, reinterpret_cast<sockaddr*>(&address), &length) != 0) {
        std::fprintf(stderr, "no loopback listener\n");
        return 77;
    }
    const std::string proxy = "http://127.0.0.1:" + std::to_string(ntohs(address.sin_port));
    ::setenv("https_proxy", proxy.c_str(), 1);
    ::setenv("HTTPS_PROXY", proxy.c_str(), 1);
    ::unsetenv("no_proxy");
    ::unsetenv("NO_PROXY");

    const fs::path dir = fs::temp_directory_path() /
        ("pom2-libretro-preview-" + std::to_string(Clock::now().time_since_epoch().count()));
    fs::create_directories(dir);
    struct Cleanup {
        fs::path dir;
        ~Cleanup() { std::error_code ec; fs::remove_all(dir, ec); }
    } cleanup{dir};
    { std::ofstream(dir / "game.dsk", std::ios::binary) << std::string(143360, '\0'); }

    auto cancel = std::make_shared<std::atomic<bool>>(false);
    const auto start = Clock::now();
    auto job = std::async(std::launch::async, [&] {
        return pom2::thumbnail::loadFrom(pom2::utf8(dir / "game.dsk"), true, dir / "cache", cancel.get());
    });
    // curl reaching the proxy: the download is under way.
    pollfd waiting{listener, POLLIN, 0};
    if (::poll(&waiting, 1, 4000) != 1) {
        std::fprintf(stderr, "curl did not reach the proxy (not installed?)\n");
        job.wait();
        return 77;
    }
    const int peer = ::accept(listener, nullptr, nullptr);
    cancel->store(true);
    const auto cancelled = Clock::now();
    job.wait();
    const auto waited = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - cancelled).count();
    if (peer >= 0) ::close(peer);
    ::close(listener);
    const auto total = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count();
    // The poll gives the download 15 ms; the stop waits up to 200 ms for curl.
    if (waited > 1500) {
        std::fprintf(stderr, "FAIL: the cancelled download held its owner %lld ms (%lld in all)\n",
                     static_cast<long long>(waited), static_cast<long long>(total));
        return 1;
    }
    if (!job.get().rgba.empty()) {
        std::fprintf(stderr, "FAIL: a picture came out of a cancelled download\n");
        return 1;
    }
    std::printf("cancelled download returned in %lld ms\n", static_cast<long long>(waited));
    return 0;
}
#endif
