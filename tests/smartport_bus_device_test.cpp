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


// SmartPortBusDevice on the bench: the frames the firmware sends, built by
// hand, and what comes back — no ROM, no IWM. The boot tests prove the wire
// against real firmware; this pins the parts a boot never exercises:
//   * chain numbers come from the host (a //c+ starts at 2) — a device that
//     assumed 1 refused every //c+ READ with $2F;
//   * a frame whose checksum does not match gets NO reply (bug hunt 3: a
//     frame spliced from two transactions could otherwise write garbage);
//   * WRITE is two packets, command then data, and the block lands;
//   * a command packet that arrives INSTEAD of the promised data packet wins
//     (bug hunt 5: the abandoned WRITE latched `active()` for ever, and the
//     //c external port then owned $C0E0-$C0EF with the Disk II dead behind
//     it — and its stale block could still take a later data packet);
//   * FORMAT is gated like a write: offline with no media, $2B when
//     protected (bug hunt 6: it answered $00 to both);
//   * STATUS answers four bytes with the block count.

#include "SmartPortBusDevice.h"

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {

struct RamUnit final : pom2::SmartPortBusUnit {
    std::vector<uint8_t> blocks = std::vector<uint8_t>(512 * 4, 0);
    bool media = true, wp = false, unidisk = false;
    uint32_t capacity = 4;
    uint64_t id = 0;                                  // 0 = no identity check
    bool     hasMedia()       const override { return media; }
    uint64_t mediaIdentity()  const override { return id; }
    uint32_t blockCount()     const override { return media ? capacity : 0u; }
    bool     writeProtected() const override { return wp; }
    bool     isUnidisk35()    const override { return unidisk; }
    int      ejects = 0;
    void     requestEject()         override { ++ejects; }
    bool readBlock(uint32_t b, uint8_t out[512]) override
    { if (b >= 4) return false; std::memcpy(out, &blocks[b * 512], 512); return true; }
    bool writeBlock(uint32_t b, const uint8_t in[512]) override
    { if (b >= 4) return false; std::memcpy(&blocks[b * 512], in, 512); return true; }
};

// The sender's encoding ($C800 in the Liron dump): odd section then groups
// of seven behind a high-bits marker; checksum over header WIRE bytes and
// decoded contents, 4-and-4; every byte with bit 7.
std::vector<uint8_t> frame(uint8_t dest, uint8_t type, const std::vector<uint8_t>& body,
                           bool corruptChecksum = false)
{
    std::vector<uint8_t> w = { 0xFF, 0xFF, 0xC3 };
    const uint8_t odd = static_cast<uint8_t>(body.size() % 7);
    const uint8_t grp = static_cast<uint8_t>(body.size() / 7);
    const uint8_t hdr[7] = { dest, 0x00, type, 0x00, 0x00, odd, grp };
    uint8_t sum = 0;
    for (uint8_t h : hdr) { w.push_back(h | 0x80); sum ^= (h | 0x80); }
    auto section = [&](const uint8_t* p, int n) {
        uint8_t high = 0x80;
        for (int k = 0; k < n; ++k) if (p[k] & 0x80) high |= 0x40 >> k;
        w.push_back(high);
        for (int k = 0; k < n; ++k) { w.push_back(p[k] | 0x80); sum ^= p[k]; }
    };
    if (odd) section(body.data(), odd);
    for (int g = 0; g < grp; ++g) section(body.data() + odd + g * 7, 7);
    if (corruptChecksum) sum ^= 0x01;
    w.push_back(sum | 0xAA);
    w.push_back((sum >> 1) | 0xAA);
    w.push_back(0xC8);
    return w;
}

// One transaction as the firmware drives the lines: REQ up, bytes, REQ down
// (the ack), REQ up, read the reply, REQ down.
std::vector<uint8_t> transact(pom2::SmartPortBusDevice& d, const std::vector<uint8_t>& wire,
                              bool expectReply = true)
{
    d.reqChanged(true);
    for (uint8_t b : wire) d.hostWrote(b);
    d.hostWrote(0x00);                 // the drained-handshake store after $C8
    assert(!d.sense() && "a completed frame drops ACK");
    d.reqChanged(false);
    assert(d.sense());
    std::vector<uint8_t> reply;
    d.reqChanged(true);
    uint8_t b;
    while (d.hostReads(b)) reply.push_back(b);
    if (expectReply) assert(!reply.empty());
    d.reqChanged(false);
    return reply;
}

// Header status byte of a reply: after sync + $C3, byte index 4.
uint8_t replyStatus(const std::vector<uint8_t>& r)
{
    size_t i = 0; while (i < r.size() && r[i] != 0xC3) ++i;
    assert(i + 7 < r.size());
    return static_cast<uint8_t>(r[i + 5] & 0x7F);
}

// Decode the packet body after sync+$C3+7-byte header (same packing as frame()).
std::vector<uint8_t> replyBody(const std::vector<uint8_t>& r)
{
    size_t i = 0; while (i < r.size() && r[i] != 0xC3) ++i;
    assert(i + 8 < r.size());
    const uint8_t odd = static_cast<uint8_t>(r[i + 6] & 0x7F);
    const uint8_t grp = static_cast<uint8_t>(r[i + 7] & 0x7F);
    size_t p = i + 8;
    std::vector<uint8_t> body;
    auto section = [&](int n) {
        assert(p < r.size());
        const uint8_t high = r[p++];
        for (int k = 0; k < n; ++k) {
            assert(p < r.size());
            uint8_t v = static_cast<uint8_t>(r[p++] & 0x7F);
            if (high & static_cast<uint8_t>(0x40 >> k)) v |= 0x80;
            body.push_back(v);
        }
    };
    if (odd) section(odd);
    for (int g = 0; g < grp; ++g) section(7);
    return body;
}

}  // namespace

int main()
{
    {
        RamUnit unit;
        unit.unidisk = true;
        pom2::SmartPortBusDevice bus;
        bus.setUnit(0, &unit);
        bus.setUnitCount(1);
        bus.reset();
        auto check = [](const std::vector<uint8_t>& packet) {
            assert(packet.size() > 6 && packet[3] == 0xc3);
            assert(packet[4] == 0x80 && packet[5] == 0x82 && packet[6] == 0x81);
        };
        check(transact(bus, frame(2, 0, {5, 2})));
        auto data = transact(bus, frame(2, 0, {1, 3, 0, 8, 0, 0, 0}));
        check(data);
        assert(replyBody(data).size() == 512);
        transact(bus, frame(2, 0, {2, 3, 0, 8, 0, 0, 0}), false);
        check(transact(bus, frame(2, 2, std::vector<uint8_t>(512, 0x55))));
    }
    {
        RamUnit unit;
        unit.unidisk = true;
        unit.capacity = 1600;
        pom2::SmartPortBusDevice bus;
        bus.setUnit(0, &unit);
        bus.setUnitCount(1);
        bus.reset();
        const auto init = frame(1, 0, {5, 2});
        assert(replyStatus(transact(bus, init)) == 0x40);
        const auto status = frame(1, 0, {0, 3, 0, 8, 0});
        const auto read = frame(1, 0, {1, 3, 0, 8, 0, 0, 0});
        auto capacity = [&] {
            auto body = replyBody(transact(bus, status));
            assert(body.size() == 4 && bool(body[0] & 0x10) == unit.media);
            return body[1] | (body[2] << 8) | (body[3] << 16);
        };
        assert(replyStatus(transact(bus, read)) == 0);
        unit.capacity = 800;
        assert(capacity() == 1600);  // TN #4: STATUS alone cannot detect a swap
        assert(replyStatus(transact(bus, read)) == 0);
        assert(capacity() == 800);
        unit.media = false;
        assert(capacity() == 800);
        std::vector<uint8_t> saved;
        bus.appendSnapshotState(saved);
        bus.reset();
        assert(capacity() == 1600);
        assert(bus.loadSnapshotState(saved.data(), saved.size() - 1) == 0);
        const auto length = saved.size();
        saved.push_back(0xAA);   // next byte belongs to the enclosing card
        assert(bus.loadSnapshotState(saved.data(), saved.size()) == length);
        assert(capacity() == 800);
        unit.media = true;
        unit.capacity = 1600;
        assert(capacity() == 800);
        assert(replyStatus(transact(bus, read)) == 0 && capacity() == 1600);
        auto refused = [&](const std::vector<uint8_t>& wire) {
            bus.reqChanged(true);
            for (auto byte : wire) bus.hostWrote(byte);
            assert(bus.sense());      // no ACK
            bus.reqChanged(false);
            uint8_t byte;
            assert(!bus.hostReads(byte));
        };
        refused(frame(2, 0, {0, 3, 0, 8, 0}));
        refused(frame(1, 2, {0}));
        transact(bus, frame(1, 0, {2, 3, 0, 8, 0, 0, 0}), false);
        refused(status);
        refused(frame(2, 2, std::vector<uint8_t>(512, 0xAB)));
        assert(bus.active() && unit.blocks[0] == 0);
        const auto payload = frame(1, 2, std::vector<uint8_t>(512, 0xAC));
        assert(replyStatus(transact(bus, payload)) == 0);
        assert(!bus.active() && unit.blocks[0] == 0xAC);

        // [C] UniDisk 3.5 drive ROM, run: the drive checks the parameter count
        // against its own table ($E892) and answers $04; for a call with data,
        // after the data packet. INIT: 2, and $00 from a numbered drive.
        assert(replyStatus(transact(bus, frame(1, 0, {0, 2, 0, 8, 0}))) == 0x04);
        assert(replyStatus(transact(bus, frame(1, 0, {1, 2, 0, 8, 0, 0, 0}))) == 0x04);
        assert(replyStatus(transact(bus, frame(1, 0, {3, 3}))) == 0x04);
        assert(replyStatus(transact(bus, frame(1, 0, {5, 1}))) == 0x04);
        assert(replyStatus(transact(bus, init)) == 0x00);
        assert(replyStatus(transact(bus, frame(1, 0, {6, 1}))) == 0x01);
        assert(replyStatus(transact(bus, frame(1, 0, {8, 3, 0, 8, 12, 2, 0, 0, 0}))) == 0x04);
        transact(bus, frame(1, 0, {2, 2, 0, 8, 0, 0, 0}), false);
        {
            // …and the wrong count survives a session saved between the two.
            std::vector<uint8_t> mid;
            bus.appendSnapshotState(mid);
            bus.busReset();
            assert(bus.loadSnapshotState(mid.data(), mid.size()) == mid.size());
        }
        assert(replyStatus(transact(bus, frame(1, 2, std::vector<uint8_t>(512, 0xAD)))) == 0x04);
        assert(unit.blocks[0] == 0xAC);

        // READ $08 / WRITE $09 ([B] UniDisk TN #4, [C] ROM $E96E / $E987): 524
        // bytes, 12 tags first. A plain image has no tags: they read 0.
        std::vector<uint8_t> longBlock(524, 0x5E);
        for (int i = 0; i < 12; ++i) longBlock[i] = uint8_t(i + 1);
        transact(bus, frame(1, 0, {9, 4, 0, 8, 12, 2, 1, 0, 0}), false);
        assert(replyStatus(transact(bus, frame(1, 2, longBlock))) == 0x00);
        assert(unit.blocks[511] == 0xAC && unit.blocks[512] == 0x5E &&
               unit.blocks[1023] == 0x5E && unit.blocks[1024] == 0);
        std::fill_n(longBlock.begin(), 12, uint8_t{0});
        assert(replyBody(transact(bus, frame(1, 0, {8, 4, 0, 8, 0, 2, 1, 0, 0}))) == longBlock);

        // [C] ROM $E8B2-$E8BA: past the end of a protected disk, $2B not $2D.
        unit.wp = true;
        transact(bus, frame(1, 0, {2, 3, 0, 8, 0x40, 0x06, 0}), false);
        assert(replyStatus(transact(bus, payload)) == 0x2B);
        unit.wp = false;
        transact(bus, frame(1, 0, {2, 3, 0, 8, 0x40, 0x06, 0}), false);
        assert(replyStatus(transact(bus, payload)) == 0x2D);
        transact(bus, frame(1, 0, {2, 3, 0, 8, 0, 0, 0}), false);
        refused(status);
        bus.busReset();
        assert(!bus.active());
        assert(replyStatus(transact(bus, init)) == 0x40);
        assert(capacity() == 1600);
    }
    RamUnit u0, u1;
    for (int i = 0; i < 512; ++i) u0.blocks[512 + i] = static_cast<uint8_t>(i);   // block 1 pattern
    pom2::SmartPortBusDevice d;
    d.setUnit(0, &u0); d.setUnit(1, &u1); d.setUnitCount(2);
    d.reset();

    // A //c+ scan: INIT for device 2, then 3. First answers "more", second "last".
    assert(replyStatus(transact(d, frame(2, 0x00, {0x05, 0x02}))) == 0x00);
    assert(replyStatus(transact(d, frame(3, 0x00, {0x05, 0x02}))) == 0x7F);   // $FF & $7F
    // READ block 1 of unit 2 (= u0): contents = cmd, params, buf lo/hi, block lo/mid/hi, 2 pad
    auto r = transact(d, frame(2, 0x00, {0x01, 0x03, 0x00, 0x08, 0x01, 0x00, 0x00, 0x00, 0x00}));
    assert(replyStatus(r) == 0x00 && "READ on the host's number for u0 succeeds");
    assert(d.progress().blocksRead == 1);
    // Unit 1 is device 3 now; device 1 does not exist on this chain.
    r = transact(d, frame(1, 0x00, {0x01, 0x03, 0x00, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00}));
    assert(replyStatus(r) == 0x11 && "no unit was assigned number 1");

    // A header claiming more than six odd bytes is not a packet this bus can
    // carry (the odd section is the remainder of a 7-byte grouping, and the
    // high-bits marker holds six bits). Decoding it shifted the marker by up
    // to 127 places — undefined behaviour reachable from any guest that
    // writes its own header byte to $C0nD (bug hunt #9). The frame must be
    // refused outright: not parsed, not answered, and the device still
    // serves the next well-formed transaction.
    {
        const bool parsedBefore = d.progress().packetParsed;
        std::vector<uint8_t> bad = { 0xFF, 0xFF, 0xC3,
                                     0x82, 0x80, 0x80, 0x80, 0x80,
                                     0xFF,      // odd count = $7F
                                     0x80 };    // group count = 0
        for (int i = 0; i < 1 + 127; ++i) bad.push_back(0xAA);
        bad.push_back(0xAA); bad.push_back(0xAA); bad.push_back(0xC8);
        pom2::SmartPortBusDevice fresh;
        fresh.setUnit(0, &u0); fresh.setUnit(1, &u1); fresh.setUnitCount(2);
        fresh.reset();
        assert(replyStatus(transact(fresh, frame(2, 0x00, {0x05, 0x02}))) == 0x00);
        fresh.reqChanged(true);
        for (uint8_t b : bad) fresh.hostWrote(b);
        fresh.hostWrote(0x00);
        fresh.reqChanged(false);
        fresh.reqChanged(true);
        uint8_t rb;
        assert(!fresh.hostReads(rb) && "an oversized odd count was answered");
        fresh.reqChanged(false);
        // `packetParsed` is sticky across a device's life; `bodyBytes` is
        // per frame — a refused frame decodes nothing.
        assert(fresh.progress().bodyBytes == 0 &&
               "an oversized odd count was decoded instead of refused");
        (void)parsedBefore;
        // Still alive: a well-formed READ afterwards is served.
        auto ok = transact(fresh, frame(2, 0x00, {0x01, 0x03, 0x00, 0x08, 0x01, 0x00, 0x00, 0x00, 0x00}));
        assert(replyStatus(ok) == 0x00 && "the device did not recover from the refused frame");
    }

    // A garbled frame: same READ, checksum off by one bit → NO ack and NO
    // reply ([C] UniDisk 3.5 ROM $EAC9 -> $EAFD -> $EA69: the ACK at $EAD5 is
    // on the success path only), so the host's sender times out and sends
    // the packet again. POM2 used to ack it (bug hunt 2026-12-19).
    d.reqChanged(true);
    for (uint8_t b : frame(2, 0x00, {0x01, 0x03, 0x00, 0x08, 0x01, 0x00, 0x00, 0x00, 0x00}, true))
        d.hostWrote(b);
    assert(d.sense() && "a frame with a bad checksum was acknowledged");
    // Until REQ falls the drive looks at nothing: a frame sent on top of the
    // refused one is not taken.
    for (uint8_t b : frame(2, 0x00, {0x01, 0x03, 0x00, 0x08, 0x01, 0x00, 0x00, 0x00, 0x00}))
        d.hostWrote(b);
    assert(d.sense() && "the wire was read before REQ fell");
    d.reqChanged(false);
    d.reqChanged(true);
    uint8_t junk;
    assert(!d.hostReads(junk) && "a frame with a bad checksum is not served");
    // …and the host is not left staring at $00. The firmware's receive loop
    // (`$CA02: LDA $C08C,X / BPL`) only counts bytes with bit 7 set against
    // its 30-byte timeout; a data register stuck at $00 never reaches it and
    // the //c hung for good (bug hunt 2026-09-16). An idle bus reads $FF.
    assert(d.readDataRegister() == 0xFF && "no reply must read as an idle bus");
    d.reqChanged(false);
    assert(d.progress().badChecksums == 1);
    assert(d.progress().blocksRead == 1 && "…and it did not read a block");

    // Idle-bus reads and media changes mid-WRITE, on a device of their own
    // so the counters asserted around this block are not disturbed.
    {
        RamUnit a, b;
        pom2::SmartPortBusDevice e;
        e.setUnit(0, &a); e.setUnit(1, &b); e.setUnitCount(2);
        e.reset();
        assert(replyStatus(transact(e, frame(2, 0x00, {0x05, 0x02}))) == 0x00);   // unit 2 = slot 0
        assert(replyStatus(transact(e, frame(3, 0x00, {0x05, 0x02}))) == 0x7F);   // unit 3 = slot 1

        // A reply whose bytes are all taken is still on the wire until REQ
        // drops: "nothing yet" ($00) there, not the idle $FF — the host is
        // about to poll SENSE, and a stray bit-7 byte would be one it never
        // asked for.
        e.reqChanged(true);
        for (uint8_t w : frame(2, 0x00, {0x01, 0x03, 0x00, 0x08, 0x01, 0x00, 0x00, 0x00, 0x00}))
            e.hostWrote(w);
        e.hostWrote(0x00);
        e.reqChanged(false);
        e.reqChanged(true);
        uint8_t rb;
        while (e.hostReads(rb)) {}
        assert(e.readDataRegister() == 0x00 && "a consumed reply reads as nothing-yet");
        e.reqChanged(false);
        assert(e.readDataRegister() == 0xFF && "once REQ drops, the bus is idle again");

        // The OTHER unit changing medium leaves a pending WRITE alone.
        std::vector<uint8_t> blk(512, 0x3C);
        transact(e, frame(3, 0x00, {0x02, 0x03, 0x00, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00}),
                 /*expectReply=*/false);
        assert(e.transactionInvolves(0x2) && !e.transactionInvolves(0x1));
        e.mediaChanged(0x1);
        auto rr = transact(e, frame(3, 0x02, blk));
        assert(replyStatus(rr) == 0x00 && "a change on another unit failed the write");
        assert(b.blocks[0] == 0x3C && "the write did not land");

        // The TARGET unit changing refuses the data — with a reply, never
        // silence — and nothing is written.
        const uint8_t before = b.blocks[3 * 512];
        transact(e, frame(3, 0x00, {0x02, 0x03, 0x00, 0x08, 0x03, 0x00, 0x00, 0x00, 0x00}),
                 /*expectReply=*/false);
        e.mediaChanged(0x2);
        rr = transact(e, frame(3, 0x02, blk));
        assert(replyStatus(rr) == 0x27 && "a write to a disk that left was not refused");
        assert(b.blocks[3 * 512] == before && "the refused block was written anyway");
        assert(!e.active() && "the refusal left the bus mid-transaction");
        assert(e.progress().blocksWritten == 1);

        // A disk SWAPPED for another, never empty in between: the presence
        // mask cannot see it, the medium's identity does (bug hunt
        // 2026-10-16).
        b.id = 7;
        const uint8_t blk1 = b.blocks[1 * 512];
        transact(e, frame(3, 0x00, {0x02, 0x03, 0x00, 0x08, 0x01, 0x00, 0x00, 0x00, 0x00}),
                 /*expectReply=*/false);
        b.id = 8;
        rr = transact(e, frame(3, 0x02, blk));
        assert(replyStatus(rr) == 0x27 && "a write to a swapped-in disk was not refused");
        assert(b.blocks[1 * 512] == blk1 && "the swapped-in disk took the block");

        // The same through a snapshot: a WRITE pending in the blob, restored
        // over another disk, is refused; over the same disk it lands.
        for (const bool sameDisk : {false, true}) {
            b.id = 9;
            transact(e, frame(3, 0x00, {0x02, 0x03, 0x00, 0x08, 0x01, 0x00, 0x00, 0x00, 0x00}),
                     /*expectReply=*/false);
            std::vector<uint8_t> blob;
            e.appendSnapshotState(blob);
            e.reset();
            if (!sameDisk) b.id = 10;
            assert(e.loadSnapshotState(blob.data(), blob.size()) == blob.size());
            rr = transact(e, frame(3, 0x02, blk));
            assert(replyStatus(rr) == (sameDisk ? 0x00 : 0x27) &&
                   "a restored WRITE checked the wrong disk");
            assert((b.blocks[1 * 512] == 0x3C) == sameDisk);
        }
        b.id = 0;
    }

    // WRITE block 2 of unit 3 (= u1): command packet, then a $82 data packet.
    transact(d, frame(3, 0x00, {0x02, 0x03, 0x00, 0x08, 0x02, 0x00, 0x00, 0x00, 0x00}),
             /*expectReply=*/false);
    std::vector<uint8_t> data(512);
    for (int i = 0; i < 512; ++i) data[i] = static_cast<uint8_t>(0xA5 ^ i);
    r = transact(d, frame(3, 0x02, data));
    assert(replyStatus(r) == 0x00);
    assert(std::memcmp(&u1.blocks[2 * 512], data.data(), 512) == 0 && "the block landed");
    assert(d.progress().blocksWritten == 1);

    // STATUS code 0 on unit 2: four bytes, online, 4 blocks.
    r = transact(d, frame(2, 0x00, {0x00, 0x03, 0x00, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00}));
    assert(replyStatus(r) == 0x00);
    {
        size_t i = 0; while (r[i] != 0xC3) ++i;
        const uint8_t odd = static_cast<uint8_t>(r[i + 6] & 0x7F);
        assert(odd == 4);
        const uint8_t high = r[i + 8];
        const uint8_t gen  = static_cast<uint8_t>((r[i + 9] & 0x7F) | ((high << 1) & 0x80));
        assert((gen & 0x10) && "online: media in the unit");
        assert((r[i + 10] & 0x7F) == 4 && "block count low byte");
    }

    // A command packet ends whatever came before it. A WRITE whose data
    // packet never arrives (a guest driving the bus by hand: the Liron firmware
    // itself, [C] $CA67-$CA72, resends a data packet five times and then resets
    // the bus and rescans, $CDED) used to latch `pendingWrite_` for
    // ever: `active()` stayed true and the //c external port went on claiming
    // every $C0E0-$C0EF access, with the Disk II dead behind it.
    {
        uint8_t before[512];
        std::memcpy(before, &u1.blocks[3 * 512], 512);
        // WRITE block 3 of unit 3 (= u1), command packet only…
        transact(d, frame(3, 0x00, {0x02, 0x03, 0x00, 0x08, 0x03, 0x00, 0x00, 0x00, 0x00}),
                 /*expectReply=*/false);
        assert(d.active() && "the bus is busy between the two packets");
        // …then a READ instead of the data packet the drive was promised.
        r = transact(d, frame(2, 0x00, {0x01, 0x03, 0x00, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00}));
        assert(replyStatus(r) == 0x00 && "the new command is served");
        assert(!d.active() && "…and the abandoned WRITE does not latch the bus");
        // A data packet arriving now belongs to nothing: the stale unit,
        // command and block went with the WRITE.
        std::vector<uint8_t> stray(512, 0x5A);
        transact(d, frame(3, 0x02, stray), /*expectReply=*/false);
        assert(std::memcmp(&u1.blocks[3 * 512], before, 512) == 0 &&
               "a stray data packet must not write the abandoned block");
        assert(d.progress().blocksWritten == 1 && "…and writes nothing at all");
    }

    // FORMAT is a write of the whole medium, so it answers the same refusals
    // as one: offline with no media, write-protected when protected.
    {
        const std::vector<uint8_t> fmt = {0x03, 0x01, 0x00, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00};
        u1.media = false;
        assert(replyStatus(transact(d, frame(3, 0x00, fmt))) == 0x2F &&
               "FORMAT on an empty bay is offline");
        u1.media = true;
        u1.wp = true;
        assert(replyStatus(transact(d, frame(3, 0x00, fmt))) == 0x2B &&
               "FORMAT on a write-protected unit is refused");
        u1.wp = false;
        assert(replyStatus(transact(d, frame(3, 0x00, fmt))) == 0x00);
        assert(replyStatus(transact(d, frame(1, 0x00, fmt))) == 0x11 &&
               "FORMAT on a number nobody was assigned is a bad unit");
    }

    // CONTROL code 4 (EJECT, TN SmartPort #2): a UniDisk 3.5 holding a disk
    // asks its owner to take it out; a hard disk, an empty drive and the
    // other codes are acknowledged and nothing happens. The code rides in
    // the command packet, the control list in the data packet after it.
    {
        auto control = [&](uint8_t dev, uint8_t code) {
            transact(d, frame(dev, 0x00, {0x04, 0x03, 0x00, 0x08, code, 0x00, 0x00, 0x00, 0x00}),
                     /*expectReply=*/false);
            return replyStatus(transact(d, frame(dev, 0x02, {0x00, 0x00})));
        };
        u1.unidisk = true;
        assert(control(3, 0x04) == 0x00 && u1.ejects == 1 && "EJECT takes the 3.5\" out");
        // [B] IIc Technical Reference, 2nd ed., p. 228: a UniDisk "does not
        // respond to the Reset call"; [C] both ROMs run together: a list of 22
        // bytes is answered. [B] IWM spec rev 19 page 3: an idle line reads as
        // zeros, never $FF.
        transact(d, frame(3, 0x00, {0x04, 0x03, 0x00, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00}), false);
        assert(transact(d, frame(3, 0x02, {0x00, 0x00}), false).empty() && "Reset gets no answer");
        d.reqChanged(true);
        assert(d.readDataRegister() == 0xFF && "the next exchange starts clean");
        d.reqChanged(false);
        transact(d, frame(3, 0x00, {0x04, 0x03, 0x00, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00}), false);
        d.reqChanged(true);
        for (uint8_t b : frame(3, 0x02, {0x00, 0x00})) d.hostWrote(b);
        d.reqChanged(false);
        d.reqChanged(true);
        assert(d.readDataRegister() == 0x00 && "the host waits for a byte that never comes");
        d.reqChanged(false);
        transact(d, frame(3, 0x00, {0x04, 0x03, 0x00, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00}), false);
        assert(replyStatus(transact(d, frame(3, 0x02, std::vector<uint8_t>(22, 0)))) == 0x00);
        assert(u1.ejects == 1 && "device reset ejects nothing");
        u1.media = false;
        assert(control(3, 0x04) == 0x00 && u1.ejects == 1 && "an empty drive has nothing to eject");
        u1.media = true;
        u1.unidisk = false;
        assert(control(3, 0x04) == 0x00 && u1.ejects == 1 &&
               "a fixed disk returns from EJECT without an error");
        assert(control(1, 0x04) == 0x11 && "EJECT on a number nobody was assigned is a bad unit");
    }

    // DIB (STATUS code 3). Kind is a property of the drive, not of the
    // disk in it: a 4-block unit is a hard disk (type $02, $20) with or
    // without media; a UniDisk 3.5 is type $01, subtype $00 — UniDisk 3.5
    // #5 — even with the door open. Cmd $41 is >= $0A → $01, as the Liron
    // dump ($CC5B) does.
    {
        r = transact(d, frame(2, 0x00, {0x00, 0x03, 0x00, 0x08, 0x03, 0x00, 0x00, 0x00, 0x00}));
        assert(replyStatus(r) == 0x00);
        const auto dib = replyBody(r);
        assert(dib.size() == 25);
        assert(dib[21] == 0x02 && dib[22] == 0x20);
        u0.media = false;
        r = transact(d, frame(2, 0x00, {0x00, 0x03, 0x00, 0x08, 0x03, 0x00, 0x00, 0x00, 0x00}));
        assert(replyStatus(r) == 0x00);
        const auto emptyHd = replyBody(r);
        assert(emptyHd[21] == 0x02 && emptyHd[22] == 0x20 &&
               "an empty hard disk is still a hard disk");
        assert(emptyHd[4] == 13);
        u0.unidisk = true;
        r = transact(d, frame(2, 0x00, {0x00, 0x03, 0x00, 0x08, 0x03, 0x00, 0x00, 0x00, 0x00}));
        assert(replyStatus(r) == 0x00);
        const auto emptyFloppy = replyBody(r);
        assert(emptyFloppy[21] == 0x01 && emptyFloppy[22] == 0x00 &&
               "an empty UniDisk 3.5 is $00, not Apple 3.5 Drive $C0");
        // "DISK 3.5" — the UniDisk 3.5's own DIB name (TN SmartPort #7).
        assert(emptyFloppy[4] == 8 && emptyFloppy[5] == 'D' && emptyFloppy[12] == '5');
        // Padded with spaces to all sixteen bytes, the last one included
        // (a 15-character literal used to leave its NUL there).
        for (int i = 13; i < 21; ++i) assert(emptyFloppy[i] == ' ');
        for (int i = 18; i < 21; ++i) assert(emptyHd[i] == ' ');
        u0.unidisk = false;
        u0.media = true;
        r = transact(d, frame(2, 0x00, {0x41, 0x03, 0x00, 0x08, 0x01, 0x00, 0x00, 0x00, 0x00}));
        assert(replyStatus(r) == 0x01 && "extended READ is not a UniDisk command");
    }

    // Snapshot in the middle of a transaction: the command is in, the ack
    // given, REQ not yet released. A restored device must still put the
    // reply on the wire when REQ drops — the rewind ring lands here.
    {
        d.reqChanged(true);
        for (uint8_t b : frame(2, 0x00, {0x01, 0x03, 0x00, 0x08, 0x01, 0x00, 0x00, 0x00, 0x00}))
            d.hostWrote(b);
        assert(!d.sense());
        std::vector<uint8_t> blob;
        d.appendSnapshotState(blob);

        pom2::SmartPortBusDevice restored;
        restored.setUnit(0, &u0); restored.setUnit(1, &u1); restored.setUnitCount(2);
        assert(restored.loadSnapshotState(blob.data(), blob.size()) == blob.size());
        assert(!restored.sense() && "mid-transaction: ACK still low");
        restored.reqChanged(false);
        assert(restored.sense());
        restored.reqChanged(true);
        std::vector<uint8_t> reply; uint8_t rb;
        while (restored.hostReads(rb)) reply.push_back(rb);
        restored.reqChanged(false);
        assert(replyStatus(reply) == 0x00 && "the READ armed before the snapshot is served after it");
        // the chain numbers travelled too: device 3 is still u1
        assert(replyStatus(transact(restored,
            frame(3, 0x00, {0x00, 0x03, 0x00, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00}))) == 0x00);
        // and a truncated blob is refused cleanly
        pom2::SmartPortBusDevice bad;
        assert(bad.loadSnapshotState(blob.data(), blob.size() / 2) == 0);
        // finish the original's transaction so the device below starts idle
        d.reqChanged(false); d.reqChanged(true);
        while (d.hostReads(rb)) {}
        d.reqChanged(false);
    }

    // A bus reset forgets the numbers: device 1 is assignable again.
    d.busReset();
    assert(replyStatus(transact(d, frame(1, 0x00, {0x05, 0x02}))) == 0x00);
    r = transact(d, frame(1, 0x00, {0x01, 0x03, 0x00, 0x08, 0x01, 0x00, 0x00, 0x00, 0x00}));
    assert(replyStatus(r) == 0x00);

    std::printf("smartport_bus_device: OK — host-assigned numbers, checksum "
                "enforced, two-packet WRITE, a new command drops the pending "
                "one, FORMAT gated like a write, STATUS bytes, UniDisk DIB, "
                "snapshot mid-transaction\n");
    return 0;
}
