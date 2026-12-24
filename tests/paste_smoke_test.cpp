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

// Smoke test for the paste-text → keyboard pipeline. Pins:
//   - line-ending normalisation (\r\n / \r / \n all → one CR)
//   - unprintable controls below $20 dropped (except CR / HT)
//   - high bit stripped (Apple II is 7-bit)
//   - queue drains exactly one byte per $C010 strobe clear
//   - cap at Memory::kPasteMaxChars (no overflow)

#include "M6502.h"
#include "Memory.h"

#include <cassert>
#include <cstdio>
#include <cstdint>
#include <string>
#include <vector>

namespace {

// Read $C000 + clear strobe via $C010, returning the latched byte (low 7
// bits) and the strobe state both before and after the clear. Mimics the
// Monitor's KEYIN flow.
uint8_t consumeKey(Memory& mem)
{
    const uint8_t latched = mem.memRead(0xC000);
    assert(latched & 0x80);                  // strobe must be high
    (void)mem.memRead(0xC010);               // clear strobe — drains queue
    return latched & 0x7F;
}

bool keyReady(Memory& mem) { return (mem.memRead(0xC000) & 0x80) != 0; }

} // namespace

// A $C010 release-poll must not eat the queue — the //e's own "wait for the
// key to come back up" idiom (BIT $C010 / LDA $C010 : BMI -). Promoting the
// next paste byte on the strobe CLEAR re-armed AKD inside the same access,
// so the poll spun and consumed one queued byte per iteration: a ten-character
// paste delivered one and dropped nine.
static void testReleasePollDoesNotEatTheQueue()
{
    Memory mem;
    mem.setIIEMode(true);
    assert(mem.pasteText("ABCDEFGHIJ") == 10);
    std::string out;
    for (int guard = 0; guard < 64 && (mem.memRead(0xC000) & 0x80); ++guard) {
        out.push_back(static_cast<char>(mem.memRead(0xC000) & 0x7F));
        (void)mem.memRead(0xC010);                          // BIT $C010 — the ack
        int spin = 0;
        while ((mem.memRead(0xC010) & 0x80) && ++spin < 8) {}   // LDA $C010 : BMI -
        assert(spin < 8 && "AKD must fall after the ack");
    }
    assert(out == "ABCDEFGHIJ" && "the release poll ate the paste queue");
    std::printf("paste_smoke: $C010 release poll keeps the queue OK\n");
}

// Line at a time: after a pasted Return, the next line waits until the
// text screen has stayed unchanged for 0.1 s (2 s at most) — a program that
// empties the keyboard into its own buffer (SoftCard II CP/M: 256 bytes)
// lost the end of a long paste. A tiny echo loop: every key lands on the
// text page, so the screen settles 0.1 s after the last one.
static void testLineAtATime()
{
    Memory mem;
    M6502 cpu(&mem);
    mem.setCpu(&cpu);
    // $0300: LDA $C000 / BPL $0300 / STA $0400,X / BIT $C010 / INX / JMP $0300
    const uint8_t prog[] = { 0xAD, 0x00, 0xC0, 0x10, 0xFB, 0x9D, 0x00, 0x04,
                             0x2C, 0x10, 0xC0, 0xE8, 0x4C, 0x00, 0x03 };
    for (unsigned i = 0; i < sizeof prog; ++i) mem.memWrite(uint16_t(0x0300 + i), prog[i]);
    cpu.setProgramCounter(0x0300);
    cpu.setXRegister(0);
    auto run = [&](long n) { for (long t = 0; t < n;) t += cpu.run(64); };
    auto typed = [&] { std::string t; for (int i = 0; i < 16; ++i) t.push_back(char(mem.peekMainRam(uint16_t(0x0400 + i)) & 0x7F)); return t; };
    mem.pasteText("AB\rCD\rEF");
    run(20'000);
    assert(typed().compare(0, 3, "AB\r") == 0 && typed()[3] != 'C' && "the second line waits");
    run(150'000);                                   // > 0.1 s of a quiet screen
    assert(typed().compare(0, 6, "AB\rCD\r") == 0 && typed()[6] != 'E');
    run(150'000);
    assert(typed().compare(0, 8, "AB\rCD\rEF") == 0);
    // A screen that never settles holds a line at most 2 s.
    mem.pasteText("X\rY");
    for (int i = 0; i < 25; ++i) { mem.memWrite(0x0500, uint8_t(i)); run(100'000); }
    assert(typed().find('Y') != std::string::npos && "2 s cap");
    std::printf("paste_smoke: line at a time, 0.1 s settle, 2 s cap OK\n");
}

// The settle and the cap are TIME, not CPU cycles (bug hunt 2026-10-31): a 4x
// accelerator runs four times the cycles in the same 0.1 s, and the hold used
// to let the next line go after 25 ms — the outrun it exists to stop. Memory's
// video clock is the crystal's (setVideoClockRatio = 1 / the accelerator).
static void testLineAtATimeAccelerated()
{
    Memory mem;
    M6502 cpu(&mem);
    mem.setCpu(&cpu);
    mem.setVideoClockRatio(0.25);                   // a 4x CPU
    const uint8_t prog[] = { 0xAD, 0x00, 0xC0, 0x10, 0xFB, 0x9D, 0x00, 0x04,
                             0x2C, 0x10, 0xC0, 0xE8, 0x4C, 0x00, 0x03 };
    for (unsigned i = 0; i < sizeof prog; ++i) mem.memWrite(uint16_t(0x0300 + i), prog[i]);
    cpu.setProgramCounter(0x0300);
    cpu.setXRegister(0);
    auto run = [&](long n) { for (long t = 0; t < n;) t += cpu.run(64); };
    auto typed = [&] { std::string t; for (int i = 0; i < 8; ++i) t.push_back(char(mem.peekMainRam(uint16_t(0x0400 + i)) & 0x7F)); return t; };
    mem.pasteText("AB\rCD");
    run(300'000);                                   // 75 ms of crystal time
    assert(typed().compare(0, 3, "AB\r") == 0 && typed()[3] != 'C'
           && "4x CPU: 300 000 cycles are 75 ms, the line still waits");
    run(400'000);                                   // 175 ms in all
    assert(typed().compare(0, 5, "AB\rCD") == 0 && "…and goes after 0.1 s of a quiet screen");
    std::printf("paste_smoke: the hold counts time under a 4x CPU OK\n");
}

static bool testKeyboardBoundaries()
{
    bool ok = true;
    const auto check = [&](bool passed, const char* message) {
        if (!passed) {
            std::fprintf(stderr, "FAIL: %s\n", message);
            ok = false;
        }
    };
    const auto drain = [](Memory& mem) {
        std::string text;
        while (keyReady(mem)) text.push_back(static_cast<char>(consumeKey(mem)));
        return text;
    };
    {
        Memory mem;
        mem.pasteText("A");
        mem.queueKey('Z');
        check(drain(mem) == "AZ", "a single latched paste byte comes before a live key");

        pom2::Keyboard before;
        before.pasteText("A", 1, false);
        std::vector<uint8_t> saved;
        before.appendSdkState(saved);
        pom2::Keyboard restored;
        check(restored.loadSdkState(saved.data(), saved.size(), true), "load a saved paste latch");
        restored.queueKey('Z');
        const auto first = restored.readLatch();
        restored.clearStrobe();
        check(first == ('A' | 0x80) && restored.readLatch() == ('Z' | 0x80),
              "SDK state round-trips the ownership of a latched paste byte");
    }
    {
        pom2::Keyboard keyboard;
        keyboard.setKeyHeld(7, true);
        keyboard.queueKey('X');
        keyboard.stampRepeat(0, 100, 3);
        keyboard.clearStrobe();
        keyboard.pasteText("A", 1, false);
        keyboard.serviceRepeat(4800);
        check(keyboard.readLatch() == ('A' | 0x80), "repeat cannot overwrite the last latched paste byte");
        keyboard.clearStrobe();
        keyboard.serviceRepeat(5200);
        check(keyboard.readLatch() == ('X' | 0x80), "repeat resumes after the paste");
    }
    {
        // A held key that typed nothing does not take the repeat of an
        // injected character (Keyboard.h, queueKey's source); the
        // character it types next is still the one it repeats.
        pom2::Keyboard keyboard;
        keyboard.setKeyHeld(7, true);
        keyboard.queueKey('Q', pom2::KeySource::Injected);
        check(!keyboard.repeatStampDue() && !keyboard.repeatingHeldKey(),
              "an injected character arms no repeat on a held key that typed nothing");
        keyboard.stampRepeat(0, 100, 3);
        (void)keyboard.readLatch();
        keyboard.clearStrobe();
        keyboard.serviceRepeat(4800);
        check((keyboard.readLatch() & 0x80) == 0, "no repeat of the injected character");
        keyboard.queueKey('X');
        keyboard.stampRepeat(4800, 100, 3);
        keyboard.clearStrobe();
        keyboard.serviceRepeat(4800 + 4800);
        check(keyboard.readLatch() == ('X' | 0x80), "the held key's own character repeats");
    }
    {
        // Two keys, one encoder (Keyboard.h § Auto-repeat): the repeat ends
        // when the last typed key comes up, and strikes the last code.
        const auto strikes = [](pom2::Keyboard& k, uint64_t at) {
            k.clearStrobe();
            k.serviceRepeat(at);
            const uint8_t v = k.readLatch();
            return (v & 0x80) != 0 ? v & 0x7F : 0;
        };
        pom2::Keyboard keyboard;
        keyboard.setKeyHeld(7, true);
        keyboard.queueKey('A');
        keyboard.stampRepeat(0, 100, 3);
        keyboard.setKeyHeld(8, true);
        keyboard.queueKey('B');
        keyboard.stampRepeat(100, 100, 3);
        keyboard.setKeyHeld(8, false);
        check(strikes(keyboard, 4799) == 0 && strikes(keyboard, 4800) == 'B',
              "A held, B tapped: B repeats after its own delay");
        keyboard.queueKey('Q', pom2::KeySource::Injected);
        check(strikes(keyboard, 5200) == 'B', "an on-screen key does not take over the repeat");
        keyboard.pasteText("P", 1, false);
        check(strikes(keyboard, 5600) == 'P' && strikes(keyboard, 6000) == 'B',
              "nor does pasted text, delivered first");
        keyboard.setKeyHeld(7, false);
        check(!keyboard.repeatArmed() && strikes(keyboard, 6400) == 0,
              "the last key up ends the repeat");

        // B down and up within one slice, before its press is stamped.
        keyboard.setKeyHeld(7, true);
        keyboard.queueKey('A');
        keyboard.stampRepeat(8000, 100, 3);
        keyboard.setKeyHeld(8, true);
        keyboard.queueKey('B');
        keyboard.setKeyHeld(8, false);
        keyboard.stampRepeat(8000, 100, 3);
        check(strikes(keyboard, 12800) == 'B', "the same for a tap shorter than a CPU slice");
        keyboard.releaseHeldKeys();
        check(strikes(keyboard, 20000) == 0, "losing the window's focus ends the repeat");

        // A host key that typed nothing is not an Apple key: it keeps nothing going.
        pom2::Keyboard dead;
        dead.setKeyHeld(9, true);
        dead.setKeyHeld(8, true);
        dead.queueKey('B');
        dead.stampRepeat(0, 100, 3);
        dead.setKeyHeld(8, false);
        check(!dead.repeatArmed() && strikes(dead, 4800) == 0,
              "a held key that typed nothing does not keep the repeat going");

        // A ][ / ][+ (no delay edge) never repeats.
        pom2::Keyboard plus;
        plus.setKeyHeld(7, true);
        plus.queueKey('A');
        plus.stampRepeat(0, 100, 0);
        plus.setKeyHeld(8, true);
        plus.queueKey('B');
        plus.stampRepeat(100, 100, 0);
        plus.setKeyHeld(8, false);
        check(!plus.repeatArmed() && !plus.repeatStampDue() && strikes(plus, 9600) == 0,
              "a ][+ repeats neither key");
    }
    {
        pom2::Keyboard keyboard;
        keyboard.pasteText("\rA", 2, false);
        const bool returned = keyboard.readLatch() == ('\r' | 0x80);
        keyboard.clearStrobe();
        const bool waiting = keyboard.pasteHeld() && (keyboard.readLatch() & 0x80) == 0;
        keyboard.releasePasteHold();
        check(returned && waiting && keyboard.readLatch() == ('A' | 0x80),
              "a leading Return in the paste also delays the next line");
    }
    {
        Memory mem;
        mem.pasteText("A\x7f" "B");
        check(drain(mem) == "AB", "clipboard DEL is filtered");
        mem.pasteRawKeys("\x7f", 1);
        check(drain(mem) == "\x7f", "the raw input path still delivers DEL");
    }
    {
        Memory mem;
        mem.pasteText("A\xC2\x85" "B\xE2\x80\xA8" "C\xE2\x80\xA9" "D");
        check(drain(mem) == "A\rB\rC\rD", "Unicode line breaks do not join pasted lines");
    }
    {
        Memory mem;
        mem.pasteText("A\r\x07\nB");
        check(drain(mem) == "A\rB", "a filtered control inside CRLF does not create an extra Return");
    }
    {
        pom2::Keyboard keyboard;
        keyboard.setKeyHeld(7, true);
        keyboard.queueKey(0x1B);
        keyboard.setKeyHeld(7, true);
        keyboard.powerOn();
        check(keyboard.readLatch() == 0x9B, "duplicate key-down preserves the held Escape at power-on");
    }
    {
        pom2::Keyboard before;
        before.setKeyHeld(7, true);
        before.queueKey('A');
        before.clearStrobe();
        std::vector<uint8_t> saved;
        before.appendSdkState(saved);

        pom2::Keyboard keyboard;
        keyboard.setKeyHeld(7, true);
        keyboard.queueKey('Z');
        keyboard.stampRepeat(0, 100, 3);
        check(keyboard.loadSdkState(saved.data(), saved.size(), true), "load the keyboard fixture");
        keyboard.serviceRepeat(4800);
        check(!keyboard.repeatArmed() && (keyboard.readLatch() & 0x80) == 0,
              "loading SDK state cancels repeats scheduled on the old clock");
    }
    {
        pom2::Keyboard keyboard;
        keyboard.setKeyHeld(7, true);
        keyboard.queueKey('X');
        keyboard.stampRepeat(20'000, 100, 3);
        keyboard.powerOn();
        keyboard.clearStrobe();
        keyboard.stampRepeat(0, 100, 3);
        keyboard.serviceRepeat(4799);
        const bool waited = (keyboard.readLatch() & 0x80) == 0;
        keyboard.serviceRepeat(4800);
        check(waited && keyboard.readLatch() == ('X' | 0x80),
              "a held key starts a fresh repeat delay when power-on restarts the beam clock");
    }
    {
        Memory mem;
        M6502 cpu(&mem);
        mem.setCpu(&cpu);
        mem.setVideoStandard(VideoStandard::PAL);
        mem.pasteText("X\rY");
        const bool lineRead = consumeKey(mem) == 'X' && consumeKey(mem) == '\r';
        const bool held = !keyReady(mem);
        // Restoring a later clock restarts the hold even past its 2 s limit.
        mem.setCycleCounter(3 * POM2_TIMING_PAL.cpuClockHz);
        check(!keyReady(mem), "restoring a later clock keeps the next line held");
        mem.advanceCycles(POM2_TIMING_PAL.cpuClockHz / 10 - 1);
        const bool notYet = !keyReady(mem);
        mem.advanceCycles(1);
        check(lineRead && held && notYet && keyReady(mem), "PAL releases the next line at 0.1 seconds");
    }
    return ok;
}

int main()
{
    if (!testKeyboardBoundaries()) return 1;
    testReleasePollDoesNotEatTheQueue();
    testLineAtATime();
    testLineAtATimeAccelerated();
    // "Truncated" is asked of the paste, not read off the counts: a CR LF
    // clipboard queues fewer characters than bytes and was reported cut
    // (bug hunt 2026-12-09).
    {
        Memory mem;
        assert(mem.pasteText(std::string("10 PRINT\r\n20 END\r\n")) == 16);
        assert(!mem.lastPasteFull() && "CR LF is not a truncation");
        Memory full;
        full.pasteText(std::string(Memory::kPasteMaxChars + 10, 'Y'));
        assert(full.lastPasteFull() && "a paste past the cap is");
        // A paste that fits exactly, with only a dropped byte left over (the
        // LF of its last CR LF): no truncation either (bug hunt 2026-12-17).
        Memory exact;
        std::string fits(Memory::kPasteMaxChars - 1, 'Z');
        fits += "\r\n";
        assert(exact.pasteText(fits) == Memory::kPasteMaxChars);
        assert(!exact.lastPasteFull() && "the paired LF is no truncation");
        Memory over;
        std::string past(Memory::kPasteMaxChars, 'Z');
        past += "\r";
        over.pasteText(past);
        assert(over.lastPasteFull() && "a Return past the cap is");
        std::string cut = "ab\xC3\xA9\xC3";                  // é then half a character
        pom2::trimUtf8Tail(cut);
        assert(cut == "ab\xC3\xA9" && "the half character is dropped");
        std::string whole = "ab\xC3\xA9";
        pom2::trimUtf8Tail(whole);
        assert(whole == "ab\xC3\xA9" && "a whole character is kept");
    }
    // Live keys append behind a paste, so they must share its queue ceiling.
    {
        Memory mem;
        assert(mem.pasteText(std::string(Memory::kPasteMaxChars, 'X')) ==
               Memory::kPasteMaxChars);
        for (int i = 0; i < 100; ++i) mem.queueKey('Z');
        assert(mem.pendingPasteSize() == Memory::kPasteMaxChars - 1);
        size_t consumed = 0;
        while (keyReady(mem)) {
            assert(consumeKey(mem) == 'X');
            ++consumed;
        }
        assert(consumed == Memory::kPasteMaxChars);
        mem.queueKey('Z');
        assert(consumeKey(mem) == 'Z');  // input resumes once space is available
    }
    // Seven-bit normalization must precede CR/LF handling, including when
    // a terminal delivers the two halves of a CRLF in separate calls.
    for (const std::string& ending : {std::string("\x8A"), std::string("\x8D\n"),
                                     std::string("\r\x8A"), std::string("\x8D\x8A")}) {
        const std::string text = "A" + ending + "B";
        Memory clipboard;
        assert(clipboard.pasteText(text) == 3);
        std::string out;
        while (keyReady(clipboard)) out.push_back(static_cast<char>(consumeKey(clipboard)));
        assert(out == "A\rB");

        Memory terminal;
        for (const char byte : text) terminal.pasteKeyStream(&byte, 1);
        out.clear();
        while (keyReady(terminal)) out.push_back(static_cast<char>(consumeKey(terminal)));
        assert(out == "A\rB");
    }
    // ── Empty paste is a no-op ───────────────────────────────────────────
    {
        Memory mem;
        const size_t queued = mem.pasteText("");
        assert(queued == 0);
        assert(!keyReady(mem));
        assert(mem.pendingPasteSize() == 0);
    }

    // ── Single line, plain ASCII, no line endings ────────────────────────
    {
        Memory mem;
        const size_t queued = mem.pasteText("PRINT 1");
        assert(queued == 7);
        // First byte is in the latch, the other 6 in the queue.
        assert(mem.pendingPasteSize() == 6);
        std::string out;
        while (keyReady(mem)) out.push_back(static_cast<char>(consumeKey(mem)));
        assert(out == "PRINT 1");
    }

    // ── \r\n normalisation: "A\r\nB" → "A\rB" (one CR, no double LF) ─────
    {
        Memory mem;
        mem.pasteText("A\r\nB");
        std::string out;
        while (keyReady(mem)) out.push_back(static_cast<char>(consumeKey(mem)));
        assert(out.size() == 3);
        assert(out[0] == 'A');
        assert(out[1] == 0x0D);
        assert(out[2] == 'B');
    }

    // ── \n alone also becomes CR ─────────────────────────────────────────
    {
        Memory mem;
        mem.pasteText("X\nY");
        std::string out;
        while (keyReady(mem)) out.push_back(static_cast<char>(consumeKey(mem)));
        assert(out == "X\rY");
    }

    // ── Bare \r becomes CR (no LF following) ─────────────────────────────
    {
        Memory mem;
        mem.pasteText("X\rY");
        std::string out;
        while (keyReady(mem)) out.push_back(static_cast<char>(consumeKey(mem)));
        assert(out == "X\rY");
    }

    // ── Controls below $20 dropped (except CR/HT) ────────────────────────
    {
        Memory mem;
        std::string in;
        in.push_back('A');
        in.push_back(0x07);  // BEL — drop
        in.push_back('B');
        in.push_back(0x09);  // HT — keep
        in.push_back('C');
        in.push_back(0x1B);  // ESC — drop
        in.push_back('D');
        const size_t queued = mem.pasteText(in);
        assert(queued == 5);   // A B HT C D
        std::string out;
        while (keyReady(mem)) out.push_back(static_cast<char>(consumeKey(mem)));
        assert(out.size() == 5);
        assert(out[0] == 'A' && out[1] == 'B' && out[2] == 0x09 &&
               out[3] == 'C' && out[4] == 'D');
    }

    // ── High bit stripped ────────────────────────────────────────────────
    {
        Memory mem;
        std::string in;
        in.push_back(static_cast<char>(0xC1));  // 'A' with bit 7 set
        mem.pasteText(in);
        assert(consumeKey(mem) == 'A');
    }

    // ── UTF-8 bytes are masked BEFORE the control filter ─────────────────
    // Order regression (hunt #4 item #8): the filter used to run on the raw
    // byte, so anything in $80-$9F sailed past it and was only THEN masked
    // into a control code. "Ã" ($C3 $83) delivered $03 = Ctrl-C, and "’"
    // ($E2 $80 $99) delivered a NUL and a Ctrl-Y — every accented French
    // paste typed control characters at the guest.
    {
        Memory mem;
        mem.setIIEMode(true);                  // no case folding, easier to read
        mem.pasteText("\xE2\x80\x99");         // U+2019 RIGHT SINGLE QUOTE
        std::string out;
        while (keyReady(mem)) out.push_back(static_cast<char>(consumeKey(mem)));
        for (unsigned char c : out)
            assert(c >= 0x20 || c == 0x0D || c == 0x09);
        assert(out == "'");                    // decoded, then the typewriter quote
    }
    {
        Memory mem;
        mem.setIIEMode(true);
        mem.pasteText("A\xC3\x83Z");           // 'A' + U+00C3 + 'Z'
        std::string out;
        while (keyReady(mem)) out.push_back(static_cast<char>(consumeKey(mem)));
        for (unsigned char c : out)
            assert(c >= 0x20 || c == 0x0D || c == 0x09);
        assert(out == "AAZ");                  // U+00C3 Ã → A
    }
    // ── UTF-8 is decoded, not masked byte by byte (bug hunt 2026-09-29) ──
    // Each byte of a multi-byte character used to be masked on its own, so
    // the lead byte typed a stray letter: "Café" → "CafC)".
    {
        Memory mem;
        mem.setIIEMode(true);
        mem.pasteText("PRINT \"Caf\xC3\xA9\" \xE2\x80\x9CHI\xE2\x80\x9D"
                      "A\xC2\xA0" "B \xE2\x80\x94 \xF0\x9F\x98\x80!");
        std::string out;
        while (keyReady(mem)) out.push_back(static_cast<char>(consumeKey(mem)));
        assert(out == "PRINT \"Cafe\" \"HI\"A B - !");   // emoji dropped
    }
    {
        Memory mem;                            // ][+: folded after decoding
        mem.pasteText("caf\xC3\xA9");
        std::string out;
        while (keyReady(mem)) out.push_back(static_cast<char>(consumeKey(mem)));
        assert(out == "CAFE");
    }
    // ── Apple high-ASCII survives the UTF-8 decode (bug hunt 2026-10-06) ──
    // "10 PRINT 1<CR>" as a DOS 3.3 text file stores it: bit 7 set on every
    // byte. 'T'+' ' is $D4 $A0, a well-formed 2-byte UTF-8 sequence (U+0520),
    // and the per-byte rule decoded it and dropped both characters:
    // "10 PRIN1". The decision is per buffer now — a lone $8D or a leading
    // digit is not UTF-8, so the whole paste keeps its 7-bit mask.
    {
        Memory mem;
        mem.setIIEMode(true);
        const std::string hi = "\xB1\xB0\xA0\xD0\xD2\xC9\xCE\xD4\xA0\xB1\x8D";
        const size_t queued = mem.pasteText(hi);
        std::string out;
        while (keyReady(mem)) out.push_back(static_cast<char>(consumeKey(mem)));
        assert(queued == 11);
        assert(out == "10 PRINT 1\r");
    }
    {
        // Overlong ($E0 $80 $AF, "/" in three bytes) and surrogate ($ED $A0
        // $80) forms are not UTF-8 either, so a buffer holding one is
        // high-ASCII and masks ($80 masks to NUL, a control, and is dropped).
        Memory mem;
        mem.setIIEMode(true);
        mem.pasteText("A\xE0\x80\xAFZ");
        std::string out;
        while (keyReady(mem)) out.push_back(static_cast<char>(consumeKey(mem)));
        assert(out == "A`/Z");
        mem.pasteText("A\xED\xA0\x80Z");
        out.clear();
        while (keyReady(mem)) out.push_back(static_cast<char>(consumeKey(mem)));
        assert(out == "Am Z");
    }

    // ── A live key on a ][ / ][+ is folded like a paste ──────────────────
    // (bug hunt 2026-09-29): its keyboard cannot emit $61-$7A.
    {
        Memory mem;
        mem.queueKey('p');
        assert(consumeKey(mem) == 'P');
        Memory iie;
        iie.setIIEMode(true);
        iie.queueKey('p');
        assert(consumeKey(iie) == 'p');       // the //e has lowercase
    }

    // ── Cap at Memory::kPasteMaxChars ────────────────────────────────────
    {
        Memory mem;
        std::string huge(Memory::kPasteMaxChars + 100, 'X');
        const size_t queued = mem.pasteText(huge);
        assert(queued == Memory::kPasteMaxChars);
    }

    // ── cancelPaste empties the queue but doesn't clear the latch ────────
    {
        Memory mem;
        mem.pasteText("HELLO");
        assert(mem.pendingPasteSize() == 4);  // first byte in latch
        mem.cancelPaste();
        assert(mem.pendingPasteSize() == 0);
        // Latch still has the first byte ready until the strobe is cleared.
        assert(keyReady(mem));
        (void)mem.memRead(0xC010);
        // Now the latch should be empty (queue was cancelled, no replenish).
        assert(!keyReady(mem));
    }

    // ── queueKey during a paste APPENDS (doesn't clobber the FIFO) ───────
    // A live keystroke arriving mid-paste must queue behind the in-flight
    // paste, not overwrite the currently-latched paste byte and jump the
    // FIFO. Pins Memory::queueKey's "paste in flight" branch.
    {
        Memory mem;
        mem.pasteText("AB");                  // 'A' latched, 'B' queued
        assert(mem.pendingPasteSize() == 1);
        mem.queueKey('Z');                    // append after 'B'
        assert(mem.pendingPasteSize() == 2);
        std::string out;
        while (keyReady(mem)) out.push_back(static_cast<char>(consumeKey(mem)));
        assert(out == "ABZ");
    }

    // ── queueKey with NO paste in flight overwrites the latch (hardware) ──
    {
        Memory mem;
        mem.queueKey('A');
        assert(keyReady(mem));
        mem.queueKey('B');                    // newest key wins, like the latch
        assert(mem.pendingPasteSize() == 0);
        assert(consumeKey(mem) == 'B');
        assert(!keyReady(mem));               // only one key survived
    }

    // ── A reset abandons an in-flight paste (IIe full + II/II+ warm) ─────
    {
        Memory mem;                            // II+ default (iieMode off)
        mem.pasteText("HELLO");
        assert(mem.pendingPasteSize() == 4);
        mem.resetSoftSwitchesWarm();           // II/II+ reset-key path
        assert(mem.pendingPasteSize() == 0 && "the rest of the paste is abandoned");
        // The key already in the latch SURVIVES the reset key: [B] Sather
        // Fig. 7.7 — B10's CLR comes from the $C01X decode and the power-up
        // 555, and the RESET switch reaches neither (Memory.cpp, warm reset).
        // This used to assert the opposite, pinning Keyboard::reset().
        assert(keyReady(mem) && "a latched key is not cleared by RESET on a ][/][+");
        assert(consumeKey(mem) == 'H');
    }
    {
        Memory mem;
        mem.setIIEMode(true);
        mem.pasteText("HELLO");
        assert(mem.pendingPasteSize() == 4);
        mem.resetSoftSwitches();               // IIe full reset_w path
        assert(mem.pendingPasteSize() == 0);
        assert(!keyReady(mem));
    }

    // ── ][/][+ has no lowercase: paste folds a-z → A-Z; IIe keeps case ──
    {
        Memory mem;                            // iieMode off
        mem.pasteText("print 1");
        std::string out;
        while (keyReady(mem)) out.push_back(static_cast<char>(consumeKey(mem)));
        assert(out == "PRINT 1");
    }
    {
        Memory mem;
        mem.setIIEMode(true);                  // IIe keyboard has lowercase
        mem.pasteText("print 1");
        std::string out;
        while (keyReady(mem)) out.push_back(static_cast<char>(consumeKey(mem)));
        assert(out == "print 1");
    }

    // ── Cap is against the LIVE queue, not per-call: repeated pastes can't
    //    grow pasteQueue past kPasteMaxChars (memory-DoS guard). ──────────
    {
        Memory mem;
        const size_t q1 = mem.pasteText(std::string(Memory::kPasteMaxChars - 10, 'X'));
        assert(q1 == Memory::kPasteMaxChars - 10);
        const size_t q2 = mem.pasteText(std::string(100, 'Y'));
        assert(q2 == 10);                      // only 10 slots remained
        const size_t q3 = mem.pasteText("Z");
        assert(q3 == 0);                       // queue is full
        // pasteRawKeys shares the same live-queue accounting.
        const char z = 'Z';
        assert(mem.pasteRawKeys(&z, 1) == 0);
    }

    std::printf("Paste smoke: OK (line endings, controls, 7-bit, cap, cancel, "
                "queueKey-order, reset-clear, case-fold, live-cap)\n");
    return 0;
}
