// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later
// The libretro core's archive cache, where a disk is played in place when
// there is no save folder: loading the same archive again keeps every disk
// under its name with the player's writes. The archive here holds a DiskCopy
// image and a raw one of the same name (GAME.dc42, GAME.po): the rule for a
// cache of a v1.2.4 to v1.3.0 core (NAME.dc42 unpacked as NAME.po) must not
// take them for one disk and delete GAME.2mg with its writes.
#include "TestTempPath.h"
#include "archive_content.hpp"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

int failures = 0;
void check(bool ok, const std::string& what)
{
    if (!ok) { std::fprintf(stderr, "FAIL: %s\n", what.c_str()); ++failures; }
}

using Bytes = std::vector<std::uint8_t>;
constexpr std::size_t kDisk = 819200;    // an 800 KB disk
constexpr std::size_t kSpot = 5000;      // a data byte, past any header

void big(Bytes& out, std::uint32_t value, int bytes)
{
    while (bytes-- > 0) out.push_back(static_cast<std::uint8_t>(value >> (8 * bytes)));
}
void little(Bytes& out, std::uint32_t value, int bytes)
{
    for (int i = 0; i < bytes; ++i) out.push_back(static_cast<std::uint8_t>(value >> (8 * i)));
}

// DiskCopy 4.2: an 84-byte header (name, sizes, checksums, formats), the data.
Bytes diskCopy(const std::string& name, const Bytes& data)
{
    std::uint32_t sum = 0;
    for (std::size_t i = 0; i < data.size(); i += 2) {
        sum += static_cast<std::uint32_t>(data[i] << 8 | data[i + 1]);
        sum = sum >> 1 | sum << 31;
    }
    Bytes out{static_cast<std::uint8_t>(name.size())};
    out.insert(out.end(), name.begin(), name.end());
    out.resize(64, 0);
    big(out, static_cast<std::uint32_t>(data.size()), 4);
    big(out, 0, 4);                      // no tags
    big(out, sum, 4);
    big(out, 0, 4);
    out.push_back(1);                    // 800 KB GCR
    out.push_back(0x24);                 // "800K Apple II"
    big(out, 0x0100, 2);
    out.insert(out.end(), data.begin(), data.end());
    return out;
}

std::uint32_t crc32(const Bytes& data)
{
    std::uint32_t crc = 0xFFFFFFFFu;
    for (const auto byte : data) {
        crc ^= byte;
        for (int bit = 0; bit < 8; ++bit) crc = crc >> 1 ^ (crc & 1 ? 0xEDB88320u : 0u);
    }
    return ~crc;
}

// A zip of stored members.
void writeZip(const fs::path& path, const std::vector<std::pair<std::string, Bytes>>& members)
{
    Bytes out, directory;
    const auto common = [](Bytes& to, const std::string& name, const Bytes& data) {
        little(to, 20, 2);               // version needed
        little(to, 0, 2);                // flags
        little(to, 0, 2);                // stored
        little(to, 0, 2);                // time
        little(to, 0x21, 2);             // date: 1980-01-01
        little(to, crc32(data), 4);
        little(to, static_cast<std::uint32_t>(data.size()), 4);
        little(to, static_cast<std::uint32_t>(data.size()), 4);
        little(to, static_cast<std::uint32_t>(name.size()), 2);
        little(to, 0, 2);                // extra
    };
    for (const auto& [name, data] : members) {
        const auto offset = static_cast<std::uint32_t>(out.size());
        little(out, 0x04034B50u, 4);
        common(out, name, data);
        out.insert(out.end(), name.begin(), name.end());
        out.insert(out.end(), data.begin(), data.end());
        little(directory, 0x02014B50u, 4);
        little(directory, 20, 2);        // made by
        common(directory, name, data);
        little(directory, 0, 2);         // comment
        little(directory, 0, 2);         // disk
        little(directory, 0, 2);         // internal attributes
        little(directory, 0, 4);         // external attributes
        little(directory, offset, 4);
        directory.insert(directory.end(), name.begin(), name.end());
    }
    const auto start = static_cast<std::uint32_t>(out.size());
    out.insert(out.end(), directory.begin(), directory.end());
    little(out, 0x06054B50u, 4);
    little(out, 0, 4);                   // disk numbers
    little(out, static_cast<std::uint32_t>(members.size()), 2);
    little(out, static_cast<std::uint32_t>(members.size()), 2);
    little(out, static_cast<std::uint32_t>(directory.size()), 4);
    little(out, start, 4);
    little(out, 0, 2);
    std::ofstream(path, std::ios::binary)
        .write(reinterpret_cast<const char*>(out.data()), static_cast<std::streamsize>(out.size()));
}

int byteAt(const fs::path& path, std::size_t at)
{
    std::ifstream in(path, std::ios::binary);
    in.seekg(static_cast<std::streamoff>(at));
    return in.get();
}

void put(const fs::path& path, std::size_t at, std::uint8_t value)
{
    std::fstream file(path, std::ios::binary | std::ios::in | std::ios::out);
    file.seekp(static_cast<std::streamoff>(at));
    file.put(static_cast<char>(value));
}

// The disks the unpacked playlist names, in order.
std::vector<std::string> playlist(const fs::path& path)
{
    std::vector<std::string> names;
    std::ifstream in(path);
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty() && line[0] != '#') names.push_back(fs::path(line).filename().string());
    }
    return names;
}

} // namespace

int main()
{
    const auto work = pom2test::tempDir() /
        ("pom2_archive_content_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(work);
    const auto archive = work / "set.zip";
    writeZip(archive, {{"GAME.dc42", diskCopy("GAME", Bytes(kDisk, 0xAA))}, {"GAME.po", Bytes(kDisk, 0xBB)}});

    fs::path folder;
    const std::vector<std::string> both{"GAME.2mg", "GAME.po"};
    for (int load = 1; load <= 3; ++load) {
        const auto label = "load " + std::to_string(load) + ": ";
        std::string error;
        const auto content = pom2::libretro::unpackArchive(archive, work / "cache", error);
        check(!content.empty() && error.empty(), label + "the archive did not unpack: " + error);
        if (content.empty()) break;
        folder = content.parent_path();
        check(playlist(content) == both, label + "the two disks are not GAME.2mg and GAME.po");
        check(byteAt(folder / "GAME.2mg", kSpot) == (load == 1 ? 0xAA : 0x77), label + "GAME.2mg lost the player's write");
        check(byteAt(folder / "GAME.po", kSpot) == (load == 1 ? 0xBB : 0x78), label + "GAME.po lost the player's write");
        if (load == 1) {
            put(folder / "GAME.2mg", kSpot, 0x77);
            put(folder / "GAME.po", kSpot, 0x78);
        }
    }

    // The cache as v1.3.0 left it: the DiskCopy image is GAME.po, with the
    // player's writes, and the raw image GAME (2).po. No GAME.2mg: that
    // GAME.po is still the first disk.
    if (!folder.empty()) {
        for (const auto* name : {"GAME.2mg", "GAME.po"}) fs::remove(folder / name);
        const auto raw = [&](const char* name, char value) {
            std::ofstream(folder / name, std::ios::binary) << std::string(kDisk, value);
        };
        raw("GAME.po", '\x77');
        raw("GAME (2).po", '\x78');
        std::string error;
        const auto content = pom2::libretro::unpackArchive(archive, work / "cache", error);
        check(playlist(content) == std::vector<std::string>{"GAME (2).po", "GAME.po"},   // by name
              "a v1.3.0 cache: the disks are not the ones it unpacked");
        check(byteAt(folder / "GAME.po", kSpot) == 0x77 && byteAt(folder / "GAME (2).po", kSpot) == 0x78,
              "a v1.3.0 cache lost the player's writes");
    }

    // Small stored members exercise archive selection without booting a guest.
    {
        using namespace pom2::libretro;
        const auto zip = work / "playlist.zip";
        const auto cache = work / "sets";
        const Bytes disk(256, 1);
        ArchiveNotes notes;
        std::string error;
        using Members = std::vector<std::pair<std::string, Bytes>>;
        const auto unpack = [&](std::string text, Members members = {}) {
            if (members.empty()) members = {{"a.dsk", disk}, {"b.dsk", disk}};
            members.push_back({"game.m3u", Bytes(text.begin(), text.end())});
            writeZip(zip, members);
            return unpackArchive(zip, cache, error, &notes);
        };
        const auto contents = [](const fs::path& path) {
            std::ifstream in(path, std::ios::binary);
            return std::string(std::istreambuf_iterator<char>(in), {});
        };
        check(contents(unpack("b.dsk\ra.dsk\r")) == "./b.dsk\n./a.dsk\n", "CR order");
        check(contents(unpack("b.dsk\n" + std::string(1024, '\n') + "a.dsk\n")) == "./b.dsk\n./a.dsk\n",
              "long comment or blank runs cannot drop later disks");
        check(contents(unpack("a.dsk\nb.dsk\n", {{"a.dsk",{}},{"b.dsk",disk}})) == "./b.dsk\n",
              "empty member left out");
        const auto subset = unpack("b.dsk\nmissing.dsk\n");
        check(!subset.empty() && !notes.notice.empty(), "missing member reported");
        const auto ambiguous = unpack("GaMe.dsk\nb.dsk\n", {{"GAME.dsk",disk},{"game.dsk",disk},{"b.dsk",disk}});
        check(contents(ambiguous) == "./b.dsk\n" && !notes.notice.empty(), "no arbitrary case twin");
        const auto exact = unpack("GAME.dsk\n", {{"GAME.dsk",disk},{"game.dsk",disk}});
        check(contents(exact) == "./GAME.dsk\n", "exact spelling wins over folded variants");
        std::string repeated;
        for (int i = 0; i < 256; ++i) repeated += "a.dsk\n";
        check(contents(unpack(repeated)).size() == 256 * 8, "256 mapped entries fit");
        check(unpack(repeated + "a.dsk\n").empty() && !error.empty(), "257 mapped entries refused");
        const std::string accent = u8"Caf\u00e9.dsk";
        check(contents(unpack(u8"Cafe\u0301.dsk\nb.dsk", {{accent,disk},{"b.dsk",disk}})) ==
              "./" + accent + "\n./b.dsk\n", "NFC lookup");
        check(contents(unpack(std::string("a.dsk|x") + '\0' + "y\nb.dsk")) == "./b.dsk\n", "NUL in archived label");
        const auto cp = contents(unpack(accent + "\nb.dsk", {{"Caf\x82.dsk",disk},{"b.dsk",disk}}));
        check(cp.find("./Cafe [") == 0 && cp.find("./b.dsk") != std::string::npos, "UTF-8 playlist, CP437 member");
        check(contents(unpack("#EXTINF:0,wrong\n|empty\nb.dsk")) == "./b.dsk\n", "orphan label");
        const auto set = unpack("b.dsk\na.dsk\n");
        if (!set.empty()) {
            const auto cached = set.parent_path() / "b.dsk";
            std::ofstream(cached, std::ios::binary).close();
            const auto retry = unpackArchive(zip, cache, error, &notes);
            check(!retry.empty() && byteAt(cached, 0) == 1, "empty cached member restored");
        } else check(false, "cache fixture");
    }

    std::error_code ignored;
    fs::remove_all(work, ignored);
    if (failures == 0) std::puts("libretro_archive_content: OK");
    return failures == 0 ? 0 : 1;
}
