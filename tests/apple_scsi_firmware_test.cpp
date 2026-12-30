// SPDX-License-Identifier: GPL-3.0-or-later
#include "M6502.h"
#include "EmulationController.h"
#include "StorageCoordinator.h"
#include "Settings.h"
#include "DiskIICard.h"
#include "ResourcePaths.h"
#include "SlotCardFactory.h"
#include "Sha256.h"
#include "TestTempPath.h"
#include "scsi/AppleScsiCard.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>

// Program the card through its slot MMIO. Check phase and REQ for every
// transferred byte so a stale status cannot be mistaken for sense data.
static bool senseIsolation(Memory& mem, pom2::scsi::AppleScsiCard& card)
{
    auto write = [&](int reg, int value) { mem.memWrite(0xc0f0+reg, uint8_t(value)); };
    auto read = [&](int reg) { return mem.memRead(0xc0f0+reg); };
    bool restoredPartialRead = false;
    auto command = [&](int id, std::array<uint8_t,6> cdb, std::vector<uint8_t>& data, int status) {
        data.clear();
        write(3,0); write(0,0x80 | (1 << id)); write(1,5);
        if (!(read(4) & 0x40)) return false;
        write(1,0); write(3,2);
        for (auto byte : cdb) {
            if ((read(4)&0x3c)!=0x28) return false;
            write(0,byte); write(1,0x11); write(1,1);
        }
        write(1,0);
        while ((read(4)&0x3c)==0x24 && data.size()<512) {
            if (!restoredPartialRead && data.size() == 7) {
                std::vector<uint8_t> snapshot;
                card.appendSnapshotState(snapshot);
                card.onReset();
                if (!card.restoreRuntime(snapshot.data(), snapshot.size())) return false;
                restoredPartialRead = true;
            }
            data.push_back(read(0)); write(1,0x10); write(1,0);
        }
        if ((read(4)&0x3c)!=0x2c || read(0)!=status) return false;
        write(1,0x10); write(1,0);
        if ((read(4)&0x3c)!=0x3c || read(0)!=0) return false;
        write(1,0x10); write(1,0);
        return !(read(4)&0x40);
    };
    std::vector<uint8_t> bytes;
    const std::array<uint8_t,6> sense{3,0,0,0,18,0};
    if (!command(6,{8,0x1f,0xff,0xff,1,0},bytes,2)) return false;
    if (!command(5,sense,bytes,0) || bytes.size()!=18 || bytes[2] || bytes[12]) return false;
    if (!command(6,sense,bytes,0) || bytes.size()!=18) return false;
    if (bytes[2]!=5 || bytes[12]!=0x21) return false;
    // That command was restored from a record, which names no block. Again, without one.
    if (bytes[0]!=0x70 || !command(6,{8,0x1f,0xff,0xff,1,0},bytes,2) || !command(6,sense,bytes,0)) return false;
    // The first invalid block, with Valid: X3.131-1986 pp. 65, 96.
    if (bytes[0]!=0xf0 || bytes[3] || bytes[4]!=0x1f || bytes[5]!=0xff || bytes[6]!=0xff) return false;
    // The link bit: refused, key 5 (p. 58).
    if (!command(6,{0,0,0,0,0,1},bytes,2) || !command(6,sense,bytes,0) || bytes[0]!=0x70 || bytes[2]!=5) return false;
    return command(6,sense,bytes,0) && bytes.size()==18 && !bytes[2] && !bytes[12];
}

// Follow the power-on slot scan instruction by instruction until the
// motherboard has actually visited the SCSI page and reached the floppy.
static bool fallback(const std::array<uint8_t, 16384>& firmware,
                     const std::string& host, const std::string& floppy,
                     const std::string& unbootable)
{
    Memory mem;
    M6502 cpu(&mem);
    mem.setCpu(&cpu);
    mem.setIIEMode(true);
    mem.clearRam();
    mem.resetSoftSwitches();
    if (!mem.loadAppleIIRom(host.c_str())) return false;
    auto card = std::make_unique<pom2::scsi::AppleScsiCard>(firmware);
    if (!unbootable.empty() && !card->disk(0).loadImage(unbootable)) return false;
    mem.slotBus().plug(7, std::move(card));
    auto disk = std::make_unique<DiskIICard>();
    if (!disk->loadBootRom(pom2::findResource("roms/disk2.rom")) ||
        !disk->insertDisk(floppy)) return false;
    disk->setWriteBackEnabled(false);
    mem.slotBus().plug(6, std::move(disk));
    cpu.setCpuMode(M6502::CpuMode::CMOS);
    cpu.hardReset();
    bool enteredScsi = false, enteredFloppy = false;
    while (mem.getCycleCounter() < 40000000 && !enteredFloppy) {
        const auto pc = cpu.getProgramCounter();
        if (pc == 0xc700) enteredScsi = true;
        if (pc == 0xc600) enteredFloppy = true;
        cpu.step();
    }
    cpu.run(14000000);
    std::string screen;
    for (int row = 0; row < 24; ++row)
        for (int col = 0; col < 40; ++col)
            screen += char(mem.peekMainRam(1024+(row%8)*128+(row/8)*40+col)&127);
    if (!enteredScsi || !enteredFloppy || screen.find("DOS VERSION 3.3") == std::string::npos) {
        std::fprintf(stderr, "SCSI=%d Disk II=%d PC=%04X %s\n",
                     enteredScsi, enteredFloppy, cpu.getProgramCounter(), screen.c_str());
        return false;
    }
    return true;
}

// No ROM needed: the registers alone drive the bus.
static bool busAndRecords()
{
    using pom2::scsi::AppleScsiCard;
    const auto path = pom2test::tempPath("pom2-scsi-bus.hdv");
    { std::ofstream f(path, std::ios::binary); const std::string zero(64 * 512, '\0'); f.write(zero.data(), std::streamsize(zero.size())); }
    // Declared before the card, so the card saves into the file before it
    // goes: the other order left a rescued copy in the temp folder each run.
    struct Remove { const std::string& p; ~Remove() { std::error_code e; std::filesystem::remove(p, e); } } remove{path};
    const auto card = std::make_unique<AppleScsiCard>(std::array<uint8_t, 16384>{});
    auto write = [&](int reg, int value) { card->deviceSelectWrite(uint8_t(reg), uint8_t(value)); };
    auto read = [&](int reg) { return card->deviceSelectRead(uint8_t(reg)); };
    if (!card->disk(0).loadImage(path)) return false;
    card->disk(0).setWriteBackEnabled(true);
    auto send = [&](uint8_t byte) { write(0, byte); write(1, 0x11); write(1, 1); };
    // A TEST UNIT READY, which takes the UNIT ATTENTION a power-on leaves:
    // without it the first WRITE below would be refused once.
    auto takeAttention = [&] {
        write(3, 0); write(0, 0x80 | (1 << 6)); write(1, 5); write(1, 0); write(3, 2);
        for (int i = 0; i < 6; ++i) send(0);
        write(1, 0);
        const int status = read(0);
        for (int i = 0; i < 2; ++i) { write(1, 0x10); write(1, 0); }   // STATUS, COMMAND COMPLETE
        return status == 2 && !(read(4) & 0x40);
    };
    if (!takeAttention()) { std::puts("no UNIT ATTENTION after power-on"); return false; }
    write(3, 0); write(0, 0x80 | (1 << 6)); write(1, 5); write(1, 0); write(3, 2);
    const uint8_t cdb[6] = {10, 0, 0, 3, 1, 0};                    // WRITE(6), block 3
    send(cdb[0]);

    // One CDB byte in, REQ up again: the length is known. A record saying
    // otherwise ran the next byte as a whole command, past its end.
    std::vector<uint8_t> record;
    card->appendSnapshotState(record);
    auto accepts = [&](const std::vector<uint8_t>& r) {
        AppleScsiCard other(std::array<uint8_t, 16384>{});
        return other.restoreRuntime(r.data(), r.size());
    };
    if (!accepts(record)) { std::puts("a genuine record was refused"); return false; }
    for (int expected : {0, 1, 5}) {
        auto forged = record;
        forged[40] = uint8_t(expected);
        if (accepts(forged)) { std::puts("a short CDB length was accepted"); return false; }
    }

    for (int i = 1; i < 6; ++i) send(cdb[i]);
    write(3, 0);
    for (int i = 0; i < 511; ++i) send(0x11);

    // The disk taken out in the middle of the transfer: what is saved then
    // comes back as it was, or the session never loads again.
    std::vector<uint8_t> loaded, gone, again;
    card->appendSnapshotState(loaded);
    {
        AppleScsiCard empty(std::array<uint8_t, 16384>{});
        if (!empty.restoreRuntime(loaded.data(), loaded.size())) return false;
        empty.appendSnapshotState(gone);                          // no medium in this one
        AppleScsiCard twice(std::array<uint8_t, 16384>{});
        if (!twice.restoreRuntime(gone.data(), gone.size())) return false;
        twice.appendSnapshotState(again);
        if (again != gone) { std::puts("a write without its disk does not round-trip"); return false; }
    }

    send(0xee);                                                   // ICR still asserts the data bus
    if ((read(4) & 0x3c) != 0x2c || read(0) != 0) {
        std::printf("status byte $%02X, the last data byte leaks into it\n", read(0));
        return false;
    }
    uint8_t block[512];
    if (!card->disk(0).readBlock(3, block) || block[0] != 0x11 || block[511] != 0xee) return false;

    // [B] NCR SP-1051 p. 12, ICR bit 7 (page image read): ASSERT RST resets
    // the chip's registers but the interrupt latch and the bit itself, and
    // holds RST on the bus until the bit is written 0.
    write(2, 0x80); write(3, 0x03); write(4, 0x40); write(0, 0x5a);
    write(1, 0x80 | 0x01);
    if (read(1) != 0x80 || read(2) != 0 || read(3) != 0 || !(read(5) & 0x10) ||
        !(read(4) & 0x80) || (read(4) & 0x40)) {
        std::printf("ASSERT RST: ICR $%02X mode $%02X TCR $%02X BSR $%02X bus $%02X\n",
                    read(1), read(2), read(3), read(5), read(4));
        return false;
    }
    write(1, 0);
    if ((read(4) & 0x80) || !(read(5) & 0x10)) { std::puts("RST or the IRQ latch"); return false; }
    (void)read(7);                                            // reset parity/interrupts
    if (read(5) & 0x10) { std::puts("the IRQ latch did not clear"); return false; }

    // RESET in the middle of the next WRITE to that block. The slot's RESET
    // reaches the 5380 alone ([D] MAME a2scsi @ mame0289; [B] SP-1051 § 9.1):
    // the target keeps BSY, and a driver clocking ACK until the bus is free
    // completes the block with what follows — zeros here.
    uint8_t before[512];
    std::copy(block, block + 512, before);
    auto start = [&](int stop) {
        if (!card->disk(0).writeBlock(3, before)) return false;
        write(3, 0); write(0, 0x80 | (1 << 6)); write(1, 5); write(1, 0); write(3, 2);
        for (int i = 0; i < std::min(stop, 6); ++i) send(cdb[i]);
        write(3, 0);
        for (int i = 6; i < stop; ++i) send(0x77);
        return (read(4) & 0x40) != 0;
    };
    for (const int stop : {1, 4, 6, 100}) {            // in the CDB, then in the data
        if (!start(stop)) { std::puts("the write did not start"); return false; }
        card->onReset();
        if (!(read(4) & 0x40)) { std::puts("RESET freed the bus: no SCSI RST on RESET"); return false; }
        for (int i = 0; i < 1024 && (read(4) & 0x40); ++i) send(0);
        if (read(4) & 0x40) { std::puts("the bus never came free"); return false; }
        uint8_t expected[512];
        std::copy(before, before + 512, expected);
        if (stop >= 6) {                                // the CDB went whole: the block is written
            std::fill_n(expected, 512, uint8_t(0));
            std::fill_n(expected, stop - 6, uint8_t(0x77));
        }                                               // else zeros ended the CDB: 256 blocks, refused
        if (!card->disk(0).readBlock(3, block) || !std::equal(block, block + 512, expected)) {
            std::printf("after a RESET at %d bytes the block holds $%02X $%02X ... $%02X\n",
                        stop, block[0], block[stop >= 6 ? stop - 6 : 1], block[511]);
            return false;
        }
    }
    // A power cycle restarts the drives: the bus RST, and the block keeps
    // what it held.
    for (const int stop : {1, 4, 6, 100}) {
        if (!start(stop)) { std::puts("the write did not start"); return false; }
        card->onPowerCycle();
        if (read(4) & 0x40) { std::puts("a power cycle left the bus busy"); return false; }
        for (int i = 0; i < 1024; ++i) send(0);
        if (!card->disk(0).readBlock(3, block) || !std::equal(block, block + 512, before)) {
            std::puts("a power cycle in mid-write damaged the block");
            return false;
        }
        card->onReset();
        if (!takeAttention()) { std::puts("no UNIT ATTENTION after the power cycle"); return false; }
    }

    // [B] X3.131-1986 p. 63: sense data lives until the next command. An
    // illegal opcode, then TEST UNIT READY, then REQUEST SENSE: no error.
    auto command = [&](std::array<uint8_t, 6> bytes, std::vector<uint8_t>& data) {
        data.clear();
        write(3, 0); write(0, 0x80 | (1 << 6)); write(1, 5); write(1, 0); write(3, 2);
        for (const uint8_t b : bytes) send(b);
        write(1, 0);
        while ((read(4) & 0x3c) == 0x24 && data.size() < 64) {   // DATA IN
            data.push_back(read(0)); write(1, 0x10); write(1, 0);
        }
        const int status = (read(4) & 0x3c) == 0x2c ? read(0) : -1;
        write(1, 0x10); write(1, 0);                             // STATUS
        write(1, 0x10); write(1, 0);                             // COMMAND COMPLETE
        return status;
    };
    std::vector<uint8_t> data;
    // UNIT ATTENTION ([B] X3.131-1986 pp. 52-53, X3.131-1994 pp. 83, 123).
    // The power cycle above left one: INQUIRY is served and keeps it, the next
    // command is refused once, REQUEST SENSE says key 6, ASC $29.
    card->onPowerCycle();
    const std::array<uint8_t, 6> inquiry{0x12, 0, 0, 0, 36, 0}, test{}, ask{3, 0, 0, 0, 18, 0};
    auto senseIs = [&](uint8_t key, uint8_t code) {
        return command(ask, data) == 0 && data.size() == 18 && data[2] == key && data[12] == code;
    };
    if (command(inquiry, data) != 0 || data.size() != 36 || command(test, data) != 2 ||
        !senseIs(6, 0x29) || command(test, data) != 0 || !senseIs(0, 0)) {
        std::puts("no UNIT ATTENTION after a power cycle");
        return false;
    }
    // Asked for directly, it is reported and cleared; and a record carries it.
    card->onPowerCycle();
    record.clear();
    card->appendSnapshotState(record);
    if (record[0] != 2 || !senseIs(6, 0x29) || command(test, data) != 0) {
        std::puts("REQUEST SENSE did not take the UNIT ATTENTION");
        return false;
    }
    if (!card->restoreRuntime(record.data(), record.size()) || command(test, data) != 2 || !senseIs(6, 0x29)) {
        std::puts("a record lost the pending UNIT ATTENTION");
        return false;
    }
    // A record does not say which block was bad: after a rewind, none is named.
    const int first = command({8, 0x11, 0x11, 0x11, 1, 0}, data);
    record.clear();
    card->appendSnapshotState(record);
    const int second = command({8, 0x12, 0x22, 0x22, 1, 0}, data);
    if (first != 2 || second != 2 || !card->restoreRuntime(record.data(), record.size()) ||
        !senseIs(5, 0x21) || (data[0] & 0x80) != 0) {
        std::puts("REQUEST SENSE named a block of the timeline left behind");
        return false;
    }
    auto unknownCode = record, cut = record;
    unknownCode.back() = 0x55;
    cut.pop_back();
    if (accepts(unknownCode) || accepts(cut)) {
        std::puts("a forged UNIT ATTENTION was accepted");
        return false;
    }
    // None pending: the record of before, which an older POM2 reads.
    // (ID 5 holds no disk and was never spoken to: its own is still there.)
    record.back() = 0; record[record.size() - 2] = 0;
    if (!card->restoreRuntime(record.data(), record.size())) return false;
    record.clear();
    card->appendSnapshotState(record);
    if (record[0] != 1 || !accepts(record) || command(test, data) != 0) {
        std::puts("a record with nothing pending changed format");
        return false;
    }
    // Another disk in the drive: one refusal, ASC $28.
    if (!card->disk(0).loadImage(path) || command(test, data) != 2 || !senseIs(6, 0x28) ||
        command(test, data) != 0) {
        std::puts("no UNIT ATTENTION after a medium change");
        return false;
    }
    // An empty bay is off the bus; the disk put in it later is announced,
    // through a record taken before the guest is told.
    card->disk(0).eject();
    write(3, 0); write(0, 0x80 | (1 << 6)); write(1, 5);
    const bool answered = read(4) & 0x40;
    write(1, 0);
    if (answered || !card->disk(0).loadImage(path)) {
        std::puts("an empty bay answered a selection");
        return false;
    }
    record.clear();
    card->appendSnapshotState(record);
    if (!card->restoreRuntime(record.data(), record.size()) || command(test, data) != 2 ||
        !senseIs(6, 0x28) || command(test, data) != 0) {
        std::puts("a disk put in an empty drive was not announced");
        return false;
    }
    card->disk(0).setWriteBackEnabled(true);
    const std::array<uint8_t, 6> illegal{0x02, 0, 0, 0, 0, 0}, ready{}, sense{3, 0, 0, 0, 18, 0};
    if (command(illegal, data) != 2 || command(sense, data) != 0 || data.size() != 18 ||
        data[2] != 5 || data[12] != 0x20) { std::puts("no sense after an illegal opcode"); return false; }
    if (command(illegal, data) != 2 || command(ready, data) != 0 || command(sense, data) != 0 ||
        data.size() != 18 || data[2] != 0 || data[12] != 0) {
        std::puts("sense data outlived the next command");
        return false;
    }
    // A stopped disk is not ready, through a record too, until it is started.
    const std::array<uint8_t, 6> stop{0x1b, 0, 0, 0, 0, 0}, spinUp{0x1b, 0, 0, 0, 1, 0},
        block2{0x08, 0, 0, 2, 0, 0};
    record.clear();
    if (command(stop, data) != 0) return false;
    card->appendSnapshotState(record);
    if (record[0] < 5 || !card->restoreRuntime(record.data(), record.size()) ||
        command(ready, data) != 2 || !senseIs(2, 4) || command(block2, data) != 2 || !data.empty() ||
        command(spinUp, data) != 0 || command(ready, data) != 0) {
        std::puts("a stopped disk stayed ready");
        return false;
    }
    auto forged = record;
    forged[0] = uint8_t(forged[0] - 4);
    if (accepts(forged)) { std::puts("a stopped record of the wrong length was accepted"); return false; }
    // The commands the ROM's SmartPort Control calls send.
    if (command({0x16, 0, 0, 0, 1, 0}, data) != 0 || command({0x17, 0, 0, 0, 0x1c, 0}, data) != 0 ||
        command({0x16, 1, 0, 0, 1, 0}, data) != 2 || command({0x1d, 4, 0, 0, 0, 0}, data) != 0) {
        std::puts("RESERVE, RELEASE or SEND DIAGNOSTIC was refused");
        return false;
    }
    data.clear();
    write(3, 0); write(0, 0x80 | (1 << 6)); write(1, 5); write(1, 0); write(3, 2);
    for (const uint8_t b : {0x37, 0, 0x1d, 0, 0, 0, 0, 0, 0xfc, 0}) send(uint8_t(b));
    write(1, 0);
    while ((read(4) & 0x3c) == 0x24 && data.size() < 64) {
        data.push_back(read(0)); write(1, 0x10); write(1, 0);
    }
    const int defects = (read(4) & 0x3c) == 0x2c ? read(0) : -1;
    write(1, 0x10); write(1, 0); write(1, 0x10); write(1, 0);
    if (defects != 0 || data != std::vector<uint8_t>{0, 0x1d, 0, 0}) {
        std::puts("READ DEFECT DATA gave no empty list");
        return false;
    }
    return true;
}

// Messages, logical units, FORMAT UNIT, MODE SELECT and VERIFY, through the
// registers alone: Apple's ROM never raises ATN and speaks to LUN 0 only.
// [B] X3.131-1986 (S1) and X3.131-1994 (S2); the pages are at each case.
static bool messagesAndUnits()
{
    using pom2::scsi::AppleScsiCard;
    using Bytes = std::vector<uint8_t>;
    const auto path = pom2test::tempPath("pom2-scsi-messages.hdv");
    { std::ofstream f(path, std::ios::binary); const std::string fill(64 * 512, '\x33'); f.write(fill.data(), std::streamsize(fill.size())); }
    struct Remove { const std::string& p; ~Remove() { std::error_code e; std::filesystem::remove(p, e); } } remove{path};
    const auto card = std::make_unique<AppleScsiCard>(std::array<uint8_t, 16384>{});
    if (!card->disk(0).loadImage(path)) return false;
    card->disk(0).setWriteBackEnabled(true);
    auto write = [&](int reg, int value) { card->deviceSelectWrite(uint8_t(reg), uint8_t(value)); };
    auto read = [&](int reg) { return int(card->deviceSelectRead(uint8_t(reg))); };

    // REQ, MSG, C/D and I/O as register 4 shows them; 0 = the bus is free.
    enum { kDataOut = 0x20, kDataIn = 0x24, kCommand = 0x28, kStatus = 0x2c, kMessageOut = 0x38, kMessageIn = 0x3c };
    auto phase = [&] { return (read(4) & 0x40) ? read(4) & 0x3c : 0; };
    auto put = [&](uint8_t byte, bool atn = false) {
        const int icr = atn ? 3 : 1;
        write(3, (read(4) >> 2) & 7); write(0, byte); write(1, icr); write(1, icr | 0x10); write(1, icr);
    };
    auto take = [&](bool atn = false) {
        const int icr = atn ? 2 : 0;
        const uint8_t byte = uint8_t(read(0));
        write(1, icr | 0x10); write(1, icr);
        return byte;
    };
    auto select = [&](bool atn) {
        const int icr = atn ? 2 : 0;
        write(1, 0); write(3, 0); write(0, 0x80 | (1 << 6)); write(1, 5 | icr); write(1, icr);
        return phase() == (atn ? kMessageOut : kCommand);
    };
    // From the COMMAND phase to BUS FREE. Returns the status, -1 = no such end.
    Bytes in;
    auto finish = [&](const Bytes& cdb, const Bytes& out = {}) {
        in.clear();
        for (const uint8_t b : cdb) { if (phase() != kCommand) return -1; put(b); }
        for (const uint8_t b : out) if (phase() == kDataOut) put(b);
        write(1, 0);
        while (phase() == kDataIn && in.size() < 1024) in.push_back(take());
        if (phase() != kStatus) return -1;
        const int status = take();
        if (phase() != kMessageIn || take() != 0 || phase() != 0) return -1;
        return status;
    };
    auto command = [&](const Bytes& cdb, const Bytes& out = {}) { return select(false) ? finish(cdb, out) : -1; };
    auto identified = [&](uint8_t identify, const Bytes& cdb) {
        if (!select(true)) return -1;
        put(identify);
        return finish(cdb);
    };
    const Bytes inquiry{0x12, 0, 0, 0, 36, 0}, test(6, 0), ask{3, 0, 0, 0, 18, 0};
    auto senseIs = [&](uint8_t key, uint8_t code) {
        return command(ask) == 0 && in.size() == 18 && in[2] == key && in[12] == code;
    };
    #define EXPECT(what, cond) do { if (!(cond)) { std::printf("%s (line %d)\n", what, __LINE__); return false; } } while (0)

    // An absent unit, named by the CDB: byte 0 of INQUIRY is $7F (S1 p. 70),
    // REQUEST SENSE is GOOD with key 5, ASC $25, the rest is refused (S2 p. 75).
    // Unit 0 still owes its UNIT ATTENTION afterwards: nothing here is its own.
    EXPECT("INQUIRY of LUN 1", command({0x12, 0x20, 0, 0, 36, 0}) == 0 && in.size() == 36 && in[0] == 0x7f);
    EXPECT("TEST UNIT READY of LUN 1", command({0, 0x20, 0, 0, 0, 0}) == 2);
    EXPECT("REQUEST SENSE of LUN 1", command({3, 0x20, 0, 0, 18, 0}) == 0 && in.size() == 18 && in[2] == 5 && in[12] == 0x25);
    EXPECT("READ(10) of LUN 7", command({0x28, 0xe0, 0, 0, 0, 3, 0, 0, 1, 0}) == 2 && in.empty());
    EXPECT("LUN 0 lost its UNIT ATTENTION", command(test) == 2 && senseIs(6, 0x29) && command(test) == 0);
    // IDENTIFY names it instead, and the CDB's number is then ignored (S1 p. 56).
    EXPECT("IDENTIFY of LUN 2", identified(0x82, inquiry) == 0 && in.size() == 36 && in[0] == 0x7f);
    EXPECT("IDENTIFY of LUN 0 against the CDB", identified(0xc0, {0x12, 0x60, 0, 0, 36, 0}) == 0 && in.size() == 36 && in[0] == 0);
    EXPECT("an IDENTIFY outlived its selection", command(inquiry) == 0 && in.size() == 36 && in[0] == 0);

    // ABORT (S1 pp. 45-46): BUS FREE, no status. After IDENTIFY, then in the
    // middle of a WRITE, whose block keeps what it held, then of a READ.
    EXPECT("selection", select(true));
    put(0x80, true);
    EXPECT("a second message", phase() == kMessageOut);
    put(0x06);
    EXPECT("ABORT after IDENTIFY", phase() == 0);
    const uint64_t epoch = pom2::mediaWriteEpoch().load();
    uint8_t block[512];
    EXPECT("selection", select(false));
    for (const uint8_t b : {0x0a, 0, 0, 3, 1, 0}) put(b);
    for (int i = 0; i < 100; ++i) { EXPECT("DATA OUT", phase() == kDataOut); put(0x77, i == 99); }
    EXPECT("ATN in DATA OUT was not answered", phase() == kMessageOut);
    put(0x06);
    EXPECT("ABORT in DATA OUT", phase() == 0 && card->disk(0).readBlock(3, block) &&
           block[0] == 0x33 && block[511] == 0x33 && pom2::mediaWriteEpoch().load() == epoch);
    EXPECT("the command after an ABORT", command(test) == 0 && senseIs(0, 0));
    EXPECT("selection", select(false));
    for (const uint8_t b : {8, 0, 0, 3, 1, 0}) put(b);
    write(1, 0);
    (void)take(true);
    EXPECT("ATN in DATA IN was not answered", phase() == kMessageOut);
    put(0x06);
    EXPECT("ABORT in DATA IN", phase() == 0);
    // ABORT ends the sense data of an earlier refusal too (S2 § 7.6, p. 78).
    EXPECT("illegal opcode", command({2, 0, 0, 0, 0, 0}) == 2 && select(true));
    put(0x80, true); put(0x06);
    EXPECT("sense data outlived an ABORT", senseIs(0, 0));
    // BUS DEVICE RESET (S1 p. 46): BUS FREE, then a UNIT ATTENTION (S1 p. 52).
    EXPECT("selection", select(true));
    put(0x0c);
    EXPECT("BUS DEVICE RESET", phase() == 0 && command(test) == 2 && senseIs(6, 0x29) && command(test) == 0);

    // MESSAGE REJECT (S1 p. 46). A whole extended message, then the command;
    // a reserved code with ATN held, then another message (S2 p. 59).
    EXPECT("selection", select(true));
    for (const uint8_t b : {0x80, 1, 3, 1, 50}) { put(b, true); EXPECT("MESSAGE OUT cut short", phase() == kMessageOut); }
    put(0);
    write(1, 0);
    EXPECT("an extended message was not rejected", phase() == kMessageIn && take() == 7 && phase() == kCommand && finish(test) == 0);
    EXPECT("selection", select(true));
    put(0x20, true);
    write(1, 2);
    EXPECT("a reserved message was not rejected", phase() == kMessageIn && take(true) == 7 && phase() == kMessageOut);
    put(0x81);
    EXPECT("IDENTIFY after a MESSAGE REJECT", finish(inquiry) == 0 && in[0] == 0x7f);
    // A second IDENTIFY for another unit frees the bus (S2 p. 57).
    EXPECT("selection", select(true));
    put(0x80, true); put(0x81);
    EXPECT("two units in one selection", phase() == 0);

    // A NO OPERATION in the middle of DATA IN: the transfer goes on where it
    // was, through a record taken inside the message too.
    EXPECT("whole INQUIRY", command(inquiry) == 0 && in.size() == 36);
    const Bytes whole = in;
    EXPECT("selection", select(true));
    put(0x80);
    for (const uint8_t b : inquiry) put(b);
    write(1, 0);
    Bytes parts;
    for (int i = 0; i < 10; ++i) parts.push_back(take(i == 9));
    EXPECT("ATN in DATA IN", phase() == kMessageOut);
    put(1, true); put(2, true);                       // an extended message, half sent
    Bytes record, again;
    card->appendSnapshotState(record);
    auto accepts = [&](const Bytes& r) {
        AppleScsiCard other(std::array<uint8_t, 16384>{});
        return other.restoreRuntime(r.data(), r.size());
    };
    card->onPowerCycle();
    EXPECT("the record of a message", card->restoreRuntime(record.data(), record.size()));
    card->appendSnapshotState(again);
    EXPECT("the record of a message does not round-trip", record == again);
    // Its tail: the unit, the phase to go back to, the message's length and
    // bytes, then the two UNIT ATTENTIONs (ID 5 still owes its own).
    const size_t tail = record.size() - 2 - (1 + 1 + 4 + 2);
    EXPECT("the record's version", record[0] == 4 && record[tail] == 0x80);
    for (const auto& [at, value] : {std::pair<size_t, uint8_t>{0, 5}, {tail, 0x08}, {tail + 1, uint8_t(pom2::scsi::ScsiPhase::BusFree)},
                                    {tail + 1, uint8_t(pom2::scsi::ScsiPhase::Command)}, {tail + 2, 3}}) {
        auto forged = record;
        forged[at] = value;
        EXPECT("a forged message record was accepted", !accepts(forged));
    }
    put(3, true); put(0, true);                       // its two bytes
    write(1, 2);
    EXPECT("MESSAGE REJECT in DATA IN", phase() == kMessageIn && take(true) == 7 && phase() == kMessageOut);
    put(8);
    write(1, 0);
    while (phase() == kDataIn) parts.push_back(take());
    EXPECT("DATA IN did not go on where it was", parts == whole && phase() == kStatus && take() == 0 && take() == 0 && phase() == 0);

    // VERIFY(10) (S1 p. 121): a medium check, then a comparison; key $E, ASC
    // $1D on a difference (S2 p. 122). No write: a protected disk allows it.
    Bytes same(1024, 0x33), other = same;
    other[700] ^= 1;
    card->disk(0).setHostWriteProtected(true);
    EXPECT("VERIFY", command({0x2f, 0, 0, 0, 0, 0, 0, 0, 64, 0}) == 0);
    EXPECT("VERIFY of no block", command({0x2f, 0, 0, 0, 0, 3, 0, 0, 0, 0}) == 0);
    EXPECT("VERIFY past the end", command({0x2f, 0, 0, 0, 0, 63, 0, 0, 2, 0}) == 2 && senseIs(5, 0x21));
    EXPECT("VERIFY, equal bytes", command({0x2f, 2, 0, 0, 0, 3, 0, 0, 2, 0}, same) == 0);
    EXPECT("VERIFY, another byte", command({0x2f, 2, 0, 0, 0, 3, 0, 0, 2, 0}, other) == 2 && senseIs(0x0e, 0x1d));

    // [B] NCR SP-1051 p. 14 (page image): DMA MODE cannot be set without BSY.
    write(1, 0); write(2, 2);
    EXPECT("DMA MODE set on a free bus", phase() == 0 && !(read(2) & 2));
    // [B] NCR SP-1051 pp. 13 and 16 (page images): with MONITOR BUSY set, losing
    // BSY latches the error and IRQ, clears ICR bits 0-5 and DMA MODE.
    for (const bool monitor : {true, false}) {
        EXPECT("a selection to lose", select(false));
        for (const uint8_t b : test) put(b);
        EXPECT("the status and the message", take() == 0 && phase() == kMessageIn);
        (void)read(7); write(2, monitor ? 6 : 2);
        EXPECT("DMA MODE under BSY", read(2) == (monitor ? 6 : 2) && !(read(5) & 0x04));
        write(1, 0x13); write(1, 3);                    // the last ACK: the target lets go
        EXPECT("ICR after the loss of BSY", read(1) == (monitor ? 0 : 3));
        EXPECT("DMA MODE after the loss of BSY", read(2) == (monitor ? 4 : 2));
        EXPECT("BUSY ERROR, IRQ and ATN", (read(5) & 0x16) == (monitor ? 0x14 : 0x02));
        write(2, 0); write(1, 0); (void)read(7);
        EXPECT("the error outlived its reset", !(read(5) & 0x14) && phase() == 0);
    }

    // [B] X3.131-1986 § 5.1.3.3, p. 33: more than two ID bits select nobody.
    for (const int ids : {0x40, 0xc0, 0xe0, 0xff}) {
        write(3, 0); write(0, ids); write(1, 5);
        EXPECT("a selection by its number of IDs", bool(read(4) & 0x40) == (ids < 0xe0));
        write(1, 0x80); write(1, 0); (void)read(7);     // bus reset
    }
    EXPECT("UNIT ATTENTION", command({0, 0, 0, 0, 0, 0}) == 2);
    // [B] The card's schematics (AppleScsiCard.cpp): D0-D6 of $C0nE are pulled
    // up, and the decoder of $C0nA and $C0nB does not look at R/W.
    EXPECT("$C0nE with no request", read(14) == 0x7f);
    write(10, 0x10); card->expansionRomWrite(0, 0x5a); write(10, 0x70); card->expansionRomWrite(0, 0xa5); write(10, 0x10);
    EXPECT("RAM bank 1", card->expansionRomRead(0) == 0x5a);
    EXPECT("a read of $C0nA clocks the latch", read(10) == 0xff && card->expansionRomRead(0) == 0xa5);
    write(10, 0); write(3, 5);
    EXPECT("a read of $C0nB resets the 5380", read(3) == 5 && read(11) == 0xff && read(3) == 0);

    // [B] NCR SP-1051 § 10.5.2 p. 25 and § 11.4 p. 28 (page images): in an
    // initiator send ACK stays asserted, and DRQ up, after the last byte until
    // DACK cycles again or DMA MODE is reset; the phase cannot change before.
    for (const bool byDack : {true, false}) {
        EXPECT("a send's selection", select(false));
        for (const uint8_t b : {0x2f, 2, 0, 0, 0, 3, 0, 0, 2, 0}) put(b);
        write(3, 0); write(1, 1); (void)read(7); write(2, 2); write(5, 0);
        for (const uint8_t b : same) { EXPECT("DRQ in a send", read(14) == 0xff); write(8, b); }
        EXPECT("ACK and DRQ held after the last byte", (read(5) & 0x59) == 0x49);
        EXPECT("the phase changed under ACK", !(read(4) & 0x2c) && (read(4) & 0x40));
        std::vector<uint8_t> held;                      // a record keeps the held ACK
        card->appendSnapshotState(held);
        EXPECT("a record with ACK held", card->restoreRuntime(held.data(), held.size()) && (read(5) & 0x59) == 0x49);
        if (byDack) write(8, 0xee); else write(2, 0);
        EXPECT("STATUS once ACK is let go", phase() == kStatus && !(read(5) & 0x41));
        EXPECT("the mismatch interrupt wants DMA MODE", bool(read(5) & 0x10) == byDack);
        write(2, 0); write(1, 0); (void)read(7);
        EXPECT("the extra DACK reached the disk", take() == 0 && take() == 0 && phase() == 0);
    }

    // [B] NCR SP-1051 § 11.6 p. 30 (page image), T7-T9: in an initiator receive
    // ACK answers REQ before DACK, so the byte DRQ announces is already taken.
    EXPECT("a receive's selection", select(false));
    for (const uint8_t b : inquiry) put(b);
    write(3, 1); write(1, 0); (void)read(7); write(2, 2);
    EXPECT("ACK before the start register", (read(5) & 0x41) == 0 && phase() == kDataIn);
    write(7, 0);
    EXPECT("DRQ, ACK and the byte, REQ down", (read(5) & 0x59) == 0x49 && !(read(4) & 0x20) && read(6) == whole[0]);
    for (int i = 0; i < 3; ++i) EXPECT("a received byte", (read(14) & 0x80) && read(8) == whole[i]);
    std::vector<uint8_t> taken;                         // a record keeps this ACK too
    card->appendSnapshotState(taken);
    EXPECT("a record in a receive", card->restoreRuntime(taken.data(), taken.size()) && (read(5) & 0x59) == 0x49);
    EXPECT("the byte after it", read(8) == whole[3]);
    write(2, 0);                                        // stopped: whole[4] is spent
    EXPECT("the byte a stopped receive has taken", read(6) == whole[4] && !(read(5) & 0x41) && phase() == kDataIn);
    for (size_t i = 5; i < whole.size(); ++i) EXPECT("the bytes after a stopped receive", take() == whole[i]);
    EXPECT("the end of the receive", take() == 0 && take() == 0 && phase() == 0);

    // [B] NCR SP-1051 p. 14: ASSERT DATA BUS "must be true (1) for all DMA send
    // operations". Without it the target reads an undriven bus: zeros.
    EXPECT("a send's selection", select(false));
    for (const uint8_t b : {0x2f, 2, 0, 0, 0, 3, 0, 0, 2, 0}) put(b);
    write(3, 0); write(1, 0); (void)read(7); write(2, 2); write(5, 0);
    for (const uint8_t b : same) write(8, b);
    write(2, 0);
    EXPECT("a send without ASSERT DATA", take() == 2 && take() == 0 && phase() == 0 && senseIs(0x0e, 0x1d));

    // NCR SP-1051 § 8.5, p. 22: with DMA MODE set, a REQ that rises in another
    // phase than the TCR's interrupts, started transfer or not; one already
    // up when the bit is set does not.
    write(3, 0); write(0, 0x80 | (1 << 6)); write(1, 5); write(1, 0);
    (void)read(7);
    write(2, 2);
    EXPECT("an IRQ with no edge of REQ", !(read(5) & 0x10));
    write(0, 0); write(1, 0x11); write(1, 1);          // a CDB byte: REQ again
    EXPECT("no phase-mismatch IRQ in DMA MODE", read(5) & 0x10);
    (void)read(7);
    write(3, 2);                                        // the phase now matches
    write(1, 0x11); write(1, 1);
    EXPECT("an IRQ in the right phase", !(read(5) & 0x10));
    write(2, 0); write(1, 0x80); write(1, 0); (void)read(7);   // bus reset
    EXPECT("UNIT ATTENTION", command({0, 0, 0, 0, 0, 0}) == 2);

    // MODE SELECT(6) (S1 pp. 98-101, S2 p. 105): what MODE SENSE says is
    // accepted, another value is refused.
    EXPECT("MODE SELECT, no list", command({0x15, 0, 0, 0, 0, 0}) == 0);
    EXPECT("MODE SELECT, header", command({0x15, 0, 0, 0, 4, 0}, {0, 0, 0x80, 0}) == 0);
    EXPECT("MODE SELECT, 512-byte blocks", command({0x15, 0, 0, 0, 12, 0}, {0, 0, 0, 8, 0, 0, 0, 0, 0, 0, 2, 0}) == 0);
    EXPECT("MODE SELECT, 1024-byte blocks", command({0x15, 0, 0, 0, 12, 0}, {0, 0, 0, 8, 0, 0, 0, 0, 0, 0, 4, 0}) == 2 && senseIs(5, 0x26));
    EXPECT("MODE SELECT, a page", command({0x15, 0x10, 0, 0, 6, 0}, {0, 0, 0, 0, 3, 0}) == 2 && senseIs(5, 0x26));
    EXPECT("MODE SELECT, cut list", command({0x15, 0, 0, 0, 8, 0}, {0, 0, 0, 8, 0, 0, 0, 0}) == 2 && senseIs(5, 0x1a));
    EXPECT("MODE SELECT, saved pages", command({0x15, 1, 0, 0, 0, 0}) == 2 && senseIs(5, 0x24));

    // FORMAT UNIT (S1 p. 88, S2 pp. 158-161): refused on a protected disk;
    // elsewhere GOOD, and the blocks and the rewind epoch stay as they were.
    EXPECT("FORMAT UNIT of a protected disk", command({4, 0, 0, 0, 0, 0}) == 2 && senseIs(7, 0x27));
    card->disk(0).setHostWriteProtected(false);
    EXPECT("FORMAT UNIT", command({4, 0, 0, 0, 1, 0}) == 0);
    EXPECT("FORMAT UNIT, empty defect list", command({4, 0x18, 0, 0, 0, 0}, {0, 0, 0, 0}) == 0);
    EXPECT("FORMAT UNIT, a defect", command({4, 0x10, 0, 0, 0, 0}, {0, 0, 0, 4}) == 2 && senseIs(5, 0x26));
    for (unsigned i = 0; i < 64; ++i)
        EXPECT("FORMAT UNIT changed a block", card->disk(0).readBlock(i, block) &&
               std::all_of(block, block + 512, [](uint8_t b) { return b == 0x33; }));
    EXPECT("a command that writes nothing moved the epoch", pom2::mediaWriteEpoch().load() == epoch);
    #undef EXPECT
    return true;
}

int main()
{
    if (!busAndRecords()) return 1;
    if (!messagesAndUnits()) return 1;
    // The production EPROM duplicates the slot page. Distinct test banks reveal A13.
    std::array<uint8_t, 16384> marked{};
    for (unsigned bank = 0; bank < 16; ++bank)
        std::fill_n(marked.begin() + bank * 1024, 1024, uint8_t(bank));
    pom2::scsi::AppleScsiCard decoder(marked);
    for (unsigned bank = 0; bank < 256; ++bank) {
        decoder.deviceSelectWrite(10, uint8_t(bank));
        uint8_t inspected = 0xff;
        if (!decoder.peekSlotRom(0xff, inspected) || inspected != (bank & 8) ||
            decoder.slotRomRead(0xff) != inspected || decoder.expansionRomRead(0x4ff) != (bank & 15))
            return 1;
    }
    {
        // The debugger's view of the $C800 window (Memory::peekCpuView): the
        // card's ROM and RAM, peeked. Without a peek it read the empty flat
        // mirror, $00, so the listing showed BRKs and Break on BRK stopped on
        // every instruction the card's firmware ran there (bug hunt
        // 2026-12-16).
        Memory mem;
        mem.setIIEMode(true);
        auto card = std::make_unique<pom2::scsi::AppleScsiCard>(marked);
        card->deviceSelectWrite(10, 0x25);                // RAM bank 2, ROM bank 5
        card->expansionRomWrite(0x010, 0x4C);
        mem.slotBus().plug(7, std::move(card));
        (void)mem.memRead(0xC700);                        // the card takes $C800
        if (mem.peekCpuView(0xCC00) != 5 || mem.peekCpuView(0xC810) != 0x4C ||
            mem.peekCpuView(0xCC00) != mem.memRead(0xCC00)) {
            std::fprintf(stderr, "SCSI $C800 window peeked as $%02X/$%02X\n",
                         mem.peekCpuView(0xCC00), mem.peekCpuView(0xC810));
            return 1;
        }
    }
    const char* path = std::getenv("POM2_SCSI_ROM");
    const auto host = pom2::findResource("roms/apple2e.rom");
    const auto localRom = pom2::findResource("roms/341-0437-a.bin");
    if (!path) path = localRom.c_str();
    if (!*path || host.empty()) return 77;
    std::array<uint8_t, 16384> rom{};
    std::ifstream file(path, std::ios::binary);
    if (!file.read(reinterpret_cast<char*>(rom.data()), rom.size()) ||
        file.peek() != EOF || pom2::sha256Hex(rom.data(),rom.size()) !=
        "5e1efe51b2c8be901ab4283c671bd84364a574845b7269f92bdddc4dae9ae5d5") return 1;

    const std::array<std::string, 2> paths{
        pom2test::tempPath("pom2-scsi-id6.hdv"), pom2test::tempPath("pom2-scsi-id5.hdv")
    };
    struct TempFiles {
        const std::array<std::string, 2>& paths;
        ~TempFiles() {
            std::error_code error;
            for (const auto& path : paths) std::filesystem::remove(path, error);
        }
    } cleanup{paths};

    pom2::SlotCardFactory factory([&](std::string_view key) {
        return key == pom2::scsi::AppleScsiCard::kRomPath ? std::string(path) :
               pom2::findResource(std::string(key));
    });
    auto card = factory.create({"scsi-revc", 7}).card;
    auto* scsi = dynamic_cast<pom2::scsi::AppleScsiCard*>(card.get());
    if (!scsi || scsi->bayCount() != 2) return 1;
    EmulationController machine(AudioDevice::OutputMode::Offline);
    auto& mem = machine.memory();
    auto& cpu = machine.cpu();
    pom2::StorageCoordinator storage;
    pom2::Settings settings;
    settings.setReadOnly(true);
    mem.setIIEMode(true);
    mem.clearRam();
    mem.resetSoftSwitches();
    if (!mem.loadAppleIIRom(host.c_str())) return 1;
    mem.slotBus().plug(7, std::move(card));
    // Two different block patterns make a swapped SCSI ID visible.
    for (unsigned i = 0; i < 2; ++i) {
        std::vector<uint8_t> disk(5 * 1024 * 1024, uint8_t(0x71 + i));
        scsi->disk(i).setWriteBackEnabled(true); // Private temporary file.
        disk[0] = 1;
        disk[1] = 0x4c; disk[2] = 1; disk[3] = 8; // JMP $0801 after boot.
        std::ofstream out(paths[i], std::ios::binary);
        out.write(reinterpret_cast<const char*>(disk.data()), disk.size());
        out.close();
        if (!out || !storage.mountMediaBay(machine, settings, 7, i, paths[i]).ok) return 1;
        if (settings.getString("media_slot7_bay" + std::to_string(i) + "_path", "") != paths[i])
            return 1;
        const auto bay = scsi->bayInfo(i);
        if (!bay.loaded || bay.path != paths[i] ||
            bay.kindLabel != "SCSI ID " + std::to_string(6 - i)) return 1;
    }
    cpu.setCpuMode(M6502::CpuMode::CMOS);
    cpu.hardReset();
    // Enter the card through its real boot page to let it enumerate targets.
    cpu.setProgramCounter(0xc700);
    cpu.run(10'000'000);
    if (cpu.getProgramCounter() != 0x0801) return 1;
    if (!senseIsolation(mem, *scsi)) { std::fprintf(stderr,"SCSI sense isolation failed\n"); return 1; }
    // A second card really takes the window. Select the Rev C again and
    // verify its banked RAM was not written while the other card owned it.
    class OtherRom final : public SlotPeripheral {
        std::string_view name() const override { return "other expansion ROM"; }
        bool takesC800() const override { return true; }
        uint8_t expansionRomRead(uint16_t) override { return 0x5c; }
    };
    mem.slotBus().plug(4,std::make_unique<OtherRom>());
    (void)mem.memRead(0xc700);
    const auto savedByte = mem.memRead(0xc800);
    mem.memWrite(0xc800,0xa3);
    (void)mem.memRead(0xc400);
    if (mem.memRead(0xc800)!=0xa3) return 1; // owner retained until CFFF
    (void)mem.memRead(0xcfff);
    (void)mem.memRead(0xc400);
    if (mem.memRead(0xc800)!=0x5c) return 1;
    mem.memWrite(0xc800,0xbb);
    (void)mem.memRead(0xcfff);
    (void)mem.memRead(0xc700);
    if (mem.memRead(0xc800)!=0xa3) return 1;
    mem.memWrite(0xc800,savedByte);
    // The identical 6502 binary can be called from the Apple monitor at $6000.
    if (pom2::findResource("roms/ssc_341-0065-a.bin").empty()) return 77;
    auto serial = factory.create({"ssc", 2});
    if (!serial) return 1;
    mem.slotBus().plug(2, std::move(serial.card));
    std::ifstream probe(SCSI_WINDOW_BINARY, std::ios::binary);
    const std::vector<uint8_t> code{std::istreambuf_iterator<char>(probe), {}};
    if (code.empty() || code.size() > 256) return 1;
    for (size_t i = 0; i < code.size(); ++i) mem.memWrite(0x6000 + i, code[i]);
    const uint8_t callProbe[] = {0x20,0,0x60,0x4c,3,3};
    for (unsigned i = 0; i < sizeof(callProbe); ++i) mem.memWrite(0x300+i, callProbe[i]);
    cpu.setProgramCounter(0x300);
    cpu.run(10000);
    if (cpu.getProgramCounter() != 0x303) return 1;
    // $CC00 maps to bank 0 offset 0 on Rev C and EPROM offset $400 on SSC.
    constexpr std::array<uint8_t, 16> sscSignature{
        0x08,0x40,0x20,0xf5,0xca,0xd0,0xfb,0x98,0x09,0x89,0xa8,0xa5,0x27,0x99,0xff,0xbf
    };
    for (unsigned i = 0; i < 16; ++i) {
        const auto a = mem.memRead(0x6100+i), b = mem.memRead(0x6110+i);
        if (a != rom[i] || b != sscSignature[i]) {
            std::fprintf(stderr, "window $%04X: Rev C %02X expected %02X, SSC %02X expected %02X\n",
                         0xcc00+i, a, rom[i], b, sscSignature[i]);
            return 1;
        }
        // Apple II Miscellaneous TN #3 prescribes releasing before the next select.
        if (mem.memRead(0x6140+i) != b || mem.memRead(0x6150+i) != a) return 1;
        // These omitted-release trials pin POM2's deterministic conflict policy.
        if (mem.memRead(0x6120+i) != a || mem.memRead(0x6130+i) != b) return 1;
    }
    const uint8_t driver = mem.memRead(0xc7ff);
    const uint8_t call[] = {0x20, driver, 0xc7, 0x4c, 3, 3};
    for (unsigned i = 0; i < sizeof(call); ++i) mem.memWrite(0x300+i, call[i]);
    auto invoke = [&](uint8_t cmd, unsigned drive, uint16_t block) {
        const uint8_t unit = uint8_t(0x70 | (drive << 7));
        const uint8_t params[] = {cmd, unit, 0, 0x20, uint8_t(block), uint8_t(block >> 8)};
        for (unsigned i = 0; i < sizeof(params); ++i) mem.memWrite(0x42+i, params[i]);
        cpu.setProgramCounter(0x300);
        cpu.run(2'000'000);
        if (cpu.getProgramCounter() != 0x303) return -1;
        return (cpu.getStatusRegister() & 1) ? int(cpu.getAccumulator()) : 0;
    };
    // SmartPort CONTROL $13, Set Block Size: [C] 341-0437-A bank 10 takes the
    // size from the list pointer, high byte first, and sends the target's own
    // MODE SENSE data back with it: 512 is what the disk has, 1024 is refused.
    for (const auto& [high, expected] : {std::pair<uint8_t, int>{2, 0}, {4, 0x27}}) {
        const uint8_t sp[] = {0x20, uint8_t(driver + 3), 0xc7, 4, 0x20, 3, 0x4c, 6, 3};
        const uint8_t list[] = {3, 1, high, 0, 0x13};
        for (unsigned i = 0; i < sizeof(sp); ++i) mem.memWrite(0x300+i, sp[i]);
        for (unsigned i = 0; i < sizeof(list); ++i) mem.memWrite(0x320+i, list[i]);
        cpu.setProgramCounter(0x300);
        cpu.run(6'000'000);
        const int got = cpu.getProgramCounter() != 0x306 ? -1 :
                        (cpu.getStatusRegister() & 1) ? int(cpu.getAccumulator()) : 0;
        if (got != expected) { std::fprintf(stderr, "Set Block Size $%02X00: $%02x\n", high, unsigned(got)); return 1; }
    }
    for (unsigned i = 0; i < sizeof(call); ++i) mem.memWrite(0x300+i, call[i]);
    for (uint8_t cmd : {1, 2, 1}) for (unsigned drive = 0; drive < 2; ++drive) {
        for (unsigned i=0;i<512;++i) mem.memWrite(0x2000+i, cmd==2 ? uint8_t(i+drive) : 0);
        if (invoke(cmd, drive, 42) != 0) return 1;
        std::array<uint8_t,512> expected{};
        if (!scsi->disk(drive).readBlock(42, expected.data())) return 1;
        for (unsigned i=0;i<512;++i) {
            if (expected[i] != mem.memRead(0x2000+i)) return 1;
            if (cmd==2 && expected[i]!=uint8_t(i+drive)) return 1;
        }
    }
    // RESET while the driver streams a block: the slot's RESET reaches the
    // 5380 alone, the target keeps BSY in DATA OUT, and the driver's next call
    // clocks the bus free ([C] 341-0437-A $CCC7-$CCDA) — the block completed
    // with filler. A power cycle resets the bus instead: the block is kept.
    for (const bool power : {false, true}) {
        std::array<uint8_t, 512> old{};
        if (!scsi->disk(0).readBlock(43, old.data())) return 1;
        for (unsigned i = 0; i < 512; ++i) mem.memWrite(0x2000+i, 0x5a);
        const uint8_t params[] = {2, 0x70, 0, 0x20, 43, 0};
        for (unsigned i = 0; i < sizeof(params); ++i) mem.memWrite(0x42+i, params[i]);
        cpu.setProgramCounter(0x300);
        int steps = 0;
        while (steps < 2'000'000 && (scsi->deviceSelectRead(4) & 0x7e) != 0x60) { cpu.step(); ++steps; }
        for (int i = 0; i < 300; ++i) cpu.step();                   // some bytes into DATA OUT
        if ((scsi->deviceSelectRead(4) & 0x5c) != 0x40) {
            std::fprintf(stderr, "the guest write never reached DATA OUT\n");
            return 1;
        }
        if (power) scsi->onPowerCycle(); else scsi->onReset();
        const bool busy = scsi->deviceSelectRead(4) & 0x40;
        // The driver's next call. After a power cycle the card's RAM is blank,
        // so the firmware scans the chain again and takes the UNIT ATTENTION.
        const int next = invoke(1, 1, 42);
        std::array<uint8_t, 512> now{};
        if (!scsi->disk(0).readBlock(43, now.data())) return 1;
        const auto sent = std::find_if(now.begin(), now.end(), [](uint8_t b) { return b != 0x5a; }) - now.begin();
        std::printf("RESET%s in mid-write: bus %s, next call $%02x, block 43: %d bytes sent, then $%02X\n",
                    power ? " (power)" : "", busy ? "busy" : "free", next & 0xff, int(sent),
                    sent < 512 ? now[size_t(sent)] : 0);
        if (power ? (busy || now != old) : (!busy || now == old || now[0] != 0x5a)) return 1;
        if (next != 0 || (scsi->deviceSelectRead(4) & 0x40)) return 1;
        for (unsigned i = 0; i < 512; ++i)
            if (mem.memRead(0x2000+i) != uint8_t(i+1)) return 1;    // drive 1's block 42
    }
    // The machine switched off and on: the boot page finds both drives and
    // starts the disk, and no call after that sees the UNIT ATTENTION.
    {
        scsi->onPowerCycle();
        mem.clearRam();
        mem.resetSoftSwitches();
        cpu.hardReset();
        cpu.setProgramCounter(0xc700);
        cpu.run(10'000'000);
        if (cpu.getProgramCounter() != 0x0801) {
            std::fprintf(stderr, "no boot after a power cycle (PC=$%04X)\n", cpu.getProgramCounter());
            return 1;
        }
        for (unsigned i = 0; i < sizeof(call); ++i) mem.memWrite(0x300+i, call[i]);
        for (unsigned drive = 0; drive < 2; ++drive) {
            const int first = invoke(1, drive, 42);
            if (first != 0) {
                std::fprintf(stderr, "first call on drive %u after a power cycle: $%02x\n", drive + 1, unsigned(first));
                return 1;
            }
        }
    }
    // Another disk put in ID 5 under the running system: the firmware says so
    // once, $27 to a ProDOS call ([C] bank 6 FN_66), then reads the new disk.
    if (!scsi->disk(1).saveDirty() || !scsi->disk(1).loadImage(paths[1])) return 1;
    scsi->disk(1).setWriteBackEnabled(true);
    const int changed = invoke(1, 1, 42), after = invoke(1, 1, 42);
    if (changed != 0x27 || after != 0 || invoke(1, 0, 42) != 0) {
        std::fprintf(stderr, "medium change: $%02x then $%02x\n", unsigned(changed), unsigned(after));
        return 1;
    }
    // Distinct from a host-side permission check: the real Apple driver
    // must return an error to its caller and release the bus for the other ID.
    scsi->disk(0).setHostWriteProtected(true);
    for (unsigned i = 0; i < 512; ++i) mem.memWrite(0x2000+i, 0xea);
    const int protectedWrite = invoke(2, 0, 42);
    // A ProDOS FORMAT call. [C] 341-0437-A sends FORMAT UNIT, READ CAPACITY,
    // then writes a partition map: "ER" in block 0, "PM" in 1 and 2, and a
    // volume that starts at block $40. FORMAT UNIT itself keeps every other
    // block. Before 2026-12-24 the target refused it and the call gave $27.
    if (invoke(3, 0, 0) != 0x27) { std::fprintf(stderr, "FORMAT of a protected disk\n"); return 1; }
    {
        auto contents = [&] {
            std::vector<uint8_t> all(scsi->disk(1).blockCount() * 512);
            for (unsigned i = 0; i < all.size() / 512; ++i) (void)scsi->disk(1).readBlock(i, all.data() + i * 512);
            return all;
        };
        const auto before = contents();
        const int formatted = invoke(3, 1, 0);
        const auto now = contents();
        if (formatted != 0 || now[0] != 'E' || now[1] != 'R' || now[512] != 'P' || now[1024] != 'P' ||
            !std::equal(now.begin() + 3 * 512, now.end(), before.begin() + 3 * 512)) {
            std::fprintf(stderr, "FORMAT call: $%02x, block 0 $%02X $%02X\n", unsigned(formatted), now[0], now[1]);
            return 1;
        }
        // The flat disk back, and a new scan of the chain.
        for (unsigned i = 0; i < 3; ++i) if (!scsi->disk(1).writeBlock(i, before.data() + i * 512)) return 1;
        scsi->onPowerCycle();
    }
    // Leave the notch set through removal. Earlier accepted writes are owed.
    const int pastEnd = invoke(1, 1, 10240);
    std::printf("Guest error codes: protected write=$%02x past end=$%02x\n",
                protectedWrite, pastEnd);
    if (protectedWrite <= 0 || pastEnd <= 0 || invoke(1, 1, 42) != 0) return 1;
    for (unsigned i = 0; i < 512; ++i)
        if (mem.memRead(0x2000+i) != uint8_t(i+1)) return 1;
    if (!storage.ejectMediaBay(machine, settings, 7, 1).ok || scsi->bayInfo(1).loaded ||
        !settings.getString("media_slot7_bay1_path", "").empty() || !scsi->bayInfo(0).loaded) return 1;
    mem.slotBus().unplug(7).reset();
    for (unsigned drive = 0; drive < paths.size(); ++drive) {
        std::array<uint8_t, 512> bytes{};
        std::ifstream in(paths[drive], std::ios::binary);
        in.seekg(42 * 512);
        if (!in.read(reinterpret_cast<char*>(bytes.data()), bytes.size())) return 1;
        for (size_t i = 0; i < bytes.size(); ++i)
            if (bytes[i] != uint8_t(i + drive)) return 1;
    }
    const auto floppy = pom2::findResource("disks_5.4/dsk/dos33_master.dsk");
    if (floppy.empty()) return 77;
    // Block zero with no boot signature, on a responding target.
    std::fstream invalid(paths[0], std::ios::in | std::ios::out | std::ios::binary);
    std::array<char, 512> zeros{};
    invalid.write(zeros.data(), zeros.size());
    invalid.close();
    if (!invalid || !fallback(rom, host, floppy, {}) ||
        !fallback(rom, host, floppy, paths[0])) return 1;
    std::puts("SCSI Rev C: the guest driver read, wrote and reread both targets");
}
