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

// FloppySoundDevice smoke test. Pins:
//   1. Sample loading succeeds against the bundled roms/floppy_samples/
//      tree (both 5.25" and 3.5" sets).
//   2. With no samples loaded: fillAudioBuffer is silent (and bumps the
//      internal frame counter so step-rate measurements stay consistent
//      across mute toggles).
//   3. motor(true, withDisk) drives a non-silent buffer (spin-up audible).
//   4. step() classifies rapid pulses (~6 ms cadence) into seek mode
//      and slow pulses (>= 100 ms) as single-step clicks.
//   5. mute zeroes the output; volume scales it.
//   6. reset() drains the queue and silences the next buffer.

#include "TestTempPath.h"
#include "FloppySoundDevice.h"
#include "CpuClock.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

namespace {
// Cycle-count helper: `n` ms expressed in emulated 6502 cycles.
inline uint64_t cyclesForMs(double ms)
{
    return static_cast<uint64_t>(ms * POM2_CPU_CLOCK_HZ / 1000.0);
}
}  // namespace

namespace fs = std::filesystem;

namespace {

// Find roms/floppy_samples/. The source tree first: the samples are TRACKED
// (MAME's, BSD), so their absence is a broken checkout, not a skip — the
// cwd-relative probes below used to turn a run from the wrong directory into
// "14 of 15 cases skipped" under a green exit (bug hunt 2026-11-01 round 2,
// test quality #1).
std::string findSampleDir()
{
#ifdef POM2_TEST_SOURCE_DIR
    {
        const std::string p = std::string(POM2_TEST_SOURCE_DIR) + "/roms/floppy_samples";
        if (fs::is_directory(p)) return p;
    }
#endif
    static const char* candidates[] = {
        "roms/floppy_samples",
        "../roms/floppy_samples",
        "../../roms/floppy_samples",
        "../../../roms/floppy_samples",
    };
    for (const char* p : candidates) {
        if (fs::is_directory(p)) return p;
    }
    return {};
}

float bufferEnergy(const std::vector<float>& b)
{
    double e = 0.0;
    for (float v : b) e += static_cast<double>(v) * v;
    return static_cast<float>(e);
}

/// A 16-bit mono 44.1 kHz WAV of a decaying tone — a stand-in recording.
void writeToneWav(const fs::path& path, int frames, double hz)
{
    fs::create_directories(path.parent_path());
    std::ofstream f(path, std::ios::binary);
    const uint32_t dataBytes = static_cast<uint32_t>(frames) * 2u;
    const auto w32 = [&](uint32_t v) { f.write(reinterpret_cast<const char*>(&v), 4); };
    const auto w16 = [&](uint16_t v) { f.write(reinterpret_cast<const char*>(&v), 2); };
    f.write("RIFF", 4); w32(36 + dataBytes); f.write("WAVE", 4);
    f.write("fmt ", 4); w32(16); w16(1); w16(1); w32(44100); w32(88200); w16(2); w16(16);
    f.write("data", 4); w32(dataBytes);
    for (int i = 0; i < frames; ++i) {
        const double env = 1.0 - static_cast<double>(i) / frames;
        const auto v = static_cast<int16_t>(12000.0 * env *
                           std::sin(6.283185307179586 * hz * i / 44100.0));
        w16(static_cast<uint16_t>(v));
    }
}

float pullEnergy(FloppySoundDevice& d, int frames = 512)
{
    std::vector<float> buf(static_cast<size_t>(frames), 0.0f);
    d.fillAudioBuffer(buf.data(), frames);
    return bufferEnergy(buf);
}

// ── The extras: a door and a head stop for the 5.25" drive ──────────────
// Three events the MAME set has no recording for. Without the extras they
// are silent, exactly as before; with them each has its own voice.
void testDoorAndHeadStopExtras(const std::string& dir)
{
    const fs::path extras = pom2test::tempDir() / "pom2_floppy_extras_test";
    fs::remove_all(extras);

    FloppySoundDevice d;
    assert(d.loadSamples(dir, FloppySoundDevice::FormFactor::FF525));
    d.setSampleRate(44100);

    // Bare MAME bank: a 5.25" door and a bang on the stop make no sound.
    d.latch(true);
    d.latch(false);
    d.bump(cyclesForMs(0));
    assert(d.queuedCommandCount() == 0);
    assert(pullEnergy(d) == 0.0f);
    assert(d.loadExtras(extras.string()) == 0);

    // One extra alone is enough for its own event, and only for it.
    writeToneWav(extras / "525_head_stop.wav", 2205, 300.0);        // 50 ms
    assert(d.loadExtras(extras.string()) == 1);
    assert(d.hasExtra(FloppySoundDevice::EXTRA_HEAD_STOP));
    assert(!d.hasExtra(FloppySoundDevice::EXTRA_DOOR_OPEN));
    d.latch(true);
    assert(d.queuedCommandCount() == 0 && "no door recording, no door sound");
    d.bump(cyclesForMs(0));
    assert(pullEnergy(d) > 0.0f);
    assert(d.audioExtra() == FloppySoundDevice::EXTRA_HEAD_STOP);
    // A recalibration bangs the stop faster than a bang lasts: the ones that
    // land inside the first 12 ms do not restart it.
    for (int i = 0; i < 20; ++i) d.bump(cyclesForMs(1 + i));
    int buffers = 0;
    while (d.audioExtra() >= 0 && buffers < 100) { (void)pullEnergy(d); ++buffers; }
    assert(buffers >= 2 && buffers <= 8 && "one 50 ms take, not twenty of them end to end");

    // All three.
    writeToneWav(extras / "525_door_open.wav",  8820, 200.0);       // 200 ms
    writeToneWav(extras / "525_door_close.wav", 8820, 500.0);
    assert(d.loadExtras(extras.string()) == 3);

    // A disk swap is the door opening and THEN closing: the second waits.
    d.latch(false);
    d.latch(true);
    assert(pullEnergy(d) > 0.0f);
    assert(d.audioExtra() == FloppySoundDevice::EXTRA_DOOR_OPEN);
    int open = 1;
    while (d.audioExtra() == FloppySoundDevice::EXTRA_DOOR_OPEN && open < 100) {
        (void)pullEnergy(d); ++open;
    }
    assert(open >= 15 && "the opening plays through");
    assert(d.audioExtra() == FloppySoundDevice::EXTRA_DOOR_CLOSE && "then the closing");
    // A bang does not cut a door.
    d.bump(cyclesForMs(500));
    (void)pullEnergy(d);
    assert(d.audioExtra() == FloppySoundDevice::EXTRA_DOOR_CLOSE);
    int guard = 0;
    while (d.audioExtra() >= 0 && guard++ < 200) (void)pullEnergy(d);
    assert(d.audioExtra() == -1);
    assert(pullEnergy(d) == 0.0f);

    // reset() stops the motor and leaves one-shots to ring out, the door
    // like the click: it ends by itself, and nothing follows it.
    d.latch(true);
    (void)pullEnergy(d);
    d.reset();
    guard = 0;
    while (d.audioExtra() >= 0 && guard++ < 200) (void)pullEnergy(d);
    assert(d.audioExtra() == -1 && pullEnergy(d) == 0.0f);

    // A 3.5" drive keeps its click: the extras are the 5.25" drive's.
    FloppySoundDevice d35;
    assert(d35.loadSamples(dir, FloppySoundDevice::FormFactor::FF35));
    d35.setSampleRate(44100);
    (void)d35.loadExtras(extras.string());
    d35.latch(true);
    assert(pullEnergy(d35) > 0.0f);
    assert(d35.audioExtra() == -1);

    fs::remove_all(extras);
    std::puts("OK door_and_head_stop_extras");
}

void testSilenceWithoutSamples()
{
    FloppySoundDevice fs;
    assert(!fs.isLoaded());
    fs.setSampleRate(44100);
    fs.motor(true, true);     // queued, but no samples → silent anyway
    fs.step(5, cyclesForMs(0));
    std::vector<float> buf(512, 1.23f);
    fs.fillAudioBuffer(buf.data(), 512);
    // The source mixes additively; since no samples are loaded it must
    // not touch the buffer. We pre-filled with 1.23f to detect any
    // accidental write — the value must survive.
    for (float v : buf) assert(v == 1.23f);
    std::puts("OK silence_without_samples");
}

void testLoadSamples525(const std::string& dir)
{
    FloppySoundDevice fs;
    const bool ok = fs.loadSamples(dir, FloppySoundDevice::FormFactor::FF525);
    assert(ok);
    assert(fs.isLoaded());
    assert(fs.formFactor() == FloppySoundDevice::FormFactor::FF525);
    std::puts("OK load_525_samples");
}

void testLoadSamples35(const std::string& dir)
{
    FloppySoundDevice fs;
    const bool ok = fs.loadSamples(dir, FloppySoundDevice::FormFactor::FF35);
    assert(ok);
    assert(fs.formFactor() == FloppySoundDevice::FormFactor::FF35);
    std::puts("OK load_35_samples");
}

void testMotorAudible(const std::string& dir)
{
    FloppySoundDevice fs;
    assert(fs.loadSamples(dir));
    fs.setSampleRate(44100);
    fs.setVolume(1.0f);

    // Mix a buffer with motor OFF — should be (very near) silent.
    std::vector<float> off(2048, 0.0f);
    fs.fillAudioBuffer(off.data(), 2048);
    const float offE = bufferEnergy(off);

    // Switch motor on and mix again. The spin_start_loaded sample is
    // a >300 ms burst of motor noise; one 2048-sample buffer (~46 ms)
    // must contain audible energy well above the off-state.
    fs.motor(true, true);
    std::vector<float> on(2048, 0.0f);
    fs.fillAudioBuffer(on.data(), 2048);
    const float onE = bufferEnergy(on);
    std::printf("  motor energy: off=%.6f on=%.6f\n", offE, onE);
    assert(onE > 0.01f);
    assert(onE > offE * 1000.0f || (offE < 1e-6f && onE > 0.01f));
    assert(fs.audioMotorOn());
    std::puts("OK motor_audible");
}

void testStepAndSeek(const std::string& dir)
{
    FloppySoundDevice fs;
    assert(fs.loadSamples(dir));
    fs.setSampleRate(44100);
    fs.setVolume(1.0f);
    // Drain any pending state.
    std::vector<float> buf(256, 0.0f);
    fs.fillAudioBuffer(buf.data(), 256);

    // Slow single step → not seek mode. (Even the first step should
    // count as a single-step click since gap > kSeekJoinMs from the
    // never-seen state.)
    fs.step(0, cyclesForMs(10));
    buf.assign(256, 0.0f);
    fs.fillAudioBuffer(buf.data(), 256);
    assert(!fs.audioInSeek());
    std::puts("OK single_step_not_seek");

    // Now fire 8 rapid steps at ~6 ms cadence — perfect for SEEK_6MS
    // classification. Cycle stamps advance independently of the audio
    // buffer drain (which simulates POM2's CPU thread/audio thread
    // decoupling: CPU keeps queuing events while audio drains them).
    double tMs = 16.0;   // first rapid step lands 6 ms after the slow one
    for (int i = 0; i < 8; ++i) {
        fs.step(i + 1, cyclesForMs(tMs));
        buf.assign(256, 0.0f);
        fs.fillAudioBuffer(buf.data(), 256);
        tMs += 6.0;
    }
    assert(fs.audioInSeek());
    std::puts("OK rapid_steps_enter_seek");
}

// Bug hunt #10: the spin-up one-shot was retired INSIDE its own arm, so on
// the buffer where it ended nothing played — 5.3 ms of silence in the middle
// of a running motor, a tick at every spin-up.
void testMotorHandoverHasNoHole(const std::string& dir)
{
    FloppySoundDevice fs;
    assert(fs.loadSamples(dir));
    fs.setSampleRate(44100);
    fs.setVolume(1.0f);
    fs.motor(true, true);
    std::vector<float> buf(256, 0.0f);
    int firstAudible = -1;
    for (int i = 0; i < 400; ++i) {
        buf.assign(256, 0.0f);
        fs.fillAudioBuffer(buf.data(), 256);
        const bool silent = bufferEnergy(buf) == 0.0f;
        if (!silent && firstAudible < 0) firstAudible = i;
        if (firstAudible >= 0 && silent) {
            std::printf("FAIL: buffer %d is silent while the motor runs (first audible %d)\n",
                        i, firstAudible);
            assert(false && "a hole in the motor at the spin-up handover");
        }
    }
    assert(firstAudible >= 0);
    // Inside one large buffer too: the loop starts on the frame the spin-up ends.
    FloppySoundDevice big;
    assert(big.loadSamples(dir));
    big.setSampleRate(44100);
    big.setVolume(1.0f);
    big.motor(true, true);
    int run = 0, longest = 0;
    bool heard = false;
    for (int i = 0; i < 25; ++i) {
        buf.assign(4096, 0.0f);
        big.fillAudioBuffer(buf.data(), 4096);
        for (const float v : buf) {
            if (v != 0.0f) { heard = true; run = 0; }
            else if (heard) longest = std::max(longest, ++run);
        }
    }
    assert(heard && longest <= 8 && "the motor loop waits for the next buffer");
    std::puts("OK motor_handover_has_no_hole");
}

/// A drive stopped while muted is silent when the sound comes back.
void testMutedDriveRunsOut(const std::string& dir)
{
    FloppySoundDevice fs;
    assert(fs.loadSamples(dir));
    fs.setSampleRate(44100);
    fs.setVolume(1.0f);
    fs.motor(true, true);
    std::vector<float> buf(1024, 0.0f);
    auto play = [&](int n) {
        float energy = 0.0f;
        for (int i = 0; i < n; ++i) {
            buf.assign(1024, 0.0f);
            fs.fillAudioBuffer(buf.data(), 1024);
            energy += bufferEnergy(buf);
        }
        return energy;
    };
    assert(play(100) > 0.0f);
    fs.setMuted(true);
    fs.motor(false, true);
    fs.step(1, 50'000'000);
    assert(play(20 * 44100 / 1024) == 0.0f);
    fs.setMuted(false);
    assert(play(200) == 0.0f && "sounds kept from before the mute");
    std::puts("OK muted_drive_runs_out");
}

// Bug hunt #10: a backwards cycle stamp — a rewind or a snapshot restore —
// was read as a 0-cycle burst, so the first isolated head move after every
// rewind became a 100 ms SEEK_2MS buzz instead of a click.
void testStepAfterTimeJumpIsAClick(const std::string& dir)
{
    FloppySoundDevice fs;
    assert(fs.loadSamples(dir));
    fs.setSampleRate(44100);
    fs.setVolume(1.0f);
    std::vector<float> buf(256, 0.0f);
    fs.fillAudioBuffer(buf.data(), 256);
    fs.step(0, 10'000'000);                 // isolated step
    buf.assign(256, 0.0f);
    fs.fillAudioBuffer(buf.data(), 256);
    assert(!fs.audioInSeek());
    fs.step(1, 6'000'000);                  // the clock rolled BACK: a rewind
    buf.assign(256, 0.0f);
    fs.fillAudioBuffer(buf.data(), 256);
    assert(!fs.audioInSeek() &&
           "the first step after a time jump must be a click, not a seek burst");
    // Two events at the SAME cycle are still a burst.
    fs.step(2, 6'000'000);
    buf.assign(256, 0.0f);
    fs.fillAudioBuffer(buf.data(), 256);
    assert(fs.audioInSeek());
    std::puts("OK step_after_time_jump_is_a_click");
}

void testMuteSilencesOutput(const std::string& dir)
{
    FloppySoundDevice fs;
    assert(fs.loadSamples(dir));
    fs.setSampleRate(44100);
    fs.setVolume(1.0f);
    fs.motor(true, true);
    std::vector<float> a(2048, 0.0f);
    fs.fillAudioBuffer(a.data(), 2048);
    assert(bufferEnergy(a) > 0.01f);

    fs.setMuted(true);
    std::vector<float> b(2048, 0.0f);
    fs.fillAudioBuffer(b.data(), 2048);
    // Mute must zero the contribution; buffer was pre-zero so it stays
    // exactly zero (no other source mixes in).
    for (float v : b) assert(v == 0.0f);
    std::puts("OK mute_silences");
}

// Regression: at 60× turbo the boot PROM's full phase sweep (~80 step
// events at ~10 emulated ms cadence) lands inside ONE audio buffer.
// Pre-fix, two things went wrong in sequence:
//
//   1. The original code computed inter-step rate from
//      `audioFrameCounter_` (wall-clock). All same-buffer events shared
//      the same `now`, so `pitch = nominalMs / 0` → INF → mixLoop spun
//      forever on `pos += INF` (INF - len == INF in IEEE 754).
//   2. A first band-aid forced `lastStepFrame_ = now + framesPerMs` to
//      coerce a 1 ms synthetic gap on the next event. Wrong sign:
//      `(now - lastStepFrame_)` underflowed as uint64 → ~1e17 ms gap,
//      classified as out-of-seek → single STEP_1_1 click per event
//      with stepPos_=0 reset each time → user heard step_1_1's attack
//      repeated buffer-after-buffer ("haché" / buzzy).
//
// Real fix: measure step cadence in emulated CPU cycles (MAME-parity
// with floppy_sound_device::step using `machine().time()`), passed
// explicitly by DiskIICard. Same-buffer events still have monotonic
// cycle stamps, so SEEK classification is honest regardless of how
// many wall-clock buffers the audio thread sees.
void testRapidStepsNoHang(const std::string& dir)
{
    FloppySoundDevice fs;
    assert(fs.loadSamples(dir));
    fs.setSampleRate(44100);
    fs.setVolume(1.0f);

    // Drain.
    std::vector<float> drain(256, 0.0f);
    fs.fillAudioBuffer(drain.data(), 256);

    // Fire 140 step events spaced ~10 emulated ms apart but queued with
    // NO fillAudioBuffer in between (the turbo case: CPU advances its
    // emulated time fast in wall-clock). Pre-fix this would hang or
    // degenerate to a buzz. After the fix the events classify based on
    // their cycle stamps → SEEK_12MS at near-native pitch.
    uint64_t cyc = cyclesForMs(100);
    for (int i = 0; i < 140; ++i) {
        fs.step(i, cyc);
        cyc += cyclesForMs(10);
    }

    // First buffer after the burst: must return promptly and produce
    // non-silent output (seek sample looping).
    std::vector<float> buf(2048, 0.0f);
    fs.fillAudioBuffer(buf.data(), 2048);
    assert(bufferEnergy(buf) > 0.01f);
    // audioInSeek_ must be true — pre-fix it ended up false (single-
    // click fall-through).
    assert(fs.audioInSeek());
    std::puts("OK rapid_steps_no_hang");
}

// Regression: at 60× turbo with same-cycle step events (worst case —
// CPU queued multiple steps within a single emulated cycle, e.g. a
// peripheral firing back-to-back). Gap is genuinely 0, must floor to
// 1 ms to keep pitch finite. mixLoop must not spin on INF.
void testSameCycleStepsClampGracefully(const std::string& dir)
{
    FloppySoundDevice fs;
    assert(fs.loadSamples(dir));
    fs.setSampleRate(44100);
    fs.setVolume(1.0f);

    std::vector<float> drain(256, 0.0f);
    fs.fillAudioBuffer(drain.data(), 256);

    // 50 steps at the *same* emulated cycle — the pathological case the
    // original code hit with audio-frame deltas. Gap floors to 1 ms,
    // classifies as SEEK_2MS at pitch 2.0.
    const uint64_t cyc = cyclesForMs(100);
    for (int i = 0; i < 50; ++i) fs.step(i, cyc);

    std::vector<float> buf(2048, 0.0f);
    fs.fillAudioBuffer(buf.data(), 2048);
    assert(bufferEnergy(buf) > 0.01f);
    assert(fs.audioInSeek());
    std::puts("OK same_cycle_steps_clamp");
}

// Regression: at turbo speed, motor(false) follows motor(true) within
// milliseconds wall-clock. Pre-fix, the audio thread silenced the spin
// loop immediately and the user heard "start click → end click →
// silence" instead of the motor whirr. The hold-off in fillAudioBuffer
// should now keep the loop audible for ~800 ms wall-clock after the
// controller's motor(false), regardless of how fast the emulated CPU
// fired them.
void testRapidMotorTogglePreservesLoop(const std::string& dir)
{
    FloppySoundDevice fs;
    assert(fs.loadSamples(dir));
    const uint32_t sr = 44100;
    fs.setSampleRate(sr);
    fs.setVolume(1.0f);

    fs.motor(true,  true);
    fs.motor(false, true);     // queued back-to-back like at 60× turbo

    // Step 100 ms of audio (~4410 frames). Hold-off is 800 ms — the loop
    // must still be playing here, audioMotorOn_ must still be true.
    const int frames = 4410;
    std::vector<float> a(frames, 0.0f);
    fs.fillAudioBuffer(a.data(), frames);
    assert(fs.audioMotorOn());
    const float earlyE = bufferEnergy(a);
    assert(earlyE > 0.01f);

    // Step 500 ms more (still inside the 800 ms hold-off window).
    std::vector<float> b(static_cast<size_t>(sr / 2), 0.0f);
    fs.fillAudioBuffer(b.data(), static_cast<int>(b.size()));
    assert(fs.audioMotorOn());
    assert(bufferEnergy(b) > 0.1f);

    // Step past the hold-off (another 400 ms takes us to ~1 s total).
    // audioMotorOn_ flips off when the next fillAudioBuffer sees
    // audioFrameCounter_ >= motorOffDeadline_ — that check happens at
    // the top of each buffer call, so we need a follow-up small buffer
    // after crossing the 800 ms deadline.
    std::vector<float> c(static_cast<size_t>(sr * 4 / 10), 0.0f);
    fs.fillAudioBuffer(c.data(), static_cast<int>(c.size()));
    std::vector<float> tiny(64, 0.0f);
    fs.fillAudioBuffer(tiny.data(), 64);
    assert(!fs.audioMotorOn());
    std::puts("OK rapid_motor_toggle_preserves_loop");
}

void testReset(const std::string& dir)
{
    FloppySoundDevice fs;
    assert(fs.loadSamples(dir));
    fs.setSampleRate(44100);
    fs.motor(true, true);
    // Reset queues a MotorOff command. After one fillAudioBuffer the
    // queue is drained and audioMotorOn_ flips false — but the spin_end
    // one-shot is now active. We just verify no crash.
    fs.reset();
    std::vector<float> buf(512, 0.0f);
    fs.fillAudioBuffer(buf.data(), 512);
    assert(!fs.audioMotorOn());
    std::puts("OK reset");
}

// `drainCommands` swaps the producer queue into an audio-thread-owned
// member (`cmdScratch_`) and clear()s it instead of destroying a local
// vector — no malloc/free per realtime callback. The swap+clear protocol
// has to be exactly right: forget the clear and every command is replayed
// on every later callback; swap the wrong way and commands are lost. Pin
// both directions through the observable motor state.
void testDrainConsumesEachCommandOnce(const std::string& dir)
{
    FloppySoundDevice fs;
    assert(fs.loadSamples(dir));
    fs.setSampleRate(44100);
    std::vector<float> buf(512, 0.0f);

    fs.motor(true, true);
    assert(fs.queuedCommandCount() == 1);
    fs.fillAudioBuffer(buf.data(), 512);
    assert(fs.queuedCommandCount() == 0 && "drain must empty the queue");
    assert(fs.audioMotorOn());

    // Further callbacks carry no commands — a replayed MotorOn would keep
    // restarting the spin-up sample, and a replayed MotorOff would stop
    // the motor outright.
    for (int i = 0; i < 4; ++i) fs.fillAudioBuffer(buf.data(), 512);
    assert(fs.audioMotorOn() && "no command may be replayed after its drain");

    // A command queued after a drain still lands.
    fs.motor(false, true);
    assert(fs.queuedCommandCount() == 1);
    fs.fillAudioBuffer(buf.data(), 512);
    assert(fs.queuedCommandCount() == 0);
    std::puts("OK drain consumes each command exactly once");
}

// Bug hunt #4: the CPU->audio command queue is bounded.
//
// `drainCommands` is the ONLY consumer and it runs on the miniaudio
// callback. On a host with no audio device (headless, CI, a browser before
// the first user gesture, an output that failed to open) that callback never
// fires — while `MainWindow` loads the sample banks unconditionally, so
// `samplesLoaded_` is true and every motor/step/click keeps pushing. The
// queue grew for the life of the session. It is now capped at
// `kMaxCommands` (4096), dropping the OLDEST: a listener needs the head of
// the mechanism now, not a minute-old spin-up.
void testCommandQueueIsBounded(const std::string& dir)
{
    FloppySoundDevice fs;
    assert(fs.loadSamples(dir));
    fs.setSampleRate(44100);
    // No fillAudioBuffer anywhere in this test — exactly the no-audio-device
    // case. 40 000 events is ~7 minutes of a busy 5.25" seek at 10 ms.
    for (int i = 0; i < 40000; ++i) fs.step(i % 35, cyclesForMs(i * 10.0));
    const int queued = fs.queuedCommandCount();
    std::printf("  queued after 40000 unconsumed steps: %d\n", queued);
    assert(queued <= 4096 && "cmdQueue_ must be capped");
    assert(queued > 0 && "the cap must not empty the queue");

    // The survivors are the NEWEST: draining once must classify as seek
    // (10 ms cadence), which only holds if consecutive stamps survived
    // together rather than a random subset.
    std::vector<float> buf(2048, 0.0f);
    fs.fillAudioBuffer(buf.data(), 2048);
    assert(fs.queuedCommandCount() == 0);
    assert(fs.audioInSeek() && "kept commands must still be a contiguous run");
    std::puts("OK command_queue_bounded");
}

// The step-cadence classifier divides an emuCycles delta by the LIVE CPU
// clock, not the compile-time NTSC constant. Feed the same cycle delta under
// an NTSC and a PAL clock and the derived gap must differ by the clock ratio
// — measured through the seek-class boundary, which is the only thing the
// gap is used for: 50.5 ms of NTSC cycles is out of seek range (> 50 ms), the
// same cycle count re-measured against the slower PAL clock is 50.85 ms —
// still out of range — so we straddle the boundary instead: a delta that is
// 49.9 ms NTSC (in range, SEEK_20MS) is 50.25 ms PAL (out of range, click).
void testStepCadenceUsesLiveCpuClock(const std::string& dir)
{
    // Cycle delta that sits just inside the 50 ms seek ceiling at the NTSC
    // clock and just outside it at the PAL clock (1.0156 MHz).
    const uint64_t delta =
        static_cast<uint64_t>(49.9 * POM2_CPU_CLOCK_HZ / 1000.0);

    auto inSeekAfterTwoSteps = [&](double clockHz) {
        FloppySoundDevice fs;
        assert(fs.loadSamples(dir));
        fs.setSampleRate(44100);
        fs.setCpuClock(clockHz);
        std::vector<float> buf(256, 0.0f);
        uint64_t cyc = delta * 4;
        // Several steps at the same cadence so the classifier settles.
        for (int i = 0; i < 4; ++i) { fs.step(i, cyc); cyc += delta; }
        fs.fillAudioBuffer(buf.data(), 256);
        return fs.audioInSeek();
    };

    assert(inSeekAfterTwoSteps(static_cast<double>(POM2_CPU_CLOCK_HZ)) &&
           "49.9 ms at the NTSC clock is inside the 50 ms seek ceiling");
    assert(!inSeekAfterTwoSteps(1015625.0) &&
           "the same cycle delta is 50.25 ms at the PAL clock — out of range");
    std::puts("OK step_cadence_uses_live_cpu_clock");
}

// The speed menu's pacing k (HostPacing.h): the drive is part of the machine,
// so its noise is the x1 noise played k times faster. Inside the spin-up
// one-shot the sample positions coincide exactly — sample i at x2 is sample
// 2i at x1 — and the cadence of the steps is classified in the machine's
// own milliseconds: a seek at x2 is the x1 seek, an octave up.
void testHostPacingSpeedsTheDriveUp(const std::string& dir)
{
    FloppySoundDevice x1, x2;
    for (FloppySoundDevice* d : {&x1, &x2}) {
        assert(d->loadSamples(dir));
        d->setSampleRate(44100);
        d->setVolume(1.0f);
        d->motor(true, true);
    }
    x2.setHostPacing(2.0);
    std::vector<float> a(4096, 0.0f), b(2048, 0.0f);
    x1.fillAudioBuffer(a.data(), 4096);       // ~93 ms: inside the spin-up
    x2.fillAudioBuffer(b.data(), 2048);
    double worst = 0.0;
    for (size_t i = 0; i < b.size(); ++i)
        worst = std::max(worst, static_cast<double>(std::fabs(b[i] - a[2 * i])));
    std::printf("  host pacing x2: spin-up = the x1 spin-up compressed (worst %.2e)\n", worst);
    assert(bufferEnergy(b) > 0.01f);
    assert(worst < 1e-4 && "x2 plays the motor twice as fast: tempo and pitch");

    // Steps 40 ms apart in the machine's time: a seek at x1 (under the 50 ms
    // ceiling), and still one at x0.5, where the paced clock makes them 80 ms
    // apart on the wall clock — a single click each until 2026-11-30.
    const auto seeking = [&](double k) {
        FloppySoundDevice d;
        assert(d.loadSamples(dir));
        d.setSampleRate(44100);
        d.setCpuClock(POM2_CPU_CLOCK_HZ * k);  // the controller's paced clock
        d.setHostPacing(k);
        std::vector<float> buf(256, 0.0f);
        const uint64_t gap = static_cast<uint64_t>(40.0 * POM2_CPU_CLOCK_HZ / 1000.0);
        uint64_t cyc = gap * 4;
        for (int i = 0; i < 4; ++i) { d.step(i, cyc); cyc += gap; }
        d.fillAudioBuffer(buf.data(), 256);
        return d.audioInSeek();
    };
    assert(seeking(1.0) && seeking(2.0) && seeking(0.5));
    std::puts("OK host_pacing_speeds_the_drive_up");
}

}  // namespace

// The debugger's Step Back re-executes history with the drive sounds
// suspended: nothing is queued while it runs, and at the end only the
// motor's last state — and only if it differs from what was last queued.
void testSuspendedForAReplay(const std::string& dir)
{
    FloppySoundDevice d;
    assert(d.loadSamples(dir, FloppySoundDevice::FormFactor::FF525));
    d.setSampleRate(44100);
    d.motor(true, true);                         // spinning before the replay
    const int before = d.queuedCommandCount();
    d.setSuspended(true);
    for (int i = 0; i < 40; ++i) d.step(i % 35, cyclesForMs(i * 6.0));
    d.click();
    d.motor(false, true);
    d.motor(true, true);                         // the replay ends with it spinning
    assert(d.queuedCommandCount() == before && "a replay queues nothing");
    d.setSuspended(false);
    assert(d.queuedCommandCount() == before && "same motor state: no new spin-up");
    d.setSuspended(true);
    d.motor(false, true);                        // this replay lands on a stopped drive
    d.setSuspended(false);
    assert(d.queuedCommandCount() == before + 1 && "the final motor state is sent");
    d.step(3, cyclesForMs(500));                 // after it, sounds flow again
    assert(d.queuedCommandCount() == before + 2);
    std::puts("  ok  suspended for a replay: silent, then the motor's final state");
}

int main()
{
    std::puts("FloppySoundDevice smoke test starting…");

    testSilenceWithoutSamples();

    const std::string dir = findSampleDir();
    if (dir.empty()) {
        std::puts("FAIL  roms/floppy_samples/ not found — the samples are tracked,");
        std::puts("      so this is a broken checkout, not a skip.");
        return 1;
    }
    std::printf("Using sample dir: %s\n", dir.c_str());

    testLoadSamples525(dir);
    testLoadSamples35 (dir);
    testMotorAudible  (dir);
    testStepAndSeek   (dir);
    testMotorHandoverHasNoHole(dir);
    testStepAfterTimeJumpIsAClick(dir);
    testMuteSilencesOutput(dir);
    testMutedDriveRunsOut(dir);
    testRapidMotorTogglePreservesLoop(dir);
    testRapidStepsNoHang(dir);
    testSameCycleStepsClampGracefully(dir);
    testReset         (dir);
    testDrainConsumesEachCommandOnce(dir);
    testCommandQueueIsBounded(dir);
    testStepCadenceUsesLiveCpuClock(dir);
    testHostPacingSpeedsTheDriveUp(dir);
    testDoorAndHeadStopExtras(dir);
    testSuspendedForAReplay(dir);

    std::puts("OK floppy_sound_smoke");
    return 0;
}
