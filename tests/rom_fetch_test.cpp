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

// RomFetch — the RetroBIOS mapping must stay a subset of what POM2
// actually probes. A destRel that is not in SystemProfile / RomCatalog /
// CharRomCatalog would download a file the ROM Status panel never shows
// and that no card ever opens. The planner is the other half: present
// files are skipped, missing ones are queued, and the source URL is the
// one the panel quotes.

#include "TestTempPath.h"
#include "ResourcePaths.h"
#include "RomFetch.h"
#include "RomOfferText.h"
#include "ZipMember.h"

// Only to build a DEFLATED member for the in-process reader to undo.
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC
#if defined(__GNUC__) || defined(__clang__)
#  pragma GCC diagnostic push
#  pragma GCC diagnostic ignored "-Wunused-function"
#  pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#  pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
#include "stb_image_write.h"
#if defined(__GNUC__) || defined(__clang__)
#  pragma GCC diagnostic pop
#endif
#include "RomCatalog.h"
#include "CharRomCatalog.h"
#include "SystemProfile.h"
#include "Ccs7710Card.h"
#include "Dan2Card.h"

#include <algorithm>
#include <initializer_list>
#include <iterator>
#include <filesystem>
#include <cstdlib>
#include <fstream>
#include <cstdint>
#include <cstdio>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace {

int failures = 0;

void expect(bool cond, const std::string& what)
{
    if (!cond) { std::printf("FAIL: %s\n", what.c_str()); ++failures; }
}

std::uint32_t crc32Of(const std::vector<std::uint8_t>& b)
{
    std::uint32_t c = 0xFFFFFFFFu;
    for (std::uint8_t x : b) {
        c ^= x;
        for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    return ~c;
}

struct ZipEntry {
    std::string               name;
    std::vector<std::uint8_t> plain;
    int                       method;   // 0 stored, 8 deflate, else as-is
};

/// A minimal but well-formed PKZIP archive.
std::vector<std::uint8_t> buildZip(const std::vector<ZipEntry>& entries)
{
    std::vector<std::uint8_t> out, cdir;
    auto p16 = [](std::vector<std::uint8_t>& v, std::uint32_t x) {
        v.push_back(static_cast<std::uint8_t>(x));
        v.push_back(static_cast<std::uint8_t>(x >> 8));
    };
    auto p32 = [&](std::vector<std::uint8_t>& v, std::uint32_t x) {
        p16(v, x & 0xFFFF); p16(v, x >> 16);
    };
    for (const auto& e : entries) {
        std::vector<std::uint8_t> packed = e.plain;
        if (e.method == 8) {
            int zlen = 0;
            std::vector<std::uint8_t> in = e.plain;
            unsigned char* z = stbi_zlib_compress(in.data(), static_cast<int>(in.size()), &zlen, 8);
            // zlib stream -> raw deflate: drop the 2-byte header and Adler-32.
            packed.assign(z + 2, z + zlen - 4);
            STBIW_FREE(z);
        }
        const std::uint32_t off = static_cast<std::uint32_t>(out.size());
        const std::uint32_t crc = crc32Of(e.plain);
        p32(out, 0x04034B50u); p16(out, 20); p16(out, 0);
        p16(out, static_cast<std::uint32_t>(e.method)); p16(out, 0); p16(out, 0);
        p32(out, crc); p32(out, static_cast<std::uint32_t>(packed.size()));
        p32(out, static_cast<std::uint32_t>(e.plain.size()));
        p16(out, static_cast<std::uint32_t>(e.name.size())); p16(out, 0);
        out.insert(out.end(), e.name.begin(), e.name.end());
        out.insert(out.end(), packed.begin(), packed.end());

        p32(cdir, 0x02014B50u); p16(cdir, 20); p16(cdir, 20); p16(cdir, 0);
        p16(cdir, static_cast<std::uint32_t>(e.method)); p16(cdir, 0); p16(cdir, 0);
        p32(cdir, crc); p32(cdir, static_cast<std::uint32_t>(packed.size()));
        p32(cdir, static_cast<std::uint32_t>(e.plain.size()));
        p16(cdir, static_cast<std::uint32_t>(e.name.size()));
        p16(cdir, 0); p16(cdir, 0); p16(cdir, 0); p16(cdir, 0); p32(cdir, 0);
        p32(cdir, off);
        cdir.insert(cdir.end(), e.name.begin(), e.name.end());
    }
    const std::uint32_t cdOff = static_cast<std::uint32_t>(out.size());
    out.insert(out.end(), cdir.begin(), cdir.end());
    p32(out, 0x06054B50u); p16(out, 0); p16(out, 0);
    p16(out, static_cast<std::uint32_t>(entries.size()));
    p16(out, static_cast<std::uint32_t>(entries.size()));
    p32(out, static_cast<std::uint32_t>(cdir.size())); p32(out, cdOff); p16(out, 0);
    return out;
}

std::set<std::string> knownDests()
{
    std::set<std::string> s;
    for (pom2::SystemProfile p : pom2::allProfiles()) {
        const auto& cfg = pom2::profileConfig(p);
        for (const auto& c : cfg.romProbeOrder) s.insert(c);
        for (const auto& c : cfg.charRomProbeOrder) s.insert(c);
    }
    for (const auto& e : pom2::charRomCatalog()) {
        if (e.path && *e.path) s.insert(e.path);
    }
    for (const auto& e : pom2::romCatalog()) {
        for (const char* c : e.candidates) s.insert(c);
    }
    // The panel and the card must agree on what counts as present: ClockCard
    // probes the upstream markadev filename too, and a dump under that name
    // used to read "missing" in ROM Status while the card was using it.
    assert(s.count("roms/Thunderware_REV_1.3_ROM_U9.bin") == 1);
    assert(s.count("roms/ae transwarp rom v1.4.bin") == 1);
    // A card's own probe, not a profile's: the CCS 7710 PROMs and the DAN ][
    // EPROM were absent from every list, so the walk below never asked
    // whether they could be fetched or identified.
    assert(s.count(Ccs7710Card::kPromHiPath) == 1 && s.count(Ccs7710Card::kPromLoPath) == 1);
    assert(s.count(Dan2Card::kEpromPath) == 1);
    return s;
}

}  // namespace

int main()
{
    // The first-launch offer's sentence (RomOfferText.h). A v1.3.2 user whose
    // tree was complete never answered it; v1.3.3's catalogue grew by four,
    // and the offer told them the machines and card firmware "are 4 ROM
    // files" (bug hunt 2026-12-17, pass 7).
    {
        const std::string upgrade = pom2::romOfferSummary(4, 61);
        expect(upgrade.find("knows 61 ROM files") != std::string::npos &&
               upgrade.find("4 of them are not installed") != std::string::npos &&
               upgrade.find("are 4 ROM files") == std::string::npos,
               "the offer to an upgrade says 4 of 61 are missing: " + upgrade);
        expect(pom2::romOfferSummary(1, 61).find("1 of them is not") != std::string::npos,
               "one missing dump is singular");
        expect(pom2::romOfferSummary(61, 61).find("none of them is installed") != std::string::npos,
               "a fresh install has none");
    }
    // After a download (RomOfferText.h): a new user's machine starts by
    // itself; one that runs is left alone.
    {
        const auto fresh = pom2::romDownloadEnd(false, 61, true, true);
        expect(fresh.startMachine && fresh.closePanel,
               "first download: the machine starts and ROM Status goes away");
        const auto own = pom2::romDownloadEnd(false, 61, true, false);
        expect(own.startMachine && !own.closePanel,
               "a panel the user opened stays open");
        const auto partial = pom2::romDownloadEnd(false, 12, false, true);
        expect(partial.startMachine && !partial.closePanel,
               "an incomplete download starts what it can and keeps its report");
        const auto nothing = pom2::romDownloadEnd(false, 0, false, true);
        expect(!nothing.startMachine && !nothing.closePanel,
               "nothing downloaded: nothing starts, the report stays");
        const auto there = pom2::romDownloadEnd(false, 0, true, true);
        expect(there.startMachine && there.closePanel,
               "the ROMs were there already (another window, a copy by hand): the machine starts");
        const auto running = pom2::romDownloadEnd(true, 61, true, true);
        expect(!running.startMachine && !running.closePanel,
               "a running machine is never interrupted");
    }
    // The disk asked for before the ROM: kept, and handed out once.
    {
        pom2::DiskWaitingForRom waiting;
        expect(waiting.take(true).empty(), "no disk asked for: none boots");
        waiting.hold("a.po");
        waiting.hold("b.po");
        expect(waiting.take(false).empty() && waiting.source() == "b.po", "no ROM: the last disk keeps waiting");
        expect(waiting.take(true) == "b.po", "a ROM: it boots");
        expect(waiting.take(true).empty(), "once");
        waiting.hold("c.po");
        waiting.forget();
        expect(waiting.take(true).empty(), "a forgotten disk does not boot");
    }
    // The wiring, read from the source: no test opens a MainWindow. It proves
    // the calls are there, not that a disk boots (checked on the real window).
    {
        const auto source = [](const char* rel) {
            std::ifstream f(std::string("src/") + rel, std::ios::binary);
            std::string s(std::istreambuf_iterator<char>(f), {});
            s.erase(std::remove(s.begin(), s.end(), '\r'), s.end());
            return s;
        };
        const auto ordered = [](const std::string& s, std::initializer_list<const char*> parts) {
            std::size_t at = 0;
            for (const char* part : parts) {
                at = s.find(part, at);
                if (at == std::string::npos) return false;
                ++at;
            }
            return true;
        };
        expect(ordered(source("MainWindow_Media.cpp"),
                       {"bool MainWindow::insertAndBootImage(", "classifyDiskForSlot(path)", "if (!romLoaded_) {",
                        "diskWaitingForRom_.hold(source)", "return false;", "diskWaitingForRom_.forget()",
                        "prepareBoot("}),
               "with no ROM a real disk is held; a boot forgets the one that waited");
        const std::string offer = source("MainWindow_RomOffer.cpp");
        expect(ordered(offer, {"void MainWindow::finishRomDownload()\n{\n    bootDiskThatWaited();"}),
               "polled every frame, before any early return");
        expect(ordered(offer, {"void MainWindow::bootDiskThatWaited()", "take(romLoaded_)", "insertAndBootImage(disk",
                                "show(pom2::PanelId::Welcome) = false"}),
               "the disk that waited boots, and Welcome leaves the screen to it");
        expect(ordered(offer, {"if (!romOfferPending_) {", "CloseCurrentPopup()",
                                "void MainWindow::startMachineAfterRomImport()", "if (!romLoaded_) return;",
                                "romOfferPending_ = false;", "void MainWindow::bootDiskThatWaited()"}),
               "the user's own ROM withdraws the download offer");
        expect(ordered(offer, {"void MainWindow::renderMissingFirmwareNotice()", "starts once the ROM", "Do not start this disk",
                                "diskWaitingForRom_.forget()", "if (kioskMode())", "startDownload()"}),
               "the empty screen names the disk, kiosk included, and can give it up; a kiosk can download");
        expect(ordered(source("MainWindow_FileInput.cpp"),
                       {"if (insertAndBootImage(path", "if (romsImported) show(pom2::PanelId::Welcome) = false",
                        "diskWaitingForRom_.source() == path", "showDiskRefusal(path"}),
               "a dropped disk that waits is not reported as refused");
        expect(ordered(source("MainWindow_DriveRack.cpp"), {"overRomOffer", "if (!overRomOffer &&", "Close the dialog"}),
               "a drop goes through the ROM offer");
        expect(ordered(source("main.cpp"),
                       {"aiClientMayCome = mainWindow.startAiControlFromCli(", "const bool ownMachine = aiClientMayCome ||",
                        "const bool waitsForRom = !mainWindow.hasSystemRom() && !ownMachine;", "if (!waitsForRom) machineFlags();", "romReady{!waitsForRom}",
                        "while (!ready->load(", "runDeferredActions(", "if (!c.romReady->load() && c.mainWindow->hasSystemRom())",
                        "sessionMachineActive()", "c.machineFlags();", "c.cliBootCountdown = 1", "c.romReady->store(true",
                        "if (c.skipBoot)", "mountProDOSFolder(", "mountIntoDrive("}),
               "the command line's actions wait for the ROM, then run on its machine");
        expect(ordered(offer, {"takeImported()", "startMachineAfterRomImport()", "takeFinishedDownload()"}),
               "an imported ROM starts a machine that had none");
        expect(ordered(offer, {"void MainWindow::reportLaunchDiskRefusal(", "source().empty()", "showDiskRefusal("}),
               "a launch disk neither booted nor held is reported");
        expect(ordered(source("MainWindow_FileInput.cpp"),
                       {"romsTried && importRoms()", "startMachineAfterRomImport()", "insertAndBootImage(path"}),
               "ROMs dropped with a disk go first");
        expect(ordered(source("MainWindow_SessionFiles.cpp"), {"diskWaitingForRom_.forget()", "romLoaded_ = true"}),
               "a session drops the disk that waited");
        expect(ordered(source("MainWindow_DiskLibrary.cpp"),
                       {"if (!romLoaded_)", "insertAndBootImage(*wanted", "wanted->clear()", "mountDiskII("}),
               "the library's insert + boot waits too");
    }
    // Everything this test writes under the per-user data dir — the
    // roms-replaced backups below — must land in a scratch tree, not in the
    // user's real one. userDataDir() follows these, so point them away
    // BEFORE anything asks for it.
    const std::filesystem::path home =
        pom2test::tempDir() / "pom2_rom_fetch_home";
    {
        std::error_code rec;
        std::filesystem::remove_all(home, rec);
        std::filesystem::create_directories(home, rec);
#ifdef _WIN32
        _putenv_s("LOCALAPPDATA", home.string().c_str());
        _putenv_s("APPDATA", home.string().c_str());
#else
        setenv("HOME", home.string().c_str(), 1);
        setenv("XDG_DATA_HOME", home.string().c_str(), 1);
#endif
    }
    // Where a download lands: POM2's own roms/ — here, run from the repo
    // root, the tracked one beside the //c firmware — not the per-user
    // override folder; and asking must not create anything (the ROM Status
    // tooltip asks on every hover).
    {
        namespace fs = std::filesystem;
        std::error_code dec;
        const fs::path perUser = pom2::userDataDir() / "roms";
        fs::remove_all(perUser, dec);
        const fs::path got = pom2::writableRomsDir();
        expect(pom2::userDataDirIsPerUser(), "the sandboxed data dir is per-user");
        expect(fs::equivalent(got, fs::path("roms"), dec),
               "downloads go to POM2's roms/ (got " + got.string() + ")");
        expect(!fs::exists(perUser, dec), "asking for the directory created it");

        // Never inside a macOS bundle (notarization seal, app updates); a
        // plain writable folder is fine.
        const fs::path app = pom2::userDataDir() / "POM2.app" / "Contents" /
                             "Resources" / "roms";
        fs::create_directories(app, dec);
        expect(!pom2::romsDirTakesDownloads(app), "a .app's roms/ takes no download");
        const fs::path plain = pom2::userDataDir() / "portable" / "roms";
        fs::create_directories(plain, dec);
        expect(pom2::romsDirTakesDownloads(plain), "a portable roms/ takes downloads");
        std::ofstream(plain.parent_path() / "scoop-install.json") << "{}";
        expect(!pom2::romsDirTakesDownloads(plain), "a Scoop install's roms/ takes no download");
        fs::remove(plain.parent_path() / "scoop-install.json", dec);
        std::ofstream(plain.parent_path() / "manifest.json") << "{}";
        expect(pom2::romsDirTakesDownloads(plain), "a manifest.json alone is not Scoop's");
        std::ofstream(plain.parent_path() / "install.json") << "{}";
        expect(!pom2::romsDirTakesDownloads(plain), "an older Scoop's roms/ takes no download");
        fs::remove_all(pom2::userDataDir() / "POM2.app", dec);
        // Run from there: downloads fall through to the per-user folder, and a
        // wrong dump in Scoop's roms/ does not pull its replacement in.
        const fs::path cwd = fs::current_path();
        std::ofstream(plain / "scoop-shadow.rom") << "wrong";
        fs::current_path(plain.parent_path());
        const fs::path to = pom2::writableRomsDir();
        const fs::path target = pom2::romInstallTarget("roms/scoop-shadow.rom", perUser);
        fs::remove(plain.parent_path() / "install.json", dec);
        const fs::path portable = pom2::romInstallTarget("roms/scoop-shadow.rom", perUser);
        // The reverse order: the folder asked for is searched AFTER the one
        // holding the wrong dump, which would win: replaced there.
        fs::create_directories(perUser, dec);
        std::ofstream(perUser / "early-shadow.rom") << "wrong";
        const fs::path early = pom2::romInstallTarget("roms/early-shadow.rom", plain);
        fs::remove(perUser / "early-shadow.rom", dec);
        fs::current_path(cwd);   // before the removal: Windows holds the folder
        expect(to == perUser, "Scoop: downloads go per-user (got " + to.string() + ")");
        expect(target == perUser / "scoop-shadow.rom", "Scoop: a wrong dump is replaced per-user");
        expect(portable == perUser / "scoop-shadow.rom",
               "a wrong dump in a LATER root is left alone: the new one wins (got " + portable.string() + ")");
        expect(early.parent_path().filename() == "roms" && early.parent_path() != plain &&
                   early.filename() == "early-shadow.rom",
               "a wrong dump in an EARLIER root is replaced there (got " + early.string() + ")");
        fs::remove_all(pom2::userDataDir() / "portable", dec);

        const char* envHome = std::getenv("HOME");
        if (envHome && *envHome)
            expect(pom2::displayPath(fs::path(envHome) / "x" / "roms").rfind("~", 0) == 0,
                   "displayPath writes the home directory as ~");
    }

    // Romsets are unpacked in-process: the host fallback was `tar`, and GNU
    // tar does not read zip, so a Linux box without unzip failed every one.
    {
        std::vector<std::uint8_t> rom(12288);
        for (std::size_t i = 0; i < rom.size(); ++i)
            rom[i] = static_cast<std::uint8_t>((i * 7) ^ (i >> 5));
        const std::vector<std::uint8_t> small{ 'A', 'P', 'P', 'L', 'E' };
        const auto zip = buildZip({ { "341-0011.d0", rom, 8 },
                                    { "stored.bin", small, 0 },
                                    { "odd.bin", small, 12 } });
        std::vector<std::uint8_t> got;
        std::string zerr;
        bool unsupported = true;
        expect(pom2::readZipMember(zip, "341-0011.d0", got, zerr, 1 << 20, &unsupported)
                   && got == rom && !unsupported,
               "a deflated member unpacks in-process (" + zerr + ")");
        expect(pom2::readZipMember(zip, "stored.bin", got, zerr, 1 << 20) && got == small,
               "a stored member unpacks in-process");
        expect(!pom2::readZipMember(zip, "absent.bin", got, zerr, 1 << 20),
               "an absent member is an error");
        expect(!pom2::readZipMember(zip, "odd.bin", got, zerr, 1 << 20, &unsupported)
                   && unsupported,
               "an unknown method is flagged unsupported (and refused: no host tool)");
        expect(!pom2::readZipMember(zip, "341-0011.d0", got, zerr, 1024),
               "the size cap applies before inflating");
        std::vector<std::uint8_t> damaged = zip;
        damaged[30 + 11 + 40] ^= 0xFF;          // inside the deflated payload
        expect(!pom2::readZipMember(damaged, "341-0011.d0", got, zerr, 1 << 20),
               "a damaged member is refused");

        // A ZIP comment is arbitrary binary data, including record signatures.
        // This decoy has a zero comment length but still has ten bytes after
        // its fixed header, so it cannot be the real end record.
        auto commented = zip;
        const std::size_t endRecord = commented.size() - 22;
        commented[endRecord + 20] = 32;
        commented.insert(commented.end(), 32, 0);
        commented[zip.size()] = 0x50;
        commented[zip.size() + 1] = 0x4B;
        commented[zip.size() + 2] = 0x05;
        commented[zip.size() + 3] = 0x06;
        expect(pom2::readZipMember(commented, "stored.bin", got, zerr, 1 << 20)
                   && got == small,
               "a directory signature inside the ZIP comment is ignored");
        std::uintmax_t total = 0;
        expect(pom2::zipUnpackedSizeWithinCap(commented, total, zerr)
                   && total == rom.size() + 2 * small.size(),
               "the size gate counts the real directory despite a comment signature");

        auto truncatedComment = zip;
        truncatedComment[endRecord + 20] = 1;
        expect(!pom2::readZipMember(truncatedComment, "stored.bin", got, zerr, 1 << 20),
               "a ZIP with a missing declared comment byte is refused");
        expect(!pom2::zipUnpackedSizeWithinCap(truncatedComment, total, zerr),
               "the size gate refuses a truncated ZIP comment");
    }

    // Every catalogued card ROM says what its absence does, and the words
    // agree with the verdict (TODO G5-15: "missing" alone hid whether the
    // card still ran one level down).
    int cffaBuilds = 0;
    for (const auto& e : pom2::romCatalog()) {
        const std::string w = e.whenMissing ? e.whenMissing : "";
        const bool saysRefuses = w.find("refuses to plug") != std::string::npos ||
                                 w.find("cannot be plugged") != std::string::npos;
        if (saysRefuses)
            expect(e.effect == pom2::RomMissingEffect::Unavailable,
                   std::string("a card that refuses to plug is Unavailable: ") + e.name);
        if (w.rfind("Nothing", 0) == 0 || w.rfind("Not used", 0) == 0)
            expect(e.effect == pom2::RomMissingEffect::Unused,
                   std::string("an unread dump is Unused: ") + e.name);
        // Either CFFA 2.0 build stands in for the other where the CPU can run
        // it (SlotCardFactory.cpp): one absent dump degrades, never refuses
        // (bug hunt 2026-12-22: both said Unavailable).
        for (const char* c : e.candidates)
            if (std::string(c) == "roms/cffa20eec02.bin" || std::string(c) == "roms/cffa20ee02.bin") {
                ++cffaBuilds;
                expect(e.effect == pom2::RomMissingEffect::Degraded,
                       std::string("one missing CFFA build is Degraded: ") + e.name);
            }
    }
    expect(cffaBuilds == 2, "both CFFA 2.0 builds are catalogued");

    // The ROM Status label may not say "archive only" for a dump the fetch
    // catalogue serves from a second source: three entries kept that label
    // after RetroBIOS PR #86 gave them one (2026-11-06).
    for (const auto& e : pom2::romCatalog()) {
        const std::string label = e.knownCrcLabel ? e.knownCrcLabel : "";
        if (label.find("archive only") == std::string::npos) continue;
        bool archiveOnly = false;
        for (const auto& f : pom2::romFetchCatalog())
            for (const char* c : e.candidates)
                if (f.destRel && c && std::string(f.destRel) == c && pom2::romArchiveOnly(f))
                    archiveOnly = true;
        expect(archiveOnly, std::string("\"archive only\" label matches the fetch source: ") + e.name);
    }

    const auto known = knownDests();
    const auto& cat  = pom2::romFetchCatalog();

    expect(!cat.empty(), "catalog is not empty");
    // The primary source: an HTTPS archive.org download, and every entry's
    // member is "roms/" + the name POM2 probes — the layout of pom2_firm.zip.
    // The item is dated (pom2_firm, pom2_firm_202611, …): a new upload is a
    // new item, so the prefix is the name's stem and the file is fixed.
    {
        const std::string url = pom2::kPom2RomArchiveUrl;
        const std::string tail = "/pom2_firm.zip";
        expect(url.rfind("https://archive.org/download/pom2_firm", 0) == 0 &&
               url.size() > tail.size() && url.compare(url.size() - tail.size(), tail.size(), tail) == 0,
               "the POM2 archive is an HTTPS archive.org download of pom2_firm.zip");
    }
    for (const auto& e : pom2::romFetchCatalog()) {
        const std::string m = pom2::romArchiveMember(e);
        expect(m == "roms/" + std::filesystem::path(e.destRel).filename().string(),
               std::string("archive member for ") + e.destRel);
    }
    expect(std::string(pom2::kRetroBiosSourceUrl).find("Abdess/retrobios")
               != std::string::npos,
           "source URL names Abdess/retrobios");

    // None since 2026-12-17: the SSI-263A, UniDisk and SCSI ROMs are in
    // POM2's archive.
    static const std::set<std::string> kImportOnly = {};
    expect(!pom2::romImportOnly("roms/apple2e.rom"), "a downloadable dump is not import-only");
    expect(!pom2::romImportOnly("roms/not-catalogued.bin"),
           "a path the fetch catalogue does not list is not called import-only");
    expect(!pom2::romImportOnly(nullptr), "null is not import-only");
    std::set<std::string> dests;
    for (const auto& e : cat) {
        expect(e.destRel && *e.destRel, "every entry has a destRel");
        expect(e.label && *e.label, std::string("label for ") +
               (e.destRel ? e.destRel : "?"));
        // Archive-only entries (RetroBIOS has no copy) are named here, so an
        // entry cannot lose its URL by accident, nor gain a RetroBIOS one
        // that 404s; their member is the one the archive serves. The CCS 7710
        // PROMs and the DAN ][ EPROM were, until RetroBIOS PR #86
        // (2026-11-06); the SSI-263A and UniDisk 3.5
        // ones until its PR #90 (2026-12-30). None is today.
        static const std::set<std::string> archiveOnly = {};
        const bool fromArchiveOnly = e.destRel && archiveOnly.count(e.destRel) != 0;
        // Import-only entries (no source serves them) are named too: the
        // set above. Identified on import, never fetched, and "import
        // only" in ROM Status.
        const bool importOnlyEntry = e.destRel && kImportOnly.count(e.destRel) != 0;
        expect(pom2::romDownloadable(e) == !importOnlyEntry,
               std::string("url for ") + (e.destRel ? e.destRel : "?") +
               " iff not import-only");
        if (e.destRel)
            expect(pom2::romImportOnly(e.destRel) == importOnlyEntry,
                   std::string("romImportOnly agrees: ") + e.destRel);
        if (importOnlyEntry)
            expect(e.expectedSha256 && *e.expectedSha256,
                   std::string("an import-only entry is identified by its SHA-256: ") + e.destRel);
        expect(pom2::romArchiveOnly(e) == fromArchiveOnly,
               std::string("archive-only iff listed: ") + (e.destRel ? e.destRel : "?"));
        if (fromArchiveOnly)
            expect(e.zipMember && pom2::romArchiveMember(e) == e.zipMember,
                   std::string("archive-only member is the archive's: ") + e.destRel);
        expect(e.expectedSize > 0, std::string("size for ") +
               (e.destRel ? e.destRel : "?"));
        if (e.destRel) {
            expect(dests.insert(e.destRel).second,
                   std::string("unique destRel ") + e.destRel);
            expect(known.count(e.destRel) == 1,
                   std::string(e.destRel) +
                   " is a path POM2 actually probes");
            expect(std::string(e.destRel).rfind("roms/", 0) == 0,
                   std::string(e.destRel) + " lives under roms/");
        }
        if (e.url && !pom2::romArchiveOnly(e)) {
            const std::string url(e.url);
            expect(url.rfind(pom2::kRetroBiosRawPrefix, 0) == 0,
                   std::string("url is under the RetroBIOS raw prefix: ") +
                   url);
        }
    }

    // RetroBIOS PR #75 (merged 2026-09-14) put the dumps POM2 used to have
    // no source for into the collection. Name them: a later edit that drops
    // one silently takes the ROM Status panel's Download button back to
    // "the //c firmware is your problem", which is exactly the state this
    // catalogue exists to end.
    {
        const char* added[] = {
            "roms/apple2c-32Kv0.rom", "roms/apple2c-16K.rom",
            "roms/apple2cp.rom", "roms/3420033a.256",
            "roms/liron.rom", "roms/341-0358-A.bin",
            "roms/thunderclock_u9_v1.3.bin", "roms/cffa20eec02.bin",
            "roms/ae_transwarp_1.4.bin", "roms/ssc_341-0065-a.bin",
            "roms/grappler_eps-1.bin", "roms/341-0057.bin",
            "roms/Videx Lower Case Chip ROM.bin",
            "roms/videx_videoterm_v24_60hz.bin",
            "roms/videx_videoterm_v24_50hz.bin",
            "roms/videx_videoterm_char_normal.bin",
            "roms/videx_videoterm_char_inverse.bin",
            "roms/342-0274-a.e9", "roms/342-0326-a.f12",
            "roms/apple2e_char_fr.rom", "roms/apple2e_char_frca.rom",
            "roms/apple2e_char_uk.rom", "roms/apple2e_char_uk_unenh.rom",
            "roms/apple2e_char_de.rom", "roms/apple2e_char_de_improved.rom",
            "roms/apple2e_char_ft_blockascii.rom",
            // Same bytes as apple2e_char.rom / apple2e_char_us_unenh.rom,
            // but these are the names the char-ROM picker and the //e
            // Unenhanced profile actually probe.
            "roms/apple2e_char_us.rom", "roms/apple2e_char_2k.rom",
            // Never catalogued before 2026-10-28.
            "roms/apple2e_char_frca_unenh.rom", "roms/apple2e_char_us_mt_iigs.rom",
            "roms/apple2e_char_reactive.rom", "roms/slinky_341-0344a.bin",
        };
        for (const char* d : added)
            expect(dests.count(d) == 1,
                   std::string(d) + " is served by the RetroBIOS catalogue");
    }

    // The catalogue reads ONE pinned RetroBIOS commit, never a branch. On
    // 2026-10-20/22 RetroBIOS's `main` dropped the loose copies and 26 of
    // the 45 URLs answered 404: the v1.0.0 Download button fetched 19 dumps.
    // A 40-hex commit cannot move under the catalogue again.
    {
        const std::string commit(pom2::kRetroBiosCommit);
        bool hex = commit.size() == 40;
        for (char c : commit)
            hex = hex && ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'));
        expect(hex, "the RetroBIOS pin is a full 40-hex commit, not a branch: " + commit);
        expect(std::string(pom2::kRetroBiosRawPrefix).find("/" + commit + "/")
                   != std::string::npos,
               "the raw prefix reads the pinned commit");
        expect(std::string(pom2::kRetroBiosRawPrefix).find("/main/")
                   == std::string::npos,
               "the raw prefix does not read main");
    }

    // A package can ship without roms/ and rely on this button, so every
    // dump roms/ ships under a name POM2 probes must have an entry here,
    // and the entry's digest must describe that very file. Unprobed extras
    // (a2c.128, the fr_8k alias) are not reachable from any profile or card.
    {
        namespace fs = std::filesystem;
        std::map<std::string, const pom2::RomFetchEntry*> byDest;
        for (const auto& e : cat) byDest[e.destRel] = &e;
        int checked = 0;
        std::error_code dec;
        for (const auto& f : fs::directory_iterator("roms", dec)) {
            if (!f.is_regular_file()) continue;
            const std::string rel = "roms/" + f.path().filename().string();
            if (known.count(rel) == 0) continue;
            ++checked;
            const auto it = byDest.find(rel);
            expect(it != byDest.end(),
                   rel + " ships in roms/ and must be downloadable");
            if (it == byDest.end() || !it->second->expectedSha256) continue;
            std::ifstream in(f.path(), std::ios::binary);
            const std::vector<std::uint8_t> b((std::istreambuf_iterator<char>(in)),
                                              std::istreambuf_iterator<char>());
            expect(pom2::localDumpAcceptable(*it->second, b),
                   rel + " is the dump its catalogue entry fetches");
        }
        expect(checked >= 45, "the shipped roms/ tree was found and walked (" +
                                  std::to_string(checked) + " probed dumps)");
    }

    // Only NINETEEN entries still come out of a zip (read in-process since
    // the host unzip/tar fallback went, 2026-11-18): RetroBIOS publishes a
    // loose copy of everything else. Name them — an entry that
    // quietly goes back to a zip costs every such machine that dump.
    {
        int zipped = 0;
        for (const auto& e : cat) {
            if (!e.zipMember) continue;
            if (pom2::romArchiveOnly(e)) continue;   // its zip IS the archive, by construction
            ++zipped;
            const std::string d(e.destRel);
            expect(d == "roms/sc01a.bin" ||
                   d == "roms/341-0437-a.bin" ||
                   d == "roms/mouse_341-0270-c.bin" ||
                   d == "roms/ssc_341-0065-a.bin" ||
                   d == "roms/grappler_eps-1.bin" ||
                   d == "roms/341-0057.bin" ||
                   d == "roms/apple2e_unenh.rom" ||
                   d == "roms/videx_videoterm_v24_60hz.bin" ||
                   d == "roms/videx_videoterm_v24_50hz.bin" ||
                   d == "roms/videx_videoterm_char_normal.bin" ||
                   d == "roms/videx_videoterm_char_inverse.bin" ||
                   d == "roms/slinky_341-0344a.bin" ||
                   d == "roms/applicard_v9.bin" ||
                   d == "roms/videx_ultraterm_frm_b537.bin" ||
                   d == "roms/videx_ultraterm_chs_7859.bin" ||
                   d == "roms/videx_ultraterm_enh_frm_b5c9.bin" ||
                   d == "roms/videx_ultraterm_enh_chs_5604.bin" ||
                   d == "roms/ccs7710_03h.u5" ||
                   d == "roms/ccs7710_03l.u6",
                   std::string("zip-sourced entries are the Votrax, mouse slot eprom, "
                               "the SSC, Grappler and PIC ROMs, the "
                               "unenhanced //e pair, the four Videx "
                               "Videoterm dumps, the Slinky, the Applicard, "
                               "the four UltraTerm dumps and the two CCS "
                               "7710 PROMs, not ") + d);
        }
        expect(zipped == 19, "exactly nineteen entries unpack a RetroBIOS zip");
        for (const auto& e : cat)
            expect(!e.zipConcat || e.zipMember,
                   std::string(e.destRel) +
                   " concat list needs a first zipMember");
    }

    // Bug hunt #10: the planner re-verified LOCAL files against the
    // catalogue's download size, and the II+ entry declared the 12 KB
    // six-chip image while roms/ ships a working 20 KB dump — so on a
    // complete tree "Download missing ROMs" listed apple2p.rom every launch
    // and overwrote a good dump with a different one. Both sizes are
    // accepted now, and the 20 KB one is what a fresh fetch installs.
    {
        const auto plan = pom2::romsToFetch();
        for (const auto* e : plan) {
            const std::string resolved = pom2::findResource(e->destRel);
            expect(resolved.empty(),
                   std::string("a ROM the tree ships is planned for download: ") + e->destRel);
        }
        if (!pom2::findResource("roms/apple2p.rom").empty()) {
            bool listed = false;
            for (const auto* e : plan) if (std::string(e->destRel) == "roms/apple2p.rom") listed = true;
            expect(!listed, "the shipped 20 KB II+ dump counts as present");
        }
    }

    // ── The planner's verdict on a dump already on disk ──────────────
    // The II+ entry fetches the 20 KB dump and ALSO accepts the 12 KB
    // six-chip image as present. The digests describe the 20 KB one, so they
    // cannot apply to the 12 KB alternate — checking them anyway re-opened
    // bug hunt #10 the day the entry gained a SHA-256: every 12 KB II+ tree
    // was flagged and "Download missing" replaced a firmware that boots
    // (bug hunt 2026-09-16).
    {
        const pom2::RomFetchEntry* ap = nullptr;
        for (const auto& e : cat)
            if (std::string(e.destRel) == "roms/apple2p.rom") ap = &e;
        expect(ap != nullptr, "the II+ entry exists");
        if (ap) {
            expect(ap->altPresentSize == 12288, "the II+ alternate is the 12 KB image");
            const std::vector<std::uint8_t> twelveK(12288, 0x4C);
            expect(pom2::localDumpAcceptable(*ap, twelveK),
                   "a 12 KB II+ firmware counts as present despite the 20 KB digest");
            const std::vector<std::uint8_t> wrong20K(ap->expectedSize, 0x00);
            expect(!pom2::localDumpAcceptable(*ap, wrong20K),
                   "a 20 KB file that is not the dump is still flagged");
            const std::vector<std::uint8_t> odd(1234, 0x00);
            expect(!pom2::localDumpAcceptable(*ap, odd),
                   "a file of neither size is flagged");
        }
    }

    // ── A replaced dump is kept, never destroyed ─────────────────────
    // The planner replaces a present file that is not the expected dump.
    // That is right for a damaged one and wrong for a legitimate variant
    // POM2 has no digest for, and it cannot tell them apart — so the old file
    // is copied aside first, and nothing is replaced if it cannot be
    // (bug hunt 2026-09-16).
    {
        namespace fs = std::filesystem;
        std::error_code rec;
        const fs::path roms = home / "tree" / "roms";
        fs::create_directories(roms, rec);
        const fs::path dest = roms / "variant.bin";
        const std::string oldBody = "A USER'S VARIANT";          // 16 bytes
        const std::vector<std::uint8_t> newBytes(16, 0xA9);
        const std::string newSha = pom2::sha256Hex(newBytes.data(), newBytes.size());
        const pom2::RomFetchEntry entry{
            "roms/variant.bin", "test variant", 16,
            "https://raw.githubusercontent.com/Abdess/retrobios/main/x",
            nullptr, nullptr, 0u, nullptr, newSha.c_str(), 0u };
        auto slurp = [](const fs::path& p) {
            std::ifstream f(p, std::ios::binary);
            return std::string((std::istreambuf_iterator<char>(f)),
                               std::istreambuf_iterator<char>());
        };
        auto put = [](const fs::path& p, const std::string& body) {
            std::ofstream f(p, std::ios::binary | std::ios::trunc);
            f << body;
        };

        // A download that is not the dump: refused, nothing touched.
        put(dest, oldBody);
        std::string err, backup;
        const std::vector<std::uint8_t> bogus(16, 0x00);
        expect(!pom2::installFetchedRom(dest, entry, bogus, err, backup),
               "a download failing its digest is refused");
        expect(slurp(dest) == oldBody && backup.empty(),
               "a refused download leaves the present file alone, with no backup");

        // The right dump over a different file: installed, old one kept.
        err.clear();
        expect(pom2::installFetchedRom(dest, entry, newBytes, err, backup),
               std::string("the expected dump installs over a variant: ") + err);
        expect(!backup.empty(), "the replaced file's backup is reported");
        expect(slurp(dest) == std::string(newBytes.begin(), newBytes.end()),
               "the new dump is in place");
        expect(!backup.empty() && slurp(backup) == oldBody,
               "the backup holds the user's old file, byte for byte");
        expect(!backup.empty() &&
                   fs::path(backup).parent_path().filename() == "roms-replaced" &&
                   std::string(backup).find(roms.string()) == std::string::npos,
               "the backup lives in roms-replaced, outside roms/ (it would ship)");

        // The same bytes again (a second POM2 fetching at the same time, or a
        // re-run): nothing replaced, nothing backed up — reporting a copy of
        // an identical file as "replaced a different file" was the race's
        // other symptom (bug hunt 2026-09-16).
        {
            err.clear();
            std::string again;
            const auto keptBefore = std::distance(fs::directory_iterator(fs::path(backup).parent_path()),
                                                  fs::directory_iterator());
            expect(pom2::installFetchedRom(dest, entry, newBytes, err, again),
                   "re-installing identical bytes succeeds");
            expect(again.empty(), "an identical file is not reported as replaced");
            expect(std::distance(fs::directory_iterator(fs::path(backup).parent_path()),
                                 fs::directory_iterator()) == keptBefore,
                   "an identical file is not backed up");
        }

        // No way to keep the old file: no replacement at all.
        put(dest, oldBody);
        const fs::path keepDir = pom2::userDataDir() / "roms-replaced";
        fs::remove_all(keepDir, rec);
        put(keepDir, "a FILE where the backup directory should be");
        err.clear(); backup.clear();
        expect(!pom2::installFetchedRom(dest, entry, newBytes, err, backup),
               "an impossible backup refuses the replacement");
        expect(slurp(dest) == oldBody,
               "the present file survives a failed backup");
        fs::remove(keepDir, rec);
    }

    // Planner: nothing present → every entry; everything present → none;
    // a single hit removes just that dest.
    {
        const auto all = pom2::romsToFetch([](const char*) { return false; });
        std::size_t downloadable = 0;
        for (const auto& e : cat) downloadable += pom2::romDownloadable(e) ? 1 : 0;
        expect(all.size() == downloadable && downloadable == cat.size() - kImportOnly.size(),
               "missing-everything queues the whole catalog but the import-only dumps "
               "(the archive-only ones included)");
        for (const auto* e : all) expect(pom2::romDownloadable(*e), "no import-only entry is fetched");
    }
    {
        const auto none = pom2::romsToFetch([](const char*) { return true; });
        expect(none.empty(), "present-everything queues nothing");
    }
    {
        std::size_t downloadableCount = 0;
        for (const auto& e : cat) downloadableCount += pom2::romDownloadable(e) ? 1 : 0;
        const char* keep = cat.front().destRel;
        const auto rest = pom2::romsToFetch([&](const char* destRel) {
            return destRel && keep && std::string(destRel) == keep;
        });
        expect(rest.size() == downloadableCount - 1,
               "one present dest is skipped and only that one");
        for (const auto* e : rest)
            expect(std::string(e->destRel) != keep,
                   "skipped dest does not reappear");
    }

    // Size was the ONLY gate: a download that was the right length and the
    // wrong file (a mirror serving another revision, an error page padded
    // out) was installed over the user's roms/ and surfaced days later as
    // "it doesn't boot". Entries POM2 has a documented reference dump for now
    // carry that CRC and it is checked before the file is published.
    // (Bug hunt 2026-09-06 #H9.)
    {
        int withCrc = 0;
        for (const auto& e : cat) {
            if (!e.expectedCrc) continue;
            ++withCrc;
            expect(e.crcLabel && *e.crcLabel,
                   std::string(e.destRel ? e.destRel : "?") +
                   " names the dump its CRC identifies");
        }
        expect(withCrc >= 2,
               "the entries with a documented reference dump carry its CRC32");
        // The two tables must not disagree about the same part: a CRC in
        // RomCatalog and a different one here means one of them is wrong,
        // and the one here is the gate that installs the file.
        for (const auto& e : cat) {
            if (!e.expectedCrc) continue;
            for (const auto& c : pom2::romCatalog()) {
                if (!c.knownCrc) continue;
                bool same = false;
                for (const char* cand : c.candidates)
                    if (std::string(cand) == e.destRel) same = true;
                if (same)
                    expect(c.knownCrc == e.expectedCrc,
                           std::string(e.destRel) +
                           " CRC32 agrees with RomCatalog");
            }
        }
    }

    // CRC32 detects DAMAGE. It does not identify a file: 32 non-cryptographic
    // bits are collidable on purpose, so "right size, right CRC" was never
    // evidence that a download is the dump POM2 vouches for — and the file is
    // about to be installed as the machine's firmware. Every entry whose dump
    // also ships in the repository now carries its SHA-256, verified before
    // install. (Bug hunt 2026-09-07 #S10.)
    {
        int withSha = 0;
        for (const auto& e : cat) {
            if (!e.expectedSha256) continue;
            ++withSha;
            const std::string d(e.expectedSha256);
            expect(d.size() == 64,
                   std::string(e.destRel ? e.destRel : "?") +
                   " SHA-256 is 64 hex characters");
            expect(d.find_first_not_of("0123456789abcdef") == std::string::npos,
                   std::string(e.destRel ? e.destRel : "?") +
                   " SHA-256 is lowercase hex");
        }
        // No exception left. The II+ entry was the one POM2 had no digest
        // for, because RetroBIOS served a DIFFERENT image (12 KB, six
        // chips) than the 20 KB dump in roms/; PR #75 published the 20 KB
        // one, so every entry is now gated on a digest of the exact bytes
        // POM2 ships. (was hunt #4 #31l.)
        expect(withSha == static_cast<int>(cat.size()),
               "every catalog entry carries a SHA-256");
    }

    // The digest law itself, against the FIPS 180-4 examples — a hand-rolled
    // SHA-256 that is subtly wrong would make the gate above reject every
    // legitimate download instead of protecting anything.
    {
        expect(pom2::sha256Hex(nullptr, 0) ==
               "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
               "SHA-256 of the empty string");
        const char* abc = "abc";
        expect(pom2::sha256Hex(reinterpret_cast<const std::uint8_t*>(abc), 3) ==
               "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
               "SHA-256 of \"abc\"");
        const char* two =
            "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
        expect(pom2::sha256Hex(reinterpret_cast<const std::uint8_t*>(two), 56) ==
               "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1",
               "SHA-256 of the two-block example");
    }

    // The curl argv is policy, not decoration: `-fsSL` alone followed an
    // HTTPS→HTTP redirect without a word, and the 64 MB ceiling was applied
    // when READING the file back — after it had landed on the user's disk.
    {
        const auto args = pom2::curlDownloadArgs("https://example.invalid/x.rom",
                                                 "/tmp/x.part");
        auto has = [&](const std::string& v) {
            return std::find(args.begin(), args.end(), v) != args.end();
        };
        auto valueAfter = [&](const std::string& flag) -> std::string {
            for (std::size_t i = 0; i + 1 < args.size(); ++i)
                if (args[i] == flag) return args[i + 1];
            return {};
        };
        expect(valueAfter("--proto") == "=https",
               "curl is pinned to https for the first request");
        expect(valueAfter("--proto-redir") == "=https",
               "curl is pinned to https across every redirect");
        expect(!valueAfter("--max-filesize").empty(),
               "curl refuses an oversized body before it lands on disk");
        expect(has("https://example.invalid/x.rom") && has("/tmp/x.part"),
               "the url and the output path are passed through");
        // Bug hunt 2026-11-17: without -g, `[` `]` `{` `}` in a URL are curl's
        // glob — a bracketed name failed with "bad range".
        expect(args.size() > 0 && args[0].rfind("-", 0) == 0 &&
               args[0].find('g') != std::string::npos,
               "curl's URL globbing is off (-g)");
    }

    // Zip-bomb gate. The central directory states every member's uncompressed
    // size, so the cap can be enforced BEFORE unzip runs — afterwards the disk
    // is already full. Synthesise the two records the parser reads.
    {
        auto le16 = [](std::vector<std::uint8_t>& v, unsigned x) {
            v.push_back(static_cast<std::uint8_t>(x & 0xFF));
            v.push_back(static_cast<std::uint8_t>((x >> 8) & 0xFF));
        };
        auto le32 = [](std::vector<std::uint8_t>& v, std::uint32_t x) {
            for (int i = 0; i < 4; ++i)
                v.push_back(static_cast<std::uint8_t>((x >> (8 * i)) & 0xFF));
        };
        auto makeZip = [&](std::uint32_t uncompressed) {
            std::vector<std::uint8_t> z;
            const std::size_t cdOff = 0;
            le32(z, 0x02014B50u);                 // central directory header
            for (int i = 0; i < 20; ++i) z.push_back(0);   // ... up to +24
            le32(z, uncompressed);                // +24 uncompressed size
            le32(z, 0);                           // +28 name/extra/comment lens
            le16(z, 0); le16(z, 0);               // (name=0, extra=0)
            le16(z, 0);                           // +32 comment len
            while (z.size() < 46) z.push_back(0);
            const std::size_t eocdOff = z.size();
            (void)eocdOff;
            le32(z, 0x06054B50u);                 // EOCD
            le16(z, 0); le16(z, 0);
            le16(z, 1); le16(z, 1);               // one entry
            le32(z, 46);                          // cd size
            le32(z, static_cast<std::uint32_t>(cdOff));
            le16(z, 0);                           // comment length
            return z;
        };

        std::uintmax_t total = 0;
        std::string err;
        expect(pom2::zipUnpackedSizeWithinCap(makeZip(4096), total, err),
               "a 4 KB member is accepted");
        expect(total == 4096, "the uncompressed total is read back");
        expect(!pom2::zipUnpackedSizeWithinCap(
                   makeZip(static_cast<std::uint32_t>(
                       pom2::kMaxUnpackedZipBytes + 1)), total, err),
               "a member past the cap is refused before unzip runs");
        std::vector<std::uint8_t> garbage(64, 0x41);
        expect(!pom2::zipUnpackedSizeWithinCap(garbage, total, err),
               "a file with no central directory is refused");
    }
    if (failures) {
        std::printf("%d failure(s)\n", failures);
        return 1;
    }
    std::printf("rom_fetch: %zu catalog entries, planner ok\n", cat.size());
    return 0;
}
