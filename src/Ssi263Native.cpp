// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// Copyright (C) 2026 Henri Asseily (the model this file ports)
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Ssi263NativeVoice — see the header for what this is, where it comes from
// and how far it is trusted. Every block below restates AppleWin
// `source/SSI263Synth.cpp` @ 3f2fe6612d ([D]); the schematic part numbers
// (U27, U65/U64, ...) are its, read off the SC-02 prototype schematic. What
// differs from it, and why:
//   - the parameter table is read from `roms/ssi263a.bin`, not embedded;
//   - no exceptions on the audio thread: an out-of-range function is ignored
//     where upstream throws, and the source-gate settle loop stops after its
//     16 passes where upstream asserts;
//   - no clock member: `Ssi263` converts CPU cycles to XCK ticks itself.

#include "Ssi263Native.h"

#include "Sha256.h"
#include "Utf8Path.h"

#include <atomic>
#include <cstring>
#include <fstream>
#include <iterator>
#include <mutex>
#include <vector>

namespace pom2 {

// ─── The process-wide parameter ROM ──────────────────────────────────────

namespace {

std::array<std::uint8_t, Ssi263NativeVoice::kTableBytes> g_table{};
std::atomic<bool> g_tableReady{false};
// Two installers (an import and a rescan on the same frame, a test) must not
// both write g_table; the audio thread never takes this.
std::mutex g_installMutex;

}  // namespace

bool Ssi263NativeVoice::installParameterRom(const std::uint8_t* image, std::size_t n,
                                            std::string* why, const char* expectedSha256)
{
    if (!image || n != kImageBytes) {
        if (why) *why = "not a 2048-byte SSI-263A parameter ROM image";
        return false;
    }
    // The SHA-256 is the gate, as for every catalogued dump: another 2 KiB
    // image — the SSI-263P die reading Appletini used until F1.3.7 is one —
    // is a different voice, not this one.
    const std::string expected = expectedSha256 ? expectedSha256 : kImageSha256;
    if (sha256Hex(image, n) != expected) {
        if (why) *why = "SHA-256 is not the SSI-263A image's (" + expected + ")";
        return false;
    }
    std::lock_guard<std::mutex> lock(g_installMutex);
    if (g_tableReady.load(std::memory_order_acquire)) return true;
    std::memcpy(g_table.data(), image, kTableBytes);
    g_tableReady.store(true, std::memory_order_release);
    return true;
}

bool Ssi263NativeVoice::loadParameterRomFile(const std::string& path, std::string* why,
                                             const char* expectedSha256)
{
    std::ifstream f(pom2::fsPath(path), std::ios::binary);
    if (!f) {
        if (why) *why = "cannot open " + path;
        return false;
    }
    std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(f)),
                                    std::istreambuf_iterator<char>());
    return installParameterRom(bytes.data(), bytes.size(), why, expectedSha256);
}

const std::uint8_t* Ssi263NativeVoice::parameterTable()
{
    return g_tableReady.load(std::memory_order_acquire) ? g_table.data() : nullptr;
}

// ─── Three-valued latch logic (0, 1, -1 = unknown) ───────────────────────

namespace {

int And(int a, int b) { return a == 0 || b == 0 ? 0 : a < 0 || b < 0 ? -1 : 1; }
int Or(int a, int b)  { return a == 1 || b == 1 ? 1 : a < 0 || b < 0 ? -1 : 0; }
int loadLatch(int oldValue, int enable, int value)
{
    return enable == 1 ? value : enable == 0 || oldValue == value ? oldValue : -1;
}

}  // namespace

// ─── Chip level ──────────────────────────────────────────────────────────

void Ssi263NativeVoice::reset(const std::uint8_t* table)
{
    rom_ = table ? table : parameterTable();
    control_ = Control();
    control_.rom = rom_;
    source_ = Source();
    tract_ = Tract();
    function_ = 0;
    glide_ = 0;
    glideSel1_ = 0;
    glideRateLeft_ = 16;
    glideMoveLeft_ = 8;
    glideRateClk_ = false;
    pitchSeeded_ = false;
}

void Ssi263NativeVoice::setFunction(std::uint8_t function)
{
    if (function < 1 || function > 3) return;
    function_ = function;
    // The only caller is a rebuild (Ssi263::primeNative), which resets the
    // voice and forwards the registers first: the CTL edge it forwards may
    // have latched another function from DURPHON's present DR bits, so the
    // glide was not seeded. Restoring function 3 without a seed left
    // I[10:3] = 0 — about 31 Hz, sliding up for hundreds of ms.
    startPitch();
}

int Ssi263NativeVoice::liveInflection() const
{
    // [B] data sheet, Register Input Formats: I11 = R/I bit 3, I10-I3 = the
    // Inflection register, I2-I0 = R/I bits 2-0.
    return ((control_.regs[2] & 8) << 8) | (control_.regs[1] << 3) | (control_.regs[2] & 7);
}

int Ssi263NativeVoice::activeInflection() const
{
    // [B] SSI 263A data sheet p. 2 (page image): in transitioned mode "bits
    // I10-I6 select the target pitch and bits I5-I3 determine the inflection
    // rate of change. Bits I11, I2, I1, and I0 always provide immediate
    // adjustment." The glide counter's step times are [D] (advanceGlide).
    const int live = liveInflection();
    return function_ == 3 ? (live & 0x807) | (glide_ << 3) : live;
}

void Ssi263NativeVoice::startPitch()
{
    // The glide counter (U65/U64) has no reset: the first transitioned phone
    // adopts its target once, later phones keep the running count.
    if (function_ == 3 && !pitchSeeded_) {
        glide_ = control_.regs[1] & 0xF8;
        pitchSeeded_ = true;
    }
}

void Ssi263NativeVoice::write(std::uint8_t reg, std::uint8_t value)
{
    reg &= 7;
    if (reg >= 4) reg = 4;
    const bool oldControl = (control_.regs[3] & 0x80) != 0;
    control_.write(reg, value);
    if (reg == 0 && !oldControl) {
        startPitch();
    } else if (reg == 3 && oldControl && !(value & 0x80)) {
        const int mode = control_.regs[0] >> 6;
        if (mode != 0) function_ = mode;
        startPitch();
    }
}

void Ssi263NativeVoice::advance(std::uint32_t ticks)
{
    if (!rom_) return;
    while (ticks--) {
        // The controller sees the envelope before this edge; source and tract follow.
        control_.tick(source_.amplitudeZero());
        advanceGlide();
        source_.tick(control_, activeInflection());
        tract_.process(source_.output);
    }
}

void Ssi263NativeVoice::advanceGlide()
{
    // SC-02 prototype pitch glide (sheet 3: U27, U21A, U66, U65/U64), once per
    // effective clock. SEL1 rises once per 64 clocks; U27 divides by 16-RATE
    // and U21A halves, so RATECLK has a period of 128 x (16-RATE) clocks; U66
    // divides its rises by 8-I[5:3]; each U66 output moves I[10:3] one count
    // toward {I[10:6],000}. Upstream reports this agrees with measured chips.
    // [B] against: SSI 263A User's Guide for Phonetic Programming p. 4 (page
    // image), transitioned inflection "0 to 1F (lowest to highest, 0 =
    // silent)"; here 0 is the lowest pitch and sounds, as the data sheet's
    // formula has it. [F] Settled by: a real chip, transitioned mode,
    // register 1 = $00, a held vowel.
    if (++glideSel1_ != 64) return;
    glideSel1_ = 0;
    if (glideRateLeft_ != 1) { --glideRateLeft_; return; }
    glideRateLeft_ = 16 - (control_.regs[2] >> 4);
    glideRateClk_ = !glideRateClk_;
    if (!glideRateClk_) return;
    if (glideMoveLeft_ != 1) { --glideMoveLeft_; return; }
    glideMoveLeft_ = 8 - (control_.regs[1] & 7);
    const int target = control_.regs[1] & 0xF8;
    if (glide_ < target) ++glide_;
    else if (glide_ > target) --glide_;
}

std::int16_t Ssi263NativeVoice::sample() const
{
    return rom_ ? tract_.sample() : std::int16_t{0};
}

// ─── Ramps (the transition DDA) ──────────────────────────────────────────

void Ssi263NativeVoice::Ramp::retarget(int v)
{
    target = v;
    step = (target - value + 16) & 15;
    fraction = 8;
    upward = target >= value;
}

void Ssi263NativeVoice::Ramp::advance()
{
    if (value == target) return;
    const int sum = step + fraction;
    fraction = sum & 15;
    const bool carry = sum >= 16;
    if (upward && carry) ++value;
    if (!upward && !carry) --value;
}

// ─── Control: the ROM scan, the duration / articulation / amplitude clocks ─

Ssi263NativeVoice::Control::Control() { restartDuration(); }

int Ssi263NativeVoice::Control::romByte(int sel) const
{
    return rom ? rom[8 * (regs[0] & 63) + sel] : 0;
}

int Ssi263NativeVoice::Control::articulationPeriod() const
{
    // A fixed reference RATE of 8 keeps articulation independent of the
    // speech rate ([B] data sheet: "This rate is relative in that
    // articulation is not affected by speech rate bits R3-R0").
    return 256 * 8 * (8 - ((regs[3] >> 4) & 7));
}

int Ssi263NativeVoice::Control::durationPeriod() const
{
    // One sixteenth of a phoneme: 16 of these are [B] 4096 x (16-R) x (4-D).
    return 256 * (16 - (regs[2] >> 4)) * (4 - (regs[0] >> 6));
}

int Ssi263NativeVoice::Control::amplitudePeriod() const
{
    return 128 * (16 - (regs[2] >> 4)) * ((regs[0] & 0x80) ? 1 : 2);
}

void Ssi263NativeVoice::Control::restartDuration()
{
    durationPhase = 0;
    durationLeft = durationPeriod();
    articulationLeft = articulationPeriod();
    amplitudeLeft = amplitudePeriod();
    durationPending = durationWindow = false;
    articulationPending = articulationWindow = false;
    amplitudePending = amplitudeWindow = false;
}

void Ssi263NativeVoice::Control::write(int reg, int value)
{
    const int old = regs[reg];
    regs[reg] = value;
    if (reg == 0) {
        phoneValid = true;
        pw0 = pw1 = 0;
        phoneSetupPending = true;
        // Restart one full duration interval; keep scanner and parameter state.
        durationPhase = 0;
        durationLeft = durationPeriod();
        durationPending = durationWindow = false;
    } else if (reg == 3) {
        controlSetupPending = true;
        active = (value & 0x80) == 0;
        if ((old & 0x80) && active) restartDuration();
    }
}

int Ssi263NativeVoice::Control::target(int sel) const
{
    if (sel == 4) return regs[3] & 15;
    if ((sel == 5 || sel == 6) && (regs[3] & 15) == 0) return 0;
    return (romByte(sel) >> 4) & 15;
}

bool Ssi263NativeVoice::Control::permitTransition(int sel) const
{
    switch (sel) {
    case 0:
    case 1:
    case 3:
        return articulationWindow &&
               And(pw5, ((regs[0] & 32) || codes[5] || codes[6]) ? 1 : 0) == 0;
    case 2:
        return articulationWindow;
    case 4:
        // AMP=0 clears source targets but retains filter gain. U166B timing
        // is approximate upstream.
        return durationWindow && (regs[3] & 15) != 0;
    case 5:
        return amplitudeWindow && pw0 == 1;
    case 6:
        return amplitudeWindow && pw1 == 1;
    default:
        return false;
    }
}

void Ssi263NativeVoice::Control::writeParameter()
{
    if (!phoneValid || selector == 7) return;
    const bool setup = (phoneSetupWindow && selector != 4) ||
        (controlSetupWindow && selector >= 4 && selector <= 6 &&
         (selector != 4 || (regs[3] & 15) != 0));
    if (setup)
        ramps[selector].retarget(target(selector));
    else if (!phoneSetupPending && active && permitTransition(selector))
        ramps[selector].advance();
}

void Ssi263NativeVoice::Control::latchParameter(bool rising, int amplitudeZero)
{
    if (!phoneValid) return;
    if (selector < 7) codes[selector] = ramps[selector].value;
    const int flags = romByte(selector) & 15;
    if (selector < 2 && durationPhase == ((flags & 1) ? 2 : 6)) {
        (selector == 0 ? pw0 : pw1) = 1;
    } else if (selector == 2) {
        // PW3 is transparent in phases 10 and 11; route/PW2/PW5 use only the edge.
        pw3 = loadLatch(pw3, pw1, ((regs[3] & 0x80) || !(flags & 2)) ? 1 : 0);
        if (!rising) return;
        const int parameter2 = (flags >> 2) & 1;
        const int settled = Or(And(And(pw0, pw1), amplitudeZero), codes[6] == 0 ? 1 : 0);
        const int enable = And(And(pw1, Or(pw2, parameter2)), settled);
        route = loadLatch(route, enable, (flags >> 3) & 1);
        pw2 = parameter2;
        pw5 = 1 - parameter2;
    }
}

void Ssi263NativeVoice::Control::tick(int amplitudeZero)
{
    filterEdge = false;
    const int previousRoute = route;
    if (active && phoneValid) {
        if (--durationLeft == 0) {
            durationLeft = durationPeriod();
            durationPhase = (durationPhase + 1) & 15;
            durationPending = true;
        }
        if (--articulationLeft == 0) {
            articulationLeft = articulationPeriod();
            articulationPending = true;
        }
        if (--amplitudeLeft == 0) {
            amplitudeLeft = amplitudePeriod();
            amplitudePending = true;
        }
    }
    // The settled scan phase selects WRITE = 2, LATCH = 10, next selector = 0.
    scanPhase = (scanPhase + 1) & 15;
    if (scanPhase == 0) {
        const int oldSelector = selector;
        selector = (selector + 1) & 7;
        if (oldSelector == 3) {
            phoneSetupWindow = phoneSetupPending;
            controlSetupWindow = controlSetupPending;
            articulationWindow = articulationPending;
            amplitudeWindow = amplitudePending;
            durationWindow = durationPending;
            phoneSetupPending = controlSetupPending = false;
            articulationPending = amplitudePending = durationPending = false;
        }
    }
    if (scanPhase == 2) writeParameter();
    if (scanPhase == 10 || scanPhase == 11) latchParameter(scanPhase == 10, amplitudeZero);
    if (--filterLeft == 0) {
        // [B] Filter Frequency = XCK / (2 x (256 - FF)): one half period here.
        filterLeft = 256 - regs[4];
        filterPhase = !filterPhase;
        filterEdge = true;
        // A coincident route write and Phi0 edge must latch the old route.
        if (!filterPhase) fric2 = previousRoute < 0 ? -1 : 1 - previousRoute;
    }
    if (filterPhase) fric1 = route;
}

// ─── Source: glottal pulse, noise, envelope ──────────────────────────────

Ssi263NativeVoice::Source::Source()
{
    // [F] Deterministic cold route: FRIC1 avoids a spurious first-H hiss.
    // Not a measured reset value (upstream says so). [B] SSI 263A data sheet
    // (page image) p. 3: CTL is set "upon power up"; p. 2: "Following device power up,
    // nominal values should be loaded into the attribute registers" — the
    // other latches are undefined until software loads them.
    output.fric1 = true;
}

void Ssi263NativeVoice::Source::shiftNoise()
{
    const int force = (noiseCount & 12) == 0 ? 1 : 0;
    const int feedback = force ^ ((noise1 >> 3) & 1) ^ ((noise2 >> 4) & 1) ^
                         ((noise4 >> 3) & 1) ^ ((noise4 >> 4) & 1);
    // All four CD4006 sections read their inputs before this edge.
    const int next1 = ((noise1 << 1) | ((noise3 >> 3) & 1)) & 15;
    const int next2 = ((noise2 << 1) | ((noise4 >> 4) & 1)) & 31;
    const int next3 = ((noise3 << 1) | ((noise2 >> 4) & 1)) & 15;
    const int next4 = ((noise4 << 1) | feedback) & 31;
    noise1 = next1;
    noise2 = next2;
    noise3 = next3;
    noise4 = next4;
}

bool Ssi263NativeVoice::Source::resetVoice(const Control& control) const
{
    const bool closed = control.pw3 == 1 && !voiceToggle;
    const bool up = !closed && (output.codes.voiceAmp != 0 || output.codes.fricAmp != 0);
    return closed || (up ? amplitude != 15 : amplitude != 0);
}

void Ssi263NativeVoice::Source::settle(const Control& control)
{
    // A gate can open while its selector is already high; resolve those edges
    // between clock events (counting selector changes alone misses them).
    for (int pass = 0; pass < 16; ++pass) {
        bool changed = false;
        if (resetVoice(control) && voiceToggle) {
            voiceToggle = false;
            changed = true;
        }
        const bool closed = control.pw3 == 1 && !voiceToggle;
        const bool up = !closed && (output.codes.voiceAmp != 0 || output.codes.fricAmp != 0);
        const bool notTerminal = up ? amplitude != 15 : amplitude != 0;
        const bool clock = (control.selector & 4) &&
                           !((!notTerminal && up) || (!up && amplitudeZero()));
        if (clock && !envelopeClock) {
            amplitude = (amplitude + (up ? 1 : 15)) & 15;
            changed = true;
        }
        if (clock != envelopeClock) changed = true;
        envelopeClock = clock;
        const bool nClock = !(control.pw3 == 1 && !voiceToggle) &&
                            !(control.selector & 2) && output.codes.fricAmp != 0;
        if (nClock && !noiseClock)
            noiseCount = noiseCount == 15 ? 1 : noiseCount + 1;
        else if (!nClock && noiseClock)
            shiftNoise();
        noiseClock = nClock;
        if (!changed) return;
    }
    // Upstream asserts here; on the audio thread the state simply stays as is.
}

void Ssi263NativeVoice::Source::tick(const Control& control, int inflection)
{
    const bool phase = control.filterPhase;
    const bool edge = control.filterEdge;
    const bool poweredDown = (control.regs[3] & 0x80) != 0;
    output.phase = phase;
    output.phaseEdge = edge;
    output.outputOpen = edge && !phase;
    Codes& c = output.codes;
    // The phase latches stay open between edges.
    if (!phase) {
        c.f1 = control.codes[0];
        c.f3 = control.codes[3];
        c.voiceAmp = control.codes[5];
    } else {
        c.f2 = control.codes[1];
        c.f2q = control.codes[2];
        c.f4 = control.codes[3];
        c.fricAmp = control.codes[6];
    }
    if (control.fric1 >= 0) output.fric1 = control.fric1 != 0;
    if (control.fric2 >= 0) output.fric2 = control.fric2 != 0;
    settle(control);
    // [B] Inflection Frequency = XCK / (8 x (4096 - I)): this divider is a
    // half period of it. Pitch writes act at the reload; phone writes do not
    // reset it.
    if (--voiceLeft == 0) {
        voiceLeft = 4 * (4096 - inflection);
        if (!resetVoice(control)) voiceToggle = !voiceToggle;
    }
    settle(control);
    if (poweredDown) {
        pitchSync = loadPending = false;
    } else if (edge && !phase) {
        const bool oldSync = pitchSync;
        pitchSync = voiceToggle;
        if (voiceToggle && !oldSync) loadPending = true;
    }
    if (edge) {
        if (phase) {
            if (!poweredDown && loadPending) {
                voiceCount = 11;   // four Phi1 intervals before the counter reaches 15
                loadPending = false;
            } else if (voiceCount != 15) {
                ++voiceCount;
            }
        } else {
            const bool closed = control.pw3 == 1 && !voiceToggle;
            c.filterAmp = control.codes[4] & ((amplitude & 14) | (closed ? 0 : 1));
        }
    }
    const bool closed = control.pw3 == 1 && !voiceToggle;
    const bool noise = !(((noise3 >> 3) & 1) || closed) && (!voiceToggle || c.voiceAmp == 0);
    // [B] SSI 263A data sheet (page image) p. 3, "Control Bit and Power Down Mode": CTL=1
    // "turns off the excitation sources and analog circuits to reduce power
    // consumption, but maintains the present register settings" — the
    // excitation mute and the kept registers. [F] Keeping the FILTER CHARGE is
    // upstream's model policy; the sheet does not support it (its CTL also
    // turns off the "analog circuits"); [A, reported] CTL high attenuates ~35 dB on real
    // chips and releasing it without a new phone restores the held vowel.
    // Settled by: a capture of a real SSI263's output across a CTL pulse.
    output.voiceDrive = !poweredDown && voiceCount != 15 ? -16384 : 0;
    output.fricDrive = poweredDown ? 0 : noise ? 301 : -301;
}

// ─── Tract: five charge-transfer formant sections + the output stage ────

namespace {

// [D] upstream's reading of the SC-02 prototype schematic, in pF.
const std::array<int, 4> kVoiceCaps{{220, 430, 870, 1800}};
const std::array<int, 4> kFric1Caps{{270, 512, 1068, 2160}};
const std::array<int, 4> kFric2Caps{{270, 530, 1082, 2160}};
const std::array<int, 4> kF1Caps{{160, 330, 660, 1300}};
const std::array<int, 4> kF2Caps{{280, 560, 1120, 2300}};
const std::array<int, 4> kF3Caps{{210, 420, 820, 1640}};
const std::array<int, 4> kF4Caps{{200, 400, 820, 1620}};
const std::array<int, 4> kAmpCaps{{76, 150, 300, 600}};
const std::array<int, 4> kZeroCaps{{0, 0, 0, 0}};

int saturate(std::int64_t v)
{
    return static_cast<int>(v < -8388608 ? -8388608 : v > 8388607 ? 8388607 : v);
}

int divide(std::int64_t numerator, int denominator)
{
    // pF x Q16 plate charge summed before ONE rounding, ties away from zero.
    const std::int64_t rounded = numerator < 0 ? numerator - denominator / 2
                                               : numerator + denominator / 2;
    return saturate(rounded / denominator);
}

int capSum(int mask, const std::array<int, 4>& caps)
{
    int r = 0;
    for (int bit = 0; bit < 4; ++bit)
        if (mask & (1 << bit)) r += caps[bit];
    return r;
}

std::int64_t charge(int mask, int target, const std::array<int, 4>& plates,
                    const std::array<int, 4>& caps)
{
    std::int64_t r = 0;
    for (int bit = 0; bit < 4; ++bit)
        if (mask & (1 << bit)) r += std::int64_t(caps[bit]) * (target - plates[bit]);
    return r;
}

std::int64_t weighted(int mask, const std::array<int, 4>& plates, const std::array<int, 4>& caps)
{
    std::int64_t r = 0;
    for (int bit = 0; bit < 4; ++bit)
        if (mask & (1 << bit)) r += std::int64_t(caps[bit]) * plates[bit];
    return r;
}

void setPlates(std::array<int, 4>& plates, int mask, int target)
{
    for (int bit = 0; bit < 4; ++bit)
        if (mask & (1 << bit)) plates[bit] = target;
}

}  // namespace

bool Ssi263NativeVoice::Codes::operator==(const Codes& o) const
{
    return f1 == o.f1 && f2 == o.f2 && f2q == o.f2q && f3 == o.f3 && f4 == o.f4 &&
           filterAmp == o.filterAmp && voiceAmp == o.voiceAmp && fricAmp == o.fricAmp;
}

void Ssi263NativeVoice::Tract::moveFormant(int index, int mask, int fixedCap,
                                           const std::array<int, 4>& caps,
                                           int denominator, std::int64_t extraCharge)
{
    Formant& f = formants[index];
    const int delta = divide(std::int64_t(fixedCap) * (f.history - f.fixedPlate) +
                             charge(mask, f.history, f.plates, caps) + extraCharge,
                             denominator);
    f.out = saturate(std::int64_t(f.out) - delta);
    f.fixedPlate = f.history;
    setPlates(f.plates, mask, f.history);
}

void Ssi263NativeVoice::Tract::process(const FilterEvent& e)
{
    // With zero initial charge and no drive every voltage stays zero: keep
    // the event history but do no arithmetic until the first excitation.
    if (!hasExcitation) {
        if (e.voiceDrive == 0 && e.fricDrive == 0) {
            applied = e;
            return;
        }
        hasExcitation = true;
    }

    const bool changed = e.phaseEdge || e.phase != applied.phase ||
        !(e.codes == applied.codes) || e.voiceDrive != applied.voiceDrive ||
        e.fricDrive != applied.fricDrive || e.fric1 != applied.fric1 || e.fric2 != applied.fric2;
    if (!changed) {
        if (e.outputOpen) reconstruction = out;
        applied.outputOpen = e.outputOpen;
        return;
    }
    const bool phi0 = e.phaseEdge && !e.phase;
    const bool phi1 = e.phaseEdge && e.phase;
    const int oldF2q = applied.codes.f2q;
    const int oldFric = applied.fricDrive;
    applied = e;

    Formant& f1 = formants[0];
    Formant& f2 = formants[1];
    Formant& f3 = formants[2];
    Formant& f4 = formants[3];
    Formant& f5 = formants[4];
    // Continuously closed precharge/reset paths use the final mask; open
    // plates keep their own voltage across code changes.
    if (!e.phase) {
        voice = 0;
        setPlates(voicePlates, e.codes.voiceAmp, 0);
        f1.fixedPlate = f3.fixedPlate = f5.fixedPlate = 0;
        setPlates(f1.plates, e.codes.f1, 0);
        setPlates(f3.plates, e.codes.f3, 0);
        setPlates(filterPlates, e.codes.filterAmp, f5.out);
    } else {
        fric1 = 0;
        setPlates(fric1Plates, e.codes.fricAmp, 0);
        f2.fixedPlate = f4.fixedPlate = 0;
        setPlates(f2qPlates, e.codes.f2q, 0);
        setPlates(f2.plates, e.codes.f2, 0);
        setPlates(f4.plates, e.codes.f4, 0);
        if (e.fric1) c143Plate = 0;
    }

    // U152/U154, including source edges while either phase stays open.
    if (phi0) {
        const int delta = divide(std::int64_t(3600) * fric2Shape, 3900);
        fric2Source = saturate(std::int64_t(fric2Source) + delta);
        fric2Shape = saturate(std::int64_t(fric2Shape) + divide(std::int64_t(-5700) * delta, 3900));
    } else if (phi1) {
        fric2Shape = saturate(std::int64_t(fric2Shape) +
                              divide(std::int64_t(-3600) * fric2Source, 3900));
    }
    const int edgeDelta = divide(-std::int64_t(capSum(e.codes.fricAmp, kFric2Caps)) *
                                 (e.fricDrive - oldFric), 3900);
    fric2Source = saturate(std::int64_t(fric2Source) + edgeDelta);
    fric2Shape = saturate(std::int64_t(fric2Shape) +
                          divide(std::int64_t(e.phase ? -9300 : -5700) * edgeDelta, 3900));
    c150Delta = e.phase ? edgeDelta : 0;
    c151Delta = e.phase && e.fric2 ? fric2Source - c151Plate : 0;
    if (e.fric2) c151Plate = fric2Source;

    const int oldVoice = voice;
    if (e.phase) {
        voice = saturate(std::int64_t(voice) -
                         divide(charge(e.codes.voiceAmp, e.voiceDrive, voicePlates, kVoiceCaps), 3300));
        setPlates(voicePlates, e.codes.voiceAmp, e.voiceDrive);
        const int value = phi1
            ? divide(std::int64_t(11500) * f1.history + std::int64_t(2700) * (f1.out - voice) -
                     std::int64_t(2700) * voice, 11700)
            : divide(std::int64_t(-5400) * (voice - oldVoice), 11700);
        f1.history = phi1 ? value : saturate(std::int64_t(f1.history) + value);
    } else {
        fric1 = saturate(std::int64_t(fric1) -
                         divide(charge(e.codes.fricAmp, e.fricDrive, fric1Plates, kFric1Caps), 3900));
        setPlates(fric1Plates, e.codes.fricAmp, e.fricDrive);
        const int newMask = (~oldF2q) & e.codes.f2q;
        if (phi0) {
            f2.history = divide(std::int64_t(6800) * f2.history +
                                std::int64_t(4700) * (f2.out - f1.out) +
                                weighted(e.codes.f2q, f2qPlates, kVoiceCaps),
                                7000 + capSum(e.codes.f2q, kVoiceCaps));
        } else if (newMask) {
            const int keep = oldF2q & e.codes.f2q;
            const int denominator = 7000 + capSum(keep, kVoiceCaps);
            f2.history = divide(std::int64_t(denominator) * f2.history +
                                weighted(newMask, f2qPlates, kVoiceCaps),
                                denominator + capSum(newMask, kVoiceCaps));
        }
        if (phi0 || newMask) setPlates(f2qPlates, e.codes.f2q, f2.history);
    }

    const int oldF1 = f1.out;
    if (e.phase) {
        moveFormant(0, e.codes.f1, 250, kF1Caps, 11500);
        const int value = phi1
            ? divide(std::int64_t(4700) * f3.history + std::int64_t(3900) * (f3.out - f2.out) +
                     std::int64_t(2000) * (oldF1 - f1.out), 4900)
            : divide(std::int64_t(-2000) * (f1.out - oldF1), 4900);
        f3.history = phi1 ? value : saturate(std::int64_t(f3.history) + value);
        moveFormant(2, e.codes.f3, 820, kF3Caps, 4700);
        const std::int64_t sideCharge = std::int64_t(-1150) * c150Delta - std::int64_t(3700) * c151Delta;
        const int lastHistory = phi1
            ? divide(std::int64_t(3450) * f5.history + std::int64_t(4700) * (f5.out - f4.out) +
                     sideCharge, 3730)
            : divide(sideCharge, 3730);
        f5.history = phi1 ? lastHistory : saturate(std::int64_t(f5.history) + lastHistory);
        moveFormant(4, 0, 4700, kZeroCaps, 3450);
        const std::int64_t outputCharge = charge(e.codes.filterAmp, f5.out, filterPlates, kAmpCaps);
        if (phi1)
            out = divide(std::int64_t(2700) * out - outputCharge, 2750);
        else
            out = saturate(std::int64_t(out) - divide(outputCharge, 2750));
        setPlates(filterPlates, e.codes.filterAmp, f5.out);
    } else {
        const int c143Delta = e.fric1 ? c143Plate - fric1 : 0;
        moveFormant(1, e.codes.f2, 500, kF2Caps, 6800, std::int64_t(-1000) * c143Delta);
        if (e.fric1) c143Plate = fric1;
        if (phi0)
            f4.history = divide(std::int64_t(4300) * f4.history +
                                std::int64_t(4700) * (f4.out - f3.out), 4500);
        moveFormant(3, e.codes.f4, 1670, kF4Caps, 4300);
    }
    if (e.outputOpen) reconstruction = out;
}

std::int16_t Ssi263NativeVoice::Tract::sample() const
{
    // Floor division keeps upstream's signed Q16-to-PCM rounding (-1 -> -1).
    const int v = reconstruction >= 0 ? reconstruction / 2 : -((-reconstruction + 1) / 2);
    return static_cast<std::int16_t>(v < -32768 ? -32768 : v > 32767 ? 32767 : v);
}

}  // namespace pom2
