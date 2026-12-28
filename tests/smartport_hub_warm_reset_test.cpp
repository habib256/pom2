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

// A //c+ Ctrl-Reset leaves the 3.5" head and the IWM alone — and a drive
// that loses its /ENBL presets its latches.
//
// The soft reset used to call `SmartPortHub::reset()`, which reset every
// Sony drive (head to track 0, motor off — a drive has no RESET line on its
// connector, and MAME's `reset_w` touches no floppy state) and dropped the
// hub's devsel to 0 while the IWM, which a Ctrl-Reset does not reset, still
// drove 2. The IWM reports devsel on a change only, so the firmware's next
// internal-drive select ($CC80) was routed with devsel 0 and the internal
// drive stayed unreachable. `warmReset()` drops the MIG selection only and
// recomputes the routing from the IWM (bug hunt 2026-10-25).
//
// The motor and the direction latch are another matter (2026-12-22, this
// supersedes the morning's "the direction survives a warm reset" reading).
// The drive port has no RESET line — that fact stays, the head keeps its
// track — but [B] Apple 699-0452-A 800K Double-Sided Drive ERS (1986), sheet
// 18 § 3.2.2 / § 3.2.4.1 and sheet 19 § 3.2.4.3 (page images): "When the
// /ENBL is high (drive disabled) ... the control latches are preset",
// "/DIRTN is set to zero", "/MOTORON is set to high". Ctrl-Reset drops the
// MIG's internal-drive select and F12 resets the IWM: both raise the drive's
// /ENBL, so both stop the motor and point the head toward the center.
// [C] The //c Plus ROM relies on it: it strobes MotorOff only to eject
// (bank 1 $E8A8) and drops /ENBL after every call ($E4A7, timer off).

#include "TestTempPath.h"
#include "Disk35Image.h"
#include "FloppySoundSink.h"
#include "IWMDevice.h"
#include "SmartPortHub.h"
#include "Sony35Drive.h"

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <vector>

namespace fs = std::filesystem;

namespace {

int g_failures = 0;
void check(bool ok, const char* what)
{
    if (!ok) { std::printf("FAIL: %s\n", what); ++g_failures; }
}

// Strobe Sony register `reg` (CA0-CA2, SEL low): set the address, raise LSTRB.
void strobe(pom2::Sony35Drive& d, uint8_t reg)
{
    d.seekPhaseW(reg & 0x07, 0);
    d.seekPhaseW(static_cast<uint8_t>((reg & 0x07) | 0x08), 0);
    d.seekPhaseW(0x00, 0);
}

struct MotorLog : FloppySoundSink {
    int on = 0, off = 0;
    void motor(bool start, bool) override { (start ? on : off)++; }
    void step(int, uint64_t) override {}
    void click() override {}
};

// The //c Plus's own sequence for one call, at the IWM: mode $0F (timer
// off) written with the drive disabled, enable, MotorOn, then BIT $C0E8.
// [C] //c Plus ROM bank 1 $E4FB-$E512 (mode), $E9E8 (enable), $E9FC-$EA02
// (MotorOn), $E4A7 (the exit). The drive's motor must stop at the exit:
// the ROM never strobes MotorOff outside its eject routine ($E8A8).
void enablePresets(pom2::Disk35Image& img)
{
    pom2::Sony35Drive di;
    di.setImage(&img);
    MotorLog sound;
    di.setFloppySound(&sound);
    pom2::IWMDevice iwm;
    pom2::SmartPortHub hub;
    hub.attach(&iwm);
    hub.setSony35(&di, nullptr);
    hub.setMigIntDrive(true);
    uint64_t cyc = 1000;
    auto at = [&](uint64_t c) { cyc += c; iwm.tick(cyc); };
    iwm.write(0x0D, 0); iwm.write(0x0F, 0x0F); at(4);   // Q6 + Q7 high, mode $0F
    iwm.write(0x0C, 0); iwm.write(0x0E, 0);   at(4);   // back to read
    iwm.write(0x0B, 0); iwm.write(0x09, 0);   at(4);   // drive 2, enable
    check(iwm.getSony35() == &di, "enable: the internal drive routed");
    // MotorOn and DirPrev through the IWM's own phase lines (CA1; CA2).
    auto cmd = [&](uint8_t reg) {
        for (int b = 0; b < 3; ++b) iwm.write(static_cast<uint8_t>(2 * b + ((reg >> b) & 1)), 0);
        iwm.write(0x07, 0); iwm.write(0x06, 0); at(2);
    };
    cmd(0x2);   // MotorOn
    cmd(0x4);   // DirPrev
    check(di.isMotorOn() && sound.on == 1, "setup: MotorOn through the IWM");
    for (int b = 0; b < 3; ++b) iwm.write(static_cast<uint8_t>(2 * b), 0);   // register 0
    check(di.senseR(), "setup: DIRTN reads 1 after DirPrev");
    iwm.write(0x08, 0); at(4);   // BIT $C0E8: timer off, /ENBL rises at once
    check(!di.isMotorOn() && sound.off == 1,
          "/ENBL high left the Sony motor running ([B] ERS 699-0452-A § 3.2.4.3)");
    check(!di.senseR(), "/ENBL high left DIRTN at 1 ([B] ERS 699-0452-A § 3.2.4.1)");
    // The next call: enable again — nothing starts on its own.
    iwm.write(0x09, 0); at(4);
    check(!di.isMotorOn(), "enabling a Sony started its motor");

    // [A] Rev B /ENBL intervals, Applefritter #111007. Check the
    // motor at the Sony end of the hub, including the last enabled cycle.
    iwm.write(0x08, 0); at(4);                          // disable (timer off)
    for (uint8_t mode : {0x00, 0x01}) {
        iwm.write(0x0D, 0); iwm.write(0x0F, mode); at(4);
        iwm.write(0x0C, 0); iwm.write(0x0E, 0);
        iwm.write(0x09, 0); at(4);
        cmd(0x2);
        check(di.isMotorOn(), "MotorOn before timed disable");
        iwm.write(0x08, 0);
        at(mode ? 580 : 1'188'973);
        check(di.isMotorOn(), "the motor stopped before /ENBL rose");
        at(1);
        check(!di.isMotorOn(), "the timer ran out and the motor still turns");
    }
}

// A disabled drive follows the address lines but takes no command ([B] ERS
// 699-0452-A sheet 16 § 3.1: "For any communication with the drive, the
// /ENBL line must be low").
void disabledDriveIgnoresStrobes(pom2::Disk35Image& img)
{
    pom2::Sony35Drive d;
    d.setImage(&img);
    d.seekPhaseW(0x07, 0, false);
    d.seekPhaseW(0x0F, 0, false);   // EjectOn, disabled
    d.seekPhaseW(0x01, 0, false);
    d.seekPhaseW(0x09, 0, false);   // StepOn, disabled
    check(img.isLoaded() && d.track() == 0, "a disabled drive took an LSTRB command");
    d.seekPhaseW(0x01, 0, true);
    d.seekPhaseW(0x09, 0, true);    // StepOn, enabled
    check(d.track() == 1, "an enabled drive ignored StepOn");
}

}  // namespace

int main()
{
    const fs::path p = pom2test::tempDir() / "pom2_hub_warm_reset.po";
    {
        std::vector<char> b(pom2::Disk35Image::kBytesPerImage, 0x11);
        std::ofstream f(p, std::ios::binary | std::ios::trunc);
        f.write(b.data(), static_cast<std::streamsize>(b.size()));
    }
    pom2::Disk35Image img;
    if (!img.loadFile(p.string())) { std::puts("FAIL: image"); return 1; }
    pom2::Sony35Drive di;
    di.setImage(&img);
    pom2::IWMDevice iwm;
    pom2::SmartPortHub hub;
    hub.attach(&iwm);
    hub.setSony35(&di, nullptr);
    uint64_t cyc = 1000;
    auto tick = [&] { cyc += 2; iwm.tick(cyc); };

    hub.setMigIntDrive(true);
    iwm.write(0x0B, 0); tick();          // SEL    → devsel 2
    iwm.write(0x09, 0); tick();          // ENABLE → the hub picks the internal drive
    check(hub.active35() == &di && iwm.getSony35() == &di, "setup: internal drive routed");

    strobe(di, 0x0);                     // DirNext
    for (int i = 0; i < 5; ++i) strobe(di, 0x1);   // StepOn ×5
    strobe(di, 0x2);                     // MotorOn
    check(di.track() == 5 && di.isMotorOn(), "setup: head on track 5, motor on");

    // Ctrl-Reset.
    hub.warmReset();
    check(di.track() == 5, "Ctrl-Reset moved the 3.5\" head");
    check(!di.isMotorOn(), "Ctrl-Reset dropped /ENBL but left the 3.5\" motor on");
    check(!hub.active35Selected() && iwm.getSony35() == nullptr,
          "after Ctrl-Reset (intdrive dropped) the IWM still holds the internal Sony");

    // The firmware selects the internal drive again, the IWM still at devsel 2.
    hub.setMigIntDrive(true);
    check(hub.active35() == &di && iwm.getSony35() == &di,
          "after Ctrl-Reset the internal drive is unreachable until the next motor cycle");

    // DirPrev (toward track 0) is the non-default value: sense register 0
    // (DIRTN) reads 1 after it. A drive that stays enabled keeps it.
    strobe(di, 0x4);                     // DirPrev
    strobe(di, 0x2);                     // MotorOn
    check(di.senseR(), "setup: DIRTN reads 1 after DirPrev");

    // F12 resets the controller but cannot strobe a physical head home; its
    // IWM reset raises /ENBL, which presets /DIRTN to zero and the motor off
    // ([B] ERS § 3.2.2 / § 3.2.4.1 / § 3.2.4.3, above). [D] MAME floppy.cpp
    // @ mame0289 sets `m_dir` in the constructor only and ignores /ENBL on a
    // mac drive (:3417-3420): POM2 follows the drive's document there.
    iwm.reset();
    hub.reset(/*powerCycle=*/false);
    check(di.track() == 5 && !di.isMotorOn(), "F12 moved the head or left the motor running");
    check(!hub.active35Selected(), "F12 retained the internal drive selection");
    check(!di.senseR(), "F12 raised /ENBL but the drive kept DIRTN = 1 (ERS § 3.2.4.1)");

    // Power-on is another matter: the cold path still resets the mechanisms.
    iwm.reset();
    hub.reset();
    check(di.track() == 0 && !di.isMotorOn(), "the cold reset no longer resets the drive");
    check(!di.senseR(), "a new mechanism does not start with DIRTN clear");

    {
        pom2::Disk35Image img2;
        if (!img2.loadFile(p.string())) { std::puts("FAIL: image"); return 1; }
        enablePresets(img2);
        disabledDriveIgnoresStrobes(img2);
    }

    std::error_code ec;
    fs::remove(p, ec);
    if (g_failures) return 1;
    std::puts("OK: a //c+ Ctrl-Reset keeps the 3.5\" mechanisms and the IWM's routing");
    return 0;
}
