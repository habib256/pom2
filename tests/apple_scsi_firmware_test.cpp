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
    const auto card = std::make_unique<AppleScsiCard>(std::array<uint8_t, 16384>{});
    auto write = [&](int reg, int value) { card->deviceSelectWrite(uint8_t(reg), uint8_t(value)); };
    auto read = [&](int reg) { return card->deviceSelectRead(uint8_t(reg)); };
    const auto path = pom2test::tempPath("pom2-scsi-bus.hdv");
    { std::ofstream f(path, std::ios::binary); const std::string zero(64 * 512, '\0'); f.write(zero.data(), std::streamsize(zero.size())); }
    struct Remove { const std::string& p; ~Remove() { std::error_code e; std::filesystem::remove(p, e); } } remove{path};
    if (!card->disk(0).loadImage(path)) return false;
    card->disk(0).setWriteBackEnabled(true);
    auto send = [&](uint8_t byte) { write(0, byte); write(1, 0x11); write(1, 1); };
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

    // RESET in the middle of the next WRITE to that block: the bus is free,
    // and a driver clocking ACK until it is has nothing left to complete.
    card->onReset();
    for (const int stop : {1, 4, 6, 100}) {            // in the CDB, then in the data
        write(3, 0); write(0, 0x80 | (1 << 6)); write(1, 5); write(1, 0); write(3, 2);
        for (int i = 0; i < std::min(stop, 6); ++i) send(cdb[i]);
        write(3, 0);
        for (int i = 6; i < stop; ++i) send(0x77);
        if (!(read(4) & 0x40)) { std::puts("the write did not start"); return false; }
        card->onReset();
        if (read(4) & 0x40) { std::puts("RESET left the bus busy"); return false; }
        for (int i = 0; i < 1024; ++i) send(0);
        if (!card->disk(0).readBlock(3, block) || block[0] != 0x11 || block[511] != 0xee) {
            std::puts("a RESET in mid-write damaged the block");
            return false;
        }
        card->onReset();
    }
    return true;
}

int main()
{
    if (!busAndRecords()) return 1;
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
    // Distinct from a host-side permission check: the real Apple driver
    // must return an error to its caller and release the bus for the other ID.
    scsi->disk(0).setHostWriteProtected(true);
    for (unsigned i = 0; i < 512; ++i) mem.memWrite(0x2000+i, 0xea);
    const int protectedWrite = invoke(2, 0, 42);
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
