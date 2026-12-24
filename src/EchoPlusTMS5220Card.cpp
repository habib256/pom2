// POM2 — GPL-3.0-or-later. The 1984 stereo ECHO+; hardware map and sources in the header.
#include "EchoPlusTMS5220Card.h"
#include "M6502.h"
#include "ByteIO.h"
#include "HostPacing.h"
#include <algorithm>
#include <cmath>
#include <cstring>

struct EchoPlusTMS5220Card::AudioSrc : AudioSource, RateAware {
    EchoPlusTMS5220Card& card;
    explicit AudioSrc(EchoPlusTMS5220Card& c) : card(c) {}
    void setSampleRate(uint32_t hz) override { card.setSampleRate(hz); }
    // The CPU side makes exactly rate_ samples per emulated second and this
    // side eats one per output sample, so a backlog built while emulation ran
    // ahead (disk turbo, --cpu-max, speed > 1x) never drained: speech and the
    // AYs stayed ~186 ms (the 8192 cap) late for the rest of the session.
    // Snap a backlog past 100 ms back to 50 ms, the way Dac8Audio re-anchors
    // a producer that got 2x its lead ahead.
    void trimBacklog() {
        const std::size_t maxLead = card.rate_ / 10, keep = card.rate_ / 20;
        if (card.pcm_.size() > maxLead)
            card.pcm_.drop_front(card.pcm_.size() - keep);
    }
    void fillAudioBuffer(float* out, int count) override {
        std::lock_guard<std::mutex> lock(card.mtx_);
        for (int i = 0; i < count; ++i) {
            const float sample = card.pcm_.empty() ? 0 : (card.pcm_.front()[0] + card.pcm_.front()[1]) * 0.5f;
            if (!card.pcm_.empty()) card.pcm_.pop_front();
            out[i] = card.muted_ ? 0 : sample * card.volume_;
        }
        trimBacklog();
    }
    bool fillAudioBufferStereo(float* left, float* right, int count) override {
        std::lock_guard<std::mutex> lock(card.mtx_);
        for (int i = 0; i < count; ++i) {
            const auto sample = card.pcm_.empty() ? std::array<float, 2>{} : card.pcm_.front();
            if (!card.pcm_.empty()) card.pcm_.pop_front();
            left[i] = card.muted_ ? 0 : sample[0] * card.volume_;
            right[i] = card.muted_ ? 0 : sample[1] * card.volume_;
        }
        trimBacklog();
        return true;
    }
};
EchoPlusTMS5220Card::EchoPlusTMS5220Card(int slot) : audio_(std::make_unique<AudioSrc>(*this)), slot_(slot) { resetCard(true); }
EchoPlusTMS5220Card::~EchoPlusTMS5220Card() = default;
AudioSource* EchoPlusTMS5220Card::audioSource() { return audio_.get(); }
void EchoPlusTMS5220Card::onReset() { resetCard(false); }
void EchoPlusTMS5220Card::onPowerCycle() { resetCard(true); }
void EchoPlusTMS5220Card::resetCard(bool powerCycle) {
    std::lock_guard<std::mutex> lock(mtx_);
    // RESET between two instructions: Memory has already counted the last
    // one, M6502 still carries its cycles, so getCycleCountNow() overshoots
    // "now" by them — the correction advanceCycles applies (same fix as
    // MockingboardCard::resetCard). The 6522 keeps its counters through RES
    // ([B] W65C22 data sheet § 3.9), so a warm reset catches it up to the
    // TRUE now first and re-anchors there; the overshoot left a free-running
    // T1/T2 2-7 cycles behind the CPU for good (bug hunt 2026-11-17).
    const uint64_t now = cpu_ ? cpu_->getCycleCountNow() -
        static_cast<uint64_t>(std::max(0, cpu_->getCurrentInstructionCycles())) : 0;
    if (cpu_ && !powerCycle) syncAt(now);
    // The TMS5220C has no RESET pin — only its software Reset command ($70)
    // and power-up reset it. [B] TI TMS5220 VSP Data Manual (June 1981, page
    // image) § 11.2 p. 13: the pinout has no reset input; § 7 p. 7: Power-Up
    // Clear. [D] MAME tms5220.cpp:28-46 (pinout) and a2mockingboard.cpp:273-280
    // (reset_from_bus: the VIA and the AYs only) @ mame0289. Ctrl-Reset used
    // to cut an utterance mid-word and clear its FIFO and status.
    if (powerCycle) {
        speech_.reset();
        pcm_.clear(); speechPhase_ = samplePhase_ = 0; clearSampleInProgress();
        lastSpeech_ = -1; lastWrite_ = 0; heldValid_ = false; held_ = 0;
        speechFilter_.reset();
        for (auto& dc : psgDc_) { dc.setRate(rate_); dc.reset(); }
    }
    // [A] schematic: /RES presets U10A (the /RS toggle) and pulls both AYs'
    // /RESET low through D1; U10B (the held write) is not on /RES.
    rsHigh_ = true;
    via_.reset(powerCycle);
    for (int i = 0; i < 2; ++i) { ay_[i].reset(); synth_[i] = {}; }
    if (powerCycle) viaPhase_ = 0;   // a warm reset keeps the clock's phase
    lastCycle_ = now;
    assertIrq(false);
}
void EchoPlusTMS5220Card::onUnplug() { resetCard(true); }
// A snapshot whose counter is AHEAD and brings no blob for this card left
// lastCycle_ in the past: the next access rendered the whole gap sample by
// sample under the machine lock — 14 s of host time per ten emulated minutes
// — and ran the 6522 through it (bug hunt 2026-11-18; MockingboardCard has
// the same anchor). At the instruction boundary, as resetCard.
void EchoPlusTMS5220Card::onTimeJump() {
    std::lock_guard<std::mutex> lock(mtx_);
    pcm_.clear();
    if (cpu_) lastCycle_ = boundaryNow();
}
uint64_t EchoPlusTMS5220Card::boundaryNow() const {
    return cpu_->getCycleCountNow() -
        static_cast<uint64_t>(std::max(0, cpu_->getCurrentInstructionCycles()));
}
void EchoPlusTMS5220Card::setCpu(M6502* cpu) {
    std::lock_guard<std::mutex> lock(mtx_);
    cpu_ = cpu; lastCycle_ = cpu ? boundaryNow() : 0;
}
void EchoPlusTMS5220Card::setCpuClock(double hz) {
    std::lock_guard<std::mutex> lock(mtx_);
    // No sync() here: the setters run BETWEEN instructions (setVideoStandard,
    // applyAcceleratorClock per chunk, Slot Config Apply), where
    // getCycleCountNow() still counts the last instruction, so a sync pushed
    // the VIA, speech and PSG past "now" and the next advanceCycles re-counted
    // the overlap (bug hunt 2026-11-01). advanceCycles has already brought the
    // card to the instruction boundary; the new clock applies from there, as
    // on the Mockingboard and the Phasor.
    // The paced clock for the host side (k and the host-sample spacing) is
    // taken at ANY pacing: the 100 kHz floor below refused slow motion at
    // 1 %, 0.25 % and 0.1 % (10 227 / 2 557 / 1 023 Hz), k stayed 1 and the
    // card spoke in x1-pitch fragments (PorteParoleCard keeps its paced
    // clock the same way). The floor still guards cpuHz_, the clock a host
    // that never gives a machine clock times the 6522 and the speech by.
    if (std::isfinite(hz) && hz > 0) pacedHz_ = hz;
    if (std::isfinite(hz) && hz >= 100000 && hz <= 1000000000) {
        cpuHz_ = hz; if (!busClockSet_) busHz_ = hz;
    }
}
void EchoPlusTMS5220Card::setMachineCpuClock(double hz) {
    std::lock_guard<std::mutex> lock(mtx_);
    // No sync here, for the same instruction-boundary reason as setCpuClock.
    if (std::isfinite(hz) && hz >= 100000 && hz <= 1000000000)
        machineCpuHz_ = hz;
}
void EchoPlusTMS5220Card::setStandardClock(double hz) {
    std::lock_guard<std::mutex> lock(mtx_);
    if (std::isfinite(hz) && hz >= 100000 && hz <= 10000000) {
        busHz_ = hz; busClockSet_ = true;   // no sync(): see setCpuClock
    }
}
void EchoPlusTMS5220Card::setSampleRate(uint32_t hz) {
    std::lock_guard<std::mutex> lock(mtx_);
    if (hz < 8000 || hz > 192000 || hz == rate_) return;
    rate_ = hz; samplePhase_ = 0; clearSampleInProgress(); pcm_.clear();
    for (auto& dc : psgDc_) { dc.setRate(rate_); dc.reset(); }
}
void EchoPlusTMS5220Card::setVolume(float v) { std::lock_guard<std::mutex> l(mtx_); volume_ = std::isfinite(v) ? std::clamp(v, 0.0f, 2.0f) : 0; }
float EchoPlusTMS5220Card::getVolume() const { std::lock_guard<std::mutex> l(mtx_); return volume_; }
void EchoPlusTMS5220Card::setMuted(bool v) { std::lock_guard<std::mutex> l(mtx_); muted_ = v; }
bool EchoPlusTMS5220Card::isMuted() const { std::lock_guard<std::mutex> l(mtx_); return muted_; }
void EchoPlusTMS5220Card::sync() {
    if (!cpu_) return;
    syncAt(cpu_->getCycleCountNow() + 1);
}
void EchoPlusTMS5220Card::syncAt(uint64_t now) {
    if (now > lastCycle_) advance(now - lastCycle_);
    else if (lastCycle_ - now > 1024) pcm_.clear();
    lastCycle_ = now;
}
void EchoPlusTMS5220Card::advanceCycles(int cycles) {
    std::lock_guard<std::mutex> lock(mtx_);
    // Memory has advanced its counter, while M6502 still carries the
    // instruction's cycles. Apply the same correction as Mockingboard.
    if (cpu_ && cycles > 0) {
        const uint64_t now = cpu_->getCycleCountNow();
        syncAt(now >= uint64_t(cycles) ? now - uint64_t(cycles) : 0);
    }
    else if (cycles > 0) { advance(uint64_t(cycles)); lastCycle_ += uint64_t(cycles); }
}
void EchoPlusTMS5220Card::advance(uint64_t cycles) {
    const double ticks = double(cycles) * busHz_ /
        (machineCpuHz_ > 0 ? machineCpuHz_ : cpuHz_) + viaPhase_;
    const auto whole = uint64_t(ticks);
    viaPhase_ = ticks - double(whole);
    for (uint64_t left = whole; left;) {
        const int batch = int(std::min<uint64_t>(left, 1000000));
        via_.advance(batch); left -= uint64_t(batch);
    }
    assertIrq(via_.irqOut());
    // The TSP5220C keeps its own time: [D] MAME a2mockingboard.cpp:217 @
    // mame0289 clocks it at a fixed 640 kHz (8 kHz samples), not from the bus or the
    // 6502. [B] TI TMS5220 VSP Data Manual (preliminary, June 1981; OCR),
    // "System Clock" and App. A (printed p. 14): an internal RC oscillator
    // completed by an external R (120-200 kOhm + 10 pF for 8 kHz), 640 kHz
    // nominal, 576-704 kHz allowed (recommended conditions), trimmed by
    // reading ROMCLK = 160 kHz; the manual shows no crystal option. So the
    // 8 kHz is trimmed, not crystal-exact. [A] The 1984 board's own R, by its
    // schematic and photo: R19 390k in parallel with the trimmer RV3 500k
    // ("FREQ"), to -5 V. [F] The frequency it was set to: settled by a
    // counter on ROMCLK of an untouched card.
    // So its 8 kHz steps count the MACHINE clock — an accelerator's, never
    // the speed menu's pacing (2026-11-30: under x2 the chip ran at half the
    // guest's time, and a session saved at one pacing was another timeline at
    // the next). The host samples stay on the paced clock: they are output.
    const double speechHz = machineCpuHz_ > 0 ? machineCpuHz_ : cpuHz_;
    // The speed menu's pacing k (HostPacing.h): a host sample spans k times
    // the emulated time it spans at x1, so the AYs advance k times as many
    // ticks per sample and the TMS5220's 8 kHz steps are averaged over it
    // rather than picked (one pick in k would fold the steps' images into
    // the audible band). x2 is then twice the tempo and an octave up for
    // the whole card — the TMS5220 already was, the AYs kept their pitch
    // until 2026-11-30. At x1 (k exactly 1) every sample is what it was.
    // The paced clock as given (pacedHz_, any pacing) once a machine clock
    // says what it paces; a host that gives only setCpuClock keeps cpuHz_.
    const double hostHz = machineCpuHz_ > 0 ? pacedHz_ : cpuHz_;
    const double pacing = pom2::hostPacing(hostHz, machineCpuHz_);
    const bool squeeze = pacing > 1.0;
    // MACHINE time first, on its own: the chip's 8 kHz steps at the cycle
    // offsets they fall on in this span. Until 2026-11-30 (pacing_invisible)
    // one loop cut the span at both the speech steps and the HOST samples,
    // whose spacing is the paced clock's: the phase accumulated in different
    // pieces at x1 and x2, and the guest-visible chip (TALK STATUS, BUFFER
    // LOW / EMPTY, /READY, /INT) could step at another instant. Its steps now
    // depend on the machine's cycles alone; the host pass below only reads
    // where they fell.
    steps_.clear();
    const auto stepSpeech = [&](double offset) {
        const int16_t before = lastSpeech_;
        speech_.process(&lastSpeech_, 1);
        if (lastSpeech_ != before) steps_.push_back({offset, before});
        if (heldValid_ && speech_.ready()) { heldValid_ = false; speech_.write(held_); held_ = 0; }
    };
    double left = double(cycles), at = 0;
    while (left > 0) {
        const double toStep = (1 - speechPhase_) * speechHz / 8000;
        if (toStep > left) { speechPhase_ += left * 8000 / speechHz; break; }
        at += toStep; left -= toStep;
        speechPhase_ = 0;
        stepSpeech(at);
    }
    if (speechPhase_ >= 1 - 1e-10) {      // landed a hair short of a step
        speechPhase_ = 0;
        stepSpeech(double(cycles));
    }
    // HOST samples second — output only, at the paced clock (HostPacing.h):
    // the speech level in force at each instant is the value before the next
    // recorded step, or the current one past the last. Nothing here reaches
    // the chip or the record.
    speechFilter_.setRate(double(rate_) / pacing);   // the pacing shifts the corner too
    std::size_t k = 0;
    double t = 0;
    left = double(cycles);
    auto levelNow = [&] { return k < steps_.size() ? steps_[k].second : lastSpeech_; };
    constexpr std::size_t kMaxQueue = 8192;
    while (left > 0) {
        // A full queue takes nothing more until the audio thread drains it.
        // Rendering on would only push its oldest samples out, and under slow
        // motion that is unbounded work: at 0.1 % one CPU cycle spans ~43
        // host samples, so the disk turbo's million cycles a tick rendered
        // ~43 million of them under the machine lock, all but the last 8 192
        // thrown away. The phase still moves on, so the samples made once
        // there is room again fall where they would have; only the AYs'
        // generators and the DC blockers wait. Host side: nothing here
        // reaches the chip or the record.
        if (pcm_.size() >= kMaxQueue) {
            const double ahead = samplePhase_ + left * rate_ / hostHz;
            if (ahead >= 1) {
                samplePhase_ = ahead - std::floor(ahead);
                clearSampleInProgress();
                break;
            }
        }
        const double toEvent = k < steps_.size() ? std::max(0.0, steps_[k].first - t) : left;
        const double delta = std::min({left, toEvent, (1 - samplePhase_) * hostHz / rate_});
        if (squeeze) {
            const double w = delta * rate_ / hostHz;
            const int16_t level = levelNow();
            speechAcc_ += (level == -1 ? 0.0 : double(level)) * w;
            speechWeight_ += w;
        }
        samplePhase_ += delta * rate_ / hostHz;
        left -= delta; t += delta;
        while (k < steps_.size() && t >= steps_[k].first - 1e-12) ++k;
        if (samplePhase_ >= 1 - 1e-10) {
            samplePhase_ = std::max(0.0, samplePhase_ - 1);
            integratePsg(1);
            const float step = float(busHz_ * pacing / (8 * rate_));
            const float psgLeft = psgAcc_[0] * (1 / step), psgRight = psgAcc_[1] * (1 / step);
            const int16_t level = levelNow();
            float speech = level == -1 ? 0 : float(level) / 32768;
            if (squeeze && speechWeight_ > 0) speech = float(speechAcc_ / speechWeight_ / 32768);
            clearSampleInProgress();
            speech = float(speechFilter_.process(speech));
            // The PSG side only: the TMS5220's own output is already bipolar.
            const float acLeft  = psgDc_[0].process(psgLeft / 6);
            const float acRight = psgDc_[1].process(psgRight / 6);
            // [A] schematic: each AY reaches its own side through 68k and the
            // other through 200k (R7/R8, R13/R14) into the same 13k feedback;
            // the speech reaches both alike (R16, R17, 43k).
            constexpr float kCross = 68.0f / 200.0f;
            // [F] The speech level against the AYs' (0.7, and /6 above): tuned.
            // The board's resistors and nominal chip levels ([B] TI manual
            // § 8.3, GI 1982 p. 5-19) suggest about half as much speech.
            // Settled by: a line recording of a card playing both.
            pcm_.push_back({std::clamp(speech * 0.7f + acLeft + kCross * acRight, -1.0f, 1.0f),
                            std::clamp(speech * 0.7f + acRight + kCross * acLeft, -1.0f, 1.0f)});
            if (pcm_.size() > kMaxQueue) pcm_.pop_front();
        }
    }
}
uint8_t EchoPlusTMS5220Card::deviceSelectRead(uint8_t) {
    // [A] schematic: A0-A3 go to the 6522 alone, so all of $C0n0-$C0nF is this
    // port, and U10A (74C74) inverts /RS as each read ends. A read made with
    // /RS high finds the undriven bus; the next one finds the chip.
    // [C] Street's own code reads twice and keeps the second (Sound Program
    // disk, SOUND2 $5BD5-$5BE7). [D] MAME a2echoii.cpp @ mame0289, the same
    // latch on the Echo II.
    // [C] D4-D0 read 1: SOUND2 $5B49-$5B4E takes the second read of an idle
    // card, AND #$9F / CMP #$1F. [B] TI manual § 5.4 p. 5: three status bits
    // (TS/BL/BE). [F] $FF for the first read: a 4.7k pack is fitted on that bus
    // on one photographed board and absent on another; settled by a read.
    std::lock_guard<std::mutex> lock(mtx_); sync();
    const bool chip = !rsHigh_;
    rsHigh_ = !rsHigh_;
    return chip ? uint8_t(0x1F | speech_.status()) : uint8_t(0xFF);
}
void EchoPlusTMS5220Card::deviceSelectWrite(uint8_t, uint8_t value) {
    // [A] schematic: the byte sits in U9 (74xx373) and U10B holds /WS low until
    // /READY, so a byte written to a full FIFO goes in when room appears; a
    // second one written meanwhile replaces it. The 6502 is never stalled (RDY
    // is not connected). [F] Reads made while a byte is held (/RS and /WS both
    // low, U9 on the chip's bus) answer as usual here: settled by a card.
    std::lock_guard<std::mutex> lock(mtx_); sync();
    lastWrite_ = value;
    if (speech_.ready()) speech_.write(value);
    else { held_ = value; heldValid_ = true; }
}
uint8_t EchoPlusTMS5220Card::slotRomRead(uint8_t offset) {
    std::lock_guard<std::mutex> lock(mtx_); sync();
    const auto result = via_.read(offset & 15); assertIrq(via_.irqOut()); return result;
}
bool EchoPlusTMS5220Card::peekSlotRom(uint8_t offset, uint8_t& out) const {
    std::lock_guard<std::mutex> lock(mtx_);
    out = via_.peek(offset & 15);
    return true;
}
void EchoPlusTMS5220Card::slotRomWrite(uint8_t offset, uint8_t value) {
    std::lock_guard<std::mutex> lock(mtx_); sync();
    if (via_.write(offset & 15, value) & 3) applyPsgControl();
    assertIrq(via_.irqOut());
}
// The AYs up to `toPhase` of the host sample in progress, with the registers
// they have now: called before a write changes them, and at the sample's end.
void EchoPlusTMS5220Card::integratePsg(double toPhase) {
    const double hostHz = machineCpuHz_ > 0 ? pacedHz_ : cpuHz_;
    const float step = float(busHz_ * pom2::hostPacing(hostHz, machineCpuHz_) / (8 * rate_));
    // AY-3-8910 or -8913 counters: the process-wide choice (AUDIO-014).
    const pom2::ay::Voicing voicing = pom2::ay::voicing();
    const float ticks = std::max(0.0f, float(toPhase - psgDone_)) * step;
    for (int i = 0; i < 2; ++i) {
        if (settleEnv_) pom2::ay::settleRestoredEnvelope(synth_[i], ay_[i].regs, voicing);
        if (ticks > 0) psgAcc_[i] += pom2::ay::integrateChipTicks(synth_[i], ay_[i].regs, ticks, voicing);
    }
    settleEnv_ = false;
    psgDone_ = toPhase;
}
void EchoPlusTMS5220Card::applyPsgControl() {
    integratePsg(samplePhase_);
    const auto pb = via_.readPortB(), pa = via_.readPortA();
    // Only a READ drives the AY bus; after any other function (and with
    // neither chip selected, or in reset) it floats back high at once —
    // mb-audit TestAYReadHiZ, the rule MockingboardCard and PhasorCard
    // follow. Holding the last READ forever made a later DDRA=0 port-A read
    // return a stale register (bug hunt 2026-11-01). Both selected: the
    // last one wins, as in MAME (its "fight for the latch" TODO,
    // a2mockingboard.cpp:462 @ mame0289).
    // PB4 selects ay_[0] (left), PB3 ay_[1] (right), ACTIVE LOW. [B] GI 1982
    // Data Catalog p. 5-19 (page image), AY-3-8913 pin 24: "This input signal
    // goes low to enable the PSG", internal pull-down; [A] schematic: PB3 and
    // PB4 go straight to the two pins 24. [D] MAME a2mockingboard.cpp @ mame0289
    // selects on high: AMONT FAUX. [C] Street's demo (ECHO+ disk 1,
    // SOUND.DEMO1) drives PB4 low for its "LEFT SPEAKER", as the Phasor's
    // Echo+ mode has it; the schematic draws that chip on the other channel.
    // [F] Which speaker: settled by that demo on a card. [F] An undriven
    // PB3/PB4 is taken as pulled down by the AY, which plays Mockingboard code
    // with DDRB = $07: settled by such a program on a card.
    const uint8_t high = uint8_t(via_.portBOut & via_.ddrB);
    uint8_t bus = 0xFF;
    for (int i = 0; i < 2; ++i) {
        if ((pb & 4) && (high & (0x10 >> i))) continue;
        const auto result = ay_[i].applyControl(pa, pb);
        if (result == pom2::Ay3_8910::ResetOnly) synth_[i] = {};
        if (result == pom2::Ay3_8910::Wrote && ay_[i].latchedAddr == 13) synth_[i].envRetrigger = true;
        if (result == pom2::Ay3_8910::Read) bus = ay_[i].busOut;
    }
    via_.setPortAInput(bus);
}
EchoPlusTMS5220Card::Snap EchoPlusTMS5220Card::snapshot() const {
    std::lock_guard<std::mutex> lock(mtx_);
    auto copy = speech_;
    Snap result{}; result.tmsStatus = copy.status(); result.tmsLastWrite = lastWrite_;
    for (int i = 0; i < 2; ++i) std::memcpy(result.ayRegs[i], ay_[i].regs, 16);
    return result;
}
