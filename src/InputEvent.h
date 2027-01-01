// POM2 — GPL-3.0-or-later
//
// One input from outside the machine — a key, a paste, a paddle, a mouse
// move, a reset, a change of speed — as a value. Host input recording
// (EmulationController_Input.cpp) stamps each one with the CPU cycle it was
// applied at, so a recording replays to the cycle; Memory's input
// forwarders hand them to an `InputTap` while a recording or a playback
// owns the machine's inputs.
#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>

namespace pom2 {

struct InputEvent {
    enum class Kind : uint8_t {
        Key = 1,          // a = the key byte, as given to Memory::queueKey; b = its
                          // KeySource (Keyboard.h): 0 a held host key's (all
                          // recordings before 2026-12-22), 1 injected, arms no repeat
        KeyHeld,          // a = host key token, b = down
        ReleaseHeld,
        Paste,            // text, Memory::pasteText
        PasteRaw,         // text, Memory::pasteRawKeys
        PasteStream,      // text, Memory::pasteKeyStream (a terminal); b = 1: a serial card's
        Paddle,           // a = index, b = value
        PaddleButton,     // a = index, b = down
        OpenApple,        // b = down
        SolidApple,       // b = down
        Shift,            // b = down
        Control,          // b = down
        Joyport,          // a = jack, b = contacts
        Mouse,            // a = x counter, b = y counter, c = button
        SoftReset,
        HardReset,
        ColdBoot,
        Clock,            // hz, stockHz, machineHz, ratio: an accelerator or speed change
        Checkpoint,       // hash: the machine at this cycle, for the replay to check
        End,              // text: why the recording ended
        Start,            // hash: the machine; when: the host's UTC second; a: its UTC offset (s);
                          // text: the game port and keyboard LEVELS at the start, as bytes —
                          // Memory::sdkPaddleState (6) then appendSdkKeyboard;
                          // b, c: the mouse baseline (below)
        Wiring,           // a = the //c 40/80 key (0/1), b = the joyport mode
                          // (SiriusJoyport::Mode): written after Start since
                          // 2026-12-04; an older recording has none, and plays
                          // on the playing host's wiring (wiringEntryIsSane)
        CancelPaste,      // the rest of a paste dropped (since 2026-12-12)
        Last = CancelPaste,
    };
    Kind kind = Kind::Key;
    int32_t a = 0, b = 0, c = 0;
    double hz = 0.0, stockHz = 0.0, machineHz = 0.0, ratio = 0.0;
    uint64_t hash = 0;
    int64_t when = 0;
    std::string text;
};

/// Check values before replay narrows them to device bytes, tokens or
/// switches. Only fields actually consumed by that event are constrained.
inline bool inputDeviceFieldsAreSane(const InputEvent& e)
{
    using K = InputEvent::Kind;
    const auto byte = [](int32_t n) { return n >= 0 && n <= 255; };
    const auto bit = [](int32_t n) { return n == 0 || n == 1; };
    switch (e.kind) {
    case K::Key: return byte(e.a) && bit(e.b);
    case K::KeyHeld: return e.a >= 0 && e.a <= 65535 && bit(e.b);
    case K::PasteStream: return bit(e.b);
    case K::Paddle: return e.a >= 0 && e.a < 4 && byte(e.b);
    case K::PaddleButton: return e.a >= 0 && e.a < 3 && bit(e.b);
    case K::OpenApple: case K::SolidApple: case K::Shift: case K::Control: return bit(e.b);
    case K::Joyport: return bit(e.a) && byte(e.b);
    case K::Mouse: return byte(e.a) && byte(e.b) && bit(e.c);
    default: return e.kind >= K::Key && e.kind <= K::Last;
    }
}

/// The Start entry's mouse baseline. A Mouse entry carries the host's running
/// counters, and a mouse turns the DIFFERENCE from the last ones it was given
/// into motion, so the first entry means something only against the counters
/// the mice held when the recording began. Start always keeps them — b = x |
/// y << 8, c = the button (0/1) — and the playback seeds the mice with them.
/// With no mouse on the bus they are the host pointer all the same, unused.
inline int32_t packMouseBaseline(uint8_t x, uint8_t y) { return x | (y << 8); }

/// A Clock entry the playback may apply. The paced clocks (hz, stockHz) are
/// finite and between 1 Hz and 10 GHz (a budget of one cycle a frame paces
/// at ~60 Hz; the --speed ceiling with a FASTChip passes 1 GHz). The
/// MACHINE clock is what a real machine can run at: the crystal times the
/// accelerator, 0.2 MHz (a FASTChip at its slowest) to about 17 MHz (a
/// FASTChip at 16.6 MHz; a slot accelerator's speed REPLACES the socket
/// one's while it holds the bus, never multiplies it: Memory::
/// cpuSpeedMultiplier), inside the [1e5, 1e9] Hz the
/// cards that time their own chips by it accept (EchoPlusTMS5220Card,
/// PorteParoleCard, the Z80 cards). The pacing k = hz / machineHz is what a
/// speed budget can make of a frame: one cycle a PAL frame (1/20280) up to
/// the 2 000 000-cycle ceiling over an NTSC frame (117.4), with room on both
/// sides. A recording an older build made inside its 1 % band (a budget
/// near one frame kept the paced clock as the machine's) has k = 1 there
/// and a machine clock within 1 % of the crystal times the accelerator, so
/// it still plays. The accelerator ratio is in [1e-4, 64] — the
/// session's ceiling (SessionSnapshot.cpp), and under the controller's
/// floor of 1e-3 (chunkMultiplierLocked) with room for the first entry's
/// ratio, which is read back through the beam's 1/ratio and may land a
/// rounding below it. What a damaged or hand-made file would do unchecked: a
/// ratio of 0 gives the beam an infinite clock ratio, a zero machine clock
/// stops the speaker's conversion, and a machine clock of 1 Hz has a Z80 card
/// owe six million T-states per 6502 cycle, holding the CPU thread (and the
/// state lock) for minutes. Both decoder and playback check it, since entries
/// need not come from a file.
inline bool clockEntryIsSane(const InputEvent& e)
{
    const auto clock = [](double hz) { return std::isfinite(hz) && hz >= 1.0 && hz <= 1e10; };
    if (!clock(e.hz) || !clock(e.stockHz)) return false;
    if (!(std::isfinite(e.machineHz) && e.machineHz >= 1e5 && e.machineHz <= 1e9)) return false;
    const double pacing = e.hz / e.machineHz;
    if (!(pacing >= 1.0 / 32768.0 && pacing <= 128.0)) return false;
    return std::isfinite(e.ratio) && e.ratio >= 1e-4 && e.ratio <= 64.0;
}

/// A Wiring entry the playback may apply: the 40/80 key is 0 or 1, the
/// joyport mode one of SiriusJoyport's four (Off, Left, Centre, Right).
inline bool wiringEntryIsSane(const InputEvent& e)
{
    return (e.a == 0 || e.a == 1) && e.b >= 0 && e.b <= 3;
}

/// The most entries a recording holds: the file decoder reads no more, and a
/// recording that reaches it ends there (EmulationController_Input.cpp).
inline constexpr uint32_t kMaxRecordedEntries = 50u * 1000u * 1000u;
/// The largest .pom2rec file: the recorder ends a take before its file would
/// pass it, and the reader reads up to it: one budget on both sides, or a long
/// take saves a file that can never be played back. Not the 64 MiB snapshot
/// cap: two hours of joystick play pass it.
inline constexpr std::uint64_t kMaxRecordingFileBytes = 256ull * 1024u * 1024u;
/// An entry's size in the file with no text (InputRecording.cpp kMinEntryBytes).
inline constexpr std::uint64_t kRecordedEntryBytes = 73;

/// Where a clock's start date ends: 2^40 seconds since 1970 (34 800 years).
/// Larger values overflow the clock's `epoch + utcOffset + elapsed`. The
/// recordings (startClockIsSane) and the SDK's No-Slot Clock
/// (Core::attachNoSlotClock, Core::loadState) refuse them.
inline constexpr int64_t kClockStartEnd = int64_t{1} << 40;

/// The Start entry's host instant and UTC offset, as the decoder accepts
/// them: a second in [0, kClockStartEnd) and an offset within ±18 h (the
/// widest an OS reports is +14 h).
inline bool startClockIsSane(const InputEvent& e)
{
    return e.when >= 0 && e.when < kClockStartEnd && e.a >= -64800 && e.a <= 64800;
}

/// An input and the CPU cycle it was applied at: one entry of a recording.
struct TimedInput {
    uint64_t cycle = 0;
    InputEvent event;
};

/// How much of a pasted text a recording keeps (Memory::tappedText): what
/// the keyboard can take, not the whole clipboard. It queues at most
/// `maxChars` characters, and the decoder refuses a text over 1 MiB, so one
/// huge paste would make the whole recording unreadable. A character is at most
/// 4 bytes of UTF-8 (CR LF is 2), so 4 x maxChars bytes is every buffer the
/// queue can fill, short of one padded with bytes the keyboard drops anyway.
/// Cut on a character boundary, as MainWindow::pasteFromFile does: the
/// keyboard decides UTF-8 for the WHOLE buffer, and a split character would
/// turn every accent into high-ASCII. Recording and playback apply the same
/// cut text, so they agree whatever was cut.
inline std::size_t recordedTextLength(const char* data, std::size_t length, std::size_t maxChars)
{
    const std::size_t cap = 4 * maxChars;
    if (length <= cap) return length;
    std::size_t keep = cap;
    for (int back = 0; back < 3 && keep > 0 &&
         (static_cast<unsigned char>(data[keep]) & 0xC0) == 0x80; ++back)
        --keep;
    return keep;
}

/// Receives the host inputs Memory would otherwise apply at once. Returns
/// true when it took the input (queued it for a slice boundary, or dropped
/// it during a playback): the caller then does nothing else.
class InputTap {
public:
    virtual ~InputTap() = default;
    virtual bool takeInput(const InputEvent& e) = 0;
};

} // namespace pom2
