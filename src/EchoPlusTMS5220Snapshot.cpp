// POM2 — GPL-3.0-or-later
#include "EchoPlusTMS5220Card.h"
#include "M6502.h"
#include "ByteIO.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <type_traits>
namespace {
using Synth = pom2::ay::ChipSynthState;
template<class F> void visit(Synth& s, F field) {
    field(s.tickPhase);
    field(s.toneCounter[0]);
    field(s.toneCounter[1]);
    field(s.toneCounter[2]);
    field(s.toneOut[0]);
    field(s.toneOut[1]);
    field(s.toneOut[2]);
    field(s.noiseCounter);
    field(s.noiseLfsr);
    field(s.noiseOut);
    field(s.noisePrescale);
    s.visitEnvelopeTiming(field);
    field(s.envStep);
    field(s.envAttack);
    field(s.envHold);
    field(s.envAlternate);
    field(s.envHolding);
    field(s.lastShape);
    field(s.envRetrigger);
    field(s.lastSeenResetCount);
    field(s.lastSeenEnvWriteCount);
}
void putDouble(std::vector<uint8_t>& bytes, double value) {
    uint64_t bits; std::memcpy(&bits, &value, 8); pom2::byteio::putU64(bytes, bits);
}
double getDouble(pom2::byteio::Reader& r) {
    const auto bits = r.u64(); double value; std::memcpy(&value, &bits, 8); return value;
}
void pack(std::vector<uint8_t>& out, const pom2::Tms5220& speech, const pom2::Via6522& via,
          const pom2::Ay3_8910* ay, const Synth* synth, double viaPhase,
          double speechPhase, double samplePhase, int16_t lastSpeech, uint8_t lastWrite, uint32_t rate) {
    out.insert(out.end(), {'E','T','S',2});
    speech.appendSnapshot(out); via.appendSnapshot(out);
    pom2::byteio::putU8(out, via.t1Pb7); pom2::byteio::putU8(out, via.latchA);
    for (int i = 0; i < 2; ++i) ay[i].appendSnapshot(out);
    for (int i = 0; i < 2; ++i) {
        auto copy = synth[i];
        visit(copy, [&](auto& field) {
            using T = std::decay_t<decltype(field)>;
            uint32_t value;
            if constexpr (std::is_same_v<T,float>) std::memcpy(&value, &field, 4);
            else value = uint32_t(field);
            pom2::byteio::putU32(out, value);
        });
    }
    putDouble(out, viaPhase); putDouble(out, speechPhase); putDouble(out, samplePhase);
    pom2::byteio::putU16(out, uint16_t(lastSpeech));
    pom2::byteio::putU8(out, lastWrite); pom2::byteio::putU32(out, rate);
}
bool valid(const Synth& s) {
    if (!std::isfinite(s.tickPhase) || s.tickPhase < 0 || s.tickPhase >= 1 ||
        s.noiseLfsr > 0x1FFFF || s.noiseOut > 1 || s.noisePrescale > 1 ||
        s.envStep < -1 || s.envStep > 15 || s.lastShape < -1 || s.lastShape > 15 ||
        (s.envAttack != 0 && s.envAttack != 15) || s.envHold > 1 || s.envAlternate > 15 || s.envHolding > 1) return false;
    for (auto bit : s.toneOut) if (bit > 1) return false;
    return true;
}
constexpr size_t coreSize = 170;
constexpr size_t snapshotSize = 4 + coreSize + pom2::Via6522::kSnapshotBytes + 2 +
    2 * pom2::Ay3_8910::kSnapshotBytes + 2 * 84 + 24 + 2 + 1 + 4;
}
void EchoPlusTMS5220Card::appendSessionState(std::vector<uint8_t>& out) const {
    std::lock_guard<std::mutex> lock(mtx_);
    // A SESSION holds the machine: the TMS5220, the 6522, the AY registers,
    // the phases counted in machine cycles. The PSG synthesisers' generator
    // state, the host-sample phase and the DC blockers' history are HOST side
    // — advanced once per host sample, so a function of the speed menu's
    // pacing (pacing_invisible, 2026-11-30: the same machine at x2 saved
    // another record from byte 269, the first synthesiser's tickPhase). Here
    // they are written NEUTRAL — a fresh synthesiser, phase 0, a clean filter
    // — in the same layout, which every reader already takes: the session
    // depends on the machine alone, and a loaded session starts its PSG
    // waveform afresh: the tones' phase, inaudible, and the envelope, which a
    // load puts where a holding shape ends (settleRestoredEnvelope). The rewind ring keeps
    // the full form (appendSnapshotState): one process, one host, continuity.
    //
    // The sample-rate words (the prefix's and the tail's) are host side too:
    // the output device's rate, so the same machine saved different bytes on
    // a 44.1 kHz and a 48 kHz host. The layout keeps them (every reader takes
    // it, and the session loader reads the last word as a rate); they hold
    // kAudioSampleRate, a constant. Nothing a load does depends on the value:
    // with the phase and the filter written neutral, a matching rate restores
    // the same neutral state a mismatch resets to, and the live device's rate
    // is applied after the load (wireAdditionalSessionCard). An older record
    // with the host's rate in it still loads (SessionCards.cpp falls back to
    // the full form, whose bytes it then equals).
    const Synth neutral[2] = {};
    pack(out, speech_, via_, ay_, neutral, viaPhase_, speechPhase_, 0.0, lastSpeech_, lastWrite_,
         kAudioSampleRate);
    out.insert(out.end(), {'D', 'C'});
    for (int i = 0; i < 2 * 4; ++i) pom2::byteio::putU32(out, 0);
    pom2::byteio::putU32(out, kAudioSampleRate);
}
void EchoPlusTMS5220Card::appendSnapshotState(std::vector<uint8_t>& out) const {
    std::lock_guard<std::mutex> lock(mtx_);
    pack(out, speech_, via_, ay_, synth_, viaPhase_, speechPhase_, samplePhase_, lastSpeech_, lastWrite_, rate_);
    // Extension tail (the loader reads the versioned prefix only, so older
    // builds ignore it): the two PSG DC blockers' history, so a restore
    // continues the same AC-coupled waveform (bug hunt 2026-11-01). It ENDS
    // on the sample rate again, so the blob's last word stays the rate the
    // session loader (SessionCards.cpp) reads from the end.
    out.insert(out.end(), {'D', 'C'});
    for (const auto& dc : psgDc_) {
        const auto h = dc.history();
        for (float v : {h.x1, h.x2, h.y1, h.y2}) {
            uint32_t bits; std::memcpy(&bits, &v, 4); pom2::byteio::putU32(out, bits);
        }
    }
    pom2::byteio::putU32(out, rate_);
}
void EchoPlusTMS5220Card::appendReplayWitness(std::vector<uint8_t>& out) const {
    // A replay's check (SlotPeripheral.h): what the guest reads back — the
    // TMS5220's status, the 6522, the AYs' registers — and the two phases
    // that decide on which cycle the 6522 and the speech chip next step,
    // both counted in machine cycles (advance()). The phases go in as their
    // bits: the same sequence of advanceCycles in the run and in its replay
    // sums the same doubles. Left out, as in appendSessionState: the PSG
    // synthesisers, the host-sample phase, the DC blockers, the sample rate
    // (all host side); and lastSpeech_ / lastWrite_, an output level and a
    // panel's echo that no program reads; the AYs' strobe counters.
    std::lock_guard<std::mutex> lock(mtx_);
    speech_.appendSnapshot(out);
    via_.appendSnapshot(out);
    pom2::byteio::putU8(out, via_.t1Pb7); pom2::byteio::putU8(out, via_.latchA);
    for (const auto& chip : ay_) chip.appendWitness(out);
    putDouble(out, viaPhase_);
    putDouble(out, speechPhase_);
}
void EchoPlusTMS5220Card::loadSnapshotState(const uint8_t* data, size_t size) {
    if (!data || size < snapshotSize || data[0] != 'E' || data[1] != 'T' || data[2] != 'S' || data[3] != 2) return;
    const size_t fullSize = size;
    size = snapshotSize; // Future extension tails do not alter this versioned prefix.
    pom2::byteio::Reader r(data, size); r.pos = 4;
    pom2::Tms5220 speech;
    if (!speech.loadSnapshot(data + r.pos, coreSize)) return;
    r.pos += coreSize;
    pom2::Via6522 via; via.loadSnapshot(data + r.pos, pom2::Via6522::kSnapshotBytes); r.pos += pom2::Via6522::kSnapshotBytes;
    via.t1Pb7 = r.u8() != 0; via.latchA = r.u8();
    if (via.t1Counter < 0 || via.t1Counter > 65537 || via.t2Counter < 0 || via.t2Counter > 65537) return;
    pom2::Ay3_8910 ay[2];
    for (auto& chip : ay) { chip.loadSnapshot(data + r.pos); r.pos += pom2::Ay3_8910::kSnapshotBytes; }
    Synth synth[2];
    for (auto& chip : synth) {
        visit(chip, [&](auto& field) {
            using T = std::decay_t<decltype(field)>;
            const auto value = r.u32();
            if constexpr (std::is_same_v<T,float>) std::memcpy(&field, &value, 4);
            else field = T(value);
        });
        if (!valid(chip)) return;
    }
    const double viaPhase = getDouble(r), speechPhase = getDouble(r), samplePhase = getDouble(r);
    for (double phase : {viaPhase, speechPhase, samplePhase}) if (!std::isfinite(phase) || phase < 0 || phase >= 1) return;
    const int16_t lastSpeech = int16_t(r.u16()); const uint8_t lastWrite = r.u8(); const uint32_t rate = r.u32();
    if (rate < 8000 || rate > 192000) return;
    std::vector<uint8_t> canonical;
    pack(canonical, speech, via, ay, synth, viaPhase, speechPhase, samplePhase, lastSpeech, lastWrite, rate);
    if (canonical.size() != size || !std::equal(canonical.begin(), canonical.end(), data)) return;
    std::lock_guard<std::mutex> lock(mtx_);
    speech_ = speech; via_ = via;
    for (int i = 0; i < 2; ++i) { ay_[i] = ay[i]; synth_[i] = synth[i]; }
    viaPhase_ = viaPhase; speechPhase_ = speechPhase;
    samplePhase_ = rate_ == rate ? samplePhase : 0;
    clearSampleInProgress();          // host side (EchoPlusTMS5220Card.h)
    settleEnv_ = true;                // a session's synthesisers have never run
    lastSpeech_ = lastSpeech; lastWrite_ = lastWrite;
    pcm_.clear();
    // The boundary, not getCycleCountNow(): that still counts the live
    // machine's last instruction, and the VIA then ran 2-7 cycles late for
    // good (the 2026-11-17 fix reached resetCard, not this path).
    lastCycle_ = cpu_ ? boundaryNow() : 0;
    // The PSG DC blockers: their history from the 'DC' tail when present and
    // sane, a clean filter otherwise (a pre-2026-11-01 blob has no tail).
    bool dcRestored = false;
    constexpr size_t kDcTail = 2 + 2 * 4 * 4 + 4;   // tag, history, rate
    if (fullSize >= snapshotSize + kDcTail && data[snapshotSize] == 'D' &&
        data[snapshotSize + 1] == 'C' && rate_ == rate) {
        pom2::byteio::Reader t(data + snapshotSize + 2, kDcTail - 2);
        pom2::ay::DcBlocker::History h[2];
        bool finite = true;
        for (auto& hist : h) {
            float* f[4] = { &hist.x1, &hist.x2, &hist.y1, &hist.y2 };
            for (float* v : f) {
                const uint32_t bits = t.u32(); std::memcpy(v, &bits, 4);
                finite = finite && std::isfinite(*v) && std::fabs(*v) <= 16.0f;
            }
        }
        if (finite) {
            for (int i = 0; i < 2; ++i) { psgDc_[i].setRate(rate_); psgDc_[i].setHistory(h[i]); }
            dcRestored = true;
        }
    }
    if (!dcRestored) for (auto& dc : psgDc_) { dc.setRate(rate_); dc.reset(); }
    assertIrq(via_.irqOut());
}
