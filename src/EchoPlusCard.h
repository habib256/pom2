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

// EchoPlusCard — single-SSI263 speech card. Maps the chip's 5 registers
// at $Cs00..$Cs04 with the A/!R signal wired straight to the slot IRQ
// line — drivers either poll the status register or take the IRQ to know
// when the next phoneme byte is wanted.
//
// Naming caveat (markadev/AppleII-RevEng audit, 2026-05-28)
// ---------------------------------------------------------
// The real Street Electronics products labelled "Echo+" and "Echo IIb"
// did NOT use the SSI263A. Per markadev's reverse-engineering dumps:
//
//   * "Echo+"   = 2× AY-3-8913 + TMS5220 (LPC speech, completely different
//                 chip family). See `EchoPlusTMS5220Card`.
//   * "Echo IIb" = single TMS5220 (TSP5220 relabelled).
//   * "Cricket!" = the actual Street Electronics product line that paired
//                  an SSI263 with a slot-mapped register window — what
//                  this card emulates.
//
// POM2 keeps the class name `EchoPlusCard` + catalog key `"echoplus"` for
// saved-settings compatibility; the user-visible label was updated to
// "Cricket / Echo (SSI263)" to reflect the actual chip. New designs that
// want the real Echo+ should use `EchoPlusTMS5220Card` (catalog key
// `"echoplus_tms"`).
//
// Address map (s = slot number):
//
//   $Cs00..$Cs04   SSI263 registers (5)
//   $Cs05..$CsFF   open bus (returns $FF)
//   $C0(8+s)X      unused (device-select range — Echo II had no soft
//                  switches, unlike Phasor)
//
// No default slot: not in the fresh-install map; pluggable in any slot via
// Slot Configuration. Pairs naturally with a Mockingboard A/C (slot 2 by
// default) — the Apple II's standard "Mockingboard handles music, Echo+
// handles speech" combo.
//
// Audio uses the imported 62-phoneme PCM data (see Ssi263.h), with a
// 5 ms host gain ramp. Muting leaves the chip's playback timeline running.

#ifndef POM2_ECHO_PLUS_CARD_H
#define POM2_ECHO_PLUS_CARD_H

#include "AudioSource.h"
#include "SlotPeripheral.h"
#include "Ssi263.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string_view>

class M6502;

class EchoPlusCard : public SlotPeripheral
{
public:
    static constexpr int kDefaultSlot = 4;

    explicit EchoPlusCard(int slot = kDefaultSlot);
    ~EchoPlusCard() override;

    int getSlot() const { return slot_; }

    void setCpu(M6502* cpu) { cpu_ = cpu; }

    /// Inner PCM AudioSource. The caller registers
    /// it with AudioDevice the same way Mockingboard / Phasor do.
    AudioSource* audioSource() override;

    void  setSampleRate(uint32_t hz);
    void  setVolume(float v);
    float getVolume() const;
    void  setMuted(bool m);
    bool  isMuted() const;

    // ─── SlotPeripheral overrides ────────────────────────────────────────
    std::string_view name() const override { return "Cricket / Echo (SSI263)"; }
    uint8_t slotRomRead  (uint8_t low8) override;
    void    slotRomWrite (uint8_t low8, uint8_t v) override;
    void    advanceCycles(int cycles) override;
    /// Forwards the CPU clock to the SSI263's phoneme timer, which counts a
    /// duration of its own XCK in CPU cycles: the MACHINE clock (an
    /// accelerator's, never the speed menu's pacing) once setMachineCpuClock
    /// has given it — the chip keeps the guest's time under x2 or slow
    /// motion, and its record does not depend on the host's pacing. The two
    /// clocks' ratio is the pacing k the chip's audio is rendered at
    /// (HostPacing.h): x2 is twice the tempo and an octave up.
    void    setCpuClock(double hz) override;
    void    setMachineCpuClock(double hz) override;
    void    setStandardClock(double hz) override;
    void    onReset()  override;
    void    onPowerCycle() override;
    void    onUnplug() override;

    // ─── Test / UI hooks ─────────────────────────────────────────────────
    /// Snapshot of the SSI263 chip state (one-time copy under the
    /// parent mutex — the panel/test should call this rather than
    /// reaching into `chip()` directly).
    struct ChipSnap {
        uint8_t  regs[5];           // DURPHON / INFLECT / RATEINF / CTTRAMP / FILFREQ
        uint8_t  currentPhoneme;
        uint8_t  mode;              // bits 1:0 = SsiMode value
        bool     aRequest;
        bool     powerDown;
        bool     irqEnabled;
        int      phonemeRemainingCycles;
        uint32_t phonemeWriteCount;
    };
    ChipSnap snapshotChip() const;

    bool isIrqAsserted() const { return slotIrqAsserted(); }

    /// Rewind/snapshot hooks — the SSI263 carries rewindable state
    /// (registers, mode, phoneme timer, playback cursor). Without these
    /// a rewind restored RAM/PC mid-speech while the chip kept its
    /// post-rewind state (Mockingboard SoundII captured its identical
    /// chip all along; this card had been forgotten).
    void appendSnapshotState(std::vector<uint8_t>& out) const override;
    void loadSnapshotState(const uint8_t* data, std::size_t len) override;
    /// The SSI263 as a replay must arrive on it: its registers and the
    /// phoneme timer behind A/!R, never its playback cursor (Ssi263.h).
    void appendReplayWitness(std::vector<uint8_t>& out) const override
    {
        std::lock_guard<std::mutex> lk(mtx_);
        ssi_.appendWitness(out);
    }
    /// The SSI263's rate anchors beside a rewind frame's blob (Ssi263.h:
    /// not in the snapshot; nothing while uniform).
    void appendReplayPacing(std::vector<uint8_t>& out) const override
    {
        std::lock_guard<std::mutex> lk(mtx_);
        if (ssi_.anchorsUniform()) return;
        uint64_t w[pom2::Ssi263::kAnchorWords];
        ssi_.getAnchors(w);
        pom2::putReplayPacing(out, "EPA", {w[0], w[1], w[2], w[3], w[4]});
    }
    void loadReplayPacing(const uint8_t* data, std::size_t len) override
    {
        uint64_t w[pom2::Ssi263::kAnchorWords];
        if (!pom2::getReplayPacing(data, len, "EPA", w, pom2::Ssi263::kAnchorWords)) return;
        std::lock_guard<std::mutex> lk(mtx_);
        ssi_.setAnchors(w);
    }

private:
    struct AudioSrc;

    int    slot_;
    M6502* cpu_ = nullptr;

    pom2::Ssi263                ssi_;
    bool                        machineClockSet_ = false;   // see setCpuClock
    std::unique_ptr<AudioSrc>   audio_;

    mutable std::mutex mtx_;

    /// SSI263 advance — track cycles since last advance and forward
    /// them to the chip. Echo+ has no VIA so there's no separate timer
    /// to lazy-sync.
    void updateIrqFromChip();
};

#endif // POM2_ECHO_PLUS_CARD_H
