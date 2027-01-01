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

// RomImport — a dump the user already has is identified by its SHA-256,
// whatever it is called, and lands under the name POM2 probes. Pinned here:
// identification of the tracked roms/ dumps, the install into the per-user
// roms/ (replacing a wrong file, which is kept), "already present" when the
// machine already loads those bytes, MAME romsets including the //e
// Unenhanced two-chip image, and the refusal of anything unidentified.
// Runs from the repo root, against a sandboxed HOME.

#include "TestTempPath.h"
#include "ResourcePaths.h"
#include "RomFetch.h"
#include "RomImport.h"
#include "ZipMember.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

int failures = 0;

void expect(bool cond, const std::string& what)
{
    if (!cond) { std::printf("FAIL: %s\n", what.c_str()); ++failures; }
}

std::vector<std::uint8_t> readFile(const fs::path& p)
{
    std::ifstream f(p, std::ios::binary);
    return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(f),
                                     std::istreambuf_iterator<char>());
}

void writeFile(const fs::path& p, const std::vector<std::uint8_t>& b)
{
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f.write(reinterpret_cast<const char*>(b.data()),
            static_cast<std::streamsize>(b.size()));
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

/// A stored-only PKZIP archive — enough for the importer, which shares the
/// deflate path with RomFetch (pinned by rom_fetch).
std::vector<std::uint8_t> buildZip(
    const std::vector<std::pair<std::string, std::vector<std::uint8_t>>>& entries)
{
    std::vector<std::uint8_t> out, cdir;
    auto p16 = [](std::vector<std::uint8_t>& v, std::uint32_t x) {
        v.push_back(static_cast<std::uint8_t>(x));
        v.push_back(static_cast<std::uint8_t>(x >> 8));
    };
    auto p32 = [&](std::vector<std::uint8_t>& v, std::uint32_t x) {
        p16(v, x & 0xFFFF); p16(v, x >> 16);
    };
    for (const auto& [name, plain] : entries) {
        const std::uint32_t off = static_cast<std::uint32_t>(out.size());
        const std::uint32_t crc = crc32Of(plain);
        const auto sz = static_cast<std::uint32_t>(plain.size());
        p32(out, 0x04034B50u); p16(out, 20); p16(out, 0); p16(out, 0);
        p16(out, 0); p16(out, 0); p32(out, crc); p32(out, sz); p32(out, sz);
        p16(out, static_cast<std::uint32_t>(name.size())); p16(out, 0);
        out.insert(out.end(), name.begin(), name.end());
        out.insert(out.end(), plain.begin(), plain.end());

        p32(cdir, 0x02014B50u); p16(cdir, 20); p16(cdir, 20); p16(cdir, 0);
        p16(cdir, 0); p16(cdir, 0); p16(cdir, 0); p32(cdir, crc);
        p32(cdir, sz); p32(cdir, sz);
        p16(cdir, static_cast<std::uint32_t>(name.size()));
        p16(cdir, 0); p16(cdir, 0); p16(cdir, 0); p16(cdir, 0); p32(cdir, 0);
        p32(cdir, off);
        cdir.insert(cdir.end(), name.begin(), name.end());
    }
    const std::uint32_t cdOff = static_cast<std::uint32_t>(out.size());
    out.insert(out.end(), cdir.begin(), cdir.end());
    p32(out, 0x06054B50u); p16(out, 0); p16(out, 0);
    p16(out, static_cast<std::uint32_t>(entries.size()));
    p16(out, static_cast<std::uint32_t>(entries.size()));
    p32(out, static_cast<std::uint32_t>(cdir.size())); p32(out, cdOff); p16(out, 0);
    return out;
}

const pom2::RomImportItem* itemFor(const pom2::RomImportResult& r, const char* destRel)
{
    for (const auto& it : r.items)
        if (it.destRel == destRel) return &it;
    return nullptr;
}

}  // namespace

int main()
{
    const fs::path home = pom2test::tempDir() / "pom2_rom_import_home";
    {
        std::error_code ec;
        fs::remove_all(home, ec);
        fs::create_directories(home, ec);
#ifdef _WIN32
        _putenv_s("LOCALAPPDATA", home.string().c_str());
        _putenv_s("APPDATA", home.string().c_str());
#else
        setenv("HOME", home.string().c_str(), 1);
        setenv("XDG_DATA_HOME", home.string().c_str(), 1);
#endif
    }
    // Explicit, not writableRomsDir(): run from the repo root that is the
    // tracked roms/, and this test writes wrong bytes on purpose.
    const fs::path dest = pom2::userDataDir() / "roms";
    const fs::path scratch = home / "drop";
    fs::create_directories(scratch);

    // ── Identification: every tracked dump the catalogue names is itself.
    {
        int checked = 0;
        for (const auto& e : pom2::romFetchCatalog()) {
            const fs::path local = e.destRel;
            if (!fs::exists(local)) continue;
            const auto bytes = readFile(local);
            if (e.altPresentSize && bytes.size() == e.altPresentSize) continue;
            const auto got = pom2::identifyRom(bytes);
            expect(std::find(got.begin(), got.end(), &e) != got.end(),
                   std::string("identifyRom(") + e.destRel + ")");
            ++checked;
        }
        expect(checked >= 40, "most tracked dumps were identified (" +
                                  std::to_string(checked) + ")");
        std::vector<std::uint8_t> junk(256, 0xA5);
        expect(pom2::identifyRom(junk).empty(), "256 bytes of $A5 is no ROM");
        expect(pom2::identifyRom({}).empty(), "an empty file is no ROM");
    }

    // ── A renamed copy of a dump the machine already loads: nothing written.
    {
        const fs::path f = scratch / "Apple Disk II 16-sector.bin";
        writeFile(f, readFile("roms/disk2.rom"));
        const auto r = pom2::importRoms({ f }, dest);
        const auto* it = itemFor(r, "roms/disk2.rom");
        expect(it && it->alreadyPresent, "disk2 copy reported already present");
        expect(r.installed == 0 && r.alreadyPresent == 1, "nothing installed: " + r.summary);
        expect(!fs::exists(dest / "disk2.rom"), "already-present dump was not copied");
    }

    // ── A card's own dump: the
    //    CCS 7710 PROM, renamed as MAME-style, is identified by content and
    //    named as the card probes it — it used to be "No known ROM dump".
    if (fs::exists("roms/ccs7710_03h.u5") && fs::exists("roms/dan2_eprom.bin")) {
        const fs::path a = scratch / "7710-03H.U5", b = scratch / "dan2.bin";
        writeFile(a, readFile("roms/ccs7710_03h.u5"));
        writeFile(b, readFile("roms/dan2_eprom.bin"));
        const auto r = pom2::importRoms({ a, b }, dest);
        expect(r.failed == 0, "both taken: " + r.summary);
        expect(itemFor(r, "roms/ccs7710_03h.u5") != nullptr, "CCS 7710 PROM identified: " + r.summary);
        expect(itemFor(r, "roms/dan2_eprom.bin") != nullptr, "DAN ][ EPROM identified: " + r.summary);
        expect(r.unrecognised.empty(), "nothing left unrecognised: " + r.summary);
    } else {
        std::printf("rom_import: CCS 7710 / DAN ][ dumps absent, import-only case skipped\n");
    }

    // ── A wrong file in the FIRST search root: the import replaces it, and
    //    keeps it in roms-replaced/.
    {
        fs::create_directories(dest);
        const std::vector<std::uint8_t> wrong(4096, 0x00);
        writeFile(dest / "liron.rom", wrong);
        const fs::path f = scratch / "LIRONALL.bin";
        const auto liron = readFile("roms/liron.rom");
        writeFile(f, liron);
        const auto r = pom2::importRoms({ f }, dest);
        const auto* it = itemFor(r, "roms/liron.rom");
        expect(it && it->error.empty() && !it->alreadyPresent,
               "liron imported over the wrong file: " + r.summary);
        expect(readFile(dest / "liron.rom") == liron, "liron.rom now holds the dump");
        expect(it && !it->backup.empty() && fs::exists(it->backup) &&
                   readFile(it->backup) == wrong,
               "the replaced file is kept");
        expect(r.summary.find("roms-replaced") != std::string::npos, "and the user is told where: " + r.summary);
        std::error_code eq;
        expect(fs::equivalent(pom2::findResource("roms/liron.rom"),
                              dest / "liron.rom", eq),
               "the machine now resolves the imported copy");
    }

    // ── A MAME romset: the //e Unenhanced is assembled from its two chips,
    //    a member in a subdirectory is identified by content, and members
    //    that match nothing are ignored.
    {
        const auto unenh = readFile("roms/apple2e_unenh.rom");
        const auto mouse = readFile("roms/mouse_341-0270-c.bin");
        expect(unenh.size() == 16384, "tracked apple2e_unenh.rom is 16 KB");
        std::vector<std::uint8_t> cd(unenh.begin(), unenh.begin() + 8192);
        std::vector<std::uint8_t> ef(unenh.begin() + 8192, unenh.end());
        // Wrong file first, so the install path (not "already present") runs.
        writeFile(dest / "apple2e_unenh.rom", std::vector<std::uint8_t>(16384, 0xEA));
        const auto zip = buildZip({ { "342-0135-b.64", cd },
                                    { "342-0134-a.64", ef },
                                    { "sub/", {} },
                                    { "sub/341-0270-c.4b", mouse },
                                    { "readme.txt", { 'h', 'i' } } });
        std::vector<std::string> names;
        std::string err;
        expect(pom2::listZipMembers(zip, names, err) && names.size() == 5,
               "listZipMembers sees all five members " + err);
        const fs::path f = scratch / "apple2e.zip";
        writeFile(f, zip);
        expect(pom2::romImportCandidate(f), "a .zip is an import candidate");
        const auto r = pom2::importRoms({ f }, dest);
        const auto* u = itemFor(r, "roms/apple2e_unenh.rom");
        expect(u && u->error.empty() && !u->alreadyPresent,
               "//e Unenhanced assembled from its chips: " + r.summary);
        expect(readFile(dest / "apple2e_unenh.rom") == unenh, "assembled bytes installed");
        const auto* m = itemFor(r, "roms/mouse_341-0270-c.bin");
        expect(m && m->alreadyPresent, "mouse EPROM found in a subdirectory");
        expect(r.items.size() == 2, "only the two catalogued dumps: " + r.summary);
    }

    // MAME's apple2p.zip: the ][+ firmware as six 2 KB chips, and the same
    // chips in a merged set, some in a clone's folder.
    if (const auto plus = readFile("roms/apple2.rom"); plus.size() == 12288) {
        const char* const names[] = { "341-0011.d0", "341-0012.d8", "341-0013.e0",
                                      "341-0014.e8", "341-0015.f0", "341-0020-00.f8" };
        for (const bool merged : { false, true }) {
            std::vector<std::pair<std::string, std::vector<std::uint8_t>>> members;
            for (int i = 5; i >= 0; --i)   // the order in the file does not count
                members.push_back({ (merged && i < 5 ? std::string("apple2jp/") : std::string()) + names[i],
                                    { plus.begin() + i * 2048, plus.begin() + (i + 1) * 2048 } });
            writeFile(dest / "apple2.rom", std::vector<std::uint8_t>(12288, 0xEA));
            const fs::path f = scratch / (merged ? "apple2.zip" : "apple2p.zip");
            writeFile(f, buildZip(members));
            const auto r = pom2::importRoms({ f }, dest);
            const auto* p = itemFor(r, "roms/apple2.rom");
            expect(p && p->error.empty() && readFile(dest / "apple2.rom") == plus,
                   "][+ assembled from its six chips: " + r.summary);
            members.pop_back();
            writeFile(f, buildZip(members));
            expect(itemFor(pom2::importRoms({ f }, dest), "roms/apple2.rom") == nullptr, "five chips are not a ROM");
        }
    }

    if (const char* path = std::getenv("POM2_TEST_SSI263_ROM")) {
        const auto expected = readFile(path);
        expect(expected.size() == 2048, "SSI-263 reference is a complete image");
        if (expected.size() == 2048) {
            std::string text = "// SSI-263A readmemh table\r\n";
            for (size_t i = 0; i < 512; ++i) {
                char hex[3];
                std::snprintf(hex, sizeof(hex), "%02x", unsigned(expected[i]));
                text += hex;
                text += i % 8 == 7 ? " // row\r\n" : " ";
            }
            const auto loose = scratch / "table.mem";
            const auto zip = scratch / "speech.zip";
            const std::vector<std::uint8_t> bytes(text.begin(), text.end());
            writeFile(loose, bytes);
            writeFile(zip, buildZip({{"hdl/apple/table.mem", bytes}}));
            for (const auto& source : {loose, zip}) {
                const auto r = pom2::importRoms({source}, dest);
                const auto* item = itemFor(r, "roms/ssi263a.bin");
                expect(item && item->error.empty() && readFile(item->installedAt) == expected,
                       "text table resolves to verified SSI-263A image: " + r.summary);
            }
            auto corrupt = bytes;
            const auto first = text.find('\n') + 1;
            corrupt[first] = corrupt[first] == '0' ? '1' : '0';
            writeFile(loose, corrupt);
            const auto r = pom2::importRoms({loose}, dest);
            expect(r.items.empty() && r.unrecognised.size() == 1, "altered SSI-263 table rejected");
        }
    }

    // ── Nothing identifiable: nothing installed, every input reported.
    {
        const fs::path a = scratch / "mystery.rom";
        writeFile(a, std::vector<std::uint8_t>(2048, 0x60));
        const fs::path big = scratch / "huge.bin";
        writeFile(big, std::vector<std::uint8_t>(pom2::kMaxRomImportFileBytes + 1, 0));
        expect(!pom2::romImportCandidate(big), "an oversized file is not a candidate");
        expect(!pom2::romImportCandidate(scratch), "a directory is not a candidate");
        const auto r = pom2::importRoms({ a }, dest);
        expect(r.items.empty() && r.unrecognised.size() == 1, "mystery.rom refused");
        const fs::path cut = scratch / "cut.zip";
        writeFile(cut, { 'P', 'K', 3, 4, 0, 0 });
        const auto z = pom2::importRoms({ cut }, dest);
        expect(z.summary.find("Not imported: cut.zip (") == 0, "a damaged zip says why: " + z.summary);
        expect(!fs::exists(dest / "mystery.rom"), "an unknown file is never installed");
    }

    // ── The same dump twice in one drop is installed once.
    {
        const fs::path a = scratch / "ssc1.bin";
        const fs::path b = scratch / "ssc2.bin";
        const auto ssc = readFile("roms/ssc_341-0065-a.bin");
        writeFile(a, ssc);
        writeFile(b, ssc);
        const auto r = pom2::importRoms({ a, b }, dest);
        expect(r.items.size() == 1, "duplicate collapsed: " + r.summary);
    }

    // ── gunzip (ZipMember.h): RFC 1952 § 2.2, a file is a series of members.
    // Only the first was read, against the last one's trailer, until
    // 2026-12-23: two equal members gave half the file and no error.
    {
        using Bytes = std::vector<std::uint8_t>;
        const auto member = [](const Bytes& deflated, const Bytes& plain) {
            Bytes b{0x1F, 0x8B, 8, 0, 0, 0, 0, 0, 0, 3};
            b.insert(b.end(), deflated.begin(), deflated.end());
            for (const std::uint32_t v : {crc32Of(plain), static_cast<std::uint32_t>(plain.size())})
                for (int i = 0; i < 4; ++i) b.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
            return b;
        };
        const auto join = [](Bytes a, const Bytes& b) { a.insert(a.end(), b.begin(), b.end()); return a; };
        const Bytes plainA(6000, 'A'), plainB{'P', 'O', 'M', '2'};
        const Bytes a = member({0xED, 0xC1, 0x31, 0x01, 0x00, 0x00, 0x00, 0xC2, 0xA0, 0x6C, 0xEB, 0x5F, 0xCA, 0x10, 0xBE, 0x40, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0xAF, 0x01}, plainA);
        const Bytes b = member({1, 4, 0, 0xFB, 0xFF, 'P', 'O', 'M', '2'}, plainB);   // a stored block
        const Bytes none = member({3, 0}, {});
        Bytes out;
        std::string err;
        const auto gives = [&](const Bytes& gz, const Bytes& want, std::size_t most) {
            return pom2::gunzip(gz, out, err, most) && out == want;
        };
        expect(gives(a, plainA, 6000), "gunzip: one member " + err);
        expect(gives(join(a, a), join(plainA, plainA), 12000), "gunzip: two equal members " + err);
        expect(gives(join(a, b), join(plainA, plainB), 6004), "gunzip: a long member, then a short one " + err);
        expect(gives(join(b, a), join(plainB, plainA), 6004), "gunzip: a short member, then a long one " + err);
        expect(gives(join(join(none, b), none), plainB, 4), "gunzip: empty members " + err);
        expect(gives(join(a, Bytes(512, 0)), plainA, 6000), "gunzip: zero padding " + err);
        expect(!pom2::gunzip(join(a, a), out, err, 11999) && out.empty() && err.find("allowed") != std::string::npos,
               "gunzip: the ceiling is on the whole");
        expect(!pom2::gunzip(join(a, b), out, err, 5999) && err.find("allowed") != std::string::npos,
               "gunzip: the ceiling holds when the last member is small");
        expect(!pom2::gunzip(join(join(a, Bytes(16, 'x')), Bytes(4, 0)), out, err, 1u << 20) &&
                   err.find("no gzip member") != std::string::npos, "gunzip: junk after the end: " + err);
        for (std::size_t n = 0; n < a.size() + b.size(); ++n) {
            const Bytes whole = join(a, b);
            const bool ok = pom2::gunzip(Bytes(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(n)), out, err, 1u << 20);
            expect(ok == (n == a.size()), "gunzip: a cut at " + std::to_string(n));
        }
    }

    std::error_code ec;
    fs::remove_all(home, ec);
    if (failures) {
        std::printf("rom_import: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("rom_import: OK\n");
    return 0;
}
