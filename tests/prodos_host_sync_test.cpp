// The host-folder sync (docs/dev/storage-prodos-host-folder.md § ProDOS host folder (`prodos_folder/`)): what it never overwrites
// on the host, how it numbers a name, and that it is an opt-in.

#include "TestTempPath.h"
#include "EmulationController.h"
#include "ProDOSHardDiskCard.h"
#include "ProDOSHostNameMap.h"
#include "ProDOSVolume.h"
#include "Settings.h"
#include "SlotBus.h"
#include "StorageCoordinator.h"

#include "MediaWritePolicy.h"

#undef NDEBUG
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
#include <unordered_set>
#include <vector>

namespace fs = std::filesystem;

constexpr std::size_t kBlockBytes = 512;

static void writeFile(const fs::path& path, const std::vector<std::uint8_t>& data)
{
    std::ofstream f(path, std::ios::binary);
    assert(f.good());
    if (!data.empty()) {
        f.write(reinterpret_cast<const char*>(data.data()),
                static_cast<std::streamsize>(data.size()));
    }
    assert(f.good());
}

static fs::path makeTempDir(const std::string& tag)
{
    fs::path dir = pom2test::tempDir() / ("pom2_prodos_sync_" + tag);
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    return dir;
}

static std::uint16_t rd16(const std::uint8_t* p) { return static_cast<std::uint16_t>(p[0] | (p[1] << 8)); }

static std::string slurp(const fs::path& p)
{
    std::ifstream f(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f),
                       std::istreambuf_iterator<char>());
}

static std::uint8_t* findRootEntry(std::vector<std::uint8_t>& img, const char* name)
{
    for (int blk = 2; blk <= 5; ++blk)
        for (int e = 0; e < 13; ++e) {
            std::uint8_t* ent = img.data() + blk * kBlockBytes + 4 + e * 39;
            const int nl = ent[0] & 0x0F;
            if ((ent[0] >> 4) != 0 && (ent[0] >> 4) < 4 &&
                nl == static_cast<int>(std::strlen(name)) && std::memcmp(ent + 1, name, nl) == 0)
                return ent;
        }
    return nullptr;
}

// A host file this mount neither served nor wrote is never overwritten,
// whatever its date says: moved in, replaced with the date kept, edited and
// then passed over by a save, or belonging to another entry. And the guest's
// own files keep being written, pass after pass.
static void testForeignHostFilesAreKept()
{
    const auto conflicts = [](const fs::path& dir) {
        int n = 0;
        std::error_code ec;
        for (const auto& f : fs::recursive_directory_iterator(dir / ".pom2-conflicts", ec))
            n += f.is_regular_file() ? 1 : 0;
        return n;
    };
    const fs::path dir = makeTempDir("foreign");
    writeFile(dir / "A.txt",    {'a', 'a', 'a'});
    writeFile(dir / "B.txt",    {'b', 'b', 'b'});
    writeFile(dir / "SLOT.txt", {'s', 's', 's'});
    std::vector<std::uint8_t> img;
    assert(pom2::buildVolumeFromFolder(dir.string(), "HOST", img).ok);
    const auto names = pom2::takeFolderNameMap(dir.string());
    const auto stamp = fs::last_write_time(dir / "A.txt") + std::chrono::hours(24);   // everything is "older"
    std::set<std::string> sticky;
    const auto save = [&] {
        return pom2::decodeVolumeToFolder(img, dir.string(), &stamp, &sticky, false, names.get()).ok;
    };
    const auto poke = [&](const char* name, std::uint8_t c) {
        std::uint8_t* e = findRootEntry(img, name);
        assert(e);
        img[rd16(e + 0x11) * kBlockBytes] = c;
    };

    // The guest's own writes land, twice.
    poke("A", '1');
    assert(save() && slurp(dir / "A.txt") == "1aa" && conflicts(dir) == 0);
    poke("A", '2');
    assert(save() && slurp(dir / "A.txt") == "2aa" && conflicts(dir) == 0);

    // Replaced on the host with an old date, and changed by the guest too.
    writeFile(dir / "A.txt", {'H', 'O', 'S', 'T'});
    poke("A", '3');
    assert(save() && slurp(dir / "A.txt") == "HOST" && conflicts(dir) == 1);

    // Edited on the host, passed over by a save, then changed by the guest.
    writeFile(dir / "B.txt", {'E', 'D', 'I', 'T'});
    assert(save() && slurp(dir / "B.txt") == "EDIT");
    poke("B", '1');
    assert(save() && slurp(dir / "B.txt") == "EDIT" && conflicts(dir) == 2);

    // Moved in: a file the guest never saw, whose name it then takes.
    writeFile(dir / "NEW.txt", {'M', 'I', 'N', 'E'});
    std::uint8_t* slot = findRootEntry(img, "SLOT");
    assert(slot);
    slot[0] = static_cast<std::uint8_t>((slot[0] & 0xF0) | 3);
    std::memcpy(slot + 1, "NEW", 3);
    poke("NEW", 'g');
    assert(save() && slurp(dir / "NEW.txt") == "MINE" && conflicts(dir) == 3);
}

// DOC (doc.bin) saved again as a text file: DOC.txt is the name of doc.txt, which
// another entry holds. The guest's file takes a suffix; nothing is in conflict.
static void testNewNameOfAnotherEntry()
{
    const fs::path dir = makeTempDir("othername");
    writeFile(dir / "doc.bin", {'b', 'i', 'n'});
    writeFile(dir / "doc.txt", {'t', 'x', 't'});
    std::vector<std::uint8_t> img;
    assert(pom2::buildVolumeFromFolder(dir.string(), "HOST", img).ok);
    const auto names = pom2::takeFolderNameMap(dir.string());
    std::uint8_t* doc = findRootEntry(img, "DOC");
    assert(doc && findRootEntry(img, "DOC.TXT"));
    doc[0x10] = 0x04;
    doc[0x1F] = doc[0x20] = 0;
    img[rd16(doc + 0x11) * kBlockBytes] = 'N';
    const auto stamp = fs::last_write_time(dir / "doc.txt") + std::chrono::hours(24);
    std::set<std::string> sticky;
    assert(pom2::decodeVolumeToFolder(img, dir.string(), &stamp, &sticky, false, names.get()).ok);
    assert(slurp(dir / "doc.txt") == "txt" && !fs::exists(dir / ".pom2-conflicts"));
    // On a case-sensitive host the suffix goes on the spelling already there.
    const bool upper = fs::exists(dir / "DOC.1.txt");
    assert(slurp(dir / (upper ? "DOC.1.txt" : "doc.1.txt")) == "Nin");
}

// The guest deleted the file NOTES and made a directory of that name. Its deletes are
// not mirrored, so the host file is still there: the directory takes
// a suffix, on this save and every later one, and no save fails.
static void testDirectoryOverAHostFile()
{
    const fs::path dir = makeTempDir("dirfile");
    writeFile(dir / "NOTES", {'n'});
    fs::create_directories(dir / "SUB");
    writeFile(dir / "SUB" / "A.txt", {'a', 'a'});
    fs::create_directories(dir / "NOTES.1");   // another entry's: not to be merged into
    writeFile(dir / "NOTES.1" / "B.txt", {'b'});
    std::vector<std::uint8_t> img;
    assert(pom2::buildVolumeFromFolder(dir.string(), "HOST", img).ok);
    const auto names = pom2::takeFolderNameMap(dir.string());
    std::uint8_t* file = findRootEntry(img, "NOTES");
    assert(file);
    file[0] = 0;
    for (int blk = 2; blk <= 5; ++blk)
        for (int e = 0; e < 13; ++e) {
            std::uint8_t* ent = img.data() + blk * kBlockBytes + 4 + e * 39;
            if (ent[0] == 0xD3 && std::memcmp(ent + 1, "SUB", 3) == 0) {
                ent[0] = 0xD5;
                std::memcpy(ent + 1, "NOTES", 5);
            }
        }
    const auto stamp = fs::last_write_time(dir / "NOTES") + std::chrono::hours(24);
    std::set<std::string> sticky;
    for (int pass = 0; pass < 2; ++pass) {     // and the second save goes to the same place
        const auto r = pom2::decodeVolumeToFolder(img, dir.string(), &stamp, &sticky, false, names.get());
        assert(r.ok && r.filesSkipped == 0);
        assert(slurp(dir / "NOTES") == "n" && slurp(dir / "NOTES.1" / "B.txt") == "b");
        assert(slurp(dir / "NOTES.2" / "A.txt") == "aa" && !fs::exists(dir / "NOTES.1" / "A.txt"));
        assert(!fs::exists(dir / "NOTES.3") && !fs::exists(dir / ".pom2-conflicts"));
    }
}

// The same in a directory the mount did not serve: the guest made GAMES, the
// user moved in a GAMES of their own, its files dated before the mount.
static void testUnservedDirectory()
{
    const fs::path dir = makeTempDir("unserved");
    fs::create_directories(dir / "GAMES");
    writeFile(dir / "GAMES" / "HELLO.txt", {'g', 'g'});
    std::vector<std::uint8_t> img;
    assert(pom2::buildVolumeFromFolder(dir.string(), "HOST", img).ok);
    // Served to nobody: the folder the map knows is another one.
    fs::rename(dir / "GAMES", dir / "ELSEWHERE");
    (void)pom2::takeFolderNameMap(dir.string());
    std::vector<std::uint8_t> other;
    assert(pom2::buildVolumeFromFolder(dir.string(), "HOST", other).ok);
    const auto names = pom2::takeFolderNameMap(dir.string());
    fs::remove_all(dir / "ELSEWHERE");
    fs::create_directories(dir / "GAMES");
    writeFile(dir / "GAMES" / "HELLO.txt", {'M', 'I', 'N', 'E'});
    const auto stamp = fs::last_write_time(dir / "GAMES" / "HELLO.txt") + std::chrono::hours(24);
    std::set<std::string> sticky;
    assert(pom2::decodeVolumeToFolder(img, dir.string(), &stamp, &sticky, false, names.get()).ok);
    assert(slurp(dir / "GAMES" / "HELLO.txt") == "MINE");
    int conflicts = 0;
    for (const auto& f : fs::recursive_directory_iterator(dir / ".pom2-conflicts"))
        conflicts += f.is_regular_file() ? 1 : 0;
    assert(conflicts == 1);
}

// Under text conversion a text file the guest turned into a program is still
// the file that was served: no conflict with itself.
static void testRetypeUnderConversion()
{
    const fs::path dir = makeTempDir("retype");
    writeFile(dir / "NOTES.txt", {'a', '\n', 'b', '\n'});
    std::vector<std::uint8_t> img;
    assert(pom2::buildVolumeFromFolder(dir.string(), "HOST", img, true).ok);
    const auto names = pom2::takeFolderNameMap(dir.string());
    std::uint8_t* e = findRootEntry(img, "NOTES");
    assert(e);
    e[0x10] = 0xFC; e[0x1F] = 0x01; e[0x20] = 0x08;          // BAS, $0801
    img[rd16(e + 0x11) * kBlockBytes] = 'P';
    const auto stamp = fs::last_write_time(dir / "NOTES.txt") + std::chrono::hours(24);
    std::set<std::string> sticky;
    assert(pom2::decodeVolumeToFolder(img, dir.string(), &stamp, &sticky, true, names.get()).ok);
    assert(fs::exists(dir / "NOTES.bas") && !fs::exists(dir / ".pom2-conflicts"));
}

// A host directory in the way of one file does not stop the others, and a
// numbered name keeps the type.
static void testDirectoryInTheWay()
{
    const fs::path dir = makeTempDir("dirclash");
    writeFile(dir / "DATA", {'d'});
    writeFile(dir / "Z.txt", {'z', 'z'});
    std::vector<std::uint8_t> img;
    assert(pom2::buildVolumeFromFolder(dir.string(), "HOST", img).ok);
    const auto names = pom2::takeFolderNameMap(dir.string());
    fs::remove(dir / "DATA");
    fs::create_directory(dir / "DATA");
    std::uint8_t* data = findRootEntry(img, "DATA");
    std::uint8_t* z = findRootEntry(img, "Z");
    assert(data && z);
    img[rd16(data + 0x11) * kBlockBytes] = 'D';
    img[rd16(z + 0x11) * kBlockBytes] = 'Z';
    std::set<std::string> sticky;
    const auto stamp = fs::last_write_time(dir / "Z.txt") + std::chrono::hours(24);
    const auto r = pom2::decodeVolumeToFolder(img, dir.string(), &stamp, &sticky, false, names.get());
    assert(r.ok && slurp(dir / "Z.txt") == "Zz" && fs::is_directory(dir / "DATA"));
    assert(slurp(dir / "DATA#000000") == "D" && "the file under its tagged name");

    std::unordered_set<std::string> used;
    assert(pom2::reserveHostName(used, "NOTES.txt") == "NOTES.txt");
    assert(pom2::reserveHostName(used, "NOTES.txt") == "NOTES.1.txt");
    assert(pom2::reserveHostName(used, "PIC#062000") == "PIC#062000");
    assert(pom2::reserveHostName(used, "PIC#062000") == "PIC.1#062000");
}

// 1002 host files whose names all sanitise to the same fifteen letters: the
// base and its .1 to .999 give 1000 distinct entries, and the last two are
// SKIPPED (`uniqueName` finds no free spelling). Two entries of one name must
// never be served: the guest opens only the first, and the decode's name→source
// replay maps them onto one host file.
static void testNameCollisionsRunOut()
{
    const fs::path dir = makeTempDir("collide");
    fs::create_directories(dir / "SUB");
    for (int i = 0; i < 1002; ++i) {
        char leaf[32];
        std::snprintf(leaf, sizeof leaf, "ABCDEFGHIJKLMNOPQ%04d", i);
        writeFile(dir / "SUB" / leaf, {});
    }
    std::vector<std::uint8_t> img;
    const auto r = pom2::buildVolumeFromFolder(dir.string(), "HOST", img);
    (void)pom2::takeFolderNameMap(dir.string());
    assert(r.ok && r.filesSkipped == 2);
    const std::uint8_t* sub = img.data() + 2 * kBlockBytes + 4 + 39;   // the root's only entry
    assert((sub[0] >> 4) == 0xD && (sub[0] & 0x0F) == 3 && std::memcmp(sub + 1, "SUB", 3) == 0);
    std::set<std::string> names;
    std::size_t entries = 0;
    for (std::size_t blk = rd16(sub + 0x11), n = 0; blk != 0 && n < 200;
         blk = rd16(img.data() + blk * kBlockBytes + 2), ++n) {
        for (int e = 0; e < 13; ++e) {
            const std::uint8_t* ent = img.data() + blk * kBlockBytes + 4 + e * 39;
            const int storage = ent[0] >> 4;
            if (storage == 0 || storage == 0xE) continue;          // free slot, the header
            names.insert(std::string(reinterpret_cast<const char*>(ent + 1), ent[0] & 0x0F));
            ++entries;
        }
    }
    assert(entries == 1000 && names.size() == 1000 && "every entry served has a name of its own");
    fs::remove_all(dir);
}

static std::set<std::string> leaves(const fs::path& dir)
{
    std::set<std::string> out;
    for (const auto& e : fs::directory_iterator(dir)) out.insert(e.path().filename().string());
    return out;
}

// Names `nulib2 -ee` writes (tag, then an extension): served under the tag's
// type, saved in place, renamed to POM2's own spelling only by a retype.
static void testNuLib2ExtendedNames()
{
    const fs::path dir = makeTempDir("nulib2ee");
    writeFile(dir / "PIC#062000.bin",     {'p', 'i', 'c'});
    writeFile(dir / "NOTES#040000.txt",   {'t', 'x', 't'});
    writeFile(dir / "LETTER#1a0000.awp",  {'a', 'w', 'p'});
    writeFile(dir / "PLAIN#123456.txt",   {'o', 'w', 'n'});   // no NuLib2 name: a user's own
    const std::set<std::string> before = leaves(dir);
    std::vector<std::uint8_t> img;
    assert(pom2::buildVolumeFromFolder(dir.string(), "HOST", img).ok);
    const auto names = pom2::takeFolderNameMap(dir.string());
    std::uint8_t* pic = findRootEntry(img, "PIC");
    const std::uint8_t* notes = findRootEntry(img, "NOTES");
    const std::uint8_t* letter = findRootEntry(img, "LETTER");
    const std::uint8_t* plain = findRootEntry(img, "PLAIN.123456");
    assert(pic && pic[0x10] == 0x06 && rd16(pic + 0x1F) == 0x2000);
    assert(notes && notes[0x10] == 0x04);
    assert(letter && letter[0x10] == 0x1A);
    assert(plain && plain[0x10] == 0x04);

    std::set<std::string> sticky;
    const auto stamp = fs::last_write_time(dir / "PIC#062000.bin") + std::chrono::hours(24);
    const auto save = [&] {
        return pom2::decodeVolumeToFolder(img, dir.string(), &stamp, &sticky, false, names.get());
    };
    // Unchanged: nothing written, nothing renamed. The same without the map.
    auto r = save();
    assert(r.ok && r.filesWritten == 0 && leaves(dir) == before);
    r = pom2::decodeVolumeToFolder(img, dir.string());
    assert(r.ok && r.filesWritten == 0 && leaves(dir) == before);
    // Changed bytes land in the same file, twice; the others keep theirs.
    for (const char c : {'1', '2'}) {
        img[rd16(pic + 0x11) * kBlockBytes] = static_cast<std::uint8_t>(c);
        assert(save().ok && leaves(dir) == before);
        assert(slurp(dir / "PIC#062000.bin") == std::string(1, c) + "ic");
    }
    assert(slurp(dir / "NOTES#040000.txt") == "txt" && slurp(dir / "LETTER#1a0000.awp") == "awp" &&
           slurp(dir / "PLAIN#123456.txt") == "own");
    // A new load address renames the file, bytes kept, and the next mount agrees.
    pic[0x20] = 0x40;
    assert(save().ok);
    std::set<std::string> after = before;
    after.erase("PIC#062000.bin");
    after.insert("PIC#064000");
    assert(leaves(dir) == after && slurp(dir / "PIC#064000") == "2ic");
    std::vector<std::uint8_t> again;
    assert(pom2::buildVolumeFromFolder(dir.string(), "HOST", again).ok);
    pic = findRootEntry(again, "PIC");
    assert(pic && pic[0x10] == 0x06 && rd16(pic + 0x1F) == 0x4000);
}

// SET_EOF past 128K leaves a sapling a sapling (ProDOSVolume.cpp). Such a
// file must not fail the folder's save: its EOF goes out, comes back at the
// next mount, and goes out again.
static void testSaplingWithALargeEof()
{
    const fs::path dir = makeTempDir("sapling_eof");
    std::vector<std::uint8_t> bytes(3000);
    for (std::size_t i = 0; i < bytes.size(); ++i) bytes[i] = static_cast<std::uint8_t>(i * 7 + 1);
    writeFile(dir / "SAPL.bin", bytes);
    std::vector<std::uint8_t> img;
    assert(pom2::buildVolumeFromFolder(dir.string(), "HOST", img).ok);
    std::uint8_t* e = findRootEntry(img, "SAPL");
    assert(e && (e[0] >> 4) == 2);
    e[0x15] = 200000 & 0xFF; e[0x16] = (200000 >> 8) & 0xFF; e[0x17] = 200000 >> 16;
    bytes.resize(200000, 0);
    const std::string want(bytes.begin(), bytes.end());
    assert(pom2::decodeVolumeToFolder(img, dir.string()).ok);
    assert(slurp(dir / "SAPL.bin") == want);

    std::vector<std::uint8_t> again;
    assert(pom2::buildVolumeFromFolder(dir.string(), "HOST", again).ok);
    e = findRootEntry(again, "SAPL");
    assert(e && (e[0x15] | e[0x16] << 8 | e[0x17] << 16) == 200000);
    const auto r = pom2::decodeVolumeToFolder(again, dir.string());
    assert(r.ok && r.filesWritten == 0 && slurp(dir / "SAPL.bin") == want);

    // A pointer outside the volume is still damage, not a hole.
    e = findRootEntry(img, "SAPL");
    std::uint8_t* index = img.data() + rd16(e + 0x11) * kBlockBytes;
    index[1] = index[257] = 0xFF;
    assert(!pom2::decodeVolumeToFolder(img, dir.string()).ok);
    assert(slurp(dir / "SAPL.bin") == want);
}

// Off until asked for, whatever images do; its tick is remembered for the next
// folder and never becomes the bay's own flag.
static void testSyncIsAnOptIn()
{
    pom2::ScopedMediaWriteDefault writable(true);
    const fs::path dir = makeTempDir("optin");
    writeFile(dir / "A.txt", {'a'});
    EmulationController ctl;
    pom2::Settings st;
    st.setReadOnly(true);
    pom2::StorageCoordinator sc;
    {
        auto state = ctl.lockState();
        state.memory().slotBus().plug(5, std::make_unique<ProDOSHardDiskCard>(5));
    }
    const auto mount = [&] {
        std::vector<std::uint8_t> bytes;
        assert(pom2::buildVolumeFromFolder(dir.string(), "HOST", bytes).ok);
        assert(sc.mountBlockBytes(ctl, st, 5, std::move(bytes), "[host folder] x", dir.string()).ok);
    };
    const auto withBacking = [&](auto&& f) {
        auto state = ctl.lockState();
        auto* card = dynamic_cast<ProDOSHardDiskCard*>(state.memory().slotBus().peripheral(5));
        assert(card);
        return f(card->backing(0));
    };
    const auto guestWrites = [&](std::uint8_t c) {
        withBacking([&](pom2::Block512Backing& b) {
            for (std::uint32_t n = 7; n < b.blockCount(); ++n) {
                std::uint8_t data[512];
                assert(b.readBlock(n, data));
                if (data[0] != 'a' && data[0] != 'b') continue;
                data[0] = c;
                assert(b.writeBlock(n, data));
                return true;
            }
            assert(false && "A.txt's block");
            return false;
        });
    };

    mount();
    assert(withBacking([](auto& b) { return b.isSynthVolume() && !b.folderSync(); }));
    const auto info = [&] {
        auto state = ctl.lockState();
        return dynamic_cast<ProDOSHardDiskCard*>(state.memory().slotBus().peripheral(5))->bayInfo(0);
    };
    assert(!info().hostFolder.empty() && !info().folderSync);     // what the panels say
    guestWrites('b');
    assert(sc.ejectMediaBay(ctl, st, 5, 0).ok);
    assert(slurp(dir / "A.txt") == "a" && "not asked for: the folder is untouched");

    mount();
    assert(sc.setMediaBayWriteBack(ctl, st, 5, 0, true).ok);
    assert(info().folderSync);
    assert(withBacking([](auto& b) { return b.folderSync(); }));
    guestWrites('b');
    assert(sc.ejectMediaBay(ctl, st, 5, 0).ok);
    assert(slurp(dir / "A.txt") == "b");

    mount();   // the choice is remembered
    assert(withBacking([](auto& b) { return b.folderSync(); }));
    assert(sc.setMediaBayWriteBack(ctl, st, 5, 0, false).ok);
    assert(!st.getBool("prodos_folder_sync", true));
    assert(sc.ejectMediaBay(ctl, st, 5, 0).ok);

    // An image mounted next is as writable as any other.
    const fs::path hdv = dir / "next.hdv";
    writeFile(hdv, std::vector<std::uint8_t>(280 * kBlockBytes, 0));
    assert(sc.mountMediaBay(ctl, st, 5, 0, hdv.string()).ok);
    assert(withBacking([](auto& b) { return !b.isSynthVolume() && b.keepsWrites(); }));
}

int main()
{
    testNewNameOfAnotherEntry();
    testDirectoryOverAHostFile();
    testForeignHostFilesAreKept();
    testUnservedDirectory();
    testRetypeUnderConversion();
    testDirectoryInTheWay();
    testNameCollisionsRunOut();
    testNuLib2ExtendedNames();
    testSaplingWithALargeEof();
    testSyncIsAnOptIn();
    std::puts("prodos_host_sync: OK");
    return 0;
}
