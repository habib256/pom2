// POM2 — GPL-3.0-or-later
#include "InputRecording.h"

#include "AtomicFileReplace.h"
#include "EmulationController.h"
#include "ResourcePaths.h"
#include "SessionArchive.h"
#include "SessionLoadQueue.h"
#include "SessionMachine.h"
#include "SessionSnapshot.h"
#include "SnapshotIO.h"
#include "Utf8Path.h"

#include <cstring>
#include <ctime>
#include <filesystem>
#include <system_error>

namespace pom2 {
namespace {

constexpr char kMagic[8] = {'P', 'O', 'M', '2', 'I', 'N', 'P', 'T'};
// One format, no older reading path: a file of another version is refused.
// In version 2 the Start entry always carries its game port and keyboard
// levels and the mouse baseline (1, without them, was never in users' hands).
// The Wiring kind was added without a bump: older version-2 files still read.
constexpr uint32_t kVersion = 2;
constexpr uint32_t kMaxEntries = kMaxRecordedEntries;
constexpr uint32_t kMaxText = 1u << 20;

void putU8(std::vector<uint8_t>& o, uint8_t v) { o.push_back(v); }
void putU32(std::vector<uint8_t>& o, uint32_t v) { for (int i = 0; i < 4; ++i) o.push_back(static_cast<uint8_t>(v >> (8 * i))); }
void putU64(std::vector<uint8_t>& o, uint64_t v) { for (int i = 0; i < 8; ++i) o.push_back(static_cast<uint8_t>(v >> (8 * i))); }
void putF64(std::vector<uint8_t>& o, double v) { uint64_t u; std::memcpy(&u, &v, 8); putU64(o, u); }

struct Reader {
    const std::vector<uint8_t>& b;
    size_t at = 0;
    bool ok = true;
    bool need(size_t n) { if (b.size() - at < n || at > b.size()) ok = false; return ok; }
    uint8_t u8() { if (!need(1)) return 0; return b[at++]; }
    uint32_t u32() { if (!need(4)) return 0; uint32_t v = 0; for (int i = 0; i < 4; ++i) v |= static_cast<uint32_t>(b[at++]) << (8 * i); return v; }
    uint64_t u64() { if (!need(8)) return 0; uint64_t v = 0; for (int i = 0; i < 8; ++i) v |= static_cast<uint64_t>(b[at++]) << (8 * i); return v; }
    double f64() { const uint64_t u = u64(); double v; std::memcpy(&v, &u, 8); return v; }
};

} // namespace

bool encodeInputRecording(const InputRecordingFile& file, std::vector<uint8_t>& out)
{
    // Check both the per-field limits and the reader's total budget before
    // changing the destination or narrowing any lengths to 32 bits.
    if (file.session.size() > kMaxSessionBytes || file.entries.size() > kMaxEntries) return false;
    uint64_t size = 20 + file.session.size() + kRecordedEntryBytes * file.entries.size();
    if (size > kMaxRecordingFileBytes) return false;
    for (const auto& t : file.entries) {
        if (t.event.text.size() > kMaxText) return false;
        size += t.event.text.size();
        if (size > kMaxRecordingFileBytes) return false;
    }
    out.clear();
    out.reserve(static_cast<size_t>(size));
    out.insert(out.end(), kMagic, kMagic + 8);
    putU32(out, kVersion);
    putU32(out, static_cast<uint32_t>(file.session.size()));
    out.insert(out.end(), file.session.begin(), file.session.end());
    putU32(out, static_cast<uint32_t>(file.entries.size()));
    for (const TimedInput& t : file.entries) {
        const InputEvent& e = t.event;
        putU64(out, t.cycle);
        putU8(out, static_cast<uint8_t>(e.kind));
        putU32(out, static_cast<uint32_t>(e.a));
        putU32(out, static_cast<uint32_t>(e.b));
        putU32(out, static_cast<uint32_t>(e.c));
        putF64(out, e.hz); putF64(out, e.stockHz); putF64(out, e.machineHz); putF64(out, e.ratio);
        putU64(out, e.hash);
        putU64(out, static_cast<uint64_t>(e.when));
        putU32(out, static_cast<uint32_t>(e.text.size()));
        out.insert(out.end(), e.text.begin(), e.text.end());
    }
    return true;
}

bool decodeInputRecording(const std::vector<uint8_t>& bytes, InputRecordingFile& result,
                          std::string& error)
{
    result = {};
    error.clear();
    InputRecordingFile out;
    if (bytes.size() > kMaxRecordingFileBytes) {
        error = "input recording exceeds 256 MiB"; return false;
    }
    if (bytes.size() < 16 || std::memcmp(bytes.data(), kMagic, 8) != 0) {
        error = "not a POM2 input recording"; return false;
    }
    Reader r{bytes, 8};
    if (const uint32_t version = r.u32(); version != kVersion) {
        error = "an input recording of format version " + std::to_string(version) +
                ", which this POM2 does not read (it reads version " + std::to_string(kVersion) +
                ") — record it again";
        return false;
    }
    const uint32_t sessionLen = r.u32();
    if (!r.need(sessionLen) || sessionLen > kMaxSessionBytes) { error = "truncated recording (session)"; return false; }
    out.session.assign(bytes.begin() + static_cast<std::ptrdiff_t>(r.at),
                       bytes.begin() + static_cast<std::ptrdiff_t>(r.at + sessionLen));
    r.at += sessionLen;
    const uint32_t count = r.u32();
    // An entry is at least kMinEntryBytes on disk, so the file's own length
    // bounds the count: a corrupt one must not reserve gigabytes (length_error
    // on a 32-bit build, from a drop callback).
    constexpr std::size_t kMinEntryBytes = kRecordedEntryBytes;
    if (!r.ok || count > kMaxEntries || count > (bytes.size() - r.at) / kMinEntryBytes) {
        error = "truncated recording (entries)"; return false;
    }
    out.entries.reserve(count);
    uint64_t lastCycle = 0;
    for (uint32_t i = 0; i < count; ++i) {
        TimedInput t;
        t.cycle = r.u64();
        const uint8_t kind = r.u8();
        InputEvent& e = t.event;
        e.a = static_cast<int32_t>(r.u32());
        e.b = static_cast<int32_t>(r.u32());
        e.c = static_cast<int32_t>(r.u32());
        e.hz = r.f64(); e.stockHz = r.f64(); e.machineHz = r.f64(); e.ratio = r.f64();
        e.hash = r.u64();
        e.when = static_cast<int64_t>(r.u64());
        const uint32_t len = r.u32();
        if (!r.ok || len > kMaxText || !r.need(len)) { error = "truncated recording (entry)"; return false; }
        e.text.assign(reinterpret_cast<const char*>(bytes.data() + r.at), len);
        r.at += len;
        e.kind = static_cast<InputEvent::Kind>(kind);
        if (!inputDeviceFieldsAreSane(e)) {
            error = "unknown recording entry or invalid input device value"; return false;
        }
        if (e.kind == InputEvent::Kind::Start &&
            (e.b < 0 || e.b > 0xFFFF || e.c < 0 || e.c > 1 || e.text.empty() ||
             !startClockIsSane(e))) {
            error = "an input recording whose start (mouse baseline, levels, clock) is damaged"; return false;
        }
        if (e.kind == InputEvent::Kind::Wiring && !wiringEntryIsSane(e)) {
            error = "an input recording with a damaged game-port wiring"; return false;
        }
        if (e.kind == InputEvent::Kind::Clock && !clockEntryIsSane(e)) {
            error = "an input recording with a damaged change of speed"; return false;
        }
        if (t.cycle < lastCycle) { error = "an input recording whose entries go back in time"; return false; }
        lastCycle = t.cycle;
        out.entries.push_back(std::move(t));
    }
    if (!r.ok) { error = "truncated recording"; return false; }
    if (r.at != bytes.size()) { error = "unexpected data after recording entries"; return false; }
    result = std::move(out);
    return true;
}

bool startInputRecording(EmulationController& controller, std::string& error)
{
    // `error` is the failure signal below: one left by an earlier call would
    // discard a recording that has started.
    error.clear();
    SessionArchive captured;
    {
        auto state = controller.lockState();
        if (!controller.beginInputRecordingLocked(error)) return false;
        // The same lock hold: the session and the recording's first entry
        // describe one cycle.
        if (!captureSession(captured, state.cpu(), state.memory(), controller.machineId(), error) ||
            !controller.cassette().appendSessionState(captured.cassette, error)) {
            controller.endInputJournalLocked("the machine's session could not be captured");
        }
    }
    if (!error.empty()) {
        std::string why;
        (void)controller.takeInputRecording(why);   // discard it
        return false;
    }
    std::vector<uint8_t> bytes;
    if (!encodeSessionArchive(captured, bytes, error)) {
        {
            auto state = controller.lockState();
            controller.endInputJournalLocked("the machine's session could not be encoded");
        }
        std::string why;
        (void)controller.takeInputRecording(why);
        return false;
    }
    {   // the recording runs already: the worker reads this under the lock
        auto state = controller.lockState();
        controller.inputRecordingSessionLocked() = std::move(bytes);
    }
    return true;
}

namespace {

bool saveRecording(EmulationController& controller, const std::string& path,
                   std::string& why, std::string& error, std::string* createdPath)
{
    InputRecordingFile file;
    file.entries = controller.takeInputRecording(why, &file.session);
    if (file.entries.empty()) { error = "there is no recording to save"; return false; }
    std::vector<uint8_t> bytes;
    if (!encodeInputRecording(file, bytes)) {
        error = "the recording exceeds the file format limits";
        if (controller.putBackInputRecording(std::move(file.entries), why, std::move(file.session)))
            error += " - the recording was kept in memory";
        return false;
    }
    std::error_code ec;
    const auto requested = pom2::fsPath(path);
    auto candidate = requested;
    for (unsigned suffix = 2;; ++suffix) {
        if (writeFileAtomic(candidate, bytes.data(), bytes.size(), ec, !createdPath)) {
            if (createdPath) *createdPath = pom2::utf8(candidate);
            return true;
        }
        if (!createdPath || ec != std::errc::file_exists) break;
        candidate = requested.parent_path() /
            pom2::fsPath(pom2::utf8(requested.stem()) + "-" + std::to_string(suffix) +
                         pom2::utf8(requested.extension()));
    }
    error = "the recording could not be written: " + ec.message();
    // Keep the take available for File > Save the last recording or at quit.
    if (controller.putBackInputRecording(std::move(file.entries), why, std::move(file.session)))
        error += " - it is kept: File > Save the last recording tries again";
    return false;
}

} // namespace

bool saveInputRecording(EmulationController& controller, const std::string& path,
                        std::string& why, std::string& error)
{
    return saveRecording(controller, path, why, error, nullptr);
}

bool saveNewInputRecording(EmulationController& controller, std::string& path,
                           std::string& why, std::string& error)
{
    return saveRecording(controller, path, why, error, &path);
}

bool playInputRecording(EmulationController& controller, const std::string& path,
                        std::string& error)
{
    if (controller.inputJournalMode() != EmulationController::InputJournalMode::Off) {
        error = "A recording or a playback is already running.";
        return false;
    }
    std::vector<uint8_t> bytes;
    if (!readSnapshotFileBytes(path, bytes, error, kMaxRecordingFileBytes)) return false;
    InputRecordingFile file;
    if (!decodeInputRecording(bytes, file, error)) return false;
    SessionArchive session;
    if (!decodeSessionArchive(file.session, session, error)) return false;
    {
        auto state = controller.lockState();
        if (!controller.validateInputPlaybackStartLocked(file.entries, error)) return false;
    }
    // The worker stays parked from the session load to the playback's start:
    // the load releases the state lock before beginInputPlaybackLocked takes
    // it again, and a slice run in between would move the machine off the
    // recording's first cycle (playback refused). Not under the lock: the
    // load does file and UI work of its own.
    const bool wasRunning = controller.getMode() == EmulationController::Mode::Running;
    controller.stop();
    auto refuse = [&] {
        if (wasRunning) controller.setMode(EmulationController::Mode::Running);
        return false;
    };
    // The session load the user knows (File ▸ Open session): on the
    // desktop it goes through the UI's own queue, which rebuilds the panels.
    const bool loaded = controller.sessionLoadQueue()
        ? controller.sessionLoadQueue()->load(session, error)
        : reconstructSession(controller, session, error);
    if (!loaded) return refuse();
    {
        auto state = controller.lockState();
        if (!controller.beginInputPlaybackLocked(std::move(file.entries), error)) return refuse();
    }
    controller.setMode(EmulationController::Mode::Running);
    return true;
}

std::string newInputRecordingPath()
{
    std::error_code ec;
    const std::filesystem::path dir = userDataDir() / "recordings";
    std::filesystem::create_directories(dir, ec);
    const std::time_t now = std::time(nullptr);
    std::tm local{};
#if defined(_WIN32)
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    char name[64];
    std::strftime(name, sizeof name, "rec-%Y%m%d-%H%M%S.pom2rec", &local);
    return pom2::utf8(dir / name);
}

} // namespace pom2
