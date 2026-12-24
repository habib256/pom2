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

// AlfMusicCard — ALF Products' "Apple Music II", sold from 1983 as the
// "Music Card MC1" (catalog `alf`): three Texas Instruments SN76489N PSGs,
// nine voices, stereo. The third kind of card a2heaven's MEGA Audio
// emulates (its User's Guide v0.01 p. 5). Evidence table: DEV.md § A.L.F.
//
// The sources, and where they disagree with MAME's a2alfam2.cpp — the
// primary documents win (CLAUDE.md: a lower grade never overrules a higher):
//
//  * Clock — [B] the AM-II schematic (Apple II Documentation Project,
//    "ALF AM-II - Circuit diagram.jpg", also in the 1983 manual § 10): slot
//    pin 37 Q3, through a 74LS02 inverter, to CLK of every 76489. Q3 runs
//    at twice phase 0, so the chips count at 2 x the bus clock and
//    f = 2 * bus / (32 D). [B] ALF's own formula agrees: "Any frequency
//    63920/D Hz" (Music Cards MC1 & MC16, 1983, § 7) — 63920 x 32 =
//    2 045 440 Hz = 14.31818 MHz / 7 — and so does its range: "the lowest
//    note on the MC1 is the C two octaves below middle C" (§ 2; 63920/1023
//    = 62.5 Hz, so C2 is the first C). [D] MAME a2alfam2.cpp @ mame0289
//    (f34f0250) :93-101 clocks them at 1 020 484 Hz (phase 0), which plays
//    the card ONE OCTAVE LOW and reaches a C1 the manual says is not there.
//    [B] Sather, Understanding the Apple II (1983) ch. 3, pp. 3-4/3-5 and
//    3-12/3-13 (archive.org djvu OCR): Q3 is one of the "2 MHz signals",
//    "only one of every 130 cycles is elongated" (7 periods of 14M normally,
//    9 in the long one) — two Q3 cycles per 6502 cycle, the long one
//    included. So "Q3 = 2 x phase 0" is exact counted in cycles, and POM2
//    takes 2 x its own stock bus clock (2 045 454 Hz NTSC = 14.31818 MHz / 7,
//    63 920.5 x 32). The real NTSC average is 2 x 14.31818 MHz x 65/912 =
//    2 040 968 Hz: the 0.22 % comes from POM2's global unstretched timebase
//    (1 022 727 Hz), not from this card; ALF's 63920/D is unstretched too.
//  * Ports — [B] schematic: a 74LS138 decodes A0-A2 under write-and-DEVSEL;
//    Y0 -> chip B2 -> LEFT, Y1 -> chip C2 -> RIGHT, Y2 -> chip D2 ->
//    MIDDLE (both sides), Y3 -> a fourth chip position "Not available in
//    10-5-1 model", Y4-Y7 -> the access socket only. [B] the manual § 7
//    agrees: "P is the stereo position number (0=left, 1=right, and
//    2=middle)". A3 is not decoded: $C0n8-$C0nF mirror $C0n0-$C0n7. [D]
//    MAME has port 1 = centre and port 2 = right — swapped.
//  * Reads — [B] schematic: no bus driver, the card never drives the data
//    bus ("Reading from these memory addresses does not affect the music
//    card", § 7); a read is the floating bus. [D] MAME returns the last
//    byte written to $C0n0-$C0n3 — not the hardware.
//  * No ROM — [B] schematic: /IOSEL and /IOSTROBE are not connected. No
//    $Cn00 page, no $C800 claim.
//  * READY — [B] schematic: every chip's /CE = AND(Yn, READY), READY
//    (open collector, 10k pull-up) also drives /WE, and the data byte sits
//    in two 74LS75 transparent latches SHARED by the three chips, gated by
//    any write to $C0n0-$C0nF. A write selects the chip, the chip pulls
//    READY low and holds its own /CE and /WE through the load — 32 clocks
//    ([B] TI data sheet; its hold time, data w.r.t. READY, is 0 ns minimum,
//    page image: data must stay until READY), 16 CPU cycles at Q3 — and READY is NOT on the
//    Apple's RDY: the 6502 is never stalled. Software spaces its writes:
//    "18 cycles must be allowed to pass between each write" (manual § 7),
//    and ALF's own driver does ([C] 13-3-7a disk: `STA $C080,X`, 19 cycles,
//    `STA $C080,X`). POM2 never stalls and never loses a byte (as MAME);
//    [F] what a chip loads when another $C0nX write changes the shared
//    latch inside its 16 cycles is unknown, so such a write is only
//    COUNTED (`latchCollisions`). Settled by: a real MC1, two stores 8
//    cycles apart to two ports, and which tone sounds.
//  * Reset — the SN76489 has no reset pin and the card does not reach one:
//    Apple RESET leaves the chips playing. Power-on: registers 0 = full
//    volume (Sn76489.h), the drone ALF's manual tells the user to silence.
//  * Audio — [B] schematic: each OUT through 6.8 uF and 1k to its side,
//    the middle chip through two 1k to both, 750 ohm to ground per side:
//    the side chip and the middle one at equal gain on each side, as
//    MAME's 0.5 / 0.5. [F] Absolute level: POM2 puts one chip at full
//    volume at 1/4 per channel (MAME's MAX_OUTPUT/4), halved per route.
//
// Audio path: every byte is stamped on the stock timeline (StockTimeline.h,
// shared with the S.A.M.) with the exact CPU cycle it lands on, queued in a
// fixed-capacity ring (AyEventRing.h) and replayed on the audio thread into
// three `sn::ChipSynth` at its exact sub-sample position, box-integrated
// like the AY (AyPsgSynth.h), DC-blocked with the AY's filter. A snapshot
// carries the three register files and latches; the generators' phases are
// audio-thread state, as the AY's are, and run on across a restore.

#ifndef POM2_ALF_MUSIC_CARD_H
#define POM2_ALF_MUSIC_CARD_H

#include "AudioSource.h"
#include "AyEventRing.h"
#include "AyPsgSynth.h"
#include "CpuClock.h"
#include "MegaAudioSlot.h"
#include "Sn76489.h"
#include "Sn76489Synth.h"
#include "StockTimeline.h"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <vector>

class M6502;

namespace pom2 {

class AlfMusicCard : public pom2::MegaAudioSlot
{
public:
    static constexpr int kChips = 3;
    /// Which chip each port is, and where it sounds ([B] schematic).
    enum Port : int { Left = 0, Right = 1, Middle = 2 };
    /// Q3 cycles per bus (phase 0) cycle: the chips' clock.
    static constexpr double kChipClockPerBusCycle = 2.0;
    /// A chip's load, in chip clocks ([B] TI data sheet: "approximately 32
    /// clock cycles to load the data").
    static constexpr int kLoadClocks = 32;

    explicit AlfMusicCard(int slot);

    std::string_view name() const override { return "A.L.F. Apple Music II"; }

    /// For the sub-instruction cycle of a write (as SamCard).
    void setCpu(M6502* cpu) { cpu_ = cpu; }

    /// The chip a store to $C0n0+low4 reaches, or -1 (the fourth-chip
    /// position, the access socket). A3 is not decoded.
    static int chipFor(uint8_t low4)
    {
        const int y = low4 & 0x07;
        return y < kChips ? y : -1;
    }

    void deviceSelectWrite(uint8_t low4, uint8_t v) override;
    // deviceSelectRead: not overridden — the floating bus ([B] no driver).

    /// Bytes are stamped on the STOCK timeline (StockTimeline.h: emulated
    /// time, counted at the machine clock); the chips count stamps and the
    /// output replays them at the stock rate times the speed menu's pacing
    /// k (HostPacing.h) — x2 is twice the tempo and an octave up.
    void setCpuClock(double hz) override;
    void setMachineCpuClock(double hz) override;
    void setStandardClock(double hz) override;
    /// Apple RESET does not reach the chips (no reset pin).
    void onReset() override {}
    /// Power: the chips' power-on registers (full volume, Sn76489.h).
    void onPowerCycle() override;
    void onTimeJump() override;

    void appendSnapshotState(std::vector<uint8_t>& out) const override;
    void loadSnapshotState(const uint8_t* data, std::size_t len) override;
    /// The three chips' registers and latches — the whole blob. No
    /// program reads them back (the card drives no data bus), but they are
    /// what the card plays from here on, written only by the guest's own
    /// stores and restored exactly, so a replay that wrote others took
    /// another path (SlotPeripheral.h). The generators are the audio
    /// thread's and stay out.
    void appendReplayWitness(std::vector<uint8_t>& out) const override
    {
        appendSnapshotState(out);
    }

    AudioSource* audioSource() override { return &out_; }

    void  setSampleRate(uint32_t hz) { out_.setSampleRate(hz); }
    void  setVolume(float v);
    float getVolume() const { return out_.volume.load(std::memory_order_relaxed); }
    void  setMuted(bool m)  { out_.muted.store(m, std::memory_order_relaxed); }
    bool  isMuted() const   { return out_.muted.load(std::memory_order_relaxed); }
    /// Tests: no DC blocker, to read the raw levels.
    void  setDcBlock(bool on) { out_.dcBlock.store(on, std::memory_order_relaxed); }

    /// The CPU-side registers of chip `i` (what a snapshot carries).
    const sn::Registers& registers(int i) const { return regs_[i]; }
    /// $C0nX writes that landed while a chip was still loading the shared
    /// data latch (inside 16 CPU cycles of the previous write). Diagnostic
    /// only: guest-invisible, not saved.
    uint32_t latchCollisions() const { return latchCollisions_; }
    /// Bytes queued for the audio thread and not consumed yet.
    std::size_t queuedWrites() const;

    /// Render offline (tests): the same path the mixer calls.
    bool render(float* left, float* right, int frames) { return out_.fillAudioBufferStereo(left, right, frames); }

private:
    bool panelCapable() const override { return true; }
    struct Event {
        uint64_t stamp = 0;   // stock cycle
        uint8_t  chip  = 0;
        uint8_t  data  = 0;
    };
    static constexpr std::size_t kMaxEvents = 16384;

    /// The card's output stage, on the audio thread.
    class Output : public AudioSource, public RateAware
    {
    public:
        Output();
        void fillAudioBuffer(float* output, int frameCount) override;
        bool fillAudioBufferStereo(float* left, float* right, int frameCount) override;
        void setSampleRate(uint32_t hz) override;

        // CPU side (under `mutex`).
        bool push(const Event& e);   ///< false: the ring was full and dropped its oldest write
        /// The stream is discontinuous: drop what is queued and restart the
        /// audio side from `regs` (generators too, when `powerOn`).
        void prime(const sn::Registers (&regs)[kChips], bool powerOn);
        std::size_t queued() const;

        std::atomic<double>   replayHz{static_cast<double>(POM2_CPU_CLOCK_HZ)};
        std::atomic<float>    volume{1.0f};
        std::atomic<bool>     muted{false};
        std::atomic<bool>     dcBlock{true};

    private:
        static constexpr double kLeadSecs = 0.10;   // Dac8Audio's lead

        mutable std::mutex mutex_;
        AyEventRing<Event> queue_{kMaxEvents};       // guarded by mutex_
        uint32_t           gen_ = 0;                 // guarded by mutex_
        bool               primePending_ = false;    // guarded by mutex_
        bool               primePowerOn_ = false;    // guarded by mutex_
        sn::Registers      primeRegs_[kChips];       // guarded by mutex_
        std::atomic<uint64_t> latest_{0};
        std::atomic<uint32_t> sampleRate_{kAudioSampleRate};

        // Audio thread only.
        sn::ChipSynth      chips_[kChips];
        AyEventRing<Event> pending_{2 * kMaxEvents};
        uint32_t           seenGen_  = 0;
        uint64_t           cursor_   = 0;   // stock cycle at the start of the next sample
        double             frac_     = 0.0;
        bool               anchored_ = false;
        ay::DcBlocker      dcL_, dcR_;
    };

    void queue(int chip, uint8_t data, uint64_t stamp);

    M6502*        cpu_ = nullptr;
    sn::Registers regs_[kChips];
    StockTimeline timeline_;
    uint64_t      busyUntil_ = 0;        // stock cycle the last load ends on
    bool          busySeen_  = false;
    uint32_t      latchCollisions_ = 0;
    Output        out_;
};

} // namespace pom2

#endif // POM2_ALF_MUSIC_CARD_H
