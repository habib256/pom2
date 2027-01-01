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

// //c Disk II vs on-board IWM conflict — regression test.
//
// MAME wires its IWM as *the* slot-6 controller, replacing the Disk II; POM2
// does not — the slot-6 DiskIICard stays authoritative for 5.25" media. The
// mirror of $C0E0-$C0EF into the on-board IWM is therefore gated on `isPlus_`:
// only where the IWM owns a drive (the //c+ MIG / Sony 3.5" path). On a plain
// //c it would be a SECOND controller on the same soft switches, without the
// data path, its phase/motor handling fighting the DiskIICard's over one drive.
//
// The symptom then: the head position drifts, DOS 3.3 RWTS falls into endless
// seek/retry storms ($B948-$B956, the head oscillating between the target track
// and 0), and Print Shop can neither save its setup nor load its print overlay,
// so printing to the ImageWriter silently produces nothing although the
// *serial* path is byte-exact.
//
// What this test pins:
//   * plain //c (32 KB alt-bank ROM, NOT //c+): $C0E0-$C0EF must NOT be
//     claimed by the IWM — ioReadIWM returns false so Memory falls
//     through to the slot-6 DiskIICard, and ioWriteIWM must not disturb
//     the IWM (checked via its snapshot state, which changes when the
//     device is ticked/written).
//   * //c+ : the mirror stays live, or the MIG / 3.5" path loses its
//     controller.

#include "IWMDevice.h"
#include "MemoryProfile_IIcClass.h"
#include "SmartPortHub.h"
#include "Sony35Drive.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <vector>

namespace {

// //c-class ROM payload: 16 KB covering $C000-$FFFF. MAME identifies the
// //c+ by `payload[0x3bbf] == 0x05` (`apple2e.cpp:1275-1299`), which is
// the only byte either profile cares about here.
std::vector<uint8_t> makePayload(bool isPlus)
{
    std::vector<uint8_t> rom(0x4000, 0x00);
    rom[0x3bbf] = isPlus ? 0x05 : 0x00;
    return rom;
}

/// The IWM only advances when it is ticked / written. Its snapshot blob
/// therefore doubles as a "was this device touched?" probe.
std::vector<uint8_t> iwmState(pom2::IWMDevice& iwm)
{
    std::vector<uint8_t> out;
    iwm.appendSnapshotState(out);
    return out;
}

void testPlainIIcDoesNotRouteToIwm()
{
    const std::vector<uint8_t> payload = makePayload(/*isPlus=*/false);
    const std::vector<uint8_t> altBank(0x4000, 0x00);   // 32 KB dump → alt bank present

    pom2::IWMDevice iwm;
    IIcClassProfile profile(payload.data(), payload.size(), altBank.data(),
                            &iwm, nullptr, /*iwmAuthoritative=*/true);

    const std::vector<uint8_t> before = iwmState(iwm);

    // Walk the whole $C0E0-$C0EF window the way DOS 3.3 RWTS does:
    // phase on/off pairs (the stepper), motor, drive select, and the
    // Q6/Q7 data-latch registers.
    for (uint8_t low = 0; low < 0x10; ++low) {
        uint8_t out = 0xAB;
        const bool claimed = profile.ioReadIWM(
            static_cast<uint16_t>(0xC0E0 + low), /*cyc=*/1000 + low, out);
        // Not claimed → Memory falls through to the slot-6 DiskIICard,
        // which is the only controller that should answer on a plain //c.
        assert(!claimed);
        assert(out == 0xAB);            // untouched
        profile.ioWriteIWM(static_cast<uint16_t>(0xC0E0 + low), 0xFF,
                           /*cyc=*/2000 + low);
    }

    // And the IWM must not have been advanced at all — a tick would let
    // its phase latches drift out of step with the DiskIICard's.
    assert(iwmState(iwm) == before);

    std::printf("  plain //c: $C0E0-$C0EF stays with the Disk II OK\n");
}

void testIIcPlusStillRoutesToIwm()
{
    const std::vector<uint8_t> payload = makePayload(/*isPlus=*/true);
    const std::vector<uint8_t> altBank(0x4000, 0x00);

    pom2::IWMDevice iwm;
    pom2::SmartPortHub hub;
    pom2::Sony35Drive sonyInt, sonyExt;
    hub.attach(&iwm);
    hub.setSony35(&sonyInt, &sonyExt);
    IIcClassProfile profile(payload.data(), payload.size(), altBank.data(),
                            &iwm, &hub, /*iwmAuthoritative=*/true);

    // Selective authority: with NO 3.5" Sony active the access still TICKS
    // the IWM (the mirror stays live for the MIG handshake) but the VALUE
    // falls through to the DiskIICard LSS — the IWM's bit-cell walker
    // mis-frames DOS 3.3 RWTS write-verify (SAVE → I/O ERROR on the //c+).
    uint8_t out = 0xAB;
    assert(!profile.ioReadIWM(0xC0EC, /*cyc=*/5000, out));
    assert(out == 0xAB);                 // untouched — LSS answers

    const std::vector<uint8_t> before = iwmState(iwm);
    profile.ioWriteIWM(0xC0E1, 0xFF, /*cyc=*/9000);
    // The write ticked the device forward, so its state must have moved.
    assert(iwmState(iwm) != before);

    // Route to the on-board 3.5" (MAME recalc_active_device: devsel=2 +
    // MIG intdrive → m_floppy[2]): NOW the IWM's byte is authoritative —
    // no other controller knows the Sony.
    profile.ioWriteIWM(0xC0E9, 0, /*cyc=*/10000);   // motor enable
    profile.ioWriteIWM(0xC0EB, 0, /*cyc=*/10001);   // SEL → devsel 2
    hub.setMigIntDrive(true);
    assert(hub.active35Selected());
    uint8_t v = 0;
    assert(profile.ioReadIWM(0xC0EC, /*cyc=*/10002, v));

    std::printf("  //c+: IWM mirror live; authoritative only for 3.5\" OK\n");
}

void testNoAltBankNeverRoutes()
{
    // 16 KB rev-255 //c: no alt bank, so the mirror was never armed.
    const std::vector<uint8_t> payload = makePayload(/*isPlus=*/false);

    pom2::IWMDevice iwm;
    IIcClassProfile profile(payload.data(), payload.size(), /*altBank16k=*/nullptr,
                            &iwm, nullptr, /*iwmAuthoritative=*/true);

    uint8_t out = 0x5A;
    assert(!profile.ioReadIWM(0xC0EC, /*cyc=*/100, out));
    assert(out == 0x5A);

    std::printf("  16 KB //c (no alt bank): no IWM mirror OK\n");
}

} // namespace

int main()
{
    std::printf("//c Disk II / on-board IWM conflict test\n");
    testPlainIIcDoesNotRouteToIwm();
    testIIcPlusStillRoutesToIwm();
    testNoAltBankNeverRoutes();
    std::printf("PASS\n");
    return 0;
}
