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

// pom2_adt — POM2 as the host of a REAL Apple II over a serial cable, an
// Ethernet network (UDP) or its cassette jacks (the sound card): POM2's
// ADTPro server (AdtServer.h, AdtEngine.h) — the ADTPro client's disk
// transfers, VSDrive volumes and Speediboot — from the command line.
// docs/adt_server_plan.md has the plan and what is not done.

#include "adtpro/AdtAudioLink.h"
#include "adtpro/AdtBootstrap.h"
#include "adtpro/AdtServer.h"
#include "adtpro/AdtUdpLink.h"
#include "adtpro/pom2_adt_audio.h"
#include "HangupSignal.h"
#include "SerialPort.h"
#include "ThreadGuard.h"
#include "Utf8Args.h"
#include "Utf8Path.h"

#include <atomic>
#include <charconv>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <filesystem>
#include <system_error>
#include <memory>
#include <string>
#include <string_view>
#include <thread>

namespace {

std::atomic<bool> gStop{false};
void onSignal(int) { gStop.store(true); }

void usage(std::FILE* to)
{
    std::fprintf(to,
        "Usage: pom2_adt ports\n"
        "       pom2_adt serve --port DEVICE [--baud N] [--boot-baud N] [--handshake]\n"
        "                      [--dir FOLDER] [--read-only] [--speediboot]\n"
        "                      [--bootstrap DIR] [VOLUME [VOLUME2]]\n"
        "       pom2_adt serve --udp[=ADDRESS[:PORT]] [--udp-any-peer] [--dir ...] [VOLUME ...]\n"
        "       pom2_adt serve --audio [--audio-in NAME] [--audio-out NAME] [--volume PERCENT]\n"
        "                      [--audio-boot prodos|audio|serial|ethernet] [--dir ...]\n"
        "       pom2_adt audio-devices\n"
        "       pom2_adt wav (--boot prodos|audio|serial|ethernet | --file F [--load HEX])\n"
        "                    --out FILE.wav [--force] [--leader CYCLES] [--rate HZ] [--bootstrap DIR]\n"
        "       pom2_adt unwav RECORDING.wav [--out BYTES] [--force]\n"
        "       pom2_adt --help\n"
        "\n"
        "  ports   list the serial devices this computer has\n"
        "  serve   POM2's ADTPro server for a REAL Apple II on a Super Serial\n"
        "          Card or a //c serial port: the ADTPro client's disk transfers\n"
        "          (Send, Receive, Batch, Nibble) in FOLDER, and one or two\n"
        "          ProDOS-order images (.po, .hdv, .2mg) as VSDrive volumes. Ctrl-C stops.\n"
        "\n"
        "  --baud N        the run speed, as set on the Apple's card (default 115200)\n"
        "  --boot-baud N   the Speediboot loader's speed (default 9600: Ctrl-A 14B)\n"
        "  --handshake     RTS/CTS hardware handshaking (ADTPro's option; off)\n"
        "  --dir FOLDER    the folder the client sees (default: POM2's ADTPro\n"
        "                  folder, which holds the ADTPro disks)\n"
        "  --read-only     the Apple may read the VSDrive volumes, not write them\n"
        "  --speediboot    type the Speediboot loader at once: on the Apple, at\n"
        "                  the ] prompt with no DOS loaded, type IN#2, then Ctrl-A\n"
        "                  14B (and Return on a Super Serial Card) first\n"
        "  --bootstrap DIR the ADTPro files to send (default: POM2's adtpro/)\n"
        "\n"
        "  --udp[=A[:P]]   serve ADTPro's Ethernet client instead (an Uthernet card):\n"
        "                  UDP on address A (default 127.0.0.1: this computer only;\n"
        "                  the address of a network interface, or 0.0.0.0 for all\n"
        "                  of them, lets a real Apple II in) and port P (default 6502).\n"
        "                  There is no password: only private addresses are answered\n"
        "  --udp-any-peer  answer public addresses too\n"
        "  --audio         serve ADTPro's cassette client instead: this computer's\n"
        "                  audio output to the Apple's cassette IN, its cassette OUT\n"
        "                  to an audio input (audio-devices lists them)\n"
        "  --audio-boot X  play that bootstrap file at once: the Apple's Monitor must\n"
        "                  already wait in the R command that `wav --boot X` prints\n"
        "  audio-devices   list the audio inputs and outputs\n"
        "  wav             a bootstrap file as sound, for the Monitor's cassette read\n"
        "  unwav           what a recording of the Apple's cassette OUT holds (exit 1\n"
        "                  when a transmission's checksum is bad)\n"
        "  --force         wav, unwav: replace an output file that exists; unwav: write\n"
        "                  --out even when a checksum is bad\n"
        "\n"
        "The Apple's writes go into the image files, block by block, and the\n"
        "disks it sends into FOLDER.\n");
}

/// One line that says what is wrong, and where the help is. Exit code 2.
int bad(const std::string& what)
{
    std::fprintf(stderr, "pom2_adt: %s (try: pom2_adt --help)\n", what.c_str());
    return 2;
}

bool parseBaud(std::string_view value, int& baud)
{
    const auto end = value.data() + value.size();
    const auto result = std::from_chars(value.data(), end, baud);
    return result.ec == std::errc{} && result.ptr == end && baud > 0;
}

bool parseValue(std::string_view value, std::string& out)
{
    if (value.empty() || value.front() == '-') return false;
    out.assign(value);
    return true;
}

/// "192.168.1.5", "0.0.0.0:6502": digits and dots, an optional port.
bool looksLikeEndpoint(std::string_view text)
{
    if (text.empty() || text.find('.') == std::string_view::npos) return false;
    for (char c : text)
        if (!(c >= '0' && c <= '9') && c != '.' && c != ':') return false;
    return true;
}

} // namespace

int main(int argc, char** argv)
{
    pom2::Utf8Args utf8Args(argc, argv);   // UTF-8 on Windows too (Utf8Args.h)
    if (argc < 2) { usage(stderr); return 2; }
    const std::string command = argv[1];
    if (command == "--help" || command == "-h" || command == "help") { usage(stdout); return 0; }

    if (command == "ports") {
        if (argc != 2) return bad("ports takes no argument");
        const auto ports = pom2::SerialPort::enumerateCables();   // the window's list
        if (ports.empty()) { std::printf("no serial device found\n"); return 0; }
        for (const auto& p : ports)
            std::printf("%s\t%s\n", p.path.c_str(), p.description.c_str());
        return 0;
    }
    if (command == "audio-devices")
        return argc == 2 ? pom2::adtAudioDevicesCommand() : bad("audio-devices takes no argument");
    if (command == "wav" || command == "unwav") {
        std::string why;
        const int rc = command == "wav" ? pom2::adtWavCommand(argc, argv, why) : pom2::adtUnwavCommand(argc, argv, why);
        return rc == 2 ? bad(command + ": " + why) : rc;
    }
    if (command != "serve") return bad("unknown command " + command);

    pom2::AdtServer::Config config;
    config.servedBy = "pom2_adt, for a real Apple II";
    bool readOnly = false, speediboot = false, haveDir = false;
    bool udp = false, audio = false, haveAudioBoot = false;
    pom2::AdtUdpLink::Config udpConfig;
    pom2::AdtAudioLink::Config audioConfig;
    pom2::AdtAudioBoot audioBoot = pom2::AdtAudioBoot::ProDOS;
    std::string bootstrapDir;
    int volumes = 0;
    // Options that take a value: named when the value is missing.
    static const char* const kValued[] = {"--port", "--baud", "--boot-baud", "--dir", "--bootstrap",
                                          "--audio-in", "--audio-out", "--volume", "--audio-boot"};
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        for (const char* v : kValued)
            if (a == v && i + 1 >= argc) return bad(a + " needs a value");
        if (a == "--help" || a == "-h") { usage(stdout); return 0; }
        if (a == "--port") {
            if (!parseValue(argv[++i], config.port)) return bad("--port expects a device name");
        } else if (a == "--baud") {
            if (!parseBaud(argv[++i], config.baud)) return bad("--baud expects a speed such as 115200");
        } else if (a == "--boot-baud") {
            if (!parseBaud(argv[++i], config.bootBaud)) return bad("--boot-baud expects a speed such as 9600");
        } else if (a == "--dir") {
            if (!parseValue(argv[++i], config.folder)) return bad("--dir expects a folder");
            haveDir = true;
        } else if (a == "--bootstrap") {
            if (!parseValue(argv[++i], bootstrapDir)) return bad("--bootstrap expects a folder");
        } else if (a == "--udp" || a.rfind("--udp=", 0) == 0) {
            udp = true;
            if (a.size() > 6) {
                std::string where = a.substr(6);
                const std::size_t colon = where.rfind(':');
                if (colon != std::string::npos) {
                    int port = 0;
                    const std::string text = where.substr(colon + 1);
                    // 0 is allowed here: any free port (the log says which).
                    if (text != "0" && (!parseBaud(text, port) || port > 65535))
                        return bad("--udp: the port must be 0..65535, not " + text);
                    udpConfig.port = static_cast<uint16_t>(port);
                    where.resize(colon);
                }
                if (where.empty()) return bad("--udp=ADDRESS[:PORT]: the address is missing");
                udpConfig.bindAddress = where;
            } else if (i + 1 < argc && looksLikeEndpoint(argv[i + 1])) {
                // Accepted, `--udp 192.168.1.5` would serve on 127.0.0.1 and
                // take the address for a VSDrive volume.
                return bad(std::string("write --udp=") + argv[i + 1] + " (with =, no space)");
            }
        } else if (a == "--udp-any-peer") udpConfig.privatePeersOnly = false;
        else if (a == "--audio")        audio = true;
        else if (a == "--audio-in") {
            if (!parseValue(argv[++i], audioConfig.inputDevice)) return bad("--audio-in expects a device name");
        } else if (a == "--audio-out") {
            if (!parseValue(argv[++i], audioConfig.outputDevice)) return bad("--audio-out expects a device name");
        } else if (a == "--volume") {
            int percent = 0;
            if (!parseBaud(argv[++i], percent) || percent > 100) return bad("--volume expects 1..100");
            audioConfig.volume = static_cast<float>(percent) / 100.0f;
        } else if (a == "--audio-boot") {
            if (!pom2::parseAdtAudioBoot(argv[++i], audioBoot))
                return bad("--audio-boot expects prodos, audio, serial or ethernet");
            haveAudioBoot = true;
        } else if (a == "--handshake")  config.hardwareFlow = true;
        else if (a == "--read-only")    readOnly = true;
        else if (a == "--speediboot")   speediboot = true;
        else if (a.empty() || a[0] == '-') return bad("unknown option " + a);
        else if (volumes < 2)           config.volumes[static_cast<std::size_t>(volumes++)] = a;
        else                            return bad("two volumes at most: " + a + " is a third");
    }
    config.readOnly = {readOnly, readOnly};
    // One transport: a serial device, a UDP socket or the sound card.
    const int transports = (config.port.empty() ? 0 : 1) + (udp ? 1 : 0) + (audio ? 1 : 0);
    if (transports == 0) return bad("serve needs one of --port DEVICE, --udp or --audio");
    if (transports > 1) return bad("serve takes ONE of --port, --udp and --audio");
    if ((udp || audio) && speediboot)
        return bad("--speediboot is typed over a serial line: use it with --port");
    if (haveAudioBoot && !audio) return bad("--audio-boot goes with --audio");
    if (!haveDir) config.folder = pom2::defaultAdtFolder();
    // What cannot be served is said here, by name, before anything opens
    // (the engine refuses the same: AdtEngine::open, VsDriveProtocol::open).
    {
        std::error_code ec;
        const std::filesystem::path folder = pom2::fsPath(config.folder);
        if (haveDir && !std::filesystem::is_directory(folder, ec)) {
            std::fprintf(stderr, "pom2_adt: --dir %s: %s\n", config.folder.c_str(),
                         std::filesystem::exists(folder, ec) ? "is a file, not a folder" : "no such folder");
            return 1;
        }
        for (const std::string& v : config.volumes) {
            if (v.empty()) continue;
            const std::string why = pom2::VsDriveProtocol::volumeProblem(v);
            if (!why.empty()) {
                std::fprintf(stderr, "pom2_adt: %s %s\n", v.c_str(), why.c_str());
                return 1;
            }
        }
    }

    std::string error;
    config.bootstrap = bootstrapDir.empty() ? pom2::loadAdtBootstrapFiles(error)
                                            : pom2::loadAdtBootstrapFilesFrom(bootstrapDir, error);
    if (!config.bootstrap) {
        if (speediboot || !bootstrapDir.empty()) {
            std::fprintf(stderr, "pom2_adt: %s\n", error.c_str());
            return 1;
        }
        std::printf("pom2_adt: no Speediboot (%s)\n", error.c_str());
        error.clear();
    }

    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);
    pom2::stopOnHangup<onSignal>();

    pom2::AdtServer server;
    std::atomic<bool> loaderFailed{false};
    // The loader once the engine is open: serve() runs on this thread, so a
    // helper asks for it as soon as the server answers.
    std::thread loader;
    if (speediboot) {
        loader = pom2::guardedThread("Speediboot", [&] {
            std::string why;
            for (int i = 0; i < 200 && !gStop.load(); ++i) {
                if (server.startLoader(why)) return;
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            std::fprintf(stderr, "pom2_adt: Speediboot: %s\n", why.c_str());
            loaderFailed.store(true);
            gStop.store(true);
        });
    }
    const auto say = [](const std::string& line) { std::printf("pom2_adt: %s\n", line.c_str()); std::fflush(stdout); };
    bool ok = false;
    if (udp) {
        pom2::AdtUdpLink link(udpConfig);
        ok = server.serveOn(config, link, gStop, error, say);
    } else if (audio) {
        pom2::AdtAudioLink link(audioConfig,
                                pom2::makeAdtHostAudioPort(audioConfig.inputDevice, audioConfig.outputDevice));
        std::thread boot;
        if (haveAudioBoot) {
            pom2::AdtAudioBootFile file;
            if (!(bootstrapDir.empty() ? pom2::loadAdtAudioBootFile(audioBoot, file, error)
                                       : pom2::loadAdtAudioBootFileFrom(bootstrapDir, audioBoot, file, error))) {
                std::fprintf(stderr, "pom2_adt: %s\n", error.c_str());
                return 1;
            }
            std::printf("pom2_adt: playing %s; the Apple II's Monitor reads it with %s, then %s\n",
                        file.title.c_str(), file.readCommand().c_str(), file.runCommand().c_str());
            // Once the sound card is open: serveOn runs on this thread.
            boot = pom2::guardedThread("AudioBoot", [&link, bytes = file.bytes] {
                for (int i = 0; i < 500 && !gStop.load(); ++i) {
                    if (link.sendFile(bytes, pom2::adtaudio::kBootstrapLeaderCycles)) return;
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
            });
        }
        ok = server.serveOn(config, link, gStop, error, say);
        gStop.store(true);
        if (boot.joinable()) boot.join();
    } else {
        ok = server.serve(config, gStop, error, say);
    }
    gStop.store(true);
    if (loader.joinable()) loader.join();
    const pom2::AdtEngine::Status s = server.status();
    std::printf("pom2_adt: %llu request(s) answered, %llu disk(s) moved, %llu byte(s) in, %llu out\n",
                static_cast<unsigned long long>(s.requests),
                static_cast<unsigned long long>(s.transfers),
                static_cast<unsigned long long>(s.bytesIn),
                static_cast<unsigned long long>(s.bytesOut));
    if (!ok) { std::fprintf(stderr, "pom2_adt: %s\n", error.c_str()); return 1; }
    return loaderFailed.load() ? 1 : 0;
}
