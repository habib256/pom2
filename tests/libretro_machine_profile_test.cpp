// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later
// The libretro core's machine choice under its Processor option
// (libretro/machine_profile.cpp chooseMachine), over a fake firmware folder:
// empty files under the dumps' names, which is all chooseMachine looks at.
//   - The machine's own CPU overrides nothing: the named machine stays (and
//     so does its save states' tag). NMOS on the ][, ][+ and //e, the 65C02
//     on the //e Enhanced.
//   - Another CPU makes a Custom with that CPU and the machine's memory; a ][
//     with a 65C02 keeps its own board's colour-burst gate
//     (ColourBurstBoard::AppleIIBeforeRevision7) — a Custom otherwise draws
//     with the //e's.
#include "TestTempPath.h"
#include "machine_profile.hpp"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

namespace {

namespace fs = std::filesystem;
using pom2::ColourBurstBoard;
using pom2::CpuModel;
using pom2::Machine;

int failures = 0;

void check(bool ok, const std::string& what)
{
    if (!ok) { std::printf("  [FAIL] %s\n", what.c_str()); ++failures; }
}

struct Picked {
    bool ok = false;
    pom2::libretro::MachineChoice choice;
};

Picked choose(const fs::path& firmware, const char* machine, const char* cpu)
{
    pom2::libretro::MachineRequest request;
    request.machine = machine;
    request.cpu = cpu;
    request.dix = "disabled";
    request.firmware = firmware;
    Picked picked;
    std::string error;
    picked.ok = pom2::libretro::chooseMachine(request, picked.choice, error);
    if (!picked.ok) std::printf("  chooseMachine(%s, %s): %s\n", machine, cpu, error.c_str());
    return picked;
}

void expectNamed(const fs::path& firmware, const char* machine, const char* cpu, Machine expected)
{
    const std::string what = std::string(machine) + " / " + cpu;
    const Picked p = choose(firmware, machine, cpu);
    check(p.ok, what + ": chosen");
    check(p.choice.config.machine == expected, what + ": the named machine stays");
    check(p.choice.config.burstBoard == ColourBurstBoard::FromMachine, what + ": the machine's own board");
}

void expectCustom(const fs::path& firmware, const char* machine, const char* cpu, CpuModel model,
                  bool iieMemory, ColourBurstBoard board)
{
    const std::string what = std::string(machine) + " / " + cpu;
    const Picked p = choose(firmware, machine, cpu);
    check(p.ok, what + ": chosen");
    check(p.choice.config.machine == Machine::Custom, what + ": a Custom");
    check(p.choice.config.cpu == model, what + ": the CPU asked for");
    check(p.choice.config.iieMemory == iieMemory, what + ": the machine's memory");
    check(p.choice.config.burstBoard == board, what + ": the board's burst gate");
}

} // namespace

int main()
{
    std::error_code ec;
    const fs::path firmware = pom2test::tempDir() / "pom2_libretro_machine_profile";
    fs::remove_all(firmware, ec);
    fs::create_directories(firmware, ec);
    for (const char* name : {"apple2o.rom", "apple2p.rom", "apple2_char.rom", "apple2e_unenh.rom",
                             "apple2e_char_2k.rom", "apple2e.rom", "apple2e_char.rom"})
        std::ofstream(firmware / name, std::ios::binary) << '\0';

    const auto path = firmware / "probe.woz";
    std::string header(80, '\0');
    header.replace(0, 4, "WOZ2").replace(12, 4, "INFO");
    header[16] = 1;
    header[20] = 2;
    header[58] = 2;
    header[60] = 8;
    std::ofstream(path, std::ios::binary) << header;
    check(!pom2::libretro::wozBoots13Sector(path) && !pom2::libretro::wozCompatibleHardware(path),
          "short INFO cannot take boot and machine fields from another chunk");
    header[16] = 60;
    header[60] = 0;
    const auto meta = [&](const std::string& text) {
        std::ofstream(path, std::ios::binary) << header << "META" << char(text.size()) << std::string(3, '\0') << text;
    };
    meta("requires_machine\t2+ | 2e\n");
    check(pom2::libretro::wozCompatibleHardware(path) == 6, "spaces around machine names");
    meta("subtitle\tdemo\rtitle\tWizardry\r");
    check(pom2::libretro::wozMetaTitle(path) == "Wizardry", "CR-only title after another field");

    // The machine's own CPU, or none named: the named machine.
    expectNamed(firmware, "ii", "auto", Machine::AppleII);
    expectNamed(firmware, "ii", "nmos", Machine::AppleII);
    expectNamed(firmware, "iiplus", "nmos", Machine::AppleIIPlus);
    expectNamed(firmware, "iie", "nmos", Machine::AppleIIe);
    expectNamed(firmware, "iie-enhanced", "cmos", Machine::AppleIIeEnhanced);
    expectNamed(firmware, "iie-enhanced", "auto", Machine::AppleIIeEnhanced);

    // Another CPU: a Custom, and only the ][ names its board.
    expectCustom(firmware, "ii", "cmos", CpuModel::CMOS65C02, false, ColourBurstBoard::AppleIIBeforeRevision7);
    expectCustom(firmware, "iiplus", "cmos", CpuModel::CMOS65C02, false, ColourBurstBoard::FromMachine);
    expectCustom(firmware, "iie", "cmos", CpuModel::CMOS65C02, true, ColourBurstBoard::FromMachine);
    expectCustom(firmware, "iie-enhanced", "nmos", CpuModel::NMOS6502, true, ColourBurstBoard::FromMachine);

    fs::remove_all(firmware, ec);
    if (failures) {
        std::printf("libretro_machine_profile: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("libretro_machine_profile: ok\n");
    return 0;
}
