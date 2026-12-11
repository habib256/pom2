// SPDX-License-Identifier: GPL-3.0-or-later
// Cold boot a //e with real ROMs. The scenario script can type keys, inspect
// main RAM and collect bytes delivered by the parallel card.
#include "Memory.h"
#include "M6502.h"
#include "DiskIICard.h"
#include "ResourcePaths.h"
#include "AppleParallelCard.h"
#include "SuperSerialCard.h"
#include "BuiltinNatBackend.h"
#include "UthernetIICard.h"
#include "W5100HostSockets.h"
#include "W5100NameResolver.h"
#include <cstdio>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include "Mockingboard.h"
#include "Ssi263.h"
#include <cmath>

int main(int argc, char** argv)
{
    if (argc < 4) return 2;
    const std::string mode = argv[1];
    if (argc != (mode == "speech-native" ? 5 : 4)) return 2;
    if (mode == "cells") {
        DiskImage source;
        if (!source.loadFile(argv[2])) return 1;
        std::ofstream out(argv[3], std::ios::binary);
        for (int track = 0; track < 35; ++track) {
            for (int i = 0; i < source.trackBitLength(track * 4); ++i)
                out.put('0' + source.bitAt(track * 4, i));
            out.put('\n');
        }
        return out ? 0 : 1;
    }
    Memory mem;
    M6502 cpu(&mem);
    mem.setCpu(&cpu);
    mem.setIIEMode(true);
    mem.clearRam();
    mem.resetSoftSwitches();
    if (!mem.loadAppleIIRom(pom2::findResource("roms/apple2e.rom").c_str(), false)) return 77;
    auto disk = std::make_unique<DiskIICard>();
    if (!disk->loadBootRom(pom2::findResource("roms/disk2.rom")) ||
        !disk->loadLssRom(pom2::findResource("roms/diskii_p6.rom"))) return 77;
    if (!disk->insertDisk(argv[2])) return 1;
    auto* floppy = disk.get();
    mem.slotBus().plug(6, std::move(disk));
    MockingboardCard* speech = nullptr;
    AppleParallelCard* printer = nullptr;
    if (mode == "printer") {
        auto card = std::make_unique<AppleParallelCard>(1);
        std::ifstream rom(pom2::findResource("roms/341-0057.bin"), std::ios::binary);
        if (!card->loadProm({std::istreambuf_iterator<char>(rom), {}})) return 77;
        printer = card.get();
        mem.slotBus().plug(1, std::move(card));
    } else if (mode == "speech" || mode == "speech-native") {
        if (mode == "speech-native") {
            if (!pom2::Ssi263::refreshVoice(argv[4], "auto").available) return 1;
        } else {
            pom2::Ssi263::setVoice(pom2::Ssi263::Voice::Recorded);
        }
        auto card = std::make_unique<MockingboardCard>(4, MockingboardCard::Variant::SoundII);
        card->setCpu(&cpu);
        speech = card.get();
        mem.slotBus().plug(4, std::move(card));
    } else if (mode == "serial") {
        auto card = std::make_unique<SuperSerialCard>(2);
        std::ifstream rom(pom2::findResource("roms/ssc_341-0065-a.bin"), std::ios::binary);
        if (!card->loadFirmware({std::istreambuf_iterator<char>(rom), {}})) return 77;
        card->setModemLinesTied(true);
        mem.slotBus().plug(2, std::move(card));
    } else if (mode == "network") {
        pom2::BuiltinNatOptions opts;
        opts.allowHostLoopback = true;
        const int port = std::stoi(argv[3]);
        if (port) opts.forwards.push_back({true, {pom2::nat::kLoopbackIp, uint16_t(port)}, 80});
        auto card = std::make_unique<pom2::UthernetIICard>(3);
        card->setBackend(pom2::makeBuiltinNatBackend(opts));
        card->chip().setAllowLoopback(true);
        card->chip().setSocketFactory(pom2::makeHostW5100SocketFactory());
        card->chip().setNameResolver(std::make_unique<pom2::W5100NameResolver>());
        mem.slotBus().plug(3, std::move(card));
    } else if (mode != "joyport" && mode != "disk") return 2;
    cpu.setCpuMode(M6502::CpuMode::CMOS);
    cpu.hardReset();
    std::cout << "READY" << std::endl;
    std::string line;
    while (std::getline(std::cin, line)) {
        std::istringstream input(line);
        std::string op;
        int n = 0;
        input >> op >> n;
        if (op == "run") cpu.run(n);
        else if (op == "phrase" && speech && n >= 'A' && n <= 'G') {
            std::ofstream capture(argv[3], std::ios::binary | std::ios::trunc);
            if (!capture) return 1;
            mem.queueKey(n);
            // Five seconds of mono PCM. Stimulus and audio share the IIe clock.
            uint64_t cycles = 0;
            for (unsigned window = 0; window < 500; ++window) {
                const auto deadline = uint64_t(window + 1) * 1022727 / 100;
                cycles += cpu.run(int(deadline - cycles));
                std::array<float, 441> samples{};
                speech->audioSource()->fillAudioBuffer(samples.data(), samples.size());
                for (float sample : samples) if (!std::isfinite(sample)) return 1;
                capture.write(reinterpret_cast<const char*>(samples.data()), sizeof(samples));
            }
            capture.close();
            if (!capture) return 1;
            std::cout << "OK";
        }
        else if (op == "contacts") {
            int right = 0;
            input >> right;
            mem.setJoyportMode(pom2::SiriusJoyport::Centre);
            mem.setJoyportContacts(0, n);
            mem.setJoyportContacts(1, right);
        }
        else if (op == "motor") {
            (void)mem.memRead(n ? 0xc0e9 : 0xc0e8);
        } else if (op == "reload") {
            DiskIICard::ReloadRequest request;
            std::string error;
            auto next = std::make_unique<DiskImage>();
            if (floppy->beginReload(0, request, error) &&
                DiskIICard::prepareDisk(request.path, false, *next,
                    error, request.forcedOrder ? &request.order : nullptr))
                floppy->finishReload(0, request, std::move(*next), error);
            std::cout << (error.empty() ? "OK" : error);
        }
        else if (op == "eject") { if (!floppy->ejectDisk()) return 1; }
        else if (op == "key") mem.queueKey(n);
        else if (op == "ram") {
            int length = 0;
            input >> length;
            if (n < 0 || length < 0 || length > 65536 - n) return 2;
            for (int i = 0; i < length; ++i) std::printf("%02x", mem.peekMainRam(n+i));
        } else if (op == "screen") {
            for (int row = 0; row < 24; ++row) {
                for (int col = 0; col < 40; ++col) {
                    const int address = 1024 + (row%8)*128 + (row/8)*40 + col;
                    if (n == 80) {
                        const int aux = mem.auxData()[address] & 127;
                        std::putchar(aux >= 32 && aux < 127 ? aux : ' ');
                    }
                    const int c = mem.peekMainRam(address) & 127;
                    std::putchar(c >= 32 && c < 127 ? c : ' ');
                }
                std::putchar('|');
            }
        } else if (op == "spool" && printer) {
            std::vector<uint8_t> bytes;
            printer->printer().drainSpoolFrom(0, bytes);
            for (uint8_t b : bytes) std::printf("%02x", b);
        } else return 2;
        std::printf("\n");
        std::fflush(stdout);
    }
    return 0;
}
