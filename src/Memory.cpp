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

#include "Memory.h"
#include "RomErrata.h"

#include "CharRomDump.h"
#include "MemoryProfile_IIcClass.h"
#include "CassetteDevice.h"
#include "IWMDevice.h"
#include "SmartPortHub.h"
#include "Sony35Drive.h"
#include "Logger.h"
#include "M6502.h"
#include "NoSlotClock.h"
#include "SpeakerDevice.h"
#include "Utf8Path.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <iomanip>

namespace {
// `POM2_TRACE_IIE_REBOOT=1` traces the IIe paging soft-switch writes
// ($C001-$C00F), the auto-INTCXROM flip-flop, and (in M6502.cpp) the
// PC-landing-on-$FA62 reset-entry hook: one export, the whole reboot path.
bool iieRebootTraceEnabled()
{
    static const bool e = []() {
        const char* env = std::getenv("POM2_TRACE_IIE_REBOOT");
        return env && env[0] != '\0' && env[0] != '0';
    }();
    return e;
}
}

Memory::Memory()
{
    mem.fill(0);
    writable.fill(true);
    clearRam();   // power-on RAM is never zero: Joust freezes on zeroes
    // ROM mirror. Language Card RAM is separate and selected by the paging
    // latches; $D000-$FFFF starts ROM-protected here. The slot ROM range
    // $C100-$C7FF is NOT marked as ROM here: SlotBus owns that window and
    // dispatches reads to plugged cards (writes dropped in Memory::memWrite).
    markRomRegion(0xD000, 0xFFFF);  // Applesoft + Monitor

    // Unclaimed slot reads put the floating bus on the data lines, not a
    // hard $FF: [B] Sather UtA IIe p. 5-40 (page image), $C090-$C7FF "(use if
    // slot is empty)" and $CFFF; $C800-$CFFE [A] (by report) a real enhanced //e,
    // photo in MAME PR #16814: $C800-$C803 and $CFFC-$CFFF show the hi-res fill.
    // SlotBus has no video timing, so Memory hands it the source and the
    // cycle counter that stamps its access log. SLOW path only: reached from
    // `memReadSlow`'s $Cxxx dispatch, never the fast bus (PERFORMANCE §§ 8.2/8.5).
    slots.setFloatingBusSource([this]() { return floatingBus(); });
    slots.setCycleSource([this]() { return getCycleCounter(); });
    slots.setAccessCycleSource([this]() { return accessCycle(); });
    slots.setVideoAccessCycleSource([this]() { return videoAccessCycle(); });   // VidHD: $C022/$C034 on the beam
    slots.setVblEdgeSource([this](uint64_t now) { return nextVblCpuCycle(now); });
    slots.setCycleCounterRef(&cycleCounter);
    slots.setKeyStrobeRef(&keyboard_.strobeCount());
    slots.setAuxRamRef(aux.data());   // VidHD's SHR source; stable (RamWorks memcpys INTO aux)

    // Reset, IRQ/BRK and NMI vectors all point at $F800, so a boot without a
    // ROM runs a BRK loop instead of jumping into uninitialised memory.
    mem[0xFFFC] = 0x00;
    mem[0xFFFD] = 0xF8;
    mem[0xFFFE] = 0x00;
    mem[0xFFFF] = 0xF8;
    mem[0xFFFA] = 0x00;
    mem[0xFFFB] = 0xF8;

    // POM2_TRACE_HANG implies the bank-mismatch detector too, so one env var
    // captures everything in a single run.
    if (std::getenv("POM2_TRACE_BANK") || std::getenv("POM2_TRACE_HANG")) {
        bankTrace_ = true;
        iieWriteSlow_ = true;
        writeBank_.assign(0xC000, static_cast<int8_t>(-1));
        writeVal_.assign(0xC000, 0);
        std::fprintf(stderr, "[BANK] write/read bank-mismatch detector ARMED\n");
    }
    refreshReadFastFlags();
}

void Memory::noteBankWrite(uint16_t addr, bool toAux, uint8_t v)
{
    if (!bankTrace_ || addr >= 0xC000) return;
    writeBank_[addr] = toAux ? 1 : 0;
    writeVal_[addr]  = v;
}

void Memory::checkBankRead(uint16_t addr, bool fromAux, uint8_t v)
{
    if (!bankTrace_ || addr >= 0xC000) return;
    const int8_t wb = writeBank_[addr];
    if (wb < 0) return;                         // never written this session
    const int rb = fromAux ? 1 : 0;
    if (rb != wb && v != writeVal_[addr]) {
        static int n = 0;
        if (n++ < 300) {
            std::fprintf(stderr,
                "[BANK] MISMATCH $%04X: wrote bank%d=%02X, read bank%d=%02X "
                "(80STORE=%d RAMRD=%d RAMWRT=%d ALTZP=%d PAGE2=%d HIRES=%d) cyc=%llu\n",
                addr, wb, writeVal_[addr], rb, v,
                (iieMemMode & MF_80STORE) ? 1 : 0, (iieMemMode & MF_RAMRD) ? 1 : 0,
                (iieMemMode & MF_RAMWRT) ? 1 : 0, (iieMemMode & MF_ALTZP) ? 1 : 0,
                display.page2 ? 1 : 0, display.hiRes ? 1 : 0,
                static_cast<unsigned long long>(cycleCounter));
        }
    }
}

void Memory::setCpu(M6502* c)
{
    cpu = c;
    // The routers capture the CPU pointer by value: every CPU swap must come
    // through here or they dangle. Empty functions on `c == nullptr`
    // disconnect stray assertIrq() calls from cards still plugged.
    if (c) {
        slots.setIrqRouter([c](int slot, bool asserted) { c->setIrqLine(slot, asserted); });
        slots.setNmiRouter([c](int cyclesAgo) { c->setNMI(cyclesAgo); });   // /NMI: on the line's falling edge only
    } else {
        slots.setIrqRouter({}); slots.setNmiRouter({});
    }
    syncSocketCpu();   // a socket Zip Chip is the new CPU's 65C02 too
}

std::string Memory::busStateSummary() const
{
    if (!lcReadRam && !lcWriteEnable) return " (LC: ROM)";
    std::string s = " (LC: ";
    s += lcReadRam ? "RAM" : "ROM";
    s += lcBank2Active ? " bank2" : " bank1";
    s += lcWriteEnable ? " writable)" : " write-protected)";
    return s;
}

void Memory::markRomRegion(uint16_t lo, uint16_t hi)
{
    for (int a = lo; a <= hi; ++a) writable[a] = false;
    // A watched address is already forced non-writable; its SHADOW holds the
    // real permission, and memWriteSlow honours that one. Update it too, or a
    // ROM region marked while a watchpoint is armed (a profile switch
    // reloading ROMs) leaves that address writable.
    if (writeWatch_.empty()) return;
    for (int a = lo; a <= hi; ++a)
        writeWatch_[a] = static_cast<uint8_t>(writeWatch_[a] & ~kWatchWasWritable);
}

bool Memory::loadRomBytes(const uint8_t* src, size_t length, uint16_t addr)
{
    if (!src || length == 0) return false;
    if (static_cast<size_t>(addr) + length > 0x10000) return false;
    std::memcpy(mem.data() + addr, src, length);
    return true;
}

int Memory::loadAppleIIRom(const char* filename, bool pickLower16KFor32K)
{
    AppleIIRomImage image;
    if (!prepareAppleIIRom(filename, image, lastError)) {
        pom2::log().warn("ROM", lastError);
        return 0;
    }
    return loadAppleIIRom(image, pickLower16KFor32K);
}

namespace {
// The sizes a motherboard ROM image comes in: whole 2 KB chips stacked up to
// $FFFF (2-16 KB), the 20 KB ][+ pack and the 32 KB two-bank dumps. Anything
// else is a truncated or foreign file and must be refused: fitted under $FFFF,
// a half-copied 20000-byte apple2e.rom would land at $B1E0 — ROM bytes in user
// RAM, no $C100-$CFFF split — and report success, and a 64 KB dump would cover
// the whole address space.
bool plausibleMainRomSize(std::size_t n)
{
    if (n == 20 * 1024 || n == 32 * 1024) return true;
    return n >= 0x800 && n <= 0x4000 && n % 0x800 == 0;
}
} // namespace

bool Memory::prepareAppleIIRom(const char* filename, AppleIIRomImage& image, std::string& error)
{
    image = {};
    error.clear();
    std::ifstream f(pom2::fsPath(filename), std::ios::binary | std::ios::ate);
    if (!f) { error = std::string("Cannot open ROM: ") + filename; return false; }
    const auto length = f.tellg();
    if (length < 0 || !plausibleMainRomSize(static_cast<std::size_t>(length))) {
        error = "Unexpected ROM size: " + std::to_string(static_cast<long long>(length));
        return false;
    }
    std::vector<uint8_t> bytes(static_cast<size_t>(length));
    f.seekg(0, std::ios::beg);
    if (!f.read(reinterpret_cast<char*>(bytes.data()), length)) {
        error = "Short read"; return false;
    }
    image.path = filename;
    image.bytes = std::move(bytes);
    return true;
}

int Memory::loadAppleIIRom(const AppleIIRomImage& image, bool pickLower16KFor32K)
{
    // Cards that map over the motherboard ROM step aside for the reload and
    // come back over the NEW one (see SlotPeripheral::beforeMainRomReload).
    for (int s = 0; s < SlotBus::kSlotCount; ++s)
        if (SlotPeripheral* p = slots.peripheral(s)) p->beforeMainRomReload();
    const int loaded = loadAppleIIRomImpl(image, pickLower16KFor32K);
    if (loaded) clearDebugRomPatches();
    for (int s = 0; s < SlotBus::kSlotCount; ++s)
        if (SlotPeripheral* p = slots.peripheral(s)) p->afterMainRomReload();
    return loaded;
}

int Memory::loadAppleIIRomImpl(const AppleIIRomImage& image, bool pickLower16KFor32K)
{
    const auto& buf = image.bytes;
    const auto size = buf.size();
    const char* filename = image.path.c_str();
    // Common image sizes:
    //   12 KB ($D000-$FFFF) = Apple II+ Autostart + Applesoft
    //   16 KB ($C000-$FFFF) = Apple //e — split into the internal I/O ROM
    //     ($C100-$CFFF, motherboard firmware) and the main ROM ($D000-$FFFF)
    //     when iieMode is on. On II+, the same 16 KB image just loads at
    //     $C000 and skips the I/O page (legacy behaviour).
    //   32 KB = TWO common layouts, indistinguishable by size alone:
    //     * Apple //e dump ([C] roms/apple2e.rom). The 16 KB firmware
    //       lives at file offsets 0x4000-0x7FFF (reset vector at 0x7FFC
    //       maps to $FFFC); lower 16 KB is slot ROM pages and a copy of
    //       $D000-$FFFF, not loaded. → pickLower16KFor32K = false.
    //     * Apple //c / //c+ two-bank firmware dump. Bank 0 (cold-reset
    //       entry) at file offsets 0x0000-0x3FFF; bank 1 (alt firmware,
    //       AppleTalk / MouseText / SmartPort drivers) at 0x4000-0x7FFF.
    //       The two banks are swapped at runtime via the $C028 ROMBANK
    //       soft switch; bank 0 must be the one mapped at reset.
    //       → pickLower16KFor32K = true.
    uint16_t loadAddr = 0;
    bool iieFromUpper16K = false;
    size_t  skipBytes = 0;  // leading bytes to drop from the file
    if (size == 12 * 1024) {
        loadAddr = 0xD000;
    } else if (size == 16 * 1024) {
        loadAddr = 0xC000;
    } else if (size == 20 * 1024) {
        // Some Apple II+ dumps prepend 4 KB to the real 16 KB $C000-$FFFF
        // image. [C] roms/apple2p.rom: that 4 KB is a second copy of the
        // $C000 page block, zeros but for the Disk II PROM (disk2.rom) at
        // $C600. Skip it, or its bytes land in user RAM at $B000-$BFFF.
        loadAddr  = 0xC000;
        skipBytes = 0x1000;
    } else if (size == 32 * 1024) {
        loadAddr = 0xC000;
        iieFromUpper16K = !pickLower16KFor32K;
    } else if (plausibleMainRomSize(size)) {
        // Best effort: fit at the high end so vectors land at $FFFA-$FFFF.
        loadAddr = static_cast<uint16_t>(0x10000 - size);
    } else {
        lastError = "Unexpected ROM size: " + std::to_string(size);
        pom2::log().warn("ROM", lastError);
        return 0;
    }

    // Slice out the firmware payload: 16 KB covering $C000-$FFFF (12 KB for a
    // II+, or a shorter stack of chips). A 32 KB dump keeps one half.
    const uint8_t* payload      = buf.data() + skipBytes;
    size_t         payloadSize  = size - skipBytes;
    const uint8_t* altBankSrc   = nullptr;   // //c 32 KB bank 1, else null
    if (size == 32 * 1024) {
        if (iieFromUpper16K) {
            payload     = buf.data() + 0x4000;   // //e layout
        } else {
            payload     = buf.data();            // //c bank 0 (active at reset)
            // Bank 1 (upper 16 KB) feeds the $C028 ROMBANK toggle. Bytes
            // 0x000-0x0FF (the $C000-$C0FF soft-switch shadow) are never
            // returned — that range always routes through softSwitchAccess
            // regardless of the active bank. IIcClassProfile stashes the
            // rest (0x100-0xFFF mirror $C100-$CFFF; 0x1000-0x3FFF mirror
            // $D000-$FFFF).
            altBankSrc  = buf.data() + 0x4000;
        }
        payloadSize = 0x4000;
    }

    // [B] Apple II Miscellaneous Technical Note #7, identification table:
    // among IIe/IIc firmware ($FBB3 = $06), $FBC0 is $00 on the IIc,
    // $EA on the original IIe and $E0 on the enhanced IIe. This loader
    // uses the caller's iieMode gate and tests only the second byte.
    // The original 16 KB IIc needs internal slot ROM just like the 32 KB IIc.
    if (iieMode && payloadSize >= 0x3c00 && payload[0x3bc0] == 0x00) {
        iicProfile_ = std::make_unique<IIcClassProfile>(
            payload, payloadSize, altBankSrc,
            iwmDevice, smartPortHub, iwmAuthoritative);
        iicProfile_->setExternalSmartPort(externalSmartPort_);
        // //c boots with INTCXROM forced on. applyProfile calls
        // resetSoftSwitches BEFORE loadAppleIIRom, when iicProfile_ is not
        // set yet, so its MF_INTCXROM hook misses this case: set it here too.
        iieMemMode |= MF_INTCXROM;
    } else {
        iicProfile_.reset();
        if (!iieMode) iieMemMode = 0;   // a //c's forced MF_INTCXROM must not follow into a ][
        }
    refreshReadFastFlags();   // romFastRead_ follows iicProfile_
    syncSocketCpu();          // activeAccel follows it too (a //c refuses the FASTChip)

    if (iieMode && payloadSize == 16 * 1024) {
        // IIe split: bytes 0x0000-0x00FF map to $C000-$C0FF (I/O page,
        // ignored — those addresses are soft switches, not ROM). Bytes
        // 0x0100-0x0FFF go into the internal I/O ROM, callable via
        // INTCXROM=on or SLOTC3ROM=off (slot 3 only). Bytes 0x1000-0x3FFF
        // load into $D000-$FFFF as the main Applesoft + Monitor ROM.
        for (size_t i = 0x100; i < 0x1000; ++i) {
            internalIORom[i] = payload[i];
        }
        for (size_t i = 0x1000; i < payloadSize; ++i) {
            uint16_t addr = static_cast<uint16_t>(0xC000 + i);
            mem[addr] = payload[i];
        }
    } else {
        // II+ path (or non-16-KB): linear load, skipping the I/O page so
        // soft switches keep working when a 16 KB II+ image is provided.
        if (iieMode) { std::fill(internalIORom.begin(), internalIORom.end(), uint8_t{0});   // not the PREVIOUS machine's $C100-$CFFF
            pom2::log().warn("ROM", std::string(filename) + ": not a 16 KB //e image — no internal $C100-$CFFF firmware"); }
        for (size_t i = 0; i < payloadSize; ++i) {
            uint16_t addr = static_cast<uint16_t>(loadAddr + i);
            if (addr >= 0xC000 && addr <= 0xC0FF) continue;
            mem[addr] = payload[i];
        }
    }
    // Known defects of a pinned dump, put right in memory (RomErrata.h).
    if (const std::string fix = pom2::applyRomErrata(mem.data()); !fix.empty())
        pom2::log().info("ROM", std::string(filename) + ": " + fix);
    pom2::log().debug("ROM", std::string("Loaded ") + filename + " at $" +
                     [&]{ char b[8]; std::snprintf(b, 8, "%04X", loadAddr); return std::string(b); }() +
                     (iieMode ? " (IIe)" : ""));
    return 1;
}

int Memory::loadCharRom(const char* filename, int bank)
{
    std::vector<uint8_t> bytes;
    if (!readCharRomFile(filename, bytes, lastError)) {
        pom2::log().warn("ROM", lastError);
        return 0;
    }
    return loadCharRom(bytes, filename, bank);
}

// The file read alone, no Memory state touched: the charset switch calls it
// with the state lock RELEASED, then hands the bytes over under the lock.
bool Memory::readCharRomFile(const char* filename, std::vector<uint8_t>& bytes,
                             std::string& error)
{
    std::ifstream f(pom2::fsPath(filename), std::ios::binary);
    if (!f) { error = std::string("Cannot open char ROM: ") + filename; return false; }
    f.seekg(0, std::ios::end);
    const auto end = f.tellg();
    f.seekg(0, std::ios::beg);
    if (end < 0 || end > 8192) {                 // the size rule below says why
        error = "Char ROM must be 2K, 4K or 8K, got " + std::to_string(static_cast<long long>(end));
        return false;
    }
    bytes.resize(static_cast<size_t>(end));
    f.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!f) { error = std::string("Short read on char ROM: ") + filename; return false; }
    return true;
}

int Memory::loadCharRom(const std::vector<uint8_t>& bytes, const char* filename, int bank)
{
    auto size = bytes.size();
    // 2K (II/II+) and 4K (IIe-class) dumps are normalized below. An 8K dump is
    // an INTERNATIONAL //e video ROM: `gfx1` ([D] MAME apple2e.cpp:5689-5739 @ mame0289) is two 4K
    // banks, and the machine's charset switch picks one. The US apple2ee fills
    // both banks with the same 4K dump (342-0265-a.chr at offset 0 AND 0x1000);
    // the French apple2eefr ships one 8K part, 342-0274-a.e9, whose low bank is
    // the French set and whose high bank is the US set — verified by CRC against
    // POM2's own 4K apple2e_char_frca.rom / apple2e_char.rom. So `bank` picks a
    // half and the ordinary 4K path runs on it. Any other size is rejected: the
    // renderer gates on size >= 2048 only and would draw garbage.
    if (size != 2048 && size != 4096 && size != 8192) {
        lastError = "Char ROM must be 2K, 4K or 8K, got " + std::to_string(size);
        return 0;
    }
    characterRom = bytes;
    charRomDualBank_ = false;
    if (size == 8192 && bank < 0) {
        // DUAL-BANK: keep both 4 KB sets; annunciator 2 selects the live one
        // at render time (charRomActiveData). A localized //e is NOT wired
        // this way: [B] Apple schematic 050-0054-A (A2E EURO, 1982, page
        // image), sheets 2-3: ALTCHR comes from J19 "LANGUAGE SWITCH" to the
        // keyboard ROM's A10 and the video ROM's pin 2 (A12), pulled down by
        // R3 1k; AN2 goes only to the game socket there (US: DEV.md). Sather, UTAIIe pp. 7-14 and
        // 8-19, says the same (page images); [D] MAME apple2e.cpp
        // @ 048fffe1 reads a `kbd_lang_select` configuration switch. AN2 on
        // A12 ($C05C/$C05D) is POM2's model for a custom 8 KB part, and it
        // is what lets a demo switch its whole font mid-run (French Touch
        // "Block ASCII Anthology": normal text ↔ block glyphs). Normalise each
        // 4 KB half in place, then skip the single-bank normalisation below.
        const pom2::CharRomFacts f0 =
            pom2::normaliseCharRom(characterRom.data(),        4096);
        (void)pom2::normaliseCharRom(characterRom.data() + 4096, 4096);
        charRomLowercase_ = f0.hasLowercase;
        charRomDualBank_  = true;
        pom2::log().info("ROM",
            std::string("Char ROM: 8K two-set dump, dual-bank (AN2 $C05C/$C05D "
                        "selects the live 4K set): ") + filename);
        return 1;
    }
    if (size == 8192) {
        const size_t off = (bank == 1) ? 4096u : 0u;
        characterRom.erase(characterRom.begin() + static_cast<long>(off) + 4096,
                           characterRom.end());
        characterRom.erase(characterRom.begin(),
                           characterRom.begin() + static_cast<long>(off));
        size = 4096;
        pom2::log().info("ROM",
            std::string("Char ROM: 8K international dump, bank ") +
            std::to_string(bank == 1 ? 1 : 0) + " of " + filename);
    }
    // Bit conventions and lowercase are facts about the DUMP (CharRomDump):
    // two dumps of the same size can need opposite treatment.
    const pom2::CharRomFacts facts =
        pom2::normaliseCharRom(characterRom.data(), size);
    charRomLowercase_ = facts.hasLowercase;
    if (size == 2048 && !facts.bit7Marker) {
        pom2::log().info("ROM",
            "Char ROM: 2 KB dump with no bit-7 range marker (Videx-style), "
            "split by offset instead");
    }

    pom2::log().debug("ROM",
        "Loaded char ROM (" + std::to_string(size) + " B" +
        (charRomLowercase_ ? ", lowercase" : ", uppercase only") + "): " +
        filename);
    return 1;
}

void Memory::advanceCyclesVideo()
{
    const uint64_t vnow = videoNow();   // the beam's clock, not the CPU's
    // Scanline-accurate VBL transition detection. Apple II video timing:
    // 65 CPU cycles/line; 262 lines NTSC / 312 PAL. Visible: 0..191. VBL is
    // 192..261 (NTSC) / 192..311 (PAL) → the VBL/frame period must follow the
    // standard, or a French Touch demo that measures the VBL frame length to
    // detect PAL vs NTSC sees the wrong machine. The long cycle (one of the
    // 65 stretched to 16 14M periods) changes no count: a line is 65 cycles either way.
    constexpr uint64_t kCyclesPerScanline = 65;
    // Relaxed: the standard is a plain enum flipped by the UI under the
    // state lock; the derived `frameCycles` is re-checked every call below,
    // so no ordering is needed.
    const uint64_t kScanlinesPerFrame =
        static_cast<uint64_t>(pom2VideoTiming(
            videoStandard_.load(std::memory_order_relaxed)).scanlinesPerFrame);
    constexpr uint64_t kVisibleScanlines  = 192;
    // The start-of-frame cycle is tracked incrementally: a modulo by the
    // runtime line count is a true hardware division, and without the
    // vblNextEventCycle_ gate this runs once per emulated instruction (15 % of
    // the core, Callgrind + wall-clock, 2026-07-30; docs/PERFORMANCE.md).
    //
    // The subtraction below is deliberately unsigned: setCycleCounter() moves
    // the counter backwards too (snapshot restore, rewind). The difference then
    // wraps to a huge value, fails the `< 2 * frameCycles` test and resyncs in
    // one division. Never walk the base forward in a loop instead: a rewind
    // with a large counter would spin for millions of iterations.
    //
    // Invariant: `vblFrameBase_ % frameCycles == 0`. setVideoStandard() flips
    // NTSC↔PAL on a running machine, and the rollover test cannot notice (17030
    // and 20280 are within a factor of two): the stale residue would put the
    // VBL edge on the wrong scanline (252 instead of 192 after an NTSC boot then
    // a switch to //c PAL), out of step with `$C019`, `pushVideoEventLocked` and
    // `Apple2Display::frameCycleToPos` (true modulos). So
    // re-derive the base whenever the DERIVED period moves.
    const uint64_t frameCycles = kCyclesPerScanline * kScanlinesPerFrame;
    if (frameCycles != vblFrameCycles_) {
        vblFrameCycles_ = frameCycles;
        vblFrameBase_   = vnow - (vnow % frameCycles);
    }
    const uint64_t sinceBase   = vnow - vblFrameBase_;   // wraps if behind
    if (sinceBase >= frameCycles) {
        vblFrameBase_ = (sinceBase < 2 * frameCycles)
                            ? vblFrameBase_ + frameCycles          // ordinary rollover
                            : vnow - (vnow % frameCycles);  // resync
    }
    const uint64_t scanline = (vnow - vblFrameBase_) / kCyclesPerScanline;
    const bool nowActive = scanline < kVisibleScanlines;

    // Line-boundary edge, as on the $C019 read path (no intra-line phase: the
    // note there). This path drives the //c-class VBLINT *latch* and is
    // evaluated per tick, not per cycle.
    //
    // `$C05B` (EnVBL) arms the per-frame VBL interrupt on a //c-class machine
    // with IOUDIS clear only (decode in softSwitchAccess); a //c PAL demo uses
    // it as its 50 Hz frame sync. [D] MAME raises IRQ_VBL behind the same mask
    // (apple2e.cpp:1369-1375 @ mame0289). Never raise it on a IIe: $C05A/$C05B
    // are plain annunciators there (POM2 overlays the mask for the
    // vbl_smoke_test contract), many programs poke them, and ProDOS would
    // crash on an IRQ with no handler.
    if (vblWasActive && !nowActive) latchVblEdge();   // MemoryVideoLog.cpp, with its sources
    vblWasActive = nowActive;

    // ── Per-video-frame publication of the beam-racing event log ────────
    // The recording frame closes at each video-frame boundary (65 × 262/312
    // cycles) and becomes the published frame the UI renders from. Decoupled
    // from both the worker's tick (any length under the host's pacing) and the
    // UI's vsync: a 60 Hz UI over 50 Hz PAL content re-renders the same
    // published frame instead of stealing a half-recorded one (that loses
    // ~1 take in 6 under PAL: mid-scanline effects like French Touch *Mad
    // Effect* flicker at ~10 Hz). Legacy mode: tests bracket synchronously via
    // beginVideoEventFrame().
    // The boundary is `vblFrameBase_` moving: compare it, never divide by
    // `frameCycles` again (~2 % of the core on an M1, more on a Cortex-A72, whose
    // `udiv` is slower).
    if (!legacyEventBracket_ && vblFrameBase_ != lastVideoFrameStart_) {
        onVideoFramePublished(lastVideoFrameStart_, !videoEvents_.empty());
        lastVideoFrameStart_ = vblFrameBase_;
        const uint64_t newFrameStart = vblFrameBase_;
        std::lock_guard<std::mutex> lk(stateMutex);
        publishedFrameStart_ = displayAtFrameStart_;
        // An instruction can straddle the frame boundary: its soft-switch
        // event is stamped `cycleCounter + currentInstructionCycles`, which
        // may land PAST the boundary (rawLine wrapped to ~0) while
        // publication only runs here, after the instruction. Published into
        // the closing frame it would apply one frame early. Stamps are
        // non-decreasing, so boundary-crossers form the tail of the log:
        // carry them into the new recording frame.
        auto firstNew = videoEvents_.begin();
        while (firstNew != videoEvents_.end() &&
               firstNew->emuCycle < newFrameStart)
            ++firstNew;
        std::vector<VideoEvent> carry(firstNew, videoEvents_.end());
        videoEvents_.erase(firstNew, videoEvents_.end());
        publishedEvents_     = std::move(videoEvents_);
        videoEvents_         = std::move(carry);
        displayAtFrameStart_ = display;   // state at scanline 0 of the new frame
    }

    // Nothing above can change again before the VBL edge of this frame (if
    // it is still ahead) or, failing that, the frame boundary — so that is
    // the next cycle the inline gate lets this function run.
    const uint64_t edge = vblFrameBase_ + kVisibleScanlines * kCyclesPerScanline;
    vblNextEventCycle_ = cpuCycleForVideo((vnow < edge) ? edge : vblFrameBase_ + frameCycles);
}

void Memory::beginVideoEventFrame()
{
    // Legacy synchronous bracket (tests): from here on, recording is gated
    // by the open flag and takeVideoEvents() moves the log out directly —
    // the per-video-frame publication in advanceCycles() stands down.
    std::lock_guard<std::mutex> lk(stateMutex);
    legacyEventBracket_  = true;
    displayAtFrameStart_ = display;
    videoEvents_.clear();
    videoEventFrameOpen_ = true;
}

std::vector<Memory::VideoEvent> Memory::takeVideoEvents()
{
    std::lock_guard<std::mutex> lk(stateMutex);
    if (legacyEventBracket_) {
        videoEventFrameOpen_ = false;
        return std::move(videoEvents_);
    }
    if (beamViewActive()) return beamViewEventsLocked();
    // Published mode: COPY, not move — the UI re-renders the same frame
    // when no new one has been published (60 Hz vsync over 50 Hz content).
    return publishedEvents_;
}

void Memory::recordVideoEvent(VideoEventKind kind, bool value)
{
    std::lock_guard<std::mutex> lk(stateMutex);
    if (!videoEventFrameOpen_) return;
    pushVideoEventLocked(kind, value);
}

void Memory::pushVideoEventLocked(VideoEventKind kind, bool value)
{
    if (!videoEventFrameOpen_) return;
    const VideoTiming& t = pom2VideoTiming(videoStandard_.load());
    const uint64_t kCyclesPerScanline = static_cast<uint64_t>(t.cyclesPerScanline);
    const uint64_t kScanlinesPerFrame = static_cast<uint64_t>(t.scanlinesPerFrame);
    const uint64_t kVisibleScanlines  = static_cast<uint64_t>(t.visibleScanlines);
    const uint64_t now = videoAccessCycle();
    const uint64_t rawLine = (now / kCyclesPerScanline) % kScanlinesPerFrame;
    // A switch thrown during VBL (rawLine >= 192) must NOT be replayed
    // inside the visible frame: the beam already finished the picture in
    // the pre-switch state (throwing mode switches in VBL is the canonical
    // tear-free idiom). Stamp it as scanline 192 — Apple2Display's replay
    // loops only consume scanlines 0..191, so the event sorts after every
    // visible position and is skipped; its effect reaches the NEXT frame
    // through displayAtFrameStart_. (Clamping to 191 would paint a spurious
    // split on the last visible line.)
    const uint16_t scanline = static_cast<uint16_t>(
        rawLine < kVisibleScanlines ? rawLine : kVisibleScanlines);

    videoEvents_.push_back({now, scanline, kind, value, videoEventPc()});
}

void Memory::resetSoftSwitchesWarm()
{
    // II/II+: LC bank-select, display switches and the expansion-ROM latch
    // SURVIVE the reset key. So does the keyboard strobe, and so does the
    // key byte. [B] Sather, *Understanding the Apple II*, Fig. 7.7 (p. 7-14,
    // Rev 1+ boards): the strobe flip-flop is B10 (LS74); its CLR (pin 13)
    // is driven by A12 (LS02), a NOR of C01X (via C11) and the OUTPUT of the
    // power-up 555 A13; the RESET key grounds only the collector of Q5 —
    // the "RESET TO MPU AND PERIPH. SLOTS" net — which never reaches A12.
    // The 555 drives both ("This pulse resets the keyboard strobe flip-flop
    // and also forces the RESET' line low", p. 7-15): siblings, not cause
    // and effect. Same on Rev 0: Apple II Reference Manual (Jan 1978)
    // Fig. S-10, B10's only asynchronous input is the $C01X decode from F13.
    // The byte lives in the keyboard's encoder (MM5740 / AY-5-3600), which
    // the RESET switch does not touch. [D] MAME's `keyb_reset_w` agrees;
    // AppleWin's `KeybReset` clears both and cites nothing. The //e keeps it
    // too ("except KEYSTROBE", Sather IIe 7-3). Not measured on hardware.
    // `docs/archive/parite-apple2-2026-11-01.md`.
    // IIe/IIc/IIc+ reset_w ([D] MAME apple2e.cpp:1404-1474 @ mame0289) runs the full MMU/IOU/LC
    // list — our cold reset, keyboard aside.
    if (iieMode) { resetSoftSwitches(/*warm=*/true); return; }
    keyboard_.cancelPaste();   // abandon an in-flight paste; strobe and byte stay
    // The socket chip is the CPU and sees /RES on a ][+ as on a //e: [B] ZIP
    // CHIP Instruction Manual v3 p. 16 (page image), "Pressing the <SPACE>
    // bar during any reset directs the ZIP CHIP not to reset its
    // configuration to the default configuration" — so a reset does reset
    // it. [D] MAME reset_w -> accel_reset, apple2e.cpp:1412-1413 @ mame0289.
    if (accel_) accel_->onReset(cycleCounter);
    // The slot side is the caller's: EmulationController::softReset runs
    // slotBus().reset().
}

bool Memory::chatMauveBlockedBySlot3() const
{
    SlotPeripheral* card = slots.peripheral(3);
    if (!card) return false;                 // empty slot: Eve window free
    // A Chat Mauve IS allowed to sit in slot 3 and answer there; only a
    // FOREIGN card (SSC, Mockingboard…) blocks the window. Compared by
    // name to avoid dragging the card's header into Memory.
    return card->name() != "Le Chat Mauve";
}

void Memory::resetSoftSwitches(bool warm)
{
    std::lock_guard<std::mutex> lk(stateMutex);
    const DisplayState kept = display;
    display = DisplayState{};
    // Ctrl-Reset clears 80STORE/80COL/ALTCHR/PAGE2/HIRES/AN0-3: TEXT and MIXED survive,
    // DHGR/AN3 does NOT ([B] Sather IIe p. 7-3 note 1, Table 7.1 p. 7-5, page images:
    // AN3 off after RESET'; DEV § Soft switches). AN3 low with DHGR off is a pair no
    // switch makes, but it lives a few instructions only: [C] every //e and //c RESET
    // handler throws $C05F (AN3 high, DHIRES off) — enhanced //e $C2B0 via $FA62's
    // GOTOCX, unenhanced $C234, //c and //c+ $FA75 (ROM 255: $FA78; [B] Apple's listing, IIc
    // Technical Reference Manual, 1987, p. 436: "AN3 = TTL HI") — the rising edge that clocks
    // Le Chat Mauve's latch once with 80COL off (LeChatMauveCard::onReset).
    if (warm) { display.textMode = kept.textMode; display.mixedMode = kept.mixedMode; }
    // A reset wipes the beam-racing timeline: drop the logged events (stale
    // ones would paint ghost segments) and resync the frame-start snapshots.
    videoEvents_.clear();
    publishedEvents_.clear();
    displayAtFrameStart_ = display;
    publishedFrameStart_ = display;
    lcReadRam     = false;
    // [B] Sather, Understanding the Apple IIe pp. 5-23/5-24 (page images, quoted in
    // tests/language_card_smoke_test.cpp): every //e reset leaves ROM read / RAM
    // write-enabled / bank 2 / no pre-write. A ][/][+ 16K card "does not respond to
    // system resets": that state at power-up only (resetSoftSwitchesWarm never brings
    // a ][/][+ here). [D] MAME apple2e.cpp:1239-1242 + :1450-1453 @ mame0289 agree for
    // the //e; MAME ramcard16k.cpp:57-63 @ mame0289 powers the ][+ card up in bank 1,
    // against Sather: not followed.
    lcWriteEnable = true;
    lcBank2Active = true;
    lcPrewrite    = false;
    iieMemMode    = 0;   // ALTCHAR too: [A] a real //e, Applefritter node/33564; [B] Sather Table 7.1 p. 7-5
    intC8Rom      = false;   // //e expansion-window auto-INTCXROM flip-flop
    // VBL interrupt: disarm AND drop the line (M6502's resets leave the source
    // mask to the devices). Left armed, a //c would take IRQ_SRC_VBL on the
    // next frame edge with no handler, and could not turn it off: $C05A
    // (DisVBL) decodes only while IOUDIS is CLEAR, and it is set below.
    vblIrqMask    = false;
    vblIrqPending = false;
    if (cpu) cpu->setIrqLine(M6502::IRQ_SRC_VBL, false);
    if (iicProfile_) iicProfile_->onResetSoftSwitches(warm);  // ROMBANK: kept warm
    if (warm && isIIcClass() && !isIIcPlus()) slots.iwmReset(); // [B] 050-0093-A sheets 5, 3: J9-29 → UD2-23
    if (accel_) accel_->onReset(cycleCounter);  // Zip: MAME reset_w → accel_reset
    // //c boots with INTCXROM forced on ([D] MAME `apple2e.cpp:1275-1283 @ mame0289`,
    // `apple2e.cpp:1423-1431 @ mame0289`). Gate on the //c class, not on the
    // alt bank: 16 KB rev-255 //c dumps need it too. The internal ROM stays
    // mapped either way (see the isIIcClass gate in memRead); $C015 does not show
    // the bit there: it is the mouse's X interrupt ([B] IIc TRM 2nd ed. p. 462).
    if (iicProfile_ && iicProfile_->forcesIntCxRom()) iieMemMode |= MF_INTCXROM;
    // IOUDIS = true. Upstream sets it ONLY in `machine_reset`
    // (`apple2e.cpp:1234` @ tag `mame0289`): `reset_w`, the Ctrl-Reset
    // path, leaves it alone (1404-1476 @ mame0289, and still on master). POM2
    // applies it on EVERY reset — the //c's end state: [B] IIc Technical Ref.
    // 2nd ed. p. 50 (reset turns IOUDis on, "the same for any type of reset").
    // [B] The chip does it: IOUDIS lives in the GLU, whose fuse map (342-0243-A,
    // JEDEC, ReactiveMicro; the //c Plus part name) forces it high on RESET*.
    // It gates the IOU/mouse softswitches off until the firmware clears
    // it via $C07F. Shared by IIe, IIc, IIc+; a plain //e ignores SET/CLR
    // and its $C07E read is the floating bus (RDIOUDIS is //c-class only).
    ioudis = true;
    // RamWorks III — MAME `a2eramworks3.cpp:65-68 @ mame0289 device_reset` snaps
    // `m_bank = 0`, but that is a MACHINE reset: the reset key
    // (`apple2e.cpp:1404-1476 @ mame0289` reset_w) runs the MMU/IOU/LC list and
    // `m_a2bus->reset_bus()` and never touches the aux slot. AppleWin
    // agrees (Ctrl-Reset → MemResetPaging keeps g_uActiveBank; only
    // MemReset, the power cycle, clears it — GH#1414). So only the cold
    // path (coldBoot / bootFromSlot / profile switch) returns to bank 0;
    // Ctrl-Reset and F12 keep the bank software selected. Data in all
    // banks is preserved either way. [B] AE RamWorks III manual v1.41 ch. 7
    // p. 45: the bank register is zero "on a power-up, but not after a reset";
    // US patent 4,601,018 FIG. 5A (page image): its CLR is on +5 V only.
    if (!warm && iieMode && ramWorksBanks_ > 1) {
        ramWorksSwapToBank(0);
    }
    // Annunciators AN0-AN2. On a //e they are IOU soft switches, OFF after
    // RESET' ([B] Sather UtA IIe Table 7.1 p. 7-5, p. 7-3 note 1, page images);
    // a ][ / ][+'s 74LS259 is not cleared by RESET, and its warm path
    // (resetSoftSwitchesWarm) keeps them. AN2 is not decorative: on a custom
    // 8 KB character generator POM2 wires it to the ROM's A12, so a stale AN2
    // would render the second 4 KB font (`charRomBankOffset`). Same reason
    // they are in the snapshot trailer.
    an1 = false;   // (AN0, AN2 and AN3 are in `display`, cleared above)
    // reset_w keeps the latch, so the //c Plus ROM sees Esc held through
    // Ctrl-Reset ($FD82); power-on re-strobes a key held (Keyboard::powerOn).
    if (warm) keyboard_.cancelPaste(); else keyboard_.powerOn();
}

void Memory::clearRam()
{
    iicExpansionAwake_ = false;   // power-on: the 4c sleeps; Ctrl-Reset does not ([F], Memory.h)
    // Power-on also drops a No-Slot Clock transfer caught half-way, or the
    // next driver's recognition key is counted as DATA and committed as a time
    // set. The offset the user set is kept.
    // [B] DS1216E data sheet (Dallas 1992 Data Book p. 5-23, page image): power-up
    //     aborts an access, pointer back to bit 0, registers kept. [D] AppleWin
    //     (CNoSlotClock::Reset) resets it the same way.
    if (noSlotClock_) noSlotClock_->onReset();
    // Power-on RAM: `00 FF 00 FF…`. A deterministic stand-in — NOT what a
    // real machine holds, because no single pattern is (DEV § Power-on RAM
    // pattern has the reports).
    // [D] MAME `apple2.cpp:296-297` @ mame0289, from commit b24ab572 (2019),
    //     "AppleWin-like memory fill; fixes hang in Joust": never measured.
    // [B] Sather, UtA II p. 4-18 (page image): "much of RAM goes to a state of all zeroes".
    // [A] (by report) Real machines disagree: Nick Westgate's readings,
    //     AppleWin #206; "Hot Rod", comp.emulators.apple2, 2012-08-31, a //e from
    //     cold: 00 FF 00 FF..., even pages starting FF FF ($5500 = 00, $5600 = FF).
    // [A] (by report) It follows the DRAM chips: one //e showed large 00 / FF blocks
    //     with Micron 4264s, scattered values with Sharp 2164s (vcfed 78978, 2020).
    // [F] Any one machine's pattern. Settled by: a RAM dump taken before the
    //     cold start runs.
    // The Language Card is RAM too: a power-cycle refills it as well.
    auto fill00FF = [](auto& span, size_t bytes) {
        for (size_t i = 0; i < bytes; i += 2) {
            span[i]     = 0x00;
            if (i + 1 < bytes) span[i + 1] = 0xFF;
        }
    };
    fill00FF(mem,    0xC000);
    fill00FF(lcBank1, lcBank1.size());
    fill00FF(lcBank2, lcBank2.size());
    fill00FF(lcHigh,  lcHigh.size());
    // Aux unconditionally: a Memory is born in ][ mode (setIIEMode won't paint).
    fill00FF(aux,        aux.size());
    fill00FF(auxLcBank1, auxLcBank1.size());
    fill00FF(auxLcBank2, auxLcBank2.size());
    fill00FF(auxLcHigh,  auxLcHigh.size());
    if (iieMode) {
        // RamWorks III: refill every bank slot, back to bank 0 (MAME's
        // `device_reset` does only the latter).
        if (ramWorksBanks_ > 1) {
            fill00FF(ramWorksBacking_, ramWorksBacking_.size());
            ramWorksBank_ = 0;
            ramWorksAbsent_ = false;
        }
    }
}

void Memory::setIIEMode(bool on)
{
    iieMode = on;
    refreshReadFastFlags();
    syncSocketCpu();   // activeAccel reads iieMode
    iieMemMode = 0;
    {
        std::lock_guard<std::mutex> lk(stateMutex);
        display.altChar     = false;
        display.eightyStore = false;
        display.eightyCol   = false;
        display.dhgr        = false;
    }
    // Drop any RamWorks backing when leaving IIe (the card is aux-slot
    // only). Re-enabling IIe leaves the user setting to MainWindow.
    if (!on) {
        ramWorksBanks_ = 1;
        ramWorksBank_  = 0;
        ramWorksAbsent_ = false;
        ramWorksBacking_.clear();
        ramWorksBacking_.shrink_to_fit();
    }
}

// [D] MAME `a2eramworks3.cpp:108-115 @ mame0289 write_c07x`: bank index = data & 0x7F.
// One backing slot per bank (including bank 0). Swap is symmetric:
// snapshot visible → backing[prev], advance ramWorksBank_, load
// backing[curr] → visible. The visible buffers (`aux`, `auxLcBank1/2`,
// `auxLcHigh`) always reflect the active bank so the rest of Memory.cpp
// reads them directly without bank-aware indexing.
void Memory::ramWorksSwapToBank(uint8_t newBank)
{
    if (ramWorksBanks_ <= 1 || auxPort_) return;   // aux slot taken: setAuxSlotPort
    // A bank number with no chips behind it selects NOTHING: it is not an
    // alias of an installed bank.
    // [B] RamWorks III and RamWorks basic User's Manual v1.4.1 (Applied
    //     Engineering), ch. 6 Table 6-1: each bank number belongs to one
    //     block of chips ($00-$03 block A … $0C-$0F block D, $10-$17 the
    //     512K expander) and "the bank numbers are not necessarily linear"
    //     (ch. 7 p. 47). Its FindBanks routine (p. 47, page image) writes N /
    //     ~N from $7F DOWN, so it counts right with aliases as well as with
    //     absent banks: it does not settle which.
    // [F] So "absent, not an alias" is our reading of Table 6-1. The earlier
    //     board of US patent 4,601,018 (AE's, by report) aliases when it
    //     carries 64K chips: its decoder takes the low two register bits.
    // [D] AppleWin Memory.cpp:2553-2560 (MemSetPaging, $C071/$C073) @ d3c98bae: ignores the
    //     write (the previous bank stays selected). MAME a2eramworks3.cpp
    //     always has all 8 MB. Three emulators, three answers.
    // [F] What the absent bank READS: $FF here. On the patent's FIG. 5A (page
    //     image) the card's buffer still drives the bus, from data lines no
    //     chip drives, so the Apple's floating bus does not follow either. A write followed by a read under the SAME select
    //     reads back (the scratch below) — on the card it would not. A
    //     snapshot, a rewind frame or a session does not carry the scratch
    //     (a restore refills it with $FF), so that read-back does not survive
    //     a restore either (left as it is: both halves are this [F] guess).
    //     Settled by: reading an unpopulated bank on a
    //     real RamWorks III.
    // The installed banks are numbered as Table 6-1 numbers them
    // (ramWorksSlotForBank), 256K chips fitted: $00..count-1 for 256K / 512K / 1 MB, and for
    // the 3 MB card — the 1 MB board with a 2 Meg expander — $00-$17,
    // $30-$37, $50-$57, $70-$77, the "48 valid banks" of ch. 7; [B] the same in
    // AE's RamWorks 2 MEG Plus guide V1.1 pp. 3-4 (page image of p. 4).
    // $0400-$07FF is the selected bank's own. [B] US 4,601,018 col. 4 (page image,
    // an earlier design); [B] RamWorks III manual p. 45 (page image): bank 0, the 80-column text,
    // "must be active whenever the program updates the display screen"; [C] Bredon's RAM.DRV.
    // [E] AppleWin #1534: always bank 0. Settled by: STA $0400 under bank 1, read under 0.
    // The 8 MB tier is not Applied Engineering's: all 128 numbers, as MAME has them [D].
    // `ramWorksBank_` stays the BACKING index, 0..count-1 (snapshots, the
    // debugger's aux<n>).
    const int  slot = ramWorksSlotForBank(newBank);
    const bool nowAbsent = slot < 0;
    newBank = static_cast<uint8_t>(nowAbsent ? 0 : slot);
    if (!nowAbsent && !ramWorksAbsent_ && newBank == ramWorksBank_) return;
    if (nowAbsent && ramWorksAbsent_) return;   // one absent bank is as empty as another

    const size_t stride = kRamWorksBankStride;
    if (!ramWorksAbsent_) {
        // Leaving an installed bank: the visible arrays go back to its slot.
        uint8_t* prev = ramWorksBacking_.data()
                      + static_cast<size_t>(ramWorksBank_) * stride;
        std::memcpy(prev,             aux.data(),         0x10000);
        std::memcpy(prev + 0x10000,   auxLcBank1.data(),  0x1000);
        std::memcpy(prev + 0x11000,   auxLcBank2.data(),  0x1000);
        std::memcpy(prev + 0x12000,   auxLcHigh.data(),   0x2000);
    }
    ramWorksAbsent_ = nowAbsent;
    if (nowAbsent) {
        // Scratch: whatever is written here is dropped at the next select.
        std::fill(aux.begin(),        aux.end(),        0xFF);
        std::fill(auxLcBank1.begin(), auxLcBank1.end(), 0xFF);
        std::fill(auxLcBank2.begin(), auxLcBank2.end(), 0xFF);
        std::fill(auxLcHigh.begin(),  auxLcHigh.end(),  0xFF);
        return;
    }
    ramWorksBank_ = newBank;

    const uint8_t* curr = ramWorksBacking_.data()
                        + static_cast<size_t>(newBank) * stride;
    std::memcpy(aux.data(),        curr,             0x10000);
    std::memcpy(auxLcBank1.data(), curr + 0x10000,   0x1000);
    std::memcpy(auxLcBank2.data(), curr + 0x11000,   0x1000);
    std::memcpy(auxLcHigh.data(),  curr + 0x12000,   0x2000);
}


uint64_t Memory::accelNow() const   // the Zip's clock: the exact cycle of the access
{
    return cycleCounter + (cpu ? static_cast<uint64_t>(cpu->getCurrentInstructionCycles()) : 0);
}

void Memory::restoreMainRam(const uint8_t* data, size_t n)
{
    const size_t lim = (n < mem.size()) ? n : mem.size();
    for (size_t i = 0; i < lim; ++i) {
        // ramWritable(), not writable[]: an armed write watchpoint clears the
        // latter, and a restore would silently skip that byte.
        if (ramWritable(static_cast<uint16_t>(i))) mem[i] = data[i];
    }
}

uint8_t Memory::softSwitchAccess(uint16_t addr, bool isWrite, uint8_t writeVal)
{
    // Soft-switch byte is in $C000-$C07F. Many switches respond to either
    // a read OR a write (both edges work as toggles). The keyboard reads the
    // latch's lock-free mirror (Keyboard::latchMirror); no lock is taken here.
    // Keep it so: a tune toggles $C030 tens of thousands of times a second, and
    // an uncontended lock/unlock pair here costs ~5 % of a banner profile.
    const uint8_t low = static_cast<uint8_t>(addr & 0xFF);
    const uint8_t kbLatch =
        (low < 0x20) ? keyboard_.latchMirror() : uint8_t{0};

    // Keyboard latch + IIe paging soft switches at $C000-$C00F.
    //
    // READS of $C000-$C00F return the keyboard latch and never move a paging
    // switch; the //e's switches there are write only.
    // [B] //e: Sather UtA IIe p. 2-16 ("Any read access in the $C00X range can
    //     be used") and Table 2.1 p. 2-13 (W). ][ / ][+: Apple II Reference
    //     Manual (1979) Table 22 p. 79. Page images.
    // [A] (by report) an enhanced //e, a ][+ CLONE: SWITCHES photos, table in input_io_smoke_test.cpp.
    //
    // BUT $C00C/$C00D drive the Le Chat Mauve / Video-7 RGB FIFO data
    // line — and those cards sniff the bus regardless of read/write
    // direction. On a IIe the broadcast is folded into
    // `iieHandleSoftSwitch`; on a II+ we run the broadcast directly
    // here because there's no IIe handler to do it for us.
    if (low <= 0x0F) {
        if (!iieMode && (low == 0x0C || low == 0x0D)) {
            {
                std::lock_guard<std::mutex> lk(stateMutex);
                display.eightyCol = (low == 0x0D);
            }
            recordVideoEvent(VideoEventKind::EightyCol, low == 0x0D);
            slots.broadcastVideoSwitch(addr);
        }
        if (isWrite) {
            if (iieMode) iieHandleSoftSwitch(addr);
            return kbLatch;   // store: the return value is unused
        }
        // A READ of $C000-$C00F is the guest asking for a key, and that is
        // where a draining host paste hands its next byte over (Keyboard.h) —
        // never on the $C010 strobe clear, which a program may poll.
        return readKeyLatch();   // MemoryPaste.cpp: the line-at-a-time paste
    }
    // Keyboard strobe clear.
    //
    // II/II+: any access to $C010-$C01F clears it. [B] Apple II Reference
    // Manual (1979) Table 22 p. 79 (page image): "Clear Keyboard Strobe" spans
    // the row; there are no IIe status registers to shadow.
    // Nothing drives the data bus there, so the read is the video scanner's
    // byte: [A] (by report) a ][+ CLONE, SWITCHES photo (applefritter
    // "Help wanted testing softswitches", 2025-10-12); [D] MAME `apple2.cpp:343-353
    // @ mame0289`, AppleWin IORead_C01x (GH#1261).
    if (!iieMode && low >= 0x10 && low <= 0x1F) {
        if (keyboard_.repeatArmed()) keyboard_.serviceRepeat(videoNow());   // Keyboard.h
        clearKeyStrobe();
        return floatingBus();
    }
    // IIe: any WRITE in $C010-$C01F clears the strobe, a read only at $C010.
    // [B] Sather UtA IIe p. 2-16 (page image): "a read access to $C010 or a
    // write access to $C01X"; Table 7.1 p. 7-5. Reads of $C011-$C01F
    // are status-only and fall through to the handlers below.
    if (iieMode && isWrite && low >= 0x10 && low <= 0x1F) {
        // A repeat already due struck first: the store clears it (Keyboard.h).
        if (keyboard_.repeatArmed()) keyboard_.serviceRepeat(videoNow());
        clearKeyStrobe();
        return kbLatch & 0x7F;   // store: return value unused
    }
    // [B] Apple IIe Reference Manual, ch. 2, Keyboard: $C010 clears the
    // strobe and reports any-key-down in bit 7. The II/II+ path is above.
    if (low == 0x10) {
        if (keyboard_.repeatArmed()) keyboard_.serviceRepeat(videoNow());   // Keyboard.h
        return keyboard_.readStrobe(iieMode);
    }
    // //c mouse IOU overrides the IIe status aliases and paddle inputs.
    // Keyboard writes above retain their strobe-clear side effect.
    if (iicProfile_ && (low == 0x15 || low == 0x17 || (low >= 0x40 && low <= 0x6F))) {
        if (auto* mouse = slots.peripheral(4)) {
            uint8_t value; const uint8_t bus = low < 0x20 ? (kbLatch & 0x7F) : floatingBus();
            if (mouse->iicMouseAccess(low, isWrite, ioudis, bus, value)) return value;
        }   // No IOU mouse claimed it: X0/Y0 IRQ flags clear (MAME c000_iic_r), not RDCXROM/RDC3ROM.
        if (low == 0x15 || low == 0x17) return kbLatch & 0x7F;
    }
    // IIe Language Card status reads RDBNK2/RDLCRAM (only reachable in
    // iieMode: II+ $C01x is the strobe mirror handled above). The low 7 bits
    // carry the last key: source at iieReadStatus.
    if (low == 0x11 || low == 0x12) {
        const bool on = (low == 0x11) ? lcBank2Active : lcReadRam;
        uint8_t low7 = 0;
        if (iieMode) {
            low7 = keyboard_.lastKey7();
        }
        return static_cast<uint8_t>((on ? 0x80 : 0x00) | low7);
    }

    // IIe status reads. The "handled" flag is out of band because every
    // status byte `0x80 | last key` is legitimate: no value can be a sentinel.
    if (iieMode && low >= 0x13 && low <= 0x1F) {
        uint8_t s = 0;
        if (iieReadStatus(addr, s)) return s;
    }
    // VBL (vertical blank) strobe — IIe-only register. Scanline-accurate
    // Apple II frame: 262 (NTSC) or 312 (PAL) scanlines × 65 cycles. Visible
    // video = 0..191, VBL = 192..261 / 192..311. Bit 7 of $C019 reflects the active-video
    // state: HIGH during active, LOW during VBL ([B] Sather UtA IIe Table 2.1
    // p. 2-13 "READ KBD/VBL'", p. 7-3, page images). A II/II+ has no $C019, only
    // the strobe mirror. The iieMode gate keeps a II+ program probing $C019 (some ProDOS
    // detection routines) from seeing a scanline-derived value instead of that byte.
    //
    if (iieMode && low == 0x19) {
        uint8_t low7 = 0;
        {
            low7 = keyboard_.lastKey7();
        }
        // [B] Apple IIc Technical Note #9, Detecting VBL (Nov. 1990),
        // corrects the Technical Reference, 2nd ed.: bit 7 stays set
        // through repeated reads. Accessing $C070 or reading $C07E
        // acknowledges it. The IIe live beam status is handled below.
        if (iicProfile_) {
            // The latch as of the ACCESS cycle (vblintEdgeInFlight, MemoryVideoLog.cpp).
            const bool latched = vblIrqPending || vblintEdgeInFlight();
            return static_cast<uint8_t>((latched ? 0x80 : 0x00) | low7);
        }
        // IIe: live VBLBAR beam state ([D] MAME apple2e.cpp:2092-2093 @ mame0289),
        // OR m_transchar into the low 7 bits.
        constexpr uint64_t kCyclesPerScanline = 65;
        const uint64_t kScanlinesPerFrame =
            static_cast<uint64_t>(pom2VideoTiming(videoStandard_.load()).scanlinesPerFrame);
        constexpr uint64_t kVisibleScanlines  = 192;
        // Sample at the ACTUAL data-fetch cycle (the stamp of floatingBus()
        // and pushVideoEventLocked): cycleCounter only advances at the end of
        // the instruction, so alone it puts the beam up to 7 cycles early.
        // ONE cycle ahead (PHASE 0 read, counters advanced): [A] arekkusu42's
        // BEAMPOS, //e and //c (DEV § Beam-racing (mid-scanline soft switches); beamColForEvent).
        const uint64_t now = videoAccessCycle() + 1;
        // Beyond that one cycle, NO intra-line phase shift is applied, and
        // that is a measured conclusion rather than an omission.
        //
        // French Touch's MAD EFFECT (//e PAL + Mockingboard, GPLv3 sources
        // in disks_5.4/demo/madef/) syncs its whole frame off this edge and
        // its `Sources/main.a` says "DISPLAY detected from cycle #52 of last
        // line (#311) of VBL", which reads like a 13-cycle lead. But it does
        // not say where the demo's "cycle 0" sits on POM2's line, and replaying
        // the real disk falsified both readings: a +13 and a -12 lead each move
        // the demo's 192 lit-run starts further outside the visible window (-12
        // also breaks `pal_timing` / `vbl_smoke`, which want VBL from line
        // 192's first cycle). Over all 65 phases, the starts land wholly inside
        // the 40 columns for offsets 21..24 with NO shift here, within 1-4
        // cycles of `frameCycleToPos`'s 25. Pinned by `vbl_edge_phase`.
        const uint64_t scanline = (now / kCyclesPerScanline) % kScanlinesPerFrame;
        const bool nowActive = scanline < kVisibleScanlines;
        return static_cast<uint8_t>((nowActive ? 0x80 : 0x00) | low7);
    }

    // Annunciators AN0 ($C058/9), AN1 ($C05A/B), AN2 ($C05C/D). Each
    // pair toggles a dedicated output line on the game I/O connector
    // (MAME `apple2e.cpp:1965-1993 @ mame0289`). POM2's users: AN0 and AN1
    // select the Sirius Joyport's jack and axis (MemoryGamePort.cpp), AN0 a
    // card's claim on the monitor (Apple2Display::cardOwnsMonitor), AN2 the half
    // of a two-set character ROM. The IIe-specific note: MAME treats $C05A/B
    // as plain AN1 toggles on IIe — VBL IRQ masking lives on IIc/IIc+
    // only (`apple2e.cpp:1811-1830 @ mame0289` `lower_irq` is `m_isiic ||
    // m_isace500`); [B] Sather, UtA IIe Table 7.1: AN1. POM2 also keeps the
    // mask flag in IIe mode, AS AN OVERLAY on the AN1 state. No guest can
    // see it: latchVblEdge() drives the CPU line on a //c only.
    // //c-class with IOUDIS clear: $C058-$C05F are the IIc mouse/VBL
    // switches, NOT annunciators and NOT DHGR. [D] MAME apple2e.cpp do_io (:1802
    // @ mame0289; the `(m_isiic || m_isace500) && !m_ioudis` branch, :1811-1850):
    // 58/59 DisXY/EnbXY, 5A/5B DisVBL/EnVBL, 5C-5F X0/Y0 edge selects —
    // and it RETURNS without touching AN0-AN3 or an3_w (DHGR): the mouse
    // firmware's switch protocol must not flip the display.
    if (low >= 0x58 && low <= 0x5F && iicProfile_ && !ioudis) {
        latchVblEdgeInFlight();         // the edge first, with the mask it saw
        if (low == 0x5A) {              // DisVBL
            vblIrqMask = false;
            if (vblIrqPending) {
                vblIrqPending = false;
                if (cpu) cpu->setIrqLine(M6502::IRQ_SRC_VBL, false);
            }
        } else if (low == 0x5B) {       // EnVBL
            vblIrqMask = true;
        }
        // The native IOU owner handles XY and edge selects above. With
        // an explicit AppleWin HLE substitute there is no IOU consumer.
        return isWrite ? 0 : floatingBus();
    }

    if (low >= 0x58 && low <= 0x5D) {
        const bool on = (low & 1) != 0;
        switch ((low - 0x58) >> 1) {
            case 0: { std::lock_guard<std::mutex> lk(stateMutex); display.an0 = on; break; }
            case 1: an1 = on; break;
            case 2: {
                std::lock_guard<std::mutex> lk(stateMutex);
                display.an2 = on;
                pushVideoEventLocked(VideoEventKind::An2, on);
                break;
            }
        }
        if (iieMode && !iicProfile_ && (low == 0x5A || low == 0x5B)) {
            // POM2 overlay: $C05A/B also moves the VBL mask flag in IIe.
            // The interrupt is a //c feature and is never raised here; the
            // flag only travels in the snapshot.
            //
            // //c-class is EXCLUDED: there the mask is reachable only through
            // the IOU decode above, or a plain `LDA $C05B` at the reset default
            // (IOUDIS on) would arm an interrupt no handler takes, and `LDA
            // $C05A` acknowledge one the guest wants ([D] MAME apple2e.cpp:
            // 1808-1874 @ mame0289 splits the same way).
            if (low == 0x5A) {
                vblIrqMask = false;
                if (vblIrqPending) {
                    vblIrqPending = false;
                    if (cpu) cpu->setIrqLine(M6502::IRQ_SRC_VBL, false);
                }
            } else {
                vblIrqMask = true;
            }
        }
        // //c-class, IOUDIS on (off returned above): these six move DHIRES like
        // $C05E/$C05F, even = on, odd = off. DHIRES lives in the GLU, which gets
        // A0 and A3-A7, never A1/A2: [B] Apple //c schematic 050-0093-A sheet 4
        // (page image). [B] GLU fuse map 342-0243-A (JEDEC, ReactiveMicro): the
        // same, read or write; it carries the //c PLUS part name, so for a plain
        // //c the levels are inferred. Both Technical Reference editions say only
        // "reserved" (p. 355, © 1984, 1986; p. 463, © 1989; page images). [A] (by report)
        // $C05A does it on a plain //c: PDLTEST photo, iic_ioudis_dhgr_test.cpp.
        if (iicProfile_) setDhiresSwitch(low);
        // Annunciators don't drive the data bus: a READ returns the floating
        // bus (video scanner byte), like the paddle/catch-all paths below —
        // not a hard 0. RNG / copy-protection code samples these expecting
        // non-deterministic low bits.
        return isWrite ? 0 : floatingBus();
    }

    // $C040 utility strobe — [B] Sather, Understanding the Apple IIe p. 2-12
    // (page image): C040 STROBE' "goes low for one half of a microsecond when
    // $C04X is on the address bus". [B] The //c has none (IIc Technical Reference 2nd ed. p. 462, page image).
    // No POM2 peripheral consumes the strobe, but the address is UNDRIVEN,
    // so a read returns the floating bus like every other undriven $C0xx —
    // matching real hardware (a vapor-lock loop polling $C040 must see the
    // scanner byte, not a hard 0). Writes don't drive the bus.
    if (low == 0x40) return isWrite ? 0 : floatingBus();

    // RDVBLMSK ($C041) — //c-class ONLY: bit 7 = 1 when armed, bits 0-6 float.
    // [A] (by report) real //c, SWITCHES and PDLTEST photos (iic_ioudis_dhgr_test.cpp).
    // A plain //e floats there (MAME's `c000_r` has no case for it).
    // $C040/$C042/$C043 (RDXYMSK / RDX0EDGE / RDY0EDGE) are the
    // other three of MAME's quad. The native IOU intercepts them above;
    // with an explicit AppleWin HLE substitute they stay on the floating bus.
    if (low == 0x41 && !isWrite && iicProfile_) {
        return static_cast<uint8_t>((vblIrqMask ? 0x80 : 0x00) |
                                    (floatingBus() & 0x7F));
    }

    // Display soft switches. A READ flips the mode AND returns the floating bus
    // (video scanner byte): [B] Sather UtA IIe p. 5-40 (page image), $C05X;
    // [A] (by report) the SWITCHES photos, table in input_io_smoke_test.cpp.
    // DROL's cut-scene depends on this: it vapor-locks with
    //     LDX #$02 / LDA $C050 / CMP #$80 / BNE / DEX / BPL
    // (three consecutive scanner reads of $80) — a hard 0 here spins it
    // forever (the same hang LinApple had; AppleWin fixed it in 1.13.0 by
    // implementing the floating bus). NB: floatingBus() takes stateMutex,
    // so it is sampled outside the switch work's lock.
    //
    // The byte is sampled BEFORE the switch flips: the scanner fetches in
    // PHASE 1 and the MPU reads that motherboard byte, while the switch
    // only changes during the PHASE 0 access of the same cycle, so the
    // access that flips a mode returns the byte of the mode BEFORE it.
    // [A] Ryan Schmidt, real unenhanced //e (TomHarte/CLK#1204, 2023): in
    //     TEXT + HIRES, `LDX $C050` returns a text-page byte, the next
    //     `LDY $C050` an HGR byte.
    // [B] Sather, Understanding the Apple IIe p. 7-26: "the MPU will read
    //     the motherboard video data from PHASE 1 video scanning".
    // [D] MAME apple2e.cpp:2046 / apple2.cpp:405 @ mame0289 `read_floatingbus();
    //     // video side-effects latch after reading` (PR #14590, 67b96bf9). AppleWin
    //     Video.cpp reads it after NTSC_SetVideoMode: not followed.
    // Audit: docs/archive/parite-apple2video-2026-11-01.md, Rapport 2.
    // [C] Applesoft HGR/HGR2 ($F3E2/$F3D8) read these switches to
    // select the page, mixed/full screen, high resolution and graphics.
    if (low >= 0x50 && low <= 0x57) {
        const uint8_t bus = isWrite ? 0 : floatingBus();
        {
            std::lock_guard<std::mutex> lk(stateMutex);
            switch (low) {
                case 0x50: display.textMode  = false; break;
                case 0x51: display.textMode  = true;  break;
                case 0x52: display.mixedMode = false; break;
                case 0x53: display.mixedMode = true;  break;
                case 0x54: display.page2     = false; break;
                case 0x55: display.page2     = true;  break;
                case 0x56: display.hiRes     = false; break;
                case 0x57: display.hiRes     = true;  break;
            }
            switch (low) {
                case 0x50: pushVideoEventLocked(VideoEventKind::TextMode,  false); break;
                case 0x51: pushVideoEventLocked(VideoEventKind::TextMode,  true);  break;
                case 0x52: pushVideoEventLocked(VideoEventKind::MixedMode, false); break;
                case 0x53: pushVideoEventLocked(VideoEventKind::MixedMode, true);  break;
                case 0x54: pushVideoEventLocked(VideoEventKind::Page2,     false); break;
                case 0x55: pushVideoEventLocked(VideoEventKind::Page2,     true);  break;
                case 0x56: pushVideoEventLocked(VideoEventKind::HiRes,      false); break;
                case 0x57: pushVideoEventLocked(VideoEventKind::HiRes,      true);  break;
            }
            if (iieRebootTraceEnabled()) {
                static const char* dnames[8] = {
                    "TEXT=off(gfx)", "TEXT=on", "MIXED=off", "MIXED=on",
                    "PAGE2=off",     "PAGE2=on","HIRES=off(lo)","HIRES=on"
                };
                std::ostringstream oss;
                oss << std::hex << std::uppercase << std::setfill('0');
                oss << "display $" << std::setw(4) << static_cast<int>(addr)
                    << " " << dnames[low - 0x50]
                    << " text=" << display.textMode
                    << " mixed=" << display.mixedMode
                    << " page2=" << display.page2
                    << " hires=" << display.hiRes
                    << " cyc=" << std::dec << cycleCounter;
                pom2::log().warn("IIE", oss.str());
            }
        }
        return bus;
    }

    // AN3 annunciator ($C05E off / $C05F on). Used as the FIFO clock by
    // Le Chat Mauve — every $C05E→$C05F rising edge pushes the current
    // 80COL bit into the card's mode register.
    //
    // On a IIe the same two addresses are DHIRESON ($C05E) / DHIRESOFF
    // ($C05F): they enable / disable double hi-res mode. The polarity is
    // OPPOSITE the AN3 line (AN3 high ↔ DHGR off), so we track DHGR as a
    // separate bit instead of inverting at the read site. The Le Chat
    // Mauve hook below still fires on every access so its FIFO continues
    // to clock on a IIe with the card plugged.
    if (low == 0x5E || low == 0x5F) {
        setDhiresSwitch(low);
        return isWrite ? 0 : floatingBus();
    }

    // Speaker click — toggles on every access ($C030-$C03F all alias).
    // The audio path uses cycleCounter + the CPU's current-instruction
    // cycle progress for sub-instruction timestamps; without this every
    // toggle inside a frame collapses to one cycle and the audio aliases.
    if (low >= 0x30 && low <= 0x3F) {
        if (isWrite && (low & 0xFE) == 0x34) slots.broadcastVideoSwitchWrite(addr, writeVal);  // VidHD $C034/5 (AppleWin IOWrite_C03x)
        speakerToggles.fetch_add(1, std::memory_order_relaxed);
        if (speaker) {
            const uint64_t now = cycleCounter +
                (cpu ? static_cast<uint64_t>(cpu->getCurrentInstructionCycles()) : 0);
            speaker->setTransistorDrive(!isIIcClass());
            speaker->recordToggle(now);
        }
        // The speaker latch doesn't drive the bus — a READ clicks AND
        // returns the floating bus (same rule as $C040/$C05x).
        return isWrite ? 0 : floatingBus();
    }

    // Apple //c ROMBANK ($C020-$C02F): on every //c-class machine the
    // $C02x range toggles `IIcClassProfile::romBank_`. [B] by inference: IOU pin 7
    // RA14 is "derived from Cassette Out signal (CASSO)", IIc Tech. Ref. 2nd ed.
    // Table 11-11 p. 322 (page image), and all of $C02X is one CASSO toggle. Gating on
    // `isIIcClass` (not `hasAltBank_`) keeps 16 KB rev-255 //c users
    // out of the cassette-toggle path — the //c has no cassette port.
    // On 16 KB dumps the alt-firmware read paths stay inert because
    // `hasAltBank_` (`IIcClassProfile::hasAltRomBank()`) remains false, so the toggle is cosmetic but
    // MAME-faithful. The Apple IIc Tech Ref 2e lists the softswitch
    // at "$c02x" range, not just $C028. Both reads and writes trigger.
    if (low >= 0x20 && low <= 0x2F) {
        if (isWrite && (low == 0x21 || low == 0x22 || low == 0x29 || low == 0x2B)) slots.broadcastVideoSwitchWrite(addr, writeVal);  // VidHD (manual p. 6; AppleWin IOWrite_C02x)
        // //c-class: $C02x toggles ROMBANK — the profile flips its alt-
        // firmware bank and resets MIG state on the →bank-0 edge (MAME
        // `apple2e.cpp:1884-1911 @ mame0289`). On II/II+/IIe it's the cassette
        // OUTPUT toggle: the Monitor WRITE routine ($FECD) reaches
        // LDY $C020 at $FCE5, in WRBIT, to drive the head with 770 Hz / 1 kHz / 2 kHz square
        // waves encoding sync, ones and zeroes.
        // [B] Sixteen addresses, one toggle: Sather UtA IIe Table 2.1 p. 2-13,
        // Apple II Reference Manual (1979) Table 22 p. 79 ($C030 and $C040 too).
        // $C02x doesn't drive the data bus on any machine ([B] Sather p. 5-40; cassette OUT and
        // ROMBANK are toggles, not registers): a READ returns the floating
        // bus like $C040/$C050-$C05F above, not a hard 0 — RNG /
        // copy-protection entropy loops sample this range.
        if (iicProfile_ && iicProfile_->romBankToggle())
            return isWrite ? 0 : floatingBus();
        if (cassette) cassette->toggleOutput();
        return isWrite ? 0 : floatingBus();
    }

    // Cassette INPUT ($C060 only): bit-7 = sign of the audio comparator.
    // The Monitor's READ routine ($FEFD) tight-loops on $C060 measuring
    // sign-flip durations to recover bits from the tape. Note: $C061-$C067
    // are NOT cassette aliases on the II/II+ — they're the paddle buttons
    // and paddle inputs, handled below.
    // The low 7 bits float here too: [B] Sather UtA IIe p. 5-40 (page image),
    // "$C06X Serial inputs (D0-D6 only)".
    // $C060-$C06F are read-only (MAME apple2.cpp:640 @ mame0289 `.nopw()`, apple2e.cpp:2005-2006, 2038-2040 @ mame0289):
    // a store must not reach readTapeInput(), which starts an armed PLAY.
    // A VidHD latches the stores to $C068 and $C06E (its manual p. 6) — the motherboard ignores them.
    if (isWrite && low >= 0x60 && low <= 0x6F) { if (low == 0x68 || low == 0x6E) slots.broadcastVideoSwitchWrite(addr, writeVal); return 0; }
    if (low == 0x60) {
        // //c-class: no cassette port — $C060 is the keyboard's 80/40 switch,
        // bit 7 SET in the 40 position.
        // [B] Apple IIc Technical Reference, 1st ed. Table 4-1: "$C060
        //     40-column switch status on bit 7; 1 = 40-column display";
        //     2nd ed. Fig. 11-52: input I0 of the 74LS251 driving D7.
        // [B] 2nd ed.: "The Apple IIc Plus has no 80/40-column switch", and
        //     $C060 is "reserved" there — so bit 7 reads 0 on a //c Plus
        //     whatever the setting says ([B] Fig. 11-58 sheet 3 p. 414, page
        //     image: UF4 pin 4, input I0, is grounded; [D] MAME @ mame0289).
        // It must never reach the deck: a read there starts an armed PLAY.
        const bool forty = iic40ColSwitch_ && iicProfile_ && !iicProfile_->isIIcPlus();
        const uint8_t bit7 = iicProfile_ ? (forty ? uint8_t{0x80} : uint8_t{0})
            : cassette ? static_cast<uint8_t>(cassette->readTapeInput() & 0x80)
                       : uint8_t{0x80};   // no deck: high, as an enhanced //e and a ][+ clone read
                                      // it ([A] by report, SWITCHES photos). [F] They do not say what was
                                      // on the jack, and the input is a comparator with 1M
                                      // feedback ([B] 050-0054-A sheet 2): either may hold
        return static_cast<uint8_t>(bit7 | (floatingBus() & 0x7F));
    }

    // Cassette input + push-buttons + paddle inputs at $C060-$C067,
    // mirrored across $C068-$C06F ([B] Sather UtA IIe p. 7-5; Apple II
    // Reference Manual (1979) Table 22 p. 79, "repeat $C060-$C067") — $C068
    // reads the cassette comparator just like $C060. Real hardware ORs
    // the floating-bus byte into the low 7 bits (Beagle Bros and
    // demoscene RNGs depend on this). The IIgs STATEREG at $C068 stays
    // unexposed — POM2 is II/II+/IIe-class only.
    if (low >= 0x61 && low <= 0x6F) {
        const uint8_t mirrored = static_cast<uint8_t>(0x60 | (low & 0x07));
        const uint8_t bit7 = gamePortReadBit7(mirrored);
        return static_cast<uint8_t>(bit7 | (floatingBus() & 0x7F));
    }

    // Paddle-trigger reset ($C070-$C07F mirrored: [B] Sather UtA IIe Table 2.1
    // p. 2-13); the read returns floating bus ([B] p. 5-40; used as a poor
    // RNG seed by many games). The 558's one-shots are not retriggered
    // while they run — re-strobing during a count leaves that axis alone
    // (PaddleInputs::rearm, MAME apple2e.cpp:2019-2035 @ mame0289).
    //
    // RamWorks III (IIe aux-slot card) sniffs writes to $C071/3/5/7
    // on the same address window. [D] MAME `a2eramworks3.cpp:108-115 @ mame0289`
    // predicate `(offset & 0x9) == 1` over the low nibble selects
    // those four addresses; the data byte's low 7 bits (`data & 0x7F`,
    // line 113) is the new bank index. Bank switch and paddle reset
    // both fire on the same access — they share the bus, neither
    // shadows the other.
    if (low >= 0x70 && low <= 0x7F) {
        // An accelerator (TransWarp) lives entirely in this window: $C070
        // is its joystick-slowdown trigger, $C072 releases its ROM shadow
        // and $C074 is its speed register. $C074 is the one address it
        // takes OFF the bus — [D] MAME `transwarp.cpp:286-325 @ mame0289` returns there —
        // so a consumed access skips the paddle rearm and everything below
        // it. Null on any machine without one.
        if (SlotPeripheral* snoop = slots.busSnooper()) {
            if (snoop->busSnoop(addr, isWrite, isWrite ? writeVal : 0))
                return isWrite ? 0 : floatingBus();
        }
        paddles_.rearm(paddleNow(), videoAccessCycle(), [this](int axis) { return stockSincePaddleStrobe(axis); });
        // //c-class: ANY $C070-$C07F access acknowledges the VBL
        // interrupt: [B] IIc Technical Reference 2nd ed. p. 257 (page image),
        // "Read or write to $C07n also resets the VBL interrupt". Pairs
        // with the latched $C019 VBLINT read above: poll $C019, then
        // strobe $C070 to re-arm for the next frame (Tech Note #9).
        // NOT gated on vblIrqPending (nor is MAME's, apple2e.cpp:2008-2018
        // @ mame0289): a line asserted while the latch reads false (a restored
        // snapshot, a reset race) could never be acknowledged, and the //c
        // would spin in its IRQ vector.
        if (iicProfile_) {
            latchVblEdgeInFlight();     // an ack after the edge clears THAT flag
            vblIrqPending = false;
            if (cpu) cpu->setIrqLine(M6502::IRQ_SRC_VBL, false);
        }
        // [B] US patent 4,601,018 (15 Jul 1986), FIG. 5A (page image) and text:
        // the bank register loads on a $C07X write with A0 = 1 and A3 = 0,
        // $C071/3/5/7, an earlier design. [B] RamWorks III manual: $C073 (p. 45), and p. 47
        // needs $C076 ignored. [E] $C071/5/7 on that card too (AppleWin #1534). Settled by: write a bank there, read a marker.
        // [D] MAME a2eramworks3.cpp:108-115 @ mame0289, the same four.
        if (isWrite && iieMode && ramWorksBanks_ > 1
            && (low & 0x09) == 0x01) {
            ramWorksSwapToBank(static_cast<uint8_t>(writeVal & 0x7F));
        }
        // IOUDIS SET/CLR — [B] Apple IIc Technical Reference Manual (© 1984,
        // 1986) Table 5-8 p. 103 (page image): $C07E On, $C07F Off. [D] MAME
        // `apple2e.cpp:2621-2640` @ mame0289. //c-class only; a //e falls
        // through. Every even $C078-$C07E sets, every odd one clears ($C078/
        // $C079 are the mouse firmware's), writes only: [B] GLU fuse map
        // 342-0243-A (//c Plus part name). The paddle side effect still fires.
        // A Premium SoftCard in the aux slot decodes $C07E (PremiumSoftCard.h).
        if (isWrite && low == 0x7E && auxPort_ && iieMode && !iicProfile_)
            auxPort_->c07eWrite(writeVal);
        if (isWrite && iicProfile_ && low >= 0x78) ioudis = !(low & 1);
        // RDIOUDIS ($C078/A/C/E) and RDDHIRES ($C079/B/D/F): //c-class only,
        // bit 7 = state, bits 0-6 = floating bus. [B] GLU fuse map 342-0243-A (//c
        // Plus part name): MD7 is driven on ANY $C07x read, $C070-$C077 included
        // (even = 1, odd = GR, the IOU's graphics line). A //e has an IOU but no IOUDIS:
        // both addresses are the bare bus. [A] (by report) real unenhanced and
        // enhanced //e: AppleWin GH#636 (tomcw 2019-04-06, arekkusu42 2025-10-11).
        // [B] says OTHERWISE: IIe Technical Reference (1985) Table 2-10 p. 29
        // (page image) lists IOUDIS, RdIOUDIS and RdDHIRES; its note "resets VBLINT" is
        // the //c's. Sather UtA IIe Tables 2.1, 7.1 have none. [D] AppleWin @ d3c98bae answers $C07F.
        // POLARITY — RDIOUDIS bit 7 = 1 while IOUDIS is ON; RDDHIRES bit 7 = 1 while
        // double hi-res is OFF: [A] (by report) real //c, PDLTEST photo. The manual's tables print
        // RdIOUDis "(1 = off)" (every edition) and RdDHiRes "(1 = on)"
        // (before 1989): ERRATA — do not "fix" POM2 from them.
        // [C] //c ROM: the self-test (bank 1: ROM 0 $C4EF-$C53E, //c Plus $C4DF-$C52E,
        // tables $C82F-$C865) expects these senses ([B] Apple's listing, IIc Technical Reference
        // Manual, 1987, pp. 452 and 457, page images), and bank 0 $F3CB (`LDA
        // $C079 / EOR #$80`) reads DHIRES on as bit 7 clear.
        // [B] IIc Tech. Ref. (© 1984, 1986) Table B-6 p. 318 "Reserved if
        // IOUDis on ($C07E bit 7=1)" agrees; the 1989 Second Edition prints
        // RdDHiRes "(1=off)". Pages and quotes: iic_ioudis_dhgr_test.cpp.
        if (!isWrite && iicProfile_ && low >= 0x78 && (low & 1) == 0) {
            return static_cast<uint8_t>((ioudis ? 0x80 : 0x00) |
                                        (floatingBus() & 0x7F));
        }
        // RDDHIRES, polarity above.
        if (!isWrite && iicProfile_ && low >= 0x79 && (low & 1) == 1) {
            bool dh;
            {
                std::lock_guard<std::mutex> lk(stateMutex);
                dh = display.dhgr;
            }
            return static_cast<uint8_t>((dh ? 0x00 : 0x80) |
                                        (floatingBus() & 0x7F));
        }
        if (!isWrite && iicProfile_)      // $C070-$C077
            return static_cast<uint8_t>((!(low & 1) || graphicsLine() ? 0x80 : 0x00) |
                                        (floatingBus() & 0x7F));
        return isWrite ? 0 : floatingBus();
    }

    // Unknown soft switch: the bus floats (programs use it as a poor RNG).
    return isWrite ? 0 : floatingBus();
}

void Memory::iieHandleSoftSwitch(uint16_t addr)
{
    // $C000-$C00F: 80STORE / RAMRD / RAMWRT / INTCXROM / ALTZP / SLOTC3ROM
    // / 80COL / ALTCHAR, even = off, odd = on. [B] Sather UtA IIe Table 2.1 p. 2-13.
    const uint8_t low = static_cast<uint8_t>(addr & 0x0F);
    const bool   on  = (low & 1) != 0;
    uint16_t flag = 0;
    switch (low >> 1) {
        case 0: flag = MF_80STORE;   break;
        case 1: flag = MF_RAMRD;     break;
        case 2: flag = MF_RAMWRT;    break;
        case 3: flag = MF_INTCXROM;  break;
        case 4: flag = MF_ALTZP;     break;
        case 5: flag = MF_SLOTC3ROM; break;
        case 6: flag = MF_80COL;     break;
        case 7: flag = MF_ALTCHAR;   break;
    }
    if (on) iieMemMode |= flag;
    else    iieMemMode &= static_cast<uint16_t>(~flag);

    if (bankTrace_ && flag == MF_ALTZP) {
        std::fprintf(stderr, "[ALTZP] %s via $%04X  PC=$%04X cyc=%llu\n",
                     on ? "ON " : "OFF", static_cast<unsigned>(addr),
                     cpu ? static_cast<unsigned>(cpu->getProgramCounter()) : 0u,
                     static_cast<unsigned long long>(cycleCounter));
    }

    if (iieRebootTraceEnabled()) {
        static const char* names[8] = {
            "80STORE", "RAMRD", "RAMWRT", "INTCXROM",
            "ALTZP",   "SLOTC3ROM", "80COL",  "ALTCHAR"
        };
        std::ostringstream oss;
        oss << std::hex << std::uppercase << std::setfill('0');
        oss << "IIe paging $" << std::setw(4) << static_cast<int>(addr)
            << " " << names[low >> 1] << "=" << (on ? "ON" : "OFF")
            << " mode=" << std::setw(4) << static_cast<int>(iieMemMode)
            << " cyc=" << std::dec << cycleCounter;
        pom2::log().warn("IIE", oss.str());
    }

    // Mirror display-relevant bits into DisplayState so Apple2Display can
    // pick them up via its single getDisplayState() snapshot per frame.
    if (flag == MF_80STORE || flag == MF_80COL || flag == MF_ALTCHAR) {
        std::lock_guard<std::mutex> lk(stateMutex);
        display.eightyStore = (iieMemMode & MF_80STORE) != 0;
        display.eightyCol   = (iieMemMode & MF_80COL)   != 0;
        display.altChar     = (iieMemMode & MF_ALTCHAR) != 0;
        if (flag == MF_80COL)
            pushVideoEventLocked(VideoEventKind::EightyCol, on);
        if (flag == MF_80STORE)
            pushVideoEventLocked(VideoEventKind::EightyStore, on);
        if (flag == MF_ALTCHAR)
            pushVideoEventLocked(VideoEventKind::AltChar, on);
    }
    // Le Chat Mauve / Video-7 RGB FIFO: $C00C/D is its data bit, so the edge
    // goes to plugged video cards in IIe mode too. AN3 ($C05E/F), its clock,
    // takes a separate path (setDhiresSwitch).
    if (flag == MF_80COL) {
        slots.broadcastVideoSwitch(addr);
    }
}

bool Memory::iieReadStatus(uint16_t addr, uint8_t& out) const
{
    const uint8_t low = static_cast<uint8_t>(addr & 0xFF);
    DisplayState ds;
    {
        std::lock_guard<std::mutex> lk(stateMutex);
        ds = display;
    }
    // Bits 0-6 of $C011-$C01F are the last key. [B] Sather UtA IIe p. 7-3 (page
    // image): a read of $C000-$C01F "fetches an 8-bit word with keyboard ASCII
    // in the lower 7 bits"; p. 5-29 (KBD'). [A] (by report) the enhanced //e
    // of the SWITCHES photo (input_io_smoke_test.cpp): $38 or $B8 throughout.
    uint8_t transchar = 0;
    {
        transchar = keyboard_.lastKey7();
    }
    auto bit = [transchar](bool on) -> uint8_t {
        return static_cast<uint8_t>((on ? 0x80 : 0x00) | transchar);
    };
    switch (low) {
        case 0x13: out = bit((iieMemMode & MF_RAMRD)     != 0); return true; // RDRAMRD
        case 0x14: out = bit((iieMemMode & MF_RAMWRT)    != 0); return true; // RDRAMWRT
        case 0x15: out = bit((iieMemMode & MF_INTCXROM)  != 0); return true; // RDCXROM
        case 0x16: out = bit((iieMemMode & MF_ALTZP)     != 0); return true; // RDALTZP
        case 0x17: out = bit((iieMemMode & MF_SLOTC3ROM) != 0); return true; // RDC3ROM
        case 0x18: out = bit((iieMemMode & MF_80STORE)   != 0); return true; // RD80STORE
        case 0x1A: out = bit(ds.textMode);                      return true; // RDTEXT
        case 0x1B: out = bit(ds.mixedMode);                     return true; // RDMIXED
        case 0x1C: out = bit(ds.page2);                         return true; // RDPAGE2
        case 0x1D: out = bit(ds.hiRes);                         return true; // RDHIRES
        case 0x1E: out = bit((iieMemMode & MF_ALTCHAR)   != 0); return true; // RDALTCHAR
        case 0x1F: out = bit((iieMemMode & MF_80COL)     != 0); return true; // RD80COL
    }
    return false;  // not a status read ($C019 VBL etc.) — caller continues
}

uint8_t Memory::iieMemRead(uint16_t addr)
{
    // Routing rules and the mutex rationale both live on iieReadFromAux()
    // in the header — it is the single definition of the aux/main decision,
    // shared with memRead()'s inline fast path.
    const bool fromAux = iieReadFromAux(addr);
    if (fromAux && auxPort_) {                     // the aux-slot card's turn
        uint8_t s;
        if (addr == 0x2000 && (iieMemMode & MF_RAMRD) && auxPort_->answersStatus(s))
            return s;
        if (auxFlip_) return auxPhysical(static_cast<uint16_t>(addr ^ 0x8000));
    }
    const uint8_t v = fromAux ? aux[addr] : mem[addr];
    if (bankTrace_) checkBankRead(addr, fromAux, v);
    return v;
}

void Memory::iieMemWrite(uint16_t addr, uint8_t value)
{
    const bool toAux = iieWriteToAux(addr);
    if (toAux && auxFlip_) auxPhysical(static_cast<uint16_t>(addr ^ 0x8000)) = value;
    else if (toAux) aux[addr] = value;
    else       mem[addr] = value;
    if (bankTrace_) {
        noteBankWrite(addr, toAux, value);
        // Trace writes to the $0080-$00AB zero-page trampoline region (the
        // routine the Nox freeze jumps to) — shows which bank (main/aux) the
        // game copies it into vs the ALTZP state when later executed.
        if (addr >= 0x0080 && addr <= 0x00AB)
            std::fprintf(stderr,
                "[ZP] W $%04X=%02X -> %s (ALTZP=%d) cyc=%llu\n",
                addr, value, toAux ? "AUX" : "MAIN",
                (iieMemMode & MF_ALTZP) ? 1 : 0,
                static_cast<unsigned long long>(cycleCounter));
    }
}

uint64_t Memory::accessCycle() const
{
    return cycleCounter +
        (cpu ? static_cast<uint64_t>(cpu->getCurrentInstructionCycles()) : 0);
}

uint8_t Memory::floatingBus() const
{
    // CPU read path: the data fetch happens at the in-flight instruction's
    // access cycle (last cycle for LDA/CMP/BIT $C0xx), so sample the scanner
    // there — consistent with pushVideoEventLocked's timestamp.
    return floatingBus(videoAccessCycle());
}

uint8_t Memory::floatingBus(uint64_t absCycle) const
{
    // [D] MAME `apple2video.cpp:128-198 @ mame0289 scanner_address`, vs Sather's maps.
    // Input: h_clock [0..64] (active video from 25), v_clock [0..261] NTSC /
    // [0..311] PAL (active video from 0). Output: 16-bit DRAM address the video
    // scanner is currently fetching. Used by reads of unimplemented
    // soft switches ($C040, $C050-$C05F mirrors during VBL, $C019 in
    // II/II+, etc.) which let the floating bus byte through. Software
    // using this as an RNG seed (Beagle Bros copy protection, some
    // demos) needs bit-exact replication of the scanner counter.
    //
    // Do not replace it with a text/HGR row-interleave formula: that gives the
    // same byte in active video but diverges during HBL (the `addend0=0x0D
    // + h-carries` sum, and the $1000 that only a ][ adds there) and on page-2
    // HGR (another base).
    // The line count follows the video standard: under PAL a vapor-lock must
    // recur every 20280 cycles, or French Touch / DIX lose their frame sync.
    constexpr uint64_t kCyclesPerLine  = 65;
    const uint64_t kLinesPerFrame =
        static_cast<uint64_t>(pom2VideoTiming(videoStandard_.load()).scanlinesPerFrame);
    const uint64_t kCyclesPerFrame = kCyclesPerLine * kLinesPerFrame;

    const uint64_t cyc     = absCycle % kCyclesPerFrame;
    const int      v_clock = static_cast<int>(cyc / kCyclesPerLine);  // 0..311
    const int      h_clock = static_cast<int>(cyc % kCyclesPerLine);  // 0..64

    DisplayState ds;
    {
        std::lock_guard<std::mutex> lk(stateMutex);
        ds = display;
    }
    int Hires = (ds.hiRes && !ds.textMode) ? 1 : 0;
    const int Mixed = ds.mixedMode ? 1 : 0;
    // The video scanner honours PAGE2 only when 80STORE is off. With
    // 80STORE on, PAGE2 redirects aux-bank selection rather than the
    // displayed page, so the scanner — and therefore the floating bus —
    // always reads page 1. [D] MAME apple2video.cpp:411 @ mame0289 use_page_2() =
    // m_page2 && !m_80store; [B] Sather IIe p. 5-11 (page image): A13/A14 equivalences.
    // Uses iieMemMode, as iieMemRead does, so II/II+ (no 80STORE bit) are unaffected.
    const int Page2 = (ds.page2 && !(iieMemMode & MF_80STORE)) ? 1 : 0;

    // Two 0-states ([0, 0..63]). [B] Sather, Understanding the Apple IIe p. 3-13
    // (page image): "The 65 states of the horizontal counter are 0000000 and
    // 1000000 through 1111111".
    const int h_state = h_clock - (h_clock > 0);
    const int h_0 = (h_state >> 0) & 1;
    const int h_1 = (h_state >> 1) & 1;
    const int h_2 = (h_state >> 2) & 1;
    const int h_3 = (h_state >> 3) & 1;
    const int h_4 = (h_state >> 4) & 1;
    const int h_5 = (h_state >> 5) & 1;

    // MAME `apple2video.cpp:145 @ mame0289`: V[543210CBA] = 100000000 = 256+v.
    // On overflow POM2 subtracts the frame's line count (262 NTSC / 312 PAL).
    // [B] Sather, Understanding the Apple IIe p. 3-17 (page image): the 50 Hz
    // IOU "presets on overflow to 011001000 instead of 011111010", 312 states.
    int v_state = 256 + v_clock;
    if (v_clock >= 256) v_state -= static_cast<int>(kLinesPerFrame);
    const int v_A = (v_state >> 0) & 1;
    const int v_B = (v_state >> 1) & 1;
    const int v_C = (v_state >> 2) & 1;
    const int v_0 = (v_state >> 3) & 1;
    const int v_1 = (v_state >> 4) & 1;
    const int v_2 = (v_state >> 5) & 1;
    const int v_3 = (v_state >> 6) & 1;
    const int v_4 = (v_state >> 7) & 1;

    // Mixed-mode bottom 4 text rows: HGR off when Mixed && v_4 && v_2.
    if (Hires && Mixed && v_4 && v_2) Hires = 0;

    const int addend0 = 0x0D;
    const int addend1 = (h_5 << 2) | (h_4 << 1) | (h_3 << 0);
    const int addend2 = (v_4 << 3) | (v_3 << 2) | (v_4 << 1) | (v_3 << 0);
    const int sum     = (addend0 + addend1 + addend2) & 0x0F;

    uint16_t address = 0;
    address |= static_cast<uint16_t>(h_0 << 0);
    address |= static_cast<uint16_t>(h_1 << 1);
    address |= static_cast<uint16_t>(h_2 << 2);
    address |= static_cast<uint16_t>(sum << 3);
    address |= static_cast<uint16_t>(v_0 << 7);
    address |= static_cast<uint16_t>(v_1 << 8);
    address |= static_cast<uint16_t>(v_2 << 9);
    if (Hires) {
        address |= static_cast<uint16_t>(v_A << 10);
        address |= static_cast<uint16_t>(v_B << 11);
        address |= static_cast<uint16_t>(v_C << 12);
        address |= static_cast<uint16_t>(Page2 ? 0x4000 : 0x2000);
    } else {
        // Text base, +$1000 during HBL on the ][/][+ only: [B] Sather, UtA II p. 5-11
        // (page image), "HBL is equivalent to A12 in TEXT/LORES mode"; none on the //e
        // (UtA IIe p. 5-10, page image). [D] MAME apple2video.cpp:128-198 @ mame0289 agrees.
        address |= static_cast<uint16_t>(Page2 ? 0x0800 : 0x0400);
        if (!iieMode && h_clock < 25) {
            address |= 0x1000;
        }
    }
    return mem[address];   // main RAM only, 80 columns too: [A] (by report) MAME PR #15247, tested
}

std::string Memory::recentIoReadSummary() const
{
    const uint32_t n = (ioReadRingPos_ < kIoReadRing) ? ioReadRingPos_ : kIoReadRing;
    if (n == 0) return "(none captured)";
    uint16_t addrs[kIoReadRing];
    int      cnts [kIoReadRing];
    int t = 0;
    for (uint32_t i = 0; i < n; ++i) {
        const uint16_t a = ioReadRing_[(ioReadRingPos_ - 1 - i) % kIoReadRing];
        int j = 0;
        for (; j < t; ++j) if (addrs[j] == a) { ++cnts[j]; break; }
        if (j == t) { addrs[t] = a; cnts[t] = 1; ++t; }
    }
    // Sort distinct addresses by descending count (t is tiny).
    for (int i = 0; i < t; ++i)
        for (int j = i + 1; j < t; ++j)
            if (cnts[j] > cnts[i]) {
                int ct = cnts[i]; cnts[i] = cnts[j]; cnts[j] = ct;
                uint16_t at = addrs[i]; addrs[i] = addrs[j]; addrs[j] = at;
            }
    auto label = [](uint16_t a) -> const char* {
        switch (a) {
            case 0xC000: return "KBD";
            case 0xC010: return "KBDSTRB";
            case 0xC011: case 0xC012: return "LCSTATE";
            case 0xC019: return "RDVBL";
            case 0xC01F: return "RD80COL";
            case 0xC061: return "PB0/OpenApple";
            case 0xC062: return "PB1/SolidApple";
            case 0xC064: case 0xC065: return "PADDLE";
            default: break;
        }
        if (a >= 0xC0E0 && a <= 0xC0EF) return "DISKII/IWM";
        if (a >= 0xC0D0 && a <= 0xC0DF) return "HDV(slot5)";
        return "";
    };
    std::string out;
    const int show = (t < 8) ? t : 8;
    char buf[24];
    for (int i = 0; i < show; ++i) {
        if (i) out += "  ";
        std::snprintf(buf, sizeof(buf), "$%04X", addrs[i]);
        out += buf;
        const char* lab = label(addrs[i]);
        if (*lab) { out += '('; out += lab; out += ')'; }
        std::snprintf(buf, sizeof(buf), "x%d", cnts[i]);
        out += buf;
    }
    return out;
}

// The slow half of the bus read. memRead() in the header decides the two hot
// cases inline (main RAM below $C000, ROM at $D000+) and calls this for
// everything else — and for EVERYTHING while a read watchpoint is armed
// (`readDivert_`), which is the only time the test below can succeed. The
// report happens after the read so the hit carries the value the bus saw.
uint8_t Memory::memReadSlow(uint16_t addr)
{
    const bool diverted = readDivert_;   // ONE inlined body (PERFORMANCE § 8.5)
    const auto bank = diverted ? divertedReadBank(addr) : pom2::DebugBank{};   // before: a read may page
    const bool patched = addr >= 0xC100 && !romPatches_.empty();
    const auto source = patched ? debugBank(addr) : pom2::DebugBank{};
    uint8_t v = memReadSlowBody(addr);
    if (patched) v = patchedRomByte(addr, source, v);
    if (diverted) noteDivertedRead(addr, v, bank);   // read watches + heatmap, MemoryWatch.cpp
    return v;
}
inline uint8_t Memory::memReadSlowBody(uint16_t addr)
{
    // Flat test RAM, or a card CPU's own bus. → Memory.h ForeignBus
    if (flatBus_ && flatMap()) return foreignBus_ ? foreignBus_->read(addr) : mem[addr];

    if (addr < 0xC000) {
        return iieMode ? iieMemRead(addr) : mem[addr];
    }
    if (addr >= 0xD000) {
        uint8_t v = languageCardRead(addr);
        // Dallas DS1216E "SmartWatch" on Apple II / II+ ONLY. AppleWin
        // parity (Memory.cpp:1089 IO_F8xx @ d3c98bae — "NSC for Apple II/II+, GH#827"):
        // II/II+ have no internal slot-3/8 ROM, so the chip sits under
        // the Monitor ROM at $F800 instead. //e / //c-class hook the
        // NSC inside the INTCXROM/SLOTC3ROM branches at $C300 + $C800 (where
        // the ProDOS No-Slot Clock drivers scan; ProDOS 8 has none built in).
        // Gate on !iieMode + ROM-mapped + INH released. NOT AppleWin's `!SW_HIGHRAM &&
        // !SW_WRITERAM`: MF_WRITERAM is the LC's write-enable, set at
        // reset, so AppleWin's clock is off after every reset until an even
        // $C08x access; the ROM socket's chip-select does not depend on the
        // LC's write-enable, and POM2 deliberately does not follow it.
        if (noSlotClock_ && !iieMode && addr >= 0xF800 && !lcReadRam && !inhRead_) {
            v = noSlotClock_->interceptRead(addr, v);
        }
        return v;
    }

    if (slots.busSnooper()) noteSlowBusCycle();   // a TransWarp's 1 MHz cycle
    // Diagnostic: $C000-$C0FF reads, for the hang detector.
    if (addr <= 0xC0FF) noteIoRead(addr);

    // //c-class: any $C0xx access outside slot 5's device select closes the
    // punched card's $C800 window (why: the $C800-$CFFF punch below).
    if (iicCardWindow_ && addr <= 0xC0FF &&
        (addr < 0xC0D0 || addr > 0xC0DF))
        iicCardWindow_ = false;

    // $C000-$C07F — built-in I/O page (keyboard, speaker, cassette,
    // display soft switches, paddles).
    if (addr <= 0xC0FF) if (auto* a = activeAccel()) {   // Zip Chip (ZipChip.h)
        uint8_t v; if (accelRead(*a, addr, v)) return v;   // MemoryGamePort.cpp
    }
    if (addr <= 0xC07F) return softSwitchAccess(addr, /*isWrite=*/false, 0);

    // $C080-$C0FF — slot device-select (16 bytes per slot, slot N at
    // $C080+N*16; slot 0 = language card, slots 1-7 = expansion cards).
    if (addr <= 0xC08F) return languageCardSwitchAccess(addr, /*isWrite=*/false);
    // //c (32 KB ROM rev 0/3/4) and //c+ on-board IWM: $C0E0-$C0EF.
    // MAME wires `A2BUS_IWM` at sl6 for both `apple2c_iwm` (apple2c0,
    // UniDisk 3.5) and `apple2c_mem` (apple2c3/c4, Memory Expansion)
    // — see [D] `apple2e.cpp:5333-5355` @ mame0289. The original 16 KB
    // //c (rev 255) is the **only** //c-class that uses A2BUS_DISKIING
    // (`apple2e.cpp:5294` @ mame0289). POM2 does NOT follow MAME here:
    // on a plain 32 KB //c these switches go to IIcExternalSmartPort's
    // own register tracker (the rear SmartPort bus, only while a unit
    // holds media) and otherwise fall through to the slot-6 DiskIICard,
    // whose LSS answers every 5.25" access; on the //c+ the shared IWM is
    // ticked, but its byte is returned only while the hub routes to a
    // 3.5" Sony or the rear bus claims the access
    // (IIcClassProfile::ioReadIWM; DEV § //c on-board IWM vs the slot-6
    // Disk II). The gate here is `iicProfile_`; the profile narrows it to
    // `hasAltBank_` (32 KB dumps) and `isPlus_` (MAME's
    // `apple2c0`/`c3`/`c4`/`apple2cp`, `apple2e.cpp:6396-6411` @ mame0289).
    if (addr >= 0xC0E0 && addr <= 0xC0EF && iicProfile_) {
        uint8_t v;
        // At the access's own bus cycle, as the Disk II takes it: the
        // instruction start sampled 3-6 cycles (1.5-3 Sony cells) early.
        if (iicProfile_->ioReadIWM(addr, accessCycle(), v)) {
            // Not the Disk II's while the hub routes to a 3.5" (= ioWriteIWM).
            if (!iicProfile_->servesExternalSmartPort() && !iicProfile_->iwmRoutedTo35())
                (void)slots.deviceSelectRead(addr);
            return pom2::IWMDevice::drivesBus(addr & 0xF) ? v : floatingBus();   // A0 = /READ
        }
        // Shadow mode (or no IWM/media): IWM state advanced, but the
        // byte returned to the CPU comes from the slot-6 DiskIICard LSS.
    }
    // Le Chat Mauve Eve switches, $C0B0-$C0BF — slot 3's window, forwarded
    // to the card only while slot 3 is free (Memory.h, chatMauveBlockedBySlot3).
    if (addr >= 0xC0B0 && addr <= 0xC0BF && !chatMauveBlockedBySlot3())
        slots.broadcastVideoSwitch(addr);
    // //c-class: the two 6551 ACIAs ($C098-$C09F printer port, $C0A8-$C0AF
    // modem port) are soldered to the motherboard, not cards ([B] Apple IIc Technical Reference,
    // 2nd ed., ch. 11) — MAME's apple2c config instantiates both unconditionally. When the slot-1/2
    // SSC that models them is missing (a hand-built bench, a profile whose
    // card failed to plug) the read must still come from an ACIA, never the
    // floating bus: the //c ROM polls both status registers on EVERY IRQ,
    // and a video byte with bit 7 set reads as a serial interrupt, so the
    // ROM swallows it and the mouse VBL never reaches the program. An idle
    // 6551 reads TDRE, no IRQ, DCD active on its pull-up and DSR inactive on
    // port 1 only ($50, $10; source: SuperSerialCard::inputLinesLocked), every
    // other register $00. A0-A1 decode only: $C0nC-$C0nF mirror $C0n8-$C0nB.
    if (iicProfile_ && (addr & 0x08) &&
        ((addr & 0xFFF0) == 0xC090 || (addr & 0xFFF0) == 0xC0A0) &&
        !slots.isPlugged((addr >> 4) & 0x07))
        return (addr & 0x03) != 0x01 ? uint8_t{0x00} : (addr & 0x20) ? uint8_t{0x10} : uint8_t{0x50};
    if (addr <= 0xC0FF) return slots.deviceSelectRead(addr);

    // $C100-$CFFF — slot ROM dispatch.
    //
    // II+: $C100-$C7FF goes to slot bus, $C800-$CFFF is the shared expansion
    // window owned by the most-recently-selected slot.
    //
    // IIe: INTCXROM=on swallows the entire $C100-$CFFF range into the
    // motherboard internal I/O ROM. Even when INTCXROM=off, $C300-$C3FF
    // is owned by the internal ROM unless SLOTC3ROM=on (so PR#3 reads
    // the IIe 80-col firmware out of the box).
    //
    if (iieMode) {
        // //c-class (isIIcClass): no physical slots — internal ROM is
        // always mapped at $C100-$CFFF regardless of INTCXROM. [D] MAME
        // `apple2e.cpp:1606-1640 @ mame0289` (`update_slotrom_banks`) ORs `m_isiic`
        // into every internal-ROM gate; $C006/$C007 still move the bit, with no
        // effect on what executes from $CnXX ([B] IIc Technical Reference 2nd ed.
        // p. 461, page image: both "reserved"). The //c reset routine at $FA62 soon does
        // `JSR $CE4D` ([C] 3420033a.256 $FA69; ROM 255: `JSR $C41C`) — without this override
        // those addresses would fall through to the slot bus and the //c never
        // boots. Gate on the class, not the alt bank: 16 KB rev-255 needs it.
        if ((iieMemMode & MF_INTCXROM) ||
            (iicProfile_ && iicProfile_->forcesIntCxRom())) {
            if (addr == 0xCFFF) {
                intC8Rom = false;
                if (!(iieMemMode & MF_INTCXROM)) slots.deactivateExpansion();   // see memWrite's $CFFF
            }
            // INTC8ROM latches on ANY $C3xx access while SLOTC3ROM=off —
            // INTCXROM state does not gate it ([B] UTAIIe 5-28; [D] MAME
            // `apple2e.cpp` `c300_int_r`: the $C300 page of the
            // INTCXROM-on view still runs c300_int_r, whose only
            // condition is `!m_slotc3rom`). Missing this: read $C3xx
            // with INTCXROM on, drop INTCXROM, then JMP into
            // $C800-$CFFF — must still see internal ROM, not slot bus.
            if (addr >= 0xC300 && addr <= 0xC3FF &&
                !(iieMemMode & MF_SLOTC3ROM)) {
                intC8Rom = true;
            }
            // //c-class override: //c+ MIG windows ($CC00/$CE00 in bank 1)
            // or alt-firmware bank-1 bytes (plain //c rev-0/3/4 + //c+
            // outside the MIG windows). Bank 0 — and plain //e INTCXROM —
            // fall through to internalIORom. See IIcClassProfile.
            // The CPU-socket Mockingboard 4c comes first, in either ROM bank
            // ([D] MAME apple2e.cpp:3045-3072 @ mame0289 tests m_mockingboard4c first),
            // and only once a write woke it: awake from power-on it would hide the
            // ROM 0 mouse firmware and the //c never says "Check Disk Drive".
            if (iicExpansionAwake_ && addr >= 0xC100 && addr <= 0xC7FF)
                if (SlotPeripheral* p = slots.peripheralForIicRomPage((addr >> 8) & 7))
                    return p->slotRomRead(static_cast<uint8_t>(addr & 0xFF));
            uint8_t out;
            if (iicProfile_ && iicProfile_->internalRomRead(addr, floatingBus(), out))
                return out;
            // Bank-0 slot-ROM punch through INTCXROM via exposesIicOnboardRom.
            // Bank 1 is handled above; device-select I/O remains on the bus.
            //
            //   sl5 SmartPort: host-served stub, armed by bootFromSlot only.
            //   sl4 AppleWin HLE mouse (its EPROM at $C400 reaches its PIA
            //     at $C0C0); the native IIcMouse exposes no card ROM. Unarmed.
            if (iicProfile_ && addr >= 0xC100 && addr <= 0xC7FF) {
                const int slot = (addr >> 8) & 0x07;
                const bool armOk = (slot != 5) ||
                    (iicSmartPortArmed_ && !iicProfile_->servesExternalSmartPort());
                if (armOk) {
                    if (SlotPeripheral* p = slots.peripheral(slot);
                        p && p->exposesIicOnboardRom()) {
                        // Execution enters the card: its $C800 bank becomes
                        // visible again (see iicCardWindow_).
                        if (slot == 5) iicCardWindow_ = true;
                        return slots.slotRomRead(addr);
                    }
                }
            }
            // //c-class $C800-$CFFF: the punched card's EXPANSION bank. The
            // $C500 stub's driver jumps to $CD00/$CE00 (the real Liron does
            // LDA $CFFF + JMP $CBE1, [C] liron.rom $C51B); without this the
            // //c runs its internal ROM as the SmartPort handler and the HDV
            // boot loops, block 0 never read.
            // The fine guard is iicCardWindow_: on a real //c this region is
            // ALWAYS internal (the reset does JSR $CE4D without touching
            // $C3xx), so the SlotBus owner is not enough — after a driver call
            // it stays slot 5 and the monitor's JSR $CE0A ([C] $FB4F) would run
            // the card bank. The window opens only on a fetch in the stub's
            // $C5xx page and closes on the first $C0xx access outside the
            // slot's device select (the firmware hits soft switches all the
            // time, the stub never). intC8Rom also guards the 80-col firmware.
            if (iicProfile_ && addr >= 0xC800 && addr <= 0xCFFE &&
                !intC8Rom && iicSmartPortArmed_ && iicCardWindow_ &&
                slots.getActiveExpansionSlot() == 5) {
                if (SlotPeripheral* p = slots.peripheral(5);
                    p && p->exposesIicOnboardRom())
                    return slots.expansionRomRead(addr);
            }
            uint8_t romVal = internalIORom[addr - 0xC000];
            // Dallas DS1216E "No-Slot Clock" — AppleWin parity. On //e / //c-class
            // (INTCXROM forced or SLOTC3ROM off) the NSC sits under the internal ROM
            // at $C300-$C3FF and the expansion ROM page at $C800-$C8FF, where the
            // ProDOS NSC drivers (SMT's NS.CLOCK.SYSTEM, a2stuff's rework) walk the
            // magic key, not $F800; ProDOS 8 has none of its own. [D] AppleWin Memory.cpp
            // :903-909 @ d3c98bae IsPotentialNoSlotClockAccess (its "UAIIe:5-28", page image, says nothing of a clock).
            if (noSlotClock_ &&
                ((addr >= 0xC300 && addr <= 0xC3FF) ||
                 (addr >= 0xC800 && addr <= 0xC8FF))) {
                romVal = noSlotClock_->interceptRead(addr, romVal);
            }
            return romVal;
        }
        // $C300-$C3FF with SLOTC3ROM=off: return internal 80-col
        // firmware AND auto-enable `intC8Rom` so the firmware's
        // continuation in $C800-$CFFF (JMP $C803/$C87C/$C9B4/...) reads
        // internal ROM instead of slot bus. [B] UTAIIe p. 5-28 (page image); [D] MAME
        // `apple2e.cpp:3010-3018 @ mame0289`: `m_intc8rom = true; update_slotrom_banks()`.
        if (addr >= 0xC300 && addr <= 0xC3FF &&
            !(iieMemMode & MF_SLOTC3ROM)) {
            if (iieRebootTraceEnabled() && !intC8Rom) {
                const uint16_t rpc = cpu ? cpu->getProgramCounter() : 0;
                std::ostringstream oss;
                oss << std::hex << std::uppercase << std::setfill('0');
                oss << "auto-INTCXROM flip via read $" << std::setw(4)
                    << static_cast<int>(addr) << " intC8Rom=true pc=$"
                    << std::setw(4) << static_cast<int>(rpc)
                    << " cyc=" << std::dec << cycleCounter;
                pom2::log().warn("IIE", oss.str());
            }
            intC8Rom = true;
            uint8_t out;
            if (iicProfile_ && iicProfile_->internalRomRead(addr, floatingBus(), out))
                return out;
            uint8_t romVal = internalIORom[addr - 0xC000];
            // NSC at $C300 with SLOTC3ROM=off (//e default). Same hook
            // as the INTCXROM-forced branch above.
            if (noSlotClock_) {
                romVal = noSlotClock_->interceptRead(addr, romVal);
            }
            return romVal;
        }
        // $C800-$CFFF with `intC8Rom` set: shared expansion window
        // mapped to internal ROM. Reading $CFFF also clears it and releases the
        // card ([A], see memWrite). Its own byte is the slots': inferred from [B] Synertek
        // 3134 "ADAM REDO" and [B] Apple SK3519-00 sheet 2 (page images): $CFFF clears the latch in
        // phase 0, inside the read. [D] MAME c800_int_r: the ROM's. Settled by: a //e, BIT $C300, LDA $CFFF.
        if (intC8Rom && addr >= 0xC800 && addr <= 0xCFFF) {
            if (addr == 0xCFFF) {
                intC8Rom = false;
                return slots.expansionRomRead(addr);   // the owner's byte, then its release
            }
            uint8_t v = internalIORom[addr - 0xC000];
            // NSC hook at $C800-$C8FF (AppleWin parity: only page 8 is
            // watched, the rest of $C800-$CFFF is left alone).
            if (noSlotClock_ && addr >= 0xC800 && addr <= 0xC8FF) {
                v = noSlotClock_->interceptRead(addr, v);
            }
            return v;
        }
        // $CFFF without intC8Rom set falls through to
        // SlotBus::expansionRomRead, which reads the owner's byte and then
        // releases it (MAME `c800_r`): releasing here first would starve the
        // card of the access.
    }
    if (addr <= 0xC7FF) {
        uint8_t v = slots.slotRomRead(addr);
        // No-Slot Clock under THIS slot card's ROM (NoSlotClock::setSlot):
        // the II+ placement every ProDOS NSC driver scans for. Only while a
        // card is plugged there — the chip needs a ROM socket to sit in.
        if (noSlotClock_ && noSlotClock_->slot() == ((addr >> 8) & 0x07) &&
            slots.peripheral((addr >> 8) & 0x07))
            v = noSlotClock_->interceptRead(addr, v);
        return v;
    }
    return slots.expansionRomRead(addr);
}

void Memory::memWriteSlow(uint16_t addr, uint8_t value)
{
    // Write watchpoints (Memory.h § Write watchpoints). Armed addresses below
    // $C000 are diverted here by having their `writable[]` byte cleared;
    // everything from $C000 up already comes through here, so one test covers
    // RAM, soft switches, slot I/O and the language card alike. Costs an empty
    // -vector test when nobody is debugging, on the SLOW path only.
    if (heatSink_ || (!writeWatch_.empty() && (writeWatch_[addr] & kWatchArmed) && watchSink_))
        noteDivertedWrite(addr, value);   // write watches + heatmap, MemoryWatch.cpp

    // Flat test RAM, or a card CPU's own bus — see memReadSlowBody.
    if (flatBus_) {
        if (foreignBus_) { foreignBus_->write(addr, value); return; }
        if (testMode)    { mem[addr] = value; return; }
        noteUnlockWrite(addr);   // a Zip unlock under way
    }

    if (addr < 0xC000) {
        if (!ramWritable(addr)) return;
        if (writeThrough_ && inScreenRam(addr)) noteSlowBusCycle();   // TransWarp
        if (videoWriteLogCovers(addr)) noteVideoWrite(addr, value);   // MemoryVideoLog.cpp
        // Diagnostic: writes to $0400 while the IIe reboot trace is armed — an
        // 'M' landing there after Choplifter's title screen.
        if (addr == 0x0400 && value == 0xCD && iieRebootTraceEnabled()) {
            // Dump 16 bytes around the writing PC and the M6502 PC trace
            // ring: how control got here.
            const uint16_t pc = cpu ? cpu->getProgramCounter() : 0;
            std::ostringstream oss;
            oss << std::hex << std::uppercase << std::setfill('0');
            oss << "write $0400 = $CD ('M') pc=$" << std::setw(4)
                << static_cast<int>(pc) << " cyc=" << std::dec << cycleCounter
                << std::hex << " ctx-16..+16:";
            for (int off = -16; off <= 16; ++off) {
                const uint16_t a = static_cast<uint16_t>(pc + off);
                oss << " " << std::setw(2) << static_cast<int>(mem[a]);
                if (off == 0) oss << "<";
            }
            pom2::log().warn("IIE", oss.str());
            if (cpu) cpu->dumpPcTrace("M-write pc-trace");
        }
        else if (addr >= 0x0400 && addr <= 0x0427 && iieRebootTraceEnabled()) {
            std::ostringstream oss;
            oss << std::hex << std::uppercase << std::setfill('0');
            oss << "write $" << std::setw(4) << static_cast<int>(addr)
                << " = $" << std::setw(2)
                << static_cast<int>(value) << " ('"
                << ((value & 0x7F) >= 0x20 && (value & 0x7F) < 0x7F
                    ? static_cast<char>(value & 0x7F) : '.')
                << "') pc=$"
                << (cpu ? std::setw(4) : std::setw(0))
                << (cpu ? static_cast<int>(cpu->getProgramCounter()) : 0)
                << " cyc=" << std::dec << cycleCounter;
            pom2::log().warn("IIE", oss.str());
        }
        if (iieMode) {
            iieMemWrite(addr, value);
            // Eve CPREG auto-write (Memory.h § Aux shadow): CPREG lands in AUX
            // at the address of a write that went to MAIN.
            if (auxShadowCovers(addr) && !iieWriteToAux(addr)) aux[addr] = auxShadowByte_;
        } else {
            mem[addr] = value;
        }
        return;
    }
    if (addr >= 0xD000) {
        // DS1216E No-Slot Clock, WRITE cycles: AppleWin's
        // `CNoSlotClock::Write(address)` drives the SAME state machine
        // as reads (the key bit rides on A0 of the ADDRESS; R/W is
        // irrelevant to the matcher), and some NSC drivers feed the 64-bit
        // key with STA. Same gating as the read site (II+ Monitor-ROM
        // window, LC ROM mapped).
        // INH removes the ROM socket's chip-select for the writes the card
        // takes: [B] a RAM card pulls INH' on a write only while
        // write-enabled (languageCardWrite has the schematic), so a store to
        // a write-protected card reaches the socket. [F] the original Saturn.
        if (noSlotClock_ && !iieMode && addr >= 0xF800 && !lcReadRam &&
            !(lcInhibitor_ && lcInhibitor_->inhibitsWrite())) {
            noSlotClock_->interceptWrite(addr);
        }
        languageCardWrite(addr, value);
        return;
    }

    // //c-class: as on the read side (memReadSlowBody), any $C0xx access
    // outside slot 5's device select closes the punched card's $C800 window.
    // BEFORE the soft-switch early return: the firmware WRITES them too (STA
    // $C00D, [C] 3420033a.256 $CEAD); left open, JSR $CExx runs the card bank.
    if (slots.busSnooper()) noteSlowBusCycle();   // as on the read side
    if (iicCardWindow_ && addr <= 0xC0FF &&
        (addr < 0xC0D0 || addr > 0xC0DF))
        iicCardWindow_ = false;

    if (addr <= 0xC0FF) if (auto* a = activeAccel())     // Zip Chip
        if (accelWrite(*a, addr, value)) return;   // kept in the chip: MemoryGamePort.cpp
    if (addr <= 0xC07F) {
        softSwitchAccess(addr, /*isWrite=*/true, value);
        return;
    }
    if (addr <= 0xC0FF) {
        if (addr <= 0xC08F) {
            languageCardSwitchAccess(addr, /*isWrite=*/true);
            return;
        }
        // //c (32 KB ROM) / //c+ IWM (see memRead for the read side
        // and MAME refs). Writes are dispatched to IWMDevice (mode
        // register, data write, etc.) AND forwarded to DiskIICard
        // so its slot-6 state stays in sync (phases, motor on/off,
        // sound + writeback gating).
        if (addr >= 0xC0E0 && addr <= 0xC0EF && iicProfile_) {
            // A write the external port claimed is not the Disk II's (flux!).
            if (iicProfile_->ioWriteIWM(addr, value, accessCycle())) return;
        }
        // Le Chat Mauve Eve registers — mirror of the memRead path so the
        // toggle reacts to STA $C0B9 and friends, not just LDA. Same
        // slot-3 collision guard as the read path.
        if (addr >= 0xC0B0 && addr <= 0xC0BF && !chatMauveBlockedBySlot3())
            slots.broadcastVideoSwitchWrite(addr, value);
        slots.deviceSelectWrite(addr, value);
        return;
    }
    // $CFFF, read or write: the card keeps its claim under INTCXROM and loses it
    // under INTC8ROM alone. [A by report] INTC8ROM screen of a real //e, photo in
    // MAME PR #16814 (POM2 gives the same bytes). [B] MMU schematic, Synertek
    // 3134 "ADAM REDO" (ReactiveMicro, page image): CFFF and PHI0 clear the INTC8
    // latch, no R/W term, so I/O STROBE' falls in the same cycle. Sather p. 5-28.
    if (iieMode && addr == 0xCFFF) {
        const bool cxrom = (iieMemMode & MF_INTCXROM) != 0, internal = cxrom || intC8Rom;
        intC8Rom = false;   // same flip-flop reset as the read side; then card + release
        if (!internal)   slots.expansionRomWrite(addr, value);
        else if (!cxrom) slots.deactivateExpansion();
    }
    // Mirror the memRead INTCXROM override for //c: when internal ROM
    // is mapped at $C100-$CFFF, writes are absorbed ([B] UTAIIe p. 5-28,
    // page image: I/O SELECT' stays high). Without this, a //c
    // firmware write into $CnXX would forward to a (non-existent) slot
    // card and possibly latch activeExpansionSlot to a stale value.
    if (iieMode && ((iieMemMode & MF_INTCXROM) ||
                    (iicProfile_ && iicProfile_->forcesIntCxRom()))) {
        // NSC write-cycle hook — same $C300/$C800 windows as the
        // INTCXROM-forced read intercepts.
        if (noSlotClock_ &&
            ((addr >= 0xC300 && addr <= 0xC3FF) ||
             (addr >= 0xC800 && addr <= 0xC8FF))) {
            noSlotClock_->interceptWrite(addr);
        }
        // INTC8ROM latches on ANY $C3xx ACCESS while SLOTC3ROM=off, writes
        // included: the flip-flop is clocked by the address decode, not by R/W
        // ([B] UTAIIe 5-28). Missed here, `STA $C3xx` with INTCXROM on, then
        // CLRCXROM + JMP into $C800-$CFFF, runs the slot bus instead of the
        // internal 80-column firmware.
        if (addr >= 0xC300 && addr <= 0xC3FF &&
            !(iieMemMode & MF_SLOTC3ROM)) {
            intC8Rom = true;
        }
        // A card on the internal expansion connector is NOT internal ROM:
        // its window carries writes, which is how DIGIDREAM wakes its
        // Mockingboard 4c ($C403/$C404) and how every AY register store
        // reaches the chip. See SlotPeripheral::iicRomWindowPage.
        if (iicProfile_ && addr >= 0xC100 && addr <= 0xC7FF) {
            if (SlotPeripheral* p =
                    slots.peripheralForIicRomPage((addr >> 8) & 0x07)) {
                iicExpansionAwake_ = true;   // [B] MB4c manual: any write wakes it (Memory.h)
                p->slotRomWrite(static_cast<uint8_t>(addr & 0xFF), value);
                return;
            }
        }
        // //c-class internal ROM is read-only: writes are absorbed,
        // except the //c+ MIG windows ($CC00/$CE00 in bank 1) which the
        // profile dispatches (drive enable/disable, IWM reset, MIG RAM —
        // [D] MAME `apple2e.cpp:3238-3241 @ mame0289`).
        if (iicProfile_ && iicProfile_->internalRomWrite(addr, value) && (addr & 0xFEE0) == 0xCC40)
            slots.iwmReset(); // MIG reset reached the chip, clear the 5.25" copy too
        return;
    }
    // IIe $C300-$C3FF with SLOTC3ROM=off: the motherboard claims the
    // page — slot 3's I/O SELECT never asserts, so the write must NOT
    // reach the slot bus (slotRomWrite would both poke a deselected
    // card and latch slot 3 as the $C800 expansion-ROM owner, stealing
    // the window from the rightful card). The access still arms
    // INTC8ROM ([B] UTAIIe p. 5-28, page image: any $C3xx access, I/O SELECT' high;
    // [D] MAME apple2e.cpp:3030-3039 @ mame0289 latches it but still writes to slot 3).
    if (iieMode && addr >= 0xC300 && addr <= 0xC3FF &&
        !(iieMemMode & MF_SLOTC3ROM)) {
        // NSC write-cycle hook — same window as the read-side intercept.
        if (noSlotClock_) noSlotClock_->interceptWrite(addr);
        intC8Rom = true;
        return;
    }
    if (addr <= 0xC7FF) {
        // Slot ROM is read-only on most cards, but a handful (Mockingboard
        // in particular) decode 6522 VIA MMIO inside the $CnXX window.
        // SlotBus::slotRomWrite forwards to the card and latches the slot
        // as the active expansion-ROM owner (same as a read into the
        // window), so cards that genuinely have read-only ROM still see
        // their slot select on writes.
        // NSC write-cycle hook for the chip under this slot's ROM — the
        // key bit rides on the address, R/W is irrelevant to it.
        if (noSlotClock_ && noSlotClock_->slot() == ((addr >> 8) & 0x07) &&
            slots.peripheral((addr >> 8) & 0x07))
            noSlotClock_->interceptWrite(addr);
        slots.slotRomWrite(addr, value);
        return;
    }
    // $C800-$CFFF with INTC8ROM set: internal ROM owns the window —
    // the write is absorbed by ROM, never forwarded to a slot card
    // (the $CFFF deactivate already ran above). Mirrors the read side.
    if (iieMode && intC8Rom) {
        // NSC write-cycle hook — same $C800-$C8FF window as reads.
        if (noSlotClock_ && addr >= 0xC800 && addr <= 0xC8FF)
            noSlotClock_->interceptWrite(addr);
        return;
    }
    // $C800-$CFFF — expansion ROM, conventionally read-only. Forward
    // through SlotBus so $CFFF disable still works on writes (the
    // address bus is what matters, not the direction).
    slots.expansionRomWrite(addr, value);
}
