// POM2 — GPL-3.0-or-later
//
// SessionCatalogSupport — a machine built the way the application builds it,
// shared by the catalog-wide walks: `session_catalog` (save, load, compare)
// and `pacing_invisible` (the same program at every host pacing). Moved out
// of session_catalog_test.cpp unchanged (2026-11-30), so both walks drive
// one builder, one set of stimuli and one way of engaging the accelerators:
// a card the catalog gains tomorrow is walked by both with no edit.
//
// What lives here: the ROM workspace (real dump or deterministic pattern),
// the machine options, the stimulus program (`stimulus`, `installProgram`),
// the builder (`build`), the frame runner, the session capture and the
// record differ, and the accelerator switch (`setAccelerated`).

#pragma once

#include "TestTempPath.h"
#include "Ay3_8910.h"
#include "ClockCard.h"
#include "EmulationController.h"
#include "InputEvent.h"
#include "LeChatMauveCard.h"
#include "MediaWritePolicy.h"
#include "Memory.h"
#include "Mea8000.h"
#include "PorteParoleCard.h"
#include "Mockingboard.h"
#include "MountableMediaCard.h"
#include "MouseCardAppleWin.h"
#include "PassportMidiCard.h"
#include "ResourcePaths.h"
#include "SessionArchive.h"
#include "SessionMachine.h"
#include "SessionSnapshot.h"
#include "Settings.h"
#include "SlotBus.h"
#include "SlotCardCatalog.h"
#include "SlotCardFactory.h"
#include "SlowMotion.h"
#include "SlotConfigurationCoordinator.h"
#include "StorageCoordinator.h"
#include "SystemProfile.h"
#include "DiskIICard.h"
#include "AppleParallelCard.h"
#include "ApplicardCard.h"
#include "CffaCard.h"
#include "GrapplerCard.h"
#include "GrapplerClassicCard.h"
#include "SlinkyCard.h"
#include "SuperSerialCard.h"
#include "TranswarpCard.h"
#include "VidexUltratermCard.h"
#include "VidexVideotermCard.h"
#include "WorkstationCard.h"
#include "Disk35Image.h"
#include "Sony35Drive.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifdef _WIN32
#  include <process.h>
#  define POM2_CATALOG_GETPID _getpid
#else
#  include <unistd.h>
#  define POM2_CATALOG_GETPID getpid
#endif

namespace pom2test::catalog {

using namespace pom2;
namespace fs = std::filesystem;

using Blob = std::vector<uint8_t>;

// ── ROMs: the real dump when roms/ has it, else a pattern ────────────────
// Sizes from the cards' own constants where they publish one. A resource
// the factory asks for that is not here gets nothing — fine for an optional
// dump; a gated card then refuses, and the walk fails naming the warning
// (which names the file): add it here.
struct RomSpec { const char* resource; std::size_t size; };
const RomSpec kRoms[] = {
    { "roms/disk2.rom", 256 },          { "roms/diskii_p6.rom", 256 },
    { "roms/disk2_13.rom", 256 },       { "roms/diskii_p6_13.rom", 256 },
    { "roms/cffa20ee02.bin", CffaCard::kRomBytes },
    { "roms/cffa20eec02.bin", CffaCard::kRomBytes },
    { "roms/grappler_plus.bin", GrapplerCard::kRomBytes },
    { "roms/341-0057.bin", AppleParallelCard::kPromBytes },
    { "roms/grappler_eps-1.bin", GrapplerClassicCard::kRomBytes },
    { "roms/videx_videoterm_v24_60hz.bin", VidexVideotermCard::kRomBytes },
    { "roms/videx_videoterm_char_normal.bin", VidexVideotermCard::kCharSetBytes },
    { "roms/videx_videoterm_char_inverse.bin", VidexVideotermCard::kCharSetBytes },
    { "roms/ccs7710_03h.u5", 256 },     { "roms/ccs7710_03l.u6", 256 },
    { "roms/341-0437-a.bin", 16384 },
    { "roms/dan2_eprom.bin", 512 },
    { ApplicardCard::kRomPath, ApplicardCard::kRomBytes },
    { VidexUltratermCard::kRomPath, VidexUltratermCard::kRomBytes },
    { VidexUltratermCard::kCharPath, VidexUltratermCard::kCharBytes },
    { VidexUltratermCard::kRomPathEnh, VidexUltratermCard::kRomBytes },
    { VidexUltratermCard::kCharPathEnh, VidexUltratermCard::kCharBytes },
    { SlinkyCard::kRomPath, SlinkyCard::kRomBytes },
    { "roms/341-0358-A.bin", WorkstationCard::kRomBytes },
    { "roms/liron.rom", 4096 },
    { "roms/mouse_341-0270-c.bin", 0x800 }, { "roms/mouse_341-0269.bin", 0x800 },
    { "roms/ssc_341-0065-a.bin", SuperSerialCard::kFirmwareBytes },
    { TranswarpCard::kRomPath, TranswarpCard::kRomSize },
};

struct Workspace {
    fs::path dir;
    std::string floppy, unidisk, hard, internal;
    std::map<std::string, std::string> patterns;   // resource → its pattern file
    std::set<std::string> real, unknown;

    Workspace()
    {
        std::error_code ec;
        dir = pom2test::tempDir() /
              ("pom2-session-catalog-" + std::to_string(static_cast<long>(POM2_CATALOG_GETPID())));
        fs::remove_all(dir, ec);
        fs::create_directories(dir / "roms", ec);
        floppy  = write("floppy.dsk", 143360, 0x41, 143360);
        unidisk = write("unidisk.po", 819200, 0x57, 819200);
        // A hard disk mostly zero: a block record keeps only what is not.
        hard    = write("hard.hdv", 1u << 20, 0x6B, 8 * 512);
        // The //c Plus's internal drive: a file of its own (one file, one bay).
        internal = write("internal.po", 819200, 0x33, 819200);
    }
    ~Workspace() { std::error_code ec; fs::remove_all(dir, ec); }

    std::string write(const std::string& leaf, std::size_t size, uint8_t seed, std::size_t dense)
    {
        Blob bytes(size, 0);
        for (std::size_t i = 0; i < dense && i < size; ++i)
            bytes[i] = static_cast<uint8_t>(seed + i * 13 + (i >> 8));
        const fs::path p = dir / leaf;
        std::ofstream f(p, std::ios::binary | std::ios::trunc);
        f.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        return p.string();
    }

    std::string locate(std::string_view resource)
    {
        const std::string res(resource);
        if (const std::string found = findResource(res); !found.empty()) {
            real.insert(res);
            return found;
        }
        if (auto it = patterns.find(res); it != patterns.end()) return it->second;
        for (const auto& spec : kRoms) {
            if (res != spec.resource) continue;
            const std::string leaf = "roms/" + fs::path(res).filename().string();
            uint8_t seed = 0;
            for (char ch : res) seed = static_cast<uint8_t>(seed * 31 + static_cast<uint8_t>(ch));
            return patterns[res] = write(leaf, spec.size, seed, spec.size);
        }
        unknown.insert(res);
        return {};
    }
};

// ── Machines ────────────────────────────────────────────────────────────
struct Options {
    bool roms = true;            // the factory gets dumps (real or pattern)
    bool flipOptIn = false;      // every bay's write-back opt-in != the default
    int  ramWorks = 1;
    int  zip = 0;                // 0 none, 1 Zip (boot fast), 2 Zip (boot slow)
    int  fastSpeed = -1;         // FASTChip power-on speed, -1 = none
    bool nsc = true;             // the app's default: on, under slot 1
    int  nscSlot = 1;
    // The guest's own accelerator set-up, first thing in its program: the
    // Zip Chip unlocked with no slot or speaker slow-downs, the FASTChip //e
    // with every slot fast, the TransWarp's ROM overlay dropped ($C072) and
    // its slot switches closed —
    // what the accelerators' own utilities do. The walk's loop reads slot
    // I/O without end; left at their defaults the Zip and the FASTChip would
    // spend the whole run in a 52 ms slow window.
    enum class Accel : uint8_t { None, Zip, Fast, TransWarp } accel = Accel::None;
    int  spacing = 0;            // NOPs after each stimulus write (a fast CPU)
    bool mustAccelerate = false; // the capture must find the machine fast
};

inline std::unique_ptr<EmulationController> bareMachine(SystemProfile profile)
{
    auto c = std::make_unique<EmulationController>(AudioDevice::OutputMode::Offline);
    const auto& cfg = profileConfig(profile);
    c->setMachineId(snapshotMachineId(profile));
    c->setVideoStandard(cfg.videoStandard);
    c->setCyclesPerFrame(cfg.defaultCyclesPerFrame);
    auto st = c->lockState();
    st.cpu().setCpuMode(cfg.defaultCpu);
    st.memory().setIIEMode(cfg.iieMode);
    return c;
}

// What the guest does to a card before the loop, so that its engine is NOT
// idle at the capture: a tone and running timers on every Mockingboard-class
// card, an utterance on every speech chip (the Porte Parole on CONTINUOUS, so
// it is still mid-word four frames later), a byte shifting out of every ACIA,
// the clock's periodic interrupt, the E-Z Color's frame interrupt. A clock,
// a period or a cycle stamp a card keeps only while it works is then in the
// record — an idle card could hide a clock bug, as the Porte Parole's
// remainder did on PAL. Keyed by the catalog key the live bus reads back; a
// key with nothing here gets the loop alone (input-only and storage cards).
struct Poke {
    enum Where : uint8_t { Rom, Dev, Pad } where;   // $CnXX, $C0nX, or 6 cycles
    uint8_t low = 0, value = 0;
};
inline std::vector<Poke> stimulus(const std::string& key)
{
    std::vector<Poke> p;
    auto rom = [&](uint8_t low, uint8_t v) { p.push_back({Poke::Rom, low, v}); };
    auto dev = [&](uint8_t low, uint8_t v) { p.push_back({Poke::Dev, low, v}); };
    auto pad = [&] { p.push_back({Poke::Pad, 0, 0}); };
    // An AY behind a 6522 (BC1/BDIR/RESET on PB0-2): latch, then write.
    auto ay = [&](uint8_t base, uint8_t reg, uint8_t v) {
        rom(uint8_t(base + 1), reg); rom(base, 0x07); rom(base, 0x04);
        rom(uint8_t(base + 1), v);   rom(base, 0x06); rom(base, 0x04);
    };
    if (key == "mockingboard" || key == "mockingboard_i" || key == "mockingboard_c" || key == "megaaudio" || key == "phasor") {
        rom(0x03, 0xFF); rom(0x02, 0x07); rom(0x00, 0x04);
        ay(0x00, 0, 0x50); ay(0x00, 7, 0x3E); ay(0x00, 8, 0x0F);
        rom(0x0B, 0x40); rom(0x04, 0xFF); rom(0x05, 0x3F); rom(0x0E, 0xC0);   // T1 free-running, IRQ on
        rom(0x08, 0x00); rom(0x09, 0x20);                                     // T2 one-shot
        rom(0x8B, 0x40); rom(0x84, 0x34); rom(0x85, 0x12);                    // the second 6522's T1
        if (key == "mockingboard_i") { rom(2, 0xFF); rom(12, 0xB0); rom(0, 0x10); }
        if (key == "mockingboard_c") { rom(0x43, 0x0F); rom(0x42, 0xF0); rom(0x40, 0xC1); }   // SSI263
    } else if (key == "echoplus") {
        rom(0x03, 0x0F); rom(0x02, 0xF0); rom(0x00, 0xC1);                    // SSI263: a phoneme
    } else if (key == "echoplus_tms") {
        // Its 6522 drives two AYs, told apart by ORB bit 3 / bit 4
        // (echoplus_tms5220_test's writeAy): AY 0, tone A.
        rom(0x03, 0xFF); rom(0x02, 0xFF);
        for (const auto& [reg, v] : {std::pair<uint8_t, uint8_t>{0, 0x40}, {7, 0x3E}, {8, 0x0F}}) {
            rom(0x00, 0x08 | 4); rom(0x01, reg); rom(0x00, 0x08 | 7); rom(0x00, 0x08 | 4);
            rom(0x01, v); rom(0x00, 0x08 | 6); rom(0x00, 0x08 | 4);
        }
        for (uint8_t low : {uint8_t(4), uint8_t(8)}) { rom(low, 0xFF); rom(uint8_t(low + 1), 0xFF); }
        dev(0, 0x60);                                                         // TMS5220: SPEAK EXTERNAL
        for (uint8_t b : {69, 9, 33, 34, 34, 146, 84, 165, 42, 85, 169, 74, 85, 170, 82, 149}) dev(0, b);
    } else if (key == "sam") {
        dev(0, 0x80); dev(0, 0x20); dev(0, 0xE0);
    } else if (key == "megaaudio_sam") {
        dev(0, 0x80); dev(1, 0x40); dev(2, 0xC0); dev(3, 0x10);
    } else if (key == "mcms1") {
        rom(0, 0xC0);                                                         // overall volume; alone, card 1 only
    } else if (key == "alf") {
        dev(0, 0x8E); dev(0, 0x0F); dev(0, 0x90); dev(1, 0x85); dev(1, 0x0A); dev(1, 0x91);
    } else if (key == "porteparole") {
        // CONT on, then the starting pitch and one 64 ms frame (FD = 3),
        // repeated until told otherwise: the MEA8000 is mid-utterance at the
        // capture. Each write lands 6+ cycles after the last: REQ is back
        // after 12 quartz clocks (3 us).
        dev(1, 0x0C); pad(); dev(0, 50);
        for (uint8_t b : {0xAA, 0xB1, 0xCF, 0xE0}) dev(0, b);
    } else if (key == "passportmidi") {
        dev(8, 0x03); dev(8, 0x15); dev(9, 0x90);                             // ACIA: a byte on the wire
        dev(1, 0x01); dev(2, 0x00); dev(3, 0x03); dev(0, 0x42);               // PTM timer 1, IRQ on
    } else if (key == "clock") {
        dev(0, 0x20); dev(0, 0x24); dev(0, 0x40);                             // TP 64 Hz, latched, IRQ on
    } else if (key == "ezcolor") {
        dev(0, 0xE0); pad(); dev(1, 0x81);                                    // VDP R1: display, frame IRQ
    } else if (key == "ssc") {
        dev(0xB, 0x1E); dev(0xA, 0x0B); dev(0x8, 0x41);                       // 9600 baud, DTR, send 'A'
    }
    return p;
}

// The CPU's work: one store to each $Cn00 first (it grants a SoftCard its
// bus), each card's stimulus above, then every populated slot's sixteen
// device-select switches read (the Disk II's Q7H first and Q7L right after
// it, so no write mode ever meets a spinning motor), its $Cn00 page and
// $CFFF, forever. Interrupts are masked; an NMI returns at once. Nothing
// here strobes a printer into holding a byte or dirties a disk, which would
// be a transient refusal.
constexpr uint16_t kRti = 0x1FF0;
inline void installProgram(EmulationController& c, bool iicClass, const Options& opt)
{
    auto st = c.lockState();
    Memory& m = st.memory();
    const auto live = SlotConfigurationCoordinator{}.captureLive(m.slotBus());
    Blob code{ 0x78, 0xD8 };                                   // SEI CLD
    auto abs = [&](uint8_t op, uint16_t a) {
        code.push_back(op); code.push_back(uint8_t(a)); code.push_back(uint8_t(a >> 8));
    };
    auto store = [&](uint8_t v, uint16_t a) { code.push_back(0xA9); code.push_back(v); abs(0x8D, a); };
    switch (opt.accel) {
    case Options::Accel::Zip:          // ZipChip.h: unlock, mask $C05C = 0, lock
        for (int i = 0; i < 4; ++i) store(0x5A, 0xC05A);
        store(0x00, 0xC05C); store(0xA5, 0xC05A);
        break;
    case Options::Accel::Fast:         // FastChip.h: unlock, enable, every slot fast, lock
        for (int i = 0; i < 4; ++i) store(0x6A, 0xC06A);
        store(0x00, 0xC06B); store(0xFF, 0xC06C); store(0xA6, 0xC06A);
        break;
    case Options::Accel::TransWarp:    // TranswarpCard.h: $C072 drops the overlay
        // Every block 2 slot switch closed: a slot access left at stock speed
        // slows the board for half a second, and the SoftCard's Z80, running
        // what the RAM holds, makes them without end.
        for (int s = 1; s <= 7; ++s)
            if (auto* tw = dynamic_cast<TranswarpCard*>(m.slotBus().peripheral(s)))
                for (int slot = 1; slot <= 7; ++slot) tw->setSlotAccelerated(slot, true);
        store(0x00, 0xC072);
        break;
    case Options::Accel::None: break;
    }
    for (int s = 1; s <= 7; ++s)
        if (m.slotBus().peripheral(s)) abs(0x8D, uint16_t(0xC000 + s * 0x100));   // STA $Cn00
    for (int s = 1; s <= 7; ++s) {
        auto* card = m.slotBus().peripheral(s);
        if (!card) continue;
        // A //c's internal connector answers in another page (the 4c: $C400).
        const int page = iicClass && card->iicRomWindowPage() > 0 ? card->iicRomWindowPage() : s;
        for (const Poke& poke : stimulus(live.keys[static_cast<std::size_t>(s)])) {
            if (poke.where == Poke::Pad) { code.insert(code.end(), {0xEA, 0xEA, 0xEA}); continue; }
            code.push_back(0xA9); code.push_back(poke.value);                    // LDA #v
            abs(0x8D, poke.where == Poke::Rom ? uint16_t(0xC000 + page * 0x100 + poke.low)
                                              : uint16_t(0xC080 + s * 0x10 + poke.low));
            code.insert(code.end(), static_cast<std::size_t>(opt.spacing), 0xEA);  // NOP
        }
    }
    const uint16_t loop = uint16_t(0x0800 + code.size());
    static const uint8_t kOrder[16] = { 0xF, 0xE, 0xD, 0xC, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 0xA, 0xB };
    for (int s = 1; s <= 7; ++s) {
        if (!m.slotBus().peripheral(s)) continue;
        for (uint8_t lo : kOrder) abs(0xAD, uint16_t(0xC080 + s * 0x10 + lo));    // LDA $C0nX
        abs(0xAD, uint16_t(0xC000 + s * 0x100));                                // LDA $Cn00
        abs(0xAD, 0xCFFF);
        // The Passport's 6850 kept busy: a MIDI clock byte into the TDR every
        // pass, so a character is always leaving the shift register — the
        // capture lands mid-character, the state its record must restore to
        // the cycle (walk() asserts it).
        if (live.keys[static_cast<std::size_t>(s)] == "passportmidi")
            store(0xF8, uint16_t(0xC080 + s * 0x10 + 9));
    }
    abs(0x4C, loop);                                                            // JMP loop
    assert(0x0800 + code.size() < kRti);
    for (std::size_t i = 0; i < code.size(); ++i) m.writeRamUnchecked(uint16_t(0x0800 + i), code[i]);
    m.writeRamUnchecked(kRti, 0x40);                                            // RTI
    st.cpu().setProgramCounter(0x0800);
}

inline void loadFirmware(EmulationController& c, SystemProfile profile)
{
    const auto& cfg = profileConfig(profile);
    Memory::AppleIIRomImage rom;
    rom.path = "session_catalog synthetic firmware";
    rom.bytes.assign(cfg.noPhysicalSlots ? 0x8000 : 0x4000, 0xEA);
    if (cfg.noPhysicalSlots) {
        rom.bytes[0x3BC0] = 0;
        rom.bytes[0x3BBF] = profile == SystemProfile::AppleIIcPlus ? 5 : 3;
    }
    // NMI and IRQ → the RTI at kRti, RESET → $0800, in every 16 KB bank.
    for (std::size_t bank = 0; bank < rom.bytes.size(); bank += 0x4000) {
        const std::size_t v = bank + 0x3FFA;
        rom.bytes[v + 0] = uint8_t(kRti); rom.bytes[v + 1] = uint8_t(kRti >> 8);
        rom.bytes[v + 2] = 0x00; rom.bytes[v + 3] = 0x08;
        rom.bytes[v + 4] = uint8_t(kRti); rom.bytes[v + 5] = uint8_t(kRti >> 8);
    }
    auto st = c.lockState();
    (void)st.memory().loadAppleIIRom(rom, cfg.noPhysicalSlots);
    // As the profile switch does: a //c Plus seats its accelerator.
    c.installSocketAccelerator();
}

inline bool takesMedia(const std::string& key)
{
    return key == "diskii" || key == "hdv" || key == "cffa" || key == "cffa3" ||
           key == "smartport35" || key == "superdrive" || key == "liron" || key == "dan2" || key == "scsi-revc";
}

// The settings keys StorageCoordinator::restoreMediaFromSettings reads, for
// the card the plan puts in `slot`: one bay with a disk, one bay empty (and a
// SmartPort hard disk).
inline void mediaSettings(Settings& settings, const Workspace& ws, const std::string& key, int slot)
{
    const std::string s = std::to_string(slot);
    if (key == "diskii") {
        settings.setString(diskIIPathSettingKey(slot, 0), ws.floppy);
        settings.setString(diskIIPathSettingKey(slot, 1), "");
    } else if (key == "hdv") {
        settings.setString("hdv_path", ws.unidisk);
    } else if (key == "cffa") {
        settings.setString("cffa_slot" + s + "_path", ws.hard);
    } else if (key == "smartport35" || key == "superdrive" || key == "cffa3") {
        const std::string base = "smartport_slot" + s + "_unit";
        settings.setString(base + "0_type", "35");
        settings.setString(base + "0_path", ws.unidisk);
        settings.setString(base + "1_type", "35");
        settings.setString(base + "2_type", "hdv");
        settings.setString(base + "2_path", ws.hard);
    } else if (key == "liron" || key == "dan2" || key == "scsi-revc") {
        settings.setString("media_slot" + s + "_bay0_path", key == "liron" ? ws.unidisk : ws.hard);
    }
}

struct Built {
    std::unique_ptr<EmulationController> machine;
    bool exists = true;           // false: the catalog says not on this profile
    std::string refusal;          // non-empty: the factory refused a planned card
};

// Builds `profile` with `settings`' slot plan exactly as Slot Config does,
// plus `opt`'s machine options.
inline Built build(SystemProfile profile, Settings settings, Workspace& ws, const Options& opt,
            const std::string& wantKey, int wantSlot)
{
    Built out;
    const auto& cfg = profileConfig(profile);
    SlotConfigurationCoordinator plan;
    const auto& cards = plan.resolve(settings, profile);
    if (!wantKey.empty() && (wantSlot < 1 || cards[static_cast<std::size_t>(wantSlot)] != wantKey)) {
        out.exists = false;
        return out;
    }
    for (int s = 1; s <= 7; ++s) mediaSettings(settings, ws, cards[static_cast<std::size_t>(s)], s);

    out.machine = bareMachine(profile);
    auto& c = *out.machine;
    {
        auto st = c.lockState();
        if (opt.ramWorks > 1) st.memory().setRamWorksBanks(static_cast<uint32_t>(opt.ramWorks));
    }
    loadFirmware(c, profile);
    c.noSlotClock().setEnabled(opt.nsc);
    c.noSlotClock().setSlot(opt.nscSlot);
    {
        auto st = c.lockState();
        if (opt.zip) {
            c.zipChip().setBootFast(opt.zip == 1);
            c.setZipChipInstalled(st, true);
        } else if (opt.fastSpeed >= 0) {
            c.fastChip().setPowerOnSpeed(static_cast<uint8_t>(opt.fastSpeed));
            c.setFastChipInstalled(st, true);
        }
    }

    SlotCardFactory factory([&ws, &opt](std::string_view r) {
        return opt.roms ? ws.locate(r) : std::string();
    });
    const bool cmos = cfg.defaultCpu == M6502::CpuMode::CMOS;
    {
        auto st = c.lockState();
        (void)plan.buildResolvedPlan(
            st, settings, profile,
            [&] { return SlotConfigurationCoordinator::BuildClocks{
                c.emulatedCpuClockHz(), c.machineCpuClockHz(),
                static_cast<double>(pom2VideoTiming(c.getVideoStandard()).cpuClockHz) }; },
            [&](int slot, const std::string& key) {
                auto made = factory.create({ key, slot, cmos, profile, &settings });
                if (!made) {
                    if (out.refusal.empty())
                        out.refusal = "the factory did not build '" + key + "' in slot " +
                                      std::to_string(slot) +
                                      (made.warning.empty() ? std::string(" (unknown key)")
                                                            : ": " + made.warning);
                    return;
                }
                wireSessionCard(c, made.card.get(), slot);
                st.memory().slotBus().plug(slot, std::move(made.card));
            });
        // The //c Plus's on-board 3.5-inch drive: a disk, as --35-disk1 puts it.
        if (st.memory().isIIcPlus()) {
            if (c.disk35(0).loadFile(ws.internal)) c.sony35(0).notifyMediaChange();
        }
        if (opt.flipOptIn) {
            // The user ticked every bay's write-back the other way.
            const bool flip = !mediaWritableByDefault();
            for (int s = 1; s <= 7; ++s) {
                auto* card = st.memory().slotBus().peripheral(s);
                if (auto* media = dynamic_cast<MountableMediaCard*>(card))
                    for (int b = 0; b < media->bayCount(); ++b) media->setBayWriteBack(b, flip);
                if (auto* disk = dynamic_cast<DiskIICard*>(card)) disk->setWriteBackEnabled(flip);
            }
        }
    }
    // As the profile switch does after plugging: every card takes the clock.
    c.setVideoStandard(cfg.videoStandard);
    installProgram(c, cfg.noPhysicalSlots, opt);
    return out;
}

inline void run(EmulationController& c, int frames)
{
    c.setMode(EmulationController::Mode::Running);
    for (int i = 0; i < frames; ++i) c.tickFrame();
    c.setMode(EmulationController::Mode::Stopped);
}

inline bool captureBytes(EmulationController& c, Blob& bytes, std::string& error)
{
    SessionArchive archive;
    {
        auto st = c.lockState();
        if (!captureSession(archive, st.cpu(), st.memory(), c.machineId(), error)) return false;
    }
    if (!encodeSessionArchive(archive, bytes, error)) return false;
    SessionArchive decoded;
    Blob again;
    if (!decodeSessionArchive(bytes, decoded, error) || !encodeSessionArchive(decoded, again, error)) return false;
    if (again != bytes) { error = "the file form does not decode to the same records"; return false; }
    return true;
}

// Which record of two session files differs: the file's own byte offset
// says nothing (its checksum comes first, the core is compressed).
inline std::string differingRecord(const Blob& a, const Blob& b)
{
    SessionArchive da, db;
    std::string error;
    if (!decodeSessionArchive(a, da, error) || !decodeSessionArchive(b, db, error)) return "undecodable";
    if (da.core != db.core) return "the core";
    for (int s = 0; s <= 7; ++s) {
        const Blob& x = da.slots[static_cast<std::size_t>(s)].state;
        const Blob& y = db.slots[static_cast<std::size_t>(s)].state;
        if (x == y) continue;
        std::size_t at = 0;
        while (at < x.size() && at < y.size() && x[at] == y[at]) ++at;
        return "slot " + std::to_string(s) + "'s record from byte " + std::to_string(at);
    }
    return da.cassette != db.cassette ? "the cassette" : "the configuration or identities";
}

inline Settings emptyPlan(SystemProfile profile)
{
    Settings s;
    const auto& cfg = profileConfig(profile);
    for (int slot = 1; slot <= 7; ++slot) s.setString(slotCardSettingKey(cfg, slot), "");
    return s;
}

inline int preferredSlot(const std::string& key)
{
    if (key == "videoterm") return 3;                 // its firmware hard-codes $C0B0
    if (key == "chatmauve") return 7;                 // the RVB Graph is slot-7 only
    if (key == "diskii") return 6;
    if (key == "smartport35" || key == "superdrive" || key == "cffa3" || key == "liron") return 5;
    if (key == "ssc") return 2;
    return 4;
}

inline bool isIIe(SystemProfile p)
{
    return p == SystemProfile::AppleIIe || p == SystemProfile::AppleIIeUnenhanced ||
           p == SystemProfile::AppleIIePAL || p == SystemProfile::AppleIIeUnenhancedPAL;
}

// The accelerator switched the way a guest switches it, through its own
// registers: the Zip Chip unlocked, enabled ($C05B) or disabled ($C05A), then
// locked; the TransWarp told full speed ($C074 = 0) or 1 MHz (1).
inline void setAccelerated(EmulationController& c, Options::Accel accel, bool fast)
{
    auto st = c.lockState();
    Memory& m = st.memory();
    if (accel == Options::Accel::Zip) {
        for (int i = 0; i < 4; ++i) m.memWrite(0xC05A, 0x5A);
        if (fast) m.memWrite(0xC05B, 0x00);
        else      m.memWrite(0xC05A, 0x00);
        m.memWrite(0xC05A, 0xA5);
    } else if (accel == Options::Accel::TransWarp) {
        m.memWrite(0xC074, fast ? 0x00 : 0x01);
    }
}

}  // namespace pom2test::catalog
