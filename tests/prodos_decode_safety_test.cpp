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

// ProDOS synth write-back path-traversal regression test.
//
// decodeVolumeToFolder walks a volume image's directory entries and writes
// each file back into a host folder. The image is GUEST-WRITABLE RAM, so a
// directory-entry name is untrusted: a crafted name like "../PWNED" was
// joined to the host folder unsanitized and escaped the jail when write-back
// was enabled. The decoder now rejects any name that isn't a safe single
// host component (isHostSafeProDOSName).
//
// Part 1 unit-tests the validator. Part 2 crafts a minimal ProDOS volume
// whose directory holds a malicious "../PWNED" file plus a benign "GOOD"
// file, decodes it into base/jail/inner, and asserts the escape file is NOT
// created in base/jail while the benign file IS written.
//
// Part 3 pins the OTHER untrusted-graph hazard: the same guest-writable
// image describes the directory GRAPH, and a subdir entry's key_pointer was
// only range-checked — nothing stopped it pointing at an ancestor block. The
// walk was then a cyclic graph explored to depth 16 with a fan-out of 13
// slots × 256 chained blocks per level, each visit doing a real
// fs::create_directories: a single block of 12 self-referential subdir
// entries is 12^17 visits, i.e. a permanent hang on the eject/save path that
// fills the host filesystem while it runs (measured: fan-out 2 → 262 142
// host directories in 7.2 s; fan-out 12 → still creating directories when
// killed at 25 s). Termination now rests on a per-decode set of expanded
// directory blocks plus a directory budget, not on the depth cap.

#include "TestTempPath.h"
#include "ProDOSHostNameMap.h"
#include "ProDOSVolume.h"
#include "TestTimeScale.h"

#include <algorithm>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <set>
#include <string>
#include <vector>

#ifndef _WIN32
#include <cstdlib>
#include <fcntl.h>
#include <future>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace {

constexpr size_t kBlk = 512;

// Write a directory entry into image[block][slot].
void putEntry(std::vector<std::uint8_t>& img, size_t block, size_t slot,
              std::uint8_t storage, const std::string& name,
              std::uint8_t fileType, std::uint16_t keyPtr, std::uint32_t eof)
{
    std::uint8_t* e = img.data() + block * kBlk + 4 + slot * 39;
    e[0x00] = static_cast<std::uint8_t>((storage << 4) | (name.size() & 0x0F));
    for (size_t i = 0; i < name.size() && i < 15; ++i)
        e[1 + i] = static_cast<std::uint8_t>(name[i]);
    e[0x10] = fileType;
    e[0x11] = keyPtr & 0xFF;
    e[0x12] = (keyPtr >> 8) & 0xFF;
    e[0x15] = eof & 0xFF;
    e[0x16] = (eof >> 8) & 0xFF;
    e[0x17] = (eof >> 16) & 0xFF;
}

// Set a directory block's next-block pointer (offset 2 of every dir block).
void setNextBlock(std::vector<std::uint8_t>& img, size_t block, std::uint16_t next)
{
    img[block * kBlk + 2] = static_cast<std::uint8_t>(next & 0xFF);
    img[block * kBlk + 3] = static_cast<std::uint8_t>((next >> 8) & 0xFF);
}

// Total directories anywhere under `root`, and the deepest nesting level.
void treeStats(const fs::path& root, size_t& count, size_t& maxDepth)
{
    count = 0;
    maxDepth = 0;
    if (!fs::exists(root)) return;
    for (auto it = fs::recursive_directory_iterator(root);
         it != fs::recursive_directory_iterator(); ++it) {
        if (!it->is_directory()) continue;
        ++count;
        maxDepth = std::max<size_t>(maxDepth,
                                    static_cast<size_t>(it.depth()) + 1);
        // Never walk an explosion to the end: bail out loudly instead.
        if (count > 4096) return;
    }
}

void testIncompleteDecodePreservesHostFiles(const fs::path& dir)
{
    fs::create_directories(dir);
    const auto writeFile = [](const fs::path& path, const std::vector<uint8_t>& bytes) {
        std::ofstream out(path, std::ios::binary);
        out.write(reinterpret_cast<const char*>(bytes.data()),
                  static_cast<std::streamsize>(bytes.size()));
        out.close();
        assert(out);
    };
    const auto slurp = [](const fs::path& path) {
        std::ifstream in(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    const auto rd16 = [](const uint8_t* p) { return std::size_t(p[0]) | std::size_t(p[1]) << 8; };
    const auto findRootEntry = [](const std::vector<uint8_t>& image, const char* name) {
        for (std::size_t block = 2; block <= 5; ++block)
            for (std::size_t slot = 0; slot < 13; ++slot) {
                const auto* entry = image.data() + block * kBlk + 4 + slot * 39;
                if ((entry[0] & 15) == std::strlen(name) &&
                    std::memcmp(entry + 1, name, std::strlen(name)) == 0) return entry;
            }
        return static_cast<const uint8_t*>(nullptr);
    };
    const std::vector<uint8_t> originalTree(129 * 1024, 'T');
    const std::vector<uint8_t> originalSapling(1024, 'S');
    writeFile(dir / "TREE.bin", originalTree);
    writeFile(dir / "SAPLING.bin", originalSapling);
    writeFile(dir / "GOOD.bin", {'A'});
    std::vector<uint8_t> img;
    assert(pom2::buildVolumeFromFolder(dir.string(), "HOST", img).ok);
    const auto* tree = findRootEntry(img, "TREE");
    const auto* sapling = findRootEntry(img, "SAPLING");
    const auto* good = findRootEntry(img, "GOOD");
    assert(tree && (tree[0] >> 4) == 3);
    assert(sapling && (sapling[0] >> 4) == 2);
    assert(good && (good[0] >> 4) == 1);
    const std::size_t master = rd16(tree + 0x11) * kBlk;
    const std::size_t treeIndex = (img[master] | (img[master + 256] << 8)) * kBlk;
    const std::size_t saplingIndex = rd16(sapling + 0x11) * kBlk;
    img[rd16(good + 0x11) * kBlk] = 'B';
    const auto pastEnd = img.size() / kBlk;
    // Break the second pointer in the master index, a tree's data index,
    // or a sapling's data index. Each still yields a readable prefix.
    for (const std::size_t index : {master, treeIndex, saplingIndex}) {
        auto incompleteFile = img;
        incompleteFile[index + 1] = static_cast<uint8_t>(pastEnd);
        incompleteFile[index + 257] = static_cast<uint8_t>(pastEnd >> 8);
        const auto decoded = pom2::decodeVolumeToFolder(incompleteFile, dir.string());
        assert(!decoded.ok && !decoded.aborted && decoded.filesUnsaved == 1);
        assert(decoded.error.find(index == saplingIndex ? "SAPLING" : "TREE") !=
               std::string::npos);
        assert(slurp(dir / "TREE.bin") == std::string(originalTree.begin(), originalTree.end()));
        assert(slurp(dir / "SAPLING.bin") ==
               std::string(originalSapling.begin(), originalSapling.end()));
        assert(slurp(dir / "GOOD.bin") == "B");
    }

    auto incompleteDirectory = img;
    setNextBlock(incompleteDirectory, 2, static_cast<std::uint16_t>(pastEnd));
    const auto incompleteDir = pom2::decodeVolumeToFolder(incompleteDirectory, dir.string());
    assert(!incompleteDir.ok && incompleteDir.aborted && !incompleteDir.error.empty());
    assert(pom2::decodeVolumeToFolder(img, dir.string()).ok);
    fs::remove_all(dir);
}

#ifndef _WIN32
// A served text file replaced on the host by a LINK to a FIFO (bug hunt
// 2026-12-22): `hostSpecialFile` read the link itself (symlink_status), saw
// a symlink, and let the text-exchange probe open the FIFO — an open that
// blocks until a writer comes, inside the commit every block image waits
// behind. The link is now followed: refused before anything opens it, the
// guest's file unsaved, the link and the FIFO left as they were. The decode
// runs on a thread with a deadline; on a hang the FIFO is opened for
// writing so the reader returns and the test fails instead of timing out.
void testLinkToFifoIsNeverOpened(const fs::path& dir)
{
    fs::create_directories(dir);
    { std::ofstream out(dir / "NOTES.txt", std::ios::binary); out << "a\nb\n"; }
    std::vector<uint8_t> img;
    assert(pom2::buildVolumeFromFolder(dir.string(), "HOST", img, /*convertText=*/true).ok);
    const auto names = pom2::takeFolderNameMap(dir.string());
    const uint8_t* notes = nullptr;
    for (std::size_t slot = 0; slot < 13 && !notes; ++slot) {
        const uint8_t* e = img.data() + 2 * kBlk + 4 + slot * 39;
        if ((e[0] & 15) == 5 && std::memcmp(e + 1, "NOTES", 5) == 0) notes = e;
    }
    assert(notes && notes[0x10] == 0x04);
    img[(std::size_t(notes[0x11]) | std::size_t(notes[0x12]) << 8) * kBlk] = 'Z';   // the guest edits it

    const fs::path fifo = dir / "pipe";
    fs::remove(dir / "NOTES.txt");
    assert(::mkfifo(fifo.c_str(), 0600) == 0);
    fs::create_symlink("pipe", dir / "NOTES.txt");

    std::set<std::string> sticky;
    auto run = std::async(std::launch::async, [&] {
        return pom2::decodeVolumeToFolder(img, dir.string(), nullptr, &sticky, true, names.get());
    });
    if (run.wait_for(std::chrono::seconds(30 * pom2test::timeScale())) != std::future_status::ready) {
        std::printf("FAIL: the decode opened a FIFO through a link and blocked\n");
        while (run.wait_for(std::chrono::milliseconds(10)) != std::future_status::ready) {
            const int fd = ::open(fifo.c_str(), O_WRONLY | O_NONBLOCK);   // release the reader
            if (fd >= 0) ::close(fd);
        }
        std::exit(1);
    }
    const auto d = run.get();
    assert(!d.ok && d.filesUnsaved == 1 && "the guest's file is not saved, and the save says so");
    assert(fs::is_symlink(fs::symlink_status(dir / "NOTES.txt")));
    assert(fs::is_fifo(fs::symlink_status(fifo)));
    fs::remove_all(dir);
}
#endif

} // namespace

int main()
{
    // ── Part 1: the validator ────────────────────────────────────────────
    using pom2::isHostSafeProDOSName;
    assert(isHostSafeProDOSName("GOOD"));
    assert(isHostSafeProDOSName("A"));
    assert(isHostSafeProDOSName("NOTES.DATA"));
    assert(isHostSafeProDOSName("HELLO.BIN"));
    assert(!isHostSafeProDOSName(""));
    assert(!isHostSafeProDOSName("."));
    assert(!isHostSafeProDOSName(".."));
    assert(!isHostSafeProDOSName("../X"));
    assert(!isHostSafeProDOSName("a/b"));
    assert(!isHostSafeProDOSName("a\\b"));
    assert(!isHostSafeProDOSName(std::string("a\0b", 3)));  // embedded NUL
    assert(!isHostSafeProDOSName("has space"));
    assert(!isHostSafeProDOSName("0123456789ABCDEF"));       // 16 chars > 15

    // ── Part 2: end-to-end decode escape attempt ─────────────────────────
    const fs::path base = pom2test::tempDir() / "pom2_decode_safety";
    fs::remove_all(base);
    testIncompleteDecodePreservesHostFiles(base / "incomplete_decode");
#ifndef _WIN32
    testLinkToFifoIsNeverOpened(base / "fifo_link");
#endif
    const fs::path jail  = base / "jail";
    const fs::path inner = jail / "inner";          // hostFolder for the decode
    const fs::path escapeTarget = jail / "PWNED";   // where "../PWNED" would land
    const fs::path benign       = inner / "GOOD";

    std::vector<std::uint8_t> img(8 * kBlk, 0);     // 8 blocks (≥ kFirstDataBlock)

    // Block 2 = volume directory key block. Slot 0 = volume header (storage
    // 0xF → skipped). Next-block pointer (offset 2) = 0 → stop after block 2.
    putEntry(img, 2, 0, /*storage=*/0xF, "VOL", 0x0F, 0, 0);
    // Slot 1: malicious seedling file "../PWNED" → data in block 6.
    putEntry(img, 2, 1, /*seedling=*/0x1, "../PWNED", 0x06, /*key=*/6, /*eof=*/4);
    // Slot 2: benign seedling file "GOOD" → data in block 5. file_type 0x00
    // (typeless) so the decoded host name is verbatim "GOOD" (no extension).
    putEntry(img, 2, 2, /*seedling=*/0x1, "GOOD", 0x00, /*key=*/5, /*eof=*/4);

    std::memcpy(img.data() + 6 * kBlk, "PWND", 4);
    std::memcpy(img.data() + 5 * kBlk, "DATA", 4);

    pom2::ProDOSDecodeResult r = pom2::decodeVolumeToFolder(img, inner.string());
    assert(r.ok);

    // The traversal must have been blocked: no file outside the jail folder.
    assert(!fs::exists(escapeTarget) && "‘../PWNED’ escaped the host folder!");
    // …and the benign file must still decode normally.
    assert(fs::exists(benign) && "benign file should still be written");
    assert(r.filesWritten == 1);
    assert(r.filesSkipped >= 1);

    // ── Part 3a: subdir entry whose key_pointer is its own block ─────────
    // One self-referential entry is the cheap, non-destructive shape of the
    // bomb: against the unbounded walk it still recreates D1/D1/D1/… down to
    // the depth cap. The decoder must create nothing at all — the target
    // block is already being walked.
    {
        const fs::path root = base / "cycle_self";
        std::vector<std::uint8_t> bad(16 * kBlk, 0);
        putEntry(bad, 2, 0, /*storage=*/0xF, "VOL", 0x0F, 0, 0);
        putEntry(bad, 2, 1, /*subdir entry=*/0xD, "D1", 0x0F, /*key=*/2, 0);

        const auto t0 = std::chrono::steady_clock::now();
        pom2::ProDOSDecodeResult c = pom2::decodeVolumeToFolder(bad, root.string());
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now() - t0).count();

        size_t dirs = 0, deepest = 0;
        treeStats(root, dirs, deepest);
        assert(c.ok);
        assert(dirs == 0 && "self-referential subdir must not mint host dirs");
        assert(deepest == 0);
        assert(c.dirsCreated == 0);
        assert(c.dirsSkipped >= 1 && "the cycle must be reported, not silent");
        assert(ms < 2000 * pom2test::timeScale() && "decode of a cyclic volume must terminate promptly");
    }

    // ── Part 3b: 12 sibling entries aliasing one directory block ─────────
    // The fan-out dimension. Every slot in the key block names the same
    // target block, so only the first may be expanded; the rest are aliases
    // and must be refused before they create anything.
    {
        const fs::path root = base / "cycle_alias";
        std::vector<std::uint8_t> bad(16 * kBlk, 0);
        putEntry(bad, 2, 0, /*storage=*/0xF, "VOL", 0x0F, 0, 0);
        for (int i = 1; i <= 12; ++i) {
            putEntry(bad, 2, static_cast<size_t>(i), /*subdir entry=*/0xD,
                     "D" + std::to_string(i), 0x0F, /*key=*/4, 0);
        }

        const auto t0 = std::chrono::steady_clock::now();
        pom2::ProDOSDecodeResult c = pom2::decodeVolumeToFolder(bad, root.string());
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now() - t0).count();

        size_t dirs = 0, deepest = 0;
        treeStats(root, dirs, deepest);
        assert(c.ok);
        assert(dirs == 1 && "only the first entry may expand a given block");
        assert(c.dirsCreated == 1);
        assert(c.dirsSkipped == 11);
        assert(ms < 2000 * pom2test::timeScale());
    }

    // ── Part 3c: directory block chain that loops back on itself ─────────
    // The 256-iteration `guard` bounded this one, but it still replayed both
    // blocks 128 times each. Revisiting a walked block now ends the chain.
    {
        const fs::path root = base / "cycle_chain";
        std::vector<std::uint8_t> bad(16 * kBlk, 0);
        putEntry(bad, 2, 0, /*storage=*/0xF, "VOL", 0x0F, 0, 0);
        putEntry(bad, 2, 1, /*seedling=*/0x1, "F1", 0x00, /*key=*/6, /*eof=*/4);
        putEntry(bad, 3, 1, /*seedling=*/0x1, "F2", 0x00, /*key=*/7, /*eof=*/4);
        setNextBlock(bad, 2, 3);
        setNextBlock(bad, 3, 2);          // ← loop
        std::memcpy(bad.data() + 6 * kBlk, "AAAA", 4);
        std::memcpy(bad.data() + 7 * kBlk, "BBBB", 4);

        pom2::ProDOSDecodeResult c = pom2::decodeVolumeToFolder(bad, root.string());
        assert(c.ok);
        assert(c.filesWritten == 2);
        assert(c.dirsSkipped == 1 && "the chain loop must be reported");
        assert(fs::exists(root / "F1") && fs::exists(root / "F2"));
    }

    // A host file the build HID from the volume (>24-bit ProDOS EOF) is not the
    // guest's new file of the same name: the decode must not overwrite it
    // (bug hunt 2026-09-29 — `BSAVE PHOTO` replaced a 200 KB photo.bin).
    {
        const fs::path served = base / "hidden_served";
        const fs::path guest  = base / "hidden_guest";
        fs::create_directories(served);
        fs::create_directories(guest);
        constexpr std::uintmax_t kHiddenBytes = 0x1000000;
        { std::FILE* f = std::fopen((served / "photo.bin").string().c_str(), "wb");
          std::fputc('H', f); std::fclose(f); }
        fs::resize_file(served / "photo.bin", kHiddenBytes); // sparse, no large allocation
        { std::FILE* f = std::fopen((served / "a.txt").string().c_str(), "wb");
          std::fwrite("hello", 1, 5, f); std::fclose(f); }
        std::vector<std::uint8_t> vol;
        const auto b = pom2::buildVolumeFromFolder(served.string(), "HOST", vol);
        assert(b.ok && b.filesSkipped == 1);
        const auto mountTime = fs::file_time_type::clock::now();
        // The directory the guest ends with: a.txt, plus a small PHOTO.
        { std::FILE* f = std::fopen((guest / "photo.bin").string().c_str(), "wb");
          std::fwrite("tiny", 1, 4, f); std::fclose(f); }
        { std::FILE* f = std::fopen((guest / "a.txt").string().c_str(), "wb");
          std::fwrite("hello", 1, 5, f); std::fclose(f); }
        std::vector<std::uint8_t> after;
        assert(pom2::buildVolumeFromFolder(guest.string(), "HOST", after).ok);
        const auto decoded = pom2::decodeVolumeToFolder(after, served.string(), &mountTime);
        assert(decoded.ok);
        assert(fs::file_size(served / "photo.bin") == kHiddenBytes &&
               "the guest's new PHOTO overwrote a host file it never saw");
        bool saved = false;               // the guest's file landed beside it
        for (const auto& de : fs::directory_iterator(served))
            if (de.path().filename() != "photo.bin" && de.path().filename() != "a.txt" &&
                fs::file_size(de.path()) == 4)
                saved = true;
        assert(saved && "the guest's PHOTO was not written under a fresh name");
    }

    // ── Part 6: past the depth cap (STORAGE-014 #4) ──────────────────────
    // D1/…/D17: the 17th level is deeper than the decode walks. Empty, it is
    // what the build serves for a too-deep host folder and nothing is lost —
    // the save succeeds with no error. Holding a file the guest wrote, the
    // save FAILS and names it; it used to report ok with the file gone.
    for (const bool withFile : { false, true }) {
        const fs::path root = base / (withFile ? "deep_file" : "deep_empty");
        std::vector<std::uint8_t> deep(32 * kBlk, 0);
        putEntry(deep, 2, 0, /*storage=*/0xF, "VOL", 0x0F, 0, 0);
        putEntry(deep, 2, 1, /*subdir=*/0xD, "D1", 0x0F, /*key=*/6, kBlk);
        for (int level = 1; level <= 17; ++level) {
            const size_t blk = 5 + static_cast<size_t>(level);          // 6..22
            putEntry(deep, blk, 0, /*subdir header=*/0xE, "D" + std::to_string(level), 0x75, 0, 0);
            if (level < 17)
                putEntry(deep, blk, 1, 0xD, "D" + std::to_string(level + 1), 0x0F,
                         static_cast<std::uint16_t>(blk + 1), kBlk);
            else if (withFile)
                putEntry(deep, blk, 1, /*seedling=*/0x1, "DEEP", 0x00, /*key=*/24, 4);
        }
        std::memcpy(deep.data() + 24 * kBlk, "DATA", 4);
        const auto d = pom2::decodeVolumeToFolder(deep, root.string());
        if (withFile) {
            assert(!d.ok && d.filesUnsaved == 1 && "a file past the depth cap is a failed save");
        } else {
            assert(d.ok && d.error.empty() && !d.aborted &&
                   "an empty too-deep folder (the build's stand-in) is no error");
        }
    }

    // ── MED-4 (bug hunt 2026-11-01 round 2): the WRITE budget is charged for
    // what is written, not for every file read. Forty 15 MiB sparse files the
    // host already holds byte for byte (600 MiB, past the 512 MiB write
    // budget) and one small new file: the decode used to charge all forty,
    // run out, refuse the last few and the new one, and fail the whole
    // write-back for good — naming files that were fine. Host files are
    // sparse (resize_file), so the test costs no disk.
    {
        const fs::path root = base / "budget_unchanged";
        fs::create_directories(root);
        constexpr std::uint32_t kEof = 15u << 20;
        std::vector<std::uint8_t> vol(16 * kBlk, 0);   // block 6 = zero data block
        putEntry(vol, 2, 0, /*storage=*/0xF, "VOL", 0x0F, 0, 0);
        int made = 0;
        for (size_t block = 2; block <= 5 && made < 40; ++block) {
            for (size_t slot = (block == 2 ? 1 : 0); slot < 13 && made < 40; ++slot) {
                char name[16];
                std::snprintf(name, sizeof name, "F%02d", made);
                putEntry(vol, block, slot, /*seedling=*/0x1, name, 0x00, /*key=*/6, kEof);
                std::FILE* f = std::fopen((root / name).string().c_str(), "wb");
                assert(f);
                std::fclose(f);
                fs::resize_file(root / name, kEof);   // all zeros, as the volume reads
                ++made;
            }
            if (block < 5) setNextBlock(vol, block, static_cast<std::uint16_t>(block + 1));
        }
        putEntry(vol, 5, 12, /*seedling=*/0x1, "NEW", 0x00, /*key=*/7, /*eof=*/5);
        std::memcpy(vol.data() + 7 * kBlk, "HELLO", 5);

        const auto d = pom2::decodeVolumeToFolder(vol, root.string());
        if (!d.ok || d.filesUnsaved != 0 || d.filesWritten != 1) {
            std::printf("FAIL: 600 MiB of unchanged files exhausted the write budget "
                        "(ok=%d unsaved=%zu written=%zu: %s)\n", d.ok ? 1 : 0,
                        static_cast<size_t>(d.filesUnsaved),
                        static_cast<size_t>(d.filesWritten), d.error.c_str());
            return 1;
        }
        assert(fs::file_size(root / "NEW") == 5);
    }

    // MED-5: the build's name map is recorded and taken by the FOLDER, not by
    // its spelling — a trailing slash or a "./" must find the same entry.
    {
        pom2::recordFolderNameMap("/tmp/pom2_med5/f/", std::make_shared<const pom2::HostNameMap>());
        assert(pom2::takeFolderNameMap("/tmp/pom2_med5/./f") != nullptr &&
               "one folder, two spellings, one registry entry");
        assert(pom2::takeFolderNameMap("/tmp/pom2_med5/f") == nullptr && "taken once");
        pom2::recordFolderScanStart("/tmp/pom2_med5/g");
        assert(pom2::takeFolderScanStart("/tmp/pom2_med5/g/").has_value());
    }

    fs::remove_all(base);
    std::printf("OK prodos_decode_safety (validator + traversal blocked, "
                "benign OK, cyclic volume bounded)\n");
    return 0;
}
