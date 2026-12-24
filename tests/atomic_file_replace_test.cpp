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

// Durable atomic file replace — pins src/AtomicFileReplace.h.
//
// Every write-back path in POM2 (DiskImage, Disk35Image, Block512Backing,
// ProDOSVolume, Settings, PrinterHistory, CassetteDevice, ImageWriter)
// commits through `replaceFileAtomic`, which since 2026-08-14 also flushes
// the data to the medium before publishing the rename — a power cut used to
// be able to leave a 0-byte file where the user's only copy of a disk image
// was.
//
// What this pins is the part a regression would actually break: the flush is
// on the SUCCESS path of every save, so a platform where it reports failure
// (or refuses to open the file) would turn every write-back into an error
// and lose the user's data far more reliably than the crash it guards
// against. Hence: the replace still succeeds, still swaps the bytes exactly,
// and a filesystem that cannot honour the flush is not treated as an I/O
// failure.

#include "TestTempPath.h"
#include "AtomicFileReplace.h"
#include "MediaNotch.h"

#include <cassert>
#include <iterator>
#include <cstdint>
#include <cstdio>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <thread>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

namespace fs = std::filesystem;

namespace {

void writeFile(const fs::path& p, const std::vector<uint8_t>& bytes)
{
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    assert(f && "open for write");
    if (!bytes.empty())
        f.write(reinterpret_cast<const char*>(bytes.data()),
                static_cast<std::streamsize>(bytes.size()));
    f.close();
    assert(f && "close after write");
}

std::vector<uint8_t> readFile(const fs::path& p)
{
    std::ifstream f(p, std::ios::binary);
    assert(f && "open for read");
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)),
                                 std::istreambuf_iterator<char>());
}

std::vector<uint8_t> pattern(std::size_t n, uint8_t seed)
{
    std::vector<uint8_t> v(n);
    for (std::size_t i = 0; i < n; ++i)
        v[i] = static_cast<uint8_t>(seed + (i * 7));
    return v;
}

}  // namespace

int main()
{
    std::error_code ec;
    const fs::path dir = pom2test::tempDir() / "pom2_atomic_replace";
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    assert(!ec && "create scratch dir");

#ifndef _WIN32
    {   // ── 0. Names a save must cope with ──────────────────────────────
        const std::string bytes = "the guest's disk";
        // 250 bytes of name: no room for the temporary's suffix after it.
        const fs::path longName = dir / (std::string(246, 'n') + ".dsk");
        assert(pom2::writeFileAtomic(longName, bytes.data(), bytes.size(), ec));
        assert(fs::file_size(longName) == bytes.size());
        // A link to a stick that was taken out: refused, the link kept.
        const fs::path link = dir / "link.po";
        fs::create_symlink(dir / "unplugged" / "game.po", link);
        assert(!pom2::writeFileAtomic(link, bytes.data(), bytes.size(), ec) && ec);
        assert(fs::is_symlink(fs::symlink_status(link)));
        // …and to one that is there, through a second link: the file is.
        fs::create_directories(dir / "stick");
        std::ofstream(dir / "stick" / "game.po") << "old";
        fs::create_symlink("stick/game.po", dir / "hop.po");
        fs::create_symlink("hop.po", dir / "two.po");
        assert(pom2::writeFileAtomic(dir / "two.po", bytes.data(), bytes.size(), ec));
        assert(fs::is_symlink(fs::symlink_status(dir / "hop.po")) &&
               fs::file_size(dir / "stick" / "game.po") == bytes.size());
        // No exclusive rename and no hard links (exFAT on macOS).
        const fs::path from = dir / "claim.tmp", to = dir / "claim.po";
        std::ofstream(from) << bytes;
        assert(pom2::claimThenRename(from, to, ec) && !fs::exists(from) && fs::file_size(to) == bytes.size());
        std::ofstream(from) << "second";
        assert(!pom2::claimThenRename(from, to, ec) && ec == std::errc::file_exists);
        assert(fs::exists(from) && fs::file_size(to) == bytes.size());
        for (const char* name : {"link.po", "hop.po", "two.po", "claim.po", "claim.tmp"}) fs::remove(dir / name, ec);
        fs::remove(longName, ec);
        fs::remove_all(dir / "stick", ec);
    }
#endif

    // ── 1. Replace over an existing file ────────────────────────────────
    // A payload big enough to span many pages, so the flush has real work
    // to do rather than riding along in one dirty block.
    const fs::path dest = dir / "media.img";
    const fs::path tmp  = dir / "media.img.pom2tmp";
    const auto oldBytes = pattern(64 * 1024, 0x11);
    const auto newBytes = pattern(512 * 1024, 0xA5);
    writeFile(dest, oldBytes);
    writeFile(tmp, newBytes);

    ec.clear();
    assert(pom2::replaceFileAtomic(tmp, dest, ec) && "replace must succeed");
    assert(!ec && "no error code on success");
    assert(!fs::exists(tmp) && "temp file consumed by the rename");
    assert(readFile(dest) == newBytes && "destination holds the new bytes");

    // ── 2. Replace onto a path that does not exist yet ──────────────────
    const fs::path fresh    = dir / "new.img";
    const fs::path freshTmp = dir / "new.img.pom2tmp";
    const auto freshBytes   = pattern(4096, 0x5A);
    writeFile(freshTmp, freshBytes);
    ec.clear();
    assert(pom2::replaceFileAtomic(freshTmp, fresh, ec) && "create-by-rename");
    assert(!ec);
    assert(readFile(fresh) == freshBytes);

    // An export target can appear after its initial exists() check. The
    // publish itself must refuse to overwrite it and leave the temp intact.
    const fs::path exclusive = dir / "exclusive.po";
    const fs::path exclusiveTmp = dir / "exclusive.po.pom2tmp";
    writeFile(exclusiveTmp, freshBytes);
    writeFile(exclusive, oldBytes);  // created while the export was writing
    ec.clear();
    assert(!pom2::publishNewFileAtomic(exclusiveTmp, exclusive, ec));
    assert(ec == std::errc::file_exists);
    assert(readFile(exclusive) == oldBytes);
    assert(readFile(exclusiveTmp) == freshBytes);
    fs::remove(exclusive, ec);
    ec.clear();
    assert(pom2::publishNewFileAtomic(exclusiveTmp, exclusive, ec));
    assert(!ec && !fs::exists(exclusiveTmp));
    assert(readFile(exclusive) == freshBytes);

    // ── 3. An empty payload is still a legal save ───────────────────────
    // (ProDOSVolume exports 0-byte guest files; the flush must not choke.)
    const fs::path zero    = dir / "zero.bin";
    const fs::path zeroTmp = dir / "zero.bin.pom2tmp";
    writeFile(zeroTmp, {});
    ec.clear();
    assert(pom2::replaceFileAtomic(zeroTmp, zero, ec) && "empty file replace");
    assert(!ec);
    assert(fs::file_size(zero) == 0);

    // ── 4. The flush reports success on a plain regular file ────────────
    ec.clear();
    assert(pom2::syncFileContents(dest, ec) && "fsync a regular file");
    assert(!ec);

    // ── 5. ...and a genuinely missing file is an error, not a silent ok ─
    // The callers hand this their own just-written temp file, so "cannot
    // open it" means something is wrong with the save, not with fsync.
    ec.clear();
    assert(!pom2::syncFileContents(dir / "does-not-exist", ec));
    assert(ec && "error code set for the missing file");

    // ── 6. A failed replace leaves the destination untouched ────────────
    // (The source does not exist, so the rename cannot proceed.)
    const auto before = readFile(dest);
    ec.clear();
    assert(!pom2::replaceFileAtomic(dir / "missing.tmp", dest, ec));
    assert(ec && "error code set");
    assert(readFile(dest) == before && "destination survives a failed commit");

    // ── 7. Best-effort directory flush never throws or aborts ───────────
    pom2::syncParentDirectory(dest);
    pom2::syncParentDirectory(fs::path("relative-name-with-no-parent"));

    // ── 8. A symlink planted at the TEMP path must not be written through ─
    //
    // Callers vet the TARGET — the AI control server refuses a path outside
    // the working directory, refuses a symlink and demands a .pom2snap
    // extension — but `<target>.tmp` is derived afterwards and inherits none
    // of it, while ofstream(trunc) follows symlinks like any other open. A
    // file planted there redirected the write onto whatever it pointed at,
    // and the rename then moved the symlink away, leaving the destroyed
    // victim behind with nothing to show what had happened.
    {
        const fs::path victim  = dir / "precious.txt";
        const fs::path tmpLink = dir / "target.bin.tmp";
        {
            std::ofstream v(victim, std::ios::binary | std::ios::trunc);
            v << "do not overwrite me";
        }
        ec.clear();
        fs::remove(tmpLink, ec);
        ec.clear();               // a missing file is not a failure here
        fs::create_symlink(victim, tmpLink, ec);
        if (ec) {
            std::printf("  (skipped: this filesystem has no symlinks)\n");
        } else {
            std::error_code guard;
            const bool ok = pom2::prepareTempPath(tmpLink, guard);
            assert(ok && "a symlink at the temp path must be cleared, not honoured");
            assert(!fs::is_symlink(fs::symlink_status(tmpLink)));

            // And the victim is untouched — that is the whole point.
            std::ifstream in(victim, std::ios::binary);
            std::string kept((std::istreambuf_iterator<char>(in)),
                              std::istreambuf_iterator<char>());
            assert(kept == "do not overwrite me");
        }

        // A DIRECTORY there is refused, not deleted: it redirects nothing, and
        // removing it would be a bigger act than this is entitled to. Callers
        // (PrinterHistory's encoder among them) rely on the open failing.
        const fs::path tmpDir = dir / "target2.bin.tmp";
        ec.clear();
        fs::remove_all(tmpDir, ec);
        ec.clear();
        assert(fs::create_directory(tmpDir, ec) && !ec);
        std::error_code guard2;
        assert(!pom2::prepareTempPath(tmpDir, guard2));
        assert(fs::is_directory(tmpDir));
    }

    // ── A hard link planted at the temp name must not reach the target ──
    // A regular file at <target>.tmp that is a hard link TO the target
    // shares its inode: the old "regular = our own leftover; trunc is fine"
    // rule truncated the user's file before anything was committed,
    // violating the "target untouched on every failure path" contract.
#ifndef _WIN32
    {
        const fs::path victim = dir / "victim.img";
        const fs::path vtmp   = dir / "victim.img.tmp";
        const auto keep = pattern(4096, 0x3C);
        writeFile(victim, keep);
        std::error_code lec;
        fs::create_hard_link(victim, vtmp, lec);
        if (!lec) {
            ec.clear();
            assert(pom2::prepareTempPath(vtmp, ec) && !ec);
            assert(readFile(victim) == keep &&
                   "target truncated through the planted hard link");
            assert(!fs::exists(vtmp) && "planted hard link must be unlinked");

            // And the full commit still lands afterwards.
            const auto fresher = pattern(2048, 0x7E);
            ec.clear();
            assert(pom2::writeFileAtomic(victim, fresher.data(),
                                         fresher.size(), ec));
            assert(readFile(victim) == fresher);
        } else {
            std::printf("  (skipped: this filesystem has no hard links)\n");
        }
    }
#endif


    // ── The temp name is unique per process AND per call ────────────────
    // It used to be derived from the target alone (`<target>.tmp` /
    // `<target>.pom2tmp`), i.e. the name every POM2 on the machine picks. Two
    // instances sharing one $HOME — a second window, a kiosk session, a
    // headless run — both opened it with trunc, interleaved their writes, and
    // whichever renamed last published a file made of both.
    // (Bug hunt 2026-09-06 #H7.)
    {
        const fs::path t = dir / "unique.bin";
        assert(pom2::tempSiblingPath(t) != pom2::tempSiblingPath(t));
        assert(pom2::tempSiblingPath(t).string().rfind(t.string() + ".", 0) == 0);

        // ...and concurrent writers therefore never blend. Each thread writes
        // a payload of one repeated byte; whoever wins, the file must be one
        // of them in full and never a mixture.
        const fs::path shared = dir / "shared.bin";
        writeFile(shared, pattern(4096, 0x00));
        std::atomic<int> failures{0};
        auto writer = [&](uint8_t fill) {
            const std::vector<uint8_t> body(64 * 1024, fill);
            for (int i = 0; i < 40; ++i) {
                std::error_code wec;
                if (!pom2::writeFileAtomic(shared, body.data(), body.size(), wec)) {
                    std::fprintf(stderr, "concurrent replace, writer %02X, iteration %d: %s (%d)\n",
                                 static_cast<unsigned>(fill), i, wec.message().c_str(), wec.value());
                    ++failures;
                }
            }
        };
        std::thread a(writer, 0xA1);
        std::thread b(writer, 0xB2);
        a.join();
        b.join();
        assert(failures.load() == 0);
        const auto got = readFile(shared);
        assert(got.size() == 64 * 1024);
        const uint8_t first = got[0];
        assert(first == 0xA1 || first == 0xB2);
        for (uint8_t byte : got)
            assert(byte == first && "two writers blended into one file");

        // No temp debris left by either of them.
        int debris = 0;
        for (const auto& e : fs::directory_iterator(dir, ec)) {
            const std::string nm = e.path().filename().string();
            if (nm.size() > 8 && nm.compare(nm.size() - 8, 8, ".pom2tmp") == 0)
                ++debris;
        }
        assert(debris == 0);
    }

    // ── A symlinked TARGET is followed, not replaced ────────────────────
    // Renaming over `~/.config/POM2/state.cfg` when it is a symlink into a
    // dotfiles repo turned the link into a regular file: the user's setup was
    // quietly dismantled and their repo stopped tracking the file. Nobody
    // symlinks a path in order to have it replaced. (Bug hunt 2026-09-06 #H24.)
#ifndef _WIN32
    {
        const fs::path real = dir / "real_store.cfg";
        const fs::path link = dir / "link_store.cfg";
        writeFile(real, pattern(64, 0x11));
        std::error_code lec;
        fs::remove(link, lec);
        fs::create_symlink(real, link, lec);
        if (!lec) {
            const auto body = pattern(128, 0x99);
            ec.clear();
            assert(pom2::writeFileAtomic(link, body.data(), body.size(), ec));
            assert(fs::is_symlink(fs::symlink_status(link)) &&
                   "the symlink was replaced instead of followed");
            assert(readFile(real) == body &&
                   "the write did not reach the link's target");
        } else {
            std::printf("  (skipped: this filesystem has no symlinks)\n");
        }
    }

    // ── …and its temp file sits next to the TARGET, not the link ───────
    // The rename that publishes the temp cannot cross a filesystem. With the
    // temp beside the link, a disk image symlinked onto a USB stick failed
    // EVERY commit with cross_device_link: eject and swap refused, the flush
    // at quit failed, the session's writes were lost (bug hunt 2026-09-16).
    // Two filesystems cannot be summoned portably here, so pin the rule
    // itself: the link lives in one directory, its target in another, and
    // the temp must be in the target's.
    {
        const fs::path elsewhere = dir / "elsewhere";
        std::error_code lec;
        fs::create_directories(elsewhere, lec);
        const fs::path real = elsewhere / "real_disk.dsk";
        const fs::path link = dir / "link_disk.dsk";
        writeFile(real, pattern(64, 0x22));
        fs::remove(link, lec);
        fs::create_symlink(real, link, lec);
        if (!lec) {
            const fs::path targetTemp = pom2::tempSiblingPath(link);
            assert(fs::weakly_canonical(targetTemp.parent_path()) ==
                       fs::weakly_canonical(elsewhere) &&
                   "the temp file is a sibling of the LINK — a cross-device rename");
            // And the commit still lands on the target through the link.
            const auto body = pattern(96, 0x5A);
            ec.clear();
            assert(pom2::writeFileAtomic(link, body.data(), body.size(), ec));
            assert(fs::is_symlink(fs::symlink_status(link)));
            assert(readFile(real) == body);
        } else {
            std::printf("  (skipped: this filesystem has no symlinks)\n");
        }
    }
#endif

    // ── Stale temp debris is swept, live debris is not ─────────────────
    // A process killed between the write and the rename leaves its
    // `<target>.<pid>-<n>.pom2tmp` behind for good — the pid in the name
    // means no later run ever picks it up, and nothing collected them. Inside
    // a folder served as a ProDOS volume they are not even inert: the scan
    // turns them into files on the guest's volume. (Bug hunt 3 R6.)
    {
        const fs::path sweepDir = dir / "sweep";
        fs::create_directories(sweepDir, ec);
        const fs::path stale  = sweepDir / "disk.po.4242-1.pom2tmp";
        const fs::path liveTemp  = sweepDir / "disk.po.4243-1.pom2tmp";
        const fs::path keeper = sweepDir / "disk.po";
        writeFile(stale,  pattern(16, 0x01));
        writeFile(liveTemp,  pattern(16, 0x02));
        writeFile(keeper, pattern(16, 0x03));
        // Age only the first one: the sweep must not touch a temp another
        // POM2 may be writing through RIGHT NOW.
        fs::last_write_time(stale,
                            fs::file_time_type::clock::now() -
                                std::chrono::hours(48), ec);
        assert(!ec);

        assert(pom2::sweepStaleTempSiblings(sweepDir, 24) == 1);
        assert(!fs::exists(stale));
        assert(fs::exists(liveTemp)  && "a temp younger than the cutoff was swept");
        assert(fs::exists(keeper) && "the sweep touched a real file");
        // Idempotent, and a missing directory is not an error.
        assert(pom2::sweepStaleTempSiblings(sweepDir, 24) == 0);
        assert(pom2::sweepStaleTempSiblings(dir / "no_such_dir", 24) == 0);

        // The suffix the sweep looks for is the one tempSiblingPath hands out.
        const fs::path handed = pom2::tempSiblingPath(keeper);
        assert(handed.extension() == pom2::kTempSiblingSuffix);
    }

    // A media commit carries the image's mode across the inode swap as it is
    // AT THE RENAME. It used to read it before writing the payload, so a
    // notch set meanwhile (the Disk Library, during a 32 MiB HDV autosave)
    // was undone by the rename. The notch waits for the commit's lock, and
    // the commit waits for the notch's — pinned here with the lock held
    // across the window the old code left open. (Bug hunt 2026-09-16.)
    {
        const fs::path image = dir / "notched.po";
        writeFile(image, pattern(64, 0x10));
        std::string err;
        assert(pom2::setMediaNotch(image.string(), false, err));
        const fs::path commitTemp = pom2::tempSiblingPath(image);
        writeFile(commitTemp, pattern(64, 0x20));

        std::atomic<bool> renamed{false};
        std::thread committer;
        {
            std::unique_lock<std::mutex> hold(pom2::mediaPermissionMutex());
            committer = std::thread([&] {
                std::error_code cec;
                const bool ok = pom2::replaceMediaFileAtomic(commitTemp, image, cec);
                assert(ok && !cec);
                renamed = true;
            });
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            assert(!renamed && "the commit renamed without the permission lock");
            // The notch lands while the payload is "being written": the
            // chmod the UI does, done here with the lock we already hold.
            fs::permissions(image,
                            fs::perms::owner_write | fs::perms::group_write |
                                fs::perms::others_write,
                            fs::perm_options::remove, ec);
            assert(!ec);
        }
        committer.join();
        assert(renamed);
        assert(pom2::mediaFileIsReadOnly(image.string()) &&
               "the rename undid a notch set while the commit ran");
        assert(readFile(image) == pattern(64, 0x20));
        assert(pom2::setMediaNotch(image.string(), false, err));
    }

    {   // ── writeNewFileUnderFreeName: the takes saved at quit ──────────
        // The Mockingboard VGM/YM saved at quit tried one name once and lost
        // the capture when it was taken (bug hunt 2026-12-17); it now walks
        // the suffixes the .mid take does, never over a file.
        const fs::path sub = dir / "takes";
        const std::string a = "first take", b = "second take";
        fs::path written;
        std::string why;
        assert(pom2::writeNewFileUnderFreeName(sub, "pom2-x", ".vgm", a.data(), a.size(), written, why));
        assert(written == sub / "pom2-x.vgm" && readFile(written) == std::vector<uint8_t>(a.begin(), a.end()));
        assert(pom2::writeNewFileUnderFreeName(sub, "pom2-x", ".vgm", b.data(), b.size(), written, why));
        assert(written == sub / "pom2-x-2.vgm" && why.empty());
        assert(readFile(sub / "pom2-x.vgm") == std::vector<uint8_t>(a.begin(), a.end()));
        for (int n = 3; n <= 1000; ++n) std::ofstream(sub / ("pom2-x-" + std::to_string(n) + ".vgm")) << "keep";
        assert(!pom2::writeNewFileUnderFreeName(sub, "pom2-x", ".vgm", b.data(), b.size(), written, why));
        assert(written.empty() && why.find("no free name") != std::string::npos);
#ifndef _WIN32
        // A folder that cannot be made: false, with the reason.
        std::ofstream(dir / "blocker") << "a file";
        assert(!pom2::writeNewFileUnderFreeName(dir / "blocker" / "sub", "pom2-x", ".ym", a.data(),
                                                a.size(), written, why));
        assert(written.empty() && why.find("cannot write") != std::string::npos);
        fs::remove(dir / "blocker", ec);
#endif
        fs::remove_all(sub, ec);
    }

    fs::remove_all(dir, ec);
    std::printf("atomic_file_replace: all assertions passed\n");
    return 0;
}
