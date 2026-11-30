// POM2 — GPL-3.0-or-later
//
// session_catalog — the ratchet behind the owner's ruling of 2026-11-29: a
// session can be saved with ANY card in the slots of a ][, a ][+ or a //e
// (and with whatever a //c holds), it rebuilds the right machine, and it
// keeps only what the cards need.
//
// The walk is DERIVED, not listed: every key of the slot catalog
// (`kCardTypes`, SlotCardCatalog.h) on every profile of `allProfiles()`.
// A card added to the catalog tomorrow is walked with no edit here. Each
// machine is built the way the application builds it — the profile's slot
// plan through `SlotConfigurationCoordinator::resolve` (the single-instance
// policy, the //c built-ins, the cards a profile drops), every card through
// `SlotCardFactory::create` with its configuration from the settings, the
// media restored by `StorageCoordinator::restoreMediaFromSettings` inside
// `buildResolvedPlan`, the clocks fanned out by the same call. Then: run a
// few frames, capture, encode, decode, rebuild into a FRESH machine of a
// different profile, recapture — byte-identical — and run the original and
// the restored machine side by side; they must stay byte-identical.
//
// The only tolerated outcome besides success: the catalog itself says the
// card cannot exist on that profile (resolve() drops it — the Videoterm on a
// //e, the VidHD off a //e, every slot card on a //c), or a ROM-gated card
// has no dump in the "no dumps" pass (the factory never plugs one). A
// capture or a load that refuses FAILS, naming the key and the refusal; so
// does a key the factory cannot build and a key never exercised anywhere.
//
// ROMs: a ResourceLocator hands the factory the real dump when roms/ has it
// and a deterministic pattern otherwise, so nothing is ever skipped; a
// second pass gives it nothing, which is how a user without the dumps
// builds the Disk II, the SmartPort card, the Grappler+, the SSC, the CCS
// 7710, the DAN ][ and the TransWarp.
//
// Media are synthetic, in a temporary folder; nothing tracked is opened.
// ctest runs it under the suite's protected media default, like every test.
// The media-carrying cards are then walked under BOTH policies in this one
// process — the product's writable default through the test seam
// `ScopedMediaWriteDefault` (MediaWritePolicy.h), safe because the only
// media mounted are the walk's own — each with every bay's write-back opt-in
// at that default and flipped away from it (the Liron bug of 2026-11-29 was
// exactly that difference).
//
// Accelerators (2026-11-30): the ThunderClock+ with its TP interrupt armed
// under each of them, and every media-less card once more on an accelerated
// //e (Zip Chip) and ][+ (TransWarp), the capture asserted to be taken fast.
// That pass found a session restored with its cards on the stock clock until
// the first chunk, and the slot-bus dividers' carries left out of the file.
// Each of those cards is then saved fast and loaded IN PLACE into the same
// machine running slow, and the other way round: the load put the cards on
// the running machine's clock until 2026-11-30 (inPlaceWalk); host pacing and
// a refused load's clock are checked by inPlacePacingAndRefusal.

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

using namespace pom2;
namespace fs = std::filesystem;

namespace {
using Blob = std::vector<uint8_t>;

constexpr int kFramesBefore = 4;   // the machine runs before the capture
constexpr int kFramesAfter  = 4;   // and both machines after the load

std::vector<std::string> g_failures;
int g_passed = 0, g_absent = 0;

void fail(const std::string& entry, const std::string& why)
{
    std::printf("  FAIL %s: %s\n", entry.c_str(), why.c_str());
    g_failures.push_back(entry + ": " + why);
}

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
        dir = fs::temp_directory_path(ec) /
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
    // with every slot fast, the TransWarp's ROM overlay dropped ($C072) —
    // what the accelerators' own utilities do. The walk's loop reads slot
    // I/O without end; left at their defaults the Zip and the FASTChip would
    // spend the whole run in a 52 ms slow window.
    enum class Accel : uint8_t { None, Zip, Fast, TransWarp } accel = Accel::None;
    int  spacing = 0;            // NOPs after each stimulus write (a fast CPU)
    bool mustAccelerate = false; // the capture must find the machine fast
};

std::unique_ptr<EmulationController> bareMachine(SystemProfile profile)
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
std::vector<Poke> stimulus(const std::string& key)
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
    if (key == "mockingboard" || key == "mockingboard_c" || key == "megaaudio" || key == "phasor") {
        rom(0x03, 0xFF); rom(0x02, 0x07); rom(0x00, 0x04);
        ay(0x00, 0, 0x50); ay(0x00, 7, 0x3E); ay(0x00, 8, 0x0F);
        rom(0x0B, 0x40); rom(0x04, 0xFF); rom(0x05, 0x3F); rom(0x0E, 0xC0);   // T1 free-running, IRQ on
        rom(0x08, 0x00); rom(0x09, 0x20);                                     // T2 one-shot
        rom(0x8B, 0x40); rom(0x84, 0x34); rom(0x85, 0x12);                    // the second 6522's T1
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
void installProgram(EmulationController& c, bool iicClass, const Options& opt)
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

void loadFirmware(EmulationController& c, SystemProfile profile)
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

bool takesMedia(const std::string& key)
{
    return key == "diskii" || key == "hdv" || key == "cffa" || key == "cffa3" ||
           key == "smartport35" || key == "superdrive" || key == "liron" || key == "dan2";
}

// The settings keys StorageCoordinator::restoreMediaFromSettings reads, for
// the card the plan puts in `slot`: one bay with a disk, one bay empty (and a
// SmartPort hard disk).
void mediaSettings(Settings& settings, const Workspace& ws, const std::string& key, int slot)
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
    } else if (key == "liron" || key == "dan2") {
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
Built build(SystemProfile profile, Settings settings, Workspace& ws, const Options& opt,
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

void run(EmulationController& c, int frames)
{
    c.setMode(EmulationController::Mode::Running);
    for (int i = 0; i < frames; ++i) c.tickFrame();
    c.setMode(EmulationController::Mode::Stopped);
}

bool captureBytes(EmulationController& c, Blob& bytes, std::string& error)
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
std::string differingRecord(const Blob& a, const Blob& b)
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

// What a card is configured as, beyond its bytes: the catalog key the live
// bus reads back, and the configuration a session does not otherwise show.
std::string topology(EmulationController& c)
{
    auto st = c.lockState();
    auto& bus = st.memory().slotBus();
    const auto live = SlotConfigurationCoordinator{}.captureLive(bus);
    std::string out;
    for (int s = 0; s <= 7; ++s) {
        auto* card = bus.peripheral(s);
        out += std::to_string(s) + "=" + (s ? live.keys[static_cast<std::size_t>(s)] : std::string(card ? card->name() : ""));
        if (auto* mb = dynamic_cast<MockingboardCard*>(card)) out += mb->isMockingboard4c() ? "/4c" : "";
        if (auto* rgb = dynamic_cast<LeChatMauveCard*>(card))
            out += "/" + std::string(LeChatMauveCard::variantKey(rgb->variant())) + "/" +
                   std::to_string(rgb->video7TextColour());
        if (auto* aw = dynamic_cast<MouseCardAppleWin*>(card)) out += "/" + std::to_string(aw->vblCycles());
        out += ";";
    }
    return out;
}

SystemProfile otherProfile(SystemProfile p)
{
    const auto& all = allProfiles();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i] == p) return all[(i + 4) % all.size()];
    return SystemProfile::AppleIIPlus;
}

enum class Outcome { Pass, Absent, Fail };

Outcome walk(const std::string& entry, SystemProfile profile, const Settings& settings, Workspace& ws,
             const Options& opt, const std::string& wantKey = {}, int wantSlot = 0)
{
    const std::string label = entry + " @ " + std::string(profileConfig(profile).displayName);
    Built built = build(profile, settings, ws, opt, wantKey, wantSlot);
    if (!built.exists) {
        std::printf("  n/a  %s (the catalog has no such card on this machine)\n", label.c_str());
        ++g_absent;
        return Outcome::Absent;
    }
    if (!built.refusal.empty()) {
        if (!opt.roms) {
            std::printf("  n/a  %s (%s)\n", label.c_str(), built.refusal.c_str());
            ++g_absent;
            return Outcome::Absent;
        }
        fail(label, built.refusal);
        return Outcome::Fail;
    }
    auto& original = *built.machine;
    run(original, kFramesBefore);
    // The Porte Parole is the card whose PAL record its own loader refused
    // (2026-11-30): it must be caught mid-word, its MEA8000 running, or the
    // walk proves nothing about its resonators and interpolation.
    {
        auto st = original.lockState();
        for (int s = 1; s <= 7; ++s)
            if (auto* pp = dynamic_cast<PorteParoleCard*>(st.memory().slotBus().peripheral(s))) {
                const auto chip = pp->chipSnapshot().state();
                if (chip != Mea8000::State::Started && chip != Mea8000::State::Slowing) {
                    fail(label, "the Porte Parole is not speaking at the capture (stimulus did not start it)");
                    return Outcome::Fail;
                }
            }
        // The ThunderClock+ with its periodic interrupt armed: a TP period
        // and phase are in the record only while TP runs.
        for (int s = 1; s <= 7; ++s)
            if (auto* clk = dynamic_cast<ClockCard*>(st.memory().slotBus().peripheral(s)))
                if (!clk->interruptsEnabled() || clk->tpRateHz() != 64) {
                    fail(label, "the clock's TP interrupt is not armed at the capture");
                    return Outcome::Fail;
                }
        for (int s = 1; s <= 7; ++s)
            if (auto* midi = dynamic_cast<PassportMidiCard*>(st.memory().slotBus().peripheral(s)))
                if (!midi->acia().shifting()) {
                    fail(label, "the Passport's 6850 is not shifting a character out at the capture");
                    return Outcome::Fail;
                }
        // An accelerated walk is only one if the cards were last told a
        // fast clock: the accelerator's set-up must have kept it out of its
        // slow-down windows.
        const double stock = static_cast<double>(pom2VideoTiming(original.getVideoStandard()).cpuClockHz);
        if (opt.mustAccelerate && !(original.machineCpuClockHz() > 1.5 * stock)) {
            fail(label, "the machine is not accelerated at the capture (" +
                            std::to_string(original.machineCpuClockHz()) + " Hz)");
            return Outcome::Fail;
        }
    }

    std::string error;
    Blob saved;
    if (!captureBytes(original, saved, error)) { fail(label, "capture refused: " + error); return Outcome::Fail; }
    SessionArchive archive;
    if (!decodeSessionArchive(saved, archive, error)) { fail(label, "decode: " + error); return Outcome::Fail; }

    auto restored = bareMachine(otherProfile(profile));
    if (!reconstructSession(*restored, archive, error)) { fail(label, "load refused: " + error); return Outcome::Fail; }
    Blob again;
    if (!captureBytes(*restored, again, error)) { fail(label, "recapture refused: " + error); return Outcome::Fail; }
    if (again != saved) {
        fail(label, "the restored machine recaptures differently (" + differingRecord(saved, again) + ")");
        return Outcome::Fail;
    }
    if (topology(original) != topology(*restored)) {
        fail(label, "rebuilt as another configuration: " + topology(original) + " vs " + topology(*restored));
        return Outcome::Fail;
    }
    run(original, kFramesAfter);
    run(*restored, kFramesAfter);
    Blob a, b;
    if (!captureBytes(original, a, error) || !captureBytes(*restored, b, error)) {
        fail(label, "capture after running refused: " + error);
        return Outcome::Fail;
    }
    if (a != b) {
        fail(label, "original and restored diverge after " + std::to_string(kFramesAfter) +
                        " frames (" + differingRecord(a, b) + ")");
        return Outcome::Fail;
    }
    std::printf("  ok   %s (%zu bytes)\n", label.c_str(), saved.size());
    ++g_passed;
    return Outcome::Pass;
}

// Every slot empty, so the only card is the one walked (and the //c's
// built-ins, which resolve() forces).
Settings emptyPlan(SystemProfile profile);

// ── In place ────────────────────────────────────────────────────────────
// The accelerator switched the way a guest switches it, through its own
// registers: the Zip Chip unlocked, enabled ($C05B) or disabled ($C05A), then
// locked; the TransWarp told full speed ($C074 = 0) or 1 MHz (1).
void setAccelerated(EmulationController& c, Options::Accel accel, bool fast)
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

// A session saved at one clock — the accelerator fast or slow — loaded IN
// PLACE into the machine that saved it, once that machine runs at the other
// (2026-11-30). The cards must take their records on the SAVED clock: the
// recapture is the saved file, byte for byte, the load really was in place,
// and the machine then runs on in step with one rebuilt from the same file.
Outcome inPlaceWalk(const std::string& entry, SystemProfile profile, const Settings& settings, Workspace& ws,
                    const Options& opt, const std::string& wantKey, int wantSlot, bool savedFast)
{
    const std::string label = entry + " @ " + std::string(profileConfig(profile).displayName);
    Built built = build(profile, settings, ws, opt, wantKey, wantSlot);
    if (!built.exists || !built.refusal.empty()) return Outcome::Absent;   // walk() reported it
    auto& c = *built.machine;
    run(c, kFramesBefore);
    if (!savedFast) { setAccelerated(c, opt.accel, false); run(c, 1); }
    const double savedHz = c.machineCpuClockHz();
    std::string error;
    Blob saved;
    if (!captureBytes(c, saved, error)) { fail(label, "capture refused: " + error); return Outcome::Fail; }
    setAccelerated(c, opt.accel, !savedFast);
    run(c, 1);
    const double stock = static_cast<double>(pom2VideoTiming(c.getVideoStandard()).cpuClockHz);
    if ((savedHz > 1.5 * stock) != savedFast || (c.machineCpuClockHz() > 1.5 * stock) == savedFast) {
        fail(label, "the accelerator did not change speed (" + std::to_string(savedHz) + " Hz, then " +
                        std::to_string(c.machineCpuClockHz()) + " Hz)");
        return Outcome::Fail;
    }
    const int base = c.getBaseCyclesPerFrame();
    {
        // The guest touched $C02x — the SoftCard's Z80, running whatever the
        // RAM holds once it has the bus, reaches the Apple's I/O page: POM2
        // then holds a cassette recording, which a load refuses to discard
        // ("eject/clear the outgoing cassette"), in place and rebuilt alike.
        // Cleared here as the user is told to.
        auto st = c.lockState();
        if (!c.cassette().sessionReplaceable()) c.cassette().clearRecordedTape();
    }
    SessionArchive archive;
    if (!decodeSessionArchive(saved, archive, error)) { fail(label, "decode: " + error); return Outcome::Fail; }
    if (!reconstructSession(c, archive, error)) { fail(label, "in-place load refused: " + error); return Outcome::Fail; }
    if (c.lastSessionLoadPath() != EmulationController::SessionLoadPath::InPlace) {
        fail(label, "the load rebuilt the machine instead of loading in place");
        return Outcome::Fail;
    }
    if (c.machineCpuClockHz() != savedHz || c.getBaseCyclesPerFrame() != base) {
        fail(label, "the machine is not on the saved clock with the host's pacing after the load");
        return Outcome::Fail;
    }
    Blob again;
    if (!captureBytes(c, again, error)) { fail(label, "recapture refused: " + error); return Outcome::Fail; }
    if (again != saved) {
        fail(label, "the machine loaded in place recaptures differently (" + differingRecord(saved, again) + ")");
        return Outcome::Fail;
    }
    auto rebuilt = bareMachine(otherProfile(profile));
    if (!reconstructSession(*rebuilt, archive, error)) { fail(label, "rebuild refused: " + error); return Outcome::Fail; }
    run(c, kFramesAfter);
    run(*rebuilt, kFramesAfter);
    Blob a, b;
    if (!captureBytes(c, a, error) || !captureBytes(*rebuilt, b, error)) {
        fail(label, "capture after running refused: " + error);
        return Outcome::Fail;
    }
    if (a != b) {
        fail(label, "loaded in place and rebuilt diverge after " + std::to_string(kFramesAfter) +
                        " frames (" + differingRecord(a, b) + ")");
        return Outcome::Fail;
    }
    std::printf("  ok   %s\n", label.c_str());
    ++g_passed;
    return Outcome::Pass;
}

// The host's pacing is the user's, not the session's (2026-11-30). On a
// machine holding every speech chip — the Porte Parole's MEA8000, the SSI263s
// of a Sound II, an Echo and a Phasor, the Echo+'s TMS5220 — whose time bases
// count the machine's clock and never the menu's: the speed menu x2, slow
// motion 50 % and 0.1 % and MAX survive an in-place load, the recapture is the
// saved file byte for byte at every pacing, and the cards end on the saved
// accelerator. A load that REBUILDS the machine keeps the pacing too, as the
// factor of a frame it is: x2 on an NTSC machine is x2 of the PAL session's
// frame. A recording or a playback of host input running at the load ends
// there, and the load is exact. And a refused load — a malformed BUSCLOCK,
// refused by both paths — leaves the machine as it was, its clock included.
double cardClockMultiplier(EmulationController& c)
{
    auto st = c.lockState();
    return st.memory().slotBus().cardClockMultiplier();
}

void inPlacePacingAndRefusal(Workspace& ws)
{
    std::puts("in place: host pacing kept, input journal ended, refusal leaves the clock");
    const auto profile = SystemProfile::AppleIIePAL;
    Settings settings = emptyPlan(profile);
    settings.setString("slot_2_card", "mockingboard_c");
    settings.setString("slot_4_card", "porteparole");
    settings.setString("slot_5_card", "echoplus_tms");
    settings.setString("slot_6_card", "echoplus");
    settings.setString("slot_7_card", "phasor");
    Options opt;
    opt.zip = 1; opt.accel = Options::Accel::Zip; opt.spacing = 16;
    Built built = build(profile, settings, ws, opt, "porteparole", 4);
    if (!built.exists || !built.refusal.empty()) { fail("in place pacing", "not built: " + built.refusal); return; }
    auto& c = *built.machine;
    run(c, kFramesBefore);
    std::string error;
    Blob saved;
    if (!captureBytes(c, saved, error)) { fail("in place pacing", "capture refused: " + error); return; }
    SessionArchive archive;
    if (!decodeSessionArchive(saved, archive, error)) { fail("in place pacing", "decode: " + error); return; }
    const double multiplier = sessionClockMultiplier(archive);
    if (!(multiplier > 1.5)) { fail("in place pacing", "the session states no accelerator"); return; }
    const int frame = profileConfig(profile).defaultCyclesPerFrame;
    for (const int base : {2 * frame, frame / 2, frame / 1000, 1'000'000}) {   // x2, 50 %, 0.1 %, MAX
        const std::string at = "budget " + std::to_string(base) + ": ";
        c.setCyclesPerFrame(base);
        setAccelerated(c, opt.accel, false);
        run(c, 1);
        if (!reconstructSession(c, archive, error) ||
            c.lastSessionLoadPath() != EmulationController::SessionLoadPath::InPlace) {
            fail("in place pacing", at + "not loaded in place: " + error);
            continue;
        }
        if (c.getBaseCyclesPerFrame() != base) fail("in place pacing", at + "the load changed the host's pacing");
        if (c.machineCpuClockHz() != c.machineClockHzAt(multiplier) || cardClockMultiplier(c) != multiplier)
            fail("in place pacing", at + "the cards are not on the saved accelerator");
        Blob again;
        if (!captureBytes(c, again, error) || again != saved)
            fail("in place pacing", at + "the recapture differs (" + differingRecord(saved, again) + ")");
    }
    c.setCyclesPerFrame(frame);

    // A rebuilt load keeps the pacing as a factor of the frame (NTSC -> PAL).
    for (const double factor : {2.0, 0.5, 0.001, 0.0}) {          // 0: MAX
        const int ntscFrame = profileConfig(SystemProfile::AppleIIe).defaultCyclesPerFrame;
        const int ntscBase = factor > 0.0 ? slowSpeedBudget(ntscFrame, factor) : 1'000'000;
        const int want = factor > 0.0 ? slowSpeedBudget(frame, factor) : 1'000'000;
        auto other = bareMachine(SystemProfile::AppleIIe);
        other->setCyclesPerFrame(ntscBase);
        if (!reconstructSession(*other, archive, error) ||
            other->lastSessionLoadPath() != EmulationController::SessionLoadPath::Rebuilt) {
            fail("rebuilt pacing", "not rebuilt: " + error);
            continue;
        }
        if (other->getBaseCyclesPerFrame() != want)
            fail("rebuilt pacing", "budget " + std::to_string(ntscBase) + " came back as " +
                                       std::to_string(other->getBaseCyclesPerFrame()) + ", not " + std::to_string(want));
    }

    // A recording of host input ends at an in-place load, the load exact.
    {
        auto st = c.lockState();
        if (!c.beginInputRecordingLocked(error)) { fail("in place journal", "recording refused: " + error); return; }
    }
    setAccelerated(c, opt.accel, false);
    run(c, 1);
    Blob again;
    if (!reconstructSession(c, archive, error) || !captureBytes(c, again, error) || again != saved ||
        c.inputJournalMode() != EmulationController::InputJournalMode::Off || !c.inputRecordingEndedWaiting())
        fail("in place journal", "a recording running at the load: " + error);
    std::string why;
    const auto recorded = c.takeInputRecording(why);
    for (std::size_t i = 1; i < recorded.size(); ++i)
        if (recorded[i].cycle < recorded[i - 1].cycle) { fail("in place journal", "the recording went back in time"); break; }
    if (recorded.empty() || recorded.back().event.kind != pom2::InputEvent::Kind::End)
        fail("in place journal", "the recording has no end");
    // A playback ends there too: record from a session, stand on it again,
    // play, then load the accelerated session in place.
    Blob start;
    if (!captureBytes(c, start, error)) { fail("in place journal", "capture: " + error); return; }
    {
        auto st = c.lockState();
        if (!c.beginInputRecordingLocked(error)) { fail("in place journal", "second recording refused: " + error); return; }
    }
    run(c, 2);
    auto entries = c.takeInputRecording(why);
    SessionArchive startArchive;
    if (!decodeSessionArchive(start, startArchive, error) || !reconstructSession(c, startArchive, error)) {
        fail("in place journal", "back to the recording's start: " + error); return;
    }
    {
        auto st = c.lockState();
        if (!c.beginInputPlaybackLocked(std::move(entries), error)) { fail("in place journal", "playback refused: " + error); return; }
    }
    run(c, 1);
    if (c.inputJournalMode() != EmulationController::InputJournalMode::Playing) {
        fail("in place journal", "the playback did not run"); return;
    }
    if (!reconstructSession(c, archive, error) || c.lastSessionLoadPath() != EmulationController::SessionLoadPath::InPlace ||
        c.inputJournalMode() != EmulationController::InputJournalMode::Off)
        fail("in place journal", "a playback running at the load did not end: " + error);
    if (c.machineCpuClockHz() != c.machineClockHzAt(multiplier))
        fail("in place journal", "loaded during a playback, the cards are not on the saved accelerator");
    if (!captureBytes(c, again, error) || again != saved)
        fail("in place journal", "loaded during a playback, the recapture differs (" + differingRecord(saved, again) + ")");

    // A refused load: the multiplier made a NaN. Both paths read the section
    // before anything is replaced.
    setAccelerated(c, opt.accel, false);
    run(c, 1);
    auto forged = archive;
    const std::string name = "BUSCLOCK";
    auto& core = forged.core;
    const auto atName = std::search(core.begin(), core.end(), name.begin(), name.end());
    if (atName == core.end()) { fail("in place refusal", "no BUSCLOCK section in an accelerated session"); return; }
    const std::size_t payload = static_cast<std::size_t>(atName - core.begin()) + 8 + 4;
    const double nan = std::nan("");
    uint64_t bits = 0;
    std::memcpy(&bits, &nan, sizeof bits);
    for (int i = 0; i < 8; ++i) core[payload + std::size_t(i)] = uint8_t(bits >> (8 * i));
    Blob before, after;
    if (!captureBytes(c, before, error)) { fail("in place refusal", "baseline: " + error); return; }
    const double hz = c.emulatedCpuClockHz(), machineHz = c.machineCpuClockHz();
    const double ratio = cardClockMultiplier(c);
    if (reconstructSession(c, forged, error)) { fail("in place refusal", "a NaN multiplier was accepted"); return; }
    if (error.find("invalid session bus clock section") == std::string::npos)
        fail("in place refusal", "refused for another reason: " + error);
    if (!captureBytes(c, after, error) || after != before)
        fail("in place refusal", "a refused load changed the machine");
    if (c.emulatedCpuClockHz() != hz || c.machineCpuClockHz() != machineHz || cardClockMultiplier(c) != ratio)
        fail("in place refusal", "a refused load changed the clock");
    std::printf("  ok   in place: x2 / 50 %% / 0.1 %% / MAX kept and exact, rebuilt keeps them,"
                " input journal ended, a refused load leaves the clock\n");
    ++g_passed;
}

Settings emptyPlan(SystemProfile profile)
{
    Settings s;
    const auto& cfg = profileConfig(profile);
    for (int slot = 1; slot <= 7; ++slot) s.setString(slotCardSettingKey(cfg, slot), "");
    return s;
}

int preferredSlot(const std::string& key)
{
    if (key == "videoterm") return 3;                 // its firmware hard-codes $C0B0
    if (key == "chatmauve") return 7;                 // the RVB Graph is slot-7 only
    if (key == "diskii") return 6;
    if (key == "smartport35" || key == "superdrive" || key == "cffa3" || key == "liron") return 5;
    if (key == "ssc") return 2;
    return 4;
}

bool isIIe(SystemProfile p)
{
    return p == SystemProfile::AppleIIe || p == SystemProfile::AppleIIeUnenhanced ||
           p == SystemProfile::AppleIIePAL || p == SystemProfile::AppleIIeUnenhancedPAL;
}
// The Porte Parole's record states the clock its quartz remainder counts in
// (PPA v3's last 8 bytes). A PAL record loads at PAL (the walk); a record
// stating no usable clock is refused, the machine untouched.
void porteParoleClock(Workspace& ws)
{
    std::puts("porteparole: the record's clock");
    for (SystemProfile profile : {SystemProfile::AppleIIePAL, SystemProfile::AppleIIe}) {
        Settings settings = emptyPlan(profile);
        settings.setString("slot_4_card", "porteparole");
        Built built = build(profile, settings, ws, Options{}, "porteparole", 4);
        if (!built.exists || !built.refusal.empty()) { fail("porteparole clock", "not built"); continue; }
        run(*built.machine, kFramesBefore);
        SessionArchive archive;
        std::string error;
        {
            auto st = built.machine->lockState();
            if (!captureSession(archive, st.cpu(), st.memory(), built.machine->machineId(), error)) {
                fail("porteparole clock", "capture refused: " + error); continue;
            }
        }
        auto& state = archive.slots[4].state;
        if (archive.slots[4].kind != SessionArchive::Card::PorteParole || state.size() < 8) {
            fail("porteparole clock", "no Porte Parole record in slot 4"); continue;
        }
        double hz = 0.0;
        {
            uint64_t bits = 0;
            for (int i = 0; i < 8; ++i) bits |= uint64_t(state[state.size() - 8 + std::size_t(i)]) << (8 * i);
            std::memcpy(&hz, &bits, sizeof hz);
        }
        const double expected = static_cast<double>(pom2VideoTiming(profileConfig(profile).videoStandard).cpuClockHz);
        if (hz != expected) fail("porteparole clock", "the record states " + std::to_string(hz) + " Hz");
        for (double bad : {0.0, -1.0, 1e12, std::nan("")}) {
            auto forged = archive;
            uint64_t bits = 0; std::memcpy(&bits, &bad, sizeof bits);
            auto& st8 = forged.slots[4].state;
            for (int i = 0; i < 8; ++i) st8[st8.size() - 8 + std::size_t(i)] = uint8_t(bits >> (8 * i));
            auto target = bareMachine(otherProfile(profile));
            Blob before, after;
            std::string e2;
            if (!captureBytes(*target, before, e2)) { fail("porteparole clock", "baseline: " + e2); break; }
            if (reconstructSession(*target, forged, e2)) {
                fail("porteparole clock", "a record stating " + std::to_string(bad) + " Hz was accepted"); break;
            }
            if (!captureBytes(*target, after, e2) || after != before)
                fail("porteparole clock", "a refused record changed the machine");
        }
        std::printf("  ok   porteparole @ %s states %.0f Hz; unusable clocks refused\n",
                    std::string(profileConfig(profile).displayName).c_str(), hz);
    }
}

}  // namespace

int main()
{
    std::printf("session_catalog: media written by default = %s\n",
                mediaWritableByDefault() ? "yes" : "no (protected)");
    Workspace ws;

    // ── 1. Every catalog key, on every profile ──────────────────────────
    std::set<std::string> exercised, keys;
    for (const auto& type : kCardTypes) {
        const std::string key = type.key;
        if (key.empty()) continue;
        keys.insert(key);
        std::printf("%s (%s)\n", key.c_str(), type.label);
        for (SystemProfile profile : allProfiles()) {
            const auto& cfg = profileConfig(profile);
            // A //c has two connectors a card can reach: the internal
            // expansion header (slot 3) and the rear video port (slot 7).
            std::vector<int> slots = cfg.noPhysicalSlots ? std::vector<int>{3, 7}
                                                         : std::vector<int>{preferredSlot(key)};
            for (const bool roms : {true, false}) {
                // The "no dumps" pass where a user without roms/ would be.
                if (!roms && profile != SystemProfile::AppleIIePAL && profile != SystemProfile::AppleIIPlus)
                    continue;
                Options opt;
                opt.roms = roms;
                Outcome result = Outcome::Absent;
                for (int slot : slots) {
                    Settings settings = emptyPlan(profile);
                    settings.setString(slotCardSettingKey(cfg, slot), key);
                    SlotConfigurationCoordinator probe;
                    if (probe.resolve(settings, profile)[static_cast<std::size_t>(slot)] != key) continue;
                    result = walk(key + (roms ? "" : " [no dumps]"), profile, settings, ws, opt, key, slot);
                    break;
                }
                if (result == Outcome::Absent && slots.size() > 1)
                    std::printf("  n/a  %s @ %s (no connector of this machine takes it)\n",
                                key.c_str(), std::string(cfg.displayName).c_str());
                if (result == Outcome::Pass) exercised.insert(key);
            }
        }
    }
    // The ratchet's other half: a catalog key nobody could build anywhere is
    // a card no session can carry.
    for (const auto& key : keys)
        if (!exercised.count(key)) fail(key, "never built and round-tripped on any profile");

    // ── 2. Le Chat Mauve, every model (`chatmauve_variant`) ─────────────
    std::puts("chatmauve variants");
    for (SystemProfile profile : allProfiles()) {
        if (profileConfig(profile).noPhysicalSlots) continue;
        for (const char* variant : {"feline", "iic", "eve", "rvb", "video7"}) {
            Settings settings = emptyPlan(profile);
            settings.setString("slot_7_card", "chatmauve");
            settings.setString("chatmauve_variant", variant);
            if (std::string(variant) == "video7") settings.setString("chatmauve_video7_text", "green");
            walk(std::string("chatmauve/") + variant, profile, settings, ws, Options{}, "chatmauve", 7);
        }
        // The RVB Graph asked for outside slot 7 is built as the Féline.
        Settings settings = emptyPlan(profile);
        settings.setString("slot_4_card", "chatmauve");
        settings.setString("chatmauve_variant", "rvb");
        walk("chatmauve/rvb in slot 4", profile, settings, ws, Options{}, "chatmauve", 4);
    }

    // ── 3. Card configuration from settings ────────────────────────────
    std::puts("configured cards");
    {
        const auto p = SystemProfile::AppleIIePAL;
        struct Config { const char* entry; const char* key; int slot; std::vector<std::pair<const char*, const char*>> kv; };
        const Config configs[] = {
            { "ezcolor/irq",  "ezcolor",  4, {{"ezcolor_interrupt", "irq"}} },
            { "ezcolor/open", "ezcolor",  4, {{"ezcolor_interrupt", "open"}} },
            { "ccs7710/pom2", "ccs7710",  1, {{"ccs7710_firmware", "pom2"}} },
            { "dan2/pom2",    "dan2",     7, {{"dan2_firmware", "pom2"}} },
            { "ssc/slot1 printer", "ssc", 1, {{"ssc_cable_slot1", "null-modem"}} },
        };
        for (const auto& cfg : configs) {
            Settings settings = emptyPlan(p);
            settings.setString("slot_" + std::to_string(cfg.slot) + "_card", cfg.key);
            for (const auto& kv : cfg.kv) settings.setString(kv.first, kv.second);
            walk(cfg.entry, p, settings, ws, Options{}, cfg.key, cfg.slot);
        }
        Settings grappler = emptyPlan(p);
        grappler.setString("slot_1_card", "grappler");
        grappler.setInt("grappler_printer_type", 3);
        grappler.setBool("grappler_msb_software", false);
        walk("grappler/S1=3", p, grappler, ws, Options{}, "grappler", 1);
        Settings tw = emptyPlan(p);
        tw.setString("slot_4_card", "transwarp");
        tw.setInt("transwarp_dsw1", 0x7E);
        tw.setInt("transwarp_dsw2", 0x5E);
        walk("transwarp/DIPs", p, tw, ws, Options{}, "transwarp", 4);
        Settings ssc = emptyPlan(p);
        ssc.setString("slot_2_card", "ssc");
        ssc.setInt("ssc_dsw1_slot2", 0xE0);
        ssc.setInt("ssc_dsw2_slot2", 0x80);
        ssc.setBool("ssc_printer_tap_slot2", true);
        walk("ssc/DIPs", p, ssc, ws, Options{}, "ssc", 2);
        // The AY-3-8913 voicing is a listening choice (Ay3_8910.h): the same
        // machine either way.
        pom2::ay::setVoicing(pom2::ay::Voicing::Ay8913);
        Settings mb = emptyPlan(p);
        mb.setString("slot_4_card", "mockingboard");
        walk("mockingboard/AY-3-8913 voicing", p, mb, ws, Options{}, "mockingboard", 4);
        pom2::ay::setVoicing(pom2::ay::Voicing::Ay8910);
    }

    // ── 4. The media cards under both write policies ────────────────────
    // The process default (protected under ctest, writable by hand) with
    // every opt-in flipped away from it; then the OTHER policy, set through
    // the test seam, with the opt-ins at it and flipped. The walk's media are
    // its own temporary files: nothing tracked is mounted under either.
    const bool processDefault = mediaWritableByDefault();
    for (const bool writable : {processDefault, !processDefault}) {
        std::unique_ptr<ScopedMediaWriteDefault> policy;
        if (writable != processDefault) policy = std::make_unique<ScopedMediaWriteDefault>(writable);
        std::printf("media cards, %s by default\n", writable ? "writable" : "protected");
        for (const bool flip : {false, true}) {
            if (writable == processDefault && !flip) continue;   // section 1 walked it
            const char* tag = flip ? (writable ? " [writable, opt-in off]" : " [protected, opt-in on]")
                                   : (writable ? " [writable]" : " [protected]");
            for (SystemProfile profile : {SystemProfile::AppleIIePAL, SystemProfile::AppleIIPlus,
                                          SystemProfile::AppleIIcPAL, SystemProfile::AppleIIcPlus}) {
                const auto& cfg = profileConfig(profile);
                Options opt; opt.flipOptIn = flip;
                if (cfg.noPhysicalSlots) {
                    walk(std::string("//c built-ins") + tag, profile, emptyPlan(profile), ws, opt);
                    continue;
                }
                for (const auto& type : kCardTypes) {
                    const std::string key = type.key;
                    if (!takesMedia(key)) continue;
                    Settings settings = emptyPlan(profile);
                    const int slot = preferredSlot(key);
                    settings.setString(slotCardSettingKey(cfg, slot), key);
                    walk(key + tag, profile, settings, ws, opt, key, slot);
                }
            }
        }
    }

    // ── 5. The machine's own options ───────────────────────────────────
    std::puts("machine options");
    for (SystemProfile profile : allProfiles()) {
        const auto& cfg = profileConfig(profile);
        const bool plus = profile == SystemProfile::AppleIIcPlus;
        Options none; none.nsc = false;
        walk("no-slot clock off", profile, emptyPlan(profile), ws, none);
        Options slot4; slot4.nscSlot = 4;
        walk("no-slot clock under slot 4", profile, emptyPlan(profile), ws, slot4);
        if (!plus) {
            Options zipFast; zipFast.zip = 1;
            walk("Zip Chip (boots fast)", profile, emptyPlan(profile), ws, zipFast);
            Options zipSlow; zipSlow.zip = 2;
            walk("Zip Chip (boots slow)", profile, emptyPlan(profile), ws, zipSlow);
        }
        if (isIIe(profile)) {
            Options fast; fast.fastSpeed = 20;
            walk("FASTChip //e (speed 20)", profile, emptyPlan(profile), ws, fast);
            for (int banks : {4, 16, 48, 128}) {
                Options rw; rw.ramWorks = banks;
                walk("RamWorks " + std::to_string(banks * 64) + " KB", profile, emptyPlan(profile), ws, rw);
            }
            Settings premium = emptyPlan(profile);
            premium.setBool("premium_softcard", true);
            walk("Premium SoftCard //e (aux slot)", profile, premium, ws, Options{});
        }
        (void)cfg;
    }

    // ── 6. The ThunderClock+ under every accelerator ────────────────────
    // Its TP interrupt armed, the capture taken while the accelerator runs
    // the machine fast (the slow Zip is the control). A session saved this
    // way used to be refused by its own loader: the record held a TP
    // half-period counted in accelerated cycles, which the detached
    // validator, built at the standard clock, never reproduced.
    std::puts("clock card x accelerators");
    for (SystemProfile profile : {SystemProfile::AppleIIe, SystemProfile::AppleIIePAL,
                                  SystemProfile::AppleIIPlus}) {
        struct Case { const char* name; int zip; int fast; bool transwarp; Options::Accel accel; };
        const Case cases[] = {
            { "Zip Chip fast",     1, -1, false, Options::Accel::Zip },
            { "Zip Chip slow",     2, -1, false, Options::Accel::Zip },
            { "FASTChip speed 20", 0, 20, false, Options::Accel::Fast },
            { "TransWarp",         0, -1, true,  Options::Accel::TransWarp },
        };
        for (const Case& k : cases) {
            // The socket chips answer on a //e only (Memory::activeAccel):
            // on a ][+ the Zip is walked inert, the FASTChip not at all.
            if (k.fast >= 0 && !isIIe(profile)) continue;
            Settings settings = emptyPlan(profile);
            settings.setString("slot_4_card", "clock");
            if (k.transwarp) settings.setString("slot_1_card", "transwarp");
            Options opt;
            opt.zip = k.zip; opt.fastSpeed = k.fast; opt.accel = k.accel; opt.spacing = 16;
            opt.mustAccelerate = k.zip != 2 && (k.transwarp || isIIe(profile));
            walk(std::string("clock + ") + k.name, profile, settings, ws, opt, "clock", 4);
        }
    }

    // ── 7. Every card on an accelerated machine ────────────────────────
    // The whole media-less catalog once more, the capture taken at an
    // accelerated clock: a //e with the Zip Chip at 4 MHz (3.91x, so no
    // ratio is a round number) and a ][+ with a TransWarp in slot 1 (3.5x).
    // A card that keeps a period, a remainder or a stamp in accelerated
    // cycles, or carries one the record does not hold, falls out here.
    std::puts("accelerated machines");
    for (const auto& type : kCardTypes) {
        const std::string key = type.key;
        if (key.empty() || takesMedia(key) || key == "transwarp") continue;
        for (SystemProfile profile : {SystemProfile::AppleIIePAL, SystemProfile::AppleIIPlus}) {
            const bool plus = profile == SystemProfile::AppleIIPlus;
            const int slot = preferredSlot(key);
            Settings settings = emptyPlan(profile);
            settings.setString(slotCardSettingKey(profileConfig(profile), slot), key);
            if (plus) settings.setString("slot_1_card", "transwarp");
            SlotConfigurationCoordinator probe;
            if (probe.resolve(settings, profile)[static_cast<std::size_t>(slot)] != key) continue;
            Options opt;
            opt.spacing = 16; opt.mustAccelerate = true;
            if (plus) opt.accel = Options::Accel::TransWarp;
            else { opt.zip = 1; opt.accel = Options::Accel::Zip; }
            walk(key + (plus ? " [TransWarp]" : " [Zip Chip]"), profile, settings, ws, opt, key, slot);
            // Saved at one clock, loaded IN PLACE into the same machine
            // running at the other, both ways.
            for (const bool savedFast : {true, false})
                inPlaceWalk(key + (plus ? " [TransWarp" : " [Zip Chip") +
                                (savedFast ? ", saved fast, loaded in place slow]" : ", saved slow, loaded in place fast]"),
                            profile, settings, ws, opt, key, slot, savedFast);
        }
    }
    inPlacePacingAndRefusal(ws);

    porteParoleClock(ws);

    // ── 8. The fresh-install machines: the default slot map, as shipped ──
    std::puts("fresh install");
    for (SystemProfile profile : allProfiles()) walk("default slot map", profile, Settings{}, ws, Options{});

    for (const auto& r : ws.unknown) std::printf("note: no pattern for %s (an optional dump, or add it to kRoms)\n", r.c_str());
    for (const auto& r : ws.real) std::printf("note: used the real %s\n", r.c_str());
    std::printf("session_catalog: %d passed, %d not on their machine, %zu failed\n",
                g_passed, g_absent, g_failures.size());
    if (!g_failures.empty()) {
        std::puts("FAILURES:");
        for (const auto& f : g_failures) std::printf("  %s\n", f.c_str());
        return 1;
    }
    return 0;
}
