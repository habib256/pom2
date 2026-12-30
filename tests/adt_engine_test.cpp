// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// adt_engine — POM2's ADTPro server (AdtEngine) against a client written
// here from the client's own source ([D] ADTPro 3580637b,
// `src/client/prodos/serial/serproto.asm`: FNREQUEST, PUTACKBLK,
// PUTFINALACK, HOMEREQUEST): every request the ADTPro 2.x client makes,
// byte for byte, and the server's answers checked against ADTPro's server
// (`CommsThread.java`). The real client is run against it by the
// `adt_speediboot_probe` (it needs ADTPro's disk); this test needs nothing.

#include "TestTempPath.h"
#include "adtpro/AdtBootstrap.h"
#include "adtpro/AdtEngine.h"
#include "adtpro/AdtNibble.h"
#include "Utf8Path.h"
#include "DiskBuilder.h"

#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using Bytes = std::vector<uint8_t>;

namespace {

int g_fail = 0;
#define CHECK(cond) do { if (!(cond)) { \
    std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); ++g_fail; } } while (0)

uint16_t crc16(const uint8_t* b, std::size_t n)
{
    uint16_t crc = 0;
    for (std::size_t i = 0; i < n; ++i) {
        crc ^= static_cast<uint16_t>(b[i] << 8);
        for (int k = 0; k < 8; ++k) crc = static_cast<uint16_t>((crc << 1) ^ ((crc & 0x8000) ? 0x1021 : 0));
    }
    return crc;
}

// FNREQUEST: 'A', length (name + its zero + extra), 0, command, check, the
// name and its zero, the extra bytes, then the payload's check byte.
Bytes request(uint8_t cmd, const std::string& name, const Bytes& extra = {})
{
    Bytes payload;
    for (char c : name) payload.push_back(static_cast<uint8_t>(c) | 0x80);
    payload.push_back(0);
    payload.insert(payload.end(), extra.begin(), extra.end());
    const auto lo = static_cast<uint8_t>(payload.size());
    Bytes out{0xC1, lo, 0, cmd, static_cast<uint8_t>(0xC1 ^ lo ^ cmd)};
    uint8_t check = 0;
    for (uint8_t b : payload) { out.push_back(b); check ^= b; }
    out.push_back(check);
    return out;
}

// PUTACKBLK: a three-byte acknowledgement with the block number.
Bytes ack(uint8_t type, uint32_t block)
{
    const auto lo = static_cast<uint8_t>(block), hi = static_cast<uint8_t>(block >> 8);
    return {0xC1, 3, 0, 0xCB, 0x09, type, lo, hi, static_cast<uint8_t>(type ^ lo ^ hi)};
}

Bytes summary(uint8_t errors) { return {0xC1, 1, 0, 0xD9, 0x19, errors, errors}; }
Bytes home() { return {0xC1, 0, 0, 0xD8, 0x19}; }

// The client's RLE sender (the same rule as the server's: a difference, or
// a zero followed by where the run ends).
Bytes dataPacket(const uint8_t* bytes, std::size_t size, uint32_t block)
{
    const auto lo = static_cast<uint8_t>(size), hi = static_cast<uint8_t>(size >> 8);
    Bytes out{0xC1, lo, hi, 0xD3, static_cast<uint8_t>(0xC1 ^ lo ^ hi ^ 0xD3),
              static_cast<uint8_t>(block), static_cast<uint8_t>(block >> 8)};
    uint8_t prev = 0;
    for (std::size_t base = 0; base < size; base += 256)
        for (std::size_t pos = 0; pos < 256;) {
            const uint8_t v = bytes[base + pos];
            const auto d = static_cast<uint8_t>(v - prev);
            prev = v;
            out.push_back(d);
            ++pos;
            if (d == 0) {
                while (pos < 256 && bytes[base + pos] == v) ++pos;
                out.push_back(static_cast<uint8_t>(pos));
            }
        }
    const uint16_t crc = crc16(bytes, size);
    out.push_back(static_cast<uint8_t>(crc));
    out.push_back(static_cast<uint8_t>(crc >> 8));
    return out;
}

// The server's data packet, decoded: block, bytes; false when malformed.
bool decodePacket(const Bytes& in, std::size_t& at, uint32_t& block, Bytes& bytes)
{
    if (in.size() < at + 7 || in[at] != 0xC1 || in[at + 3] != 0xD3) return false;
    if ((in[at] ^ in[at + 1] ^ in[at + 2] ^ in[at + 3]) != in[at + 4]) return false;
    const std::size_t size = in[at + 1] | (in[at + 2] << 8);
    block = in[at + 5] | (in[at + 6] << 8);
    std::size_t p = at + 7;
    bytes.clear();
    uint8_t prev = 0;
    for (std::size_t page = 0; page < size; page += 256)
        for (std::size_t pos = 0; pos < 256;) {
            if (p >= in.size()) return false;
            const uint8_t d = in[p++];
            if (d) { prev = static_cast<uint8_t>(prev + d); bytes.push_back(prev); ++pos; continue; }
            if (p >= in.size()) return false;
            const std::size_t end = in[p++] ? in[p - 1] : 256;
            while (pos < end) { bytes.push_back(prev); ++pos; }
        }
    if (p + 2 > in.size()) return false;
    const uint16_t crc = static_cast<uint16_t>(in[p] | (in[p + 1] << 8));
    at = p + 2;
    return crc == crc16(bytes.data(), bytes.size());
}

/// Until `what` holds, at most 30 s: a bound for a loaded machine.
template <typename What>
bool waitUntil(What what)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (!what()) {
        if (std::chrono::steady_clock::now() >= deadline) return what();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
}

// Feed, then collect what the server says until it has nothing left and no
// file work pending (the worker thread answers file requests).
Bytes talk(pom2::AdtEngine& e, const Bytes& in)
{
    e.feed(in.data(), in.size());
    Bytes out;
    CHECK(waitUntil([&] { e.take(out, 1 << 20, 0.0); return e.quiet(); }));
    e.take(out, 1 << 20, 0.0);
    return out;
}

Bytes slurp(const fs::path& p)
{
    std::ifstream f(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

void put(const fs::path& p, const Bytes& b)
{
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f.write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
}

Bytes pattern(std::size_t n, uint32_t seed)
{
    Bytes b(n);
    for (std::size_t i = 0; i < n; ++i) b[i] = static_cast<uint8_t>((i * 7 + seed + (i >> 9)) & 0xFF);
    for (std::size_t i = 0; i < n; i += 1024)    // runs, for the RLE
        std::fill_n(b.begin() + static_cast<std::ptrdiff_t>(i), std::min<std::size_t>(300, n - i), uint8_t(seed));
    return b;
}

// The file system's own idea of "the same name": `a` created, then looked up
// as `b`.
bool sameNameHere(const fs::path& dir, const std::string& a, const std::string& b)
{
    fs::create_directories(dir);
    put(dir / pom2::fsPath(a), Bytes{1});
    std::error_code ec;
    const bool same = fs::exists(dir / pom2::fsPath(b), ec);
    fs::remove(dir / pom2::fsPath(a), ec);
    return same;
}

// The ADTPro Server window's drop (copyDiskIntoAdtFolder): never over a file,
// never a removal. Until 2026-12-22 the window's copy_file failed on a name
// its ASCII-only look missed (another case of an accented letter, another
// Unicode normalisation) and then REMOVED the destination — the user's own
// disk, on this Mac's case-insensitive volume (bug hunt 2026-12-22).
void testFolderCopy(const fs::path& root)
{
    fs::remove_all(root);
    const fs::path folder = root / "disks", elsewhere = root / "elsewhere";
    fs::create_directories(folder);
    fs::create_directories(elsewhere);
    const Bytes mine = pattern(4096, 31), theirs = pattern(4096, 47);
    const auto slurpName = [](const fs::path& d, const std::string& n) { return slurp(d / pom2::fsPath(n)); };
    const auto copyIn = [&](const std::string& sourceName) {
        put(elsewhere / pom2::fsPath(sourceName), theirs);
        return pom2::copyDiskIntoAdtFolder(pom2::utf8(folder), pom2::utf8(elsewhere / pom2::fsPath(sourceName)),
                                           1u << 20);
    };

    // ASCII case: the look sees it, " (2)".
    put(folder / "game.dsk", mine);
    {
        const pom2::AdtFolderCopy c = copyIn("GAME.DSK");
        CHECK(c.result == pom2::AdtFolderCopy::Result::Copied && c.name == "GAME (2).DSK");
        CHECK(slurpName(folder, "game.dsk") == mine);
        CHECK(slurpName(folder, "GAME (2).DSK") == theirs);
    }
    // Another case of an accented letter: "été.dsk" there, "ÉTÉ.DSK" dropped.
    {
        const std::string there = "\xC3\xA9t\xC3\xA9.dsk", dropped = "\xC3\x89T\xC3\x89.DSK";
        const bool folds = sameNameHere(root / "probe1", there, dropped);
        put(folder / pom2::fsPath(there), mine);
        const pom2::AdtFolderCopy c = copyIn(dropped);
        CHECK(c.result == pom2::AdtFolderCopy::Result::Copied);
        CHECK(slurpName(folder, there) == mine);                  // never removed, never replaced
        CHECK(c.name == (folds ? std::string("\xC3\x89T\xC3\x89 (2).DSK") : dropped));
        CHECK(slurpName(folder, c.name) == theirs);
        if (!folds) std::puts("adt_engine: case-sensitive volume, the accented-case sub-case only checks no loss");
    }
    // Another Unicode normalisation: "Démo.dsk" there decomposed (NFD), the
    // dropped one composed (NFC).
    {
        const std::string there = "De\xCC\x81mo.dsk", dropped = "D\xC3\xA9mo.dsk";
        const bool folds = sameNameHere(root / "probe2", there, dropped);
        put(folder / pom2::fsPath(there), mine);
        const pom2::AdtFolderCopy c = copyIn(dropped);
        CHECK(c.result == pom2::AdtFolderCopy::Result::Copied);
        CHECK(slurpName(folder, there) == mine);
        CHECK(c.name == (folds ? std::string("D\xC3\xA9mo (2).dsk") : dropped));
        CHECK(slurpName(folder, c.name) == theirs);
        if (!folds) std::puts("adt_engine: normalisation-sensitive volume, the NFD sub-case only checks no loss");
    }
    // The refusals.
    CHECK(pom2::copyDiskIntoAdtFolder(pom2::utf8(folder), pom2::utf8(folder / "game.dsk"), 1u << 20).result ==
          pom2::AdtFolderCopy::Result::AlreadyThere);
    CHECK(pom2::copyDiskIntoAdtFolder(pom2::utf8(root / "none"), pom2::utf8(elsewhere / "GAME.DSK"), 1u << 20).result ==
          pom2::AdtFolderCopy::Result::NoFolder);
    CHECK(pom2::copyDiskIntoAdtFolder(pom2::utf8(folder), pom2::utf8(elsewhere / "GAME.DSK"), 100).result ==
          pom2::AdtFolderCopy::Result::Unreadable);
    fs::remove_all(root);
}

} // namespace

int main()
{
    const fs::path dir = pom2test::tempDir() / "pom2_adt_engine_test";
    fs::remove_all(dir);
    fs::create_directories(dir / "SUB");

    const Bytes dsk = pattern(143360, 3);                 // DOS order, as a .dsk is
    put(dir / "game.dsk", dsk);
    const Bytes vol = pattern(800 * 512, 9);
    put(dir / "BIG.PO", vol);
    put(dir / "vsd.po", pattern(280 * 512, 5));

    // Speediboot states a file's length in 16 bits: a longer file is not
    // taken (it went out whole under a length cut to 16 bits).
    {
        const fs::path boot = dir / "boot";
        fs::create_directories(boot);
        put(boot / "grub2.dmp", pattern(70000, 1));        // text: no such limit
        put(boot / "PDSpeed.raw", pattern(65535, 1));
        put(boot / "adtpro.raw", pattern(100, 1));
        put(boot / "BSpeed.raw", pattern(70000, 1));       // optional
        std::string why;
        const auto ok = pom2::loadAdtBootstrapFilesFrom(boot.string(), why);
        CHECK(ok && ok->prodos.size() == 65535 && ok->basic.empty());
        put(boot / "PDSpeed.raw", pattern(65536, 1));
        CHECK(!pom2::loadAdtBootstrapFilesFrom(boot.string(), why) && !why.empty());
        fs::remove_all(boot);                              // DIR lists this folder below
    }

    auto files = std::make_shared<pom2::AdtBootstrapFiles>();
    files->loader = "CALL -151\r\n300:A9 00\r\n301:60\r\n302:EA\r\n303:EA\r\n300G\r\n";
    files->prodos = Bytes(1000, 0x42);
    files->client = Bytes(700, 0x24);

    pom2::AdtEngine e;
    pom2::AdtEngine::Config cfg;
    cfg.folder = dir.string();
    cfg.volumes = {(dir / "vsd.po").string(), ""};
    cfg.bootstrap = files;
    std::string err;
    CHECK(e.open(cfg, err));

    // ── DIR: the first screen, as a 1 KB data packet, then the ACK ─────
    {
        Bytes out = talk(e, request(0xC4, "", {0}));
        std::size_t at = 0;
        uint32_t block = 99;
        Bytes text;
        CHECK(decodePacket(out, at, block, text));
        CHECK(block == 0 && text.size() == 1024);
        const std::string s(text.begin(), text.end());
        // The folder heads the screen ("DIRECTORY OF: " too when the path
        // fits in 66 columns, as ADTPro's server does), then 40 dashes.
        CHECK(s.find("pom2_adt_engine_test") != std::string::npos);
        CHECK(s.find(std::string(40, '-')) != std::string::npos);
        CHECK(s.find("BIG.PO\r") != std::string::npos && s.find("game.dsk\r") != std::string::npos);
        CHECK(s.find("SUB\r") != std::string::npos);
        // The listing ends in a zero, then "no more screens".
        const std::size_t end = s.find('\0');
        CHECK(end != std::string::npos && text[end + 1] == 0);
        CHECK(talk(e, ack(0x06, 2)).empty());
    }
    // ── Size, then get: a .dsk goes in ProDOS order, 16 blocks a packet,
    //    never past 40 before the client writes ─────────────────────────
    {
        Bytes out = talk(e, request(0xDA, "GAME.DSK"));   // any case finds game.dsk
        CHECK((out == Bytes{0x18, 0x01, 0x00}));               // 280 blocks, found
        out = talk(e, request(0xC7, "GAME.DSK", {16}));
        CHECK((out == Bytes{0x00}));
        Bytes got;
        uint32_t expect = 0;
        std::vector<uint32_t> sizes;
        out = talk(e, ack(0x06, 0));
        bool naked = false;
        while (!out.empty()) {
            std::size_t at = 0;
            uint32_t block = 0;
            Bytes bytes;
            CHECK(decodePacket(out, at, block, bytes));
            CHECK(block == expect);
            if (!naked && block == 16) {              // a NAK: the same packet again
                naked = true;
                Bytes again = talk(e, ack(0x15, 16));
                std::size_t a2 = 0;
                uint32_t b2 = 0;
                Bytes bytes2;
                CHECK(decodePacket(again, a2, b2, bytes2) && b2 == 16 && bytes2 == bytes);
            }
            sizes.push_back(static_cast<uint32_t>(bytes.size() / 512));
            got.insert(got.end(), bytes.begin(), bytes.end());
            expect += static_cast<uint32_t>(bytes.size() / 512);
            out = talk(e, ack(0x06, expect));
        }
        CHECK(got == pom2::diskbuild::dosOrderToProdosOrder(dsk));
        CHECK(sizes.size() >= 3 && sizes[0] == 16 && sizes[1] == 16 && sizes[2] == 8);
        CHECK(talk(e, summary(0)).empty());
        CHECK(e.status().transfers == 1);
    }
    // ── A send interrupted by a new command: its image and its bar go
    //    (bug hunt 2026-12-09: an 800 KB image stayed in memory and its bar
    //    on screen under "Waiting for the Apple II") ──────────────────────
    {
        CHECK(!talk(e, request(0xDA, "BIG.PO")).empty());
        CHECK((talk(e, request(0xC7, "BIG.PO", {16})) == Bytes{0x00}));
        CHECK(!talk(e, ack(0x06, 0)).empty());            // the first packet
        CHECK(e.status().total == 800 && e.status().unit == pom2::AdtEngine::Status::Unit::Blocks);
        Bytes listing = talk(e, request(0xC4, "", {0}));    // the client is reset: DIR
        CHECK(!listing.empty());
        CHECK(e.status().total == 0 && e.status().done == 0);
        CHECK(e.status().unit == pom2::AdtEngine::Status::Unit::None);
        CHECK(talk(e, ack(0x06, 2)).empty());
    }
    // ── Put: a 140 KB disk arrives in ProDOS order, saved as .dsk in DOS
    //    order; a packet already stored is ACKed again. A bad CRC gets no
    //    answer, nor does a packet cut short: the serial client sends it again
    //    after 1.99 s, whole; on a NAK it sends an envelope of length 0 and all
    //    of its memory ([C] adtpro.raw 2.1.0 $1F69, $2B8A) ───────────────
    {
        const Bytes original = pattern(143360, 77);
        const Bytes po = pom2::diskbuild::dosOrderToProdosOrder(original);
        Bytes out = talk(e, request(0xD0, "NEWDISK", {0x18, 0x01}));
        CHECK((out == Bytes{0x00}));
        for (uint32_t b = 0; b < 280; b += 20) {
            Bytes pkt = dataPacket(po.data() + b * 512, 20 * 512, b);
            if (b == 40) {
                Bytes bad = pkt;
                bad[bad.size() - 1] ^= 0xFF;
                CHECK(talk(e, bad).empty());
                CHECK(talk(e, Bytes(pkt.begin(), pkt.end() - 700)).empty());
                Bytes none;
                for (int i = 0; i < 199; ++i) e.take(none, 1 << 20, 0.01);
                CHECK(none.empty());
            }
            CHECK((talk(e, pkt) == Bytes{0x06}));
            if (b == 60) CHECK((talk(e, pkt) == Bytes{0x06}));   // a duplicate
            // A disk written slowly, or read badly: half a minute of silence
            // is not the end ([D] ADTPro's server tries three times 15 s).
            if (b == 80) { Bytes none; for (int i = 0; i < 31; ++i) e.take(none, 1 << 20, 1.0); CHECK(none.empty()); }
            // The last ACK was lost: the block comes again, and is answered.
            if (b == 260) CHECK((talk(e, pkt) == Bytes{0x06}));
        }
        talk(e, summary(0));
        CHECK(slurp(dir / "NEWDISK.dsk") == original);
    }
    // ── Batch: a numbered name, the first free one ─────────────────────
    {
        const Bytes small = pattern(10 * 512, 4);
        CHECK((talk(e, request(0xC2, "SET", {10, 0})) == Bytes{0x00}));
        CHECK((talk(e, dataPacket(small.data(), small.size(), 0)) == Bytes{0x06}));
        talk(e, summary(0));
        CHECK(slurp(dir / "SET0001.po") == small);
        CHECK((talk(e, request(0xC2, "SET", {10, 0})) == Bytes{0x00}));
        CHECK((talk(e, dataPacket(small.data(), small.size(), 0)) == Bytes{0x06}));
        talk(e, summary(0));
        CHECK(fs::exists(dir / "SET0002.po"));
        // Another server takes the number meanwhile: both disks are kept.
        CHECK((talk(e, request(0xC2, "SET", {10, 0})) == Bytes{0x00}));
        put(dir / "SET0003.po", Bytes(512, 0x77));
        CHECK((talk(e, dataPacket(small.data(), small.size(), 0)) == Bytes{0x06}));
        talk(e, summary(0));
        CHECK(slurp(dir / "SET0003.po") == Bytes(512, 0x77) && slurp(dir / "SET0004.po") == small);
    }
    // ── The sector order is the contents', as a drive reads them: the same
    //    ProDOS volume under two names is the same 280 blocks ────────────
    {
        Bytes volume(143360, 0);
        const uint8_t header[] = {0, 0, 3, 0, 0xF4, 'T', 'E', 'S', 'T'};
        std::copy(std::begin(header), std::end(header), volume.begin() + 0x400);
        for (std::size_t i = 0x2000; i < volume.size(); ++i) volume[i] = static_cast<uint8_t>(i >> 8);
        put(dir / "ORDER.po", volume);
        put(dir / "ORDER.dsk", volume);
        const auto first = [&](const char* name) {
            talk(e, request(0xC7, name, {20}));
            Bytes out = talk(e, ack(0x06, 0));
            std::size_t at = 0;
            uint32_t block = 0;
            Bytes bytes;
            CHECK(decodePacket(out, at, block, bytes));
            talk(e, home());
            return bytes;
        };
        const Bytes po = first("ORDER.po"), named = first("ORDER.dsk");
        CHECK(!po.empty() && po == named && std::equal(po.begin(), po.end(), volume.begin()));
    }
    // ── The fence: one path component, and CD never leaves the folder ──
    {
        CHECK((talk(e, request(0xD0, "../EVIL", {1, 0})) == Bytes{0x02}));
        CHECK((talk(e, request(0xDA, "../game.dsk")) == Bytes{0, 0, 0x02}));
        CHECK((talk(e, request(0xC3, "SUB")) == Bytes{0x00}));
        CHECK((talk(e, request(0xDA, "GAME.DSK")) == Bytes{0, 0, 0x02}));   // not in SUB
        CHECK((talk(e, request(0xC3, "..")) == Bytes{0x00}));
        CHECK((talk(e, request(0xC3, "..")) == Bytes{0x06}));               // above the folder
        CHECK((talk(e, request(0xC3, "/etc")) == Bytes{0x06}));             // absolute
        CHECK((talk(e, request(0xDA, "GAME.DSK")) == Bytes{0x18, 0x01, 0x00}));
        // The image a Size kept is not served from another folder.
        CHECK((talk(e, request(0xC3, "SUB")) == Bytes{0x00}));
        CHECK((talk(e, request(0xC7, "GAME.DSK", {16})) == Bytes{0x02}));
        CHECK((talk(e, request(0xC3, "..")) == Bytes{0x00}));
    }
    // ── VSDrive on the same line: a read of block 2 ───────────────────
    {
        const Bytes req{0xC5, 0x01, 0x02, 0x00, static_cast<uint8_t>(0xC5 ^ 0x01 ^ 0x02)};
        const Bytes out = talk(e, req);
        CHECK(out.size() == 5 + 512 + 1);
        const Bytes v = slurp(dir / "vsd.po");
        CHECK(out.size() == 518 && std::equal(out.begin() + 5, out.begin() + 517, v.begin() + 1024));
    }
    // ── Speediboot: the loader, line by line with its pauses, then the
    //    files the loader asks for ─────────────────────────────────────
    {
        CHECK(e.startLoader(err));
        CHECK(e.loaderSending());
        Bytes out;
        e.take(out, 1 << 20, 0.0);
        CHECK((out == Bytes{'C', 'A', 'L', 'L', ' ', '-', '1', '5', '1', 0x8D}));   // then a pause
        out.clear();
        e.take(out, 1 << 20, 0.4);
        CHECK(out.empty());
        e.take(out, 1 << 20, 0.2);
        CHECK(!out.empty() && out.back() == 0x8D);
        // What comes back while the loader types is no request: dropped, as
        // ADTPro's flushReceiveBuffer does ("ACAL" echoed, $C1 first).
        const Bytes echo{0xC1, 0xC3, 0xC1, 0xCC};
        e.feed(echo.data(), echo.size());
        const Bytes last{'3', '0', '0', 'G', 0x8D};
        for (int i = 0; i < 20 && !(out.size() >= last.size() &&
                                    std::equal(last.begin(), last.end(), out.end() - 5)); ++i)
            e.take(out, 1 << 20, 0.6);
        CHECK(out.size() >= last.size() && std::equal(last.begin(), last.end(), out.end() - 5));
        CHECK(e.loaderSending());          // its last line's pause is not over
        e.feed(echo.data(), echo.size());  // still dropped
        e.take(out, 1 << 20, 0.3);
        CHECK(!e.loaderSending());
        const Bytes f2{0xC1, 1, 0, 0xC6, static_cast<uint8_t>(0xC1 ^ 1 ^ 0xC6), 0xB2, 0xB2};
        out = talk(e, f2);
        CHECK(out.size() == 3 + 1000 && out[0] == 'P' && out[1] == 0xE8 && out[2] == 0x03 && out[3] == 0x42);
        const Bytes f6{0xC1, 1, 0, 0xC6, static_cast<uint8_t>(0xC1 ^ 1 ^ 0xC6), 0xB6, 0xB6};
        out = talk(e, f6);
        CHECK(out.size() == 3 + 700 && out[0] == 'A');
    }
    // ── A half envelope, then silence: the parser starts over ──────────
    {
        const Bytes half{0xC1, 0x05};
        e.feed(half.data(), half.size());
        Bytes out;
        e.take(out, 1 << 20, 0.01);        // the interval it arrived in
        const uint64_t before = e.status().dropped;
        e.take(out, 1 << 20, 3.0);
        CHECK(e.status().dropped == before + 1);
        CHECK((talk(e, request(0xDA, "BIG.PO")) == Bytes{0x20, 0x03, 0x00}));   // 800 blocks
    }
    // ── A half envelope that arrives while the host stands still for 3 s: that
    //    time was not its silence. The other half completes it. A call that
    //    tells no time leaves the interval open; real silence still counts ──
    for (const bool zeroFirst : {false, true}) {
        const Bytes whole = request(0xDA, "BIG.PO");
        const uint64_t before = e.status().dropped;
        e.feed(whole.data(), 7);
        Bytes out;
        if (zeroFirst) e.take(out, 1 << 20, 0.0);
        e.take(out, 1 << 20, 3.0);
        CHECK(e.status().dropped == before);
        CHECK((talk(e, Bytes(whole.begin() + 7, whole.end())) == Bytes{0x20, 0x03, 0x00}));
        e.feed(whole.data(), 7);
        e.take(out, 1 << 20, 3.0);
        e.take(out, 1 << 20, 0.6);
        CHECK(e.status().dropped == before);
        e.take(out, 1 << 20, 0.6);
        CHECK(e.status().dropped == before + 1);
    }
    // ── Get: an ACK is lost, so the client times out and NAKs with the block
    //    it wants NEXT. It stores what comes without looking at the number
    //    ([C] serproto.asm:379-410, 485-493 @ 3580637b): the old packet sent
    //    again went over the next blocks, and as the last one it did so
    //    under "complete". Each ACK in turn, the first one included. ──────
    {
        const Bytes small = pattern(280 * 512, 33);
        put(dir / "LOSTACK.PO", small);
        for (int lost = 0; lost <= 18; ++lost) {
            CHECK((talk(e, request(0xC7, "LOSTACK.PO", {16})) == Bytes{0x00}));
            Bytes disk;
            int acks = 0;
            auto answer = [&] {
                return talk(e, ack(acks++ == lost ? 0x15 : 0x06, static_cast<uint32_t>(disk.size() / 512)));
            };
            Bytes out = answer();
            while (disk.size() < small.size() && !out.empty()) {
                std::size_t at = 0;
                uint32_t block = 0;
                Bytes bytes;
                if (!decodePacket(out, at, block, bytes)) break;
                disk.insert(disk.end(), bytes.begin(), bytes.end());   // unchecked, as the client
                out = answer();
            }
            CHECK(disk == small);
            CHECK(out.empty());
        }
    }
    // ── Nibble: 35 tracks of 26 blocks; each packet ACKed, each track
    //    ACKed once analysed; a .nib of 35 x 6656 bytes ────────────────
    {
        // A track that repeats every 6 400 bytes: fields between gaps.
        Bytes rev;
        while (rev.size() < 6400) {
            for (int i = 0; i < 10; ++i) rev.push_back(0xFF);
            rev.push_back(0xD5); rev.push_back(0xAA); rev.push_back(0x96);
            for (int i = 0; i < 300 && rev.size() < 6400; ++i)
                rev.push_back(static_cast<uint8_t>(0x96 + ((rev.size() * 13) % 0x60)));
        }
        rev.resize(6400);
        Bytes capture;
        while (capture.size() < pom2::adt::kNibbleCaptureBytes) capture.insert(capture.end(), rev.begin(), rev.end());
        capture.resize(pom2::adt::kNibbleCaptureBytes);
        // Start the capture on a field, as the client does. One disk:
        // 'N' ($CE). A batch: 'M' ($CD), and each disk gets its number.
        // [C] the client's const.i CHR_N / CHR_M and serproto.asm
        // BATCHREQUEST; [D] CommsThread.dispatchCommand cases 206 and 205.
        // protocolwide.apt's table ($CD / $CC) is wrong, and this test
        // pinned it until 2026-12-08.
        auto sendNibbleDisk = [&](uint8_t command, const char* name) {
            CHECK((talk(e, request(command, name, {0, 0})) == Bytes{0x00}));
            for (int t = 0; t < 35; ++t) {
                for (uint32_t b = 0; b < 26; b += 2) {
                    const Bytes out = talk(e, dataPacket(capture.data() + b * 512, 1024, b));
                    if (b + 2 < 26) CHECK((out == Bytes{0x06}));
                    else CHECK(out.size() == 2 && out[0] == 0x06 && (out[1] == 0x06 || out[1] == 0x05));
                    if (b + 2 == 26 && out.size() == 2 && out[1] == 0x05) b = static_cast<uint32_t>(-2);   // read again
                }
            }
            talk(e, summary(0));
        };
        sendNibbleDisk(0xCE, "NIBCOPY");
        CHECK(slurp(dir / "NIBCOPY.nib").size() == 35 * 6656);
        CHECK(talk(e, request(0xCC, "NIBCOPY", {0, 0})).empty());   // no such command
        sendNibbleDisk(0xCD, "SET");
        sendNibbleDisk(0xCD, "SET");
        CHECK(slurp(dir / "SET0001.nib").size() == 35 * 6656);      // not one file twice
        CHECK(slurp(dir / "SET0002.nib").size() == 35 * 6656);
        CHECK(!fs::exists(dir / "SET.nib"));
    }
    // ── Nibble: the ACK of a track's LAST packet is lost, and the client
    //    sends that packet again while the server expects the next track. It
    //    was NAKed, and the fourth repeat cancelled the copy; sent 26 blocks
    //    at a time, the repeat was stored as the next track. [C] SENDBLKS,
    //    serproto.asm:423-444 and ethproto.asm:575-600 @ 3580637b. ───────
    {
        // One revolution per track, all different, read twice, from a field.
        const auto capture = [](uint32_t track, bool noise) {
            Bytes rev, out;
            uint32_t x = 0x1234567u + track * 7919u;
            const std::size_t length = noise ? pom2::adt::kNibbleCaptureBytes : 6400;
            while (rev.size() < length) {
                if (rev.size() % 400 >= 390) { rev.push_back(0xFF); continue; }
                x = x * 1103515245u + 12345u;
                rev.push_back(static_cast<uint8_t>(0x96 + ((x >> 16) % 0x60)));
            }
            while (out.size() < pom2::adt::kNibbleCaptureBytes) out.insert(out.end(), rev.begin(), rev.end());
            out.resize(pom2::adt::kNibbleCaptureBytes);
            return out;
        };
        const Bytes ok{0x06}, trackOk{0x06, 0x06}, again{0x06, 0x05};
        // `per` blocks a packet; `repeats` of each track's last packet. Track
        // 3 cannot be analysed: the server asks for it a second time.
        const auto copyDisk = [&](const char* name, uint32_t per, int repeats) {
            CHECK((talk(e, request(0xCE, name, {0, 0})) == Bytes{0x00}));
            for (uint32_t t = 0; t < 35; ++t) {
                const Bytes data = capture(t, t == 3);
                for (int pass = 0; pass < (t == 3 ? 2 : 1); ++pass) {
                    const Bytes& answer = t == 3 && pass == 0 ? again : trackOk;
                    Bytes last;
                    for (uint32_t b = 0; b < 26; b += per) {
                        last = dataPacket(data.data() + b * 512, std::size_t(per) * 512, b);
                        CHECK(talk(e, last) == (b + per < 26 ? ok : answer));
                    }
                    if (per == 26 && answer == again) continue;   // its repeat IS the second read
                    // Another packet under that number is no repeat: refused.
                    if (repeats && per < 26 && t == 5) {
                        const Bytes other = capture(6, false);
                        CHECK(talk(e, dataPacket(other.data() + (26 - per) * 512, std::size_t(per) * 512, 26 - per)).empty());
                    }
                    // Asked for again: the client that lost the ACK still
                    // waits for the ENQ. Accepted: the ACK alone.
                    for (int r = 0; r < repeats; ++r) CHECK(talk(e, last) == (answer == again ? again : ok));
                    CHECK(e.status().done == (t == 34 ? 0 : answer == again ? t : t + 1));
                }
            }
            talk(e, summary(0));
            return slurp(dir / (std::string(name) + ".nib"));
        };
        const Bytes clean = copyDisk("ACKKEPT", 2, 0);
        CHECK(clean.size() == 35 * 6656);
        CHECK(copyDisk("ACKLOST", 2, 6) == clean);
        CHECK(copyDisk("ACKLOST26", 26, 6) == clean);
        // The copy is over: a new command, and the packet is nobody's.
        CHECK(!talk(e, request(0xDA, "BIG.PO")).empty());
        const Bytes data = capture(34, false);
        CHECK(talk(e, dataPacket(data.data() + 24 * 512, 1024, 24)).empty());
    }
    // ── Nibble over Ethernet: the client reads one byte a datagram and takes
    //    the track's verdict from the same byte, so it goes on to the next
    //    track whatever the server asks ([C] GETREPLY2, ethproto.asm:81-102 @
    //    3580637b). One unreadable track lost the whole copy. ─────────────
    {
        pom2::AdtEngine udp;
        pom2::AdtEngine::Config c = cfg;
        c.volumes = {"", ""};
        c.datagrams = true;
        CHECK(udp.open(c, err));
        const auto capture = [](uint32_t track) {
            Bytes rev, out;
            uint32_t x = 99u + track * 7919u;
            const std::size_t length = track == 3 ? pom2::adt::kNibbleCaptureBytes : 6400;
            while (rev.size() < length) {
                if (rev.size() % 400 >= 390) { rev.push_back(0xFF); continue; }
                x = x * 1103515245u + 12345u;
                rev.push_back(static_cast<uint8_t>(0x96 + ((x >> 16) % 0x60)));
            }
            while (out.size() < pom2::adt::kNibbleCaptureBytes) out.insert(out.end(), rev.begin(), rev.end());
            out.resize(pom2::adt::kNibbleCaptureBytes);
            return out;
        };
        CHECK((talk(udp, request(0xCE, "UDPNIB", {0, 0})) == Bytes{0x00}));
        for (uint32_t t = 0; t < 35; ++t) {
            const Bytes data = capture(t);
            for (uint32_t b = 0; b < 26; b += 2) {
                const Bytes out = talk(udp, dataPacket(data.data() + b * 512, 1024, b));
                CHECK(!out.empty() && out[0] == 0x06);
            }
            CHECK(udp.status().done == (t == 34 ? 0 : t + 1));
        }
        talk(udp, summary(0));
        CHECK(slurp(dir / "UDPNIB.nib").size() == 35 * 6656);
        udp.close();
    }
    // ── A write-protected file of that name is refused at the request,
    //    as ADTPro's server does (it opens the output first), and keeps
    //    its notch and its bytes ──────────────────────────────────────────
    {
        const fs::path guarded = dir / "GUARDED.PO";
        { std::ofstream out(guarded, std::ios::binary); out << "keep me"; }
        std::error_code pe;
        fs::permissions(guarded, fs::perms::owner_write | fs::perms::group_write | fs::perms::others_write,
                        fs::perm_options::remove, pe);
        CHECK(!pe);
        CHECK((talk(e, request(0xD0, "GUARDED.PO", {0x20, 0x03})) == Bytes{0x02}));
        CHECK((slurp(guarded) == Bytes{'k', 'e', 'e', 'p', ' ', 'm', 'e'}));
        CHECK((fs::status(guarded).permissions() & fs::perms::owner_write) == fs::perms::none);
        fs::permissions(guarded, fs::perms::owner_write, fs::perm_options::add, pe);
        // The same request once the notch is off is accepted (and cancelled).
        CHECK((talk(e, request(0xD0, "GUARDED.PO", {0x20, 0x03})) == Bytes{0x00}));
        CHECK(talk(e, home()).empty());
        CHECK((slurp(guarded) == Bytes{'k', 'e', 'e', 'p', ' ', 'm', 'e'}));
    }
    // ── Home cancels a transfer in hand; a stray ACK is answered Home ──
    {
        CHECK((talk(e, request(0xD0, "ABORTED", {0x18, 0x01})) == Bytes{0x00}));
        CHECK(talk(e, home()).empty());
        CHECK(!fs::exists(dir / "ABORTED.dsk"));
        const Bytes out = talk(e, ack(0x06, 0));
        CHECK((out == Bytes{0xC1, 0, 0, 0xD8, 0x19}));
    }

    // ── A Put packet of an odd number of pages (768 bytes, CRC valid) is
    //    refused: stored, it shifted every later block by 256 bytes (bug hunt
    //    2026-12-17) ─────────────────────────────────────────────────────
    {
        const Bytes two = pattern(2 * 512, 21);
        CHECK((talk(e, request(0xD0, "ODDPAGES", {2, 0})) == Bytes{0x00}));
        CHECK((talk(e, dataPacket(two.data(), 768, 0)).empty()));
        CHECK(e.status().done == 0);
        CHECK((talk(e, dataPacket(two.data(), two.size(), 0)) == Bytes{0x06}));
        talk(e, summary(0));
        CHECK(slurp(dir / "ODDPAGES.po") == two);
    }

    // ── A Put whose file name is a FOLDER in the disk folder is refused at
    //    the request (0x02): it used to be accepted, every block ACKed, and
    //    the final rename fail (bug hunt 2026-12-22) ────────────────────
    {
        fs::create_directories(dir / "FOLDERDISK.po");
        CHECK((talk(e, request(0xD0, "FOLDERDISK", {0x20, 0x03})) == Bytes{0x02}));
        CHECK(fs::is_directory(dir / "FOLDERDISK.po"));
    }

    e.close();
    testFolderCopy(dir / "copy");

    // ── Stop while a VSDrive write is half in: the guest is never told a
    //    block was written that no one commits (bug hunt 2026-12-17: the
    //    tail fed after the worker's join was ACKed and queued on a dead
    //    worker, racing vs_.close()). The window is short, so many tries;
    //    run under TSan for the data race itself. ─────────────────────────
    for (int iter = 0; iter < 40; ++iter) {
        const fs::path image = dir / "race.po";
        put(image, Bytes(16 * 512, 0));
        pom2::AdtEngine r;
        pom2::AdtEngine::Config rc;
        rc.folder = dir.string();
        rc.volumes = {image.string(), ""};
        std::string rerr;
        CHECK(r.open(rc, rerr));
        const Bytes block = pattern(512, static_cast<uint32_t>(iter + 1));
        const Bytes head{0xC5, 0x02, 0x03, 0x00, static_cast<uint8_t>(0xC5 ^ 0x02 ^ 0x03)};
        uint8_t dataXor = 0;
        for (uint8_t b : block) dataXor ^= b;
        Bytes tail = block;
        tail.push_back(dataXor);
        r.feed(head.data(), head.size());
        Bytes out;
        std::thread closer([&r] { r.close(); });
        for (std::size_t i = 0; i < tail.size(); ++i) {
            r.feed(&tail[i], 1);
            r.take(out, 1 << 20, 0.0);
        }
        closer.join();
        r.take(out, 1 << 20, 0.0);
        if (out.size() == 5 && out[4] == dataXor) {
            const Bytes now = slurp(image);
            CHECK(now.size() == 16 * 512 && std::equal(block.begin(), block.end(), now.begin() + 3 * 512));
        } else {
            CHECK(out.empty());
        }
        // Once closed, nothing is taken in.
        r.feed(head.data(), head.size());
        Bytes after;
        r.take(after, 1 << 20, 0.0);
        CHECK(after.empty());
    }

    fs::remove_all(dir);
    if (g_fail) { std::fprintf(stderr, "adt_engine: %d failure(s)\n", g_fail); return 1; }
    std::puts("adt_engine: OK");
    return 0;
}
