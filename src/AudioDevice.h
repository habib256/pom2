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

// Central audio output (miniaudio). Mixes registered AudioSource instances
// into the device's INTERLEAVED STEREO float32 output buffer. Ported from
// POM1's AudioDevice. The browser build runs it too, through miniaudio's
// WebAudio backend (the __EMSCRIPTEN__ paths: platform detection, the
// localStorage rung, no re-open mid-session).
//
// ── Why the bus is stereo (2026-08-01) ───────────────────────────────────
// The Mockingboard is a stereo card: [D] MAME gives it one 2-channel speaker
// with AY1 on channel 0 and AY2 on channel 1 (`a2mockingboard.cpp:159-165 @ mame0289`),
// and the Phasor gets a second one, left = AY1+AY2, right = AY3+AY4
// (`:192-208 @ mame0289`). Summing both chips to one channel destroyed the deliberate
// A/B/C pan that music like Digidream 1 writes.
//
// The MONO CONTRACT IS UNCHANGED. `fillAudioBuffer` still hands a source a
// single-channel buffer; the mixer places it with `AudioSource::pan`, whose
// default (centre) gives unity gain on BOTH channels — so speaker, cassette
// and floppy sounds keep exactly the level they had. A source that is
// natively stereo overrides `fillAudioBufferStereo` instead, which lets the
// cards migrate one at a time.

#ifndef POM2_AUDIO_DEVICE_H
#define POM2_AUDIO_DEVICE_H

#include <algorithm>   // std::max — getMasterPeak folds the two channels
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

#include "AudioBufferPolicy.h"
#include "AudioMix.h"
#include "AudioSource.h"

#include <atomic>
#include <chrono>

struct ma_device;

namespace pom2 { class AudioCaptureRing; }

class AudioDevice
{
public:
    static constexpr uint32_t kSampleRate = kAudioSampleRate;
    /// Interleaved stereo. `mixSources` writes frameCount * kChannels
    /// floats — callers sizing a buffer must account for both.
    static constexpr uint32_t kChannels   = 2;

    AudioDevice();
    /// Offline mixing uses kSampleRate and starts no host callback. Callers
    /// drive mixSources themselves, including in deterministic mixer tests.
    enum class OutputMode { Host, Offline };
    explicit AudioDevice(OutputMode mode);
    ~AudioDevice();

    void addSource(AudioSource* source);
    void removeSource(AudioSource* source);

    bool isAvailable() const { return audioAvailable; }

    /// Sample rate negotiated with the OS device. miniaudio frequently
    /// picks 48 kHz on Apple Silicon even when 44.1 kHz is requested;
    /// cycle-driven sources must render at this rate or drift by the ratio:
    /// every RateAware source is told it by `addSource`, and again after a
    /// re-open (`reopen`, `reconfigurePeriod`).
    uint32_t getActualSampleRate() const { return actualSampleRate; }

    /// Master gain applied after per-source mix, before clamp. Range
    /// [0, 2]. UI mixer panel binds directly to these atomics.
    void  setMasterVolume(float v);
    float getMasterVolume() const { return masterVolume_.load(std::memory_order_relaxed); }
    void  setMasterMuted(bool m) { masterMuted_.store(m, std::memory_order_relaxed); }
    bool  isMasterMuted() const  { return masterMuted_.load(std::memory_order_relaxed); }
    /// Silence the output for a while WITHOUT touching the user's mute: the
    /// ADTPro server holds it while it plays a tape to a real Apple II down
    /// the same sound output (MainWindow_AdtPro.cpp). Not a setting — never
    /// saved, so a quit or an autosave in the middle of a tape cannot leave
    /// the next launch muted, which setting `master_muted` itself would do.
    void  setOutputHeld(bool h) { outputHeld_.store(h, std::memory_order_relaxed); }
    bool  isOutputHeld() const  { return outputHeld_.load(std::memory_order_relaxed); }

    /// Silence the machine, not the host's own tools (the AY keyboard, the
    /// SFX preview): speed MAX, set by EmulationController with the speed.
    /// Not a setting either, and never saved.
    void  setMachineMuted(bool m) { machineMuted_.store(m, std::memory_order_relaxed); }
    bool  isMachineMuted() const  { return machineMuted_.load(std::memory_order_relaxed); }

    /// Fold the stereo mix back down to a centred mono image
    /// (0.5 * (L + R) on both channels — the exact signal the bus
    /// produced before it went stereo). For mono playback hardware, and
    /// for users who would rather not have a single-AY tune (Digidream 2
    /// never touches chip 2) come out of the left speaker only. Off by
    /// default: the hardware IS stereo, and that is what MAME renders.
    void setMonoDownmix(bool m) { monoDownmix_.store(m, std::memory_order_relaxed); }
    bool isMonoDownmix() const  { return monoDownmix_.load(std::memory_order_relaxed); }

    /// Post-clamp peak abs amplitude of the last mixed buffer, same
    /// release envelope as AudioSource::lastBufferPeak. Mirrors what
    /// the OS actually heard, so the master meter reflects clipping
    /// (saturates at 1.0). Read by the mixer panel. `getMasterPeak` is
    /// the louder of the two channels, so a single meter still shows
    /// clipping on either side.
    float getMasterPeakL() const { return mix_.peakL.load(std::memory_order_relaxed); }
    float getMasterPeakR() const { return mix_.peakR.load(std::memory_order_relaxed); }
    float getMasterPeak() const
    {
        return std::max(mix_.peakL.load(std::memory_order_relaxed),
                        mix_.peakR.load(std::memory_order_relaxed));
    }

    /// Discontinuities per second in the POST-CLAMP bus, the master half of
    /// AudioSource::clicksPerSecond. The per-source tally measures each
    /// source's own output BEFORE the sum, the pan law and the master gain,
    /// so by construction it cannot see a crackle the MIXER made: hard
    /// clipping when the sources sum past full scale (measured: three 0.9
    /// tones clip 36 % of frames while every source row reads 0.0), a
    /// source appearing or vanishing mid-stream (a card plug, a profile
    /// rebuild), a pan flip, or the suspend cut. Without this the Audio
    /// panel's advice — "the crackle comes from the row that shows a
    /// number" — has no row to point at for any of them.
    float getMasterClicksPerSecond() const
    {
        return mix_.clicks.load(std::memory_order_relaxed);
    }

    /// Suspend machine audio without changing any source's state or the
    /// user's mixer settings. The emulated machine can be halted (toolbar
    /// pause, a debugger breakpoint, a profile switch, a rewind scrub) while
    /// the host device keeps calling us at 60-ish buffers a second: the
    /// free-running sources — the AY generators on a Mockingboard/Phasor,
    /// the floppy motor loop — have no idea the CPU stopped and go on
    /// droning the last register set for as long as the machine is paused.
    /// `EmulationController::setMode` drives this. Host instruments can keep playing.
    /// Suspending here rather than in each source also freezes the speaker's
    /// cycle→sample cursor (it is not called), so a pause no longer runs it
    /// ahead of the producer; the consumer-ahead re-anchor in
    /// `SpeakerDevice::fillAudioBuffer` remains for time jumps and worker
    /// stalls.
    void setSuspended(bool s) { suspended_.store(s, std::memory_order_relaxed); }
    bool isSuspended() const  { return suspended_.load(std::memory_order_relaxed); }

    /// Mix all registered sources into `output` (clamped to [-1, +1]).
    /// Called from miniaudio's data callback. `output` is INTERLEAVED
    /// STEREO and must hold `frameCount * kChannels` floats.
    void mixSources(float* output, int frameCount);

    /// Audition mono samples on host output at their recorded rate (the
    /// device's; another rate plays nothing). While they play they REPLACE
    /// the mix, master gain applied, and are not captured.
    void playInspectorAudio(std::vector<float> samples, uint32_t rate);
    /// AUDIO-013: hand every mixed buffer — post-master, post-clamp, before
    /// the inspector's audition — to a capture ring as well (WavRecorder.h).
    /// Null stops. Takes the sources lock, so once this returns no push is
    /// in flight and the previous ring may be destroyed.
    void setCaptureRing(pom2::AudioCaptureRing* ring);

    // ── Device buffer (AudioBufferPolicy.h) ────────────────────────────
    using Platform = pom2::AudioBufferPolicy::Platform;
    /// What this build runs on, as the policy sees it: decided once at
    /// construction (compile-time, plus the browser's user agent).
    Platform platform() const { return platform_; }
    /// The period the device is open with, in frames; `kPeriods` of them
    /// make the buffer. Offline mode reports the platform default.
    uint32_t periodFrames() const { return periodFrames_.load(std::memory_order_relaxed); }
    double   bufferSeconds() const
    {
        return pom2::AudioBufferPolicy::bufferSeconds(periodFrames(), actualSampleRate);
    }
    /// Data callbacks that arrived later than the whole buffer could have
    /// lasted (`AudioBufferPolicy::callbackIsLate`): each one is a hole the
    /// listener heard. Counted on the audio thread, read by the UI; the
    /// coordinator climbs the ladder on them.
    uint64_t lateCallbacks() const { return lateCallbacks_.load(std::memory_order_relaxed); }
    uint64_t callbacks() const { return callbacks_.load(std::memory_order_relaxed); }
    /// Re-open the device with another period, keeping every registered
    /// source (each RateAware one is told the rate again, which may have
    /// changed with the device). UI thread: miniaudio stops and joins the
    /// audio thread inside, so nothing races the source list. False when
    /// the new device could not be opened — audio is then disabled, as a
    /// failed first open leaves it.
    ///
    /// **In the browser the device is never re-opened mid-session**
    /// (`appliesAtNextLoad()`): the rung is remembered in `localStorage`
    /// and the NEXT load opens the device with it. miniaudio's WebAudio
    /// re-open tears `window.miniaudio` down and rebuilds it with a fresh
    /// AudioContext under the autoplay policy, and the first run that
    /// climbed a rung mid-session killed the page's main loop (the WASM
    /// smoke went red on its pause click, 2026-11-01). `periodFrames()`
    /// keeps reporting the device as opened; `nextLoadPeriodFrames()` is
    /// the remembered rung.
    /// `pinned`: the user chose it (Audio panel / settings), so the browser
    /// keeps it at the next load even below its default (WASM-5).
    bool reconfigurePeriod(uint32_t periodFrames, bool pinned = false);
    /// Close and open the device again at the current period, keeping every
    /// source — for a device that went away or changed under the session
    /// (`AudioDeviceWatch.h` decides when). UI thread, like the call above.
    /// False when nothing could be opened; `quiet` then keeps the failure out
    /// of the log, for the periodic retries of a machine with no output.
    /// Never in the browser.
    bool reopen(bool quiet = false);
    /// True for a device meant to reach the host's output, opened or not.
    bool hostMode() const { return hostMode_; }
    /// Signals from the backend since the last call (cleared by the read):
    /// the output was rerouted to another device; the device stopped without
    /// POM2 asking. Set on a backend thread, read by the UI thread.
    bool takeRerouted() { return rerouted_.exchange(false, std::memory_order_relaxed); }
    bool takeStopped()  { return stopped_.exchange(false, std::memory_order_relaxed); }
    static constexpr bool appliesAtNextLoad()
    {
#ifdef __EMSCRIPTEN__
        return true;
#else
        return false;
#endif
    }
    uint32_t nextLoadPeriodFrames() const { return nextLoadPeriodFrames_; }

private:
    bool initAudio(uint32_t periodFrames, bool quiet = false);
    void shutdownAudio();
    bool hostMode_ = false;
    std::atomic<bool> rerouted_{false};
    std::atomic<bool> stopped_{false};
    /// True while POM2 itself is closing the device, so the backend's
    /// "stopped" is not taken for a device that went away.
    std::atomic<bool> closing_{false};
    static Platform detectPlatform();

    std::vector<AudioSource*> sources;
    pom2::AudioCaptureRing* captureRing_ = nullptr;   // guarded by sourcesMutex
    std::vector<float> inspectorAudio_;
    std::size_t inspectorPosition_ = 0;
    uint32_t inspectorRate_ = 0;
    mutable std::mutex sourcesMutex;
    /// Scratch + ramp + meters for the shared mix law (`AudioMix.h`).
    pom2::MixBusState mix_;
    bool audioAvailable = false;
    uint32_t actualSampleRate = kSampleRate;

    std::atomic<float> masterVolume_{1.0f};
    std::atomic<bool>  masterMuted_{false};
    std::atomic<bool>  outputHeld_{false};    // see setOutputHeld
    std::atomic<bool>  machineMuted_{false};  // see setMachineMuted
    std::atomic<bool>  monoDownmix_{false};
    // Default FALSE: a bare AudioDevice (tests, headless composition) must
    // behave exactly as before. Only an explicit setMode(Stopped) mutes it.
    std::atomic<bool>  suspended_{false};

    Platform platform_ = Platform::Desktop;
    std::atomic<uint32_t> periodFrames_{pom2::AudioBufferPolicy::kMinPeriodFrames};
    uint32_t nextLoadPeriodFrames_ = pom2::AudioBufferPolicy::kMinPeriodFrames;
    // Browser only: the rung remembered across loads (localStorage).
    static uint32_t rememberedPeriodFrames(bool* pinned = nullptr);
    static void     rememberPeriodFrames(uint32_t frames, bool pinned);
    std::atomic<uint64_t> lateCallbacks_{0};
    std::atomic<uint64_t> callbacks_{0};
    // Audio thread only. Reset by the UI thread in `reconfigurePeriod`,
    // between the old thread's join and the new one's start.
    bool haveLastCallback_ = false;
    std::chrono::steady_clock::time_point lastCallback_{};

    struct MaDeviceDeleter { void operator()(ma_device* d) const noexcept; };
    std::unique_ptr<ma_device, MaDeviceDeleter> device;
    static void audioDataCallback(ma_device* pDevice, void* pOutput,
                                  const void* pInput, uint32_t frameCount);
    static void miniaudioLogCallback(void* pUserData, uint32_t level,
                                     const char* pMessage);
    /// `notification` is a `const ma_device_notification*`; untyped here
    /// because miniaudio declares that struct anonymously, so it cannot be
    /// forward-declared and this header does not include miniaudio.
    static void notificationCallback(const void* notification);
};

#endif // POM2_AUDIO_DEVICE_H
