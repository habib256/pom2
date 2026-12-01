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

// ProgramLoad — see the header.

#include "ProgramLoad.h"

#include "HostFileTag.h"
#include "M6502.h"
#include "Memory.h"

#include <cstdio>
#include <filesystem>
#include <fstream>

namespace pom2 {

bool readProgramImage(const std::string& path, int explicitAddress,
                      ProgramImage& out, std::string& error)
{
    std::ifstream f(std::filesystem::u8path(path), std::ios::binary);
    if (!f) { error = "cannot open " + path; return false; }
    // Reject oversized sources before allocating, so an unbounded file (e.g.
    // /dev/zero) or a multi-GB file can't exhaust memory. A 6502 image can be
    // at most 64 KiB; the address+size check below still applies.
    std::vector<std::uint8_t> bytes(0x10001);
    f.read(reinterpret_cast<char*>(bytes.data()),
           static_cast<std::streamsize>(bytes.size()));
    if (f.bad()) { error = "cannot read " + path; return false; }
    bytes.resize(static_cast<std::size_t>(f.gcount()));
    if (bytes.size() > 0x10000) { error = "file exceeds 64 KiB: " + path; return false; }
    if (bytes.empty())          { error = "file is empty: " + path;      return false; }

    long address = explicitAddress;
    bool fromName = false;
    if (address < 0) {
        // The address the file's own name carries — HostFileTag.h, the ONE
        // convention POM2 spells a type and an aux with on the host side.
        // Not invented here: pom2_dos33 / pom2_prodos `get` and the ProDOS
        // host folder already name a B file this way.
        std::string name = std::filesystem::u8path(path).filename().u8string();
        std::uint8_t  type = 0;
        std::uint16_t aux  = 0;
        if (!stripHostFileTag(name, type, aux)) {
            error = path + " carries no address: give it as ADDR:PATH, or name the "
                    "file NAME#06AAAA (ProDOS type BIN, AAAA = the load address in hex)";
            return false;
        }
        if (type != 0x06 && type != 0xFF) {
            char why[160];
            std::snprintf(why, sizeof why,
                          "the #%02X%04X tag names ProDOS type $%02X, whose aux is not a "
                          "load address (only BIN $06 and SYS $FF are)",
                          static_cast<unsigned>(type), static_cast<unsigned>(aux),
                          static_cast<unsigned>(type));
            error = why;
            return false;
        }
        address  = aux;
        fromName = true;
    }
    const std::size_t first = static_cast<std::size_t>(address);
    const std::size_t last  = first + bytes.size();          // exclusive
    if (last > 0x10000) { error = "the program overflows $FFFF"; return false; }
    // ── $C000-$CFFF is the I/O page, not memory ─────────────────────────
    // `--load` used to store every byte through memWrite(), which is the CPU
    // BUS. A span crossing the I/O page therefore EXECUTED soft switches on
    // its way past: `--load 0:image` of a 64 KiB dump flipped RAMRD/RAMWRT/
    // 80STORE/ALTZP, spun up the Disk II motor and stepped its head, and
    // then wrote the rest of the file through whatever memory map it had
    // just built. There is no honest way to "load" a byte into a soft
    // switch, so refuse the span instead of half-doing it.
    if (first < 0xD000 && last > 0xC000) {
        char why[160];
        std::snprintf(why, sizeof(why),
                      "$%04X-$%04X crosses the $C000-$CFFF I/O page (writing there "
                      "executes soft switches, it does not store bytes)",
                      static_cast<unsigned>(first), static_cast<unsigned>(last - 1));
        error = why;
        return false;
    }
    out.bytes           = std::move(bytes);
    out.address         = static_cast<std::uint16_t>(address);
    out.addressFromName = fromName;
    return true;
}

bool storeProgramImage(EmulationController& emu, const ProgramImage& image,
                       std::string& error)
{
    bool     landed = true;
    uint16_t lostAt = 0;
    {
        auto st = emu.lockState();
        for (std::size_t i = 0; i < image.bytes.size(); ++i) {
            const uint16_t addr = static_cast<uint16_t>(image.address + i);
            // Below $C000 the store must bypass the bus too — memWrite there
            // routes to aux under 80STORE/RAMWRT, so a load landed in the
            // wrong bank depending on what the guest happened to have set.
            // Above $CFFF the bus write is the right one: it is the language
            // card's own paging, which is what a load at $D000 means.
            if (addr < 0xC000) { st.memory().writeRamUnchecked(addr, image.bytes[i]); continue; }
            st.memory().memWrite(addr, image.bytes[i]);
            // …but the language card powers up reading ROM and WRITE
            // PROTECTED, so every byte of a `--load D000:` evaporated while
            // the log line said "wrote N bytes" — and a following `--run
            // D000` then jumped into Applesoft, or into a BRK storm on a
            // machine with no ROM. Read it back and refuse rather than lie.
            // (A guest that left the LC at $C081 — write RAM, read ROM —
            // trips this too; the answer there is $C083, and a false refusal
            // beats a silent one.)
            if (st.memory().memRead(addr) != image.bytes[i]) {
                landed = false;
                lostAt = addr;
                break;
            }
        }
        // A Step Back must not silently undo this (the AI /mem rule).
        emu.noteChangedByHand();
    }
    if (!landed) {
        char why[176];
        std::snprintf(why, sizeof(why),
                      "the byte at $%04X does not read back — the language card "
                      "is not mapped as readable RAM there (bank it in with $C083 "
                      "before loading)",
                      static_cast<unsigned>(lostAt));
        error = why;
        return false;
    }
    return true;
}

void startProgramAt(EmulationController& emu, std::uint16_t address)
{
    auto st = emu.lockState();
    st.cpu().setProgramCounter(address);
    st.cpu().setHalted(false);
    emu.noteChangedByHand();
    emu.setMode(EmulationController::Mode::Running);
}

void pointProgramAt(EmulationController& emu, std::uint16_t address)
{
    auto st = emu.lockState();
    st.cpu().setProgramCounter(address);
    st.cpu().setHalted(false);
    emu.noteChangedByHand();
}

void MachineHold::engage()
{
    if (engaged_) return;
    engaged_    = true;
    // Running only: a Step burst in flight is cancelled by the park, and
    // resuming it as a free run would be a mode nobody asked for.
    const auto mode = emu_.getMode();
    wasRunning_ = mode == EmulationController::Mode::Running;
    // stop(), not setMode(Stopped): it returns once the worker has PARKED,
    // so not one more instruction runs after this line — setMode alone lets
    // the chunk in flight finish whenever the lock next frees.
    if (mode != EmulationController::Mode::Stopped) emu_.stop();
}

void MachineHold::resume()
{
    if (!engaged_) return;
    engaged_ = false;
    if (wasRunning_) emu_.setMode(EmulationController::Mode::Running);
}

} // namespace pom2
