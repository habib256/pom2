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

// SamCard — Don't Ask Software's S.A.M. ("Software Automatic Mouth") card,
// and the four-DAC S.A.M. a2heaven's MEGA Audio emulates.
// [D] Port of MAME `src/devices/bus/a2bus/a2sam.cpp` @ mame0289 (R. Belmont, BSD-3-Clause).
//
// Variant::Sam — the whole card. [A] Photos of a real one (mirrors.apple2.org.za,
// Interface Cards/Speech/Don't Ask Software Automated Mouth/Photos, "SAM -
// Front.jpg" and "SAM - Back.jpg"): one 74LS273 latch, an MC1408-8N 8-bit DAC,
// an LM386, no other logic; a single-sided board whose only contacts are, by
// position, pins 26 (GND), 33 (-12 V), 41 (/DEVSEL), 42-49 (D7-D0) and 50
// (+12 V). No address line: every $C0nX is the one DAC. No R/W (pin 18):
// a READ latches the bus too, and answers the floating bus. No /RES: a reset
// leaves the DAC alone. [F] The latch's clock trace is not legible; /DEVSEL is
// the only strobe on the board. Settled by: LDA $C0n0 in a loop on a card, or
// a meter from pin 41 to the 74LS273's pin 11. Another version (DAC-08,
// LM380N, speaker on the board) was seen from the front only.
// [D] Level: routed to its own speaker at 0.5 (a2sam.cpp:55-56,
// `DAC_8BIT_R2R`). Nothing in $Cn00 or $C800. The speech itself is software: S.A.M. computes the
// waveform on the 6502 and streams samples to the port, so the card's
// fidelity is entirely the write timing — every write is stamped with the
// exact CPU cycle it lands on (bus counter + the in-flight instruction's
// cycle) and reconstructed by `Dac8Audio`. Its DAC level is not saved in
// snapshots on purpose (docs/session-format.md: "its next CPU write
// supplies the DAC level").
//
// Variant::MegaAudio (catalog `megaaudio_sam`, 2026-11-29) — the S.A.M. as
// the MEGA Audio emulates it. [B] MEGA Audio User's Guide v0.01 (a2heaven,
// 2017-11-26) p. 7: "MEGA Audio have 4 DAC's independently assigned to
// C0X0..C0X3 therefore you can make 4 audio shapes in same time – 4
// channels of S.A.M."; p. 4: "4 x S.A.M.-cards (4 x DAC)". A card of its
// own and not a setting of `sam`, by the rule `megaaudio` follows: it
// changes what the bus does (four latches instead of one). What the guide
// leaves open, each modelled and graded where it is decided. The best
// evidence is the software written for the card: Drum8 (Riccardo Macri,
// 2017-18), the program the guide itself names, and the AppleWin fork its
// author built to develop it.
//   * $C0n4-$C0nF — mirror the four DACs by A0-A1 (`dacFor`). [D] the
//     Drum8 author's AppleWin fork, github.com/rmacri/applewin @ d69d7832
//     (`SAM_4DAC`): `samdata[addr & 0x3] = d;`. [F] on the card itself;
//     settled by a MEGA Audio owner storing a tone to $C0n4-$C0nF in turn.
//   * Stereo — DACs 0 and 2 LEFT, 1 and 3 RIGHT, hard. [B] the author, on
//     the card (blog.juicylizard.com, "Drum8 ... 8-bit drum machine"):
//     "the DAC outputs are mixed in hardware to left/right/left/right so we
//     have stereo", "the DACs are panned hard left/right"; [D] the same
//     fork: `samsumL = samdata[0] + samdata[2]; samsumR = samdata[1] +
//     samdata[3];`. [F] The guide (p. 13, OUTPUT) says that in one setting
//     "S.A.M. outputs only in right channel" — a one-DAC S.A.M. program
//     writes $C0n0, DAC 0, which the author puts LEFT. The two are not
//     reconciled; settled by a store to $C0n0 alone and which speaker
//     sounds. POM2 models the card in stereo; its mono setting (every
//     channel mixed into one) is the control panel's, not modelled.
//   * Level — each DAC at the original S.A.M.'s level (MAME's 0.5 route),
//     two summed per side as the fork sums them ([D]); [F] the analogue
//     mix on the card.
//   * Centre — [D] MAME DAC_8BIT_R2R: code $80 is the centre, $00 idle.
// Its four latches ARE saved (snapshot and session): with four voices, a
// DAC holding a level while another plays is the ordinary case, and a
// restore that dropped them to $00 stepped each one.

#ifndef POM2_SAM_CARD_H
#define POM2_SAM_CARD_H

#include "AudioSource.h"
#include "Dac8Audio.h"
#include "MegaAudioSlot.h"
#include "StockTimeline.h"

#include <atomic>
#include <cstdint>
#include <vector>

class M6502;

namespace pom2 {

class SamCard : public pom2::MegaAudioSlot
{
public:
    /// The value is the session identity byte of the S.A.M. kind
    /// (Sam = no identity, MegaAudio = {1}).
    enum class Variant : uint8_t { Sam = 0, MegaAudio = 1 };
    static constexpr int kMaxDacs = 4;

    explicit SamCard(int slot, Variant variant = Variant::Sam);

    std::string_view name() const override
    {
        return variant_ == Variant::MegaAudio ? "MEGA Audio S.A.M. (4 DACs)"
                                              : "S.A.M. (8-bit DAC)";
    }
    Variant getVariant() const { return variant_; }
    int dacCount() const { return variant_ == Variant::MegaAudio ? kMaxDacs : 1; }
    /// Which DAC a store to $C0n0+low4 drives.
    int dacFor(uint8_t low4) const;

    /// For the sub-instruction cycle of a write. Optional: without it the
    /// stamp is the bus counter at the start of the instruction.
    void setCpu(M6502* cpu) { cpu_ = cpu; }

    void deviceSelectWrite(uint8_t low4, uint8_t v) override;
    /// The floating bus; the original S.A.M. also latches it (header). The
    /// MEGA Audio is an FPGA: [F] its reads are taken as not decoded.
    uint8_t deviceSelectRead(uint8_t low4) override;
    /// Writes are stamped on the STOCK timeline (StockTimeline.h: emulated
    /// time, counted at the machine clock) and the DACs replay at the stock
    /// rate times the speed menu's pacing k (HostPacing.h).
    void setCpuClock(double hz) override;
    void setMachineCpuClock(double hz) override;
    void setStandardClock(double hz) override;
    void onReset() override {}
    void onTimeJump() override;

    void appendSnapshotState(std::vector<uint8_t>& out) const override;
    void loadSnapshotState(const uint8_t* data, std::size_t len) override;
    /// The four-DAC card's latches — its whole blob, written only by the
    /// guest's stores and what the DACs hold from here on (AlfMusicCard's
    /// reason; no program reads them back). The original S.A.M. saves
    /// nothing, so a restore keeps its live DAC and there is nothing a
    /// replay could be held to: it gives no witness.
    void appendReplayWitness(std::vector<uint8_t>& out) const override
    {
        appendSnapshotState(out);
    }

    /// The original card: its one DAC is the source (centred). The four-DAC
    /// card: a native-stereo source, DACs 0 + 2 left, 1 + 3 right.
    AudioSource* audioSource() override
    {
        return variant_ == Variant::MegaAudio ? static_cast<AudioSource*>(&quad_)
                                              : static_cast<AudioSource*>(&dacs_[0]);
    }
    Dac8Audio& dac(int i = 0) { return dacs_[i]; }
    /// The CPU-side latch of DAC `i` (what a snapshot carries).
    uint8_t code(int i) const { return codes_[i]; }

    void  setSampleRate(uint32_t hz);
    void  setVolume(float v);
    float getVolume() const;
    void  setMuted(bool m);
    bool  isMuted() const;

private:
    bool panelCapable() const override { return variant_ == Variant::MegaAudio; }
    /// The four DACs as one stereo source: each rendered by its own
    /// Dac8Audio (box filter, its own DC blocker) over ONE replay position
    /// (`Dac8Audio::fillTogether`: a bus cycle reaches the same output
    /// sample on both sides), even DACs summed left and odd ones right,
    /// then the card's volume. The mono path (a host that
    /// asks for one channel) mixes all four, as the card's mono setting.
    class QuadSource : public AudioSource, public RateAware
    {
    public:
        explicit QuadSource(SamCard& owner);
        void fillAudioBuffer(float* output, int frameCount) override;
        bool fillAudioBufferStereo(float* left, float* right, int frameCount) override;
        void setSampleRate(uint32_t hz) override;
        void  setVolume(float v);
        float getVolume() const { return volume_.load(std::memory_order_relaxed); }
        void  setMuted(bool m)  { muted_.store(m, std::memory_order_relaxed); }
        bool  isMuted() const   { return muted_.load(std::memory_order_relaxed); }
    private:
        SamCard&           owner_;
        Dac8Audio::ReplayClock clock_;      // audio thread only: the four DACs' one cursor
        std::atomic<float> volume_{1.0f};
        std::atomic<bool>  muted_{false};
    };

    Variant       variant_;
    M6502*        cpu_ = nullptr;
    Dac8Audio     dacs_[kMaxDacs];
    uint8_t       codes_[kMaxDacs] = { 0, 0, 0, 0 };
    StockTimeline timeline_;
    QuadSource    quad_{*this};
};

} // namespace pom2

#endif // POM2_SAM_CARD_H
