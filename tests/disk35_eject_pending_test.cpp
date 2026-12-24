// A host eject must not overtake a firmware eject still being saved.
//
// The firmware eject (`Sony35Drive` register 7) runs on the CPU worker under
// `stateMutex`, so it only CAPTURES the medium's writes and queues them on
// `EmulationController`'s write-back thread; the medium stays in the bay
// until the commit reports, so a failed commit can hand the writes back
// (`restoreDirty`). `EmulationController::eject35` did not look at that
// pending state: it found a clean medium (the writes were already lifted
// out), dropped it on the spot, and when the queued commit then failed there
// was nothing left to hand them back to — the only copy, gone. Bug hunt
// 2026-09-16. The host eject now waits for the queued commit first.
//
// The failure is a read-only parent directory: the atomic replace cannot
// create its scratch file beside the image. Skips (77) where that does not
// fail (running as root).

#include "TestTempPath.h"
#include "Disk35Image.h"
#include "EmulationController.h"
#include "Sony35Drive.h"

#include "ThreadGuard.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;

int main()
{
    const fs::path dir = pom2test::tempDir() / "pom2_eject_pending";
    std::error_code ec;
    fs::permissions(dir, fs::perms::owner_all, fs::perm_options::add, ec);
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    const fs::path po = dir / "pending.po";
    {
        std::vector<char> bytes(pom2::Disk35Image::kBytesPerImage, 0x11);
        std::ofstream f(po, std::ios::binary | std::ios::trunc);
        f.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }

    const auto cleanup = [&] {
        fs::permissions(dir, fs::perms::owner_all, fs::perm_options::add, ec);
        fs::remove_all(dir, ec);
    };

    // Probe the failure before relying on it.
    fs::permissions(dir, fs::perms::owner_write | fs::perms::group_write |
                         fs::perms::others_write,
                    fs::perm_options::remove, ec);
    {
        std::ofstream probe(dir / "probe");
        if (probe) {
            std::puts("SKIP: a read-only directory is writable here (root?)");
            cleanup();
            return 77;
        }
    }
    fs::permissions(dir, fs::perms::owner_write, fs::perm_options::add, ec);

    EmulationController controller;
    assert(controller.mount35(0, po.string()));
    {
        auto st = controller.lockState();
        pom2::Disk35Image& image = controller.disk35Internal();
        image.setWriteBackEnabled(true);
        const std::vector<std::uint8_t> block(pom2::Disk35Image::kBlockBytes, 0x9B);
        assert(image.writeBlock(4, block.data()));
        assert(image.hasUnsavedChanges());

        // Make the commit fail, then strobe EjectOn the way the IWM does.
        fs::permissions(dir, fs::perms::owner_write | fs::perms::group_write |
                             fs::perms::others_write,
                        fs::perm_options::remove, ec);
        pom2::Sony35Drive& drive = controller.sony35Internal();
        drive.seekPhaseW(0x07, 0);
        drive.seekPhaseW(0x0F, 0);
        assert(drive.isEjectPending() && "the firmware eject is queued");
    }

    // The host eject lands while that commit is (most likely) still queued.
    const bool ejected = controller.eject35(0);
    controller.drainDeferredWriteBacks();
    {
        auto st = controller.lockState();
        pom2::Disk35Image& image = controller.disk35Internal();
        if (ejected || !image.isLoaded() || !image.hasUnsavedChanges()) {
            std::printf("FAIL: ejected=%d loaded=%d dirty=%d — the host eject "
                        "overtook a failing firmware eject and the guest's "
                        "writes are gone\n",
                        int(ejected), int(image.isLoaded()),
                        int(image.hasUnsavedChanges()));
            cleanup();
            return 1;
        }
    }

    // A host MOUNT over a queued firmware eject (2026-09-17): the same hole
    // from the other side. The medium looked clean, so disk B replaced it
    // with no flush, and when the queued commit then failed its completion
    // found another disk in the bay — the writes were dropped.
    {
        const fs::path other = pom2test::tempDir() / "pom2_eject_pending_other.po";
        {
            std::vector<char> bytes(pom2::Disk35Image::kBytesPerImage, 0x22);
            std::ofstream f(other, std::ios::binary | std::ios::trunc);
            f.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        }
        {
            auto st = controller.lockState();
            pom2::Sony35Drive& drive = controller.sony35Internal();
            drive.seekPhaseW(0x07, 0);
            drive.seekPhaseW(0x0F, 0);
            assert(drive.isEjectPending() && "the firmware eject is queued again");
        }
        const bool mounted = controller.mount35(0, other.string());
        controller.drainDeferredWriteBacks();
        {
            auto st = controller.lockState();
            pom2::Disk35Image& image = controller.disk35Internal();
            if (mounted || !image.isLoaded() || image.path() != po.string() ||
                !image.hasUnsavedChanges()) {
                std::printf("FAIL: mounted=%d path=%s dirty=%d — a host mount "
                            "overtook a failing firmware eject\n",
                            int(mounted), image.path().c_str(),
                            int(image.hasUnsavedChanges()));
                fs::remove(other, ec);
                cleanup();
                return 1;
            }
        }
        fs::remove(other, ec);
    }

    // A guest EjectOn strobed WHILE the host eject's commit runs unlocked
    // (phase 2). Phase 1's capture had left the medium clean, so the strobe
    // found nothing to save and dropped the disk on the spot; the commit
    // then failed, phase 3 found no medium to hand the writes back to, and
    // the only copy was gone. The drive is reserved now: the strobe is held,
    // and a failed commit leaves the disk loaded and dirty.
    const auto strobeEject = [&] {
        auto st = controller.lockState();
        pom2::Sony35Drive& drive = controller.sony35Internal();
        drive.seekPhaseW(0x07, 0);
        drive.seekPhaseW(0x0F, 0);
    };
    controller.setEject35CommitHook(strobeEject);
    {
        const bool heldEjected = controller.eject35(0);
        controller.drainDeferredWriteBacks();
        auto st = controller.lockState();
        pom2::Disk35Image& image = controller.disk35Internal();
        pom2::Sony35Drive& drive = controller.sony35Internal();
        if (heldEjected || !image.isLoaded() || image.path() != po.string() ||
            !image.hasUnsavedChanges() || drive.isEjectPending() ||
            drive.hostEjectReserved()) {
            std::printf("FAIL: ejected=%d loaded=%d dirty=%d pending=%d reserved=%d — "
                        "a guest eject during a failing host eject lost the writes\n",
                        int(heldEjected), int(image.isLoaded()),
                        int(image.hasUnsavedChanges()), int(drive.isEjectPending()),
                        int(drive.hostEjectReserved()));
            controller.setEject35CommitHook(nullptr);
            cleanup();
            return 1;
        }
    }

    // A commit seam that THROWS: it ran before the guarded commit, so the
    // exception left eject35 with the drive still reserved — every guest
    // EjectOn held for good. It is a failed commit now: the disk stays in,
    // dirty, and the reservation is gone.
    controller.setEject35CommitHook([] { throw std::runtime_error("hook (test)"); });
    {
        bool threw = false, hookEjected = true;
        try { hookEjected = controller.eject35(0); } catch (...) { threw = true; }
        auto st = controller.lockState();
        pom2::Disk35Image& image = controller.disk35Internal();
        pom2::Sony35Drive& drive = controller.sony35Internal();
        if (threw || hookEjected || !image.isLoaded() || !image.hasUnsavedChanges() ||
            drive.hostEjectReserved()) {
            std::printf("FAIL: threw=%d ejected=%d loaded=%d dirty=%d reserved=%d — "
                        "a throwing commit seam left the drive reserved\n",
                        int(threw), int(hookEjected), int(image.isLoaded()),
                        int(image.hasUnsavedChanges()), int(drive.hostEjectReserved()));
            controller.setEject35CommitHook(nullptr);
            cleanup();
            return 1;
        }
    }
    controller.setEject35CommitHook(strobeEject);

    // Fix the cause: the retry saves and ejects — with the guest strobing
    // its own eject during the commit again, which the host eject satisfies.
    fs::permissions(dir, fs::perms::owner_write, fs::perm_options::add, ec);
    assert(controller.eject35(0));
    controller.setEject35CommitHook(nullptr);
    assert(!controller.disk35Internal().isLoaded());
    assert(!controller.sony35Internal().hostEjectReserved());
    {
        std::ifstream f(po, std::ios::binary);
        std::vector<char> bytes(pom2::Disk35Image::kBytesPerImage);
        f.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        assert(static_cast<unsigned char>(
                   bytes[4 * pom2::Disk35Image::kBlockBytes]) == 0x9B);
    }

    // A guest write that lands while the firmware eject's commit is queued
    // re-dirties the medium; the completion's late capture (the whole image)
    // used to be committed right there, under the machine lock. It is queued
    // again now: the write still reaches the file and the eject still ends.
    assert(controller.mount35(0, po.string()));
    {
        auto st = controller.lockState();
        pom2::Disk35Image& image = controller.disk35Internal();
        image.setWriteBackEnabled(true);
        const std::vector<std::uint8_t> first(pom2::Disk35Image::kBlockBytes, 0x5A);
        assert(image.writeBlock(6, first.data()));
        pom2::Sony35Drive& drive = controller.sony35Internal();
        drive.seekPhaseW(0x07, 0);
        drive.seekPhaseW(0x0F, 0);
        assert(drive.isEjectPending());
        // Still under the lock, so the completion cannot have run yet.
        const std::vector<std::uint8_t> late(pom2::Disk35Image::kBlockBytes, 0xC3);
        assert(image.writeBlock(7, late.data()));
    }
    // One drain covers both commits: the late one is queued from inside the
    // first one's completion, while the worker still counts as busy.
    controller.drainDeferredWriteBacks();
    {
        auto st = controller.lockState();
        if (controller.disk35Internal().isLoaded() ||
            controller.sony35Internal().isEjectPending()) {
            std::puts("FAIL: the firmware eject never finished after a late write");
            cleanup();
            return 1;
        }
    }
    {
        std::ifstream f(po, std::ios::binary);
        std::vector<char> bytes(pom2::Disk35Image::kBytesPerImage);
        f.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        if (static_cast<unsigned char>(bytes[6 * pom2::Disk35Image::kBlockBytes]) != 0x5A ||
            static_cast<unsigned char>(bytes[7 * pom2::Disk35Image::kBlockBytes]) != 0xC3) {
            std::puts("FAIL: a write made during the queued eject did not reach the file");
            cleanup();
            return 1;
        }
    }

    // The flux left with the disk. A firmware eject dropped the medium but
    // not the drive's track cache, so the IWM kept reading the ejected
    // disk's cells until the head moved.
    {
        pom2::Disk35Image image;
        assert(image.loadFile(po.string()));
        pom2::Sony35Drive drive;
        drive.setImage(&image);
        drive.seekPhaseW(0x02, 0);                 // MotorOn: a stopped
        drive.seekPhaseW(0x0A, 0);                 // platter passes no flux
        assert(drive.nextTransition(0, 0) != INT64_MAX && "a formatted track has flux");
        drive.seekPhaseW(0x07, 0);                 // EjectOn, no sink: inline
        drive.seekPhaseW(0x0F, 0);
        assert(!image.isLoaded());
        if (drive.nextTransition(0, 0) != INT64_MAX) {
            std::puts("FAIL: the drive still serves the ejected disk's flux");
            cleanup();
            return 1;
        }
    }

    // The system refuses the queue its thread (bug hunt 2026-12-23): the
    // payload is committed by the caller, not thrown away with the exception.
    {
        const fs::path alone = dir / "alone.po";
        {
            std::vector<char> bytes(pom2::Disk35Image::kBytesPerImage, 0x33);
            std::ofstream f(alone, std::ios::binary | std::ios::trunc);
            f.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        }
        EmulationController fresh;                 // its queue has no thread yet
        assert(fresh.mount35(0, alone.string()));
        {
            auto st = fresh.lockState();
            pom2::Disk35Image& image = fresh.disk35Internal();
            image.setWriteBackEnabled(true);
            const std::vector<std::uint8_t> block(pom2::Disk35Image::kBlockBytes, 0x9B);
            assert(image.writeBlock(4, block.data()));
            pom2::refuseThreadsForTest() = true;
            pom2::Sony35Drive& drive = fresh.sony35Internal();
            drive.seekPhaseW(0x07, 0);
            drive.seekPhaseW(0x0F, 0);
            pom2::refuseThreadsForTest() = false;
            assert(!drive.isEjectPending() && !image.isLoaded());
        }
        std::ifstream f(alone, std::ios::binary);
        f.seekg(4 * static_cast<std::streamoff>(pom2::Disk35Image::kBlockBytes));
        assert(f.get() == 0x9B && "the block written before the eject is saved");
    }
    cleanup();
    std::puts("OK: a host eject or mount waits for the firmware eject's commit");
    return 0;
}
