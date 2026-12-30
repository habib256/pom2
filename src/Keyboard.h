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

// Keyboard — the Apple II keyboard latch and the host paste FIFO, split out
// of the Memory god-object (TODO P2, "one concern per file").
//
// The hardware is a single-byte latch: $C000 reads `key | strobe`, $C010
// clears the strobe (the byte stays latched — KEYIN re-polls until a fresh
// key arrives). POM2 adds a host paste FIFO behind it: pasted text lands one
// byte at a time, promoted into the latch by the next `readLatch()` once the
// strobe is clear — and, after a Return, once the line is taken
// (pasteHeld / MemoryPaste.cpp) — so the ROM's own strobe-and-poll loop clocks it out at
// exactly the rate it consumes.
//
// Threading: writers (the GLFW key callback on the UI thread, the AI-control
// HTTP thread, the clipboard path) serialise on `mtx_`. The CPU worker's hot
// $C000 read does NOT take the lock — it reads `mirror_`, an atomic
// republished under `mtx_` after every change, because a mutex on that path
// measured ~5 % of a banner profile. `lastKey7()` is the locked read used by
// the cold $C011/$C012/$C019 IIe status registers, which carry the last char
// in their low 7 bits. Pinned by `input_io_smoke`, `paste_smoke` and
// `ui_worker_contention`.
//
// **Absent from the desktop snapshots, sessions and rewind ring** (reviewed 2026-09-06).
// It is NOT absent everywhere: appendSdkState / loadSdkState carry the latch, its
// flags and the paste FIFO in the SDK / libretro save state (Pom2Core_Snapshot.cpp),
// in a .pom2rec's start levels (EmulationController_Input.cpp) and in Step Back's
// per-frame replay (EmulationController_TimeTravel.cpp). For the desktop paths: both the
// latch and the FIFO are HOST INPUT in flight, not machine state:
//
//   * The latch is the last key the USER pressed. Restoring it would
//     re-deliver a keystroke the guest already consumed — a rewind past a
//     RETURN would make the restored machine take that RETURN a second time,
//     which is the opposite of "the machine goes back, the user's hands do
//     not". Conversely it would drop a press the user made during a scrub.
//   * The paste FIFO is a queue the user started from the host; rewinding it
//     would re-type text the guest already received, and running it forward
//     would silently swallow the rest.
//   * Both live behind `mtx_`, written from the UI / AI-control threads,
//     while a snapshot restore holds `stateMutex` — the two lock domains do
//     not serialise, so a captured value can be stale before it is written
//     back.
//
// The consequence is bounded and correct: after a restore the guest sees
// whatever the host has typed since, and nothing it already read.

#ifndef POM2_KEYBOARD_H
#define POM2_KEYBOARD_H

#include "HostIoEpoch.h"

#include <atomic>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

namespace pom2 {

/// Where a live key's character comes from (Keyboard::queueKey). The values
/// are recorded (a `.pom2rec` Key event's `b`): never renumber them.
enum class KeySource : uint8_t {
    HeldKey  = 0,   // typed by the host key just pressed (setKeyHeld)
    Injected = 1,   // no key of its own: on-screen keyboard, gamepad, kiosk
};

/// A text cut at a byte cap may end inside a UTF-8 character, and the paste
/// judges well-formedness for the whole buffer: one cut sequence turned every
/// "é" of the file into Apple high-ASCII, "C)". Backs off to the last
/// character boundary. Shared by the file paste and `--paste` (bug hunts
/// 2026-10-23, 2026-12-09).
inline void trimUtf8Tail(std::string& text)
{
    const std::size_t end = text.size();
    std::size_t back = 0;
    while (back < 4 && end > back &&
           (static_cast<unsigned char>(text[end - 1 - back]) & 0xC0) == 0x80)
        ++back;
    if (end > back) {
        const unsigned char lead = static_cast<unsigned char>(text[end - 1 - back]);
        const std::size_t need = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3
                               : lead >= 0xC0 ? 2 : 1;
        if (lead >= 0xC0 && back + 1 < need) text.resize(end - 1 - back);
    }
}

class Keyboard
{
public:
    // Runaway-paste guard: the live FIFO never exceeds this, so repeated
    // pastes from the clipboard or the AI-control path can't grow it without
    // bound.
    static constexpr std::size_t kPasteMaxChars = 4096;

    // Hot path: the $C000 read. `key | (strobe ? 0x80 : 0)`, lock-free.
    uint8_t latchMirror() const { return mirror_.load(std::memory_order_relaxed); }

    // The $C000 READ — the guest LOOKING for a key, and where a draining host
    // paste hands over its next byte. It cannot be done in clearStrobe(): that
    // re-armed the strobe inside the same $C010 access, so the //e's own "wait
    // for the key to come back up" idiom (BIT $C010 / LDA $C010 : BMI -) read
    // AKD high forever and ate one queued byte per poll — a ten-character
    // paste delivered one and dropped nine. Lock-free when there is nothing to
    // promote; the mutex is taken only for the hand-over itself.
    uint8_t readLatch();

    // Line-at-a-time paste. Once a paste hands over a Return with more text
    // queued, it HOLDS until whoever owns time and the screen (Memory,
    // MemoryPaste.cpp) sees the line taken and calls releasePasteHold().
    // The strobe alone is not enough for software that empties the keyboard
    // into a ring of its own — the SoftCard II's CP/M server keeps 256
    // bytes and drops the rest, and a 560-byte paste lost 25 lines of 80.
    // sbabcoc's ReplicApple2Plus TypingFeeder paces the same way.
    bool pasteHeld() const { return pasteHeld_.load(std::memory_order_relaxed); }
    void releasePasteHold() {
        std::lock_guard<std::mutex> lk(mtx_);
        pasteHeld_.store(false, std::memory_order_relaxed);
    }

    /// Key strobes so far: one per character that enters the latch as a key
    /// PRESS (live, injected or pasted), none for an auto-repeat. The //c's
    /// port 2 watches it (SuperSerialCard::keyStrobe, the source is there).
    const std::atomic<uint32_t>& strobeCount() const { return strobes_; }

    // The last latched character, low 7 bits, taken under the lock — the
    // value the IIe $C011/$C012/$C019 status reads fold into bit 0-6.
    uint8_t lastKey7() const {
        std::lock_guard<std::mutex> lk(mtx_);
        return static_cast<uint8_t>(lastKey_ & 0x7F);
    }

    // A live keystroke: newest-wins into the latch when no paste is in
    // flight, else appended so it is delivered in FIFO order after the paste.
    // A full paste FIFO drops the incoming key, preserving accepted text.
    //
    // `source`: only the character a host key HELD DOWN typed is the one its
    // encoder repeats (stampRepeat). A held key that typed nothing (a ][+
    // Delete, AZERTY's `²`, a dead key) took the repeat of the next INJECTED
    // character — the on-screen keyboard's, a gamepad button's, the kiosk
    // band's — which then repeated until that key came up (bug hunt
    // 2026-12-22). An injected character arms nothing. Recorded in a Key
    // event's `b` (InputEvent.h): 0 = HeldKey, which is what every recording
    // made before this held, so they replay as they were made.
    void queueKey(uint8_t apple2Key, KeySource source = KeySource::HeldKey);

    // $C010: drop the strobe. The next paste byte is promoted by the
    // `readLatch()` that follows, not here.
    void clearStrobe();

    // Physical press/release state is independent of the keyboard strobe.
    // Tokens identify host keys, allowing simultaneous keys and auto-repeat.
    void setKeyHeld(uint16_t token, bool down) {
        if (token >= heldKeys_.size()) return;
        std::lock_guard<std::mutex> lk(mtx_);
        hostKeysTracked_ = true;
        if (heldKeys_.test(token) == down) return;
        pom2::noteHostIo();
        heldKeys_.set(token, down);
        if (down) { pressToken_ = token; pressCodeValid_ = false; }
        else if (typedKeys_.test(token)) {
            // Not a repeat's end while another typed key is down (the
            // encoder's side, § Auto-repeat below).
            typedKeys_.reset(token);
            if (typedKeys_.none()) disarmRepeat();
        }
    }
    void releaseHeldKeys() {
        std::lock_guard<std::mutex> lk(mtx_);
        hostKeysTracked_ = true;
        if (heldKeys_.any()) pom2::noteHostIo();
        heldKeys_.reset();
        disarmRepeat();
    }

    // ── Auto-repeat, in the machine's time ───────────────────────────────
    // The keyboard encoder repeats a held key itself; the host's own key
    // repeat (GLFW_REPEAT) is not used for keys routed to the machine
    // (MainWindow_Input.cpp). A host repeat runs on the host's clock: at
    // x2 a program saw half its repeat rate, and under slow motion a flood
    // (the host-pacing law, HostPacing.h). Here the delay and the rate are
    // counted on the beam's clock (Memory::videoNow), so they are the
    // machine's at any pacing and under any accelerator.
    //
    //   //e  [B] Sather, *Understanding the Apple IIe* p. 3-17 (page image):
    //        "When a key is held for 534-801 milliseconds, the AUTOSTRB
    //        starts to alternate at 15 Hz" and "F3 of the flash counter is
    //        the clockpulse for generating the delay"; p. 3-19 Table 3.3
    //        (page image): delay "32-48 vertical scans", frequency "Vertical
    //        freq./4"; p. 7-15 (text layer): both are "functions of the
    //        display vertical scan rate". So: the first repeat on the
    //        THIRD rising edge of a 16-frame clock after the press (32 to 48
    //        frames, by the press's phase), then one every 4 frames.
    //        [B] Which edge: Apple drawing SK3518-00 (the IOU's TTL emulator,
    //        preliminary, 2/7/83) sheet 2 (page image): three flip-flops in
    //        series, clocked once per 16 frames, so the third. It takes the
    //        15 Hz strobe from the rise of F1, two frames after that clock;
    //        Sather's Fig. 3.8 p. 3-14 (page image) puts it on the clock's own
    //        phase, as here. Two drawings, no measurement.
    //        The edges' phase: [B] Sather p. 3-17 (page image)
    //        — "the flashing text, power-up reset, and auto repeat
    //        functions always toggle just after a video scanner
    //        overflow", and (his deduction) "the video scanner presets to
    //        000000000/0000000 at power-up", which supports frame 0 =
    //        power-on; the flash counter's own power-up value is [F] (SK3518-00
    //        sheet 1 gives its two stages no clear).
    //        Settled by: a scope on AUTOSTRB of a real //e. On a
    //        PAL //e the same counts give 640-960 ms and 12.5 Hz: [B] Sather
    //        p. 3-19 (page image), "durations will be about 1.2 times longer
    //        in 50 Hz IOUs" — his reasoning, not a measurement.
    //        [D] MAME apple2e.cpp @ mame0289 L5078-5080 / L3673-3686: a free
    //        15 Hz timer, 10 ticks of delay (667-733 ms), also on PAL.
    //   //c, //c+  [B] Apple IIc Technical Reference Manual (1st ed., 1985)
    //        p. 239, Fig. 11-17 (text layer; p. 255 in the 1987
    //        Addison-Wesley printing, page image), and 2nd ed. Fig. 11-26
    //        p. 355 (page image): "0.8 to 1.07 seconds" before
    //        the IOU strobes on its own — 48-64 frames, the FOURTH edge.
    //        Rate not stated by Apple: [B] G. Little, *Inside the Apple
    //        //c* (Brady 1985) p. 168 — "about 900 milliseconds", then "15
    //        times per second" (a secondary book, method not stated); [D]
    //        MAME (same timer as the //e), the //e's vertical/4.
    //   ][, ][+  no auto-repeat: [B] Apple II Reference Manual (1979)
    //        p. 6-7 (page image) — a key repeats only while REPT is held with
    //        it, "at a rate of 10 presses each second" (p. 7; the 555 that
    //        makes it is not on that page); 15 Hz on the later AY-5-3600 board, [B] Sather,
    //        *Understanding the Apple II* p. 7-17). POM2 has no REPT key.
    //
    //   Two keys: a release ends the repeat only when no key is left down.
    //        [B] SK3518-00 sheet 2 and Sather Fig. 3.8 (page images): only AKD
    //        low or a new key strobe clears the delay; Sather p. 7-12 (text
    //        layer): AKD "stays high until all matrix keys are released", and
    //        GI's own AY-5-3600 sheet (1980 catalog p. 3-26, page image), "The code of the last key
    //        encoded remains in the output data buffer". So A held and B tapped
    //        repeats B. Shift and Control are latched with the key, so a repeat keeps
    //        them: [B] Sather, UtA IIe p. 7-13 (page image). [B] There AKD leads the
    //        strobe by about 10 ms (pp. 7-12, 7-15, page images; 13 ms measured on
    //        his). Known departure: POM2 raises both at once, a real delay added to
    //        every key otherwise. Only keys that typed a character count (typedKeys_): a
    //        host key with no Apple counterpart closes no switch.
    //
    // The press is stamped at the first CPU slice after it (stampRepeat,
    // EmulationController::runCpuSlice) — a recorded press is applied at a
    // slice start, so a playback stamps the recorded cycle — and repeats are
    // applied when the guest LOOKS ($C000, $C010: serviceRepeat), which is
    // the only way it can see one — and before a strobe-clearing STORE
    // ($C010-$C01F), which clears a repeat already due instead of letting
    // the next look see it (bug hunt 2026-12-09). Host input in flight, like the latch:
    // not in any snapshot.
    bool repeatStampDue() const { return repeatStampDue_.load(std::memory_order_relaxed); }
    bool repeatArmed() const { return repeatArmed_.load(std::memory_order_relaxed); }
    /// A held key's auto-repeat is armed or about to be (a typed key still down).
    /// Not in appendSdkState: a recording refuses to START then
    /// (EmulationController::inputRecordingRefusalLocked).
    bool repeatingHeldKey() const {
        std::lock_guard<std::mutex> lk(mtx_);
        return (repeatArmed_.load(std::memory_order_relaxed) ||
                repeatStampDue_.load(std::memory_order_relaxed)) &&
               typedKeys_.any();
    }
    /// `delayEdges`: 0 = no auto-repeat; else the 16-frame edge that starts it.
    void stampRepeat(uint64_t beamNow, uint64_t frameCycles, int delayEdges);
    void serviceRepeat(uint64_t beamNow);
    bool keyHeld(uint16_t token) const {
        if (token >= heldKeys_.size()) return false;
        std::lock_guard<std::mutex> lk(mtx_);
        return heldKeys_.test(token);
    }
    // $C010 read: acknowledge without losing a physically held key.
    // Stream-only hosts retain their existing one-shot AKD approximation.
    uint8_t readStrobe(bool iie) {
        std::lock_guard<std::mutex> lk(mtx_);
        // A key injected with no host key held (gamepad, kiosk band, AI
        // server) keeps the one-shot approximation even after a host key has
        // been tracked once — it used to lose AKD for good from then on.
        const bool down = hostKeysTracked_
            ? (heldKeys_.any() || (keyReady_ && injectedKey_)) : keyReady_;
        injectedKey_ = false;
        const uint8_t value = (lastKey_ & 0x7F) | (iie && down ? 0x80 : 0);
        keyReady_ = false;
        pasteLatched_ = false;
        publish();
        return value;
    }

    // Host paste. `foldToUpper` maps a-z → A-Z (the ][/][+ keyboard has no
    // lowercase); the caller passes `!iieMode`. Control bytes except CR/HT
    // and DEL are dropped. CR/LF/CRLF and Unicode line breaks become CR.
    // Returns bytes accepted.
    std::size_t pasteText(const char* data, std::size_t length, bool foldToUpper);
    /// The last paste stopped because the queue was full, input left over.
    /// The count alone cannot say it: CR LF, a multi-byte character or a
    /// dropped control byte make fewer characters than bytes (bug hunt
    /// 2026-12-09: every CR LF clipboard read as "truncated").
    bool lastPasteFull() const { std::lock_guard<std::mutex> lk(mtx_); return lastPasteFull_; }
    // Raw variant: no filtering or case-folding, same FIFO + cap. For tests
    // and byte-exact injection.
    std::size_t pasteRawKeys(const char* data, std::size_t length);

    // A byte stream from a TERMINAL — the SSC's telnet keyboard bridge
    // (`setKeyboardSink`), which hands over one byte per call. Same FIFO,
    // cap, 7-bit mask and ][/][+ case-fold as pasteText, and two differences
    // that are the whole reason it exists:
    //
    //   * control bytes are NOT dropped. pasteText's filter is a CLIPBOARD
    //     policy — a pasted .txt has no business typing $01..$1F at the
    //     guest. A terminal is the opposite case: Ctrl-C is how you break an
    //     Applesoft program, $08 is the Apple II's own left-arrow/backspace,
    //     $1B is ESC, $04 is the DOS command prefix. Through pasteText every
    //     one of them vanished, so a telnet session could type but never
    //     correct, interrupt or escape.
    //
    //   * the CR/LF collapse state is a MEMBER, not a per-call local. The
    //     caller delivers one byte at a time, so a CR LF pair straddles two
    //     calls; with a local, the LF of every ENTER became a second CR. That
    //     is invisible while the card's own NVT filter is running, and
    //     immediate once the peer negotiates telnet BINARY — which turns that
    //     filter off (`telnetBinaryRx_`) and leaves the LF in the stream.
    std::size_t pasteKeyStream(const char* data, std::size_t length,
                               bool foldToUpper, bool fromCard = false);

    /// The guest took `b` from the serial card: its copy (a character that came
    /// with `fromCard`), if it is the next one here, is not typed a second time
    /// (SuperSerialKeyboard.h). A paste or a key of the user's is never taken.
    void takeBackStreamKey(uint8_t b);

    std::size_t pendingPasteSize() const {
        std::lock_guard<std::mutex> lk(mtx_);
        return pasteQueue_.size();
    }
    void cancelPaste() {
        std::lock_guard<std::mutex> lk(mtx_);
        pasteQueue_.clear();
        pasteLatched_ = false;
        pasteHeld_.store(false, std::memory_order_relaxed);
        publish();
    }

    void appendSdkState(std::vector<uint8_t>& out) const;
    bool loadSdkState(const uint8_t* data, std::size_t size, bool apply);

    // Clear the latch, the strobe, the held keys, the repeat and any
    // in-flight paste. No reset path calls it: a warm reset calls
    // cancelPaste() and a cold one powerOn() (Memory.cpp, resetSoftSwitches),
    // and the constructor relies on the member initialisers.
    void reset() {
        std::lock_guard<std::mutex> lk(mtx_);
        lastKey_  = 0;
        keyReady_ = false;
        streamPrevCR_ = false;
        heldKeys_.reset();
        pasteQueue_.clear();
        pasteLatched_ = false;
        pasteHeld_.store(false, std::memory_order_relaxed);
        disarmRepeat();
        publish();
    }

    // Power-on: everything `reset()` drops, except a finger still on a key.
    // The encoder's first scan finds that key closed and strobes it, which
    // is how the //c Plus ROM sees Esc held at power-on and stays at 1 MHz.
    void powerOn() {
        std::lock_guard<std::mutex> lk(mtx_);
        streamPrevCR_ = false;
        pasteQueue_.clear();
        pasteLatched_ = false;
        pasteHeld_.store(false, std::memory_order_relaxed);
        const bool held = pressCodeValid_ && heldKeys_.test(pressToken_);
        lastKey_  = held ? pressCode_ : 0;
        keyReady_ = held;
        disarmRepeat();
        if (held) {
            typedKeys_.set(pressToken_);
            repeatCode_ = pressCode_;
            repeatStampDue_.store(true, std::memory_order_relaxed);
        }
        publish();
    }

private:
    // `mtx_` held.
    void disarmRepeat() {
        repeatArmed_.store(false, std::memory_order_relaxed);
        repeatStampDue_.store(false, std::memory_order_relaxed);
        typedKeys_.reset();
    }
    // Shared body of pasteText / pasteKeyStream. `mtx_` held by the caller.
    std::size_t pushChars(const char* data, std::size_t length,
                          bool foldToUpper, bool dropControls, bool& prevCR);
    // One byte into the latch (if free) or the FIFO. `mtx_` held.
    void pushOne(uint8_t b);
    static constexpr uint8_t kFromCard = 0x80;   // pasteQueue_: the serial card's
    bool pasteInFlight() const { return pasteLatched_ || !pasteQueue_.empty(); }

    // mtx_ held by the caller.
    void publish() {
        mirror_.store(static_cast<uint8_t>(lastKey_ | (keyReady_ ? 0x80 : 0x00)),
                      std::memory_order_relaxed);
        // Second half of the mirror: "a paste byte is waiting". Read lock-free
        // by readLatch(), so the $C000 poll of an idle machine — the ][+ banner
        // loop — never touches the mutex.
        pasteArmed_.store(!pasteQueue_.empty(), std::memory_order_relaxed);
    }

    std::atomic<uint32_t> strobes_{0};
    mutable std::mutex   mtx_;
    bool                 lastPasteFull_ = false;   // pushChars: ran out of room
    uint8_t              lastKey_  = 0;
    bool                 keyReady_ = false;
    bool                 pasteLatched_ = false;  // the unread latch belongs to the paste
    bool                 cardLatched_ = false;   // with pasteLatched_: it came fromCard
    bool                 pushingCard_ = false;   // pushOne's origin, during pasteKeyStream
    bool                 hostKeysTracked_ = false;
    bool                 injectedKey_ = false;   // latched key queued with no host key held
    std::bitset<512>     heldKeys_;
    // The last key pressed and the character it typed (setKeyHeld, then
    // queueKey), for `powerOn`.
    uint16_t             pressToken_ = 0;
    uint8_t              pressCode_  = 0;
    bool                 pressCodeValid_ = false;
    // pasteKeyStream's persistent "saw a CR" state — see its declaration.
    bool                 streamPrevCR_ = false;
    // Auto-repeat (see stampRepeat). The keys and the character under `mtx_`;
    // the two flags are atomics so the slice start and the $C000 poll test
    // them without the lock.
    // The held keys that typed a character: a subset of heldKeys_, empty
    // whenever no repeat is armed or due (disarmRepeat), so a recording that
    // may start then has nothing hidden here to miss.
    std::bitset<512>     typedKeys_;
    uint8_t              repeatCode_  = 0;
    uint64_t             repeatNext_  = 0;   // beam cycle of the next repeat
    uint64_t             repeatPeriod_ = 0;
    std::atomic<bool>    repeatStampDue_{ false };
    std::atomic<bool>    repeatArmed_{ false };
    std::atomic<uint8_t> mirror_{ 0 };
    std::atomic<bool>    pasteArmed_{ false };
    std::atomic<bool>    pasteHeld_{ false };
    std::deque<uint8_t>  pasteQueue_;
};

} // namespace pom2

#endif // POM2_KEYBOARD_H
