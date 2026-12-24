// POM2 — GPL-3.0-or-later
// Street Electronics Echo+: [D] MAME a2mockingboard.cpp @ mame0289: config
// :210-220, read/write_cnxx :307-310 / :360-363, via1_out_b :453-472,
// read/write_c0nx :582-601. One VIA drives two AY8913s; TSP5220C at C0n0.
#pragma once
#include "EchoPlusSpeechFilter.h"
#include "SlotPeripheral.h"
#include "AudioSource.h"
#include "Ay3_8910.h"
#include "AyPsgSynth.h"
#include "EventRing.h"
#include "Via6522.h"
#include "Tms5220.h"
#include <array>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>
class M6502;
/// The 1984 ECHO+ (stereo jack, "FREQ" trimmer). "[A] schematic" here and in
/// the .cpp is markadev's trace of a real board ("captured by Mark Aikens",
/// 2024-07-22, markadev.github.io/AppleII-RevEng, page image; its author gives
/// no guarantee) with his photos; the disks and other photos are Street
/// Electronics' own, on mirrors.apple2.org.za (Interface Cards/Speech/Street
/// Echoplus). The 1987 board is another card: mono, no trimmer, a 74LS92
/// clock. Chip: TMS5220C on markadev's board and the 1987 one; [F] a 1984
/// board's reads "TMS5220NL" with a separate "C". The TMS5220's /INT pin is
/// not connected ([A] schematic): speech never interrupts.
class EchoPlusTMS5220Card : public SlotPeripheral {
public:
    static constexpr int kDefaultSlot = 2;
    explicit EchoPlusTMS5220Card(int slot = kDefaultSlot);
    ~EchoPlusTMS5220Card() override;
    int getSlot() const { return slot_; }
    std::string_view name() const override { return "Echo+ (TMS5220 + 2×AY)"; }
    uint8_t slotRomRead(uint8_t offset) override;
    void slotRomWrite(uint8_t offset, uint8_t value) override;
    /// The debugger's view: the 6522 behind every 16-byte window, with
    /// nothing acknowledged or clocked (`Via6522::peek`); its counters as of
    /// the last instruction boundary (MockingboardCard::peekSlotRom).
    bool peekSlotRom(uint8_t offset, uint8_t& out) const override;
    bool slotPageIsRegisters() const override { return true; }   // never patched as ROM
    uint8_t deviceSelectRead(uint8_t offset) override;
    void deviceSelectWrite(uint8_t offset, uint8_t value) override;
    AudioSource* audioSource() override;
    void setCpu(M6502* cpu);
    void setCpuClock(double hz) override;
    void setMachineCpuClock(double hz) override;
    void setStandardClock(double hz) override;
    void advanceCycles(int cycles) override;
    void onReset() override;
    void onPowerCycle() override;
    void onUnplug() override;
    void onTimeJump() override;
    void setSampleRate(uint32_t hz);
    void setVolume(float value);
    float getVolume() const;
    void setMuted(bool value);
    bool isMuted() const;
    void appendSnapshotState(std::vector<uint8_t>& out) const override;
    /// The session form: appendSnapshotState with its HOST-side fields (the
    /// PSG synthesisers, the host-sample phase, the DC blockers) written
    /// neutral, so a session depends on the machine alone and not on the
    /// speed menu's pacing (EchoPlusTMS5220Snapshot.cpp). Same layout; loaded
    /// by loadSnapshotState.
    void appendSessionState(std::vector<uint8_t>& out) const;
    void loadSnapshotState(const uint8_t* data, std::size_t len) override;
    /// The machine side of the blob, as a replay must arrive on it: the
    /// TMS5220, the 6522 (its PB7 and port-A latch included: this blob
    /// carries them), the AYs' registers and the two machine-cycle phases.
    /// Never the PSG synthesis, the host-sample phase or the DC blockers
    /// (EchoPlusTMS5220Snapshot.cpp).
    void appendReplayWitness(std::vector<uint8_t>& out) const override;
    struct Snap { uint8_t tmsStatus, tmsLastWrite, ayRegs[2][16]; };
    Snap snapshot() const;
private:
    struct AudioSrc;
    void resetCard(bool powerCycle);
    std::unique_ptr<AudioSrc> audio_;
    int slot_;
    mutable std::mutex mtx_;
    M6502* cpu_ = nullptr;
    uint64_t lastCycle_ = 0;
    pom2::Tms5220 speech_;
    /// The card's own latches around the chip (deviceSelectRead / Write).
    bool rsHigh_ = true, heldValid_ = false;
    uint8_t held_ = 0;            ///< 0 while !heldValid_ (canonical snapshots)
    pom2::EchoPlusSpeechFilter speechFilter_;   ///< host side
    pom2::Via6522 via_;
    pom2::Ay3_8910 ay_[2];
    pom2::ay::ChipSynthState synth_[2];
    /// MAME's default 20 Hz speaker high-pass on each PSG side (AyPsgSynth.h
    /// DcBlocker; the Mockingboard and the Phasor run the same one). The AY
    /// channel model is unipolar: without it every note and volume write
    /// stepped a DC offset (bug hunt 2026-11-01). Rendered on the CPU thread
    /// with the samples, so guarded by mtx_; not snapshotted (filter history).
    pom2::ay::DcBlocker psgDc_[2];
    pom2::EventRing<std::array<float, 2>> pcm_;   // the mixer's side frees nothing
    double cpuHz_ = 1022727, busHz_ = 1022727;
    /// The paced clock as last given, at any pacing (slow motion down to
    /// 0.1 % included): k and the host-sample spacing, never the guest's time.
    double pacedHz_ = 1022727;
    double machineCpuHz_ = 0; // VIA divider, speech, pacing k; zero keeps standalone hosts' clock
    bool busClockSet_ = false;
    double viaPhase_ = 0, speechPhase_ = 0, samplePhase_ = 0;
    /// Faster than x1 (HostPacing.h): the speech level averaged over the
    /// host sample being built, and the part of it covered. Host side only:
    /// not in the snapshot (a restore starts the sample's average afresh).
    double speechAcc_ = 0, speechWeight_ = 0;
    /// The AYs' part of the host sample being built: each chip's integral up
    /// to samplePhase_ == psgDone_. A register write lands inside the sample
    /// it falls in, as on the Mockingboard. Host side only, as above.
    float psgAcc_[2] = {0, 0};
    double psgDone_ = 0;
    bool settleEnv_ = false;   ///< a restore: settleRestoredEnvelope at the next render
    void integratePsg(double toPhase);
    void clearSampleInProgress() { speechAcc_ = speechWeight_ = psgDone_ = 0; psgAcc_[0] = psgAcc_[1] = 0; }
    /// The span's speech steps (cycle offset, level BEFORE the step), from
    /// advance()'s machine-time pass for its host pass. Scratch.
    std::vector<std::pair<double, int16_t>> steps_;
    uint32_t rate_ = kAudioSampleRate;
    int16_t lastSpeech_ = -1;
    uint8_t lastWrite_ = 0;
    float volume_ = 0.7f;
    bool muted_ = false;
    void sync();
    void syncAt(uint64_t now);
    uint64_t boundaryNow() const;   // "now" at the instruction boundary; cpu_ set
    void advance(uint64_t cycles);
    void applyPsgControl();
};
