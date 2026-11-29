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
//      change made by hand — is saved readable and plays to its end;
//   6. the game port's levels at the start travel in the recording (and a
//      recording without them, as made before 2026-11-29, still plays);
//   7. a paste far over what the keyboard takes keeps the file readable;
//   8. while a recording's clock is in place, the clocks' arithmetic
//      leaves the host's time zone out.

#include "EmulationController.h"
#include "HostClock.h"
#include "InputRecording.h"
#include "ResourcePaths.h"
#include "SessionFiles.h"
#include "SnapshotIO.h"
#include "SystemProfile.h"
#include "AtomicFileReplace.h"
#include "TestTempPath.h"

#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <memory>
#include <string>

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
    for (int k = static_cast<int>(InputEvent::Kind::Key); k <= static_cast<int>(InputEvent::Kind::Start); ++k) {
        TimedInput t;
        t.cycle = 1000u + static_cast<uint64_t>(k) * 7u;
        t.event.kind = static_cast<InputEvent::Kind>(k);
        t.event.a = -k; t.event.b = k * 3; t.event.c = 1;
        t.event.hz = 1022727.0 * k; t.event.stockHz = 1.5; t.event.machineHz = 2.25; t.event.ratio = 4.0;
        t.event.hash = 0x0123456789ABCDEFULL ^ static_cast<uint64_t>(k);
        t.event.when = -1234567 * k;
        t.event.text = std::string(static_cast<size_t>(k), 'x');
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
    assert(playInputRecording(*b, path, error));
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

    // One key changed: '6' becomes '7'. The playback must say it left.
    std::vector<uint8_t> bytes;
    assert(readSnapshotFileBytes(path, bytes, error));
    InputRecordingFile file;
    assert(decodeInputRecording(bytes, file, error));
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

    // A recording made before the levels were stored: its Start has no text.
    // It still plays — on the playing host's levels, as it always did.
    file.entries[0].event.text.clear();
    std::vector<uint8_t> bytes;
    encodeInputRecording(file, bytes);
    std::error_code ec;
    assert(writeFileAtomic(std::filesystem::path(path), bytes.data(), bytes.size(), ec));
    assert(playsToTheEnd(rom, path, /*paddle0=*/77) && "a recording without levels still plays");
    std::filesystem::remove(path);
    std::printf("[ OK ] a recording without them (before 2026-11-29) still plays on the host's levels\n");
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

} // namespace

int main()
{
    testCodec();
    testZoneFreeClock();
    const std::string rom = findResource("roms/apple2e.rom");
    if (rom.empty()) {
        std::printf("SKIP input_recording: needs roms/apple2e.rom\n");
        return 77;
    }
    testRecordAndPlay(rom);
    testEndedAfterTheFact(rom);
    testStartLevels(rom);
    testHugePaste(rom);
    std::printf("input_recording: all assertions passed\n");
    return 0;
}
