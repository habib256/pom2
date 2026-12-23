// POM2 — GPL-3.0-or-later
//
// session_catalog — the ratchet behind the owner's ruling of 2026-11-29: a
// session can be saved with ANY card in the slots of a ][, a ][+ or a //e
// (and with whatever a //c holds), it rebuilds the right machine, and it
// keeps only what the cards need.
//
// The walk is DERIVED, not listed: every key of the slot catalog
// (`kCardTypes`, SlotCardCatalog.h) on every profile of `allProfiles()`.
// A card added to the catalog tomorrow is walked with no edit here. Each
// machine is built the way the application builds it — the profile's slot
// plan through `SlotConfigurationCoordinator::resolve` (the single-instance
// policy, the //c built-ins, the cards a profile drops), every card through
// `SlotCardFactory::create` with its configuration from the settings, the
// media restored by `StorageCoordinator::restoreMediaFromSettings` inside
// `buildResolvedPlan`, the clocks fanned out by the same call. Then: run a
// few frames, capture, encode, decode, rebuild into a FRESH machine of a
// different profile, recapture — byte-identical — and run the original and
// the restored machine side by side; they must stay byte-identical.
//
// The only tolerated outcome besides success: the catalog itself says the
// card cannot exist on that profile (resolve() drops it — the Videoterm on a
// //e, the VidHD off a //e, every slot card on a //c), or a ROM-gated card
// has no dump in the "no dumps" pass (the factory never plugs one). A
// capture or a load that refuses FAILS, naming the key and the refusal; so
// does a key the factory cannot build and a key never exercised anywhere.
//
// ROMs: a ResourceLocator hands the factory the real dump when roms/ has it
// and a deterministic pattern otherwise, so nothing is ever skipped; a
// second pass gives it nothing, which is how a user without the dumps
// builds the Disk II, the SmartPort card, the Grappler+, the SSC, the CCS
// 7710, the DAN ][ and the TransWarp.
//
// Media are synthetic, in a temporary folder; nothing tracked is opened.
// ctest runs it under the suite's protected media default, like every test.
// The media-carrying cards are then walked under BOTH policies in this one
// process — the product's writable default through the test seam
// `ScopedMediaWriteDefault` (MediaWritePolicy.h), safe because the only
// media mounted are the walk's own — each with every bay's write-back opt-in
// at that default and flipped away from it (the Liron bug of 2026-11-29 was
// exactly that difference).
//
// Accelerators (2026-11-30): the ThunderClock+ with its TP interrupt armed
// under each of them, and every media-less card once more on an accelerated
// //e (Zip Chip) and ][+ (TransWarp), the capture asserted to be taken fast.
// That pass found a session restored with its cards on the stock clock until
// the first chunk, and the slot-bus dividers' carries left out of the file.
// Each of those cards is then saved fast and loaded IN PLACE into the same
// machine running slow, and the other way round: the load put the cards on
// the running machine's clock until 2026-11-30 (inPlaceWalk); host pacing and
// a refused load's clock are checked by inPlacePacingAndRefusal.

#include "SessionCatalogSupport.h"
#include "EchoPlusCard.h"
#include "PhasorCard.h"

using namespace pom2;
using namespace pom2test::catalog;


namespace {

constexpr int kFramesBefore = 4;   // the machine runs before the capture
constexpr int kFramesAfter  = 4;   // and both machines after the load

std::vector<std::string> g_failures;
int g_passed = 0, g_absent = 0;

void fail(const std::string& entry, const std::string& why)
{
    std::printf("  FAIL %s: %s\n", entry.c_str(), why.c_str());
    g_failures.push_back(entry + ": " + why);
}

// What a card is configured as, beyond its bytes: the catalog key the live
// bus reads back, and the configuration a session does not otherwise show.
std::string topology(EmulationController& c)
{
    auto st = c.lockState();
    auto& bus = st.memory().slotBus();
    const auto live = SlotConfigurationCoordinator{}.captureLive(bus);
    std::string out;
    for (int s = 0; s <= 7; ++s) {
        auto* card = bus.peripheral(s);
        out += std::to_string(s) + "=" + (s ? live.keys[static_cast<std::size_t>(s)] : std::string(card ? card->name() : ""));
        if (auto* mb = dynamic_cast<MockingboardCard*>(card)) out += mb->isMockingboard4c() ? "/4c" : "";
        if (auto* rgb = dynamic_cast<LeChatMauveCard*>(card))
            out += "/" + std::string(LeChatMauveCard::variantKey(rgb->variant())) + "/" +
                   std::to_string(rgb->video7TextColour());
        if (auto* aw = dynamic_cast<MouseCardAppleWin*>(card)) out += "/" + std::to_string(aw->vblCycles());
        out += ";";
    }
    return out;
}

SystemProfile otherProfile(SystemProfile p)
{
    const auto& all = allProfiles();
    for (std::size_t i = 0; i < all.size(); ++i)
        if (all[i] == p) return all[(i + 4) % all.size()];
    return SystemProfile::AppleIIPlus;
}

enum class Outcome { Pass, Absent, Fail };

Outcome walk(const std::string& entry, SystemProfile profile, const Settings& settings, Workspace& ws,
             const Options& opt, const std::string& wantKey = {}, int wantSlot = 0)
{
    const std::string label = entry + " @ " + std::string(profileConfig(profile).displayName);
    Built built = build(profile, settings, ws, opt, wantKey, wantSlot);
    if (!built.exists) {
        std::printf("  n/a  %s (the catalog has no such card on this machine)\n", label.c_str());
        ++g_absent;
        return Outcome::Absent;
    }
    if (!built.refusal.empty()) {
        if (!opt.roms) {
            std::printf("  n/a  %s (%s)\n", label.c_str(), built.refusal.c_str());
            ++g_absent;
            return Outcome::Absent;
        }
        fail(label, built.refusal);
        return Outcome::Fail;
    }
    auto& original = *built.machine;
    run(original, kFramesBefore);
    // The Porte Parole is the card whose PAL record its own loader refused
    // (2026-11-30): it must be caught mid-word, its MEA8000 running, or the
    // walk proves nothing about its resonators and interpolation.
    {
        auto st = original.lockState();
        for (int s = 1; s <= 7; ++s)
            if (auto* pp = dynamic_cast<PorteParoleCard*>(st.memory().slotBus().peripheral(s))) {
                const auto chip = pp->chipSnapshot().state();
                if (chip != Mea8000::State::Started && chip != Mea8000::State::Slowing) {
                    fail(label, "the Porte Parole is not speaking at the capture (stimulus did not start it)");
                    return Outcome::Fail;
                }
            }
        // The ThunderClock+ with its periodic interrupt armed: a TP period
        // and phase are in the record only while TP runs.
        for (int s = 1; s <= 7; ++s)
            if (auto* clk = dynamic_cast<ClockCard*>(st.memory().slotBus().peripheral(s)))
                if (!clk->interruptsEnabled() || clk->tpRateHz() != 64) {
                    fail(label, "the clock's TP interrupt is not armed at the capture");
                    return Outcome::Fail;
                }
        for (int s = 1; s <= 7; ++s)
            if (auto* midi = dynamic_cast<PassportMidiCard*>(st.memory().slotBus().peripheral(s)))
                if (!midi->acia().shifting()) {
                    fail(label, "the Passport's 6850 is not shifting a character out at the capture");
                    return Outcome::Fail;
                }
        // An accelerated walk is only one if the cards were last told a
        // fast clock: the accelerator's set-up must have kept it out of its
        // slow-down windows.
        const double stock = static_cast<double>(pom2VideoTiming(original.getVideoStandard()).cpuClockHz);
        if (opt.mustAccelerate && !(original.machineCpuClockHz() > 1.5 * stock)) {
            fail(label, "the machine is not accelerated at the capture (" +
                            std::to_string(original.machineCpuClockHz()) + " Hz)");
            return Outcome::Fail;
        }
    }

    std::string error;
    Blob saved;
    if (!captureBytes(original, saved, error)) { fail(label, "capture refused: " + error); return Outcome::Fail; }
    SessionArchive archive;
    if (!decodeSessionArchive(saved, archive, error)) { fail(label, "decode: " + error); return Outcome::Fail; }

    auto restored = bareMachine(otherProfile(profile));
    if (!reconstructSession(*restored, archive, error)) { fail(label, "load refused: " + error); return Outcome::Fail; }
    Blob again;
    if (!captureBytes(*restored, again, error)) { fail(label, "recapture refused: " + error); return Outcome::Fail; }
    if (again != saved) {
        fail(label, "the restored machine recaptures differently (" + differingRecord(saved, again) + ")");
        return Outcome::Fail;
    }
    if (topology(original) != topology(*restored)) {
        fail(label, "rebuilt as another configuration: " + topology(original) + " vs " + topology(*restored));
        return Outcome::Fail;
    }
    run(original, kFramesAfter);
    run(*restored, kFramesAfter);
    Blob a, b;
    if (!captureBytes(original, a, error) || !captureBytes(*restored, b, error)) {
        fail(label, "capture after running refused: " + error);
        return Outcome::Fail;
    }
    if (a != b) {
        fail(label, "original and restored diverge after " + std::to_string(kFramesAfter) +
                        " frames (" + differingRecord(a, b) + ")");
        return Outcome::Fail;
    }
    std::printf("  ok   %s (%zu bytes)\n", label.c_str(), saved.size());
    ++g_passed;
    return Outcome::Pass;
}



// A session saved at one clock — the accelerator fast or slow — loaded IN
// PLACE into the machine that saved it, once that machine runs at the other
// (2026-11-30). The cards must take their records on the SAVED clock: the
// recapture is the saved file, byte for byte, the load really was in place,
// and the machine then runs on in step with one rebuilt from the same file.
Outcome inPlaceWalk(const std::string& entry, SystemProfile profile, const Settings& settings, Workspace& ws,
                    const Options& opt, const std::string& wantKey, int wantSlot, bool savedFast)
{
    const std::string label = entry + " @ " + std::string(profileConfig(profile).displayName);
    Built built = build(profile, settings, ws, opt, wantKey, wantSlot);
    if (!built.exists || !built.refusal.empty()) return Outcome::Absent;   // walk() reported it
    auto& c = *built.machine;
    run(c, kFramesBefore);
    if (!savedFast) { setAccelerated(c, opt.accel, false); run(c, 1); }
    const double savedHz = c.machineCpuClockHz();
    std::string error;
    Blob saved;
    if (!captureBytes(c, saved, error)) { fail(label, "capture refused: " + error); return Outcome::Fail; }
    setAccelerated(c, opt.accel, !savedFast);
    run(c, 1);
    const double stock = static_cast<double>(pom2VideoTiming(c.getVideoStandard()).cpuClockHz);
    // The Zip Chip slows for 52 ms after a slot access, and the SoftCard's
    // guest made one on the frame's last instructions: past the window, then.
    for (int i = 0; i < 8 && !savedFast && c.machineCpuClockHz() <= 1.5 * stock; ++i) run(c, 1);
    if ((savedHz > 1.5 * stock) != savedFast || (c.machineCpuClockHz() > 1.5 * stock) == savedFast) {
        fail(label, "the accelerator did not change speed (" + std::to_string(savedHz) + " Hz, then " +
                        std::to_string(c.machineCpuClockHz()) + " Hz)");
        return Outcome::Fail;
    }
    const int base = c.getBaseCyclesPerFrame();
    {
        // The guest touched $C02x — the SoftCard's Z80, running whatever the
        // RAM holds once it has the bus, reaches the Apple's I/O page: POM2
        // then holds a cassette recording, which a load refuses to discard
        // ("eject/clear the outgoing cassette"), in place and rebuilt alike.
        // Cleared here as the user is told to.
        auto st = c.lockState();
        if (!c.cassette().sessionReplaceable()) c.cassette().clearRecordedTape();
    }
    SessionArchive archive;
    if (!decodeSessionArchive(saved, archive, error)) { fail(label, "decode: " + error); return Outcome::Fail; }
    if (!reconstructSession(c, archive, error)) { fail(label, "in-place load refused: " + error); return Outcome::Fail; }
    if (c.lastSessionLoadPath() != EmulationController::SessionLoadPath::InPlace) {
        fail(label, "the load rebuilt the machine instead of loading in place");
        return Outcome::Fail;
    }
    if (c.machineCpuClockHz() != savedHz || c.getBaseCyclesPerFrame() != base) {
        fail(label, "the machine is not on the saved clock with the host's pacing after the load");
        return Outcome::Fail;
    }
    Blob again;
    if (!captureBytes(c, again, error)) { fail(label, "recapture refused: " + error); return Outcome::Fail; }
    if (again != saved) {
        fail(label, "the machine loaded in place recaptures differently (" + differingRecord(saved, again) + ")");
        return Outcome::Fail;
    }
    auto rebuilt = bareMachine(otherProfile(profile));
    if (!reconstructSession(*rebuilt, archive, error)) { fail(label, "rebuild refused: " + error); return Outcome::Fail; }
    run(c, kFramesAfter);
    run(*rebuilt, kFramesAfter);
    Blob a, b;
    if (!captureBytes(c, a, error) || !captureBytes(*rebuilt, b, error)) {
        fail(label, "capture after running refused: " + error);
        return Outcome::Fail;
    }
    if (a != b) {
        fail(label, "loaded in place and rebuilt diverge after " + std::to_string(kFramesAfter) +
                        " frames (" + differingRecord(a, b) + ")");
        return Outcome::Fail;
    }
    std::printf("  ok   %s\n", label.c_str());
    ++g_passed;
    return Outcome::Pass;
}

// The host's pacing is the user's, not the session's (2026-11-30). On a
// machine holding every speech chip — the Porte Parole's MEA8000, the SSI263s
// of a Sound II, an Echo and a Phasor, the Echo+'s TMS5220 — whose time bases
// count the machine's clock and never the menu's: the speed menu x2, slow
// motion 50 % and 0.1 % and MAX survive an in-place load, the recapture is the
// saved file byte for byte at every pacing, and the cards end on the saved
// accelerator. A load that REBUILDS the machine keeps the pacing too, as the
// factor of a frame it is: x2 on an NTSC machine is x2 of the PAL session's
// frame. A recording or a playback of host input running at the load ends
// there, and the load is exact. And a refused load — a malformed BUSCLOCK,
// refused by both paths — leaves the machine as it was, its clock included.
double cardClockMultiplier(EmulationController& c)
{
    auto st = c.lockState();
    return st.memory().slotBus().cardClockMultiplier();
}

void inPlacePacingAndRefusal(Workspace& ws)
{
    std::puts("in place: host pacing kept, input journal ended, refusal leaves the clock");
    const auto profile = SystemProfile::AppleIIePAL;
    Settings settings = emptyPlan(profile);
    settings.setString("slot_2_card", "mockingboard_c");
    settings.setString("slot_4_card", "porteparole");
    settings.setString("slot_5_card", "echoplus_tms");
    settings.setString("slot_6_card", "echoplus");
    settings.setString("slot_7_card", "phasor");
    Options opt;
    opt.zip = 1; opt.accel = Options::Accel::Zip; opt.spacing = 16;
    Built built = build(profile, settings, ws, opt, "porteparole", 4);
    if (!built.exists || !built.refusal.empty()) { fail("in place pacing", "not built: " + built.refusal); return; }
    auto& c = *built.machine;
    run(c, kFramesBefore);
    std::string error;
    Blob saved;
    if (!captureBytes(c, saved, error)) { fail("in place pacing", "capture refused: " + error); return; }
    SessionArchive archive;
    if (!decodeSessionArchive(saved, archive, error)) { fail("in place pacing", "decode: " + error); return; }
    // Pre-portability sessions saved the live PCM cursor in each SSI record.
    // Seed distinct legacy offsets, retaining every guest-visible byte.
    auto legacy = archive;
    for (int slot : {2, 6, 7}) {
        auto& state = legacy.slots[slot].state;
        for (int chip = 1; chip <= (slot == 7 ? 2 : 1); ++chip) {
            const size_t start = state.size() - chip * Ssi263::kSnapshotBytes;
            state[start + 18] = uint8_t(7 * slot + chip);
            state[start + 29] = 0x3f;   // little-endian float 0.5
        }
    }
    for (unsigned rate : {44100u, 48000u}) {
        auto& bus = c.memory().slotBus();
        static_cast<MockingboardCard*>(bus.peripheral(2))->setSampleRate(rate);
        static_cast<EchoPlusCard*>(bus.peripheral(6))->setSampleRate(rate);
        static_cast<PhasorCard*>(bus.peripheral(7))->setSampleRate(rate);
        for (int slot : {2, 6, 7}) {
            const auto& state = legacy.slots[slot].state;
            bus.peripheral(slot)->loadSnapshotState(state.data(), state.size());
        }
        Blob fromLive;
        if (!captureBytes(c, fromLive, error) || fromLive != saved)
            fail("SSI session", "capture leaked live PCM cursor at " + std::to_string(rate));
        for (const auto* input : {&legacy, &archive}) {
            Blob again;
            if (!reconstructSession(c, *input, error) || !captureBytes(c, again, error) || again != saved)
                fail("SSI session", "round trip at " + std::to_string(rate) + " Hz: " + error);
            for (int slot : {2, 6, 7}) {
                Blob raw;
                bus.peripheral(slot)->appendSnapshotState(raw);
                if (raw != archive.slots[slot].state) fail("SSI session", "legacy cursor remained live");
            }
        }
    }
    // Where a rate change left a phoneme is in no card record: the SSIPACE
    // section carries it, and a malformed one refuses the whole session.
    {
        auto& bus = c.memory().slotBus();
        Blob sound, phasor, before;
        putReplayPacing(sound, "MBA", {0, 5000, 904, 4, 1024});
        putReplayPacing(phasor, "PHA", {1, 0, 0, 0, 1, 0, 9216, 1024, 8, 1024});
        bus.peripheral(2)->loadReplayPacing(sound.data(), sound.size());
        bus.peripheral(7)->loadReplayPacing(phasor.data(), phasor.size());
        SessionArchive paced;
        if (!captureBytes(c, before, error) || !decodeSessionArchive(before, paced, error))
            fail("SSI pacing", "capture: " + error);
        const std::string name = "SSIPACE";
        const auto at = std::search(paced.core.begin(), paced.core.end(), name.begin(), name.end());
        if (at == paced.core.end()) { fail("SSI pacing", "no SSIPACE section"); return; }
        Blob again, entry;
        if (!reconstructSession(c, paced, error) || !captureBytes(c, again, error) || again != before)
            fail("SSI pacing", "round trip: " + error);
        c.memory().slotBus().peripheral(7)->appendReplayPacing(entry);
        if (entry != phasor) fail("SSI pacing", "the Phasor lost its anchors");
        // name 8, length 4, version, count, slot, length, tag 4, then the words
        const auto words = static_cast<std::size_t>(at - paced.core.begin()) + 8 + 4 + 4 + 4;
        auto forged = paced;
        for (int i = 0; i < 8; ++i) forged.core[words + 4 * 8 + std::size_t(i)] = 0;   // a slot of 0 ticks
        if (reconstructSession(c, forged, error) || error.find("SSIPACE") == std::string::npos)
            fail("SSI pacing", "a zero divisor was accepted: " + error);
        if (!reconstructSession(c, archive, error)) fail("SSI pacing", "back: " + error);
    }
    const double multiplier = sessionClockMultiplier(archive);
    if (!(multiplier > 1.5)) { fail("in place pacing", "the session states no accelerator"); return; }
    const int frame = profileConfig(profile).defaultCyclesPerFrame;
    for (const int base : {2 * frame, frame / 2, frame / 1000, 1'000'000}) {   // x2, 50 %, 0.1 %, MAX
        const std::string at = "budget " + std::to_string(base) + ": ";
        c.setCyclesPerFrame(base);
        setAccelerated(c, opt.accel, false);
        run(c, 1);
        if (!reconstructSession(c, archive, error) ||
            c.lastSessionLoadPath() != EmulationController::SessionLoadPath::InPlace) {
            fail("in place pacing", at + "not loaded in place: " + error);
            continue;
        }
        if (c.getBaseCyclesPerFrame() != base) fail("in place pacing", at + "the load changed the host's pacing");
        if (c.machineCpuClockHz() != c.machineClockHzAt(multiplier) || cardClockMultiplier(c) != multiplier)
            fail("in place pacing", at + "the cards are not on the saved accelerator");
        Blob again;
        if (!captureBytes(c, again, error) || again != saved)
            fail("in place pacing", at + "the recapture differs (" + differingRecord(saved, again) + ")");
    }
    c.setCyclesPerFrame(frame);

    // A rebuilt load keeps the pacing as a factor of the frame (NTSC -> PAL).
    for (const double factor : {2.0, 0.5, 0.001, 0.0}) {          // 0: MAX
        const int ntscFrame = profileConfig(SystemProfile::AppleIIe).defaultCyclesPerFrame;
        const int ntscBase = factor > 0.0 ? slowSpeedBudget(ntscFrame, factor) : 1'000'000;
        const int want = factor > 0.0 ? slowSpeedBudget(frame, factor) : 1'000'000;
        auto other = bareMachine(SystemProfile::AppleIIe);
        other->setCyclesPerFrame(ntscBase);
        if (!reconstructSession(*other, archive, error) ||
            other->lastSessionLoadPath() != EmulationController::SessionLoadPath::Rebuilt) {
            fail("rebuilt pacing", "not rebuilt: " + error);
            continue;
        }
        if (other->getBaseCyclesPerFrame() != want)
            fail("rebuilt pacing", "budget " + std::to_string(ntscBase) + " came back as " +
                                       std::to_string(other->getBaseCyclesPerFrame()) + ", not " + std::to_string(want));
    }

    // A recording of host input ends at an in-place load, the load exact.
    {
        auto st = c.lockState();
        if (!c.beginInputRecordingLocked(error)) { fail("in place journal", "recording refused: " + error); return; }
    }
    setAccelerated(c, opt.accel, false);
    run(c, 1);
    Blob again;
    if (!reconstructSession(c, archive, error) || !captureBytes(c, again, error) || again != saved ||
        c.inputJournalMode() != EmulationController::InputJournalMode::Off || !c.inputRecordingEndedWaiting())
        fail("in place journal", "a recording running at the load: " + error);
    std::string why;
    const auto recorded = c.takeInputRecording(why);
    for (std::size_t i = 1; i < recorded.size(); ++i)
        if (recorded[i].cycle < recorded[i - 1].cycle) { fail("in place journal", "the recording went back in time"); break; }
    if (recorded.empty() || recorded.back().event.kind != pom2::InputEvent::Kind::End)
        fail("in place journal", "the recording has no end");
    // A playback ends there too: record from a session, stand on it again,
    // play, then load the accelerated session in place.
    Blob start;
    if (!captureBytes(c, start, error)) { fail("in place journal", "capture: " + error); return; }
    {
        auto st = c.lockState();
        if (!c.beginInputRecordingLocked(error)) { fail("in place journal", "second recording refused: " + error); return; }
    }
    run(c, 2);
    auto entries = c.takeInputRecording(why);
    SessionArchive startArchive;
    if (!decodeSessionArchive(start, startArchive, error) || !reconstructSession(c, startArchive, error)) {
        fail("in place journal", "back to the recording's start: " + error); return;
    }
    {
        auto st = c.lockState();
        if (!c.beginInputPlaybackLocked(std::move(entries), error)) { fail("in place journal", "playback refused: " + error); return; }
    }
    run(c, 1);
    if (c.inputJournalMode() != EmulationController::InputJournalMode::Playing) {
        fail("in place journal", "the playback did not run"); return;
    }
    if (!reconstructSession(c, archive, error) || c.lastSessionLoadPath() != EmulationController::SessionLoadPath::InPlace ||
        c.inputJournalMode() != EmulationController::InputJournalMode::Off)
        fail("in place journal", "a playback running at the load did not end: " + error);
    if (c.machineCpuClockHz() != c.machineClockHzAt(multiplier))
        fail("in place journal", "loaded during a playback, the cards are not on the saved accelerator");
    if (!captureBytes(c, again, error) || again != saved)
        fail("in place journal", "loaded during a playback, the recapture differs (" + differingRecord(saved, again) + ")");

    // A refused load: the multiplier made a NaN, or one no accelerator has
    // (1e-310 stopped the beam for good). Both paths read the section before
    // anything is replaced.
    setAccelerated(c, opt.accel, false);
    run(c, 1);
    auto forged = archive;
    const std::string name = "BUSCLOCK";
    auto& core = forged.core;
    const auto atName = std::search(core.begin(), core.end(), name.begin(), name.end());
    if (atName == core.end()) { fail("in place refusal", "no BUSCLOCK section in an accelerated session"); return; }
    const std::size_t payload = static_cast<std::size_t>(atName - core.begin()) + 8 + 4;
    const auto forge = [&](double value) {
        uint64_t bits = 0;
        std::memcpy(&bits, &value, sizeof bits);
        for (int i = 0; i < 8; ++i) core[payload + std::size_t(i)] = uint8_t(bits >> (8 * i));
    };
    forge(0.2);   // the FASTChip's slowest
    if (sessionClockMultiplier(forged) != 0.2) fail("in place refusal", "a 0.2 multiplier is not read");
    Blob before, after;
    if (!captureBytes(c, before, error)) { fail("in place refusal", "baseline: " + error); return; }
    const double hz = c.emulatedCpuClockHz(), machineHz = c.machineCpuClockHz();
    const double ratio = cardClockMultiplier(c);
    for (const double bad : {1e-310, 1.0 / 65.0, 65.0, std::nan("")}) {
        forge(bad);
        if (reconstructSession(c, forged, error)) {
            fail("in place refusal", "a multiplier of " + std::to_string(bad) + " was accepted"); return;
        }
        if (error.find("invalid session bus clock section") == std::string::npos)
            fail("in place refusal", "refused for another reason: " + error);
    }
    if (!captureBytes(c, after, error) || after != before)
        fail("in place refusal", "a refused load changed the machine");
    if (c.emulatedCpuClockHz() != hz || c.machineCpuClockHz() != machineHz || cardClockMultiplier(c) != ratio)
        fail("in place refusal", "a refused load changed the clock");
    std::printf("  ok   in place: x2 / 50 %% / 0.1 %% / MAX kept and exact, rebuilt keeps them,"
                " input journal ended, a refused load leaves the clock\n");
    ++g_passed;
}

// The Porte Parole's record states the clock its quartz remainder counts in
// (PPA v3's last 8 bytes). A PAL record loads at PAL (the walk); a record
// stating no usable clock is refused, the machine untouched.
void porteParoleClock(Workspace& ws)
{
    std::puts("porteparole: the record's clock");
    for (SystemProfile profile : {SystemProfile::AppleIIePAL, SystemProfile::AppleIIe}) {
        Settings settings = emptyPlan(profile);
        settings.setString("slot_4_card", "porteparole");
        Built built = build(profile, settings, ws, Options{}, "porteparole", 4);
        if (!built.exists || !built.refusal.empty()) { fail("porteparole clock", "not built"); continue; }
        run(*built.machine, kFramesBefore);
        SessionArchive archive;
        std::string error;
        {
            auto st = built.machine->lockState();
            if (!captureSession(archive, st.cpu(), st.memory(), built.machine->machineId(), error)) {
                fail("porteparole clock", "capture refused: " + error); continue;
            }
        }
        auto& state = archive.slots[4].state;
        if (archive.slots[4].kind != SessionArchive::Card::PorteParole || state.size() < 8) {
            fail("porteparole clock", "no Porte Parole record in slot 4"); continue;
        }
        double hz = 0.0;
        {
            uint64_t bits = 0;
            for (int i = 0; i < 8; ++i) bits |= uint64_t(state[state.size() - 8 + std::size_t(i)]) << (8 * i);
            std::memcpy(&hz, &bits, sizeof hz);
        }
        const double expected = static_cast<double>(pom2VideoTiming(profileConfig(profile).videoStandard).cpuClockHz);
        if (hz != expected) fail("porteparole clock", "the record states " + std::to_string(hz) + " Hz");
        for (double bad : {0.0, -1.0, 1e12, std::nan("")}) {
            auto forged = archive;
            uint64_t bits = 0; std::memcpy(&bits, &bad, sizeof bits);
            auto& st8 = forged.slots[4].state;
            for (int i = 0; i < 8; ++i) st8[st8.size() - 8 + std::size_t(i)] = uint8_t(bits >> (8 * i));
            auto target = bareMachine(otherProfile(profile));
            Blob before, after;
            std::string e2;
            if (!captureBytes(*target, before, e2)) { fail("porteparole clock", "baseline: " + e2); break; }
            if (reconstructSession(*target, forged, e2)) {
                fail("porteparole clock", "a record stating " + std::to_string(bad) + " Hz was accepted"); break;
            }
            if (!captureBytes(*target, after, e2) || after != before)
                fail("porteparole clock", "a refused record changed the machine");
        }
        std::printf("  ok   porteparole @ %s states %.0f Hz; unusable clocks refused\n",
                    std::string(profileConfig(profile).displayName).c_str(), hz);
    }
}

}  // namespace

int main()
{
    std::printf("session_catalog: media written by default = %s\n",
                mediaWritableByDefault() ? "yes" : "no (protected)");
    Workspace ws;

    // ── 1. Every catalog key, on every profile ──────────────────────────
    std::set<std::string> exercised, keys;
    for (const auto& type : kCardTypes) {
        const std::string key = type.key;
        if (key.empty()) continue;
        keys.insert(key);
        std::printf("%s (%s)\n", key.c_str(), type.label);
        for (SystemProfile profile : allProfiles()) {
            const auto& cfg = profileConfig(profile);
            // A //c has two connectors a card can reach: the internal
            // expansion header (slot 3) and the rear video port (slot 7).
            std::vector<int> slots = cfg.noPhysicalSlots ? std::vector<int>{3, 7}
                                                         : std::vector<int>{preferredSlot(key)};
            for (const bool roms : {true, false}) {
                // The "no dumps" pass where a user without roms/ would be.
                if (!roms && profile != SystemProfile::AppleIIePAL && profile != SystemProfile::AppleIIPlus)
                    continue;
                Options opt;
                opt.roms = roms;
                Outcome result = Outcome::Absent;
                for (int slot : slots) {
                    Settings settings = emptyPlan(profile);
                    settings.setString(slotCardSettingKey(cfg, slot), key);
                    SlotConfigurationCoordinator probe;
                    if (probe.resolve(settings, profile)[static_cast<std::size_t>(slot)] != key) continue;
                    result = walk(key + (roms ? "" : " [no dumps]"), profile, settings, ws, opt, key, slot);
                    break;
                }
                if (result == Outcome::Absent && slots.size() > 1)
                    std::printf("  n/a  %s @ %s (no connector of this machine takes it)\n",
                                key.c_str(), std::string(cfg.displayName).c_str());
                if (result == Outcome::Pass) exercised.insert(key);
            }
        }
    }
    // The ratchet's other half: a catalog key nobody could build anywhere is
    // a card no session can carry.
    for (const auto& key : keys)
        if (!exercised.count(key)) fail(key, "never built and round-tripped on any profile");

    // ── 2. Le Chat Mauve, every model (`chatmauve_variant`) ─────────────
    std::puts("chatmauve variants");
    for (SystemProfile profile : allProfiles()) {
        if (profileConfig(profile).noPhysicalSlots) continue;
        for (const char* variant : {"feline", "iic", "eve", "rvb", "video7"}) {
            Settings settings = emptyPlan(profile);
            settings.setString("slot_7_card", "chatmauve");
            settings.setString("chatmauve_variant", variant);
            if (std::string(variant) == "video7") settings.setString("chatmauve_video7_text", "green");
            walk(std::string("chatmauve/") + variant, profile, settings, ws, Options{}, "chatmauve", 7);
        }
        // The RVB Graph asked for outside slot 7 is built as the Féline.
        Settings settings = emptyPlan(profile);
        settings.setString("slot_4_card", "chatmauve");
        settings.setString("chatmauve_variant", "rvb");
        walk("chatmauve/rvb in slot 4", profile, settings, ws, Options{}, "chatmauve", 4);
    }

    // ── 3. Card configuration from settings ────────────────────────────
    std::puts("configured cards");
    {
        const auto p = SystemProfile::AppleIIePAL;
        struct Config { const char* entry; const char* key; int slot; std::vector<std::pair<const char*, const char*>> kv; };
        const Config configs[] = {
            { "ezcolor/irq",  "ezcolor",  4, {{"ezcolor_interrupt", "irq"}} },
            { "ezcolor/open", "ezcolor",  4, {{"ezcolor_interrupt", "open"}} },
            { "ccs7710/pom2", "ccs7710",  1, {{"ccs7710_firmware", "pom2"}} },
            { "dan2/pom2",    "dan2",     7, {{"dan2_firmware", "pom2"}} },
            { "ssc/slot1 printer", "ssc", 1, {{"ssc_cable_slot1", "null-modem"}} },
        };
        for (const auto& cfg : configs) {
            Settings settings = emptyPlan(p);
            settings.setString("slot_" + std::to_string(cfg.slot) + "_card", cfg.key);
            for (const auto& kv : cfg.kv) settings.setString(kv.first, kv.second);
            walk(cfg.entry, p, settings, ws, Options{}, cfg.key, cfg.slot);
        }
        Settings grappler = emptyPlan(p);
        grappler.setString("slot_1_card", "grappler");
        grappler.setInt("grappler_printer_type", 3);
        grappler.setBool("grappler_msb_software", false);
        walk("grappler/S1=3", p, grappler, ws, Options{}, "grappler", 1);
        Settings tw = emptyPlan(p);
        tw.setString("slot_4_card", "transwarp");
        tw.setInt("transwarp_dsw1", 0x7E);
        tw.setInt("transwarp_dsw2", 0x5E);
        walk("transwarp/DIPs", p, tw, ws, Options{}, "transwarp", 4);
        Settings ssc = emptyPlan(p);
        ssc.setString("slot_2_card", "ssc");
        ssc.setInt("ssc_dsw1_slot2", 0xE0);
        ssc.setInt("ssc_dsw2_slot2", 0x80);
        ssc.setBool("ssc_printer_tap_slot2", true);
        walk("ssc/DIPs", p, ssc, ws, Options{}, "ssc", 2);
        // The AY-3-8913 voicing is a listening choice (Ay3_8910.h): the same
        // machine either way.
        pom2::ay::setVoicing(pom2::ay::Voicing::Ay8913);
        Settings mb = emptyPlan(p);
        mb.setString("slot_4_card", "mockingboard");
        walk("mockingboard/AY-3-8913 voicing", p, mb, ws, Options{}, "mockingboard", 4);
        pom2::ay::setVoicing(pom2::ay::Voicing::Ay8910);
    }

    // ── 4. The media cards under both write policies ────────────────────
    // The process default (protected under ctest, writable by hand) with
    // every opt-in flipped away from it; then the OTHER policy, set through
    // the test seam, with the opt-ins at it and flipped. The walk's media are
    // its own temporary files: nothing tracked is mounted under either.
    const bool processDefault = mediaWritableByDefault();
    for (const bool writable : {processDefault, !processDefault}) {
        std::unique_ptr<ScopedMediaWriteDefault> policy;
        if (writable != processDefault) policy = std::make_unique<ScopedMediaWriteDefault>(writable);
        std::printf("media cards, %s by default\n", writable ? "writable" : "protected");
        for (const bool flip : {false, true}) {
            if (writable == processDefault && !flip) continue;   // section 1 walked it
            const char* tag = flip ? (writable ? " [writable, opt-in off]" : " [protected, opt-in on]")
                                   : (writable ? " [writable]" : " [protected]");
            for (SystemProfile profile : {SystemProfile::AppleIIePAL, SystemProfile::AppleIIPlus,
                                          SystemProfile::AppleIIcPAL, SystemProfile::AppleIIcPlus}) {
                const auto& cfg = profileConfig(profile);
                Options opt; opt.flipOptIn = flip;
                if (cfg.noPhysicalSlots) {
                    walk(std::string("//c built-ins") + tag, profile, emptyPlan(profile), ws, opt);
                    continue;
                }
                for (const auto& type : kCardTypes) {
                    const std::string key = type.key;
                    if (!takesMedia(key)) continue;
                    Settings settings = emptyPlan(profile);
                    const int slot = preferredSlot(key);
                    settings.setString(slotCardSettingKey(cfg, slot), key);
                    walk(key + tag, profile, settings, ws, opt, key, slot);
                }
            }
        }
    }

    // ── 5. The machine's own options ───────────────────────────────────
    std::puts("machine options");
    for (SystemProfile profile : allProfiles()) {
        const auto& cfg = profileConfig(profile);
        const bool plus = profile == SystemProfile::AppleIIcPlus;
        Options none; none.nsc = false;
        walk("no-slot clock off", profile, emptyPlan(profile), ws, none);
        Options slot4; slot4.nscSlot = 4;
        walk("no-slot clock under slot 4", profile, emptyPlan(profile), ws, slot4);
        if (!plus) {
            Options zipFast; zipFast.zip = 1;
            walk("Zip Chip (boots fast)", profile, emptyPlan(profile), ws, zipFast);
            Options zipSlow; zipSlow.zip = 2;
            walk("Zip Chip (boots slow)", profile, emptyPlan(profile), ws, zipSlow);
        }
        if (isIIe(profile)) {
            Options fast; fast.fastSpeed = 20;
            walk("FASTChip //e (speed 20)", profile, emptyPlan(profile), ws, fast);
            for (int banks : {4, 16, 48, 128}) {
                Options rw; rw.ramWorks = banks;
                walk("RamWorks " + std::to_string(banks * 64) + " KB", profile, emptyPlan(profile), ws, rw);
            }
            Settings premium = emptyPlan(profile);
            premium.setBool("premium_softcard", true);
            walk("Premium SoftCard //e (aux slot)", profile, premium, ws, Options{});
        }
        (void)cfg;
    }

    // ── 6. The ThunderClock+ under every accelerator ────────────────────
    // Its TP interrupt armed, the capture taken while the accelerator runs
    // the machine fast (the slow Zip is the control). A session saved this
    // way used to be refused by its own loader: the record held a TP
    // half-period counted in accelerated cycles, which the detached
    // validator, built at the standard clock, never reproduced.
    std::puts("clock card x accelerators");
    for (SystemProfile profile : {SystemProfile::AppleIIe, SystemProfile::AppleIIePAL,
                                  SystemProfile::AppleIIPlus}) {
        struct Case { const char* name; int zip; int fast; bool transwarp; Options::Accel accel; };
        const Case cases[] = {
            { "Zip Chip fast",     1, -1, false, Options::Accel::Zip },
            { "Zip Chip slow",     2, -1, false, Options::Accel::Zip },
            { "FASTChip speed 20", 0, 20, false, Options::Accel::Fast },
            { "TransWarp",         0, -1, true,  Options::Accel::TransWarp },
        };
        for (const Case& k : cases) {
            // The socket chips answer on a //e only (Memory::activeAccel):
            // on a ][+ the Zip is walked inert, the FASTChip not at all.
            if (k.fast >= 0 && !isIIe(profile)) continue;
            Settings settings = emptyPlan(profile);
            settings.setString("slot_4_card", "clock");
            if (k.transwarp) settings.setString("slot_1_card", "transwarp");
            Options opt;
            opt.zip = k.zip; opt.fastSpeed = k.fast; opt.accel = k.accel; opt.spacing = 16;
            opt.mustAccelerate = k.zip != 2 && (k.transwarp || isIIe(profile));
            walk(std::string("clock + ") + k.name, profile, settings, ws, opt, "clock", 4);
        }
    }

    // ── 7. Every card on an accelerated machine ────────────────────────
    // The whole media-less catalog once more, the capture taken at an
    // accelerated clock: a //e with the Zip Chip at 4 MHz (3.91x, so no
    // ratio is a round number) and a ][+ with a TransWarp in slot 1 (3.5x).
    // A card that keeps a period, a remainder or a stamp in accelerated
    // cycles, or carries one the record does not hold, falls out here.
    std::puts("accelerated machines");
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
            opt.spacing = 16; opt.mustAccelerate = true;
            if (plus) opt.accel = Options::Accel::TransWarp;
            else { opt.zip = 1; opt.accel = Options::Accel::Zip; }
            walk(key + (plus ? " [TransWarp]" : " [Zip Chip]"), profile, settings, ws, opt, key, slot);
            // Saved at one clock, loaded IN PLACE into the same machine
            // running at the other, both ways.
            for (const bool savedFast : {true, false})
                inPlaceWalk(key + (plus ? " [TransWarp" : " [Zip Chip") +
                                (savedFast ? ", saved fast, loaded in place slow]" : ", saved slow, loaded in place fast]"),
                            profile, settings, ws, opt, key, slot, savedFast);
        }
    }
    inPlacePacingAndRefusal(ws);

    porteParoleClock(ws);

    // ── 8. The fresh-install machines: the default slot map, as shipped ──
    std::puts("fresh install");
    for (SystemProfile profile : allProfiles()) walk("default slot map", profile, Settings{}, ws, Options{});

    for (const auto& r : ws.unknown) std::printf("note: no pattern for %s (an optional dump, or add it to kRoms)\n", r.c_str());
    for (const auto& r : ws.real) std::printf("note: used the real %s\n", r.c_str());
    std::printf("session_catalog: %d passed, %d not on their machine, %zu failed\n",
                g_passed, g_absent, g_failures.size());
    if (!g_failures.empty()) {
        std::puts("FAILURES:");
        for (const auto& f : g_failures) std::printf("  %s\n", f.c_str());
        return 1;
    }
    return 0;
}
