// The lock rule, measured — bug hunt #11.
//
// CLAUDE.md: never hold stateMutex across file I/O. The two-phase mount moved
// the INCOMING read off the lock; the write-back of the medium being
// replaced stayed inside phase 2 (adoptImage / loadImage begin with
// saveDirty()), so "Mount" over a dirty 32 MiB image, the SmartPort panel's
// eject and a 3.5" mount over a dirty unit each held the lock for 115-180 ms
// with the CPU worker and the paint thread stopped. A contender thread
// samples lockState() latency while each command runs on an 8 MiB dirty
// image: 34-39 ms before the fix, under a millisecond after; the floor here
// is one PAL frame.
//
// On a loaded machine the contender itself can be descheduled for longer than
// that, so a case is run up to 5 times on a fresh dirty fill and its SMALLEST
// worst wait is judged: real I/O under the lock shows in every attempt.

#include "TestTempPath.h"
#include "TestTimeScale.h"
#include "EmulationController.h"
#include "MediaWritePolicy.h"
#include "Settings.h"
#include "SlotBus.h"
#include "SmartPortCard.h"
#include "SmartPortHdvUnit.h"
#include "SmartPort35Unit.h"
#include "SmartPort_ImGui.h"
#include "StorageCoordinator.h"
#include "Disk35Image.h"

#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using clk = std::chrono::steady_clock;

namespace {

constexpr long long kFloorUs = 20'000;   // one PAL frame

std::string writeImage(const fs::path& dir, const char* name, std::size_t bytes)
{
    const fs::path p = dir / name;
    std::vector<uint8_t> c(bytes, 0);
    std::ofstream s(p, std::ios::binary | std::ios::trunc);
    s.write(reinterpret_cast<const char*>(c.data()), static_cast<std::streamsize>(c.size()));
    return p.string();
}

struct Sample {
    long long waitUs;    // the worst single wait for the lock
    long long gapUs;     // the worst time between two acquisitions
    long long totalUs;
};

struct Contender {
    EmulationController& c;
    std::atomic<bool> stop{false};
    std::atomic<long long> maxWaitUs{0};
    std::atomic<long long> maxGapUs{0};
    std::atomic<long long> rounds{0};
    std::thread th;
    explicit Contender(EmulationController& ctrl) : c(ctrl) {
        th = std::thread([this] {
            const auto raise = [](std::atomic<long long>& worst, clk::duration d) {
                const long long us = std::chrono::duration_cast<std::chrono::microseconds>(d).count();
                long long cur = worst.load();
                while (us > cur && !worst.compare_exchange_weak(cur, us)) {}
            };
            auto last = clk::now();
            while (!stop.load()) {
                const auto t0 = clk::now();
                { auto st = c.lockState(); (void)st; }
                const auto t1 = clk::now();
                raise(maxWaitUs, t1 - t0);
                raise(maxGapUs, t1 - last);
                last = t1;
                ++rounds;
                std::this_thread::sleep_for(std::chrono::microseconds(200));
            }
        });
    }
    ~Contender() { stop = true; th.join(); }

    void waitRounds(long long n)
    {
        const long long target = rounds.load() + n;
        const auto deadline = clk::now() + std::chrono::seconds(30 * pom2test::timeScale());
        while (rounds.load() < target) {
            assert(clk::now() < deadline && "the contender never got the lock");
            std::this_thread::sleep_for(std::chrono::microseconds(200));
        }
    }
    /// The contender is running: measure from here.
    void begin() { waitRounds(1); maxWaitUs = 0; maxGapUs = 0; }
    /// Two rounds: the one in flight when the operation ended is recorded.
    Sample finish(long long totalUs)
    {
        waitRounds(2);
        return {maxWaitUs.load(), maxGapUs.load(), totalUs};
    }
};

/// Returns the fill byte written, so a case can check it reached the file.
uint8_t dirtyUnit(pom2::SmartPortUnit* u, uint32_t blocks)
{
    // A different byte every call. The cases share big.hdv, and case A's
    // mount flushes its 0xA5 blocks into it: with a fixed fill every later
    // case wrote bytes the file already held, nothing went dirty, and B and
    // C measured an eject / mount with nothing to save (bug hunt 2026-11-01).
    static uint8_t fill = 0xA5;
    const uint8_t used = fill++;
    std::vector<uint8_t> buf(512, used);
    for (uint32_t i = 0; i < blocks; ++i) u->writeBlock(i, buf.data());
    assert(u->hasUnsavedChanges() && "the case has something to save");
    return used;
}

/// The first and last dirtied byte of the image file. A case that times an
/// operation must also check the operation HAPPENED: a no-op measures 0 us
/// and passes the floor (bug hunt 2026-11-01 round 2, test quality item 6;
/// B and C discarded their results).
bool fileHolds(const std::string& path, uint32_t blocks, uint8_t fill)
{
    std::ifstream f(path, std::ios::binary);
    char first = 0, last = 0;
    if (!f.seekg(0) || !f.get(first)) return false;
    if (!f.seekg(static_cast<std::streamoff>(blocks) * 512 - 1) || !f.get(last)) return false;
    return static_cast<uint8_t>(first) == fill && static_cast<uint8_t>(last) == fill;
}

pom2::SmartPortCard* plugSmartPort(EmulationController& ctrl)
{
    auto st = ctrl.lockState();
    auto card = std::make_unique<pom2::SmartPortCard>(5);
    auto* raw = card.get();
    st.memory().slotBus().plug(5, std::move(card));
    return raw;
}

// Under ASan / TSan every memcpy and lock is several times slower, so the
// legitimate locked part (case D's ~30 MiB capture memcpy) can pass one PAL
// frame on a shared runner: the nightly sanitizer leg went red on that
// (issue #25, 2026-11-27) and green the next night with the same code. The
// floor is a TIMING budget; the normal Linux and macOS legs run this test
// and enforce it. Under a sanitizer the operations are still all checked
// (they happened, they saved) and the time is only reported.
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
constexpr bool kSanitized = true;
#elif defined(__has_feature)
#  if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
constexpr bool kSanitized = true;
#  else
constexpr bool kSanitized = false;
#  endif
#else
constexpr bool kSanitized = false;
#endif

void check(const char* what, long long waitUs, long long totalUs)
{
    std::printf("  %-42s total %7lld us, max lock wait %6lld us\n", what, totalUs, waitUs);
    std::fflush(stdout);   // an abort used to lose these lines from the CI log
    if (waitUs > kFloorUs) {
        if (kSanitized) {
            std::printf("  (sanitizer build: %lld us over the %lld us floor, reported only)\n",
                        waitUs, kFloorUs);
            return;
        }
        std::printf("FAIL: %s held stateMutex for %lld us (floor %lld)\n", what, waitUs, kFloorUs);
        std::fflush(stdout);
        assert(false && "file I/O under stateMutex");
    }
}

/// Runs a case until one attempt proves the lock was free (the contender took
/// it at least once every floor, so no hold went unseen), 5 times at most, and
/// judges the smallest worst wait.
template <class Case>
void judge(const char* what, Case&& runOnce)
{
    Sample best = runOnce();
    for (int attempt = 1; attempt < 5 && !kSanitized && best.gapUs > kFloorUs; ++attempt) {
        const Sample s = runOnce();
        if (s.gapUs <= kFloorUs || s.waitUs < best.waitUs) best = s;
    }
    check(what, best.waitUs, best.totalUs);
}

// A media change made through the coordinator ends a recording of host input,
// as `noteHostMediaSwap` ends it for the raw helpers (MediaMount.cpp): its
// session holds the disks it started with. The coordinator's own helper only
// cleared the rewind ring, so a disk dropped on a drive mid-recording left it
// running (bug hunt 2026-12-17). Connecting an external 3.5" drive too.
void testMediaChangeEndsInputRecording(const fs::path& dir)
{
    const std::string image = writeImage(dir, "journal.hdv", 280 * 512);
    EmulationController controller;
    pom2::StorageCoordinator coord;
    pom2::Settings settings;
    settings.setReadOnly(true);
    (void)plugSmartPort(controller);
    assert(coord.setMediaBayType(controller, settings, 5, 0,
                                 std::string(pom2::SmartPortHdvUnit::kKindKey)).ok);
    const auto record = [&] {
        std::string error;
        auto state = controller.lockState();
        const bool began = controller.beginInputRecordingLocked(error);
        assert(began && "a recording starts on the bare controller");
        (void)began;
    };
    const auto endedBecause = [&](const char* reason) {
        std::string why;
        const bool off = controller.inputJournalMode() ==
                         EmulationController::InputJournalMode::Off;
        (void)controller.takeInputRecording(why);
        return off && why.find(reason) != std::string::npos;
    };
    record();
    assert(coord.mountMediaBay(controller, settings, 5, 0, image).ok);
    assert(endedBecause("a disk was changed") && "a coordinator mount ends a recording");
    record();
    assert(coord.ejectMediaBay(controller, settings, 5, 0).ok);
    assert(endedBecause("a disk was changed") && "a coordinator eject ends a recording");
    record();
    assert(coord.connectExternalSony35(controller, settings, 1,
                                       !controller.externalSony35Connected(1)).ok);
    assert(endedBecause("drive was connected") &&
           "connecting or disconnecting an external 3.5\" drive ends a recording");
    fs::remove(image);
    std::puts("  ok: a media change through the coordinator ends a recording");
}

}  // namespace

int main()
{
    const fs::path dir = pom2test::tempDir() / "pom2_storage_lock_budget";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    const std::size_t MiB = 1024u * 1024u;
    const std::string big  = writeImage(dir, "big.hdv", 8 * MiB);
    const std::string big2 = writeImage(dir, "big2.hdv", 8 * MiB);
    const std::string po   = writeImage(dir, "d.po", pom2::Disk35Image::kBytesPerImage);
    const uint32_t kDirty = 12'000;
    testMediaChangeEndsInputRecording(dir);

    // A. mountMediaBay over a dirty unit.
    judge("mountMediaBay over a dirty 8 MiB unit", [&] {
        EmulationController controller; pom2::StorageCoordinator storage; pom2::Settings settings;
        settings.setReadOnly(true);
        auto* card = plugSmartPort(controller);
        assert(storage.setMediaBayType(controller, settings, 5, 0, std::string(pom2::SmartPortHdvUnit::kKindKey)).ok);
        assert(storage.mountMediaBay(controller, settings, 5, 0, big).ok);
        assert(storage.setMediaBayWriteBack(controller, settings, 5, 0, true).ok);
        uint8_t fill = 0;
        { auto st = controller.lockState(); fill = dirtyUnit(card->unit(0), kDirty); }
        Contender con(controller);
        con.begin();
        const auto t0 = clk::now();
        const auto r = storage.mountMediaBay(controller, settings, 5, 0, big2);
        const auto tot = std::chrono::duration_cast<std::chrono::microseconds>(clk::now() - t0).count();
        const Sample sample = con.finish(tot);
        assert(r.ok);
        {
            auto st = controller.lockState();
            assert(card->unit(0) && card->unit(0)->path() == big2);
        }
        assert(fileHolds(big, kDirty, fill));
        return sample;
    });
    // B. The SmartPort panel's eject.
    judge("SmartPort panel eject of a dirty 8 MiB unit", [&] {
        EmulationController controller; pom2::StorageCoordinator storage; pom2::Settings settings;
        settings.setReadOnly(true);
        auto* card = plugSmartPort(controller);
        assert(storage.setMediaBayType(controller, settings, 5, 0, std::string(pom2::SmartPortHdvUnit::kKindKey)).ok);
        assert(storage.mountMediaBay(controller, settings, 5, 0, big).ok);
        assert(storage.setMediaBayWriteBack(controller, settings, 5, 0, true).ok);
        uint8_t fill = 0;
        { auto st = controller.lockState(); fill = dirtyUnit(card->unit(0), kDirty); }
        Contender con(controller);
        con.begin();
        pom2::SmartPort_ImGui::Result cmd;
        cmd.units[0].eject = true;
        const auto t0 = clk::now();
        (void)storage.applySmartPortPanel(controller, settings, 5, cmd);
        const auto tot = std::chrono::duration_cast<std::chrono::microseconds>(clk::now() - t0).count();
        const Sample sample = con.finish(tot);
        {
            auto st = controller.lockState();
            assert((!card->unit(0) || card->unit(0)->path() != big) && "the eject happened");
        }
        assert(fileHolds(big, kDirty, fill) && "the eject saved the dirty unit");
        return sample;
    });
    // C. mountDisk35 over a dirty SmartPort unit.
    judge("mountDisk35 over a dirty 8 MiB unit", [&] {
        EmulationController controller; pom2::StorageCoordinator storage; pom2::Settings settings;
        settings.setReadOnly(true);
        auto* card = plugSmartPort(controller);
        assert(storage.setMediaBayType(controller, settings, 5, 0, std::string(pom2::SmartPortHdvUnit::kKindKey)).ok);
        assert(storage.mountMediaBay(controller, settings, 5, 0, big).ok);
        assert(storage.setMediaBayWriteBack(controller, settings, 5, 0, true).ok);
        uint8_t fill = 0;
        { auto st = controller.lockState(); fill = dirtyUnit(card->unit(0), kDirty); }
        Contender con(controller);
        con.begin();
        const auto t0 = clk::now();
        const auto r = storage.mountDisk35(controller, settings, 0, po);
        const auto tot = std::chrono::duration_cast<std::chrono::microseconds>(clk::now() - t0).count();
        const Sample sample = con.finish(tot);
        assert(r.ok && "mountDisk35 over the dirty unit succeeded");
        {
            auto st = controller.lockState();
            assert(card->unit(0) && card->unit(0)->path() == po && "the 3.5\" disk landed in unit 0");
        }
        assert(fileHolds(big, kDirty, fill) && "the outgoing HDV was saved first");
        return sample;
    });
    // D. The SmartPort panel's MOUNT over a dirty unit (bug hunt 2026-11-01):
    // the deferred mount went straight to pom2::mountSmartPortUnit, whose
    // locked adopt wrote the outgoing image back — the one mount entry point
    // without flushOutgoingBay in front of it. 32 MiB, so the locked flush
    // it used to do is well past the floor on a fast SSD too (~70 ms).
    // The 60 000 dirty blocks pin a second thing: the capture itself. Into a
    // fresh 30 MiB vector, its page faults alone held the lock 3-5 ms here
    // and 33 ms on a CI runner (the first red run); phase 0 now sizes and
    // touches that buffer unlocked (`pom2::prefaultCaptureBuffer`), and the
    // locked part is the memcpy. The exact reuse is pinned by
    // two_phase_block_mount.
    const std::string huge  = writeImage(dir, "huge.hdv", 32 * MiB);
    const std::string huge2 = writeImage(dir, "huge2.hdv", 32 * MiB);
    judge("SmartPort panel mount over a dirty 32 MiB unit", [&] {
        EmulationController controller; pom2::StorageCoordinator storage; pom2::Settings settings;
        settings.setReadOnly(true);
        auto* card = plugSmartPort(controller);
        assert(storage.setMediaBayType(controller, settings, 5, 0, std::string(pom2::SmartPortHdvUnit::kKindKey)).ok);
        assert(storage.mountMediaBay(controller, settings, 5, 0, huge).ok);
        assert(storage.setMediaBayWriteBack(controller, settings, 5, 0, true).ok);
        uint8_t fill = 0;
        { auto st = controller.lockState(); fill = dirtyUnit(card->unit(0), 60'000); }
        Contender con(controller);
        con.begin();
        pom2::SmartPort_ImGui::Result cmd;
        cmd.units[0].mountPath = huge2;
        const auto t0 = clk::now();
        (void)storage.applySmartPortPanel(controller, settings, 5, cmd);
        const auto tot = std::chrono::duration_cast<std::chrono::microseconds>(clk::now() - t0).count();
        const Sample sample = con.finish(tot);
        {
            auto st = controller.lockState();
            assert(card->unit(0) && card->unit(0)->path() == huge2 && "the panel mount landed");
            assert(!card->unit(0)->hasUnsavedChanges());
        }
        assert(fileHolds(huge, 60'000, fill) && "the panel mount saved the outgoing unit");
        return sample;
    });
    // E. The SmartPort panel's type CLEAR ("(empty)") of a dirty unit (bug
    // hunt 2026-12-17): the outgoing unit's save ran inline in the panel's
    // critical section. It now goes through setMediaBayType, after it.
    judge("SmartPort panel clear of a dirty 32 MiB unit", [&] {
        EmulationController controller; pom2::StorageCoordinator storage; pom2::Settings settings;
        settings.setReadOnly(true);
        auto* card = plugSmartPort(controller);
        assert(storage.setMediaBayType(controller, settings, 5, 0, std::string(pom2::SmartPortHdvUnit::kKindKey)).ok);
        assert(storage.mountMediaBay(controller, settings, 5, 0, huge).ok);
        assert(storage.setMediaBayWriteBack(controller, settings, 5, 0, true).ok);
        uint8_t fill = 0;
        { auto st = controller.lockState(); fill = dirtyUnit(card->unit(0), 60'000); }
        Contender con(controller);
        con.begin();
        pom2::SmartPort_ImGui::Result cmd;
        cmd.units[0].clearType = true;
        const auto t0 = clk::now();
        const auto status = storage.applySmartPortPanel(controller, settings, 5, cmd);
        const auto tot = std::chrono::duration_cast<std::chrono::microseconds>(clk::now() - t0).count();
        const Sample sample = con.finish(tot);
        {
            auto st = controller.lockState();
            assert((!card->unit(0) || !card->unit(0)->isLoaded()) && "the panel cleared the unit");
        }
        assert(status.message.find("cleared") != std::string::npos);
        assert(fileHolds(huge, 60'000, fill) && "the clear saved the dirty unit first");
        return sample;
    });
    fs::remove_all(dir, ec);
    std::puts("storage_lock_budget OK");
    return 0;
}
