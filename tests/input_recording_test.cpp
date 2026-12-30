// POM2 Apple II Emulator — GPL-3.0-or-later
//
// Host input recording (EmulationController_Input.cpp, InputRecording.h):
//   1. the .pom2rec codec round-trips every kind of entry, and refuses a
//      truncated or reordered file;
//   2. a real //e session — typed BASIC, a paddle, a Ctrl-Reset — recorded,
//      then played on a FRESH machine from the recording's own session,
//      reaches the end with every fingerprint matching;
//   3. a recording altered by one key is caught: the playback stops and
//      says it left the recording;
//   4. the host's keyboard is not heard during a playback, and the clocks a
//      program reads run on the recording's own time while one runs;
//   5. a recording ended AFTER the fact — by a jump back in time, by a
//      change made by hand — is saved readable and plays to its end; the
//      cassette deck operated during one ends it at the press;
//   6. the game port's levels at the start travel in the recording (a
//      start without them is refused);
//   7. a paste far over what the keyboard takes keeps the file readable;
//   8. while a recording's clock is in place, the clocks' arithmetic
//      leaves the host's time zone out;
//   9. the mouse baseline travels in the recording: a guest polling the
//      AppleWin-model Mouse Card through its PIA, recorded from one host
//      counter and button and played from another while the live pointer
//      moves, stands on every fingerprint — and with the baseline replaced
//      by the playing host's pointer it leaves the recording; the 68705 and
//      //c IOU mice are seeded the same way, hear nothing of the live
//      pointer during the playback and get it back, without a jump, after.

#include "EmulationController.h"
#include "HostClock.h"
#include "IIcMouse.h"
#include "InputRecording.h"
#include "MouseCard.h"
#include "MouseCardAppleWin.h"
#include "ResourcePaths.h"
#include "SessionFiles.h"
#include "SnapshotIO.h"
#include "SystemProfile.h"
#include "AtomicFileReplace.h"
#include "TestTempPath.h"

#include <array>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <limits>
#include <memory>
#include <string>
#include <vector>

using namespace pom2;

namespace {

std::unique_ptr<EmulationController> makeIIe(const std::string& rom)
{
    auto c = std::make_unique<EmulationController>(AudioDevice::OutputMode::Offline);
    c->setMachineId(snapshotMachineId(SystemProfile::AppleIIe));
    c->setVideoStandard(VideoStandard::NTSC);
    c->setCyclesPerFrame(POM2_TIMING_NTSC.cyclesPerFrame);
    {
        auto st = c->lockState();
        st.memory().setIIEMode(true);
        const bool loaded = st.memory().loadAppleIIRom(rom.c_str());
        assert(loaded); (void)loaded;
        st.cpu().setCpuMode(M6502::CpuMode::CMOS);
        st.memory().resetSoftSwitches();
    }
    c->coldBoot();
    c->setMode(EmulationController::Mode::Running);
    return c;
}

void frames(EmulationController& c, int n) { for (int i = 0; i < n; ++i) c.tickFrame(); }

void type(EmulationController& c, const char* text)
{
    for (const char* p = text; *p; ++p) {
        c.memory().queueKey(static_cast<uint8_t>(*p == '\n' ? 0x0D : *p));
        frames(c, 3);
    }
}

bool screenHas(EmulationController& c, const char* s)
{
    auto st = c.lockState();
    std::string screen;
    for (uint16_t a = 0x400; a < 0x800; ++a) screen.push_back(static_cast<char>(st.memory().peekCpuView(a) & 0x7F));
    return screen.find(s) != std::string::npos;
}

void testCodec()
{
    InputRecordingFile f;
    f.session = {1, 2, 3, 4, 5};
    for (int k = static_cast<int>(InputEvent::Kind::Key); k <= static_cast<int>(InputEvent::Kind::Last); ++k) {
        TimedInput t;
        t.cycle = 1000u + static_cast<uint64_t>(k) * 7u;
        t.event.kind = static_cast<InputEvent::Kind>(k);
        t.event.a = -k; t.event.b = k * 3; t.event.c = 1;
        // The Clock entry's numbers must be ones a machine can run at
        // (clockEntryIsSane): a 4x accelerator, paced 18/4 of it.
        t.event.hz = 1022727.0 * k; t.event.stockHz = 1.5; t.event.machineHz = 4090908.25; t.event.ratio = 4.0;
        t.event.hash = 0x0123456789ABCDEFULL ^ static_cast<uint64_t>(k);
        t.event.when = -1234567 * k;
        t.event.text = std::string(static_cast<size_t>(k), 'x');
        // Start: a host second and UTC offset in range (startClockIsSane);
        // Wiring: the 40/80 key down, the joyport centred (wiringEntryIsSane).
        if (t.event.kind == InputEvent::Kind::Start) t.event.when = 1234567 * k;
        if (t.event.kind == InputEvent::Kind::Wiring) { t.event.a = 1; t.event.b = 2; }
        f.entries.push_back(t);
    }
    std::vector<uint8_t> bytes;
    encodeInputRecording(f, bytes);
    InputRecordingFile back;
    std::string error;
    assert(decodeInputRecording(bytes, back, error));
    assert(back.session == f.session && back.entries.size() == f.entries.size());
    for (size_t i = 0; i < f.entries.size(); ++i) {
        const auto& a = f.entries[i]; const auto& b = back.entries[i];
        assert(a.cycle == b.cycle && a.event.kind == b.event.kind && a.event.a == b.event.a &&
               a.event.b == b.event.b && a.event.c == b.event.c && a.event.hz == b.event.hz &&
               a.event.stockHz == b.event.stockHz && a.event.machineHz == b.event.machineHz &&
               a.event.ratio == b.event.ratio && a.event.hash == b.event.hash &&
               a.event.when == b.event.when && a.event.text == b.event.text);
    }
    for (size_t cut = 0; cut < bytes.size(); cut += 37) {
        std::vector<uint8_t> shorter(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(cut));
        assert(!decodeInputRecording(shorter, back, error) && "a truncated recording is refused");
    }
    std::swap(f.entries[0].cycle, f.entries[1].cycle);
    encodeInputRecording(f, bytes);
    assert(!decodeInputRecording(bytes, back, error) && "entries going back in time are refused");
    // A change of speed whose numbers the beam and the cards cannot take: a
    // ratio of 0 became an infinite beam clock ratio, a zero or NaN clock a
    // dead conversion, and a machine clock of 1 Hz had every Z80 card owe
    // millions of T-states per 6502 cycle, which held the CPU thread for
    // minutes. Each is refused; the clocks real machines and every speed
    // budget produce are read.
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    const double fastChipLow = 1015625.0 * 0.2;            // a FASTChip at 0.2 MHz, PAL
    // The fastest machine: a FASTChip at 16.6 MHz. A TransWarp under it
    // does not add up — the card's speed replaces the chip's while it holds
    // the bus (Memory::cpuSpeedMultiplier) — so 16.6 is the highest ratio.
    const double fastest = 1022727.0 * 16.6;
    const struct { double hz, stockHz, machineHz, ratio; bool sane; } cases[] = {
        {2045454.0, 2045454.0, 1022727.0, 1.0, true},       // x2 on a stock machine
        {2045454.0, 2045454.0, 1022727.0, 0.0, false},
        {2045454.0, 2045454.0, 1022727.0, 1e300, false},
        {2045454.0, 2045454.0, 0.0, 1.0, false},
        {nan, 2045454.0, 1022727.0, 1.0, false},
        {2045454.0, inf, 1022727.0, 1.0, false},
        {1.0, 1.0, 1.0, 1.0, false},                        // a 1 Hz machine
        {1.0e5, 1.0e5, 5.0e4, 1.0, false},                  // under any machine
        {2.0e9, 2.0e9, 2.0e9, 1.0, false},                  // over any machine
        {nan, 1022727.0, nan, 1.0, false},
        {1.0e9, 1.0e9, 1022727.0, 1.0, false},              // paced past the budget ceiling
        {10.0, 10.0, 1022727.0, 1.0, false},                // paced under one cycle a frame
        {fastChipLow / 20280.0, 1015625.0 / 20280.0, fastChipLow, 0.2, true},  // one cycle a PAL frame
        {fastest * 2000000.0 / 17030.0, 1022727.0 * 2000000.0 / 17030.0, fastest, 16.6, true},
        {1022727.0 * 1.009 * 4.0, 1022727.0 * 1.009, 1022727.0 * 1.009 * 4.0, 4.0, true},  // an older build's 1 % band
        {1022727.0 * 0.001, 1022727.0 * 0.001, 1022727.0, 1.0, true},   // 0.1 % slow motion
    };
    for (const auto& k : cases) {
        InputRecordingFile g;
        TimedInput t;
        t.cycle = 10;
        t.event.kind = InputEvent::Kind::Clock;
        t.event.hz = k.hz; t.event.stockHz = k.stockHz; t.event.machineHz = k.machineHz;
        t.event.ratio = k.ratio;
        assert(clockEntryIsSane(t.event) == k.sane);
        g.entries.push_back(t);
        encodeInputRecording(g, bytes);
        assert(decodeInputRecording(bytes, back, error) == k.sane &&
               "a damaged change of speed is refused, a sane one read");
    }
    // A Start whose host second or UTC offset is out of range, a Wiring
    // whose values no machine has: refused (their arithmetic overflowed).
    const auto refuses = [&](InputEvent::Kind kind, int64_t when, int32_t a, int32_t b) {
        InputRecordingFile g;
        TimedInput t;
        t.event.kind = kind; t.event.when = when; t.event.a = a; t.event.b = b;
        t.event.text = "levels";
        g.entries.push_back(t);
        encodeInputRecording(g, bytes);
        return !decodeInputRecording(bytes, back, error);
    };
    assert(!refuses(InputEvent::Kind::Start, 1782864000, 14 * 3600, 0));
    assert(refuses(InputEvent::Kind::Start, std::numeric_limits<int64_t>::max(), 0, 0));
    assert(refuses(InputEvent::Kind::Start, -1, 0, 0));
    assert(refuses(InputEvent::Kind::Start, 1782864000, std::numeric_limits<int32_t>::max(), 0));
    assert(!refuses(InputEvent::Kind::Wiring, 0, 0, 3));
    assert(refuses(InputEvent::Kind::Wiring, 0, 2, 0));
    assert(refuses(InputEvent::Kind::Wiring, 0, 0, 4));
    std::printf("[ OK ] the .pom2rec codec round-trips and refuses a damaged file\n");
}

void testRecordAndPlay(const std::string& rom)
{
    const std::string path = pom2test::tempPath("input-recording.pom2rec");
    auto a = makeIIe(rom);
    frames(*a, 120);                            // to the BASIC prompt
    std::string error;
    assert(startInputRecording(*a, error));
    assert(a->inputJournalMode() == EmulationController::InputJournalMode::Recording);
    assert(hostTimeOverride().fn.load() != nullptr && "the clocks read the recording's own time");
    type(*a, "PRINT 6*7\n");
    a->memory().setPaddle(0, 200);
    frames(*a, 40);
    assert(screenHas(*a, "42"));
    a->softReset();                             // Ctrl-Reset: kept, at its cycle
    frames(*a, 30);
    type(*a, "PRINT PDL(0)+1\n");
    frames(*a, 30);
    assert(screenHas(*a, "201"));             // the paddle, read after the Ctrl-Reset
    std::string why;
    assert(saveInputRecording(*a, path, why, error));
    assert(why == "stopped by the user");
    assert(a->inputJournalMode() == EmulationController::InputJournalMode::Off);
    assert(hostTimeOverride().fn.load() == nullptr);
    std::printf("[ OK ] a //e session with typing, a paddle and a Ctrl-Reset is recorded\n");

    // A fresh machine, nothing typed: the recording's session and inputs only.
    auto b = makeIIe(rom);
    frames(*b, 7);
    assert(startInputRecording(*b, error));
    const uint64_t beforeReplay = b->memory().getCycleCounter();
    assert(!playInputRecording(*b, path, error) && "playback must preserve an active recording");
    assert(b->inputJournalMode() == EmulationController::InputJournalMode::Recording);
    assert(b->memory().getCycleCounter() == beforeReplay);
    std::string uniquePath = path;
    std::vector<uint8_t> originalBytes;
    assert(readSnapshotFileBytes(path, originalBytes, error));
    assert(saveNewInputRecording(*b, uniquePath, why, error));
    assert(uniquePath != path);
    std::vector<uint8_t> readBack;
    assert(readSnapshotFileBytes(path, readBack, error) && readBack == originalBytes);
    assert(readSnapshotFileBytes(uniquePath, readBack, error) && readBack != originalBytes);
    InputRecordingFile preserved;
    assert(decodeInputRecording(readBack, preserved, error));
    assert(preserved.entries.front().cycle == beforeReplay);
    std::filesystem::remove(uniquePath);
    assert(playInputRecording(*b, path, error));
    assert(b->inputJournalMode() == EmulationController::InputJournalMode::Playing);
    assert(!playInputRecording(*b, path, error));
    assert(b->inputJournalMode() == EmulationController::InputJournalMode::Playing);
    for (int i = 0; i < 3000 && b->inputJournalMode() != EmulationController::InputJournalMode::Off; ++i) {
        b->memory().queueKey('X');              // the host is not heard
        b->tickFrame();
    }
    std::printf("  playback: %s\n", b->inputJournalStatus().c_str());
    assert(b->inputJournalMode() == EmulationController::InputJournalMode::Off);
    assert(!b->inputPlaybackDiverged());
    assert(b->inputJournalStatus().find("finished") != std::string::npos);
    assert(screenHas(*b, "201"));
    assert(!screenHas(*b, "X") || screenHas(*a, "X"));
    std::printf("[ OK ] played on a fresh machine, it stands on every recorded fingerprint\n");

    std::vector<uint8_t> bytes;
    assert(readSnapshotFileBytes(path, bytes, error));
    InputRecordingFile file;
    assert(decodeInputRecording(bytes, file, error));
    for (const bool removeStart : {true, false}) {
        InputRecordingFile incomplete = file;
        if (removeStart) incomplete.entries.erase(incomplete.entries.begin());
        else incomplete.entries.front().event.text = "x";
        std::vector<uint8_t> incompleteBytes;
        assert(encodeInputRecording(incomplete, incompleteBytes));
        const std::string incompletePath = pom2test::tempPath("input-recording-invalid-start.pom2rec");
        std::error_code ec;
        assert(writeFileAtomic(std::filesystem::path(incompletePath),
                               incompleteBytes.data(), incompleteBytes.size(), ec));
        auto current = makeIIe(rom);
        frames(*current, 2);
        const auto cycle = current->memory().getCycleCounter();
        assert(!playInputRecording(*current, incompletePath, error));
        assert(current->memory().getCycleCounter() == cycle && "an invalid Start must leave the current session alone");
        assert(current->getMode() == EmulationController::Mode::Running);
        std::filesystem::remove(incompletePath);
    }
    // One key changed: '6' becomes '7'. The playback must say it left.
    bool changed = false;
    for (auto& t : file.entries)
        if (!changed && t.event.kind == InputEvent::Kind::Key && t.event.a == '6') { t.event.a = '7'; changed = true; }
    assert(changed);
    encodeInputRecording(file, bytes);
    std::error_code ec;
    assert(writeFileAtomic(std::filesystem::path(path), bytes.data(), bytes.size(), ec));
    auto c = makeIIe(rom);
    assert(playInputRecording(*c, path, error));
    for (int i = 0; i < 3000 && c->inputJournalMode() != EmulationController::InputJournalMode::Off; ++i)
        c->tickFrame();
    std::printf("  altered playback: %s\n", c->inputJournalStatus().c_str());
    assert(c->inputPlaybackDiverged() && "an altered recording is caught, not played");
    std::filesystem::remove(path);
    std::printf("[ OK ] a recording altered by one key is caught: the playback stops and says where\n");
}

// Plays `path` on a fresh //e to its end; true when it finished on every
// fingerprint.
bool playsToTheEnd(const std::string& rom, const std::string& path, int paddle0 = -1)
{
    auto b = makeIIe(rom);
    frames(*b, 7);
    if (paddle0 >= 0) b->memory().setPaddle(0, static_cast<uint8_t>(paddle0));
    std::string error;
    if (!playInputRecording(*b, path, error)) {
        std::printf("  not played: %s\n", error.c_str());
        return false;
    }
    for (int i = 0; i < 3000 && b->inputJournalMode() != EmulationController::InputJournalMode::Off; ++i)
        b->tickFrame();
    std::printf("  playback: %s\n", b->inputJournalStatus().c_str());
    return b->inputJournalMode() == EmulationController::InputJournalMode::Off &&
           !b->inputPlaybackDiverged() &&
           b->inputJournalStatus().find("finished") != std::string::npos;
}

bool decodes(const std::string& path, InputRecordingFile& file)
{
    std::vector<uint8_t> bytes;
    std::string error;
    if (!readSnapshotFileBytes(path, bytes, error)) return false;
    if (!decodeInputRecording(bytes, file, error)) {
        std::printf("  refused: %s\n", error.c_str());
        return false;
    }
    return true;
}

void testEndedAfterTheFact(const std::string& rom)
{
    const std::string session = pom2test::tempPath("input-recording-jump.pom2session");
    const std::string path = pom2test::tempPath("input-recording-jump.pom2rec");
    std::string error, why;

    // A jump BACK in time: noteTimeJump runs after the restore, on a machine
    // whose cycle is earlier than every entry. The file used to close on that
    // cycle and that machine's fingerprint, and the decoder refused it.
    auto a = makeIIe(rom);
    frames(*a, 120);
    assert(saveSessionFile(*a, session, error));
    frames(*a, 30);
    assert(startInputRecording(*a, error));
    type(*a, "PRINT 3*4\n");
    frames(*a, 20);
    assert(screenHas(*a, "12"));
    a->memory().queueKey('Z');                  // still waiting when the jump comes
    assert(loadSessionFile(*a, session, error));
    assert(a->inputJournalMode() == EmulationController::InputJournalMode::Off);
    assert(saveInputRecording(*a, path, why, error));
    assert(why.find("jumped in time") != std::string::npos);
    InputRecordingFile file;
    assert(decodes(path, file) && "a recording ended by a time jump is readable");
    assert(file.entries.back().event.kind == InputEvent::Kind::End);
    for (const auto& t : file.entries) assert(t.event.kind != InputEvent::Kind::Key || t.event.a != 'Z');
    assert(playsToTheEnd(rom, path) && "and it plays to its end");
    std::printf("[ OK ] a recording ended by a jump back in time is saved readable and plays to its end\n");

    // A change by hand: noteChangedByHand runs after the edit, and a closing
    // fingerprint of the edited machine failed every playback on its last cycle.
    auto h = makeIIe(rom);
    frames(*h, 120);
    assert(startInputRecording(*h, error));
    type(*h, "PRINT 5\n");
    frames(*h, 20);
    {
        auto st = h->lockState();
        st.memory().memWrite(0x0300, static_cast<uint8_t>(st.memory().peekCpuView(0x0300) ^ 0xFF));
        h->noteChangedByHand();
    }
    assert(saveInputRecording(*h, path, why, error));
    assert(why.find("changed by hand") != std::string::npos);
    assert(decodes(path, file));
    assert(playsToTheEnd(rom, path) && "a recording ended by a change by hand plays to its end");
    std::filesystem::remove(path);
    std::filesystem::remove(session);
    std::printf("[ OK ] a recording ended by a change by hand plays to its end, unchecked past it\n");
}

// The cassette deck operated during a recording ends it, at the press: the
// recording holds no cassette event, and its playback's deck never sees the
// press, so the guest's tape reads would leave the recording at the next
// fingerprint. A recording kept going used to be saved as valid and fail
// every playback.
void testCassetteEndsTheRecording(const std::string& rom)
{
    const std::string tapePath = pom2test::tempPath("input-recording-tape.aci");
    const std::string path = pom2test::tempPath("input-recording-tape.pom2rec");
    std::string error, why;
    {
        CassetteDevice deck;                    // a short program tape of our own
        deck.advanceCycles(1000);
        for (int i = 0; i < 64; ++i) { deck.toggleOutput(); deck.advanceCycles(500); }
        assert(deck.saveTape(tapePath));
    }

    auto a = makeIIe(rom);
    frames(*a, 120);
    assert(a->loadTape(tapePath));
    assert(startInputRecording(*a, error));    // a tape in the deck, stopped: allowed
    type(*a, "PRINT 5\n");
    frames(*a, 20);
    a->playTape();
    assert(a->inputJournalMode() == EmulationController::InputJournalMode::Off &&
           "Play on a loaded deck ends the recording");
    assert(saveInputRecording(*a, path, why, error));
    assert(why.find("cassette") != std::string::npos);
    assert(playsToTheEnd(rom, path) && "and the recording plays to its end");

    // A tape loaded during a recording ends it as well.
    auto l = makeIIe(rom);
    frames(*l, 120);
    assert(startInputRecording(*l, error));
    type(*l, "PRINT 5\n");
    assert(l->loadTape(tapePath));
    assert(l->inputJournalMode() == EmulationController::InputJournalMode::Off);
    assert(saveInputRecording(*l, path, why, error));
    assert(why.find("cassette") != std::string::npos);

    // An empty deck reads the same whatever is pressed: the recording goes on.
    auto e = makeIIe(rom);
    frames(*e, 120);
    assert(startInputRecording(*e, error));
    e->stopTape();
    e->rewindTape();
    assert(e->inputJournalMode() == EmulationController::InputJournalMode::Recording);
    assert(saveInputRecording(*e, path, why, error));
    assert(why == "stopped by the user");
    std::filesystem::remove(path);
    std::filesystem::remove(tapePath);
    std::printf("[ OK ] the cassette deck operated during a recording ends it, and it plays to its end\n");
}

void testStartLevels(const std::string& rom)
{
    const std::string path = pom2test::tempPath("input-recording-levels.pom2rec");
    std::string error, why;
    auto a = makeIIe(rom);
    frames(*a, 120);
    a->memory().setPaddle(0, 77);               // BEFORE the recording: in no entry
    frames(*a, 2);
    assert(startInputRecording(*a, error));
    type(*a, "PRINT PDL(0)\n");
    frames(*a, 30);
    assert(screenHas(*a, "77"));
    assert(saveInputRecording(*a, path, why, error));
    InputRecordingFile file;
    assert(decodes(path, file));
    assert(file.entries[0].event.kind == InputEvent::Kind::Start && file.entries[0].event.text.size() > 6);
    // The playing host's paddle stands at 128: the recording's 77 wins.
    assert(playsToTheEnd(rom, path) && "the start's game port levels travel in the recording");
    std::printf("[ OK ] the game port's levels at the start travel in the recording\n");

    // A Start without its levels is a damaged file: refused, not played on
    // the playing host's levels.
    file.entries[0].event.text.clear();
    std::vector<uint8_t> bytes;
    encodeInputRecording(file, bytes);
    InputRecordingFile back;
    assert(!decodeInputRecording(bytes, back, error) && "a start without its levels is refused");
    std::filesystem::remove(path);
    std::printf("[ OK ] a start without its levels is refused\n");
}

// The //c 40/80 key and the joyport's mode travel in the recording (a
// Wiring entry after Start); changing a wiring by hand ends one; a held
// key auto-repeating refuses to start one; a save that cannot be written
// keeps the recording (bug hunt 2026-12-04).
void testWiringAndKeptSaves(const std::string& rom)
{
    const std::string path = pom2test::tempPath("input-recording-wiring.pom2rec");
    std::string error, why;
    auto a = makeIIe(rom);
    frames(*a, 120);
    { auto st = a->lockState(); st.memory().setIic40ColumnSwitch(true); st.memory().setJoyportMode(2); }
    assert(startInputRecording(*a, error));
    type(*a, "PRINT 1\n");
    frames(*a, 20);
    assert(saveInputRecording(*a, path, why, error));
    InputRecordingFile file;
    assert(decodes(path, file));
    assert(file.entries.size() > 2 && file.entries[2].event.kind == InputEvent::Kind::Wiring &&
           file.entries[2].event.a == 1 && file.entries[2].event.b == 2);
    auto b = makeIIe(rom);
    frames(*b, 7);
    assert(playInputRecording(*b, path, error));
    {
        auto st = b->lockState();
        assert(st.memory().iic40ColumnSwitch() && st.memory().joyportMode() == 2 &&
               "the recording's wiring, not the playing host's");
    }
    for (int i = 0; i < 3000 && b->inputJournalMode() != EmulationController::InputJournalMode::Off; ++i)
        b->tickFrame();
    assert(!b->inputPlaybackDiverged());
    // An older recording (no Wiring entry) still loads and plays.
    file.entries.erase(file.entries.begin() + 2);
    std::vector<uint8_t> bytes;
    encodeInputRecording(file, bytes);
    std::error_code ec;
    assert(writeFileAtomic(std::filesystem::path(path), bytes.data(), bytes.size(), ec));
    assert(playsToTheEnd(rom, path) && "a recording made before the Wiring entry plays");
    std::printf("[ OK ] the //c 40/80 key and the joyport mode travel in the recording\n");

    // A wiring changed by hand ends the recording, which then plays to its end.
    assert(startInputRecording(*a, error));
    frames(*a, 10);
    { auto st = a->lockState(); a->noteWiringChangedLocked(); }
    assert(a->inputJournalMode() == EmulationController::InputJournalMode::Off);
    assert(a->inputRecordingEndedWaiting());
    assert(saveInputRecording(*a, path, why, error));
    assert(why.find("wiring") != std::string::npos);
    assert(playsToTheEnd(rom, path));
    std::printf("[ OK ] a wiring changed by hand ends the recording\n");

    // A held key auto-repeating: refused at start, accepted once released.
    a->memory().setKeyHeld(65, true);
    a->memory().queueKey('A');
    frames(*a, 1);
    assert(!startInputRecording(*a, error) && error.find("repeating") != std::string::npos);
    a->memory().setKeyHeld(65, false);
    assert(startInputRecording(*a, error));
    std::printf("[ OK ] a held key auto-repeating refuses to start a recording\n");

    // A save that cannot be written keeps the recording, held: a second
    // save, to a place that can be written, gets all of it.
    const std::string blocker = pom2test::tempPath("input-recording-not-a-dir");
    { std::FILE* f = std::fopen(blocker.c_str(), "wb"); assert(f); std::fclose(f); }
    frames(*a, 10);
    assert(!saveInputRecording(*a, blocker + "/rec.pom2rec", why, error));
    assert(error.find("kept") != std::string::npos);
    assert(a->inputRecordingEndedWaiting() && a->inputRecordingHeld());
    assert(saveInputRecording(*a, path, why, error) && "the kept recording is saved");
    assert(!a->inputRecordingHeld() && !a->inputRecordingEndedWaiting());
    assert(playsToTheEnd(rom, path));
    std::filesystem::remove(blocker);
    std::filesystem::remove(path);
    std::printf("[ OK ] a save that cannot be written keeps the recording\n");

    // Handed back while another recording runs: refused, and that recording
    // keeps the session it started from (it used to be overwritten first).
    assert(startInputRecording(*a, error));
    std::vector<uint8_t> oldSession;
    auto oldEntries = a->takeInputRecording(why, &oldSession);
    assert(!oldEntries.empty() && !oldSession.empty());
    frames(*a, 10);
    assert(startInputRecording(*a, error));
    const auto sessionNow = [&] { auto st = a->lockState(); return a->inputRecordingSessionLocked(); };
    const std::vector<uint8_t> running = sessionNow();
    assert(!running.empty() && running != oldSession);
    assert(!a->putBackInputRecording(std::move(oldEntries), why, std::move(oldSession)));
    assert(sessionNow() == running);
    frames(*a, 10);
    assert(saveInputRecording(*a, path, why, error));
    assert(sessionNow().empty());
    assert(playsToTheEnd(rom, path));
    std::filesystem::remove(path);
    std::printf("[ OK ] a take handed back late leaves the running recording's session alone\n");
}

void testHugePaste(const std::string& rom)
{
    const std::string path = pom2test::tempPath("input-recording-paste.pom2rec");
    std::string error, why;
    auto a = makeIIe(rom);
    frames(*a, 120);
    assert(startInputRecording(*a, error));
    // 2 MiB of "aé" (3 bytes of UTF-8), shifted so that the cut would fall
    // inside an "é".
    std::string big = "xy";
    while (big.size() < (2u << 20)) big += "a\xC3\xA9";
    a->memory().pasteText(big);
    assert(saveInputRecording(*a, path, why, error));
    InputRecordingFile file;
    assert(decodes(path, file) && "a paste far over the keyboard's queue keeps the file readable");
    bool found = false;
    for (const auto& t : file.entries) {
        if (t.event.kind != InputEvent::Kind::Paste) continue;
        found = true;
        const std::string& text = t.event.text;
        assert(text.size() >= Memory::kPasteMaxChars && text.size() <= 4 * Memory::kPasteMaxChars);
        assert(big.compare(0, text.size(), text) == 0);
        assert((static_cast<unsigned char>(big[text.size()]) & 0xC0) != 0x80 && "cut on a character boundary");
    }
    assert(found);
    std::filesystem::remove(path);
    std::printf("[ OK ] a 2 MiB paste is recorded as what the keyboard can take, cut on a character\n");
}

// Edit > Cancel pending paste is an input too: the replay stops typing where
// the user did, and what was typed after it is still in step.
void testCancelledPaste(const std::string& rom)
{
    const std::string path = pom2test::tempPath("input-recording-cancel.pom2rec");
    std::string error, why;
    auto a = makeIIe(rom);
    frames(*a, 120);
    assert(startInputRecording(*a, error));
    std::string lines;
    for (int i = 0; i < 40; ++i) lines += "PRINT 1234567890\r";
    a->memory().pasteText(lines);
    frames(*a, 60);
    a->memory().cancelPaste();
    frames(*a, 2);
    assert(a->memory().pendingPasteSize() == 0);
    a->memory().queueKey('A');
    frames(*a, 120);
    assert(saveInputRecording(*a, path, why, error));
    assert(playsToTheEnd(rom, path));
    std::filesystem::remove(path);
    std::printf("[ OK ] a cancelled paste replays as one\n");
}

void testZoneFreeClock()
{
#ifndef _WIN32
    const char* was = std::getenv("TZ");
    const std::string saved = was ? was : "";
    // A zone with summer time, written out (no tz database needed).
    setenv("TZ", "CET-1CEST,M3.5.0,M10.5.0/3", 1);
    tzset();
    static int context = 0;
    setHostTimeOverride([](void*) { return utcTime(0); }, &context);
    const std::time_t summer = 1782864000 + 12 * 3600;    // 2026-07-01 12:00 UTC
    std::tm fields = hostClockFromTime(summer);
    assert(fields.tm_hour == 12 && "the recording's clock is not converted through the host zone");
    assert(hostClockToTime(fields) == summer);
    std::tm set = utcTime(summer);
    set.tm_isdst = -1;                                     // as the clocks set a time
    assert(hostClockToTime(set) == summer && "no summer hour is taken off");
    setHostTimeOverride(nullptr, nullptr);
    std::tm local = hostClockFromTime(summer);
    assert(local.tm_hour == 14 && "with no recording, the clocks keep the host's local time");
    if (was) setenv("TZ", saved.c_str(), 1); else unsetenv("TZ");
    tzset();
    std::printf("[ OK ] under a recording's clock the clocks' arithmetic leaves the host zone out\n");
#endif
}

// ── The mouse baseline ────────────────────────────────────────────────────

void route(EmulationController& c, uint8_t x, uint8_t y, bool button)
{
    auto st = c.lockState();
    (void)c.routeHostMouseLocked(x, y, button);
}

uint32_t fileVersion(const std::vector<uint8_t>& bytes)
{
    return bytes[8] | (bytes[9] << 8) | (bytes[10] << 16) | (static_cast<uint32_t>(bytes[11]) << 24);
}

// A guest that polls the Mouse Card in slot 4 the way its firmware does —
// MOUSE_READ ($10) through the PIA, a read strobe per reply byte — and keeps
// X lo/hi, Y lo/hi and the status byte at $0300-$0304, forever. The card's
// position and button are then in the 64 KiB every fingerprint hashes.
void seatPollingMouseGuest(EmulationController& c)
{
    auto st = c.lockState();
    Memory& m = st.memory();
    auto card = std::make_unique<MouseCardAppleWin>(4);
    std::vector<uint8_t> rom(0x800);                 // never executed
    for (size_t i = 0; i < rom.size(); ++i) rom[i] = static_cast<uint8_t>(i * 7);
    assert(card->installRom(rom.data(), rom.size()));
    m.slotBus().plug(4, std::move(card));
    // Port B out; then MOUSE_SET $01 (mouse on, no interrupt).
    m.memWrite(0xC0C3, 0x00); m.memWrite(0xC0C2, 0xFF); m.memWrite(0xC0C3, 0x04);
    m.memWrite(0xC0C1, 0x00); m.memWrite(0xC0C0, 0xFF); m.memWrite(0xC0C1, 0x04);
    m.memWrite(0xC0C0, 0x01); m.memWrite(0xC0C2, 0x30); m.memWrite(0xC0C2, 0x10);
    static const uint8_t loop[] = {
        0xA9, 0x00, 0x8D, 0xC1, 0xC0,   // CRA = 0: DDRA
        0xA9, 0xFF, 0x8D, 0xC0, 0xC0,   // DDRA = out
        0xA9, 0x04, 0x8D, 0xC1, 0xC0,   // CRA: data
        0xA9, 0x10, 0x8D, 0xC0, 0xC0,   // PRA = MOUSE_READ
        0xA9, 0x30, 0x8D, 0xC2, 0xC0,   // PB5 up ...
        0xA9, 0x10, 0x8D, 0xC2, 0xC0,   // ... and down: the command is taken
        0xA9, 0x00, 0x8D, 0xC1, 0xC0,   // CRA = 0
        0x8D, 0xC0, 0xC0,               // DDRA = in
        0xA9, 0x04, 0x8D, 0xC1, 0xC0,   // CRA: data
        0xA2, 0x00,                     // LDX #0
        0xAD, 0xC0, 0xC0,               // rd: LDA PRA
        0x9D, 0x00, 0x03,               // STA $0300,X
        0xA9, 0x00, 0x8D, 0xC2, 0xC0,   // PB4 down: the next reply byte
        0xA9, 0x10, 0x8D, 0xC2, 0xC0,   // PB4 up
        0xE8, 0xE0, 0x05, 0xD0, 0xEB,   // INX / CPX #5 / BNE rd
        0x4C, 0x00, 0x60,               // JMP $6000
    };
    for (size_t i = 0; i < sizeof loop; ++i)
        m.writeRamUnchecked(static_cast<uint16_t>(0x6000 + i), loop[i]);
    st.cpu().setProgramCounter(0x6000);
}

std::array<uint8_t, 5> mouseHoles(EmulationController& c)
{
    auto st = c.lockState();
    std::array<uint8_t, 5> r{};
    for (size_t i = 0; i < r.size(); ++i) r[i] = st.memory().peekCpuView(static_cast<uint16_t>(0x300 + i));
    return r;
}

// Plays `path` on a fresh //e whose host pointer stands elsewhere and keeps
// moving (button too) through the whole playback. True: finished on every
// fingerprint. `holes`: what the guest last read off the mouse.
bool playsUnderAMovingPointer(const std::string& rom, const std::string& path,
                              std::array<uint8_t, 5>* holes = nullptr)
{
    auto b = makeIIe(rom);
    frames(*b, 7);
    route(*b, 200, 150, false);                 // no mouse here yet: just the host's counters
    std::string error;
    if (!playInputRecording(*b, path, error)) {
        std::printf("  not played: %s\n", error.c_str());
        return false;
    }
    for (int i = 0; i < 3000 && b->inputJournalMode() != EmulationController::InputJournalMode::Off; ++i) {
        route(*b, static_cast<uint8_t>(200 + i * 13), static_cast<uint8_t>(150 - i * 5), (i & 2) != 0);
        b->tickFrame();
    }
    std::printf("  playback: %s\n", b->inputJournalStatus().c_str());
    if (holes) {
        // The position, as the guest last stored it (the status byte goes on
        // living after the end: the live button is the mouse's again).
        *holes = mouseHoles(*b);
    }
    return b->inputJournalMode() == EmulationController::InputJournalMode::Off &&
           !b->inputPlaybackDiverged() &&
           b->inputJournalStatus().find("finished") != std::string::npos;
}

void testMouseBaseline(const std::string& rom)
{
    const std::string path = pom2test::tempPath("input-recording-mouse.pom2rec");
    std::string error, why;
    auto a = makeIIe(rom);
    frames(*a, 120);
    seatPollingMouseGuest(*a);
    frames(*a, 2);                              // the card primes on the host's counters
    route(*a, 50, 20, true);                    // the pointer moves, the button goes down:
    frames(*a, 5);                              // the recording starts mid-drag
    assert(startInputRecording(*a, error));
    route(*a, 60, 25, true);                    // falls on the recording's first cycle
    frames(*a, 6);
    route(*a, 70, 25, true);
    frames(*a, 6);
    route(*a, 70, 25, false);
    frames(*a, 6);
    route(*a, 75, 31, false);
    frames(*a, 12);
    const auto recorded = mouseHoles(*a);
    assert(saveInputRecording(*a, path, why, error));

    std::vector<uint8_t> bytes;
    assert(readSnapshotFileBytes(path, bytes, error));
    assert(fileVersion(bytes) == 2);
    InputRecordingFile file;
    assert(decodes(path, file));
    const InputEvent& start = file.entries[0].event;
    assert(start.kind == InputEvent::Kind::Start);
    assert(start.c == 1);                       // the button held at the start
    assert(start.b == packMouseBaseline(50, 20));
    std::array<uint8_t, 5> played{};
    assert(playsUnderAMovingPointer(rom, path, &played) &&
           "the baseline makes the playback stand on every fingerprint, whatever the host's pointer");
    for (int i = 0; i < 4; ++i) assert(played[size_t(i)] == recorded[size_t(i)]);
    std::printf("[ OK ] a mouse recording (from mid-drag) plays on every fingerprint under another, moving pointer\n");

    // The control: the same recording with its baseline replaced by the
    // playing host's pointer — what a playback that ignored the baseline
    // would start from. It leaves the recording: the baseline is what made
    // the run above match.
    file.entries[0].event.b = packMouseBaseline(200, 150);
    file.entries[0].event.c = 0;
    encodeInputRecording(file, bytes);
    std::error_code ec;
    assert(writeFileAtomic(std::filesystem::path(path), bytes.data(), bytes.size(), ec));
    assert(!playsUnderAMovingPointer(rom, path) && "from the playing host's counters it leaves the recording");
    std::printf("[ OK ] started from the playing host's pointer instead, it leaves the recording\n");

    // The codec: one version, a damaged baseline refused.
    InputRecordingFile back;
    file.entries[0].event.b = packMouseBaseline(50, 20);
    file.entries[0].event.c = 1;
    encodeInputRecording(file, bytes);
    assert(fileVersion(bytes) == 2);
    assert(decodeInputRecording(bytes, back, error));
    bytes[8] = 1;
    assert(!decodeInputRecording(bytes, back, error) && "another version is refused");
    assert(error.find("record it again") != std::string::npos);
    file.entries[0].event.c = 2;
    encodeInputRecording(file, bytes);
    assert(!decodeInputRecording(bytes, back, error) && "a button that is not 0/1 is refused");
    file.entries[0].event.c = 1;
    file.entries[0].event.b = 0x10000;
    encodeInputRecording(file, bytes);
    assert(!decodeInputRecording(bytes, back, error) && "a baseline past two 8-bit counters is refused");
    std::filesystem::remove(path);
    std::printf("[ OK ] the baseline's codec: one version, a damaged baseline refused\n");
}

// The 68705 card and the //c IOU mouse: the same seeding at both ends, read
// off their host shadows (their guests would need Apple's firmware).
void testMouseBaselineOtherModels(const std::string& rom)
{
    const std::string path = pom2test::tempPath("input-recording-mouse-models.pom2rec");
    for (int model = 0; model < 2; ++model) {
        std::string error, why;
        auto a = makeIIe(rom);
        frames(*a, 120);
        {
            auto st = a->lockState();
            if (model == 0) {
                std::vector<uint8_t> slot(0x800, 0x60), mcu(0x800, 0x9D);   // NOPs ...
                mcu[0x100] = 0x20; mcu[0x101] = 0xFE;                      // ... BRA *
                mcu[0x7FE] = 0x01; mcu[0x7FF] = 0x00;                      // reset → $0100
                auto card = std::make_unique<MouseCard>(4);
                assert(card->installRoms(slot.data(), slot.size(), mcu.data(), mcu.size()));
                card->onReset();
                st.memory().slotBus().plug(4, std::move(card));
            } else {
                st.memory().slotBus().plug(4, std::make_unique<IIcMouse>(4));
            }
        }
        route(*a, 33, 44, true);
        frames(*a, 2);
        assert(startInputRecording(*a, error));
        frames(*a, 3);
        route(*a, 35, 44, true);
        frames(*a, 3);
        assert(saveInputRecording(*a, path, why, error));
        InputRecordingFile file;
        assert(decodes(path, file));
        assert(file.entries[0].event.c == 1);
        assert(file.entries[0].event.b == packMouseBaseline(33, 44));

        // What the mouse holds as the host's counters and button.
        struct Host { int x, y; bool button; };
        auto host = [&](EmulationController& c) {
            auto st = c.lockState();
            SlotPeripheral* p = st.memory().slotBus().peripheral(4);
            if (auto* lle = dynamic_cast<MouseCard*>(p)) {
                std::vector<uint8_t> in; lle->appendSdkInput(in);
                return Host{in[2], in[3], in[4] != 0};     // hostSetX_, hostSetY_, button
            }
            auto* iic = dynamic_cast<IIcMouse*>(p);
            assert(iic);
            return Host{iic->hostCounterX(), iic->hostCounterY(), iic->sdkHostButton()};
        };
        auto b = makeIIe(rom);
        // The //c IOU mouse on this bare //e is a test bench, not a machine:
        // a session REBUILD refuses to build that plan (slotPlanFits, bug
        // hunt 2026-12-22 round 3), so the playing machine holds the same
        // card and the recording's session loads in place.
        if (model == 1) {
            auto st = b->lockState();
            st.memory().slotBus().plug(4, std::make_unique<IIcMouse>(4));
        }
        frames(*b, 7);
        route(*b, 99, 11, false);
        assert(playInputRecording(*b, path, error));
        Host h = host(*b);
        assert(h.x == 33 && h.y == 44 && h.button && "the playback starts from the recorded baseline");
        for (int i = 0; i < 3000 && b->inputJournalMode() != EmulationController::InputJournalMode::Off; ++i) {
            route(*b, 120, 7, false);           // the live pointer: never heard while it plays
            b->tickFrame();
            if (b->inputJournalMode() != EmulationController::InputJournalMode::Off) {
                h = host(*b);
                assert((h.x == 33 || h.x == 35) && h.y == 44 && h.button);
            }
        }
        assert(!b->inputPlaybackDiverged() && b->inputJournalStatus().find("finished") != std::string::npos);
        h = host(*b);
        assert(h.x == 120 && h.y == 7 && !h.button && "after it, the live pointer, with no jump");
        std::filesystem::remove(path);
    }
    std::printf("[ OK ] the 68705 and //c IOU mice take the baseline too, and the live pointer back after\n");
}

// 2026-12-01. A playback applied the recording's Clock entries whole, paced
// clocks included: recorded at x1 and played at x4, every sound source was
// told k = 1 while the worker burned four times the cycles (three quarters
// of the audio dropped), and a speed-menu change during the playback never
// reached them. The machine clock stays the recording's; the pacing k is the
// playing host's, from the start and when it changes — and the fingerprints
// still hold, since the guest cannot tell k (the host-pacing law).
void testPlaybackKeepsTheLivePacing(const std::string& rom)
{
    const std::string path = pom2test::tempPath("input-recording-pacing.pom2rec");
    const int x1 = POM2_TIMING_NTSC.cyclesPerFrame;
    auto a = makeIIe(rom);
    frames(*a, 120);
    std::string error, why;
    assert(startInputRecording(*a, error));
    type(*a, "PRINT 6*7\n");
    frames(*a, 40);
    assert(screenHas(*a, "42"));
    assert(saveInputRecording(*a, path, why, error));

    auto b = makeIIe(rom);
    frames(*b, 7);
    b->setCyclesPerFrame(4 * x1);               // the playing host's speed menu: x4
    assert(playInputRecording(*b, path, error));
    const auto k = [&] { return b->emulatedCpuClockHz() / b->machineCpuClockHz(); };
    std::printf("  k at the start of an x4 playback of an x1 recording: %.6f\n", k());
    assert(std::fabs(k() - 4.0) < 1e-9 && "the recorded x1 does not override the live x4");
    bool slowed = false;
    for (int i = 0; i < 3000 && b->inputJournalMode() != EmulationController::InputJournalMode::Off; ++i) {
        if (i == 5) { b->setCyclesPerFrame(2 * x1); slowed = true; }
        b->tickFrame();
        if (slowed) assert(std::fabs(k() - 2.0) < 1e-9 && "a speed change during the playback is heard");
    }
    assert(slowed);
    std::printf("  playback: %s\n", b->inputJournalStatus().c_str());
    assert(!b->inputPlaybackDiverged() && b->inputJournalStatus().find("finished") != std::string::npos);
    assert(screenHas(*b, "42"));
    std::filesystem::remove(path);
    std::printf("[ OK ] a playback keeps the playing host's pacing, and every fingerprint\n");
}

} // namespace

// A playback's end or a Step Back landing releases the modifier wires the
// past held; it counts the release, so the UI re-publishes what the host
// still holds (bug hunt 2026-12-09: a modifier still held read released
// until pressed again — the wires are published only on a change).
void testReleaseHostLevelsCounts()
{
    EmulationController ctrl;
    Memory& mem = ctrl.memory();
    mem.setIIEMode(true);
    mem.setOpenAppleKey(true);
    assert((mem.memRead(0xC061) & 0x80) && "Open-Apple down");
    const uint64_t before = ctrl.hostLevelsReleased();
    ctrl.releaseHostLevels(mem);
    assert(!(mem.memRead(0xC061) & 0x80) && "released");
    assert(ctrl.hostLevelsReleased() == before + 1 && "and counted, for the UI to re-publish");
}

// A held key that typed nothing (a ][+ Delete, a dead key) does not take
// the auto-repeat of a character injected after it (the on-screen keyboard,
// a gamepad button, the kiosk band): live, and in the replay, whose Key
// entry says where its character came from (b = KeySource, Keyboard.h).
void testInjectedKeyArmsNoRepeat(const std::string& rom)
{
    const std::string path = pom2test::tempPath("input-recording-injected.pom2rec");
    std::string error, why;
    auto a = makeIIe(rom);
    frames(*a, 120);
    a->memory().setKeyHeld(300, true);                       // typed nothing
    a->memory().queueKey('Q', pom2::KeySource::Injected);
    frames(*a, 2);
    assert(!a->memory().keyRepeating() && "an injected character arms no repeat");
    a->memory().setKeyHeld(300, false);
    assert(startInputRecording(*a, error));
    a->memory().setKeyHeld(301, true);
    a->memory().queueKey('Q', pom2::KeySource::Injected);
    frames(*a, 2);
    assert(!a->memory().keyRepeating());
    frames(*a, 60);                                          // past the //e's 32-48 frames
    a->memory().setKeyHeld(301, false);
    a->memory().setKeyHeld(302, true);                       // a key's own character
    a->memory().queueKey('W');
    frames(*a, 2);
    assert(a->memory().keyRepeating() && "the held key's character still repeats");
    a->memory().setKeyHeld(302, false);
    frames(*a, 10);
    assert(saveInputRecording(*a, path, why, error));
    InputRecordingFile file;
    assert(decodes(path, file));
    int injected = 0, typed = 0;
    for (const auto& t : file.entries)
        if (t.event.kind == InputEvent::Kind::Key) ++(t.event.b == 1 ? injected : typed);
    assert(injected == 1 && typed == 1);
    assert(playsToTheEnd(rom, path));
    std::filesystem::remove(path);
    std::printf("[ OK ] an injected character arms no repeat, live and replayed\n");
}

// A character a serial card typed keeps its mark through the recording: the
// card may still take it back when the program reads the port itself.
void testCardCharacterKeepsItsMark()
{
    struct Tap : pom2::InputTap {
        std::vector<InputEvent> events;
        bool takeInput(const InputEvent& e) override { events.push_back(e); return true; }
    };
    for (const bool fromCard : {true, false}) {
        Tap tap;
        Memory mem;
        mem.setInputTap(&tap);
        mem.pasteKeyStream("A", 1, fromCard);
        mem.setInputTap(nullptr);
        assert(tap.events.size() == 1);
        mem.applyInput(tap.events[0]);
        mem.takeBackStreamKey('A');
        assert(((mem.memRead(0xC000) & 0x80) == 0) == fromCard);
    }
}

int main()
{
    testCodec();
    testCardCharacterKeepsItsMark();
    testZoneFreeClock();
    testReleaseHostLevelsCounts();
    const std::string rom = findResource("roms/apple2e.rom");
    if (rom.empty()) {
        std::printf("SKIP input_recording: needs roms/apple2e.rom\n");
        return 77;
    }
    testRecordAndPlay(rom);
    testEndedAfterTheFact(rom);
    testCassetteEndsTheRecording(rom);
    testStartLevels(rom);
    testHugePaste(rom);
    testCancelledPaste(rom);
    testInjectedKeyArmsNoRepeat(rom);
    testWiringAndKeptSaves(rom);
    testMouseBaseline(rom);
    testMouseBaselineOtherModels(rom);
    testPlaybackKeepsTheLivePacing(rom);
    std::printf("input_recording: all assertions passed\n");
    return 0;
}
