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

// MountainMusicSystem — the Mountain Computer (first Mountain Hardware)
// MusicSystem, 1980: sixteen digital oscillators on two cards in two
// consecutive slots, joined by a ribbon cable. The alphaSyntauri and the
// Soundchaser synthesizers are keyboards for this pair.
//
// [B] throughout, unless a line says otherwise: MusicSystem Operating Manual,
// ch. IX "The Hardware Model" and its Reference Section, pp. IX-9 to IX-18
// (archive.org Mountain_Computer_Music_System_Operating_Manual; the register
// table p. IX-17 read on the page image, the rest on the text layer).
//
//   slot S, the analog card (MusicSystemCard1)
//     $C0n0  read   interrupts off            $C0n1  read   interrupts on
//     $Cn00  read   bit 7 light pen, bits 4-0 "random number"
//     $Cn00  write  overall volume, 0-255
//   slot S+1, the digital card (MusicSystemCard2), all write only
//     $C0n0         DMA off
//     $C0n1  twice  DMA on; the second within 100 us of the first
//     $Cn20+2i / $Cn21+2i   oscillator i: waveform page / amplitude
//     $Cn00+2i              oscillator i: frequency, integer part
//     $Cn01-$Cn1F odd       fraction, of oscillator 1-15 then 0 ($1F)
//
//  * An oscillator is a 16-bit pointer (8.8) into a 256-byte waveform page of
//    the APPLE'S OWN memory. The card fetches one byte every 2 us by DMA, so
//    each oscillator every 32: 32 bus cycles, 31 960 Hz on an NTSC machine
//    ("Sample rate is 32k Hz", App. F). The pointer moves on AFTER the fetch.
//  * $80 is zero, $FF the positive peak, $01 the negative one, and $00 is
//    "as if the value was 1".
//  * Even oscillators are LEFT, odd ones RIGHT. [D] MAME a2mcms.cpp @ 3b0cabaf
//    has them the other way round: not followed. [C] The card's own Music
//    Player labels Fur Elise's melody RIGHT and its bass LEFT, and that is
//    where they come out here (musicsystem_probe, 2026-12-28).
//  * "The DMA uses every other memory cycle, the processor runs programs at
//    half normal speed": cpuSpeedMultiplier() is 0.5 while it is on. MAME
//    does not model it.
//  * An indexed store reaches $C0n1 twice (the 6502's phantom read) and is
//    enough to start the card, so a read counts as a reference here; "you
//    must NEVER READ these two locations". [F] That a read of $C0n0 stops it.
//  * RESET turns the DMA off. [D] MAME: the interrupts too; the manual is
//    silent.
//  * Interrupts: [B] p. IX-27 (page image): every 8 ms, "derived from the
//    Apple's timing crystal, it is not exactly 8 ms", 122 a second. The
//    count is inferred, no document prints it: 8192 bus cycles, 256 of the
//    card's 32-cycle scans, is 122.07 a second at the manual's 1 MHz and
//    8.01 ms on NTSC. A photo of card 1 (Apple II
//    Documentation Project) shows U15, read as a CD4040BE, beside jumper pads 1-6
//    and 13. [B] TI SCHS030D: a 12-stage binary counter, pin 13 = Q8, 256 counts.
//    That the pads carry its pin numbers is inferred. [F] Its input (pin 10) and
//    which pad is the factory jumper; settled by continuity on a card. [B] Its
//    rate: "shipped with an interrupt rate of one interrupt per 8 milliseconds"
//    (manual, Time Units). The jumper is not modelled.
//  * [C] Nothing acknowledges the interrupt: alphaPlus's handler ($0ED6 of
//    ALPHA PLUS.006.OBJ0) touches no card address before its RTI, so the line
//    falls by itself. [F] After how long. It must outlast the longest
//    instruction at half speed (7 x 2 cycles) or ticks would be lost, and end
//    before any handler does, or one tick would be taken twice: the Monitor's
//    way to ($03FE), LDA $45 and RTI alone are 39 cycles. 32 here, one scan. MAME's 10 us is
//    shorter than an instruction. Settled by: a scope on /IRQ.
//  * The "random number" is the low five bits of the last address fetched;
//    it stands still while the DMA is off. Bits 6-5 read 0: "if the PEEK
//    returns a value less than 128, that value can be used as the random
//    number". [D] The whole $Cn00 page answers (MAME).
//  * [F] Registers and pointers at power-on, RAM on the card. [D] MAME starts
//    the frequencies at $0040 because the card's own detection sets none and
//    expects the pointers to move; done the same.
//
// Not modelled: DMA off within 500 us of on ([B] p. IX-16 forbids it); the
// light pen (bit 7 reads 0); a DMA fetch from $C000-$C0FF, which would throw
// soft switches on the real bus, reads POM2's side-effect-free view
// (Memory::peekCpuView).
//
// All state lives in card 1; card 2 is its register file at the other end of
// the cable. Either one alone is inert.

#ifndef POM2_MOUNTAIN_MUSIC_SYSTEM_H
#define POM2_MOUNTAIN_MUSIC_SYSTEM_H

#include "MusicSystemAudio.h"
#include "SlotBusClock.h"
#include "SlotPeripheral.h"

#include <array>
#include <cstdint>
#include <vector>

class M6502;
class Memory;

namespace pom2 {

class MusicSystemCard1 : public SlotPeripheral
{
public:
    static constexpr int kOscillators     = 16;
    static constexpr int kFetchCycles     = 2;      ///< bus cycles a DMA fetch
    static constexpr int kIrqPeriodCycles = 8192;   ///< see the header
    static constexpr int kIrqPulseCycles  = 32;     ///< see the header
    static constexpr int kArmMicros       = 100;    ///< between the two writes

    struct Oscillator {
        uint16_t frequency = 0x0040;   // 8.8, added to the pointer per fetch
        uint16_t pointer   = 0;        // 8.8 into the waveform page
        uint8_t  page      = 0;
        uint8_t  amplitude = 0;
    };

    std::string_view name() const override { return "MusicSystem (card 1)"; }

    void setMemory(Memory* memory) { memory_ = memory; }

    uint8_t deviceSelectRead(uint8_t low4) override;
    uint8_t slotRomRead(uint8_t low8) override;
    void    slotRomWrite(uint8_t low8, uint8_t v) override;
    bool    peekSlotRom(uint8_t low8, uint8_t& out) const override;
    bool    slotPageIsRegisters() const override { return true; }

    // The far end of the cable (MusicSystemCard2).
    void digitalReference(uint8_t low4);             ///< $C0(S+9)X touched
    void writeOscillator(uint8_t low8, uint8_t v);   ///< $C(S+1)XX written
    void stopDma();

    void advanceCycles(int cycles) override;
    double cpuSpeedMultiplier() const override { return dmaOn_ ? 0.5 : 1.0; }

    void setCpuClock(double hz) override;
    void setMachineCpuClock(double hz) override;
    void setStandardClock(double hz) override;
    double busClockFraction() const override { return clock_.fraction(); }
    void   setBusClockFraction(double f) override { clock_.setFraction(f); }

    void onReset() override;
    void onPowerCycle() override;
    void onUnplug() override { stopDma(); }
    void onTimeJump() override { audio_.restart(); }

    void appendSnapshotState(std::vector<uint8_t>& out) const override;
    void loadSnapshotState(const uint8_t* data, std::size_t len) override;
    /// The whole blob is machine time and the guest's own stores.
    void appendReplayWitness(std::vector<uint8_t>& out) const override { appendSnapshotState(out); }

    AudioSource* audioSource() override { return &audio_; }
    MusicSystemAudio& audio() { return audio_; }
    // The mixer's interface (AudioCoordinator::visitMixerCard).
    void  setCpu(M6502*) {}
    void  setSampleRate(uint32_t hz) { audio_.setSampleRate(hz); }
    void  setVolume(float v) { audio_.setVolume(v); }
    float getVolume() const  { return audio_.getVolume(); }
    void  setMuted(bool m)   { audio_.setMuted(m); }
    bool  isMuted() const    { return audio_.isMuted(); }

    bool dmaOn() const { return dmaOn_; }
    bool interruptsOn() const { return irqOn_; }
    uint8_t overallVolume() const { return volume_; }
    const Oscillator& oscillator(int i) const { return osc_[static_cast<std::size_t>(i)]; }

private:
    void fetch(uint64_t stamp);
    void publishRate();
    void updateIrq() { assertIrq(irqOn_ && irqPhase_ < kIrqPulseCycles); }

    Memory* memory_ = nullptr;

    // Machine state, all of it in the snapshot.
    std::array<Oscillator, kOscillators> osc_{};
    uint8_t volume_     = 0;
    uint8_t random_     = 0;
    bool    dmaOn_      = false;
    bool    irqOn_      = false;
    int     armLeft_    = 0;     // bus cycles left for the second reference
    int     irqPhase_   = 0;     // free-running, 0..kIrqPeriodCycles-1
    int     fetchPhase_ = 0;     // bus cycles towards the next fetch
    int     scan_       = 0;     // the oscillator it is for
    int32_t sum_[2]     = {};    // left, right: this scan so far

    // Host side.
    SlotBusClock     clock_;
    double           pacedHz_ = 0.0, machineHz_ = 0.0;
    uint64_t         busNow_ = 0;   // the audio stamps' axis
    MusicSystemAudio audio_;
};

class MusicSystemCard2 : public SlotPeripheral
{
public:
    std::string_view name() const override { return "MusicSystem (card 2)"; }

    void setMemory(Memory* memory) { memory_ = memory; }

    uint8_t deviceSelectRead(uint8_t low4) override;
    void    deviceSelectWrite(uint8_t low4, uint8_t v) override;
    void    slotRomWrite(uint8_t low8, uint8_t v) override;
    void    onUnplug() override;

private:
    /// Card 1 in the slot below, found at each access: no pointer to dangle.
    MusicSystemCard1* partner() const;
    Memory* memory_ = nullptr;
};

} // namespace pom2

#endif // POM2_MOUNTAIN_MUSIC_SYSTEM_H
