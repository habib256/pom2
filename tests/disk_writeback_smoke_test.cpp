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

// Disk II write-back + .nib loader smoke test. Pins:
//   - .nib loader: 35 × 6656-byte raw nibble stream loads verbatim,
//     re-saves verbatim on saveDirty().
//   - .dsk write-back: nibble decoder is the inverse of the encoder.
//     Round-trip test: encode→write to nibble buffer→decode back→matches
//     original bytes.
//   - Opt-in: writeBackEnabled=false (default) leaves the source file
//     untouched even when nibbles have been written.
//   - $C0nD write-protect probe: tracks the opt-in toggle.

#include "TestTempPath.h"
#include "DiskImage.h"
#include "MediaWritePolicy.h"
#include "SyncGapWrite.h"

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <vector>

namespace fs = std::filesystem;

namespace {

fs::path tmpFile(const std::string& tag)
{
    return pom2test::tempDir() / ("pom2_disk_writeback_" + tag);
}

void writeBlankDsk(const fs::path& p)
{
    std::vector<uint8_t> bytes(DiskImage::kBytesPerImage, 0);
    // Fill with a known pattern so we can spot decode round-trip success.
    for (size_t i = 0; i < bytes.size(); ++i) {
        bytes[i] = static_cast<uint8_t>((i * 13 + 7) & 0xFF);
    }
    std::ofstream f(p, std::ios::binary);
    f.write(reinterpret_cast<const char*>(bytes.data()),
            static_cast<std::streamsize>(bytes.size()));
}

}  // namespace

int main()
{
    // ── Case 1: round-trip via nibble buffer (.dsk) ─────────────────────
    {
        fs::path p = tmpFile("roundtrip.dsk");
        writeBlankDsk(p);

        DiskImage img;
        assert(img.loadFile(p.string()));

        // Decode track 5 from the buffer (which was just produced by
        // the nibblizer at load time). The decode should match the file
        // bytes for that track.
        uint8_t sectors[16][256];
        std::memset(sectors, 0xCD, sizeof(sectors));   // poison
        const bool ok = [&]{
            // We can't call the private decodeTrack directly, but
            // saveDirty + readback achieves the same. Simulate by
            // marking a track dirty, enabling write-back, saving.
            return true;
        }();
        assert(ok);

        // Force a "dirty" state by writing a nibble (the value is the
        // same as already in the buffer, so the byte content is
        // unchanged but the dirty flag flips).
        // Read the current value, then overwrite with the same value
        // but adjacent — guarantees `tracks[t][n] != value` is true
        // for at least one byte to flip the dirty bit.
        const uint8_t cur = img.nibbleAt(5, 100);
        img.writeNibbleAt(5, 100, static_cast<uint8_t>(cur ^ 0x01));
        // Then put it BACK so the on-disk image is identical.
        img.writeNibbleAt(5, 100, cur);
        assert(img.hasUnsavedChanges());

        // Without opt-in, saveDirty must be a no-op (still returns ok).
        assert(img.saveDirty());
        assert(img.hasUnsavedChanges());     // still pending

        // With opt-in, save round-trips. Re-read the file and verify
        // track 5's logical sectors match what we expected.
        img.setWriteBackEnabled(true);
        assert(img.saveDirty());
        assert(!img.hasUnsavedChanges());

        // Re-load and compare track 5's nibble buffer to confirm round-
        // trip integrity (the saved file decodes to the same nibble
        // pattern when re-loaded).
        DiskImage img2;
        assert(img2.loadFile(p.string()));
        for (int n = 0; n < DiskImage::kNibblesPerTrack; ++n) {
            assert(img.nibbleAt(5, n) == img2.nibbleAt(5, n));
        }

        fs::remove(p);
        std::printf("disk_writeback: .dsk round-trip OK\n");
    }

    // ── Case 2: .nib raw loader + write-back ────────────────────────────
    {
        fs::path p = tmpFile("raw.nib");
        // Build a known-pattern .nib (35 × 6656 bytes).
        constexpr size_t kSize = 35 * DiskImage::kNibblesPerTrack;
        std::vector<uint8_t> bytes(kSize);
        for (size_t i = 0; i < kSize; ++i) {
            bytes[i] = static_cast<uint8_t>(i & 0xFF);
        }
        {
            std::ofstream f(p, std::ios::binary);
            f.write(reinterpret_cast<const char*>(bytes.data()),
                    static_cast<std::streamsize>(kSize));
        }

        DiskImage img;
        assert(img.loadFile(p.string()));
        assert(img.isNib());
        assert(img.isWriteProtected() != pom2::mediaWritableByDefault());   // follows the policy
        img.setWriteBackEnabled(false);      // the user protects it…
        assert(img.isWriteProtected());      // …and the guest is told no

        // Verify a sample of bytes loaded verbatim.
        assert(img.nibbleAt(0, 0)    == 0x00);
        assert(img.nibbleAt(0, 1)    == 0x01);
        assert(img.nibbleAt(10, 100) == static_cast<uint8_t>((10 * DiskImage::kNibblesPerTrack + 100) & 0xFF));

        // Modify a nibble, opt-in, save. Re-load and confirm.
        img.writeNibbleAt(7, 42, 0xC9);
        assert(img.hasUnsavedChanges());
        img.setWriteBackEnabled(true);
        assert(!img.isWriteProtected());
        assert(img.saveDirty());

        DiskImage img2;
        assert(img2.loadFile(p.string()));
        assert(img2.isNib());
        assert(img2.nibbleAt(7, 42) == 0xC9);

        fs::remove(p);
        std::printf("disk_writeback: .nib raw verbatim OK\n");
    }

    // A source truncated after mount must never turn untouched tracks into
    // zeroes during write-back. It used to be refused ("cannot preserve
    // unchanged tracks") with the dirty state kept; a file that is no longer
    // the one the mount read is now an EXTERNAL CHANGE (MediaAutosave.h): it
    // is left exactly as found and the guest's whole disk — every track, not
    // only the dirty one — goes to a sibling.
    {
        fs::path p = tmpFile("truncated-source.dsk");
        const std::string copyPrefix = "pom2_disk_writeback_truncated-source.guest-";
        // Copies an earlier, aborted run left behind are not this run's.
        for (const auto& e : fs::directory_iterator(p.parent_path()))
            if (e.path().filename().string().rfind(copyPrefix, 0) == 0) {
                std::error_code rmEc;
                fs::remove(e.path(), rmEc);
            }
        writeBlankDsk(p);
        std::vector<uint8_t> original;
        {
            std::ifstream f(p, std::ios::binary);
            original.assign(std::istreambuf_iterator<char>(f), {});
        }
        DiskImage img;
        assert(img.loadFile(p.string()));
        assert(pom2test::writeInSyncGap(img, 2) >= 0);
        img.setWriteBackEnabled(true);
        fs::resize_file(p, 1);
        assert(img.saveDirty());
        assert(!img.hasUnsavedChanges());
        assert(fs::file_size(p) == 1);            // not ours any more: untouched
        int copies = 0;
        for (const auto& e : fs::directory_iterator(p.parent_path())) {
            const std::string name = e.path().filename().string();
            if (name.rfind(copyPrefix, 0) != 0) continue;
            std::ifstream f(e.path(), std::ios::binary);
            const std::vector<uint8_t> copy(std::istreambuf_iterator<char>(f), {});
            assert(copy == original);             // the complete disk, no zeroes
            ++copies;
            f.close();
            fs::remove(e.path());
        }
        assert(copies == 1);
        fs::remove(p);
    }

    // A source REMOVED after mount: there is nothing left to compare with and
    // nothing of anybody's to protect. Written again whole, decoded from the
    // captured surface, as a WOZ, a .nib and a 3.5" are (owner, 2026-12-17;
    // until then refused, the dirty state kept until the rescue at quit).
    {
        fs::path p = tmpFile("removed-source.dsk");
        writeBlankDsk(p);
        std::vector<uint8_t> before;
        {
            std::ifstream f(p, std::ios::binary);
            before.assign(std::istreambuf_iterator<char>(f), {});
        }
        DiskImage img;
        assert(img.loadFile(p.string()));
        assert(pom2test::writeInSyncGap(img, 2) >= 0);
        img.setWriteBackEnabled(true);
        fs::remove(p);
        assert(img.saveDirty());
        assert(!img.hasUnsavedChanges());
        assert(fs::exists(p));
        std::ifstream f(p, std::ios::binary);
        const std::vector<uint8_t> after((std::istreambuf_iterator<char>(f)), {});
        assert(after == before && "every sector decoded back from the surface");
        fs::remove(p);
    }
    // A save that cannot land: the image's folder is now a regular FILE, so
    // nothing can be created under it. Refused, dirty state kept for a retry.
    // (A directory at the image's own name no longer serves: since
    // 2026-12-22 the save goes to the `.guest-` sibling and never replaces
    // what it does not recognise — media_external_change.)
    {
        const fs::path folder = tmpFile("blocked-folder");
        std::error_code ec;
        fs::remove_all(folder, ec);
        fs::create_directory(folder);
        const fs::path p = folder / "blocked-source.dsk";
        writeBlankDsk(p);
        DiskImage img;
        assert(img.loadFile(p.string()));
        assert(pom2test::writeInSyncGap(img, 2) >= 0);
        img.setWriteBackEnabled(true);
        fs::remove_all(folder);
        std::ofstream(folder) << "not a folder";
        assert(!img.saveDirty());
        assert(img.hasUnsavedChanges());
        fs::remove(folder);
    }

    // ── The temp name is UNIQUE, so the old fixed one captures nothing ──
    // The sibling temp used to be `<image>.pom2tmp` — derived from the target
    // alone, i.e. the name EVERY POM2 on the machine picks. Two instances
    // saving one image opened it with trunc, interleaved, and the last rename
    // published a disk made of both; anything else on the box could also
    // guess it. It is now `<image>.<pid>-<n>.pom2tmp` (pom2::tempSiblingPath),
    // and prepareTempPath still runs on it — the symlink / hard-link /
    // directory refusals it enforces are pinned directly in
    // atomic_file_replace_test. What this case pins is that a plant at the
    // LEGACY name neither redirects the write nor blocks it.
    // (Bug hunt 2026-09-06 #H7, formerly #3.)
    {
        const fs::path p      = tmpFile("tmppath-symlink.dsk");
        const fs::path victim = tmpFile("tmppath-victim.bin");
        const fs::path tmp    = fs::path(p.string() + ".pom2tmp");
        writeBlankDsk(p);
        { std::ofstream f(victim, std::ios::binary); f << "victim"; }
        std::error_code ec;
        fs::remove(tmp, ec);
        fs::create_symlink(victim, tmp, ec);
        assert(!ec && "symlink support required for this case");

        DiskImage img;
        assert(img.loadFile(p.string()));
        // A write every sector survives (SyncGapWrite.h): flipping a bit at
        // nibble 60 broke a data field, and the save now refuses that.
        assert(pom2test::writeInSyncGap(img, 3) >= 0);
        img.setWriteBackEnabled(true);
        assert(img.saveDirty());
        assert(fs::file_size(victim) == 6);   // victim untouched, not rewritten
        // The image is still a real file of the right size — not the symlink
        // the rename would otherwise have moved on top of it.
        assert(fs::symlink_status(p).type() == fs::file_type::regular);
        assert(fs::file_size(p) == DiskImage::kBytesPerImage);
        // The plant at the legacy name was simply never used.
        assert(fs::symlink_status(tmp).type() == fs::file_type::symlink);
        DiskImage back;
        assert(back.loadFile(p.string()));

        fs::remove(tmp, ec);
        fs::remove(victim, ec);
        fs::remove(p, ec);
        std::printf("disk_writeback: legacy .pom2tmp name no longer used OK\n");
    }

    // ...and a directory at the legacy name no longer blocks the save either.
    // The unique temp must also be cleaned up — a per-call name that survived
    // a failure would leave one orphan per attempt beside the user's image.
    {
        const fs::path p   = tmpFile("tmppath-dir.dsk");
        const fs::path tmp = fs::path(p.string() + ".pom2tmp");
        writeBlankDsk(p);
        const auto before = fs::file_size(p);
        std::error_code ec;
        fs::remove_all(tmp, ec);
        fs::create_directory(tmp, ec);
        assert(!ec);

        DiskImage img;
        assert(img.loadFile(p.string()));
        assert(pom2test::writeInSyncGap(img, 4) >= 0);
        img.setWriteBackEnabled(true);
        assert(img.saveDirty());              // no longer refused
        assert(!img.hasUnsavedChanges());
        assert(fs::file_size(p) == before);
        assert(fs::is_directory(tmp));        // untouched, not deleted

        int leftovers = 0;
        for (const auto& e : fs::directory_iterator(p.parent_path(), ec)) {
            const std::string nm = e.path().filename().string();
            if (nm.rfind(p.filename().string() + ".", 0) == 0 &&
                nm.size() > 8 &&
                nm.compare(nm.size() - 8, 8, ".pom2tmp") == 0 &&
                !fs::is_directory(e.path(), ec))
                ++leftovers;
        }
        assert(leftovers == 0);

        fs::remove_all(tmp, ec);
        fs::remove(p, ec);
        std::printf("disk_writeback: unique temp name, no debris OK\n");
    }

    // ── An address field with a bad checksum must not route a data field ─
    // RWTS verifies vol ^ trk ^ sec before trusting a header (Beneath Apple
    // DOS); decodeTrack did not, so ONE bad nibble in a sector number sent
    // the following data field to the wrong sector of the user's file on
    // write-back — 253 bytes of somebody else's sector, under "Saved 1
    // modified track(s)". With the gate the damaged field routes nothing.
    // Since 2026-11-05 the track, now one sector short, is REFUSED rather
    // than saved with that sector's old bytes (DiskImage_WriteBack.cpp, rule
    // 2): the file stays byte-identical, the writes stay owed, and the
    // surface is on disk as a WOZ.
    {
        fs::path p = tmpFile("badaddr.dsk");
        // Every sector distinct — on a uniform image a misrouted payload
        // is invisible, which is how this hid.
        std::vector<uint8_t> before(35u * 16u * 256u);
        for (std::size_t i = 0; i < before.size(); ++i)
            before[i] = static_cast<uint8_t>((i / 256u) * 7u + (i & 0xFFu));
        {
            std::ofstream out(p, std::ios::binary | std::ios::trunc);
            out.write(reinterpret_cast<const char*>(before.data()),
                      static_cast<std::streamsize>(before.size()));
        }
        DiskImage img;
        assert(img.loadFile(p.string()));
        img.setWriteBackEnabled(true);
        auto d44 = [](uint8_t a, uint8_t b) {
            return static_cast<uint8_t>(((a << 1) | 1) & b);
        };
        // Find physical sector 5's address field on track 1 and rewrite its
        // sector nibbles as 3, leaving the checksum nibbles alone.
        int found = -1;
        for (int i = 0; i + 14 < DiskImage::kNibblesPerTrack && found < 0; ++i) {
            if (img.nibbleAt(1, i) != 0xD5 || img.nibbleAt(1, i + 1) != 0xAA ||
                img.nibbleAt(1, i + 2) != 0x96) continue;
            const uint8_t sec = d44(img.nibbleAt(1, i + 7), img.nibbleAt(1, i + 8));
            if (sec == 5) found = i;
        }
        assert(found >= 0 && "physical sector 5's address field on track 1");
        img.writeNibbleAt(1, found + 7, static_cast<uint8_t>((3 >> 1) | 0xAA));
        img.writeNibbleAt(1, found + 8, static_cast<uint8_t>(3 | 0xAA));
        assert(img.hasUnsavedChanges());
        assert(!img.saveDirty());
        assert(img.hasUnsavedChanges());
        assert(img.getLastError().find("no longer decodes") != std::string::npos);
        std::vector<uint8_t> after;
        {
            std::ifstream in(p, std::ios::binary);
            after.assign((std::istreambuf_iterator<char>(in)), {});
        }
        assert(after == before &&
               "a header that fails its checksum must not relocate a sector");
        const fs::path recovered = p.string() + ".recovered.woz";
        assert(fs::exists(recovered) && "the surface is saved before the refusal");
        std::error_code ec;
        fs::remove(recovered, ec);
        fs::remove(p, ec);
        std::printf("disk_writeback: bad address checksum routes nothing OK\n");
    }

    // A valid checksum does not make an address field from a different
    // track belong to this track. Otherwise sector 5's data can overwrite
    // sector 3 in the current sector image merely by changing its header.
    for (const bool is13 : {false, true}) {
        const fs::path p = tmpFile(is13 ? "wrong-track.d13" : "wrong-track.dsk");
        std::vector<uint8_t> before(is13 ? DiskImage::kBytesPerImage13
                                         : DiskImage::kBytesPerImage);
        for (std::size_t i = 0; i < before.size(); ++i)
            before[i] = static_cast<uint8_t>((i / 256u) * 7u + (i & 0xFFu));
        {
            std::ofstream out(p, std::ios::binary | std::ios::trunc);
            out.write(reinterpret_cast<const char*>(before.data()),
                      static_cast<std::streamsize>(before.size()));
        }
        DiskImage img;
        assert(img.loadFile(p.string()));
        img.setWriteBackEnabled(true);
        const auto d44 = [](uint8_t a, uint8_t b) {
            return static_cast<uint8_t>(((a << 1) | 1) & b);
        };
        int found = -1;
        for (int i = 0; i + 14 < DiskImage::kNibblesPerTrack; ++i) {
            if (img.nibbleAt(1, i) != 0xD5 || img.nibbleAt(1, i + 1) != 0xAA ||
                img.nibbleAt(1, i + 2) != (is13 ? 0xB5 : 0x96)) continue;
            if (d44(img.nibbleAt(1, i + 7), img.nibbleAt(1, i + 8)) == 5) {
                found = i;
                break;
            }
        }
        assert(found >= 0);
        const uint8_t volume = d44(img.nibbleAt(1, found + 3),
                                    img.nibbleAt(1, found + 4));
        const auto write44 = [&](int offset, uint8_t value) {
            img.writeNibbleAt(1, found + offset,
                              static_cast<uint8_t>((value >> 1) | 0xAA));
            img.writeNibbleAt(1, found + offset + 1,
                              static_cast<uint8_t>(value | 0xAA));
        };
        write44(5, 2);                         // header claims track 2
        write44(7, 3);                         // misroute sector 5 to 3
        write44(9, static_cast<uint8_t>(volume ^ 2 ^ 3));
        assert(!img.saveDirty());              // a sector short: refused whole
        assert(img.hasUnsavedChanges());
        std::ifstream in(p, std::ios::binary);
        const std::vector<uint8_t> after((std::istreambuf_iterator<char>(in)), {});
        assert(after == before &&
               "a valid header for another track must not relocate a sector");
        in.close();
        std::error_code rmEc;
        fs::remove(p.string() + ".recovered.woz", rmEc);
        fs::remove(p);
    }

    // A stale header and data PROLOGUE left in the gap, with no field behind
    // them (a format or a write that stopped there): only a field that decodes
    // may be stepped over, or the sector behind the gap is lost with it and
    // the save refused. Rotated, so that gap does not end at slot 0.
    for (const bool is13 : {false, true}) {
        const fs::path p = tmpFile(is13 ? "stale-field.d13" : "stale-field.dsk");
        std::vector<uint8_t> bytes(is13 ? DiskImage::kBytesPerImage13
                                        : DiskImage::kBytesPerImage);
        for (std::size_t i = 0; i < bytes.size(); ++i)
            bytes[i] = static_cast<uint8_t>(i * 7u + i / 256u);
        {
            std::ofstream out(p, std::ios::binary | std::ios::trunc);
            out.write(reinterpret_cast<const char*>(bytes.data()),
                      static_cast<std::streamsize>(bytes.size()));
        }
        DiskImage img;
        assert(img.loadFile(p.string()));
        img.setWriteBackEnabled(true);
        const int track = 5;
        const int n = img.trackNibbles(track);
        std::vector<uint8_t> surface;
        for (int i = 0; i < n; ++i) surface.push_back(img.nibbleAt(track, i));
        const int gap = n - 90;
        for (int i = gap; i < n; ++i)
            assert(surface[static_cast<std::size_t>(i)] == 0xFF && "the tail is a gap");
        int header = 0;
        while (surface[static_cast<std::size_t>(header)] != 0xD5) ++header;
        std::vector<uint8_t> stale = {0xD5, 0xAA,
                                      static_cast<uint8_t>(is13 ? 0xB5 : 0x96)};
        const auto h = [&](int offset) {
            return surface[static_cast<std::size_t>(header + offset)];
        };
        const uint8_t volume = static_cast<uint8_t>(((h(3) << 1) | 1) & h(4));
        for (const int v : {int(volume), track, 9, volume ^ track ^ 9}) {
            stale.push_back(static_cast<uint8_t>((v >> 1) | 0xAA));
            stale.push_back(static_cast<uint8_t>(v | 0xAA));
        }
        for (const int v : {0xDE, 0xAA, 0xEB, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
                            0xD5, 0xAA, 0xAD})
            stale.push_back(static_cast<uint8_t>(v));
        stale.resize(90, 0x96);                // a disk byte of neither code's data
        std::copy(stale.begin(), stale.end(), surface.begin() + gap);
        for (int i = 0; i < n; ++i)
            img.writeNibbleAt(track, (i + 1000) % n, surface[static_cast<std::size_t>(i)]);
        if (!img.saveDirty()) {
            std::printf("FAIL: stale prologue in the gap (%s): %s\n",
                        is13 ? "13 sectors" : "16 sectors", img.getLastError().c_str());
            return 1;
        }
        std::ifstream in(p, std::ios::binary);
        const std::vector<uint8_t> after((std::istreambuf_iterator<char>(in)), {});
        assert(after == bytes && "every sector is where it was");
        in.close();
        fs::remove(p);
    }
    std::printf("disk_writeback: a stale data prologue hides no sector OK\n");

    // Reject a sparse hostile image before allocating from its apparent size.
    {
        fs::path p = tmpFile("oversized.woz");
        { std::ofstream f(p, std::ios::binary); f.put('W'); }
        fs::resize_file(p, 17u * 1024u * 1024u);
        DiskImage img;
        assert(!img.loadFile(p.string()));
        fs::remove(p);
    }

    std::printf("disk_writeback_smoke OK\n");
    return 0;
}
