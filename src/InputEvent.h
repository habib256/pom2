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
        Key = 1,          // a = the key byte, as given to Memory::queueKey
        KeyHeld,          // a = host key token, b = down
        ReleaseHeld,
        Paste,            // text, Memory::pasteText
        PasteRaw,         // text, Memory::pasteRawKeys
        PasteStream,      // text, Memory::pasteKeyStream (a terminal)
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
    };
    Kind kind = Kind::Key;
    int32_t a = 0, b = 0, c = 0;
    double hz = 0.0, stockHz = 0.0, machineHz = 0.0, ratio = 0.0;
    uint64_t hash = 0;
    int64_t when = 0;
    std::string text;
};

/// The Start entry's mouse baseline. A Mouse entry carries the host's running
/// counters, and a mouse turns the DIFFERENCE from the last ones it was given
/// into motion, so the first entry means something only against the counters
/// the mice held when the recording began. Start always keeps them — b = x |
/// y << 8, c = the button (0/1) — and the playback seeds the mice with them.
/// With no mouse on the bus they are the host pointer all the same, unused.
inline int32_t packMouseBaseline(uint8_t x, uint8_t y) { return x | (y << 8); }

/// A Clock entry the playback may apply: three clocks that are finite and
/// between 1 Hz and 10 GHz (a budget of one cycle a frame paces at ~60 Hz;
/// the --speed ceiling with a FASTChip passes 1 GHz), and an accelerator
/// ratio in [1e-4, 64] — the session's ceiling (SessionSnapshot.cpp), and
/// under the controller's floor of 1e-3 (chunkMultiplierLocked) with room
/// for the first entry's ratio, which is read back through the beam's
/// 1/ratio and may land a rounding below it. A damaged or hand-made file
/// with a ratio of 0 handed the beam an infinite clock ratio, and a zero
/// machine clock stopped the speaker's conversion; both decoder and
/// playback check it, since entries need not come from a file.
inline bool clockEntryIsSane(const InputEvent& e)
{
    const auto clock = [](double hz) { return std::isfinite(hz) && hz >= 1.0 && hz <= 1e10; };
    return clock(e.hz) && clock(e.stockHz) && clock(e.machineHz) &&
           std::isfinite(e.ratio) && e.ratio >= 1e-4 && e.ratio <= 64.0;
}

/// An input and the CPU cycle it was applied at: one entry of a recording.
struct TimedInput {
    uint64_t cycle = 0;
    InputEvent event;
};

/// How much of a pasted text a recording keeps (Memory::tappedText): what
/// the keyboard can take, not the whole clipboard. It queues at most
/// `maxChars` characters, and the decoder refuses a text over 1 MiB, so one
/// huge paste made the whole recording unreadable. A character is at most 4
/// bytes of UTF-8 (CR LF is 2), so 4 x maxChars bytes is every buffer the
/// queue can fill, short of one padded with bytes the keyboard drops anyway.
/// Cut on a character boundary, as MainWindow::pasteFromFile does: the
/// keyboard decides UTF-8 for the WHOLE buffer, and a split character turned
/// every accent into high-ASCII. Recording and playback apply the same cut
/// text, so they agree whatever was cut.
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
