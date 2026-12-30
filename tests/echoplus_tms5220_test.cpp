// POM2 — GPL-3.0-or-later
#include "EchoPlusTMS5220Card.h"
#include "EmulationController.h"
#include "Mockingboard.h"
#include "PhasorCard.h"
#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <memory>
#include <type_traits>
#include <vector>

// The chip's status, as Street's drivers read it: twice, the second counts.
uint8_t status(EchoPlusTMS5220Card& card) {
    const uint8_t bus = card.deviceSelectRead(0);
    assert(bus == 0xFF && "the first read of a pair finds the undriven bus");
    return card.deviceSelectRead(0);
}
void writeAy(EchoPlusTMS5220Card& card, int chip, uint8_t reg, uint8_t value) {
    const uint8_t select = uint8_t(8 << chip);   // the OTHER chip's /CS stays high
    card.slotRomWrite(0, select | 4); card.slotRomWrite(1, reg);
    card.slotRomWrite(0, select | 7); card.slotRomWrite(0, select | 4);
    card.slotRomWrite(1, value); card.slotRomWrite(0, select | 6); card.slotRomWrite(0, select | 4);
}
void checkMachineClock() {
    for (double stock : {1022727.0, 1015625.0})
        for (int accelerator : {1, 4}) {
            EchoPlusTMS5220Card paced;
            paced.setStandardClock(stock);
            for (double pacing : {1.0, 2.0, 4.0, 1.0, 0.5}) {
                paced.setCpuClock(stock * accelerator * pacing);
                paced.setMachineCpuClock(stock * accelerator);
                for (int low : {4, 8}) {
                    paced.slotRomWrite(low, 0xFF);
                    paced.slotRomWrite(low + 1, 0xFF);
                }
                paced.advanceCycles(1000 * accelerator);
                // Loading starts at $FFFF; the first tick is the VIA's
                // reload delay. Both timers then retire 999 ticks.
                for (int low : {4, 8}) {
                    const unsigned count = paced.slotRomRead(low) |
                        (unsigned(paced.slotRomRead(low + 1)) << 8);
                    assert(count == 0xFFFF - 999 &&
                           "menu pacing must not divide the Echo+ VIA clock");
                }
            }
        }

    // The speech chip keeps its own time (2026-11-30): its 8 kHz steps count
    // the MACHINE clock, so under the menu's x2 it stays in step with a card
    // that runs at the machine clock alone — its FIFO and talk status, read
    // where the guest reads them — while the host samples, which are output,
    // stay on the paced clock (twice as many per CPU cycle here).
    EchoPlusTMS5220Card paced, speech;
    for (auto* card : {&paced, &speech}) {
        card->setStandardClock(1000000);
        card->setCpuClock(card == &paced ? 8000000 : 4000000);
        card->slotRomWrite(3, 0xFF); card->slotRomWrite(2, 0xFF);
        writeAy(*card, 0, 0, 64); writeAy(*card, 0, 7, 0x3E); writeAy(*card, 0, 8, 15);
        const std::array<uint8_t, 16> voice = {69,9,33,34,34,146,84,165,42,85,169,74,85,170,82,149};
        card->deviceSelectWrite(0, 0x60);
        for (auto byte : voice) card->deviceSelectWrite(0, byte);
    }
    paced.setMachineCpuClock(4000000);
    std::vector<uint8_t> statuses;
    for (int block = 0; block < 8; ++block) {
        paced.advanceCycles(80000); speech.advanceCycles(80000);
        std::vector<float> sound(8192);
        paced.audioSource()->fillAudioBuffer(sound.data(), int(sound.size()));
        assert(std::any_of(sound.begin(), sound.end(), [](float v) { return std::abs(v) > 0.001f; }));
        const uint8_t seen = status(paced);
        assert(seen == status(speech) && "the menu's pacing must not retime the speech chip");
        statuses.push_back(seen);
    }
    // The utterance moves on (its FIFO drains) inside the eight blocks.
    assert(std::adjacent_find(statuses.begin(), statuses.end(), std::not_equal_to<uint8_t>()) != statuses.end());
}
// Through the slot ROM as a program writes it, on any of the three AY cards.
template <class Card> void pokeAy(Card& c, uint8_t reg, uint8_t value) {
    c.slotRomWrite(1, reg); c.slotRomWrite(0, 15); c.slotRomWrite(0, 12);
    c.slotRomWrite(1, value); c.slotRomWrite(0, 14); c.slotRomWrite(0, 12);
}
template <class Card> float peakOver(Card& c, double seconds) {
    std::vector<float> l(256), r(256);
    float peak = 0;
    for (long i = 0, n = long(seconds * 44100 / 256); i < n; ++i) {
        c.advanceCycles(5937);
        c.audioSource()->fillAudioBufferStereo(l.data(), r.data(), 256);
        for (float v : l) peak = std::max(peak, std::abs(v));
    }
    return peak;
}
// A session holds registers, not generators: a one-shot envelope that had
// ended must not play again when the machine is loaded (2026-12-14). A shape
// that repeats, or that settles at the top, is heard again.
template <class Card> void checkLoadedEnvelope() {
    for (int shape : {0x00, 0x0B, 0x0E}) {
        Card a(4); a.setSampleRate(44100);
        a.slotRomWrite(2, 0xFF); a.slotRomWrite(3, 0xFF); a.slotRomWrite(0, 0); a.slotRomWrite(0, 4);
        pokeAy(a, 0, 0xFD); pokeAy(a, 7, 0x3E); pokeAy(a, 8, 0x10); pokeAy(a, 12, 4);
        pokeAy(a, 13, uint8_t(shape));
        assert(peakOver(a, 0.5) > 0.02f);
        (void)peakOver(a, 2);
        const bool silent = shape == 0;
        assert((peakOver(a, 0.3) < 0.001f) == silent);
        std::vector<uint8_t> record;
        if constexpr (std::is_same_v<Card, EchoPlusTMS5220Card>) a.appendSessionState(record);
        else a.appendSnapshotState(record);
        Card b(4); b.setSampleRate(44100);
        b.loadSnapshotState(record.data(), record.size());
        assert((peakOver(b, 0.5) < 0.001f) == silent && "an ended note played again after a load");
        pokeAy(b, 13, 0x00);
        assert(peakOver(b, 0.5) > 0.02f && "a note written after the load is heard");
    }
}
// A volume written between two host samples lands there, not at the sample's
// start: R8 toggled every 97 cycles is a 5.27 kHz square, and what is not one
// of its harmonics is the host's sample grid. 9.9 % until 2026-12-14, 1.1 %
// on the Mockingboard.
void checkWritesInsideASample() {
    EchoPlusTMS5220Card c(4);
    c.setSampleRate(44100); c.setCpuClock(1022727); c.setStandardClock(1022727);
    c.slotRomWrite(2, 0xFF); c.slotRomWrite(3, 0xFF); c.slotRomWrite(0, 0); c.slotRomWrite(0, 12);
    pokeAy(c, 7, 0xFF);
    std::vector<float> out, l(64), r(64);
    for (long t = 0; t < 22000; ++t) {
        pokeAy(c, 8, (t & 1) ? 0 : 15);
        c.advanceCycles(97);
        while (double(out.size()) + 64 <= double(t + 1) * 97 * 44100.0 / 1022727) {
            c.audioSource()->fillAudioBufferStereo(l.data(), r.data(), 64);
            out.insert(out.end(), l.begin(), l.end());
        }
    }
    constexpr std::size_t n = 44100;
    assert(out.size() > n);
    const float* x = out.data() + out.size() - n;
    double mean = 0, power = 0, harmonic = 0;
    for (std::size_t i = 0; i < n; ++i) mean += x[i] / double(n);
    for (std::size_t i = 0; i < n; ++i) power += (x[i] - mean) * (x[i] - mean);
    for (int k = 1; k * 1022727.0 / 194 < 22050; ++k) {
        double re = 0, im = 0;
        for (std::size_t i = 0; i < n; ++i) {
            const double at = 2 * 3.14159265358979 * k * (1022727.0 / 194) * double(i) / 44100;
            re += (x[i] - mean) * std::cos(at); im += (x[i] - mean) * std::sin(at);
        }
        harmonic += 2 * (re * re + im * im) / double(n);
    }
    const double stray = (power - harmonic) / power;
    std::printf("Echo+ volume writes off the sample grid: %.2f %% stray power\n", 100 * stray);
    assert(stray < 0.03);
}
// PB3/PB4 are the AYs' /CHIP SELECT (pin 24), active low. $07/$04/$06 is
// Mockingboard code; $0F.. and $17.. are Street's LEFT and RIGHT.
void checkChipSelect() {
    struct Case { uint8_t ddrb, select; bool left, right; };
    for (const Case& c : {Case{0x1F, 0x0C, true, false}, Case{0x1F, 0x14, false, true},
                          Case{0xFF, 0x04, true, true}, Case{0x07, 0x04, true, true},
                          Case{0x1F, 0x1C, false, false}}) {
        EchoPlusTMS5220Card card;
        card.slotRomWrite(3, 0xFF); card.slotRomWrite(0, 0x1C); card.slotRomWrite(2, c.ddrb);
        const auto strobe = [&](uint8_t pa, uint8_t function) {
            card.slotRomWrite(1, pa);
            card.slotRomWrite(0, c.select | function); card.slotRomWrite(0, c.select);
            card.slotRomWrite(0, 0x1C);
        };
        strobe(8, 3); strobe(15, 2);
        assert((card.snapshot().ayRegs[0][8] == 15) == c.left);
        assert((card.snapshot().ayRegs[1][8] == 15) == c.right);
    }
}
// A read with both chips selected gives the OR of the two registers.
void checkReadOfBoth() {
    EchoPlusTMS5220Card card;
    card.slotRomWrite(3, 0xFF); card.slotRomWrite(2, 0x1F);
    writeAy(card, 0, 11, 0x11); writeAy(card, 1, 11, 0x82);
    card.slotRomWrite(0, 4); card.slotRomWrite(1, 11);
    card.slotRomWrite(0, 7); card.slotRomWrite(0, 4);
    card.slotRomWrite(3, 0); card.slotRomWrite(0, 5);
    assert(card.slotRomRead(1) == 0x93);
}
constexpr std::array<uint8_t, 16> kVoice = {69,9,33,34,34,146,84,165,42,85,169,74,85,170,82,149};
// The latches around the TMS5220: every $C0nX is its port, reads alternate,
// /RES re-arms the first one, a byte sent to a full FIFO waits for room, and a
// snapshot carries both, idle ones costing no byte.
void checkSpeechPort() {
    EchoPlusTMS5220Card card; card.setCpuClock(1000000);
    std::vector<uint8_t> idle; card.appendSnapshotState(idle);
    card.deviceSelectWrite(5, 0x60);
    for (auto byte : kVoice) card.deviceSelectWrite(0x0F, byte);
    assert(card.deviceSelectRead(3) == 0xFF && card.deviceSelectRead(9) == 0x9F);
    (void)card.deviceSelectRead(0);
    card.onReset();
    assert(card.deviceSelectRead(0) == 0xFF && "/RES presets the /RS toggle");

    // /RS is low now: a restore must not swap the pair.
    std::vector<uint8_t> half; card.appendSnapshotState(half);
    assert(half.size() == idle.size() + 3);
    EchoPlusTMS5220Card twin; twin.setCpuClock(1000000);
    twin.loadSnapshotState(half.data(), half.size());
    std::vector<uint8_t> again; twin.appendSnapshotState(again); assert(again == half);
    assert(twin.deviceSelectRead(0) == card.deviceSelectRead(0));

    // A 17th byte goes in once the chip has read one: the same chip as when
    // it is written after that.
    const auto witness = [](EchoPlusTMS5220Card& c) {
        std::vector<uint8_t> w; c.appendReplayWitness(w); return w;
    };
    const auto start = [](EchoPlusTMS5220Card& c) {
        c.setCpuClock(1000000); c.deviceSelectWrite(0, 0x60);
        for (auto byte : kVoice) c.deviceSelectWrite(0, byte);
    };
    EchoPlusTMS5220Card held, late, dropped;
    start(held); start(late); start(dropped);
    held.deviceSelectWrite(0, 0x11); held.deviceSelectWrite(0, 0xA5);   // the second replaces the first
    std::vector<uint8_t> waiting; held.appendSnapshotState(waiting);
    EchoPlusTMS5220Card resumed; resumed.setCpuClock(1000000);
    resumed.loadSnapshotState(waiting.data(), waiting.size());
    for (auto* c : {&held, &late, &dropped, &resumed}) c->advanceCycles(80000);   // three frames
    late.deviceSelectWrite(0, 0xA5);
    assert(witness(held) == witness(late) && "the byte held at /READY went into the FIFO");
    assert(witness(held) != witness(dropped));
    assert(witness(resumed) == witness(held) && "a restored card still delivers it");
}
// The board's low-pass (3.86 kHz) between the chip's 8 kHz steps and the ear:
// their images above 8 kHz carry little of the speech.
void checkSpeechFilter() {
    EchoPlusTMS5220Card card; card.setCpuClock(1000000); card.setSampleRate(48000);
    card.deviceSelectWrite(0, 0x60);
    for (auto byte : kVoice) card.deviceSelectWrite(0, byte);
    std::vector<float> x(4800);
    card.advanceCycles(100000);
    card.audioSource()->fillAudioBuffer(x.data(), int(x.size()));
    double all = 0, high = 0;
    for (int bin = 5; bin < 2400; bin += 5) {      // 10 Hz bins
        double re = 0, im = 0;
        for (std::size_t i = 0; i < x.size(); ++i) {
            const double at = 2 * 3.14159265358979 * bin * double(i) / 4800;
            const double w = 0.5 - 0.5 * std::cos(2 * 3.14159265358979 * double(i) / 4800);
            re += x[i] * w * std::cos(at); im += x[i] * w * std::sin(at);
        }
        const double p = re * re + im * im;
        all += p; if (bin >= 800) high += p;
    }
    std::printf("Echo+ speech above 8 kHz: %.3f %%\n", 100 * high / all);
    // 0.007 % with the filter, 0.68 % without.
    assert(all > 0 && high / all < 0.0005 && "the 8 kHz steps are filtered");
}
void checkExternalTermination() {
    for (bool stop : {false, true}) {
        EchoPlusTMS5220Card card;
        card.setCpuClock(1000000);
        card.deviceSelectWrite(0, 0x60);
        for (int i = 0; i < (stop ? 16 : 9); ++i)
            card.deviceSelectWrite(0, stop && i == 0 ? 0x0F : 0);
        assert(status(card) == 0x9F);
        // 125 CPU cycles per sample. For starvation, poll after the last
        // bit but before the next nominal frame boundary in this model.
        card.advanceCycles(125 * (stop ? 800 : 3900));
        assert(status(card) == 0x7F);
        card.deviceSelectWrite(0, 0x60);
        for (int i = 0; i < 8; ++i) card.deviceSelectWrite(0, 0);
        assert(status(card) == 0x5F);
        card.deviceSelectWrite(0, 0);
        assert(status(card) == 0x9F);
    }
}

int main() {
    checkExternalTermination();
    checkChipSelect();
    checkReadOfBoth();
    checkSpeechPort();
    checkSpeechFilter();
    checkLoadedEnvelope<EchoPlusTMS5220Card>();
    checkLoadedEnvelope<MockingboardCard>();
    checkLoadedEnvelope<PhasorCard>();
    checkWritesInsideASample();
    checkMachineClock();
    EchoPlusTMS5220Card card;
    card.setCpuClock(1000000);
    assert(status(card) == 0x7F);
    card.slotRomWrite(3, 0xFF); card.slotRomWrite(2, 0xFF);
    writeAy(card, 0, 0, 64); writeAy(card, 0, 7, 0x3E); writeAy(card, 0, 8, 15);
    assert(card.snapshot().ayRegs[0][8] == 15 && card.snapshot().ayRegs[1][8] == 0);
    writeAy(card, 1, 11, 0xC4);
    // Real PSG readback goes through the VIA's port-A input pins.
    card.slotRomWrite(1, 11); card.slotRomWrite(0, 0x17); card.slotRomWrite(0, 0x14);
    card.slotRomWrite(3, 0); card.slotRomWrite(0, 0x15);
    assert(card.slotRomRead(1) == 0xC4 && card.slotRomRead(0x81) == 0xC4);
    card.slotRomWrite(0, 0x14); card.slotRomWrite(3, 0xFF);
    card.advanceCycles(20000);
    std::array<float, 882> left{}, right{};
    assert(card.audioSource()->fillAudioBufferStereo(left.data(), right.data(), int(left.size())));
    assert(*std::max_element(left.begin(), left.end()) > 0.05f);
    // The other side carries it too, through 200k against 68k (schematic).
    for (std::size_t i = 0; i < left.size(); ++i)
        assert(std::abs(right[i] - left[i] * 0.34f) < 1e-6f && "crossfeed 68/200");
    // Fractional speech/PSG clocks survive a state captured between samples.
    card.advanceCycles(791);
    std::vector<float> discard(8192); card.audioSource()->fillAudioBuffer(discard.data(), int(discard.size()));
    std::vector<uint8_t> state; card.appendSnapshotState(state);
    EchoPlusTMS5220Card restored; restored.setCpuClock(1000000);
    restored.loadSnapshotState(state.data(), state.size());
    std::vector<uint8_t> roundTrip; restored.appendSnapshotState(roundTrip); assert(state == roundTrip);
    card.advanceCycles(10000); restored.advanceCycles(10000);
    std::array<float, 441> a{}, b{};
    card.audioSource()->fillAudioBuffer(a.data(), int(a.size()));
    restored.audioSource()->fillAudioBuffer(b.data(), int(b.size()));
    assert(a == b);
    restored.setMuted(true); restored.advanceCycles(10000);
    restored.audioSource()->fillAudioBuffer(b.data(), int(b.size()));
    assert(std::all_of(b.begin(), b.end(), [](float v) { return v == 0; }));
    // VIA timers run on the slot clock even with a 4x CPU.
    EchoPlusTMS5220Card fast;
    fast.setStandardClock(1000000); fast.setCpuClock(4000000);
    fast.slotRomWrite(4, 20); fast.slotRomWrite(5, 0); fast.advanceCycles(40);
    assert(fast.slotRomRead(4) == 11);
    // Reset is a low /RESET pin on PB2, applied to both selected or idle AYs.
    card.slotRomWrite(0, 0);
    assert(card.snapshot().ayRegs[0][8] == 0 && card.snapshot().ayRegs[1][11] == 0);
    card.onReset(); assert(status(card) == 0x7F);
    // Let each side's PSG DC blocker drain the step the reset just made
    // (left had a tone, right none) before listening to the speech alone.
    card.advanceCycles(500000);
    card.audioSource()->fillAudioBuffer(discard.data(), int(discard.size()));
    // LPC voiced frame followed by repeats, packed LSB-first in the FIFO.
    const std::array<uint8_t, 16> voice = {69,9,33,34,34,146,84,165,42,85,169,74,85,170,82,149};
    card.deviceSelectWrite(0, 0x60);
    for (auto byte : voice) card.deviceSelectWrite(0, byte);
    assert(status(card) & 0x80);
    card.advanceCycles(100000);
    std::vector<float> speechLeft(4410), speechRight(4410);
    card.audioSource()->fillAudioBufferStereo(speechLeft.data(), speechRight.data(), 4410);
    // Speech is centred. Not bit-equal any more: what is left of the PSG
    // blockers' decay differs per side, far below the speech.
    for (std::size_t i = 0; i < speechLeft.size(); ++i)
        assert(std::abs(speechLeft[i] - speechRight[i]) < 1e-3f);
    assert(std::any_of(speechLeft.begin(), speechLeft.end(), [](float v) { return std::abs(v) > 0.01f; }));
    card.advanceCycles(1591);
    card.audioSource()->fillAudioBuffer(discard.data(), int(discard.size()));
    std::vector<uint8_t> speaking; card.appendSnapshotState(speaking);
    EchoPlusTMS5220Card restoredVoice; restoredVoice.setCpuClock(1000000);
    restoredVoice.loadSnapshotState(speaking.data(), speaking.size());
    card.advanceCycles(4319); restoredVoice.advanceCycles(4319);
    card.audioSource()->fillAudioBuffer(a.data(), int(a.size()));
    restoredVoice.audioSource()->fillAudioBuffer(b.data(), int(b.size()));
    assert(a == b && status(card) == status(restoredVoice));
    // Compare lazy VIA sync through the actual CPU/Memory/SlotBus path.
    auto controller = std::make_unique<EmulationController>();
    auto machine = controller->lockState();
    auto realEcho = std::make_unique<EchoPlusTMS5220Card>(3);
    auto reference = std::make_unique<MockingboardCard>(4);
    auto* echo = realEcho.get(); auto* mb = reference.get();
    echo->setCpu(&machine.cpu()); mb->setCpu(&machine.cpu());
    machine.memory().slotBus().plug(3, std::move(realEcho));
    machine.memory().slotBus().plug(4, std::move(reference));
    for (int i = 0; i < 64; ++i) machine.memory().writeRamUnchecked(uint16_t(0x300 + i), 0xEA);
    machine.cpu().setProgramCounter(0x300);
    echo->slotRomWrite(4, 100); echo->slotRomWrite(5, 0);
    mb->slotRomWrite(4, 100); mb->slotRomWrite(5, 0);
    for (int i = 0; i < 30; ++i) {
        machine.cpu().step();
        assert(echo->slotRomRead(4) == mb->slotRomRead(4));
    }
    // A backlog built while emulation ran ahead (disk turbo) must not stay
    // as latency: with no rate matching the queue sat at its 8192 cap and
    // the card played ~186 ms late for the rest of the session. One fill
    // snaps it to 50 ms (2205 samples at 44.1 kHz), and that is all left.
    {
        EchoPlusTMS5220Card lag; lag.setCpuClock(1000000);
        lag.slotRomWrite(3, 0xFF); lag.slotRomWrite(2, 0xFF);
        writeAy(lag, 0, 0, 64); writeAy(lag, 0, 7, 0x3E); writeAy(lag, 0, 8, 15);
        lag.advanceCycles(1000000);                    // one second ahead
        std::vector<float> l(441), r(441);
        lag.audioSource()->fillAudioBufferStereo(l.data(), r.data(), 441);
        std::vector<float> kept(2205), keptR(2205);
        lag.audioSource()->fillAudioBufferStereo(kept.data(), keptR.data(), 2205);
        assert(*std::max_element(kept.begin(), kept.end()) > 0.05f);
        lag.audioSource()->fillAudioBufferStereo(l.data(), r.data(), 441);
        assert(std::all_of(l.begin(), l.end(), [](float v) { return v == 0; }) &&
               "the turbo backlog must be trimmed to 50 ms, not kept");
    }
    // Ctrl-Reset reaches the VIA and the AYs, not the TMS5220C — it has no
    // RESET pin (MAME pinout; a2mockingboard.cpp reset_from_bus). An
    // utterance keeps talking; only a power cycle silences it.
    {
        EchoPlusTMS5220Card talker;
        const std::array<uint8_t, 16> lpc = {69,9,33,34,34,146,84,165,42,85,169,74,85,170,82,149};
        talker.deviceSelectWrite(0, 0x60);
        for (auto lpcByte : lpc) talker.deviceSelectWrite(0, lpcByte);
        assert(status(talker) & 0x80);          // TS: talking
        talker.onReset();
        assert((status(talker) & 0x80) && "Ctrl-Reset cut the speech");
        talker.onPowerCycle();
        assert(!(status(talker) & 0x80));
    }
    // ── Bug hunt 2026-11-01 (audio and the sound chips) ─────────────────
    // G1: the PSG is AC-coupled. MAME high-passes the speaker the two AYs
    // route to (a2mockingboard.cpp single_via_devices; AyPsgSynth.h
    // DcBlocker), as the Mockingboard and the Phasor here do. Without it a
    // full-scale tone carried a DC term of ~0.058 and every R8 write stepped it.
    {
        EchoPlusTMS5220Card dc; dc.setCpuClock(1000000);
        dc.slotRomWrite(3, 0xFF); dc.slotRomWrite(2, 0xFF);
        writeAy(dc, 0, 0, 64); writeAy(dc, 0, 7, 0x3E); writeAy(dc, 0, 8, 15);
        double sum = 0; int n = 0;
        for (int k = 0; k < 20; ++k) {
            dc.advanceCycles(50000);
            std::vector<float> l(2205), r(2205);
            dc.audioSource()->fillAudioBufferStereo(l.data(), r.data(), 2205);
            if (k >= 10) for (float v : l) { sum += v; ++n; }   // past the settling
        }
        const double mean = sum / n;
        std::printf("Echo+ PSG mean after settling: %.5f\n", mean);
        assert(std::abs(mean) < 0.005 && "the Echo+ PSG must be AC-coupled");
        // Silencing the channel: the blocker's tail decays to zero (no held
        // offset, no ringing) within a quarter second.
        writeAy(dc, 0, 8, 0);
        float tail = 1.0f;
        for (int k = 0; k < 5; ++k) {
            dc.advanceCycles(50000);
            std::vector<float> l(2205), r(2205);
            dc.audioSource()->fillAudioBufferStereo(l.data(), r.data(), 2205);
            tail = std::abs(l.back());
        }
        assert(tail < 0.005f && "a silenced channel decays to zero");
    }
    // G3: a clock setter runs between instructions, where getCycleCountNow()
    // already counts the last instruction. Syncing there pushed the VIA past
    // "now" and the next advanceCycles re-counted the overlap. The guest
    // reads both T1s IN an instruction (the test's own reads would sit
    // outside one, where both cards overshoot alike): LDA $C504 / STA $00 /
    // LDA $C404 / STA $01 / JMP. Their difference is a constant (the 7
    // cycles between the two LDAs) only if no setter call adds time.
    {
        auto ctl = std::make_unique<EmulationController>();
        auto m = ctl->lockState();
        auto e = std::make_unique<EchoPlusTMS5220Card>(5);
        auto ref = std::make_unique<MockingboardCard>(4);
        auto* ep = e.get(); auto* mbp = ref.get();
        ep->setCpu(&m.cpu()); mbp->setCpu(&m.cpu());
        m.memory().slotBus().plug(5, std::move(e));
        m.memory().slotBus().plug(4, std::move(ref));
        const uint8_t prog[] = { 0xAD, 0x04, 0xC5, 0x85, 0x00, 0xAD, 0x04, 0xC4,
                                 0x85, 0x01, 0x4C, 0x00, 0x03 };
        for (std::size_t i = 0; i < sizeof prog; ++i)
            m.memory().writeRamUnchecked(uint16_t(0x300 + i), prog[i]);
        m.cpu().setProgramCounter(0x300);
        ep->slotRomWrite(4, 0xFF); ep->slotRomWrite(5, 0x7F);
        mbp->slotRomWrite(4, 0xFF); mbp->slotRomWrite(5, 0x7F);
        int expected = -1;
        for (int loop = 0; loop < 20; ++loop) {
            for (int k = 0; k < 5; ++k) {
                m.cpu().step();
                ep->setCpuClock(1022727.0);   // same clock: must cost no time
                ep->setStandardClock(1022727.0);
            }
            const int d = (m.memory().peekMainRam(0x00) - m.memory().peekMainRam(0x01)) & 0xFF;
            if (expected < 0) expected = d;
            assert(d == expected && "a clock setter must not advance the VIA");
        }
    }
    // G4: the AY bus floats high again after any command but READ
    // (mb-audit TestAYReadHiZ, the Mockingboard/Phasor rule; MAME replaces
    // m_porta1 at the next port-A output).
    {
        EchoPlusTMS5220Card hz; hz.setCpuClock(1000000);
        hz.slotRomWrite(3, 0xFF); hz.slotRomWrite(2, 0xFF);
        writeAy(hz, 1, 11, 0xC4);
        hz.slotRomWrite(1, 11); hz.slotRomWrite(0, 0x17); hz.slotRomWrite(0, 0x14);
        hz.slotRomWrite(3, 0); hz.slotRomWrite(0, 0x15);
        assert(hz.slotRomRead(1) == 0xC4);
        hz.slotRomWrite(0, 0x14);   // inactive: the chip drives nothing
        assert(hz.slotRomRead(1) == 0xFF && "the AY bus floats high after READ ends");
    }
    // G5: the mixer slider runs 0..2, like every other source.
    {
        EchoPlusTMS5220Card vol;
        vol.setVolume(1.5f);
        assert(vol.getVolume() == 1.5f);
        vol.setVolume(3.0f);
        assert(vol.getVolume() == 2.0f);
    }
    // G6: the debugger's view (peekSlotRom): the 6522 behind every 16-byte
    // window, the byte the CPU reads, and no acknowledge.
    {
        EchoPlusTMS5220Card dbg; dbg.setCpuClock(1000000);
        dbg.slotRomWrite(6, 0x37); dbg.slotRomWrite(0x8B, 0x40);
        dbg.slotRomWrite(4, 0x10); dbg.slotRomWrite(5, 0x00);   // T1 one-shot
        dbg.advanceCycles(100);
        for (int low = 0; low < 256; ++low) {
            uint8_t v = 0;
            assert(dbg.peekSlotRom(uint8_t(low), v) && "the Echo+ answers its whole page");
            const int reg = low & 15;
            if (reg != 1 && reg != 4 && reg != 8)
                assert(v == dbg.slotRomRead(uint8_t(low)) && "a peek is the byte the CPU reads");
        }
        uint8_t ifr = 0, v = 0;
        assert(dbg.peekSlotRom(0x0D, ifr) && (ifr & 0x40));
        assert(dbg.peekSlotRom(0xF4, v) && dbg.peekSlotRom(0x0D, v) && v == ifr &&
               "a peek of T1CL acknowledged IFR.T1");
        (void)dbg.slotRomRead(4);
        assert(dbg.peekSlotRom(0x0D, v) && !(v & 0x40));
    }
    std::printf("echoplus_tms5220: PASS\n");
}
