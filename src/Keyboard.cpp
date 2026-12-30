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

// Keyboard — see Keyboard.h. Bodies first moved verbatim from Memory.cpp (the paste
// FIFO's control-byte filtering, CR/LF collapse and case-fold, and the
// newest-wins latch), with only the member renames Memory used inline
// (lastKey → lastKey_, keyReady → keyReady_, pasteQueue → pasteQueue_,
// publishKbLatch → publish, kbMutex → mtx_). Since extended: UTF-8 decoding,
// the line-at-a-time hold, held keys and auto-repeat.

#include "Keyboard.h"
#include "ByteIO.h"

namespace pom2 {

namespace {
constexpr uint8_t kSdkPasteLatched = 1u << 6;
}

void Keyboard::appendSdkState(std::vector<uint8_t>& out) const
{
    std::lock_guard<std::mutex> lock(mtx_);
    byteio::putU8(out, (keyReady_ ? 1 : 0) | (hostKeysTracked_ ? 2 : 0) |
                      (injectedKey_ ? 4 : 0) | (pressCodeValid_ ? 8 : 0) |
                      (streamPrevCR_ ? 16 : 0) | (pasteHeld_.load() ? 32 : 0) |
                      (pasteLatched_ ? kSdkPasteLatched : 0));
    byteio::putU8(out, lastKey_);
    byteio::putU8(out, pressCode_);
    byteio::putU16(out, pressToken_);
    for (size_t i = 0; i < heldKeys_.size(); i += 8) {
        uint8_t keys = 0;
        for (size_t bit = 0; bit < 8; ++bit)
            if (heldKeys_[i + bit]) keys |= static_cast<uint8_t>(1u << bit);
        byteio::putU8(out, keys);
    }
    byteio::putU16(out, static_cast<uint16_t>(pasteQueue_.size()));
    for (uint8_t b : pasteQueue_) out.push_back(b & 0x7F);
}

bool Keyboard::loadSdkState(const uint8_t* data, std::size_t size, bool apply)
{
    byteio::Reader r(data, size);
    if (!data || !r.has(7 + heldKeys_.size() / 8)) return false;
    const auto flags = r.u8(), key = r.u8(), press = r.u8();
    const auto token = r.u16();
    if (flags > 127 || key > 127 || press > 127 || token >= heldKeys_.size() ||
        ((flags & kSdkPasteLatched) && !(flags & 1))) return false;
    std::bitset<512> held;
    for (size_t i = 0; i < held.size(); i += 8) {
        const auto keys = r.u8();
        for (size_t bit = 0; bit < 8; ++bit) held[i + bit] = (keys & (1u << bit)) != 0;
    }
    const auto count = r.u16();
    if (count > kPasteMaxChars || size - r.pos != count) return false;
    const auto* first = data + r.pos;
    for (size_t i = 0; i < count; ++i)
        if (first[i] > 127) return false;
    if (!apply) return true;

    std::deque<uint8_t> paste(first, first + count);
    std::lock_guard<std::mutex> lock(mtx_);
    pasteQueue_.swap(paste);
    heldKeys_ = held;
    keyReady_ = (flags & 1) != 0;
    pasteLatched_ = (flags & kSdkPasteLatched) != 0;
    hostKeysTracked_ = (flags & 2) != 0;
    injectedKey_ = (flags & 4) != 0;
    pressCodeValid_ = (flags & 8) != 0;
    streamPrevCR_ = (flags & 16) != 0;
    pasteHeld_.store((flags & 32) != 0, std::memory_order_relaxed);
    lastKey_ = key;
    pressCode_ = press;
    pressToken_ = token;
    disarmRepeat();
    publish();
    return true;
}

void Keyboard::queueKey(uint8_t apple2Key, KeySource source)
{
    // A key reaching the machine is an input the debugger's Step Back cannot
    // replay: no replay crosses it (HostIoEpoch.h). Counted AFTER the key
    // is stored (declared before the lock, so destroyed after it): a rewind
    // capture that saw the count move before the key landed would put its
    // barrier one frame early.
    struct Counted { ~Counted() { pom2::noteHostIo(); } } counted;
    std::lock_guard<std::mutex> lk(mtx_);
    const uint8_t b = apple2Key & 0x7F;
    // An injected character is no key's: it leaves the press waiting for the
    // character of the key that is down (Keyboard.h, queueKey).
    if (source == KeySource::HeldKey && !pressCodeValid_) {
        pressCode_ = b; pressCodeValid_ = true;
        // The character a held key typed is the one its encoder repeats
        // (stampRepeat): the delay starts at the next CPU slice.
        if (heldKeys_.test(pressToken_)) {
            typedKeys_.set(pressToken_);
            repeatCode_  = b;
            repeatArmed_.store(false, std::memory_order_relaxed);
            repeatStampDue_.store(true, std::memory_order_relaxed);
        }
    }
    if (pasteInFlight()) {
        // A host paste is draining — append so this live keystroke is
        // delivered in order AFTER it, instead of clobbering the currently
        // latched paste byte and jumping the FIFO.
        // Live keys share the paste ceiling: a held key or host automation
        // must not grow this FIFO without bound while the guest is paused.
        if (pasteQueue_.size() + (keyReady_ ? 1u : 0u) >= kPasteMaxChars) return;
        pushOne(b);
        publish();
    } else {
        // No paste in flight: behave like the hardware latch — newest key
        // wins (fast typing overwrites an unread key, as on real hardware).
        lastKey_  = b;
        keyReady_ = true;
        injectedKey_ = heldKeys_.none();
        publish();
        strobes_.fetch_add(1, std::memory_order_release);
    }
}

void Keyboard::clearStrobe()
{
    std::lock_guard<std::mutex> lk(mtx_);
    // [C] Autostart Monitor $FD28-$FD2E: LDA $C000, BIT $C010, RTS.
    // [C] II Plus KEYIN ($FD1B) polls bit 7, reads $C000, then touches $C010.
    // The guest obtains the character and acknowledges its strobe separately.
    keyReady_ = false;
    pasteLatched_ = false;
    injectedKey_ = false;
    // The next paste byte is NOT promoted here. $C010 is an acknowledgement,
    // and a program is free to read it more than once per key ("is the key
    // back up?"): re-arming inside the clear made every one of those polls
    // consume a queued byte. readLatch() does the hand-over instead, on the
    // $C000 read — the ROM still clocks the paste out at exactly the rate it
    // can consume, one byte per poll that finds the strobe clear.
    publish();
}

void Keyboard::takeBackStreamKey(uint8_t b)
{
    const auto same = [b](uint8_t key) {   // the ][ typed its capital
        const uint8_t c = b & 0x7F;
        return key == c || (c >= 'a' && c <= 'z' && key == c - 'a' + 'A');
    };
    std::lock_guard<std::mutex> lk(mtx_);
    if (keyReady_ && pasteLatched_) {
        if (!cardLatched_ || !same(lastKey_)) return;
        keyReady_ = false;
        pasteLatched_ = false;
        pasteHeld_.store(false, std::memory_order_relaxed);
    } else if (!pasteQueue_.empty() && (pasteQueue_.front() & kFromCard) && same(pasteQueue_.front() & 0x7F)) {
        pasteQueue_.pop_front();
    }
    publish();
}

void Keyboard::stampRepeat(uint64_t beamNow, uint64_t frameCycles, int delayEdges)
{
    std::lock_guard<std::mutex> lk(mtx_);
    if (!repeatStampDue_.load(std::memory_order_relaxed)) return;
    repeatStampDue_.store(false, std::memory_order_relaxed);
    if (delayEdges <= 0 || frameCycles == 0 || typedKeys_.none()) {
        disarmRepeat();
        return;
    }
    const uint64_t edge = 16 * frameCycles;                 // the flash counter's F3
    const uint64_t first = (beamNow / edge + 1) * edge;     // its next rising edge
    repeatNext_   = first + static_cast<uint64_t>(delayEdges - 1) * edge;
    repeatPeriod_ = 4 * frameCycles;                        // vertical / 4
    repeatArmed_.store(true, std::memory_order_relaxed);
}

void Keyboard::serviceRepeat(uint64_t beamNow)
{
    bool struck = false;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        if (!repeatArmed_.load(std::memory_order_relaxed)) return;
        // The beam clock went BACK under a held key (a rewind, a session or
        // quick load — the keyboard is not in a snapshot): the stamp belongs
        // to the old timeline and the key would not repeat for as long as
        // the jump. The longest real lead is the 64-frame delay, 16 periods
        // (bug hunt 2026-12-19).
        if (repeatNext_ > beamNow + 17 * repeatPeriod_) repeatNext_ = beamNow + repeatPeriod_;
        if (beamNow < repeatNext_) return;
        if (typedKeys_.none()) {
            disarmRepeat();
            return;
        }
        // Several repeats falling between two looks are one strobe: the
        // strobe is a flip-flop. A paste in flight owns the latch.
        const uint64_t late = (beamNow - repeatNext_) / repeatPeriod_;
        repeatNext_ += (late + 1) * repeatPeriod_;
        if (!pasteInFlight()) {
            lastKey_  = repeatCode_;
            keyReady_ = true;
            publish();
            struck = true;
        }
    }
    if (struck) pom2::noteHostIo();   // a key the user is holding: no replay crosses it
}

uint8_t Keyboard::readLatch()
{
    const uint8_t v = mirror_.load(std::memory_order_relaxed);
    // Strobe still set (the guest has not acked yet) or nothing queued: the
    // overwhelmingly common case, and it stays off the mutex.
    if ((v & 0x80) != 0 || !pasteArmed_.load(std::memory_order_relaxed)
        || pasteHeld_.load(std::memory_order_relaxed))
        return v;
    std::lock_guard<std::mutex> lk(mtx_);
    if (!keyReady_ && !pasteQueue_.empty() && !pasteHeld_.load(std::memory_order_relaxed)) {
        lastKey_  = pasteQueue_.front() & 0x7F;
        keyReady_ = true;
        pasteLatched_ = true;
        cardLatched_ = (pasteQueue_.front() & kFromCard) != 0;
        injectedKey_ = false;
        pasteQueue_.pop_front();
        pom2::noteHostIo();         // a pasted character taken: same as a key
        // A Return with more to come: the next line waits for this one to be
        // taken (pasteHeld above).
        if (lastKey_ == 0x0D && !pasteQueue_.empty())
            pasteHeld_.store(true, std::memory_order_relaxed);
        publish();
        strobes_.fetch_add(1, std::memory_order_release);
    }
    return mirror_.load(std::memory_order_relaxed);
}

void Keyboard::pushOne(uint8_t b)
{
    // First byte goes straight into the latch if it's empty; rest go into
    // the queue and drain via readLatch().
    if (!keyReady_ && pasteQueue_.empty()) {
        lastKey_  = b;
        keyReady_ = true;
        pasteLatched_ = true;
        cardLatched_ = pushingCard_;
        injectedKey_ = false;
        publish();
        strobes_.fetch_add(1, std::memory_order_release);
        pom2::noteHostIo();         // straight into the latch: an input like any key
    } else {
        pasteQueue_.push_back(pushingCard_ ? b | kFromCard : b);
        if (pasteLatched_ && lastKey_ == 0x0D)
            pasteHeld_.store(true, std::memory_order_relaxed);
    }
}

namespace {

// One valid UTF-8 sequence at p[0..n): its code point and length. A lead
// byte that is not the start of a well-formed 2-4 byte sequence (a lone
// continuation, an overlong $C0/$C1, a truncated tail) is NOT UTF-8 — the
// caller then treats the byte as Apple high-ASCII, as it always did.
bool decodeUtf8(const uint8_t* p, std::size_t n, uint32_t& cp, std::size_t& len)
{
    const uint8_t b = p[0];
    if      (b >= 0xC2 && b <= 0xDF) { len = 2; cp = b & 0x1F; }
    else if (b >= 0xE0 && b <= 0xEF) { len = 3; cp = b & 0x0F; }
    else if (b >= 0xF0 && b <= 0xF4) { len = 4; cp = b & 0x07; }
    else return false;
    if (len > n) return false;
    for (std::size_t k = 1; k < len; ++k) {
        if ((p[k] & 0xC0) != 0x80) return false;
        cp = (cp << 6) | (p[k] & 0x3F);
    }
    // The second byte's range tightens on four leads (RFC 3629 table):
    // overlong 3- and 4-byte forms, the surrogate block and anything past
    // U+10FFFF are not UTF-8 either. Every rejection here is one more
    // high-ASCII pair that keeps its mask.
    if (len == 3 && cp < 0x800)                   return false;  // E0 80-9F
    if (len == 3 && cp >= 0xD800 && cp <= 0xDFFF) return false;  // ED A0-BF
    if (len == 4 && (cp < 0x10000 || cp > 0x10FFFF)) return false;
    return true;
}

// Whole-buffer rule: `data` is UTF-8 only if EVERY byte ≥ $80 in it sits
// in a well-formed sequence. The per-byte rule the first version applied
// ("a byte that starts a valid sequence is UTF-8") broke Apple high-ASCII
// text, where an upper-case letter $C2-$DF followed by a space, digit or
// punctuation mark $A0-$BF IS a well-formed 2-byte sequence: a pasted DOS
// 3.3 listing lost "T " from every "PRINT " (U+0520, nothing to type) —
// bug hunt 2026-10-06. Real high-ASCII text always fails this test
// somewhere (a lone $8D CR, a digit or space starting a line), and then
// the whole buffer keeps the 7-bit mask it always had.
bool isWellFormedUtf8(const char* data, std::size_t length)
{
    const auto* p = reinterpret_cast<const uint8_t*>(data);
    for (std::size_t i = 0; i < length;) {
        if (p[i] < 0x80) { ++i; continue; }
        uint32_t cp = 0;
        std::size_t len = 0;
        if (!decodeUtf8(p + i, length - i, cp, len)) return false;
        i += len;
    }
    return true;
}

// The ASCII an Apple II keyboard could have typed for `cp`, or nullptr to
// drop it. Latin-1 letters lose their accent, typographic punctuation goes
// back to the typewriter's. The Apple II has none of the rest.
const char* asciiFor(uint32_t cp)
{
    static const char* const kLatin1[64] = {   // U+00C0..U+00FF
        "A","A","A","A","A","A","AE","C","E","E","E","E","I","I","I","I",
        "D","N","O","O","O","O","O","x","O","U","U","U","U","Y","TH","ss",
        "a","a","a","a","a","a","ae","c","e","e","e","e","i","i","i","i",
        "d","n","o","o","o","o","o","/","o","u","u","u","u","y","th","y" };
    if (cp >= 0xC0 && cp <= 0xFF) return kLatin1[cp - 0xC0];
    switch (cp) {
        case 0x0085: case 0x2028: case 0x2029:
            return "\n";
        case 0x00A0: case 0x2007: case 0x2009: case 0x200A: case 0x202F:
            return " ";                                   // no-break / thin spaces
        case 0x00AB: case 0x00BB: case 0x201C: case 0x201D: case 0x201E:
            return "\"";
        case 0x2018: case 0x2019: case 0x201A: case 0x201B: case 0x00B4:
            return "'";
        case 0x2010: case 0x2011: case 0x2012: case 0x2013: case 0x2014:
        case 0x2212:
            return "-";
        case 0x2026: return "...";
        case 0x2022: case 0x00B7: return "*";
        case 0x0152: return "OE";
        case 0x0153: return "oe";
        default:     return nullptr;
    }
}

}  // namespace

std::size_t Keyboard::pushChars(const char* data, std::size_t length,
                                bool foldToUpper, bool dropControls,
                                bool& prevWasCR)
{
    // Cap against the LIVE queue size, not just this call, so repeated pastes
    // can't grow pasteQueue_ without bound (a memory DoS via the AI-control or
    // clipboard paths).
    const std::size_t inFlight = pasteQueue_.size() + (keyReady_ ? 1u : 0u);
    const std::size_t room = (inFlight >= kPasteMaxChars) ? 0u : (kPasteMaxChars - inFlight);

    std::size_t queued = 0;
    bool full = false;
    // Decided ONCE for the buffer (see isWellFormedUtf8), never per byte.
    const bool utf8 = dropControls && isWellFormedUtf8(data, length);
    // Filter first so an ignored byte between CR and LF does not split a
    // single line ending in two. Raw terminal controls still pass through.
    // The room test comes AFTER the filters: a byte that would be dropped
    // anyway (the LF of CR LF, a control) is no truncation, and reporting it
    // as one told the user a paste that fitted had been cut (bug hunt
    // 2026-12-17).
    auto emit = [&](uint8_t b) {
        if (full) return;
        b &= 0x7F;
        if (dropControls && (b == 0x7F || (b < 0x20 && b != '\r' && b != '\n' && b != '\t')))
            return;
        const bool pairedLf = b == '\n' && prevWasCR;
        if (pairedLf) { prevWasCR = false; return; }
        if (queued >= room) { full = true; return; }
        prevWasCR = b == '\r';
        if (b == '\n') b = '\r';
        if (foldToUpper && b >= 'a' && b <= 'z') b = static_cast<uint8_t>(b - 'a' + 'A');
        pushOne(b);
        ++queued;
    };
    std::size_t i = 0;
    for (; i < length && !full; ++i) {
        uint8_t b = static_cast<uint8_t>(data[i]);

        // CLIPBOARD text is UTF-8. Masking each byte of a multi-byte
        // character turned its lead byte into a letter: "Café" typed
        // "CafC)", curly quotes typed 'b', a no-break space 'B' (bug hunt
        // 2026-09-29). Decode it and type what an Apple II keyboard could:
        // the letter without its accent, straight quotes, a space — or
        // nothing. A buffer that is not well-formed UTF-8 throughout is
        // Apple high-ASCII and keeps the old mask. A TERMINAL stream
        // (dropControls false) is raw 8-bit and is left alone.
        if (utf8 && b >= 0x80) {
            uint32_t cp = 0;
            std::size_t len = 0;
            if (decodeUtf8(reinterpret_cast<const uint8_t*>(data) + i,
                           length - i, cp, len)) {
                if (const char* a = asciiFor(cp))
                    for (; *a; ++a) emit(static_cast<uint8_t>(*a));
                i += len - 1;
                continue;
            }
        }

        emit(b);
    }
    lastPasteFull_ = full;
    publish();
    return queued;
}

std::size_t Keyboard::pasteText(const char* data, std::size_t length, bool foldToUpper)
{
    if (!data || length == 0) return 0;
    std::lock_guard<std::mutex> lk(mtx_);
    // A clipboard paste is one self-contained block: its CR state starts and
    // ends here.
    bool prevWasCR = false;
    return pushChars(data, length, foldToUpper, /*dropControls=*/true, prevWasCR);
}

std::size_t Keyboard::pasteKeyStream(const char* data, std::size_t length,
                                     bool foldToUpper, bool fromCard)
{
    if (!data || length == 0) return 0;
    std::lock_guard<std::mutex> lk(mtx_);
    pushingCard_ = fromCard;
    // The CR state is a MEMBER here: the caller is a byte-at-a-time terminal
    // sink, so CR LF straddles two calls.
    const std::size_t queued = pushChars(data, length, foldToUpper, /*dropControls=*/false,
                                         streamPrevCR_);
    pushingCard_ = false;
    return queued;
}

std::size_t Keyboard::pasteRawKeys(const char* data, std::size_t length)
{
    if (!data || length == 0) return 0;
    std::lock_guard<std::mutex> lk(mtx_);
    const std::size_t inFlight = pasteQueue_.size() + (keyReady_ ? 1u : 0u);
    const std::size_t room = (inFlight >= kPasteMaxChars) ? 0u : (kPasteMaxChars - inFlight);
    std::size_t queued = 0;
    for (std::size_t i = 0; i < length && queued < room; ++i) {
        pushOne(static_cast<uint8_t>(data[i]) & 0x7F);
        ++queued;
    }
    publish();
    return queued;
}

} // namespace pom2
