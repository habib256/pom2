// SPDX-License-Identifier: GPL-3.0-or-later
#include "DiskIICard.h"
#include "LironCard.h"
#include "ProDOSDiskFs.h"
#include "ResourcePaths.h"
#include "Sha256.h"
#include "SmartPortHub.h"
#include "SuperDriveGcrCard.h"
#include "TestTempPath.h"
#include <algorithm>
#include <array>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>

namespace {
using Bytes = std::vector<uint8_t>;
void require(bool ok, const std::string& message)
{
    if (!ok) throw std::runtime_error(message);
}

Bytes contents(const std::string& path)
{
    std::ifstream in(path, std::ios::binary);
    require(bool(in), path);
    return Bytes(std::istreambuf_iterator<char>(in), {});
}

struct Volume {
    std::string name, path;
    Bytes hello;
    Volume(std::string label, size_t size, int seed, const Bytes& master, const Bytes& kernel)
        : name(std::move(label)), path(pom2test::tempPath(name + ".po")), hello(size)
    {
        for (size_t i = 0; i < size; ++i) hello[i] = uint8_t(i * seed + (i >> 8) + seed);
        std::string error;
        using pom2::prodosfs::ProDOSDisk;
        auto raw = ProDOSDisk::format(1600, name, error);
        require(raw.size() == 819200 && master.size() >= 1024, "format");
        std::copy_n(master.begin(), 1024, raw.begin());
        ProDOSDisk disk;
        require(disk.open(std::move(raw), error), error);
        // FIRST boots its sole system program, which leaves a signature and parks.
        if (!kernel.empty()) {
            require(disk.writeFile("PRODOS", 0xff, 0, kernel, error), error);
            require(disk.writeFile("SWAP.SYSTEM", 0xff, 0x2000, {0xa9, 0x73, 0x8d, 0xff, 0x20, 0x4c, 5, 0x20}, error), error);
        }
        require(disk.writeFile("HELLO", 6, 0x5000, hello, error), error);
        std::ofstream out(path, std::ios::binary);
        out.write(reinterpret_cast<const char*>(disk.image().data()), disk.image().size());
        out.close();
        require(bool(out), path);
    }
    ~Volume() { std::error_code ignored; std::filesystem::remove(path, ignored); }
};

struct Machine {
    pom2::IWMDevice iwm;
    pom2::SmartPortHub hub;
    pom2::Disk35Image internal;
    pom2::Sony35Drive sony;
    Memory mem;
    M6502 cpu{&mem};

    void put(uint16_t address, const Bytes& bytes)
    {
        for (uint8_t b : bytes) mem.memWrite(address++, b);
    }
    void until(uint16_t pc, unsigned budget)
    {
        for (unsigned spent = 0; spent < budget; ) {
            spent += cpu.run(4096);
            iwm.tick(mem.getCycleCounter());
            if (cpu.getProgramCounter() == pc) return;
        }
        throw std::runtime_error("timeout, PC=" + std::to_string(cpu.getProgramCounter()));
    }
    void call(uint16_t entry, uint8_t command, const Bytes& parameters)
    {
        put(0x2200, parameters);
        put(0x2100, {0x20, uint8_t(entry), uint8_t(entry >> 8), command, 0, 0x22, 0x4c, 6, 0x21});
        cpu.setProgramCounter(0x2100);
        until(0x2106, 10000000);
        require(!(cpu.getStatusRegister() & 1), "command " + std::to_string(command) +
                " error " + std::to_string(cpu.getAccumulator()));
    }
    void readHello(const Volume& volume)
    {
        const std::string path = "/" + volume.name + "/HELLO";
        Bytes name{uint8_t(path.size())};
        name.insert(name.end(), path.begin(), path.end());
        put(0x2300, name);
        call(0xbf00, 0xc8, {3, 0, 0x23, 0, 0x40, 0}); // OPEN
        const auto ref = mem.memRead(0x2205);
        call(0xbf00, 0xd1, {2, ref, 0, 0, 0}); // GET_EOF
        const unsigned length = mem.memRead(0x2202) | (mem.memRead(0x2203) << 8) | (mem.memRead(0x2204) << 16);
        require(length == volume.hello.size(), path + " EOF");
        put(0x5000, Bytes(3000, 0xcc));
        call(0xbf00, 0xca, {4, ref, 0, 0x50, 0xb8, 0x0b, 0, 0}); // READ up to 3000
        require((mem.memRead(0x2206) | unsigned(mem.memRead(0x2207) << 8)) == length, path + " count");
        call(0xbf00, 0xcc, {1, ref}); // CLOSE
        require(std::equal(volume.hello.begin(), volume.hello.end(), mem.data() + 0x5000), path + " bytes");
        require(mem.memRead(0x5000 + length) == 0xcc, path + " wrote beyond EOF");
        std::printf("ProDOS read %s (%u bytes)\n", path.c_str(), length);
    }
};

int run(const std::string& model)
{
    const bool compact = model == "iicplus";
    const auto host = pom2::findResource(compact ? "roms/apple2cp.rom" : "roms/apple2e.rom");
    const auto source = pom2::findResource("disks_5.4/dsk/ProDOS_2_4_3.po");
    if (source.empty() || host.empty()) return 77;
    const auto master = contents(source);
    require(pom2::sha256Hex(master.data(), master.size()) ==
            "1856e66e42eb4575e069ff6e84b47bd2d6ddffcfb2c9c6324e7afbf471a627d0", source);
    pom2::prodosfs::ProDOSDisk disk;
    Bytes kernel;
    std::string error;
    require(disk.open(master, error) && disk.readFile("PRODOS", kernel, nullptr, error), error);
    Volume first("FIRST", 1500, 9, master, kernel), second("LATER", 2500, 37, master, {});
    Machine m;
    m.mem.setCpu(&m.cpu);
    m.mem.setIIEMode(true);
    m.mem.clearRam();
    m.mem.resetSoftSwitches();
    require(m.mem.loadAppleIIRom(host.c_str(), compact), host);
    pom2::SuperDriveGcrCard* super = nullptr;
    pom2::LironCard* liron = nullptr;
    if (compact) {
        m.sony.setImage(&m.internal);
        m.hub.attach(&m.iwm);
        m.hub.setSony35(&m.sony, nullptr);
        m.mem.setIWM(&m.iwm);
        m.mem.setSmartPortHub(&m.hub);
        auto shadow = std::make_unique<DiskIICard>(6);
        shadow->setIWM(&m.iwm);
        m.mem.slotBus().plug(6, std::move(shadow));
        require(m.internal.loadFile(first.path), first.path);
        m.sony.notifyMediaChange();
    } else if (model == "liron") {
        auto card = std::make_unique<pom2::LironCard>(5);
        liron = card.get();
        if (!card->romLoaded() || (!std::getenv("POM2_UNIDISK_ROM") &&
            pom2::findResource("roms/unidisk.bin").empty())) return 77;
        require(card->mountBay(0, first.path, error), error);
        m.mem.slotBus().plug(5, std::move(card));
    } else {
        require(model == "superdrive", "unknown machine");
        const auto firmware = pom2::findResource("roms/341-0438-a.bin");
        if (firmware.empty()) return 77;
        std::array<uint8_t, 32768> rom{};
        const auto data = contents(firmware);
        require(data.size() == rom.size(), firmware);
        std::copy(data.begin(), data.end(), rom.begin());
        auto card = std::make_unique<pom2::SuperDriveGcrCard>(rom);
        super = card.get();
        require(card->mount(0, first.path), first.path);
        m.mem.slotBus().plug(5, std::move(card));
    }
    m.cpu.setCpuMode(M6502::CpuMode::CMOS);
    m.cpu.hardReset();
    m.until(0x2005, 100000000);
    require(m.mem.memRead(0x20ff) == 0x73, "SWAP.SYSTEM did not start");
    m.readHello(first);
    const uint16_t smartPort = 0xc500 + m.mem.memRead(0xc5ff) + 3;
    if (liron) {
        // CONTROL SET_ADDRESS, DOWNLOAD and EXECUTE go through the drive ROM.
        // STATUS returns the accumulator of the 65C02 inside this UniDisk.
        auto control = [&](uint8_t code, const Bytes& payload) {
            m.put(0x2400, {uint8_t(payload.size()), 0});
            m.put(0x2402, payload);
            m.call(smartPort, 4, {3, 1, 0, 0x24, code});
        };
        control(6, {0, 3});
        control(7, {0xa9, 0x6d, 0x60}); // LDA #$6D / RTS
        control(5, {0, 0, 0, 0x20, 0, 3});
        m.call(smartPort, 0, {3, 1, 0, 0x24, 5});
        require(m.mem.memRead(0x2403) == 0x6d, "UniDisk drive CPU did not return its signature"); // A is byte 3 ([C] UniDiskProcessor::status)
    }
    m.put(0x2400, {0, 0});
    m.call(smartPort, 4, {3, 1, 0, 0x24, 4}); // CONTROL EJECT, unit 1
    if (compact) {
        require(!m.internal.isLoaded(), "internal eject");
        require(m.internal.loadFile(second.path), second.path);
        m.sony.notifyMediaChange();
    } else if (liron) {
        const auto events = liron->takeGuestEjectRequests();
        require(events.size() == 1 && events[0].bay == 0 && liron->ejectBay(0), "Liron eject");
        require(liron->mountBay(0, second.path, error), error);
    } else {
        require(!super->image(0).isLoaded(), "SuperDrive eject");
        require(super->mount(0, second.path), second.path);
    }
    m.readHello(second);
    // Compare the entire guest buffer to a separate host-side file extraction.
    pom2::prodosfs::ProDOSDisk mounted;
    Bytes extracted;
    require(mounted.open(contents(second.path), error) &&
            mounted.readFile("HELLO", extracted, nullptr, error), error);
    require(extracted == second.hello &&
            std::equal(extracted.begin(), extracted.end(), m.mem.data() + 0x5000),
            "host extraction differs from the guest read");
    return 0;
}
}
int main(int argc, char** argv)
{
    try { return argc == 2 ? run(argv[1]) : 1; }
    catch (const std::exception& e) { std::fprintf(stderr, "%s\n", e.what()); return 1; }
}
