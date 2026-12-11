// SPDX-License-Identifier: GPL-3.0-or-later
#include "DiskIICard.h"
#include "M6502.h"
#include "Mockingboard.h"
#include "ResourcePaths.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <memory>
#include <vector>

int main(int argc, char** argv)
{
    if (argc != 3) return 1;
    const std::string name = argv[1];
    const auto host = pom2::findResource("roms/apple2e.rom");
    const auto prom = pom2::findResource("roms/disk2.rom");
    if (host.empty() || prom.empty()) return 77;
    Memory mem;
    M6502 cpu(&mem);
    mem.setCpu(&cpu);
    mem.setIIEMode(true);
    mem.clearRam();
    mem.resetSoftSwitches();
    if (!mem.loadAppleIIRom(host.c_str())) return 1;
    auto disk = std::make_unique<DiskIICard>(6);
    if (!disk->loadBootRom(prom) || !disk->insertDisk(argv[2])) return 1;
    mem.slotBus().plug(6, std::move(disk));
    auto card = std::make_unique<MockingboardCard>(4, MockingboardCard::Variant::SoundII);
    auto* mb = card.get();
    mb->setCpu(&cpu);
    mem.slotBus().plug(4, std::move(card));
    cpu.setCpuMode(M6502::CpuMode::CMOS);
    cpu.hardReset();
    std::vector<uint8_t> phones;
    std::vector<unsigned> irqChanges;
    std::array<unsigned, 16> ehByRate{};
    unsigned previousCount = 0, lastPeriod = 0;
    double energy = 0;
    uint64_t frames = 0;
    const bool speech = name != "mockingboard-test" && name != "mockingboard-irq-test";
    for (unsigned cycles = 0; cycles < 18000000;) {
        cycles += cpu.run(1024);
        const uint64_t nextFrame = uint64_t(cycles) * 44100 / 1022727;
        std::array<float, 64> left{}, right{};
        const int n = int(nextFrame - frames);
        if (!mb->audioSource()->fillAudioBufferStereo(left.data(), right.data(), n)) return 1;
        for (int i = 0; i < n; ++i) energy += left[i]*left[i] + right[i]*right[i];
        frames = nextFrame;
        if (speech) {
            MockingboardCard::Ssi263Snap state{};
            if (!mb->snapshotSsi263(&state)) return 1;
            if (state.phonemeWriteCount != previousCount) {
                if (state.phonemeWriteCount != previousCount + 1 && previousCount) return 1;
                phones.push_back(state.regs[0]);
                if (state.regs[0] == 10) ++ehByRate[state.regs[2] >> 4];
                previousCount = state.phonemeWriteCount;
            }
        } else {
            const unsigned period = mb->getAyRegister(0, 0);
            if (period != lastPeriod) irqChanges.push_back(cycles);
            lastPeriod = period;
        }
    }
    std::printf("%s: AY writes %u, period changes %zu, phoneme writes %zu, stereo RMS %.5f\n",
                name.c_str(), mb->getAyWriteCount(0), irqChanges.size(), phones.size(),
                std::sqrt(energy / (2 * frames)));
    if (!std::isfinite(energy) || energy < 0.0001) return 1;
    if (name == "mockingboard-test")
        return mb->getAyRegister(0, 0) == 0 && mb->getAyRegister(0, 1) == 1 &&
               mb->getAyRegister(0, 7) == 0x3e && mb->getAyRegister(0, 8) == 15 ? 0 : 1;
    if (name == "mockingboard-irq-test") {
        if (irqChanges.size() < 1000) return 1;
        const double period = double(irqChanges.back()-irqChanges[2]) / (irqChanges.size()-3);
        std::printf("IRQ-driven AY changes average %.1f cycles\n", period);
        return std::abs(period - 4098) < 3 ? 0 : 1;
    }
    if (name == "pulse-probe") return ehByRate[8] == 55 && ehByRate[0] == 27 ? 0 : 1;
    if (name == "phoneme-probe") {
        std::vector<uint8_t> expected;
        for (uint8_t code : {0x2f, 0, 0x20, 0, 0x30, 0, 0x32, 0})
            expected.insert(expected.end(), 6, code);
        return std::search(phones.begin(), phones.end(), expected.begin(), expected.end()) != phones.end() ? 0 : 1;
    }
    const std::vector<uint8_t> phrase{0xe9,0x0c,0xb0,0x51,0x92,0x40,0x9e,0x0e,0xc0,0xe9,0xb0,0,0};
    return std::search(phones.begin(), phones.end(), phrase.begin(), phrase.end()) != phones.end() ? 0 : 1;
}
