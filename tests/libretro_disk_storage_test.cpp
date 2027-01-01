// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later
// The libretro core's private disk copies: pom2/disks/<game>/<disk>, a
// second game whose names match gets its own copy, and a copy an older core
// named by hashes moves to its new name with the player's progress.
#include "TestTempPath.h"
#include "disk_storage.hpp"
#include "portable_name.hpp"
#include "pom2/core.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using pom2::libretro::DiskStorageAccess;

// openDiskStorage never throws; a failure is an empty path and a message.
std::string lastError;
pom2::libretro::DiskStorage openDiskStorage(const fs::path& saves, const fs::path& content, const fs::path& original,
                                            DiskStorageAccess access = DiskStorageAccess::CreateIfMissing)
{
    return pom2::libretro::openDiskStorage(saves, content, original, lastError, access);
}

namespace {

int failures = 0;
void check(bool ok, const char* what)
{
    if (!ok) { std::fprintf(stderr, "FAIL: %s\n", what); ++failures; }
}

void write(const fs::path& path, const std::string& bytes)
{
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << bytes;
}

std::string read(const fs::path& path)
{
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), {}};
}

std::string sha(const std::string& text)
{
    return pom2::Core::sha256(reinterpret_cast<const std::uint8_t*>(text.data()), text.size());
}

} // namespace

int main()
{
    const auto work = pom2test::tempDir() / ("pom2_disk_storage_" + std::to_string(std::rand()));
    fs::remove_all(work);
    const auto saves = work / "saves";
    const auto disks = fs::weakly_canonical(fs::absolute(saves)) / "pom2" / "disks";

    // A game's copy is named after the game and the disk.
    const auto karateka = work / "games" / "Karateka.woz";
    write(karateka, "karateka side A");
    const auto first = openDiskStorage(saves, karateka, karateka);
    check(first.privateCopy && first.path == disks / "Karateka" / "Karateka.woz", "pom2/disks/Karateka/Karateka.woz");
    check(read(first.path) == "karateka side A", "the copy holds the original's bytes");
    write(first.path, "karateka with a save");
    check(openDiskStorage(saves, karateka, karateka).path == first.path &&
              read(first.path) == "karateka with a save", "reopening keeps the player's copy");

    // Another game with the same names gets its own copy, named by its hash.
    const auto other = work / "elsewhere" / "Karateka.woz";
    write(other, "a different disk");
    const auto second = openDiskStorage(saves, other, other);
    const auto suffix = " [" + sha("a different disk").substr(0, 8) + "].woz";
    check(second.path == disks / "Karateka" / ("Karateka" + suffix), "a name clash gets its own copy");
    check(read(first.path) == "karateka with a save", "a name clash left the first game's save alone");

    // A playlist names the folder; each disk keeps its file name.
    const auto sideB = work / "u4" / "Ultima IV side B.dsk";
    write(sideB, "ultima side B");
    const auto inPlaylist = openDiskStorage(saves, work / "u4" / "Ultima IV.m3u", sideB);
    check(inPlaylist.path == disks / "Ultima IV" / "Ultima IV side B.dsk", "pom2/disks/Ultima IV/<disk>");

    // ExistingOnly finds a copy and refuses to make one, in a game folder
    // that exists (so it is the copy that is refused, not the folder).
    fs::create_directories(disks / "nothing");
    const auto refusedCopy = openDiskStorage(saves, work / "nothing.woz", karateka, DiskStorageAccess::ExistingOnly);
    check(refusedCopy.path.empty() && lastError.find("does not exist") != std::string::npos,
          "ExistingOnly made a copy");
    check(!fs::exists(disks / "nothing" / "Karateka.woz"), "ExistingOnly left a copy");

    // A record written on Windows (CRLF) still names the same image.
    std::ofstream(fs::path(first.path.string() + ".source"), std::ios::binary) << sha("karateka side A") << "\r\n";
    check(openDiskStorage(saves, karateka, karateka).path == first.path, "a CRLF record is the same image");

    // Names any file system takes, the same on every platform: no accents,
    // no reserved characters, no trailing dot, no device name.
    const auto accented = work / "fr" / fs::u8path("\xc3\x89nigme le retour.dsk");
    write(accented, "enigme");
    const auto portable = openDiskStorage(saves, accented, accented);
    const auto name = portable.path.filename().u8string();
    bool ascii = true;
    for (unsigned char c : portable.path.lexically_relative(disks).u8string()) ascii &= c >= 0x20 && c < 0x7f && c != ':';
    check(ascii && name.rfind("Enigme le retour [", 0) == 0 && name.size() > 4 &&
              name.compare(name.size() - 4, 4, ".dsk") == 0, "an accented name becomes portable ASCII");
    // The same name decomposed (macOS HFS+: "E" + U+0301) is the same copy.
    const auto decomposed = work / "nfd" / fs::u8path("E\xcc\x81nigme le retour.dsk");
    write(decomposed, "enigme");
    check(openDiskStorage(saves, decomposed, decomposed).path.filename() == portable.path.filename(),
          "a decomposed accent names the same copy as a composed one");
    // Two disks of one playlist with one file name keep two copies.
    const auto hero1 = work / "pl" / "Hero 1" / "SAVE.DSK";
    const auto hero2 = work / "pl" / "Hero 2" / "SAVE.DSK";
    write(hero1, "blank");
    write(hero2, "blank");
    const auto playlist = work / "pl" / "Heroes.m3u";
    const auto one = openDiskStorage(saves, playlist, hero1);
    const auto two = openDiskStorage(saves, playlist, hero2);
    check(one.path != two.path && two.path.filename().u8string() == "SAVE (2).DSK",
          "a playlist's second SAVE.DSK has a copy of its own");
    // Bound to the disk, not to its place in the playlist: opened in the
    // other order, each finds its own copy again.
    check(openDiskStorage(saves, playlist, hero2).path == two.path &&
              openDiskStorage(saves, playlist, hero1).path == one.path,
          "a playlist's SAVE.DSK copies follow their disks, not their order");
    // The plain copy gone (deleted to restart that game), another image's
    // "[hash]" copy is still found.
    fs::remove(first.path);
    fs::remove(fs::path(first.path.string() + ".source"));
    check(openDiskStorage(saves, other, other).path == second.path, "a [hash] copy is found without the plain one");
#ifndef _WIN32   // Windows cannot create the original either
    const auto device = work / "dev" / "CON.dsk";
    write(device, "con");
    check(openDiskStorage(saves, device, device).path.filename().u8string().rfind("CON_ [", 0) == 0,
          "a device name is never a file name");
#endif
    const auto dotted = work / "dot" / "Game..dsk";
    write(dotted, "dotted");
    const auto dottedCopy = openDiskStorage(saves, dotted, dotted).path;
    check(dottedCopy.parent_path().filename().u8string().back() != '.', "a game folder never ends in a dot");

    // A copy named by an older core moves to the new name, progress included.
    const auto old = work / "old" / "Lode Runner.dsk";
    write(old, "lode runner");
    const auto content = fs::weakly_canonical(old).u8string();
    const auto legacy = disks / sha(content) /
                        (sha(fs::canonical(old).u8string() + "\n" + sha("lode runner")) + ".dsk");
    write(legacy, "lode runner with high scores");
    const auto moved = openDiskStorage(saves, old, old, DiskStorageAccess::ExistingOnly);
    check(moved.path == disks / "Lode Runner" / "Lode Runner.dsk" &&
              read(moved.path) == "lode runner with high scores", "the legacy copy moved with its progress");
    check(!fs::exists(legacy), "the legacy copy stayed behind");

    // The same image opened from another folder had its own copy in v1.2.3:
    // when the new name is taken, the newer copy plays and the other is kept.
    const auto again = work / "favourites" / "Lode Runner.dsk";
    write(again, "lode runner");
    const auto againLegacy = disks / sha(fs::weakly_canonical(again).u8string()) /
                             (sha(fs::canonical(again).u8string() + "\n" + sha("lode runner")) + ".dsk");
    write(againLegacy, "lode runner, newer progress");
    fs::last_write_time(againLegacy, fs::last_write_time(moved.path) + std::chrono::hours(1));
    const auto merged = openDiskStorage(saves, again, again);
    check(merged.path == moved.path && read(merged.path) == "lode runner, newer progress",
          "the newer copy plays");
    bool keptOlder = false;
    for (const auto& entry : fs::directory_iterator(disks / "Lode Runner"))
        keptOlder |= read(entry.path()) == "lode runner with high scores";
    check(keptOlder, "the other copy is kept beside it");
    check(!fs::exists(againLegacy), "the second legacy copy stayed behind");

    // A copy made just now and never played does not beat older progress.
    const auto fresh = work / "b" / "Choplifter.dsk";
    const auto played = work / "a" / "Choplifter.dsk";
    write(fresh, "choplifter");
    write(played, "choplifter");
    const auto playedLegacy = disks / sha(fs::weakly_canonical(played).u8string()) /
                              (sha(fs::canonical(played).u8string() + "\n" + sha("choplifter")) + ".dsk");
    write(playedLegacy, "choplifter, 64 hostages saved");
    fs::last_write_time(playedLegacy, fs::file_time_type::clock::now() - std::chrono::hours(24));
    const auto freshCopy = openDiskStorage(saves, fresh, fresh);   // new, unplayed
    check(read(openDiskStorage(saves, played, played).path) == "choplifter, 64 hostages saved" &&
              freshCopy.path == disks / "Choplifter" / "Choplifter.dsk", "played progress beats a fresh copy");

    // Three same-named disks, one of other bytes opened first: the two
    // identical ones each keep a copy.
    {
        const auto list = work / "h" / "Heroes.m3u";
        const auto master = work / "h" / "Master" / "SLOT.DSK";
        const auto h1 = work / "h" / "Hero 1" / "SLOT.DSK", h2 = work / "h" / "Hero 2" / "SLOT.DSK";
        write(master, "formatted");
        write(h1, "blank");
        write(h2, "blank");
        const auto m = openDiskStorage(saves, list, master).path;
        const auto a = openDiskStorage(saves, list, h1).path, b = openDiskStorage(saves, list, h2).path;
        check(m != a && a != b && m != b, "three same-named disks, three copies");
        check(openDiskStorage(saves, list, h2).path == b && openDiskStorage(saves, list, h1).path == a,
              "each finds its own again");
        // The middle copy deleted (to restart that disk): the others keep theirs.
        write(b, "hero 2 progress");
        fs::remove(a);
        fs::remove(fs::path(a.string() + ".source"));
        check(openDiskStorage(saves, list, h2).path == b && read(b) == "hero 2 progress",
              "a deleted neighbour does not strand a copy");
    }
    // Disks outside the playlist's folder are still two disks.
    {
        const auto list = work / "o" / "playlists" / "Quest.m3u";
        const auto q1 = work / "o" / "roms" / "Hero 1" / "SAVE.DSK", q2 = work / "o" / "roms" / "Hero 2" / "SAVE.DSK";
        write(q1, "blank");
        write(q2, "blank");
        check(openDiskStorage(saves, list, q1).path != openDiskStorage(saves, list, q2).path,
              "two disks outside the playlist's folder keep two copies");
    }
    // A very long place still matches its record, session after session
    // (not on Windows: the test's own path would pass MAX_PATH).
#ifndef _WIN32
    {
        fs::path deep = work / "d";
        for (int i = 0; i < 6; ++i) deep /= std::string(80, static_cast<char>('a' + i));
        const auto disk = deep / "Side A.dsk";
        write(disk, "deep");
        const auto list = work / "d" / "Deep.m3u";
        const auto once = openDiskStorage(saves, list, disk).path;
        check(openDiskStorage(saves, list, disk).path == once, "a long place matches its record");
    }
#endif
    // A disk moved inside its game (the playlist reorganised) keeps its copy.
    {
        const auto list = work / "mv" / "Game.m3u";
        const auto before = work / "mv" / "Side A.dsk", after = work / "mv" / "disks" / "Side A.dsk";
        write(before, "side a");
        const auto copy = openDiskStorage(saves, list, before).path;
        write(copy, "side a, played");
        fs::create_directories(after.parent_path());
        fs::rename(before, after);
        check(openDiskStorage(saves, list, after).path == copy, "a moved disk keeps its copy");
    }
    // Two same-image disks moved together each keep their copy (the old
    // place ends like the new one: "H1/SAVE.DSK").
    {
        const auto list = work / "tw" / "G.m3u";
        const auto a1 = work / "tw" / "d" / "H1" / "SAVE.DSK", a2 = work / "tw" / "d" / "H2" / "SAVE.DSK";
        write(a1, "blank");
        write(a2, "blank");
        const auto c1 = openDiskStorage(saves, list, a1).path, c2 = openDiskStorage(saves, list, a2).path;
        write(c1, "progress 1");
        write(c2, "progress 2");
        fs::rename(work / "tw" / "d", work / "tw" / "media");
        const auto b1 = work / "tw" / "media" / "H1" / "SAVE.DSK", b2 = work / "tw" / "media" / "H2" / "SAVE.DSK";
        check(openDiskStorage(saves, list, b2).path == c2 && openDiskStorage(saves, list, b1).path == c1,
              "two disks moved together keep their copies");
    }
    // A file without record at the copy's name is the disk's only when it
    // has the image's size; a numbered copy that lost its record is found.
    {
        const auto list = work / "rl" / "R.m3u";
        const auto r1 = work / "rl" / "A" / "S.dsk", r2 = work / "rl" / "B" / "S.dsk";
        write(r1, "twelve bytes");
        write(r2, "twelve bytes");
        write(disks / "R" / "S.dsk", "junk");
        const auto first1 = openDiskStorage(saves, list, r1).path;
        check(first1 != disks / "R" / "S.dsk" && read(disks / "R" / "S.dsk") == "junk",
              "a stray file of another size is not adopted");
        const auto first2 = openDiskStorage(saves, list, r2).path;
        write(first2, "played bytes");   // the same size as the image
        fs::remove(fs::path(first2.string() + ".source"));
        check(openDiskStorage(saves, list, r2).path == first2 && read(first2) == "played bytes",
              "a numbered copy that lost its record is found again");
    }
    // A v1.2.3 copy of a disk an archive now unpacks under another name
    // (StorageNames::legacy*): found by where v1.2.3 had it.
    {
        const auto folder = work / "arc";
        const auto now = folder / "Jeu [0a0b0c0d].dsk", was = folder / "Jeu original.dsk";
        write(now, "jeu");
        const auto oldCopy = disks / sha(fs::weakly_canonical(was).u8string()) /
                         (sha((fs::canonical(folder) / was.filename()).u8string() + "\n" + sha("jeu")) + ".dsk");
        write(oldCopy, "jeu, sauvegarde 1.2.3");
        pom2::libretro::StorageNames names;
        names.title = work / "Jeu.zip";
        names.legacyContent = was;
        names.legacyOriginal = was;
        const auto found = pom2::libretro::openDiskStorage(saves, now, now, lastError,
                                                          DiskStorageAccess::CreateIfMissing, names);
        check(read(found.path) == "jeu, sauvegarde 1.2.3" && !fs::exists(oldCopy),
              "a v1.2.3 save of a renamed archive member is found");
    }

    // A DiskCopy image a core of v1.2.4-v1.3.0 unpacked as NAME.po, unpacked
    // as NAME.2mg now (its $24 format byte kept): with no copy of the .2mg
    // yet, the copy made from the .po — the player's writes — is the disk
    // (StorageNames::previousOriginal), found by the hash of the .2mg's blocks.
    {
        const auto folder = work / "dc42";
        const std::string blocks(1024, 'b');
        std::string twoImg(64, '\0');
        twoImg.replace(0, 4, "2IMG");
        twoImg.replace(4, 4, "POM2");
        twoImg[8] = 64; twoImg[10] = 1; twoImg[12] = 1;
        twoImg[20] = 2;                                       // two blocks
        twoImg[24] = 64;                                      // data at 64
        twoImg[29] = 4;                                       // 1024 bytes
        twoImg += blocks;
        const auto po = folder / "Disk.po", img = folder / "Disk.2mg";
        write(po, blocks);
        const auto oldCopy = openDiskStorage(saves, work / "Disk.dc42", po);
        check(oldCopy.privateCopy, "the v1.3.0 copy of the .po");
        write(oldCopy.path, std::string(1024, 'p'));          // the player's writes
        fs::remove(po);
        write(img, twoImg);
        pom2::libretro::StorageNames names;
        names.previousOriginal = po;
        const auto found = pom2::libretro::openDiskStorage(saves, work / "Disk.dc42", img, lastError,
                                                          DiskStorageAccess::CreateIfMissing, names);
        check(found.path == oldCopy.path && read(found.path) == std::string(1024, 'p'),
              "a DiskCopy image's .po save is still the disk once it unpacks as .2mg");
        // Without the note, the .2mg gets a copy of its own.
        const auto ownCopy = openDiskStorage(saves, work / "Other.dc42", img);
        check(ownCopy.path != oldCopy.path && read(ownCopy.path) == twoImg, "a new .2mg copy without the note");
    }

    // The naming itself: applied twice it changes nothing; every spelling
    // Unicode calls equivalent gives one name.
    {
        using pom2::libretro::portableName;
        const auto escapedDevice = portableName("CON." + std::string(60, 'x'));
        check(escapedDevice.size() <= 75 && portableName(escapedDevice) == escapedDevice, "device escape fits the stem budget");
        for (const auto* raw : {" game.dsk", ".game.dsk"}) {
            const auto leaf = pom2::libretro::hostSafeLeaf(raw);
            check(leaf.front() != ' ' && leaf.front() != '.' && leaf != "game.dsk",
                  "a hidden or blank-prefixed archive name gets its own visible leaf");
        }
        for (const auto* ext : {"..", ".a.", ".x.y", "ab"})
            check(pom2::libretro::portableExtension(ext).empty(), "a suffix needs one dot and alphanumerics");
        const std::string longName(90, 'x');
        check(portableName(portableName(longName)) == portableName(longName), "a long name is named once");
        check(portableName(portableName("\xc3\x89t\xc3\xa9")) == portableName("\xc3\x89t\xc3\xa9"),
              "an accented name is named once");
        check(portableName("\xe2\x84\xab") == portableName("\xc3\x85") &&            // Angstrom sign, A-ring
                  portableName("A\xcc\x8a") == portableName("\xc3\x85"),              // A + ring above
              "the Angstrom sign, A-ring and A + ring are one name");
        check(portableName("e\xcc\xa9\xcc\x81") == portableName("\xc3\xa9\xcc\xa9"),   // e + dot below + acute
              "marks in another order are one name");
        check(portableName("\xf0\xaf\xa0\x80") == portableName("\xe4\xb8\xbd"),   // U+2F800 is U+4E3D
              "a compatibility ideograph is its unified one");
        check(portableName("CONIN$") != "CONIN$" && portableName("Karateka") == "Karateka", "devices and plain names");
    }

    fs::remove_all(work);
    if (failures) return 1;
    std::puts("libretro_disk_storage: ok");
    return 0;
}
