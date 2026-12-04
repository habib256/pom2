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

// pom2_adt — POM2 as the host of a REAL Apple II over a serial cable:
// serve one or two ProDOS-order images (.po, .hdv) as VSDrive volumes
// (AdtServer.h). docs/adt_server_plan.md has the plan and what is not done.

#include "AdtServer.h"
#include "SerialPort.h"
#include "Utf8Args.h"

#include <atomic>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace {

std::atomic<bool> gStop{false};
void onSignal(int) { gStop.store(true); }

int usage()
{
    std::fprintf(stderr,
        "Usage: pom2_adt ports\n"
        "       pom2_adt serve --port DEVICE [--baud N] [--read-only] VOLUME [VOLUME2]\n"
        "\n"
        "  ports   list the serial devices this computer has\n"
        "  serve   serve one or two ProDOS-order images (.po, .hdv) to a real\n"
        "          Apple II running a VSDrive driver (A2 File Cmd's, ADTPro's)\n"
        "          on a Super Serial Card or a //c serial port. Ctrl-C stops.\n"
        "\n"
        "  --baud N      the speed set on the Apple's card (default 115200)\n"
        "  --read-only   the Apple may read the volumes, not write them\n"
        "\n"
        "The Apple's writes go into the image files, block by block.\n");
    return 2;
}

} // namespace

int main(int argc, char** argv)
{
    pom2::Utf8Args utf8Args(argc, argv);   // UTF-8 on Windows too (Utf8Args.h)
    if (argc < 2) return usage();
    const std::string command = argv[1];

    if (command == "ports") {
        const auto ports = pom2::SerialPort::enumerate();
        if (ports.empty()) { std::printf("no serial device found\n"); return 0; }
        for (const auto& p : ports)
            std::printf("%s\t%s\n", p.path.c_str(), p.description.c_str());
        return 0;
    }
    if (command != "serve") return usage();

    pom2::AdtServer::Config config;
    bool readOnly = false;
    int volumes = 0;
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--port" && i + 1 < argc)      config.port = argv[++i];
        else if (a == "--baud" && i + 1 < argc) config.baud = std::atoi(argv[++i]);
        else if (a == "--read-only")            readOnly = true;
        else if (!a.empty() && a[0] == '-')     return usage();
        else if (volumes < 2)                   config.volumes[static_cast<std::size_t>(volumes++)] = a;
        else                                    return usage();
    }
    config.readOnly = {readOnly, readOnly};
    if (config.port.empty() || volumes == 0 || config.baud <= 0) return usage();

    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);

    pom2::AdtServer server;
    std::string error;
    const bool ok = server.serve(config, gStop, error,
        [](const std::string& line) { std::printf("pom2_adt: %s\n", line.c_str()); std::fflush(stdout); });
    const auto& c = server.counters();
    std::printf("pom2_adt: %llu request(s) answered, %llu dropped, %llu byte(s) in, %llu out\n",
                static_cast<unsigned long long>(c.requests.load()),
                static_cast<unsigned long long>(c.dropped.load()),
                static_cast<unsigned long long>(c.bytesIn.load()),
                static_cast<unsigned long long>(c.bytesOut.load()));
    if (!ok) { std::fprintf(stderr, "pom2_adt: %s\n", error.c_str()); return 1; }
    return 0;
}
