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

#include "AdtDiskTransfer.h"
#include "AdtServer.h"
#include "SerialPort.h"
#include "Utf8Args.h"

#include <atomic>
#include <charconv>
#include <csignal>
#include <cstdio>
#include <string>
#include <string_view>

namespace {

std::atomic<bool> gStop{false};
void onSignal(int) { gStop.store(true); }

int usage()
{
    std::fprintf(stderr,
        "Usage: pom2_adt ports\n"
        "       pom2_adt serve --port DEVICE [--baud N] [--read-only] VOLUME [VOLUME2]\n"
        "       pom2_adt transfer --port DEVICE [--baud N] MODE PATH\n"
        "       pom2_adt bootstrap --port DEVICE [--baud N] --load HEX [--run] BINARY\n"
        "  MODE: --send (.po/.hdv/.dsk/.do/.2mg), --receive (.po), --batch (directory),\n"
        "        --capture (.adtnib) or --capture-batch (directory)\n"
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


bool parseBaud(std::string_view value, int& baud)
{
    const auto end = value.data() + value.size();
    const auto result = std::from_chars(value.data(), end, baud);
    return result.ec == std::errc{} && result.ptr == end && baud > 0;
}

bool parsePort(std::string_view value, std::string& port)
{
    if (value.empty() || value.front() == '-') return false;
    port.assign(value);
    return true;
}

int runTransfer(int argc, char** argv, bool bootstrap)
{
    std::string port, path, error;
    int baud = bootstrap ? 9600 : 19200;
    unsigned address = 0;
    bool run = false;
    bool haveMode = false;
    using Mode = pom2::adt::Mode;
    Mode mode = Mode::Send;
    for (int i = 2; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--port" && i + 1 < argc) {
            if (!parsePort(argv[++i], port)) return usage();
        } else if (arg == "--baud" && i + 1 < argc) {
            if (!parseBaud(argv[++i], baud)) return usage();
        } else if (bootstrap && arg == "--load" && !address && i + 1 < argc) {
            const std::string value = argv[++i];
            const auto result = std::from_chars(value.data(), value.data() + value.size(), address, 16);
            if (result.ec != std::errc{} || result.ptr != value.data() + value.size() ||
                address < 0x300 || address > 0xbfff) return usage();
        } else if (bootstrap && arg == "--run") run = true;
        else if (!bootstrap && !haveMode &&
                 (arg == "--send" || arg == "--receive" || arg == "--batch" ||
                  arg == "--capture" || arg == "--capture-batch")) {
            haveMode = true;
            if (arg == "--receive") mode = Mode::Receive;
            if (arg == "--batch") mode = Mode::Batch;
            if (arg == "--capture") mode = Mode::Capture;
            if (arg == "--capture-batch") mode = Mode::CaptureBatch;
        } else if (!arg.empty() && arg.front() != '-' && path.empty()) path = arg;
        else return usage();
    }
    if (port.empty() || baud <= 0 || path.empty() || (bootstrap ? !address : !haveMode))
        return usage();
    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);
    const bool success = bootstrap
        ? pom2::adt::bootstrap(port, baud, path, static_cast<uint16_t>(address), run, gStop, error)
        : pom2::adt::transfer(port, baud, mode, path, gStop, error);
    if (!success) std::fprintf(stderr, "pom2_adt: %s\n", error.c_str());
    return success ? 0 : 1;
}

} // namespace

int main(int argc, char** argv)
{
    pom2::Utf8Args utf8Args(argc, argv);   // UTF-8 on Windows too (Utf8Args.h)
    if (argc < 2) return usage();
    const std::string command = argv[1];

    if (command == "ports") {
        if (argc != 2) return usage();
        const auto ports = pom2::SerialPort::enumerate();
        if (ports.empty()) { std::printf("no serial device found\n"); return 0; }
        for (const auto& p : ports)
            std::printf("%s\t%s\n", p.path.c_str(), p.description.c_str());
        return 0;
    }
    if (command == "transfer" || command == "bootstrap")
        return runTransfer(argc, argv, command == "bootstrap");
    if (command != "serve") return usage();

    pom2::AdtServer::Config config;
    bool readOnly = false;
    int volumes = 0;
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--port" && i + 1 < argc) {
            if (!parsePort(argv[++i], config.port)) return usage();
        } else if (a == "--baud" && i + 1 < argc) {
            if (!parseBaud(argv[++i], config.baud)) return usage();
        } else if (a == "--read-only")            readOnly = true;
        else if (a.empty() || a[0] == '-')     return usage();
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
