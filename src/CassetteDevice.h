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

// CassetteDevice — Apple II built-in cassette interface, ported from
// POM1's ACI implementation.
//
// Apple II MMIO (no card needed — built into the motherboard):
//   $C020   any access toggles the cassette OUTPUT flip-flop
//           ([B] Sather, Understanding the Apple II (1983) p. 7-12, page
//            image: "The flip-flop toggles once every access to $C02X".
//            The Monitor's WRITE routine at $FECD toggles it with
//            "LDY $C020" at $FCE5, inside HEADR/WRBIT — [C] ][ and ][+
//            Monitor ROM dump.)
//   $C060   read returns bit-7 = sign of the cassette INPUT comparator
//           (the Monitor's READ routine at $FEFD reads $C060 in a tight
//            loop and times zero-crossings to recover the bit stream.)
//
// The pulse format (zero-crossing audio: a ~770 Hz header tone, one short
// sync cycle of ~200 + 250 µs, then 1 kHz "1" / 2 kHz "0" — [B] W. Gayler,
// The Apple II Circuit Description (Sams 1983) p. 94, OCR of the archive.org
// scan; [C] Monitor ROM $FCC9-$FCEB counted in cycles: 652-cycle header
// halves (784 Hz), sync 195 + 250, '0' 253 + 250, '1' 503 + 500) is
// structurally identical to the Apple-1 ACI tape format,
// just with different timing constants — POM1's pulse-extraction core
// (PCM pulse extraction, miniaudio decoders, audio queue, REW state machine)
// was ported from POM1 with the I/O addresses re-wired, and has since
// diverged from it (Schmitt band, strongest channel, the recording following
// the rewind).
//
// Two playback modes (mirrored from POM1):
//   * PROGRAM TAPE — user loaded an .aci/.wav/.mp3/.ogg and the Apple II
//                    READ routine will poll $C060 to decode the data.
//                    Pulse durations are clocked out at the CPU rate.
//   * AUDIO STREAM — loadAudioStream(): miniaudio decodes + resamples on
//                    demand; pulses don't drive $C060. No application
//                    path calls it today: the deck's Load, --tape, a drop
//                    and the SDK all go through loadTape, which decodes
//                    .mp3/.ogg/.flac as a PROGRAM tape. Only tests
//                    (cassette_stream_rate, host_pacing_law) reach it.
//
// On Apple II the cassette is always-on hardware (no plug/unplug toggle
// like POM1's ACI card), so the `aciActive` gate from POM1 is dropped:
// any loaded program tape feeds $C060 unconditionally.

#ifndef POM2_CASSETTE_DEVICE_H
#define POM2_CASSETTE_DEVICE_H

#include "AudioSource.h"
#include "CassetteLine.h"
#include "CpuClock.h"
#include "EventRing.h"
#include "third_party/miniaudio.h"

#include <algorithm>
#include <cmath>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

class CassetteDevice : public AudioSource, public RateAware
{
public:
    enum class DeckMode { NoTape, ProgramTape, AudioStream };
    DeckMode getDeckMode() const {
        if (!loadedTapeReady) return DeckMode::NoTape;
        return audioStreamMode ? DeckMode::AudioStream : DeckMode::ProgramTape;
    }

    CassetteDevice();
    /// Closes the stream decoder. NOT `= default`: a defaulted destructor
    /// leaked the miniaudio decoder and its data converter (680 bytes in 2
    /// allocations, ASan nightly) whenever a deck was destroyed with a tape
    /// still open — a profile switch or shutdown, not just the test that
    /// caught it. The three other closeAudioStream() callers are all
    /// operational paths (eject, a program-tape load, a session load); none of them is teardown.
    ~CassetteDevice() override;

    /// Full reset of every cassette-side state (loaded tape preserved,
    /// recording and playback progress wiped). Called at construction and by loadSessionState for a session with no cassette record.
    void reset();
    /// Power-on: clears the output flip-flop + cycle base (RESET keeps the level).
    /// Loaded tape, playback position, recording buffer, paused flag and
    /// rewinding flag all survive — a real deck doesn't rewind itself just
    /// because the host got power-cycled.
    void resetCpuSide();

    /// Snapshot-load / rewind mitigation ("time jump").
    ///
    /// File .pom2snap and the rewind ring omit the deck; v7 .pom2session
    /// archives separately embed program-tape playback and recording state.
    /// A CPU/RAM-only restore leaves the deck holding the ABANDONED timeline's
    /// cycle stamps while the CPU counter jumps backwards — and every stamp
    /// here is compared with unsigned subtraction, so `currentCycle -
    /// lastTapeInputCycle` wrapped to ~2^64 and the playback path saw one
    /// impossible gap (leader re-arm on the next access), while the queued
    /// pulse audio kept a segment from a future that no longer happens.
    ///
    /// This re-bases the three stamps and drops the live audio queue. What it
    /// deliberately does NOT do is roll the tape back: the recorded
    /// transitions and the playback cursor stay where they are, the same
    /// contract the block-device media follows (see
    /// `EmulationController::noteMediaWrite`). A real deck does not rewind
    /// itself because the computer went back in time either.
    void resetForTimeJump();

    /// The recording follows a rewind (CASSETTE-002, option B). A rewind
    /// frame carries `recordMark()` — how much tape was recorded, the output
    /// level and the time since the last toggle at that instant — and a
    /// rewind hands it back to `rewindRecordingTo`, which cuts the recording
    /// to that length. The cut-off part waits in a redo buffer: a scrub that
    /// goes back and then forward again puts it back. The first new toggle
    /// abandons it, as the machine's own future is abandoned. Without this
    /// the abandoned SAVE stayed on the tape and the new one was appended to
    /// it. The tape FILE, once written, is not touched.
    uint64_t recordMark() const;
    void     rewindRecordingTo(uint64_t mark);

    /// Advance the deck by `cycles` CPU cycles.
    ///
    /// Defined inline because `Memory::advanceCycles` calls it once per
    /// EMULATED INSTRUCTION — ~4 M times per 10 emulated seconds — and a
    /// Callgrind profile (2026-07-30) put it at 4.1 % of the whole emulation
    /// core *with no tape loaded*, essentially all of it call overhead to
    /// decide there was nothing to do.
    ///
    /// `currentCycle` must keep advancing even when playback is idle: it is the
    /// RECORDING timebase, and `toggleOutput()` measures pulse widths as
    /// `currentCycle - lastOutputToggleCycle`. Freezing it while idle would
    /// silently corrupt the durations of a tape recorded from a deck that never
    /// had anything loaded — which is the normal way to record one.
    void advanceCycles(int cycles)
    {
        if (cycles <= 0) return;
        // The out-of-line work only matters when the deck is actually moving.
        // advancePlayback() re-checks both flags, so this gate is a fast path,
        // not a new precondition.
        if (playbackActive.load(std::memory_order_relaxed) || rewinding)
            advancePlayback(static_cast<uint32_t>(cycles));
        currentCycle += static_cast<uint32_t>(cycles);
    }

    /// Plug something else than the deck into the two jacks (CassetteLine.h:
    /// the ADTPro Server's audio modem); null puts the deck back. Under
    /// `stateMutex` when the deck is wired to a machine. Not saved.
    void setLine(pom2::CassetteLine* line) { line_ = line; }
    pom2::CassetteLine* line() const { return line_; }

    /// $C060 read: bit-7 = sign of the cassette input comparator.
    uint8_t readTapeInput();
    /// $C020 access (read or write): toggles the cassette OUTPUT line.
    /// Returns the new output level (bit-7) so the caller can use it as
    /// the bus byte if needed.
    uint8_t toggleOutput();

    bool appendSessionState(std::vector<uint8_t>& out, std::string& error) const;
    bool loadSessionState(const std::vector<uint8_t>& bytes, std::string& error, bool apply = true);
    bool sessionReplaceable() const {
        return !audioStreamMode && (detachedSession_ || (!hasRecordedTape() && !isRecordingArmed()));
    }
    /// Decode + commit in one call, for a deck nothing else shares (tests,
    /// the SDK core). A deck wired to a running machine goes through the two
    /// halves below instead.
    bool loadTape(const std::string& path);

    /// A program tape decoded into its pulse durations, not yet on the deck.
    struct DecodedTape {
        std::vector<uint32_t> durations;
        bool        initialLevel = false;
        std::string path;
        std::string info;      ///< the tapeinfo.txt line, read with the file
    };
    /// Phase 1 of a tape load: read and decode `path` (a WAV or a compressed
    /// file is decoded in full — seconds for a long MP3) touching NO deck, so
    /// it runs with `stateMutex` released. Static on purpose: the decoder
    /// cannot reach the live deck, which a session save reads under the lock.
    static bool decodeTapeFile(const std::string& path, DecodedTape& out,
                               std::string& error);
    /// Phase 2: put a decoded tape on the deck — the durations swap and the
    /// transport reset. Memory only; the caller holds `stateMutex` when the
    /// deck is wired to a machine (EmulationController::loadTape).
    bool commitDecodedTape(DecodedTape&& tape);

    /// Mount `path` as a STREAMED audio tape: the file stays on disk and is
    /// decoded on demand at the host rate, instead of being converted to a
    /// pulse-duration list up front (`loadTape`). Public since 2026-09-12 —
    /// it was private, and nothing in the tree called it, so DeckMode::
    /// AudioStream and everything built on it (seek, position/total in
    /// seconds) was unreachable code.
    bool loadAudioStream(const std::string& path);
    bool saveTape(const std::string& path) const;
    /// The recording, copied — take it under stateMutex, write it without:
    /// `saveTape` from the controller used to take the deck OFF the bus for
    /// the whole write, and every $C020 toggle a still-running SAVE made in
    /// that window was lost (an odd count inverted the rest of the capture).
    struct RecordingCopy {
        std::vector<uint32_t> durations;
        bool initialLevel = false;
        bool overflow     = false;
    };
    RecordingCopy copyRecording() const
    { return { recordedDurations, recordedInitialLevel, recordingOverflow }; }
    static bool saveRecording(const RecordingCopy& rec, const std::string& path,
                              std::string& error);

    void rewindTape();
    /// A REW in progress reaches the start of the tape now, whatever machine
    /// time it still needed. For a host that presses REW then PLAY with no
    /// machine time between them (the SDK, `--rewind --play`): PLAY releases
    /// REW, so the tape would otherwise play on from where it stood. Nothing
    /// when no REW is in progress. The desktop deck never calls it: there a
    /// PLAY pressed during a REW stops the tape where it is.
    void finishRewind();
    /// PLAY continues from where the tape stands, as a real deck does: STOP
    /// and PLAY again reaches the next program of a multi-program tape; REW
    /// (or loading the tape) is what goes back to the start. Still armed:
    /// the tape moves at the Monitor's first $C060 read. The rule is one
    /// constant, `kPlayResumesWhereStopped` (CassetteDevice.cpp).
    void playTape();
    /// Releases PLAY / REW; the head stays where it is, mid-half-cycle
    /// included, so the next PLAY carries on with the same level.
    void stopTape();
    void ejectTape();
    void clearRecordedTape();
    /// Off: the guest's $C020 edges are heard (the monitor) and never
    /// captured, so no recording ever starts. For a host that never saves a
    /// tape (the libretro core): a capture in progress made every save state
    /// impossible, and clearing it each frame also cleared the monitor's
    /// audio (bug hunt 2026-12-09, rounds 3 and 4). On by default.
    void setCaptureEnabled(bool on) { captureEnabled_ = on; }

    void setPlaybackPaused(bool paused);
    bool isPlaybackPaused() const { return playbackPaused.load(std::memory_order_relaxed); }

    /// "Leader auto-rewind" — POM2-only convenience that re-arms the
    /// tape at the start when the Monitor's READ routine hasn't polled
    /// `$C060` for ≥ 500 ms (assumes user was typing in BASIC and
    /// wants the next READ to see the leader fresh). MAME never
    /// rewinds — turn this OFF for custom loaders that poll the
    /// cassette input sporadically (Penguin Software fast loaders,
    /// some BASIC games with "loading…" prompts). Default OFF as of
    /// 2026-05-16. Persisted as `cassette_auto_rewind`.
    void setAutoRewind(bool enable) { autoRewindEnabled = enable; }
    bool isAutoRewindEnabled() const { return autoRewindEnabled; }

    /// Stream-mode only seek (no-op in pulse mode).
    void seekRelativeSeconds(double deltaSeconds);

    /// Stream-mode only: current cursor / total length in seconds.
    double getPlaybackPositionSeconds() const;
    double getPlaybackTotalSeconds() const;

    bool hasLoadedTape() const { return loadedTapeReady; }
    bool hasRecordedTape() const { return !recordedDurations.empty(); }
    bool isRecordingArmed() const { return recordingStarted; }
    bool isPlaybackActive() const { return playbackActive; }
    bool isPlaybackArmed()  const { return playbackArmed; }
    bool isRewinding()      const { return rewinding; }
    bool isAudioAvailable() const { return audioAvailable; }
    bool isAudioStreamMode() const { return audioStreamMode; }
    size_t getLoadedTransitionCount() const {
        if (!audioStreamMode) return loadedDurations.size();
        std::lock_guard<std::mutex> lock(audioStreamMutex);
        return static_cast<size_t>(audioStreamTotalFrames);
    }
    size_t getRecordedTransitionCount() const { return recordedDurations.size(); }
    /// Seconds of tape behind the head, for the deck's counter: the loaded
    /// program tape's halves already played (file timebase, so real tape
    /// time on any standard), or an audio stream's cursor. It moves only
    /// when the tape does — never while the machine is paused, k times
    /// faster under the speed menu's xk. Under stateMutex. Incremental: a
    /// full sum only after the list was replaced.
    double tapePositionSeconds() const;
    /// Seconds of output recorded so far, the half under way included.
    double recordedSeconds() const;
    /// The loaded program tape's half-cycle durations, in cycles of the
    /// file timebase (kTapeFileTimebaseHz); empty for an audio stream.
    const std::vector<uint32_t>& getLoadedDurations() const { return loadedDurations; }
    static constexpr double tapeFileTimebaseHz() { return kTapeFileTimebaseHz; }
    const std::string& getLoadedTapePath() const { return loadedTapePath; }
    const std::string& getLoadInfo()       const { return loadInfo; }
    const std::string& getLastError()      const { return lastError; }
    void setLastError(const std::string& e) { lastError = e; }

    /// AudioSource — generates cassette audio samples.
    void fillAudioBuffer(float* output, int frameCount) override;

    void setAudioAvailable(bool available) { audioAvailable = available; }
    /// The host rate every cassette timing derives from. A stream-mode
    /// tape's decoder is opened AT this rate (`ma_decoder_config_init`), so
    /// changing it afterwards used to leave the decoder converting to the
    /// old one: the tape then played at the wrong speed, and a guest LOAD
    /// mis-timed its 770 Hz / 2 kHz windows into an I/O ERROR on a tape
    /// that was fine. Defined out of line since 2026-09-12 (bug hunt #19):
    /// it reopens the decoder, keeping the playback position in seconds.
    void setAudioOutputSampleRate(uint32_t hz);
    /// RateAware override — forwards to setAudioOutputSampleRate so
    /// AudioDevice::addSource auto-config Just Works.
    void setSampleRate(uint32_t hz) override { setAudioOutputSampleRate(hz); }

    void  setVolume(float v);
    float getVolume() const { return volume.load(std::memory_order_relaxed); }
    void  setMuted(bool m) { muted.store(m, std::memory_order_relaxed); }
    bool  isMuted() const  { return muted.load(std::memory_order_relaxed); }

    /// Arm recording without requiring a CPU $C020 toggle. `--rec`
    /// (CliRunner) and the SDK's armCassetteRecording use this so a scripted
    /// run can capture output that the program emits as soon as it reaches
    /// the cassette. The deck's REC button does not: it clears the capture
    /// (clearTapeCapture) and the first $C020 toggle starts the next one.
    void armRecording() { beginRecordingIfNeeded(); }

    /// Retune the realtime pulse-audio cycles→samples conversion to the
    /// actual emulated CPU clock (PAL ≈ 1.0156 MHz vs NTSC ≈ 1.0227 MHz).
    /// Under PAL the CPU emits ~0.7 % fewer cycles per real second than the
    /// NTSC constant assumes, so the pulse queue drains faster than it fills
    /// (~330 samples/s short at 48 kHz) — periodic level dips, the same
    /// starvation SpeakerDevice::setCpuClock fixes. Called from
    /// EmulationController::setVideoStandard and, at every change of speed,
    /// from applyClockLocked (under stateMutex, worker running) with the
    /// stock clock times the speed menu's pacing, never the accelerator's
    /// multiplier (the deck counts beam cycles). Read by
    /// queueAudioSegment on the CPU thread; atomic so realtimeClockHz() may
    /// be read without stateMutex.
    void setCpuClock(double hz) { realtimeTimebaseHz_.store(hz > 1.0 ? hz : 1.0); }
    /// The video standard's crystal clock: the deck counts its cycles
    /// (Memory::cassetteAdvanceCycles), while a tape's durations are in the
    /// file timebase (kTapeFileTimebaseHz, NTSC nominal). Converted where
    /// they meet — playback and capture — or every tape ran 0.69 % slow on a
    /// PAL machine and every PAL capture exported 0.69 % fast (bug hunt
    /// 2026-12-09). Exactly 1:1 on NTSC.
    void setStandardClock(double hz) { if (hz > 1.0) standardHz_ = hz; }
    double realtimeClockHz() const { return realtimeTimebaseHz_.load(); }
    /// The speed menu's pacing k (HostPacing.h), for the AUDIO-FILE deck
    /// (DeckMode::AudioStream): a host player the machine does not read, and
    /// still a peripheral of the machine — at xk it plays k times faster,
    /// pitch included, and it stops with the machine (the suspended bus).
    /// The program tape needs no k: it advances on the machine's cycles
    /// (beam cycles, Memory::cassetteAdvanceCycles) and its monitor converts
    /// at the paced clock above.
    void setHostPacing(double k);
    double hostPacing() const { return hostPacing_.load(std::memory_order_relaxed); }

private:
    // The Apple II cassette (and its tape file format) is timed in CPU
    // cycles. Same constant as POM1: a tape's durations are CPU cycles of
    // this nominal clock, so .wav/.mp3 round-trip without drift.
    // kTapeFileTimebaseHz stays at the NTSC nominal even on PAL machines —
    // it defines the *file format's* cycle timebase, not playback pacing.
    static constexpr uint32_t kTapeFileTimebaseHz =
        static_cast<uint32_t>(POM2_CPU_CLOCK_HZ);
    // Realtime monitor-audio timebase — see setCpuClock above.
    std::atomic<double> realtimeTimebaseHz_{
        static_cast<double>(POM2_CPU_CLOCK_HZ)};
    double standardHz_ = static_cast<double>(POM2_CPU_CLOCK_HZ);   // setStandardClock
    /// A file-timebase duration as the deck's cycles, and back.
    uint32_t fileToDeck(uint32_t d) const
    {
        if (standardHz_ == static_cast<double>(kTapeFileTimebaseHz)) return d;
        return static_cast<uint32_t>(std::min<double>(4294967295.0,
            std::llround(static_cast<double>(d) * standardHz_ / kTapeFileTimebaseHz)));
    }
    uint32_t deckToFile(uint64_t c) const
    {
        if (standardHz_ == static_cast<double>(kTapeFileTimebaseHz))
            return static_cast<uint32_t>(std::min<uint64_t>(c, UINT32_MAX));
        return static_cast<uint32_t>(std::min<double>(4294967295.0,
            std::llround(static_cast<double>(c) * kTapeFileTimebaseHz / standardHz_)));
    }
    static constexpr uint32_t kWavFileSampleRate = 44100;
    static constexpr size_t kMaxRecordedTransitions = 1u << 20;

    void queueAudioSegment(uint32_t cycles, bool level);
    void stopPulseAudio();
    void advancePlayback(uint32_t cycles);
    void advanceRewind(uint32_t cycles);
    static constexpr uint32_t kRewSpeedFactor = 20;

    // The decoders (phase 1 of decodeTapeFile): static, so they cannot touch
    // the live deck while they run unlocked.
    static bool decodeAciTape(const std::string& path, std::vector<uint32_t>& durations,
                              bool& initialLevel, std::string& error);
    static bool saveAciTape(const RecordingCopy& rec, const std::string& path, std::string& error);
    static bool decodeWavTape(const std::string& path, std::vector<uint32_t>& durations,
                              bool& initialLevel, std::string& error);
    static bool saveWavTape(const RecordingCopy& rec, const std::string& path, std::string& error);
    static bool decodeMiniaudioTape(const std::string& path, std::vector<uint32_t>& durations,
                                    bool& initialLevel, std::string& error);
    void closeAudioStream();

    bool loadPlaybackDurations(std::vector<uint32_t> durations,
                               bool initialLevel,
                               const std::string& path);

    void resetPlaybackState();
    void beginRecordingIfNeeded();
    void clearLiveAudioState();
    void armPlaybackAtStart();
    void startPlaybackHere();
    void haltRewind();

    static std::string lookupTapeInfo(const std::string& path);

private:
    pom2::CassetteLine* line_ = nullptr;   // non-owning; see setLine
    bool detachedSession_ = false;
    bool audioAvailable = false;
    bool autoRewindEnabled = false;     // see setAutoRewind
    std::atomic<uint32_t> audioOutputSampleRate{kWavFileSampleRate};

    struct AudioSegment {
        uint32_t remainingSamples;
        float    sampleValue;
    };

    mutable std::mutex audioMutex;
    pom2::EventRing<AudioSegment> audioQueue;   // the mixer's side frees nothing
    // The CPU fills the queue a chunk at a time, the audio thread drains it
    // a buffer at a time; draining from the first sample left every gap
    // between two chunks as a hole of silence. The pulse stream starts (and
    // restarts after running dry) only once kMonitorLeadSecs is queued —
    // the lead SpeakerDevice keeps for the same reason. Under audioMutex.
    static constexpr double kMonitorLeadSecs = 0.04;
    uint64_t queuedSamples_ = 0;
    bool     monitorPrimed_ = false;
    float    audioPlaybackSample       = 0.0f;
    // Atomic: touched by the program-tape fill path (under audioMutex), the
    // stream fill path (under audioStreamMutex) and setPlaybackPaused — i.e.
    // across different locks, so a plain int would be a visibility race.
    std::atomic<uint32_t> audioRampInSamplesRemaining{0};

    // Mechanical "clunk" mixed on top of whatever is playing whenever the
    // deck mode flips (NoTape ↔ ProgramTape ↔ AudioStream).
    std::vector<float> clickBuffer;
    size_t   clickCursor   = 0;
    DeckMode lastDeckMode  = DeckMode::NoTape;

    void playMechanicalClick();
    void fireClickIfModeChanged();

    uint64_t currentCycle = 0;
    double   audioSampleRemainder = 0.0;

    bool     outputLevel             = false;
    bool     recordedInitialLevel    = false;
    // Explicit "a recording is underway" flag. The old test — no toggle
    // recorded yet AND no durations — is not the same predicate: after a
    // reset or a cleared tape both hold again while recording is still
    // armed, so the first $C020 toggle after that re-ran the start path and
    // the capture never began. Ported from
    // refactor/core-boundaries-and-coordinators, pinned by pom2_core_api.
    bool     recordingStarted        = false;
    bool     captureEnabled_         = true;   // setCaptureEnabled
    uint64_t lastOutputToggleCycle   = 0;
    std::vector<uint32_t> recordedDurations;
    std::vector<uint32_t> recordRedo_;   // cut off by a rewind; see rewindRecordingTo
    // Bumped whenever loadedDurations / recordedDurations is replaced or cut
    // (an append is not): the counter caches below then sum it again.
    uint64_t loadedGen_ = 0, recordGen_ = 0;
    mutable uint64_t playedGen_ = ~uint64_t{0}, playedIndex_ = 0, playedSum_ = 0;
    mutable uint64_t recSumGen_ = ~uint64_t{0}, recSumCount_ = 0, recSum_ = 0;
    bool recordingOverflow = false;

    bool     inputLevel        = false;
    bool     loadedInitialLevel = false;
    bool     loadedTapeReady   = false;
    bool     playbackArmed     = false;
    uint64_t lastTapeInputCycle = 0;
    // Atomic: in AudioStream mode the audio-callback thread reads AND writes
    // this (fillAudioBuffer), while advancePlayback() on the CPU thread and
    // playTape/stopTape/etc. on the UI thread touch it under stateMutex only —
    // the two lock domains don't serialise, so a plain bool is a data race.
    std::atomic<bool> playbackActive{false};
    uint64_t cyclesUntilInputToggle = 0;
    size_t   playbackIndex     = 0;
    bool     rewinding         = false;
    uint64_t rewCarryCycles    = 0;
    std::vector<uint32_t> loadedDurations;
    std::string loadedTapePath;
    std::string loadInfo;

    std::atomic<float> volume{1.0f};
    std::atomic<bool>  muted{false};
    std::atomic<bool>  playbackPaused{false};

    // Stream mode: miniaudio decodes the file on demand at the device
    // output rate, no pulse extraction.
    mutable std::mutex audioStreamMutex;
    // Atomic: read lock-free on the audio-callback thread (fillAudioBuffer's
    // first branch, before any lock) while the UI thread flips it in
    // loadTape/ejectTape/loadAudioStream — a plain bool here is a data race.
    std::atomic<bool> audioStreamMode{false};
    struct StreamDecoderDeleter { void operator()(ma_decoder* decoder) const; };
    using StreamDecoder = std::unique_ptr<ma_decoder, StreamDecoderDeleter>;
    StreamDecoder audioStreamDecoder;
    uint32_t  audioStreamRate         = 0;
    uint64_t  audioStreamCursor       = 0;
    uint64_t  audioStreamTotalFrames  = 0;
    // The paced read of the stream (setHostPacing, readStreamPaced), under
    // audioStreamMutex.
    std::atomic<double> hostPacing_{1.0};
    std::vector<float>  streamBuf_;
    std::size_t         streamBufPos_ = 0;
    double              streamFrac_ = 0.0;
    float               streamPrev_ = 0.0f, streamNext_ = 0.0f;
    bool                streamPrimed_ = false;
    bool                streamHasNext_ = false;
    static StreamDecoder openStreamDecoder(const std::string& path, uint32_t rate);
    void resetStreamRead(uint64_t frame);
    int readStreamPaced(float* output, int frameCount, double k);

    mutable std::string lastError;
};

#endif // POM2_CASSETTE_DEVICE_H
