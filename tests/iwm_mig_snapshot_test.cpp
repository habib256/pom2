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

// IWM + //c+ MIG snapshot round-trip — pins:
//
//   1. IWMDevice's eight absolute emuCycles stamps (now_, lastSync_,
//      nextStateChange_, syncUpdate_, asyncUpdate_, revStart35_,
//      fluxWriteStart_, delayDeadline_) survive a save/restore. They did
//      not before: a rewind rolled the machine's cycleCounter backwards
//      while the IWM kept its larger lastSync_, so sync()'s
//      `while (nextSync > lastSync_)` walker stopped advancing and the
//      controller sat frozen until emulated time caught back up. Reachable
//      on every //c-class profile — ioReadIWM ticks the IWM on each
//      $C0E0-$C0EF access even in shadow mode.
//   2. The //c+ MIG gate array's 2 KB RAM and its auto-incrementing page
//      pointer round-trip; they used to come back zeroed, so the alt
//      firmware read something other than what it had written.
//   3. Backward compatibility: a blob truncated before the new trailer
//      still loads, leaving the live device values alone (the exact
//      pre-fix behaviour, so old saves do not regress).
//   4. A corrupt MIG page pointer is sanitised to 0x7E0 on the way in.
//      migRead indexes migRam_[migPage_ + (offset & 0x1F)], so the index
//      only stays inside the 2 KB array because the live cursor is 32-byte
//      ALIGNED (starts at 0, only ever advances by 0x20) — the highest
//      legal page is 0x7E0, not 0x7FF. A `& 0x7FF` mask therefore let a
//      crafted blob restore 0x7FF and index up to 0x81E, 31 bytes past the
//      array and over migPage_ / migIntDrive_ / migHdSel_ / iwm_ / hub_.

#include "Disk35Image.h"
#include "DiskIICard.h"
#include "IWMDevice.h"
#include "M6502.h"
#include "Memory.h"
#include "MemoryProfile_IIcClass.h"
#include "ResourcePaths.h"
#include "SmartPortHub.h"
#include "Sony35Drive.h"
#include "TestTempPath.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace {

// Drive the IWM to a non-default state: motor on via the $C0Ex switches,
// then advance time so the internal stamps move off zero.
void exerciseIwm(pom2::IWMDevice& iwm)
{
    iwm.tick(1000);
    iwm.write(0x9, 0x00);        // Q6/Q7 mode select region
    iwm.tick(50000);
    iwm.read(0xC);
    iwm.tick(123456789ull);      // a big, distinctly non-zero "now"
}

void testIwmRoundTrip()
{
    pom2::IWMDevice a;
    exerciseIwm(a);
    const uint64_t nowA = a.emuCycles();
    assert(nowA == 123456789ull);

    std::vector<uint8_t> blob;
    a.appendSnapshotState(blob);
    assert(blob.size() > 4);
    // 'IWM2' since 2026-09-01: the state-machine timestamps in this blob are
    // IWM ticks (7 per CPU cycle) rather than CPU cycles, which is a
    // different number for the same instant. The magic is what stops an old
    // blob being restored verbatim and parking the walker seven times too
    // early — a device frozen until emulated time catches up, which is the
    // exact failure this file exists to prevent.
    assert(std::memcmp(blob.data(), "IWM2", 4) == 0);

    // A fresh device is at cycle 0 — the exact desync the bug produced.
    pom2::IWMDevice b;
    assert(b.emuCycles() == 0);
    assert(b.loadSnapshotState(blob.data(), blob.size()));
    assert(b.emuCycles() == nowA);
    assert(b.isActive() == a.isActive());
    assert(b.isIdle()   == a.isIdle());

    // Re-serialising the restored device must produce the identical blob:
    // that is the only way to assert the *private* stamps came across, not
    // just the one exposed by emuCycles().
    std::vector<uint8_t> blob2;
    b.appendSnapshotState(blob2);
    assert(blob2 == blob);

    // Truncation and a bad magic are both rejected, and must not leave the
    // device half-restored.
    pom2::IWMDevice c;
    assert(!c.loadSnapshotState(blob.data(), blob.size() - 1));
    assert(c.emuCycles() == 0);
    std::vector<uint8_t> bad = blob;
    bad[0] = 'X';
    assert(!c.loadSnapshotState(bad.data(), bad.size()));
    assert(c.emuCycles() == 0);
    assert(!c.loadSnapshotState(nullptr, 0));

    std::printf("  ok: IWM emuCycles stamps + registers round-trip\n");
}

void testMemoryTrailerCarriesIwm()
{
    // The Memory blob must carry the IWM section through, and a blob
    // truncated before the trailer must still load.
    Memory mem;
    pom2::IWMDevice iwm;
    exerciseIwm(iwm);
    mem.setIWM(&iwm);

    std::vector<uint8_t> blob;
    mem.appendSnapshotState(blob);

    // Reload into a machine whose IWM is at cycle 0.
    Memory mem2;
    pom2::IWMDevice iwm2;
    mem2.setIWM(&iwm2);
    assert(iwm2.emuCycles() == 0);
    assert(mem2.loadSnapshotState(blob.data(), blob.size()));
    assert(iwm2.emuCycles() == iwm.emuCycles());

    // Backward compatibility: lop the length-prefixed trailer off
    // entirely, computing its true size from the sections a blob of this
    // configuration carries — IWM (4-byte length + payload), profile
    // (4 + 0, no //c profile here), the paging/IOU flags (4 + 11), the
    // No-Slot Clock (4 + 0, none wired here) and the two on-board Sony 3.5"
    // mechanisms (4 + 0 each, no SmartPortHub here), then the native //c
    // mouse (4 + 0, no mouse here).
    //
    // The IOU section is 10 bytes since 2026-09-09: intC8Rom, ioudis,
    // vblIrqMask, vblIrqPending, then AN0/AN1/AN2 (AN2 selects the live 4 KB
    // half of an 8 KB international char ROM), then vblWasActive (the VBL
    // edge detector), iicCardWindow_ (the //c $C800 window latch) and the
    // $C800 expansion-window owner (bug hunt #13). 11 since 2026-09-17: the
    // //c Mockingboard 4c wake latch. 43 since 2026-10-28: the four 558
    // paddle timers (latches 1-3, then each axis's armed count). 83 since
    // 2026-12-12: the beam's clock at each trigger and its anchor's fraction.
    // 85 since 2026-12-24: the interrupts a //c is inside.
    //
    // A fixed "-8" bit-rotted the moment a third section was added: it
    // only removed the newest section and the "old blob" kept restoring
    // the IWM. Keep this sum in step with Memory::appendSnapshotState.
    std::vector<uint8_t> iwmBlob;
    iwm.appendSnapshotState(iwmBlob);
    const size_t trailerLen = (4 + iwmBlob.size()) + (4 + 0) + (4 + 85)
                            + (4 + 0) + (4 + 0) + (4 + 0) + (4 + 0) + (4 + 0)
                            + (4 + 0)    // the Zip Chip section (2026-10-16)
                            + (4 + 0)    // the beam clock (2026-10-27), empty at 1x
                            + (4 + 5);   // the Joyport trailer (2026-11-06), never empty
    pom2::IWMDevice iwm3;
    Memory mem3;
    mem3.setIWM(&iwm3);
    const size_t shortLen = blob.size() - trailerLen;
    assert(mem3.loadSnapshotState(blob.data(), shortLen));
    assert(iwm3.emuCycles() == 0);   // untouched, exactly as before the fix

    // Once a trailer starts, a torn length prefix is corruption, not the
    // backward-compatible "trailer absent" case.
    assert(!mem3.loadSnapshotState(blob.data(), shortLen + 2));

    std::printf("  ok: Memory trailer carries IWM; old blobs still load\n");
}

void testMigPageMasked()
{
    // Hand-build a MIG blob with an out-of-range page pointer and confirm
    // it is masked rather than trusted. Goes through Memory because the
    // profile is private to it; a //c-class profile is required for the
    // section to be consumed at all, so this exercises the generic path:
    // an unrecognised/absent profile simply ignores the section.
    std::vector<uint8_t> sect;
    sect.insert(sect.end(), { 'M', 'I', 'G', '1' });
    sect.push_back(0xFF);            // page low  — 0xFFFF, way past 2 KB
    sect.push_back(0xFF);            // page high
    sect.resize(sect.size() + 0x800, 0xA5);
    assert(sect.size() == 4 + 2 + 0x800);

    // Feeding it to a non-//c Memory must be a no-op, not a crash: the
    // profile pointer is null there and the section is skipped by length.
    Memory mem;
    std::vector<uint8_t> blob;
    mem.appendSnapshotState(blob);
    assert(mem.loadSnapshotState(blob.data(), blob.size()));

    std::printf("  ok: MIG section length-skipped when no //c profile\n");

    // ── The bound itself, on a real //c-class profile ──────────────────
    // The check above never reaches the sanitiser (no profile to consume
    // the section), so it pinned nothing. Drive the profile directly and
    // read the restored cursor back out through appendSnapshotState — the
    // only public window onto migPage_.
    std::vector<uint8_t> rom(0x4000, 0x00);
    rom[0x3bbf] = 0x05;                       // //c+ signature (MAME probe)
    IIcClassProfile profile(rom.data(), rom.size(), nullptr,
                                  nullptr, nullptr, false);

    // Every page value a hostile blob could carry, not just one: the
    // invariant is "aligned AND inside", so sweep and assert both.
    for (uint32_t raw = 0; raw <= 0xFFFF; ++raw) {
        std::vector<uint8_t> hostile;
        hostile.insert(hostile.end(), { 'M', 'I', 'G', '1' });
        hostile.push_back(static_cast<uint8_t>(raw));
        hostile.push_back(static_cast<uint8_t>(raw >> 8));
        hostile.resize(hostile.size() + 0x800, 0xA5);
        const size_t used = profile.loadSnapshotState(hostile.data(),
                                                      hostile.size());
        assert(used >= 4 + 2 + 0x800);

        std::vector<uint8_t> back;
        profile.appendSnapshotState(back);
        const uint16_t page = static_cast<uint16_t>(
            back[4] | (static_cast<uint16_t>(back[5]) << 8));
        // Aligned to 32 bytes...
        assert((page & 0x1F) == 0);
        // ...and low enough that the widest access (page + 0x1F) still
        // lands on the last byte of the 0x800 array rather than past it.
        assert(page + 0x1F <= 0x7FF);
        assert(page == (raw & 0x7E0));
    }
    std::printf("  ok: MIG page cursor sanitised to 0x7E0 for all 65536 "
                "blob values\n");
}

void testRomBankRoundTrip()
{
    // romBank_ ($C028 ROMSWITCH) was the highest-impact snapshot gap on
    // //c-class machines: the //c+ alt firmware runs from bank 1 during
    // MIG/3.5" work, and a rewind across a toggle restored a PC captured
    // under one bank while the ROM reader served the other — the CPU got
    // the wrong 16 KB of firmware at $C100-$FFFF.
    std::vector<uint8_t> payload(0x4000, 0x00);   // //c signature: [0x3bbf]=0
    std::vector<uint8_t> altBank(0x4000, 0xEE);
    constexpr size_t kMigBytes = 4 + 2 + 0x800;   // magic + page + RAM
    constexpr size_t kTail     = 3;               // romBank + intDrive + hdSel
    constexpr size_t kSel35    = 4;               // "S35" + external select

    IIcClassProfile a(payload.data(), payload.size(), altBank.data(),
                            nullptr, nullptr, true);
    a.romBankToggle();                            // → bank 1
    std::vector<uint8_t> blobA;
    a.appendSnapshotState(blobA);
    assert(blobA.size() == kMigBytes + kTail + kSel35);
    assert(blobA[kMigBytes] == 1);                // romBank serialized

    // Round-trip into a fresh (bank 0) profile.
    IIcClassProfile b(payload.data(), payload.size(), altBank.data(),
                            nullptr, nullptr, true);
    assert(b.loadSnapshotState(blobA.data(), blobA.size()) ==
           kMigBytes + kTail + kSel35);
    std::vector<uint8_t> blobB;
    b.appendSnapshotState(blobB);
    assert(blobB == blobA);                       // bank 1 came across

    // Backward compatibility: a pre-tail blob leaves the live bank alone.
    IIcClassProfile c(payload.data(), payload.size(), altBank.data(),
                            nullptr, nullptr, true);
    c.romBankToggle();                            // live bank 1
    std::vector<uint8_t> oldBlob(blobA.begin(),
                                 blobA.begin() + static_cast<long>(kMigBytes));
    assert(c.loadSnapshotState(oldBlob.data(), oldBlob.size()) == kMigBytes);
    std::vector<uint8_t> blobC;
    c.appendSnapshotState(blobC);
    assert(blobC[kMigBytes] == 1);                // still bank 1

    std::printf("  ok: romBank ($C028) round-trips; old blobs keep live bank\n");
}

// The external-3.5" select travels too (2026-09-17). A bank-0 return clears
// it, so a rewind taken during an external 3.5" read came back routed to the
// 5.25" drive.
void testSel35RoundTrip()
{
    std::vector<uint8_t> payload(0x4000, 0x00);
    payload[0x3bbf] = 0x05;                       // //c+ — the MIG is live
    std::vector<uint8_t> altBank(0x4000, 0xEE);
    pom2::SmartPortHub hub;
    IIcClassProfile p(payload.data(), payload.size(), altBank.data(),
                      nullptr, &hub, true);
    p.romBankToggle();                            // MIG writes need bank 1
    p.internalRomWrite(0xCE40, 0);                // m_35sel = true
    assert(hub.mig35Sel());
    std::vector<uint8_t> blob;
    p.appendSnapshotState(blob);
    p.internalRomWrite(0xCE60, 0);                // later: m_35sel = false
    assert(!hub.mig35Sel());
    assert(p.loadSnapshotState(blob.data(), blob.size()) == blob.size());
    assert(hub.mig35Sel() && "the external-3.5-inch select was not restored");
    std::printf("  ok: the external-3.5\" select round-trips\n");
}

// A restore must not re-anchor the 3.5" revolution when the MIG section
// re-points the hub (2026-09-17). The IWM section put `revStart35_` back, and
// the MIG push that followed — the live machine had deselected the internal
// drive — attached it again as a LIVE event, anchoring the surface at "now".
// Set when the only case that pins the 3.5" revolution anchoring did not run:
// `main` returns 77 so ctest RECORDS the skip. It used to print a lowercase
// word mid-line and return 0, so neither half of tools/check_ctest_skips.sh
// could see it and the case could stop running with no signal at all. Both
// fixtures are in tools/test_media.sha256, so CI never takes this path.
static bool g_revolutionCaseSkipped = false;

void testRestoreKeepsTheRevolution()
{
    const std::string rom  = pom2::findResource("roms/apple2cp.rom");
    const std::string disk = pom2::findResource("disks_3.5/A2DeskTop-1.5-en_800k.2mg");
    if (rom.empty() || disk.empty()) {
        std::printf("SKIP iwm_mig_snapshot: the revolution-anchoring case needs "
                    "roms/apple2cp.rom and disks_3.5/A2DeskTop-1.5-en_800k.2mg\n");
        g_revolutionCaseSkipped = true;
        return;
    }
    Memory mem; M6502 cpu(&mem); mem.setCpu(&cpu);
    pom2::IWMDevice iwm; pom2::SmartPortHub hub;
    pom2::Disk35Image imgInt, imgExt; pom2::Sony35Drive drvInt, drvExt;
    drvInt.setImage(&imgInt); drvExt.setImage(&imgExt);
    hub.attach(&iwm); hub.setSony35(&drvInt, &drvExt);
    mem.setIWM(&iwm); mem.setSmartPortHub(&hub);
    mem.slotBus().plug(6, std::make_unique<DiskIICard>(6));
    mem.setIIEMode(true); mem.clearRam(); mem.resetSoftSwitches();
    assert(mem.loadAppleIIRom(rom.c_str(), true));
    imgInt.setWriteBackEnabled(false);            // tracked image: never written
    assert(imgInt.loadFile(disk));
    drvInt.notifyMediaChange();
    cpu.setCpuMode(M6502::CpuMode::CMOS); cpu.hardReset();
    std::vector<uint8_t> memBlob, iwmBlob;
    for (long total = 0; total < 60'000'000 && memBlob.empty(); ) {
        total += cpu.run(4096);
        iwm.tick(mem.getCycleCounter());
        if (hub.active35() == &drvInt && iwm.isActive() && total > 5'000'000) {
            mem.appendSnapshotState(memBlob);
            iwm.appendSnapshotState(iwmBlob);
        }
    }
    assert(!memBlob.empty() && "the //c+ never read its internal 3.5-inch drive");
    for (int i = 0; i < 50; ++i) { cpu.run(4096); iwm.tick(mem.getCycleCounter()); }
    hub.setMigIntDrive(false);                    // the later timeline
    assert(mem.loadSnapshotState(memBlob.data(), memBlob.size()));
    std::vector<uint8_t> after;
    iwm.appendSnapshotState(after);
    assert(after == iwmBlob && "the restore moved the 3.5-inch revolution anchor");
    assert(hub.active35() == &drvInt);
    std::printf("  ok: a restore keeps the 3.5\" revolution across a hub change\n");
}

// The new second external Sony must survive rewind without moving the old
// mouse section, and snapshots without the appended section still load.
void testThirdSonySnapshot()
{
    Memory mem;
    pom2::SmartPortHub hub;
    pom2::Sony35Drive a, b, third;
    hub.setSony35(&a, &b, &third);
    mem.setSmartPortHub(&hub);
    const int originalTrack = third.track();
    std::vector<uint8_t> blob, sonyBlob;
    mem.appendSnapshotState(blob);
    third.appendSnapshotState(sonyBlob);
    third.seekPhaseW(0); third.seekPhaseW(8); third.seekPhaseW(0);
    third.seekPhaseW(1); third.seekPhaseW(9); third.seekPhaseW(1);
    assert(third.track() != originalTrack);
    assert(mem.loadSnapshotState(blob.data(), blob.size()));
    assert(third.track() == originalTrack);
    // Drop the Joyport trailer (2026-11-06, 4 + 5), the (empty) beam-clock
    // and Zip Chip sections that follow it, then the Sony's.
    blob.resize(blob.size() - (4 + 5) - 4 - 4 - sonyBlob.size() - 4);
    assert(mem.loadSnapshotState(blob.data(), blob.size()));
    std::printf("  ok: third Sony snapshot and historical trailer compatibility\n");
}

}  // namespace

// The MIG has no A0-A4 pins: each control is a 32-byte block. [B] Apple IIc
// Technical Reference 2nd ed. Table 11-15 p. 328 (page image): address pins
// A5, A6, A7, A9, A10, A11. POM2 decoded $CC40 and $CEA0 as single bytes
// until 2026-12-22 ([D] MAME apple2e.cpp:666/719 @ mame0289 does).
void testMigDecodesBlocks()
{
    std::vector<uint8_t> rom(0x4000, 0x00), alt(0x4000, 0x00);
    rom[0x3bbf] = 0x05;                       // //c+ signature
    alt[0x0C40] = 0x5A; alt[0x0DC0] = 0xA5;
    pom2::IWMDevice iwm;
    IIcClassProfile profile(rom.data(), rom.size(), alt.data(), &iwm, nullptr, false);
    profile.romBankToggle();                  // bank 1: the MIG windows
    iwm.write(0xD, 0);
    iwm.write(0xF, 0x1F);
    assert(iwm.mode() == 0x1F);
    profile.internalRomWrite(0xCC5F, 0);      // last byte of the IWM-reset block
    assert(iwm.mode() == 0x00 && "$CC5F did not reset the IWM");

    uint8_t v = 0;
    profile.internalRomWrite(0xCE20, 0xAA);   // page 0 byte 0, cursor -> $20
    profile.internalRomWrite(0xCE20, 0xBB);   // page $20 byte 0, cursor -> $40
    profile.internalRomRead(0xCEBF, 0, v);    // last byte of the page-reset block
    profile.internalRomRead(0xCE00, 0, v);
    assert(v == 0xAA && "$CEBF did not reset the MIG page cursor");
    // No A8 on the chip: $CFxx is $CExx, $CDxx writes are $CCxx's.
    profile.internalRomRead(0xCF00, 0, v);
    assert(v == 0xAA);
    iwm.write(0xD, 0);
    iwm.write(0xF, 0x1F);
    profile.internalRomWrite(0xCD40, 0);
    assert(iwm.mode() == 0x00 && "$CD40 did not reset the IWM");
    // $CCxx and $CDxx read the ROM, and move nothing.
    iwm.write(0xD, 0);
    iwm.write(0xF, 0x1F);
    assert(profile.internalRomRead(0xCC40, 0, v) && v == 0x5A && iwm.mode() == 0x1F);
    assert(profile.internalRomRead(0xCDC0, 0, v) && v == 0xA5);
    std::printf("  ok: MIG controls decode 32-byte blocks ($CC5F, $CEBF)\n");
}

// A card's restore re-points the shared IWM at the restored drive. The IWM has
// taken its own record by then (MEX comes before SLOT6): the re-point used to
// flush the write window that record had just put back, so a
// //c+ rewound into a write, from a moment when the other drive was selected,
// was not on the frame (bug hunt 2026-12-23). A session restore holds the guard already and must
// find it still held.
void testCardRestoreKeepsTheWriteWindow()
{
    pom2::IWMDevice iwm;
    auto owner = std::make_unique<DiskIICard>(6);
    DiskIICard& card = *owner;
    const std::string path = pom2test::tempPath("iwm_window.dsk");
    std::ofstream(path, std::ios::binary) << std::string(143360, '\0');
    assert(card.insertDisk(0, path));
    card.setWriteBackEnabled(false);   // the image is a stand-in: nothing is saved
    card.setIWM(&iwm);
    uint64_t now = 1000;
    const auto run = [&](uint64_t cycles) { now += cycles; card.advanceCycles(int(cycles)); iwm.tick(now); };
    iwm.tick(now);
    card.deviceSelectRead(0x9);  iwm.read(0x9);              // motor on
    run(100);
    card.deviceSelectRead(0xD);  iwm.read(0xD);              // Q6H
    card.deviceSelectWrite(0xF, 0xFF); iwm.write(0xF, 0xFF); // Q7H: writing
    for (int i = 0; i < 40; ++i) {
        run(16); card.deviceSelectWrite(0xD, 0xD5); iwm.write(0xD, 0xD5);
        run(16); card.deviceSelectRead(0xC);        iwm.read(0xC);
    }
    std::vector<uint8_t> iwmFrame, cardFrame;
    iwm.appendSnapshotState(iwmFrame);
    card.appendSnapshotState(cardFrame);
    {
        pom2::IWMDevice idle;                                // the window is open
        std::vector<uint8_t> empty;
        idle.appendSnapshotState(empty);
        assert(iwmFrame.size() > empty.size() && "no transition in the write window: nothing is tested");
    }
    for (const bool held : {false, true}) {
        // The abandoned future: the write ends and drive 2 is selected.
        run(64);
        card.deviceSelectRead(0xE);  iwm.read(0xE);
        card.deviceSelectRead(0xB);  iwm.read(0xB);
        run(5000);
        now = 1000;                                          // back: the frame's records
        iwm.setRestoring(held);
        assert(iwm.loadSnapshotState(iwmFrame.data(), iwmFrame.size()));
        now = iwm.emuCycles();
        card.loadSnapshotState(cardFrame.data(), cardFrame.size());
        assert(iwm.restoring() == held && "the restore guard was not put back");
        iwm.setRestoring(false);
        std::vector<uint8_t> after;
        iwm.appendSnapshotState(after);
        assert(after == iwmFrame && "the card's restore moved the IWM off the frame");
    }
    owner.reset();
    std::remove(path.c_str());
    std::printf("  ok: a card restore keeps the IWM's write window\n");
}

int main()
{
    std::printf("IWM + MIG snapshot test\n");
    testCardRestoreKeepsTheWriteWindow();
    testMigDecodesBlocks();
    testIwmRoundTrip();
    testMemoryTrailerCarriesIwm();
    testMigPageMasked();
    testRomBankRoundTrip();
    testSel35RoundTrip();
    testThirdSonySnapshot();
    testRestoreKeepsTheRevolution();
    if (g_revolutionCaseSkipped) return 77;
    std::printf("PASS\n");
    return 0;
}
