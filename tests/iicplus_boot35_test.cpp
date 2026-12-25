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

// The //c+ boots an 800K 3.5" disk with its OWN firmware.
//
// Not through POM2's host-served SmartPort block device at slot 5 — that
// substitute has worked for a year and is what `iic_onboard_smartport_smoke`
// pins. This is the real path, the one TODO § Storage called "the largest
// remaining fidelity gap in the storage stack": the //c+ ROM drives the MIG
// gate array, the MIG selects the drive, the IWM walks the bit cells, and the
// Sony 3.5" drive turns its motor and steps its head, all of it firmware-
// driven, with nothing in the machine but the disk in the internal bay.
//
// It did not work until 2026-09-01, and the failure was not in the firmware
// or the MIG: the IWM's bit-cell walker could not recover a sector (see
// `sony35_iwm_read_path` and the CHANGELOG entries for that day). Fixing the
// controller's time base and its flux query turned this exact test from
//
//     UNABLE TO FIND A BOOTABLE DISK ONLINE.
//
// into ProDOS 8 booting off the Sony drive. Both halves were run on the same
// harness against the same image; the diff between them was the controller.
//
// What is asserted, and why each one:
//   * ProDOS's boot banner reaches the text page — the machine did not merely
//     read *some* bytes, it read the boot block, loaded the loader, and the
//     loader ran.
//   * The firmware's own "no bootable disk" message does NOT appear. Without
//     this, a future regression that boots something else (or nothing) while
//     the screen happens to hold stale text would still pass.
//   * The motor ran and the head left track 0. A boot that somehow came from
//     anywhere but the Sony drive would not move it — and there is nothing
//     else mounted.

#include "TestTempPath.h"
#include "Disk35Image.h"
#include "DiskIICard.h"
#include "IWMDevice.h"
#include "M6502.h"
#include "Memory.h"
#include "ResourcePaths.h"
#include "SmartPortHub.h"
#include "Sony35Drive.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>

namespace {

/// Apple II text page 1: row Y at $0400 + $80*(Y%8) + $28*(Y/8).
std::string scrapeTextPage(const uint8_t* ram)
{
    std::string out;
    for (int row = 0; row < 24; ++row) {
        const int base = 0x0400 + 0x80 * (row % 8) + 0x28 * (row / 8);
        for (int col = 0; col < 40; ++col) {
            const char c = static_cast<char>(ram[base + col] & 0x7F);
            out.push_back((c >= 0x20 && c < 0x7F) ? c : ' ');
        }
        out.push_back('\n');
    }
    return out;
}

}  // namespace

// `writable`: mount a scratch copy with write-back ON, which is what makes
// the medium NOT write-protected: only a writable medium passes the ROM's
// $E974 gate and reaches its /READY waits ($E4C7). Bug hunt #9 (2026-09-08)
// found the writable boot hung and dropped the motor term from /READY;
// on 2026-12-10 the term came back (Apple's 800K drive ERS § 3.2.4.12: motor
// at speed AND a diskette) and both boots below still pass — the ROM strobes
// MotorOn ($E9C5) before it waits.
int bootOnce(bool writable)
{
    const std::string rom  = pom2::findResource("roms/apple2cp.rom");
    const std::string disk =
        pom2::findResource("disks_3.5/A2DeskTop-1.5-en_800k.2mg");
    if (rom.empty() || disk.empty()) {
        std::printf("SKIP iicplus_boot35: need roms/apple2cp.rom and "
                    "disks_3.5/A2DeskTop-1.5-en_800k.2mg\n");
        return 77;   // ctest SKIP_RETURN_CODE — the ONLY skip in this file:
                     // the fixtures are absent. Everything below is a
                     // genuine failure (ROM/EPROM load, mount) and must
                     // report FAIL, not hide a regression as "Skipped".
    }

    Memory mem;
    M6502  cpu(&mem);
    mem.setCpu(&cpu);

    // The 3.5" stack, wired the way EmulationController wires it.
    pom2::IWMDevice    iwm;
    pom2::SmartPortHub hub;
    pom2::Disk35Image  imgInt, imgExt;
    imgInt.setWriteBackEnabled(writable);
    pom2::Sony35Drive  drvInt, drvExt;
    drvInt.setImage(&imgInt);
    drvExt.setImage(&imgExt);
    hub.attach(&iwm);
    hub.setSony35(&drvInt, &drvExt);
    mem.setIWM(&iwm);
    mem.setSmartPortHub(&hub);

    // The //c+'s on-board 5.25" drive. Load-bearing even with no 5.25" media:
    // `IIcClassProfile::ioReadIWM` hands the CPU the IWM's byte only while a
    // 3.5" Sony is selected and falls through to this card otherwise. With no
    // card the fall-through returns the floating bus — $FF, whose bit 5 reads
    // as "drive enabled" — and the firmware takes a branch the real machine
    // never takes. (That cost an hour of reading the wrong loop.)
    auto diskII = std::make_unique<DiskIICard>(6);
    DiskIICard* shadow = diskII.get();
    // Match the application wiring: its Disk II shadow shares this IWM.
    // A phase/head change in that shadow must not steal the Sony flux source.
    diskII->setIWM(&iwm);
    mem.slotBus().plug(6, std::move(diskII));

    mem.setIIEMode(true);
    mem.clearRam();
    mem.resetSoftSwitches();
    // `pickLower16KFor32K = true`: a //c-class 32 KB dump is two firmware
    // banks, bank 0 low. The //e layout is the opposite slicing of the same
    // file size, and getting it wrong runs the CPU through the char ROM.
    if (!mem.loadAppleIIRom(rom.c_str(), /*pickLower16KFor32K=*/true)) {
        std::printf("FAIL iicplus_boot35: cannot load %s\n", rom.c_str());
        return 1;
    }
    std::string mounted = disk;
    if (writable) {
        const std::filesystem::path scratch =
            pom2test::tempDir() / "pom2_iicplus_boot35_rw.2mg";
        std::error_code ec;
        std::filesystem::copy_file(disk, scratch,
                                   std::filesystem::copy_options::overwrite_existing, ec);
        if (ec) { std::printf("FAIL iicplus_boot35: cannot copy the image\n"); return 1; }
        mounted = scratch.string();
        imgInt.setWriteBackEnabled(true);
    }
    if (!imgInt.loadFile(mounted)) {
        std::printf("FAIL iicplus_boot35: cannot load %s\n", mounted.c_str());
        return 1;
    }
    if (imgInt.isWriteProtected() != !writable) {
        std::printf("FAIL iicplus_boot35: fixture has the wrong write protection\n");
        return 1;
    }
    if (writable && imgInt.isWriteProtected()) {
        std::printf("FAIL iicplus_boot35: the scratch copy is still write-protected\n");
        return 1;
    }
    drvInt.notifyMediaChange();
    cpu.setCpuMode(M6502::CpuMode::CMOS);
    cpu.hardReset();

    // ~90 emulated seconds at 1 MHz. ProDOS appears around 40 M on this
    // machine; the margin is for a slower host or a slightly different
    // firmware path, and the whole run is about 1.5 s of wall clock.
    constexpr long kBudget = 90'000'000;
    long total     = 0;
    long bootCycle = -1;
    bool motorSeen = false;
    int  maxTrack  = 0;
    std::string screen;
    while (total < kBudget) {
        total += cpu.run(4096);
        // EmulationController ticks the IWM once per frame so its drive-
        // disable timer drains even when the firmware stops poking $C0Ex.
        iwm.tick(mem.getCycleCounter());
        if (drvInt.isMotorOn())        motorSeen = true;
        if (drvInt.track() > maxTrack) maxTrack  = drvInt.track();
        if (bootCycle < 0 && (total % (1 << 20)) < 4096) {
            screen = scrapeTextPage(mem.data());
            if (screen.find("ProDOS 8") != std::string::npos) bootCycle = total;
        }
    }
    screen = scrapeTextPage(mem.data());

    int failures = 0;
    auto fail = [&](const char* what) {
        std::printf("FAIL: %s\n", what);
        ++failures;
    };

    if (screen.find("UNABLE TO FIND A BOOTABLE DISK") != std::string::npos)
        fail("the //c+ firmware reported no bootable disk — the 3.5\" read "
             "path is broken again (run sony35_iwm_read_path first: it tells "
             "you whether the controller or the format regressed)");
    if (bootCycle < 0 && screen.find("ProDOS 8") == std::string::npos)
        fail("ProDOS never reached the text page");
    if (!motorSeen)
        fail("the Sony drive's motor never ran — the firmware never got as "
             "far as selecting the drive (MIG / IWM handshake)");
    if (maxTrack == 0)
        fail("the head never left track 0 — the firmware read no catalogue, "
             "so at best it read the boot block");
    // The write path is proved by sectors the drive ACCEPTED back out of the
    // cells it wrote, not by the image going dirty. ProDOS 8's boot-time
    // write here is idempotent — it rewrites blocks with the bytes already
    // there — so a correct emulator leaves the medium clean, and asserting
    // `hasUnsavedChanges()` reported "the write path never ran" about a write
    // path that had just fed six complete 717-byte sectors (2026-09-12).
    if (writable && drvInt.sectorsDecoded() == 0)
        fail("the boot off a writable medium never completed a sector — the "
             "write path did not run (feed, splice, frame and decode)");
    // The negative control, and the reason this assertion means something: a
    // write-protected medium must refuse the same traffic outright
    // (`Sony35Drive::writeFlux` early-returns on isWriteProtected()).
    if (!writable && drvInt.sectorsDecoded() != 0)
        fail("a write-protected medium accepted a sector — the protection "
             "check in the write path is gone");

    // The drive-enable switch belongs to the MIG-selected Sony. Forwarding
    // it to Disk II also selected its drive 2, and DATA writes could reach a
    // different medium. Check read AND write switches with the real wiring.
    shadow->onReset();
    hub.setMigIntDrive(true);
    iwm.read(0x9);
    iwm.read(0xB);
    shadow->deviceSelectRead(0xA);
    mem.memRead(0xC0EB);
    if (iwm.getSony35() != &drvInt || shadow->getActiveDrive() != 0)
        fail("Sony read switches reached the Disk II shadow");
    shadow->onReset();
    shadow->deviceSelectRead(0xA);
    mem.memWrite(0xC0EB, 0);
    if (iwm.getSony35() != &drvInt || shadow->getActiveDrive() != 0)
        fail("Sony write switches reached the Disk II shadow");

    if (failures) {
        std::printf("--- text page ---\n%s---\n", screen.c_str());
        std::printf("drive: motor=%d maxTrack=%d ; IWM mode=$%02X "
                    "control=$%02X status=$%02X ; 3.5\" selected=%d\n",
                    motorSeen ? 1 : 0, maxTrack, iwm.mode(), iwm.control(),
                    iwm.status(), hub.active35Selected() ? 1 : 0);
        return 1;
    }
    std::printf("iicplus_boot35 (%s): OK — ProDOS 8 booted from the internal "
                "Sony 3.5\" at %ld cycles, head reached track %d\n",
                writable ? "writable" : "write-protected", bootCycle, maxTrack);
    return 0;
}

// The disk keeps turning while the firmware looks away. The //c Plus ROM
// deselects its drive after every block; the angle used to restart at cell
// 0 on every reselect (IWMDevice::setSony35), so a READ cost the same
// whatever the interleave. Now the angle is the disk's
// (Sony35Drive::revolutionAnchor), and two consecutive blocks on one track
// are as far apart as the format puts them: [C] the ROM denibblises a sector
// into the caller's buffer after it has passed (bank 1 $EB97, ~22 000
// cycles), which misses the next sector of a 2:1 track (one slot later) and
// catches it on a 4:1 one (three slots later). So a block costs about 4
// sector times at 4:1 and a revolution plus 2 at 2:1 — before 2026-12-22.
// Since then the drive's motor latch is preset off when the ROM drops /ENBL
// at the end of every call ([B] Apple 699-0452-A ERS § 3.2.4.3; [C] bank 1
// $E4A7 under mode $0F), so every call takes the ROM's MotorOn path
// ($E9C5-$EA02): the strobe, then 16 × $EE2D, about 80 000 cycles — 6.5
// sector times at 1 MHz, which misses the next 4:1 sector too. A block now
// costs a turn (12.23 sector times) plus about 4.3 at 4:1 (16.57), and still
// a turn plus 2 at 2:1 (14.34). The angle still survives the deselect: a
// drive that restarted at cell 0 on every select would read the same at both
// interleaves.
//
// The disk is a scratch copy of the 800K fixture whose block 0 is a boot
// block of our own: the ROM boots it and it calls the ROM's block driver
// ($C50A, the entry $C5FF names) for blocks 0-11 (track 0, side 0), counting
// in $0310. Block 2 keeps the ProDOS volume (4:1) or is signed "BD" (HFS:
// 2:1) — the image chooses its layout (sony35::formatFor).
int rotationTiming(bool hfs, double& sectorsPerBlock)
{
    const std::string rom  = pom2::findResource("roms/apple2cp.rom");
    const std::string disk = pom2::findResource("disks_3.5/A2DeskTop-1.5-en_800k.2mg");
    if (rom.empty() || disk.empty()) return 77;
    pom2::Disk35Image source;
    if (!source.loadFile(disk) || source.blockCount() != 1600) return 1;
    std::vector<uint8_t> bytes(819200);
    for (uint32_t b = 0; b < 1600; ++b) source.readBlock(b, bytes.data() + b * 512);
    const uint8_t code[] = {
        0x78, 0xA9, 0x00, 0x8D, 0x10, 0x03, 0x8D, 0x11, 0x03,  // SEI; counter = 0
        0xA9, 0x01, 0x85, 0x42, 0xA9, 0x50, 0x85, 0x43,        // $080A: READ, unit $50
        0xA9, 0x00, 0x85, 0x44, 0xA9, 0x20, 0x85, 0x45,        // buffer $2000
        0xAD, 0x10, 0x03, 0x85, 0x46, 0xA9, 0x00, 0x85, 0x47,  // block = counter
        0x20, 0x0A, 0xC5,                                      // $0823: JSR $C50A
        0xB0, 0x0A,                                            // BCS $0832 (an error stops)
        0xEE, 0x10, 0x03, 0xAD, 0x10, 0x03, 0xC9, 0x0C,        // counter++ ; 12 yet?
        0xD0, 0xD8,                                            // $0830: BNE $080A
        0x4C, 0x32, 0x08,                                      // $0832: JMP $0832
    };
    std::fill(bytes.begin(), bytes.begin() + 512, 0);
    bytes[0] = 0x01;
    std::copy(std::begin(code), std::end(code), bytes.begin() + 1);
    if (hfs) { bytes[1024] = 0x42; bytes[1025] = 0x44; }
    const auto path = pom2test::tempDir() /
                      (hfs ? "pom2_iicplus_rotation_hfs.po" : "pom2_iicplus_rotation_prodos.po");
    {
        std::ofstream f(path, std::ios::binary | std::ios::trunc);
        f.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
    }

    Memory mem;
    M6502  cpu(&mem);
    mem.setCpu(&cpu);
    pom2::IWMDevice    iwm;
    pom2::SmartPortHub hub;
    pom2::Disk35Image  img, ext;
    pom2::Sony35Drive  drv, drvExt;
    drv.setImage(&img);
    drvExt.setImage(&ext);
    hub.attach(&iwm);
    hub.setSony35(&drv, &drvExt);
    mem.setIWM(&iwm);
    mem.setSmartPortHub(&hub);
    auto diskII = std::make_unique<DiskIICard>(6);
    diskII->setIWM(&iwm);
    mem.slotBus().plug(6, std::move(diskII));
    mem.setIIEMode(true);
    mem.clearRam();
    mem.resetSoftSwitches();
    if (!mem.loadAppleIIRom(rom.c_str(), true) || !img.loadFile(path.string())) return 1;
    if (img.gcrFormat().interleave != (hfs ? 2 : 4)) return 1;
    drv.notifyMediaChange();
    cpu.setCpuMode(M6502::CpuMode::CMOS);
    cpu.hardReset();

    const uint8_t* ram = mem.data();
    long total = 0, first = -1, last = -1;
    int seen = 0;
    while (total < 40'000'000 && seen < 12) {
        total += cpu.run(8);
        iwm.tick(mem.getCycleCounter());
        const int n = ram[0x0310];
        if (n > seen && n <= 12) {
            if (seen == 0) first = total;     // block 0 read
            seen = n;
            last = total;
        }
    }
    std::filesystem::remove(path);
    if (seen < 12) return 1;
    // Blocks 1-11 after block 0, in sector times of zone 0.
    const double slot = 1022727.0 * 60.0 / 394.0 * 6096.0 / 74558.0;
    sectorsPerBlock = double(last - first) / 11.0 / slot;
    return 0;
}

int main()
{
    const int wp = bootOnce(false);
    if (wp != 0) return wp;
    const int rw = bootOnce(true);
    if (rw != 0) return rw;
    double at41 = 0, at21 = 0;
    if (rotationTiming(false, at41) != 0 || rotationTiming(true, at21) != 0) {
        std::printf("FAIL iicplus_boot35: the rotation-timing read did not complete\n");
        return 1;
    }
    // A turn (12.23 sector times on zone 0) plus 4.3 at 4:1, a turn plus 2
    // at 2:1 (plus the index gap once): 16.57 and 14.34 over blocks 1-11,
    // measured 2026-12-25 (16.78 and 14.52 with MAME's longer sectors). Before the /ENBL preset: 4.38 and
    // 14.52; before the disk kept turning, both read 9.78 (DEV § SmartPort
    // 3.5" stack).
    if (at41 < 16.3 || at41 > 16.9 || at21 < 14.1 || at21 > 14.6) {
        std::printf("FAIL iicplus_boot35: %.2f sector times a block at 4:1, %.2f at 2:1 "
                    "(want 16.57 and 14.34: the disk must keep turning across a deselect, "
                    "and each call must take the ROM's MotorOn wait)\n",
                    at41, at21);
        return 1;
    }
    std::printf("iicplus_boot35 (rotation): OK — %.2f sector times a block at 4:1, %.2f at 2:1\n",
                at41, at21);
    return 0;
}
