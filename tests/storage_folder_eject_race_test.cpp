// POM2 — GPL-3.0-or-later
// Exercise the real coordinator/card/backing/ProDOS decoder. The existing
// commit barrier gives a deterministic phase-2 interleaving, with no runtime
// test hook, worker scheduling assumption or sleep.
#include "EmulationController.h"
#include "ProDOSHardDiskCard.h"
#include "ProDOSVolume.h"
#include "SmartPortCard.h"
#include "SmartPortUnit.h"
#include "Settings.h"
#include "StorageCoordinator.h"
#include "TestTempPath.h"
#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace fs = std::filesystem;
using Backing = pom2::Block512Backing;
namespace {
std::string readNote(const fs::path& folder)
{
    std::ifstream f(folder / "note.txt", std::ios::binary);
    return {std::istreambuf_iterator<char>(f), {}};
}
class Interleave final : public Backing::CommitBarrier {
public:
    std::shared_ptr<Backing::CommitBarrier> previous;
    std::function<void()> inject;
    void wait() override { if (previous) previous->wait(); inject(); }
    void complete() override { if (previous) previous->complete(); }
};
class RacingFolder final : public ProDOSHardDiskCard {
public:
    RacingFolder() : ProDOSHardDiskCard(5) {}
    std::function<void(int)> duringCommit;
    int captures = 0;
    bool dirtyAtEject = false;
    double finalEjectMs = 0;
    bool prepareEjectBay(int bay, Backing::PendingWriteBack& out, std::string& error) override
    {
        const bool result = ProDOSHardDiskCard::prepareEjectBay(bay, out, error);
        if (result && out.valid) {
            const int round = ++captures;
            auto barrier = std::make_shared<Interleave>();
            if (out.commitTicket) barrier->previous = out.commitTicket->barrier;
            barrier->inject = [this, round] { duringCommit(round); };
            // Replacing the ticket would complete its predecessor too early.
            if (!out.commitTicket) out.commitTicket = std::make_shared<Backing::CommitTicket>();
            out.commitTicket->barrier = std::move(barrier);
        }
        return result;
    }
    bool ejectBay(int bay) override
    {
        dirtyAtEject = bayInfo(bay).hasUnsavedChanges;
        const auto start = std::chrono::steady_clock::now();
        const bool result = ProDOSHardDiskCard::ejectBay(bay);
        finalEjectMs = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - start).count();
        return result;
    }
};
void exercise(int racingWrites, bool all = false)
{
    const fs::path folder = pom2test::tempPath(std::string(all ? "pom2-folder-eject-all-" : "pom2-folder-eject-race-") + std::to_string(racingWrites));
    fs::create_directories(folder);
    { std::ofstream f(folder / "note.txt", std::ios::binary); f << "00000"; }
    std::vector<uint8_t> image;
    const auto built = pom2::buildVolumeFromFolder(folder.string(), "HOST", image);
    assert(built.ok && built.filesIncluded == 1);
    EmulationController controller(AudioDevice::OutputMode::Offline);
    pom2::StorageCoordinator storage;
    pom2::Settings settings; settings.setReadOnly(true);
    auto card = std::make_unique<RacingFolder>();
    auto* live = card.get();
    {
        auto state = controller.lockState();
        state.memory().slotBus().plug(5, std::move(card));
    }
    assert(storage.mountBlockBytes(controller, settings, 5, std::move(image),
        "[host folder] " + folder.string(), folder.string()).ok);
    assert(storage.setMediaBayWriteBack(controller, settings, 5, 0, true).ok);
    size_t data = 0;
    {
        auto state = controller.lockState();
        // Directory block 2, after its volume header; one seedling file.
        const size_t entry = 2 * 512 + 4 + 39;
        assert((live->backing().readByte(entry) & 15) == 4);
        data = (live->backing().readByte(entry + 0x11) |
            (live->backing().readByte(entry + 0x12) << 8)) * 512u;
        live->backing().writeByte(data, 'A');
    }
    live->duringCommit = [&](int round) {
        // A locked commit is a bug, not a timing-dependent test deadlock.
        std::unique_lock<pom2::StateMutex> state(controller.stateMutex(), std::try_to_lock);
        assert(state.owns_lock() && "phase 2 must release the machine lock");
        assert(!live->bayInfo(0).hasUnsavedChanges);
        if (round <= racingWrites) {
            live->backing().writeByte(data + round, static_cast<uint8_t>('A' + round));
            assert(live->bayInfo(0).hasUnsavedChanges);
        }
    };
    std::string notice;
    if (all) {
        const auto result = storage.ejectAllMedia(controller, settings);
        assert(result.changed && result.failures.empty());
    } else {
        const auto result = storage.ejectMediaBay(controller, settings, 5, 0);
        assert(result.ok); notice = result.notice;
    }
    assert(live->captures == (all ? 1 : racingWrites < 4 ? racingWrites + 1 : 4));
    assert(live->dirtyAtEject == (all ? racingWrites > 0 : racingWrites == 4));
    assert(!live->bayInfo(0).loaded && !live->bayInfo(0).hasUnsavedChanges);
    std::string expected = "A0000";
    for (int i = 1; i <= racingWrites; ++i) expected[i] = static_cast<char>('A' + i);
    const auto actual = readNote(folder);
    if (actual != expected) {
        std::fprintf(stderr, "phase-2 writes=%d: expected %s, got %s (notice: %s)\n",
            racingWrites, expected.c_str(), actual.c_str(), notice.c_str());
        std::abort();
    }
    assert(!fs::exists(folder / ".pom2-conflicts"));
    std::printf("phase-2 writes=%d: %s, captures=%d, final locked eject=%.3f ms\n",
        racingWrites, actual.c_str(), live->captures, live->finalEjectMs);
    fs::remove_all(folder);
}

// The other three ways a mounted folder is saved outside the lock before it
// leaves its bay: an image mounted over it, another folder mounted over it,
// and a SmartPort unit's type change. The guest writes the same file again
// while that save runs; the final save must put it in the file, not take the
// first save's own work for a host edit and set it aside.
class RacingSmartPort final : public pom2::SmartPortCard {
public:
    RacingSmartPort() : SmartPortCard(5) {}
    std::function<void()> duringCommit;
    bool prepareEjectBay(int bay, Backing::PendingWriteBack& out, std::string& error) override
    {
        const bool result = SmartPortCard::prepareEjectBay(bay, out, error);
        if (result && out.valid && duringCommit) {
            auto barrier = std::make_shared<Interleave>();
            if (out.commitTicket) barrier->previous = out.commitTicket->barrier;
            barrier->inject = duringCommit;
            if (!out.commitTicket) out.commitTicket = std::make_shared<Backing::CommitTicket>();
            out.commitTicket->barrier = std::move(barrier);
        }
        return result;
    }
};
// `Again` mounts the SAME folder: the volume that comes up must hold that write
// too. `Relentless` writes during every save: refused, the volume still there.
enum class Leave { Image, Folder, Type, Again, Relentless };
void replaceWhileWriting(Leave how)
{
    const std::string tag = std::to_string(int(how));
    const fs::path folder = pom2test::tempPath("pom2-folder-replace-" + tag);
    const fs::path other = pom2test::tempPath("pom2-folder-other-" + tag);
    const fs::path hdv = pom2test::tempPath("pom2-folder-replace-" + tag + ".hdv");
    fs::create_directories(folder);
    fs::create_directories(other);
    { std::ofstream f(folder / "note.txt", std::ios::binary); f << "00000"; }
    std::vector<uint8_t> image, second;
    assert(pom2::buildVolumeFromFolder(folder.string(), "HOST", image).ok);
    assert(pom2::buildVolumeFromFolder(other.string(), "OTHER", second).ok);
    const std::vector<uint8_t> before = image;
    { std::ofstream f(hdv, std::ios::binary); f.write(reinterpret_cast<const char*>(second.data()), std::streamsize(second.size())); }

    EmulationController controller(AudioDevice::OutputMode::Offline);
    pom2::StorageCoordinator storage;
    pom2::Settings settings; settings.setReadOnly(true);
    std::function<Backing*()> backing;
    std::function<void()> inject;
    {
        auto state = controller.lockState();
        if (how == Leave::Type) {
            auto card = std::make_unique<RacingSmartPort>();
            card->duringCommit = [&] { inject(); };
            card->setBayType(0, "hdv");
            backing = [live = card.get()] { return live->unit(0)->blockBacking(); };
            state.memory().slotBus().plug(5, std::move(card));
        } else {
            auto card = std::make_unique<RacingFolder>();
            card->duringCommit = [&](int) { inject(); };
            backing = [live = card.get()] { return &live->backing(); };
            state.memory().slotBus().plug(5, std::move(card));
        }
    }
    assert(storage.mountBlockBytes(controller, settings, 5, std::move(image),
        "[host folder] " + folder.string(), folder.string()).ok);
    assert(storage.setMediaBayWriteBack(controller, settings, 5, 0, true).ok);
    const size_t entry = 2 * 512 + 4 + 39;
    const size_t data = (backing()->readByte(entry + 0x11) |
                         (backing()->readByte(entry + 0x12) << 8)) * 512u;
    backing()->writeByte(data, 'A');
    int races = 0;
    inject = [&] {
        std::unique_lock<pom2::StateMutex> state(controller.stateMutex(), std::try_to_lock);
        assert(state.owns_lock());
        if (!races++) backing()->writeByte(data + 1, 'B');
        else if (how == Leave::Relentless) backing()->writeByte(data + 2, uint8_t('A' + races));
    };
    if (how == Leave::Image)
        assert(storage.mountMediaBay(controller, settings, 5, 0, hdv.string()).ok);
    else if (how == Leave::Folder)
        assert(storage.mountBlockBytes(controller, settings, 5, std::move(second),
            "[host folder] " + other.string(), other.string()).ok);
    else if (how == Leave::Again) {
        assert(storage.mountBlockBytes(controller, settings, 5, std::vector<uint8_t>(before),
            "[host folder] " + folder.string(), folder.string()).ok);
        assert(backing()->readByte(data) == 'A' && backing()->readByte(data + 1) == 'B' &&
               "the folder came back without the guest's last write");
    } else if (how == Leave::Relentless) {
        const auto refused = storage.mountBlockBytes(controller, settings, 5,
            std::vector<uint8_t>(before), "[host folder] " + folder.string(), folder.string());
        assert(!refused.ok && refused.error.find("still writing") != std::string::npos);
        assert(races == 4 && "a bounded number of rounds");
        assert(backing()->isSynthVolume() && backing()->readByte(data + 1) == 'B');
        inject = [] {};
        backing()->writeByte(data + 2, '0');
        assert(storage.ejectMediaBay(controller, settings, 5, 0).ok);
    } else
        assert(storage.setMediaBayType(controller, settings, 5, 0, "35").ok);
    assert(races > 0 && "the write must land during the unlocked save");
    const auto actual = readNote(folder);
    if (actual != "AB000" || fs::exists(folder / ".pom2-conflicts")) {
        std::fprintf(stderr, "replace %d: expected AB000, got %s, conflicts=%d\n", int(how),
            actual.c_str(), int(fs::exists(folder / ".pom2-conflicts")));
        std::abort();
    }
    fs::remove_all(folder); fs::remove_all(other); fs::remove(hdv);
}

void incompleteFilePreventsEject()
{
    const fs::path folder = pom2test::tempPath("pom2-folder-incomplete-file");
    fs::create_directories(folder);
    const std::string original(1024, 'A');
    { std::ofstream f(folder / "note.txt", std::ios::binary); f << original; }
    std::vector<uint8_t> image;
    assert(pom2::buildVolumeFromFolder(folder.string(), "HOST", image).ok);
    const auto rd16 = [&](size_t at) {
        return static_cast<size_t>(image[at] | (image[at + 1] << 8));
    };
    const size_t entry = 2 * 512 + 4 + 39;
    assert((image[entry] >> 4) == 2);
    const size_t index = rd16(entry + 0x11) * 512;
    const size_t data = (image[index] | (image[index + 256] << 8)) * 512u;
    const uint8_t secondLow = image[index + 1], secondHigh = image[index + 257];
    const size_t pastEnd = image.size() / 512;

    EmulationController controller(AudioDevice::OutputMode::Offline);
    pom2::StorageCoordinator storage;
    pom2::Settings settings;
    settings.setReadOnly(true);
    auto card = std::make_unique<ProDOSHardDiskCard>(5);
    auto* live = card.get();
    {
        auto state = controller.lockState();
        state.memory().slotBus().plug(5, std::move(card));
    }
    assert(storage.mountBlockBytes(controller, settings, 5, std::move(image),
        "[host folder] " + folder.string(), folder.string()).ok);
    assert(storage.setMediaBayWriteBack(controller, settings, 5, 0, true).ok);
    {
        auto state = controller.lockState();
        live->backing().writeByte(data, 'Z');
        live->backing().writeByte(index + 1, static_cast<uint8_t>(pastEnd));
        live->backing().writeByte(index + 257, static_cast<uint8_t>(pastEnd >> 8));
    }

    const auto attempt = storage.ejectMediaBay(controller, settings, 5, 0);
    assert(!attempt.ok && attempt.error.find("NOTE") != std::string::npos);
    assert(live->bayInfo(0).loaded && live->bayInfo(0).hasUnsavedChanges);
    assert(readNote(folder) == original);
    const auto all = storage.ejectAllMedia(controller, settings);
    assert(!all.changed && !all.failures.empty());
    assert(live->bayInfo(0).loaded && live->bayInfo(0).hasUnsavedChanges);
    assert(readNote(folder) == original);

    {
        auto state = controller.lockState();
        live->backing().writeByte(index + 1, secondLow);
        live->backing().writeByte(index + 257, secondHigh);
    }
    assert(storage.ejectMediaBay(controller, settings, 5, 0).ok);
    assert(!live->bayInfo(0).loaded);
    assert(readNote(folder) == 'Z' + original.substr(1));
    fs::remove_all(folder);
}
}
int main()
{
    for (int writes : {0, 1, 3, 4}) exercise(writes);
    exercise(1, true);
    for (auto how : {Leave::Image, Leave::Folder, Leave::Type,
                     Leave::Again, Leave::Relentless}) replaceWhileWriting(how);
    incompleteFilePreventsEject();
}
