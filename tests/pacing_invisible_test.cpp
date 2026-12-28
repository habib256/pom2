// POM2 — GPL-3.0-or-later
//
// pacing_invisible — the host-pacing law stated as the invariant it is
// (owner's ruling, 2026-11-30): "Seen from inside the machine, nothing
// distinguishes a x2 universe from a normal one." The same machine, running
// the same program for the same number of emulated cycles, reaches a
// byte-identical state at ANY host pacing — the speed menu's x2, x4 and x8, slow
// motion, MAX — and produces the same guest-visible output: the bytes its
// printer cards spooled, its serial transmitter sent, its MIDI port sent
// with their cycle stamps. Only an accelerator (machine state) speeds the
// 6502 alone; the two multiply.
//
// How host time is driven. Host pacing reaches the machine through one
// number, the worker's per-tick BASE budget (`setCyclesPerFrame`): x2 is two
// video frames' worth of cycles a tick, 10 % a tenth of one, MAX the
// 1 000 000-cycle work budget. Each twin is ticked deterministically with
// `tickFrame` — the same chunk funnel the threaded worker runs, with no
// wall-clock sleep — at its pacing's budget, then brought to the exact
// target cycle by `runToCycle` (the first instruction boundary at or after
// it). The ticks are cut differently at every pacing; the invariant is that
// the cut does not show. A peripheral that asks the wall clock directly is
// exactly the bug this hunts, so nothing here sleeps.
//
// The walk is DERIVED from the catalog (`kCardTypes`), with session_catalog's
// builder, stimuli and accelerator set-up (SessionCatalogSupport.h): every
// card on a //e and a ][+, a //c PAL's built-ins; the media-less catalog once
// more under an accelerator with the universe at x2, the clocks asserted;
// the printer's handshake with the ImageWriter on the machine's time; the
// keyboard's auto-repeat; a recording made at x1 replayed at x2; and PAUSE,
// under which host time passing changes nothing at all.
//
// Outside-world exceptions — what this walk deliberately does not touch,
// each with its reason: the real calendar date of a clock card (ThunderClock,
// No-Slot Clock — the walk never reads it), a real network or serial peer
// (no transport is attached: the SSC, the Uthernets and FujiNet talk to
// nobody), a host MIDI synthesiser's pitch (no port), the user's hand on a
// joystick or mouse (no input but the scripted key). None is allow-listed:
// a card that diverges fails, named.

#include "SessionCatalogSupport.h"

#include "Ccs7710Card.h"
#include "CentronicsPrinter.h"
#include "HostPacing.h"
#include "ImageWriter.h"
#include "InputEvent.h"
#include "PrinterCard.h"
#include "PrinterCoordinator.h"
#include "PrinterMechanism.h"

#include <cinttypes>

using namespace pom2;
using namespace pom2test::catalog;

namespace {

std::vector<std::string> g_failures;
int g_passed = 0;

void fail(const std::string& entry, const std::string& why)
{
    std::printf("  FAIL %s: %s\n", entry.c_str(), why.c_str());
    g_failures.push_back(entry + ": " + why);
}

// ── Host pacing ─────────────────────────────────────────────────────────
struct Pacing { const char* name; double factor; };   // factor 0: MAX, < 0: adversarial
const Pacing kX1      { "x1", 1.0 };
// Not a speed the menu offers: the host cutting time where it likes. A
// stretch of single-instruction slices, then a budget that changes every
// tick through primes from 1 to 16381 base cycles (the paced clock, and so
// every card's fan-out, changing with it), then the exact landing — the
// direct statement of "independent of where the host cuts time".
const Pacing kAdversarial { "adversarial cuts", -1.0 };
const Pacing kPacings[] = {
    { "x0.5", 0.5 }, { "x2", 2.0 }, { "x4", 4.0 }, { "x8", 8.0 }, { "10 %", 0.1 }, { "MAX", 0.0 }, kAdversarial,
};

int budgetFor(SystemProfile profile, const Pacing& p)
{
    const int frame = profileConfig(profile).defaultCyclesPerFrame;
    if (p.factor == 0.0) return 1'000'000;
    if (p.factor >= 1.0) return static_cast<int>(frame * p.factor);
    return slowSpeedBudget(frame, p.factor);
}

uint64_t cpuCycles(EmulationController& c)
{
    auto st = c.lockState();
    return st.memory().getCycleCounter();
}

// Tick the machine at `budget` base cycles a tick until one more tick could
// pass `target`, then land exactly on it.
void runPaced(EmulationController& c, int budget, uint64_t target, double mulGuess)
{
    c.setCyclesPerFrame(budget);
    c.setMode(EmulationController::Mode::Running);
    uint64_t perTick = static_cast<uint64_t>(static_cast<double>(budget) * mulGuess) + 64;
    for (int guard = 0; guard < 200000; ++guard) {
        const uint64_t now = cpuCycles(c);
        if (now + 2 * perTick + 64 >= target) break;
        c.tickFrame();
        if (c.getMode() != EmulationController::Mode::Running) break;
        perTick = std::max(perTick, cpuCycles(c) - now);
    }
    c.runToCycle(target);
    c.setMode(EmulationController::Mode::Stopped);
}

void runAdversarial(EmulationController& c, uint64_t target, double mulGuess)
{
    static const int kPrimes[] = { 1, 2, 3, 5, 7, 11, 13, 101, 251, 509, 1021, 2053, 4099, 8191, 16381 };
    c.setMode(EmulationController::Mode::Running);
    const uint64_t singles = std::min<uint64_t>(cpuCycles(c) + 20000, target / 3);
    for (int guard = 0; guard < 100000 && cpuCycles(c) < singles; ++guard) {
        c.runToCycle(cpuCycles(c) + 1);   // one instruction (or one bus-master step) a slice
        if (c.getMode() != EmulationController::Mode::Running) break;
    }
    for (int i = 0; i < 100000; ++i) {
        const int budget = kPrimes[(i * 7) % (sizeof kPrimes / sizeof kPrimes[0])];
        const uint64_t now = cpuCycles(c);
        if (now + static_cast<uint64_t>(budget * mulGuess) * 2 + 64 >= target) break;
        c.setCyclesPerFrame(budget);
        c.tickFrame();
        if (c.getMode() != EmulationController::Mode::Running) break;
    }
    c.runToCycle(target);
    c.setMode(EmulationController::Mode::Stopped);
}

// What the guest sent out of the machine, as one comparable string: every
// printer card's spool, the SSC's transmitted count and printer tap, every
// MIDI byte with the CPU cycle its stop bit ended at. Consumes the MIDI log.
std::string guestOutputs(EmulationController& c)
{
    auto st = c.lockState();
    auto& bus = st.memory().slotBus();
    std::string out;
    auto add = [&](const char* tag, int slot, const std::vector<uint8_t>& bytes) {
        out += std::string(tag) + std::to_string(slot) + ":";
        out.append(bytes.begin(), bytes.end());
        out += ";";
    };
    for (int s = 1; s < SlotBus::kSlotCount; ++s) {
        SlotPeripheral* card = bus.peripheral(s);
        if (!card) continue;
        std::vector<uint8_t> b;
        if (auto* g = dynamic_cast<GrapplerCard*>(card)) { g->drainSpoolFrom(0, b); add("grappler", s, b); }
        if (auto* p = dynamic_cast<PrinterCard*>(card))  { p->drainSpoolFrom(0, b); add("printer", s, b); }
        if (auto* x = dynamic_cast<Ccs7710Card*>(card))  { x->drainSpoolFrom(0, b); add("ccs", s, b); }
        if (auto* cp = card->centronicsPrinter())         { cp->drainSpoolFrom(0, b); add("centronics", s, b); }
        if (auto* ssc = dynamic_cast<SuperSerialCard*>(card)) {
            ssc->drainPrinterSpoolFrom(0, b);
            add("ssc-tap", s, b);
            out += "ssc-tx" + std::to_string(ssc->bytesTx()) + ";";
        }
        if (auto* midi = dynamic_cast<PassportMidiCard*>(card)) {
            std::vector<MidiOutByte> m;
            midi->drainMidiOut(m);
            out += "midi" + std::to_string(s) + ":";
            // The bus tick too: it is the stamp the .mid and the live port
            // time by, so a pacing that moved it is a guest-visible change.
            for (const auto& e : m)
                out += std::to_string(e.cycle) + "/" + std::to_string(e.byte) + "/" +
                       std::to_string(e.busTick) + ",";
            out += ";";
        }
    }
    return out;
}

struct Result {
    Blob session;
    std::string outputs;
    std::string error;
};

Result runOne(SystemProfile profile, const Settings& settings, Workspace& ws, const Options& opt,
              const std::string& key, int slot, const Pacing& p, uint64_t target, double mulGuess)
{
    Result r;
    Built built = build(profile, settings, ws, opt, key, slot);
    if (!built.exists) { r.error = "absent"; return r; }
    if (!built.refusal.empty()) { r.error = built.refusal; return r; }
    if (p.factor < 0.0) runAdversarial(*built.machine, target, mulGuess);
    else runPaced(*built.machine, budgetFor(profile, p), target, mulGuess);
    if (cpuCycles(*built.machine) < target) { r.error = "did not reach the target cycle"; return r; }
    if (!captureBytes(*built.machine, r.session, r.error)) return r;
    r.outputs = guestOutputs(*built.machine);
    return r;
}

// One machine at x1, then the same machine at every pacing: byte-identical.
void walkPacings(const std::string& entry, SystemProfile profile, const Settings& settings,
                 Workspace& ws, const Options& opt, const std::string& key, int slot,
                 uint64_t target, double mulGuess, const std::vector<Pacing>& pacings)
{
    const std::string label = entry + " @ " + std::string(profileConfig(profile).displayName);
    const Result ref = runOne(profile, settings, ws, opt, key, slot, kX1, target, mulGuess);
    if (ref.error == "absent") return;
    if (!ref.error.empty()) { fail(label, "x1: " + ref.error); return; }
    bool ok = true;
    for (const Pacing& p : pacings) {
        const Result twin = runOne(profile, settings, ws, opt, key, slot, p, target, mulGuess);
        if (!twin.error.empty()) { fail(label, std::string(p.name) + ": " + twin.error); ok = false; continue; }
        if (twin.session != ref.session) {
            fail(label, std::string("the state at ") + p.name + " differs from x1 after the same " +
                            std::to_string(target) + " cycles (" + differingRecord(ref.session, twin.session) + ")");
            ok = false;
        }
        if (twin.outputs != ref.outputs) {
            fail(label, std::string("what the guest sent out differs at ") + p.name);
            ok = false;
        }
    }
    if (ok) { std::printf("  ok   %s\n", label.c_str()); ++g_passed; }
}

// ── The catalog, at every pacing ────────────────────────────────────────
void catalogWalk(Workspace& ws)
{
    std::puts("every card, every pacing");
    const std::vector<Pacing> all(std::begin(kPacings), std::end(kPacings));
    for (const auto& type : kCardTypes) {
        const std::string key = type.key;
        if (key.empty()) continue;
        for (SystemProfile profile : {SystemProfile::AppleIIePAL, SystemProfile::AppleIIPlus}) {
            const int slot = preferredSlot(key);
            Settings settings = emptyPlan(profile);
            settings.setString(slotCardSettingKey(profileConfig(profile), slot), key);
            SlotConfigurationCoordinator probe;
            if (probe.resolve(settings, profile)[static_cast<std::size_t>(slot)] != key) continue;
            const uint64_t target = 16ull * static_cast<uint64_t>(profileConfig(profile).defaultCyclesPerFrame);
            walkPacings(key, profile, settings, ws, Options{}, key, slot, target, 1.5, all);
        }
    }
    // A //c PAL's built-ins (and its Le Chat Mauve), the fresh-install maps.
    const uint64_t pal = 16ull * static_cast<uint64_t>(profileConfig(SystemProfile::AppleIIcPAL).defaultCyclesPerFrame);
    walkPacings("//c PAL built-ins", SystemProfile::AppleIIcPAL, emptyPlan(SystemProfile::AppleIIcPAL),
                ws, Options{}, {}, 0, pal, 1.5, all);
    for (SystemProfile profile : {SystemProfile::AppleIIePAL, SystemProfile::AppleIIPlus, SystemProfile::AppleIIcPAL}) {
        const uint64_t target = 16ull * static_cast<uint64_t>(profileConfig(profile).defaultCyclesPerFrame);
        walkPacings("default slot map", profile, Settings{}, ws, Options{}, {}, 0, target, 1.5, all);
    }
}

// ── An accelerator inside a x2 universe ────────────────────────────────
// The two multiply: the 6502 runs at (accelerator x pacing) of real time,
// every card's machine clock at the accelerator's — and from inside it is
// still "a CPU N times faster than its peripherals", the same state as the
// accelerated machine at x1 after the same cycles.
void acceleratedWalk(Workspace& ws)
{
    std::puts("accelerator x host pacing");
    const std::vector<Pacing> x2{ { "x2", 2.0 }, { "10 %", 0.1 }, kAdversarial };
    for (const auto& type : kCardTypes) {
        const std::string key = type.key;
        if (key.empty() || takesMedia(key) || key == "transwarp") continue;
        for (SystemProfile profile : {SystemProfile::AppleIIePAL, SystemProfile::AppleIIPlus}) {
            const bool plus = profile == SystemProfile::AppleIIPlus;
            const int slot = preferredSlot(key);
            Settings settings = emptyPlan(profile);
            settings.setString(slotCardSettingKey(profileConfig(profile), slot), key);
            if (plus) settings.setString("slot_1_card", "transwarp");
            SlotConfigurationCoordinator probe;
            if (probe.resolve(settings, profile)[static_cast<std::size_t>(slot)] != key) continue;
            Options opt;
            opt.spacing = 16;
            if (plus) opt.accel = Options::Accel::TransWarp;
            else { opt.zip = 1; opt.accel = Options::Accel::Zip; }
            const uint64_t target = 24ull * 4ull * static_cast<uint64_t>(profileConfig(profile).defaultCyclesPerFrame);
            walkPacings(key + (plus ? " [TransWarp]" : " [Zip Chip]"), profile, settings, ws, opt, key, slot,
                        target, 5.0, x2);
        }
    }
    // The FASTChip //e, every slot fast.
    {
        const auto profile = SystemProfile::AppleIIePAL;
        Settings settings = emptyPlan(profile);
        settings.setString("slot_4_card", "mockingboard");
        Options opt;
        opt.fastSpeed = 20; opt.accel = Options::Accel::Fast; opt.spacing = 16;
        const uint64_t target = 24ull * 4ull * static_cast<uint64_t>(profileConfig(profile).defaultCyclesPerFrame);
        walkPacings("mockingboard [FASTChip //e]", profile, settings, ws, opt, "mockingboard", 4, target, 20.0, x2);
    }

    // The clocks themselves, on a //e with the Zip at 4 MHz and a ][+ with
    // a TransWarp, both inside a x2 universe.
    for (const bool plus : {false, true}) {
        const auto profile = plus ? SystemProfile::AppleIIPlus : SystemProfile::AppleIIePAL;
        Settings settings = emptyPlan(profile);
        settings.setString("slot_4_card", "mockingboard");
        if (plus) settings.setString("slot_1_card", "transwarp");
        Options opt;
        opt.spacing = 16;
        if (plus) opt.accel = Options::Accel::TransWarp;
        else { opt.zip = 1; opt.accel = Options::Accel::Zip; }
        Built built = build(profile, settings, ws, opt, "mockingboard", 4);
        const std::string label = plus ? "clocks: TransWarp in x2" : "clocks: Zip Chip in x2";
        if (!built.exists || !built.refusal.empty()) { fail(label, "not built: " + built.refusal); continue; }
        auto& c = *built.machine;
        const int frame = profileConfig(profile).defaultCyclesPerFrame;
        runPaced(c, 2 * frame, 24ull * 4ull * static_cast<uint64_t>(frame), 5.0);
        const double stock = static_cast<double>(pom2VideoTiming(c.getVideoStandard()).cpuClockHz);
        const double paced = c.emulatedCpuClockHz(), machine = c.machineCpuClockHz();
        double mul = 0.0;
        { auto st = c.lockState(); mul = st.memory().slotBus().cardClockMultiplier(); }
        // In the owner's terms, against REAL time: the 6502 runs at
        // accelerator x universe, everything else — cards, timers, beam,
        // drives, sound, printer — at the universe's x2, and the accelerator
        // is the factor between the two, as at x1.
        const double cpuRate = paced / stock;                  // the 6502 vs real time
        const double restRate = hostPacing(paced, machine);    // everything else vs real time
        const double accel = cpuRate / restRate;               // the 6502 vs its peripherals
        std::printf("  %s: 6502 at x%.2f of real time, everything else at x%.2f of real time "
                    "(the accelerator's x%.2f between them)\n", label.c_str(), cpuRate, restRate, accel);
        if (!(mul > 1.5)) fail(label, "the accelerator is not engaged");
        if (restRate != 2.0) fail(label, "the cards, timers and sound are not at x2 of real time");
        if (std::fabs(cpuRate - 2.0 * mul) > 1e-6 * mul) fail(label, "the 6502 is not at accelerator x universe of real time");
        if (std::fabs(accel - mul) > 1e-6 * mul) fail(label, "the 6502 is not the accelerator's factor faster than its peripherals");
        if (std::fabs(machine / stock - mul) > 1e-6 * mul) fail(label, "the guest's own time base is not the accelerated machine's");
        ++g_passed;
    }
}

// ── The printer: the ImageWriter on the machine's time ─────────────────
// A guest printing through a Grappler+ with the real handshake on (back
// pressure): it strobes a byte whenever the ACK bit says the printer took
// the last one, and counts its polls. The printer's 2 KB buffer fills at bus
// speed, then BUSY holds the ACK until the head — 250 cps of MACHINE time —
// takes the next byte. The poll count, the bytes sent, the paper: identical
// at every pacing.
constexpr uint16_t kCode = 0x0800;
void installPrintLoop(EmulationController& c)
{
    // 0800 SEI CLD
    // 0802 LDA $C090 / AND #1 / BNE send / INC $10 / BNE 0802 / INC $11 / JMP 0802
    // 0812 send: LDA #'X' / STA $C090 / INC $12 / BNE 0802 / INC $13 / JMP 0802
    const uint8_t code[] = {
        0x78, 0xD8,
        0xAD, 0x90, 0xC0, 0x29, 0x01, 0xD0, 0x09, 0xE6, 0x10, 0xD0, 0xF5, 0xE6, 0x11, 0x4C, 0x02, 0x08,
        0xA9, 0x58, 0x8D, 0x90, 0xC0, 0xE6, 0x12, 0xD0, 0xE7, 0xE6, 0x13, 0x4C, 0x02, 0x08,
    };
    auto st = c.lockState();
    for (std::size_t i = 0; i < sizeof code; ++i)
        st.memory().writeRamUnchecked(static_cast<uint16_t>(kCode + i), code[i]);
    for (uint16_t a = 0x10; a < 0x14; ++a) st.memory().writeRamUnchecked(a, 0);
    st.cpu().setProgramCounter(kCode);
}

struct PrintRun {
    Blob session;
    uint64_t printed = 0;
    std::size_t queued = 0;
    std::string error;
};

PrintRun printRun(Workspace& ws, const Pacing& p, uint64_t target, bool pauseCheck)
{
    PrintRun r;
    const auto profile = SystemProfile::AppleIIePAL;
    Settings settings = emptyPlan(profile);
    settings.setString("slot_1_card", "grappler");
    Built built = build(profile, settings, ws, Options{}, "grappler", 1);
    if (!built.exists || !built.refusal.empty()) { r.error = "not built: " + built.refusal; return r; }
    auto& c = *built.machine;
    ImageWriter printer(72, ImageWriter::PaperSize::Letter);
    printer.setSpeed(ImageWriter::Speed::Draft);
    PrinterCoordinator cable;
    cable.attachPrinter(printer, c);
    cable.mechanism()->setBackPressure(true);
    installPrintLoop(c);
    if (p.factor < 0.0) runAdversarial(c, target, 1.5);
    else runPaced(c, budgetFor(profile, p), target, 1.5);
    {
        auto lk = cable.mechanism()->lock();
        r.printed = printer.bytesReceived();
        r.queued = printer.pendingBytes();
    }
    if (!captureBytes(c, r.session, r.error)) return r;
    if (pauseCheck) {
        // PAUSE: the machine stopped, host time passes — the worker's ticks
        // come and go, the UI's pump would run — and nothing moves: no dot
        // printed, no byte taken, no BUSY edge, no RAM touched.
        for (int i = 0; i < 300; ++i) c.tickFrame();
        Blob after;
        std::string error;
        uint64_t printed = 0;
        std::size_t queued = 0;
        {
            auto lk = cable.mechanism()->lock();
            printed = printer.bytesReceived();
            queued = printer.pendingBytes();
        }
        if (!captureBytes(c, after, error) || after != r.session) r.error = "the paused machine changed";
        else if (printed != r.printed || queued != r.queued) r.error = "the printer moved while the machine was paused";
    }
    cable.detachPrinter();
    return r;
}

void printerHandshake(Workspace& ws)
{
    std::puts("printer: BUSY / ACK on the machine's time");
    const uint64_t target = 100ull * static_cast<uint64_t>(profileConfig(SystemProfile::AppleIIePAL).defaultCyclesPerFrame);
    const PrintRun ref = printRun(ws, kX1, target, true);
    if (!ref.error.empty()) { fail("printer x1", ref.error); return; }
    std::printf("  x1: %" PRIu64 " characters printed in 2 s of machine time, %zu still queued\n",
                ref.printed, ref.queued);
    // 250 cps draft (ImageWriter II Owner's Manual): ~500 in 2 s, the 2 KB
    // buffer full behind them — the guest waited for the paper.
    if (ref.printed < 400 || ref.printed > 600) fail("printer x1", "the head is not at 250 cps of machine time");
    if (ref.queued < ImageWriter::kInputBufferBytes) fail("printer x1", "the buffer never filled: BUSY was never held");
    for (const Pacing& p : { Pacing{ "x2", 2.0 }, Pacing{ "x0.5", 0.5 }, Pacing{ "10 %", 0.1 }, Pacing{ "x4", 4.0 }, kAdversarial }) {
        const PrintRun twin = printRun(ws, p, target, false);
        const std::string label = std::string("printer ") + p.name;
        if (!twin.error.empty()) { fail(label, twin.error); continue; }
        if (twin.session != ref.session)
            fail(label, "the guest saw another handshake (" + differingRecord(ref.session, twin.session) + ")");
        if (twin.printed != ref.printed || twin.queued != ref.queued)
            fail(label, "the paper differs: " + std::to_string(twin.printed) + " printed, " +
                            std::to_string(twin.queued) + " queued");
    }
    ++g_passed;
}

void printerAckInterrupt(Workspace& ws)
{
    const auto profile = SystemProfile::AppleIIePAL;
    Settings settings = emptyPlan(profile);
    settings.setString("slot_1_card", "grappler");
    const auto run = [&](int budget) {
        Built built = build(profile, settings, ws, Options{}, "grappler", 1);
        if (!built.exists || !built.refusal.empty()) return -1;
        auto& c = *built.machine;
        ImageWriter printer(72, ImageWriter::PaperSize::Letter);
        printer.setSpeed(ImageWriter::Speed::Draft);
        PrinterCoordinator cable;
        cable.attachPrinter(printer, c);
        cable.mechanism()->setBackPressure(true);
        {
            auto st = c.lockState();
            // Fill the buffer to capacity so one guest strobe raises BUSY
            // inside the first slice. The guest enables IRQs and counts
            // loop iterations without reading the printer's status.
            const std::vector<uint8_t> full(ImageWriter::kInputBufferBytes, 'X');
            cable.mechanism()->queueHostBytes(st.memory(), full.data(), full.size());
            const uint8_t program[] = {
                0xA2, 0x00, 0xA9, 'X', 0x8D, 0x90, 0xC0, 0x8D, 0x95, 0xC0,
                0x58, 0xE8, 0x4C, 0x0B, 0x08, // CLI; loop: INX; JMP loop
            };
            const uint8_t handler[] = {
                0x86, 0x10, 0xE6, 0x11, 0x4C, 0x24, 0x08, // STX $10; INC $11; JMP $0824
            };
            const uint8_t vector[] = {0x20, 0x08};
            if (!st.memory().loadRomBytes(vector, sizeof vector, 0xFFFE)) return -1;
            for (std::size_t i = 0; i < sizeof program; ++i)
                st.memory().writeRamUnchecked(static_cast<uint16_t>(kCode + i), program[i]);
            for (std::size_t i = 0; i < sizeof handler; ++i)
                st.memory().writeRamUnchecked(static_cast<uint16_t>(0x0820 + i), handler[i]);
            st.memory().writeRamUnchecked(0x10, 0);
            st.memory().writeRamUnchecked(0x11, 0);
            st.cpu().setProgramCounter(kCode);
        }
        runPaced(c, budget, 6000, 1.0);
        auto st = c.lockState();
        return st.memory().peekMainRam(0x11) == 1 ? st.memory().peekMainRam(0x10) : -1;
    };
    const int reference = run(1);
    const int normal = run(budgetFor(profile, kX1));
    if (reference < 0 || normal < 0) fail("printer ACK IRQ", "the handler did not run once");
    else if (normal != reference) fail("printer ACK IRQ", "the handler ran at a different cycle");
    else ++g_passed;
}

// ── The keyboard's auto-repeat ─────────────────────────────────────────
// A key held from the start; the guest counts strobes ($C000 / $C010). The
// //e repeats on the third 16-frame edge after the press, then every 4
// frames; the //c on the fourth; a ][+ never (Keyboard.h § Auto-repeat).
// Identical at every pacing, and a recording made at x1 replays at x2.
void installKeyLoop(EmulationController& c)
{
    // 0800 SEI CLD / 0802 LDA $C000 / BPL 0802 / INC $10 / LDA $C010 / JMP 0802
    const uint8_t code[] = { 0x78, 0xD8, 0xAD, 0x00, 0xC0, 0x10, 0xFB, 0xE6, 0x10,
                             0xAD, 0x10, 0xC0, 0x4C, 0x02, 0x08 };
    auto st = c.lockState();
    for (std::size_t i = 0; i < sizeof code; ++i)
        st.memory().writeRamUnchecked(static_cast<uint16_t>(kCode + i), code[i]);
    st.memory().writeRamUnchecked(0x10, 0);
    st.cpu().setProgramCounter(kCode);
}

struct KeyRun { Blob session; int strobes = 0; uint64_t beamAtPress = 0; std::string error; };

KeyRun keyRun(Workspace& ws, SystemProfile profile, const Pacing& p, uint64_t target,
              std::vector<TimedInput>* record, std::vector<TimedInput>* playback)
{
    KeyRun r;
    Built built = build(profile, emptyPlan(profile), ws, Options{}, {}, 0);
    if (!built.exists || !built.refusal.empty()) { r.error = "not built"; return r; }
    auto& c = *built.machine;
    installKeyLoop(c);
    std::string error;
    {
        auto st = c.lockState();
        r.beamAtPress = st.memory().videoNow();
        if (record && !c.beginInputRecordingLocked(error)) { r.error = "recording: " + error; return r; }
        if (playback && !c.beginInputPlaybackLocked(*playback, error)) { r.error = "playback: " + error; return r; }
    }
    if (!playback) {
        // 'A' goes down and stays down (a recording takes them through its
        // tap, applied at the next slice boundary).
        c.memory().setKeyHeld(static_cast<uint16_t>('A'), true);
        c.memory().queueKey('A');
    }
    if (p.factor < 0.0) runAdversarial(c, target, 1.5);
    else runPaced(c, budgetFor(profile, p), target, 1.5);
    if (record) {
        { auto st = c.lockState(); c.endInputJournalLocked("the test's end"); }
        std::string why;
        *record = c.takeInputRecording(why);
    }
    if (!captureBytes(c, r.session, r.error)) return r;
    auto st = c.lockState();
    r.strobes = st.memory().peekMainRam(0x10);
    return r;
}

void keyboardRepeat(Workspace& ws)
{
    std::puts("keyboard: auto-repeat on the machine's time");
    for (SystemProfile profile : {SystemProfile::AppleIIe, SystemProfile::AppleIIePAL,
                                  SystemProfile::AppleIIPlus, SystemProfile::AppleIIcPAL}) {
        const auto& cfg = profileConfig(profile);
        const std::string label = std::string("keyboard @ ") + std::string(cfg.displayName);
        const uint64_t frame = static_cast<uint64_t>(cfg.defaultCyclesPerFrame);
        const uint64_t target = 150 * frame;                      // 2.5 s NTSC, 3 s PAL
        const KeyRun ref = keyRun(ws, profile, kX1, target, nullptr, nullptr);
        if (!ref.error.empty()) { fail(label, ref.error); continue; }
        // What Keyboard.h's model gives: the press stamped at the first
        // slice (~ the beam at the start), the first repeat on edge N of the
        // 16-frame clock, then one every 4 frames, up to the target.
        int expected = 1;
        const int edges = !cfg.iieMode ? 0 : (profile == SystemProfile::AppleIIcPAL ? 4 : 3);
        if (edges > 0) {
            const uint64_t edge = 16 * frame;
            const uint64_t first = (ref.beamAtPress / edge + 1) * edge + static_cast<uint64_t>(edges - 1) * edge;
            if (target > first) expected += 1 + static_cast<int>((target - first) / (4 * frame));
        }
        std::printf("  %s: %d strobe(s) in %" PRIu64 " frames (model: %d)\n", label.c_str(),
                    ref.strobes, target / frame, expected);
        if (std::abs(ref.strobes - expected) > 1) fail(label, "the repeat does not follow the encoder's timing");
        if (!cfg.iieMode && ref.strobes != 1) fail(label, "a ][+ has no auto-repeat (the REPT key)");
        for (const Pacing& p : { Pacing{ "x2", 2.0 }, Pacing{ "10 %", 0.1 }, Pacing{ "x4", 4.0 }, kAdversarial }) {
            const KeyRun twin = keyRun(ws, profile, p, target, nullptr, nullptr);
            if (!twin.error.empty()) { fail(label, std::string(p.name) + ": " + twin.error); continue; }
            if (twin.strobes != ref.strobes || twin.session != ref.session)
                fail(label, std::string("the guest saw another repeat at ") + p.name + " (" +
                                std::to_string(twin.strobes) + " strobes)");
        }
        // A recording of the held key made at x1, played back at x2.
        if (cfg.iieMode) {
            std::vector<TimedInput> recorded;
            const KeyRun rec = keyRun(ws, profile, kX1, target, &recorded, nullptr);
            if (!rec.error.empty()) { fail(label, "record: " + rec.error); continue; }
            const KeyRun play = keyRun(ws, profile, Pacing{ "x2", 2.0 }, target, nullptr, &recorded);
            if (!play.error.empty()) { fail(label, "replay: " + play.error); continue; }
            if (play.session != rec.session)
                fail(label, "a recording made at x1 replays differently at x2 (" +
                                differingRecord(rec.session, play.session) + ")");
        }
        ++g_passed;
    }
}

}  // namespace

int main()
{
    std::printf("pacing_invisible: media written by default = %s\n",
                mediaWritableByDefault() ? "yes" : "no (protected)");
    Workspace ws;
    catalogWalk(ws);
    acceleratedWalk(ws);
    printerHandshake(ws);
    printerAckInterrupt(ws);
    keyboardRepeat(ws);
    std::printf("pacing_invisible: %d passed, %zu failed\n", g_passed, g_failures.size());
    if (!g_failures.empty()) {
        std::puts("FAILURES:");
        for (const auto& f : g_failures) std::printf("  %s\n", f.c_str());
        return 1;
    }
    return 0;
}
