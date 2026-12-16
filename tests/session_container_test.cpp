// POM2 — GPL-3.0-or-later
//
// session_container — the compressed session container (file version 8,
// docs/session-format.md § Wire layout): the version-7 records in one zlib
// stream (ZlibStream.h), framed and checksummed as before.
//
//   * a save is version 8 and smaller; it decodes to the same records, and a
//     second encode gives the same bytes (determinism);
//   * a version-7 file — what every POM2 wrote until 2026-11-30, made here
//     by the kept uncompressed writer (test-only) from the Disk II record in
//     its released form, the writable surface stored twice — still loads,
//     into the same machine, and re-saves in today's form;
//   * the optional HOSTPATH and DEBUGGER core sections are still found;
//   * a truncated or corrupted stream, a stated size over the 32 MiB budget,
//     a stated size the stream does not inflate to, bytes after the stream,
//     an unknown encoding and a newer version are refused — with a valid
//     CRC, so the inflater is what refuses — and a refused file leaves the
//     machine exactly as it was;
//   * the stream is plain zlib: ZlibStream inflates what it deflates for a
//     range of shapes, and refuses every truncation.
// It also prints the sizes and times it saw, before and after compression.

#include "DiskIICard.h"
#include "EmulationController.h"
#include "Memory.h"
#include "SessionArchive.h"
#include "SessionDebugger.h"
#include "SessionFiles.h"
#include "SessionMachine.h"
#include "SessionMedia.h"
#include "SessionSnapshot.h"
#include "SystemProfile.h"
#include "TestTempPath.h"
#include "ZlibStream.h"

#include <array>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

using namespace pom2;
namespace {
using Blob = std::vector<uint8_t>;

uint32_t crc32(const uint8_t* data, size_t n)
{
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; ++i) {
        crc ^= data[i];
        for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ ((crc & 1) ? 0xEDB88320u : 0);
    }
    return crc ^ 0xFFFFFFFFu;
}
uint32_t u32At(const Blob& b, size_t p)
{
    return uint32_t(b[p]) | uint32_t(b[p + 1]) << 8 | uint32_t(b[p + 2]) << 16 | uint32_t(b[p + 3]) << 24;
}
void putU32At(Blob& b, size_t p, uint32_t v)
{
    for (int i = 0; i < 4; ++i) b[p + size_t(i)] = uint8_t(v >> (8 * i));
}
// A file with the given version and payload, its length and CRC made right —
// so a refusal comes from what is INSIDE, never from the frame.
Blob reframe(uint32_t version, uint32_t machine, const Blob& payload)
{
    Blob out{'P','O','M','2','S','E','S','S', 0,0,0,0, 0,0,0,0, 0,0,0,0};
    putU32At(out, 8, version); putU32At(out, 12, machine); putU32At(out, 16, uint32_t(payload.size()));
    out.insert(out.end(), payload.begin(), payload.end());
    const uint32_t crc = crc32(out.data(), out.size());
    for (int i = 0; i < 4; ++i) out.push_back(uint8_t(crc >> (8 * i)));
    return out;
}
Blob payloadOf(const Blob& file) { return Blob(file.begin() + 20, file.end() - 4); }

struct Machine {
    std::unique_ptr<EmulationController> c;
    std::string disk = pom2test::tempPath("pom2-session-container.dsk");
    explicit Machine(uint32_t ramWorks = 1)
    {
        constexpr auto profile = SystemProfile::AppleIIePAL;
        const auto& cfg = profileConfig(profile);
        c = std::make_unique<EmulationController>(AudioDevice::OutputMode::Offline);
        c->setMachineId(snapshotMachineId(profile));
        c->setVideoStandard(cfg.videoStandard);
        Blob image(143360);
        for (size_t i = 0; i < image.size(); ++i) image[i] = uint8_t(i * 7 + (i >> 9));
        { std::ofstream f(disk, std::ios::binary); f.write(reinterpret_cast<const char*>(image.data()), std::streamsize(image.size())); }
        auto st = c->lockState();
        st.cpu().setCpuMode(cfg.defaultCpu);
        st.memory().setIIEMode(true);
        if (ramWorks > 1) st.memory().setRamWorksBanks(ramWorks);
        Memory::AppleIIRomImage rom;
        rom.path = "session_container synthetic firmware";
        rom.bytes.assign(0x4000, 0);
        for (size_t i = 0; i < rom.bytes.size(); ++i) rom.bytes[i] = uint8_t(i * 31 + (i >> 8));
        assert(st.memory().loadAppleIIRom(rom));
        auto card = std::make_unique<DiskIICard>(6);
        card->setCpu(&st.cpu());
        assert(card->insertDisk(disk));
        st.memory().slotBus().plug(6, std::move(card));
        for (uint16_t a = 0x0800; a < 0x6000; ++a) st.memory().writeRamUnchecked(a, uint8_t(a ^ (a >> 7)));
        st.cpu().setProgramCounter(0x0800);
    }
    ~Machine() { std::error_code ec; std::filesystem::remove(disk, ec); }
    SessionArchive capture()
    {
        SessionArchive s; std::string e;
        auto st = c->lockState();
        if (!captureSession(s, st.cpu(), st.memory(), c->machineId(), e)) { std::fprintf(stderr, "capture: %s\n", e.c_str()); assert(false); }
        return s;
    }
};

Blob encode(const SessionArchive& s, SessionContainer container = SessionContainer::Compressed)
{
    Blob bytes; std::string e;
    if (!encodeSessionArchive(s, bytes, e, container)) { std::fprintf(stderr, "encode: %s\n", e.c_str()); assert(false); }
    return bytes;
}

bool sameRecords(const SessionArchive& a, const SessionArchive& b)
{
    if (a.version != b.version || a.machineId != b.machineId || a.configuration != b.configuration ||
        a.core != b.core || a.cassette != b.cassette) return false;
    for (size_t i = 0; i < a.slots.size(); ++i)
        if (a.slots[i].kind != b.slots[i].kind || a.slots[i].identity != b.slots[i].identity ||
            a.slots[i].state != b.slots[i].state) return false;
    return true;
}

double ms(std::chrono::steady_clock::time_point from)
{
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
}

void roundTrip()
{
    std::puts("compressed round trip, determinism, legacy version 7");
    Machine m;
    const SessionArchive archive = m.capture();
    assert(archive.version == kSessionRecordVersion);
    // What a POM2 released before 2026-11-30 wrote: version 7, uncompressed,
    // and the Disk II record in its released form — the writable surface
    // twice (the runtime blob's copy and the media record).
    SessionArchive released = archive;
    {
        auto st = m.c->lockState();
        auto* disk = dynamic_cast<DiskIICard*>(st.memory().slotBus().peripheral(6));
        assert(disk);
        std::string why;
        released.slots[6].state.clear();
        assert(disk->appendSessionState(released.slots[6].state, why, /*compactSurfaces=*/false));
    }
    assert(released.slots[6].state.size() == archive.slots[6].state.size() + DiskImage::kMediaSnapshotBytes);
    const Blob v8 = encode(archive);
    const Blob v7 = encode(released, SessionContainer::Stored);
    assert(u32At(v8, 8) == kSessionFileVersion && u32At(v7, 8) == 7);
    assert(v8.size() < v7.size());
    std::printf("  //e + Disk II: %zu bytes as released, %zu now\n", v7.size(), v8.size());
    assert(encode(archive) == v8);                       // deterministic
    SessionArchive a, b; std::string e;
    assert(decodeSessionArchive(v8, a, e) && decodeSessionArchive(v7, b, e));
    assert(sameRecords(a, archive) && sameRecords(b, released));
    assert(encode(a) == v8);
    // The payload of a version-8 file is plain zlib over the records.
    const Blob stored = encode(archive, SessionContainer::Stored);
    const Blob body = payloadOf(v8);
    assert(body[0] == 1 && u32At(body, 1) == payloadOf(stored).size());
    Blob inflated;
    assert(zlibstream::decompress(body.data() + 5, body.size() - 5, u32At(body, 1), inflated, e));
    assert(inflated == payloadOf(stored));
    // Both load into a fresh machine of another profile and recapture alike:
    // the released file re-saves in today's form.
    for (const Blob* file : {&v7, &v8}) {
        SessionArchive decoded; assert(decodeSessionArchive(*file, decoded, e));
        auto target = std::make_unique<EmulationController>(AudioDevice::OutputMode::Offline);
        target->setMachineId(snapshotMachineId(SystemProfile::AppleIIPlus));
        if (!reconstructSession(*target, decoded, e)) { std::fprintf(stderr, "load: %s\n", e.c_str()); assert(false); }
        SessionArchive again; { auto st = target->lockState(); assert(captureSession(again, st.cpu(), st.memory(), target->machineId(), e)); }
        assert(encode(again) == v8);
    }
}

void optionalSections()
{
    std::puts("HOSTPATH and DEBUGGER ride the compressed core");
    Machine m;
    SessionArchive archive = m.capture();
    std::vector<SessionHostPath> paths{ {6, 0, m.disk} };
    std::vector<std::string> dropped;
    appendSessionHostPaths(archive.core, paths, &dropped);
    assert(dropped.empty());
    SessionDebuggerRecord dbg;
    SessionDebuggerRecord::Breakpoint bp;
    bp.at.addr = 0x0803; bp.at.bank.kind = DebugBank::Main;
    dbg.breakpoints.push_back(bp);
    dbg.ui.watchList = std::string("*:$0010/b,bad") + '\0' + "row,main:$0803/w";
    appendSessionDebugger(archive.core, dbg);
    const Blob file = encode(archive);
    SessionArchive decoded; std::string e;
    assert(decodeSessionArchive(file, decoded, e) && decoded.core == archive.core);
    std::vector<SessionHostPath> read;
    assert(readSessionHostPaths(decoded.core, read, e) && read.size() == 1 && read[0].slot == 6 && read[0].drive == 0);
    bool present = false; SessionDebuggerRecord back;
    assert(readSessionDebugger(decoded.core, present, back, e) && present && back.breakpoints.size() == 1 &&
           back.breakpoints[0].at.addr == 0x0803 && back.ui.watchList == "*:$0010/b,main:$0803/w");

    // A session from before the $E000 fold may hold lc1:$E000 AND lc2:$E000:
    // one cell since 2026-12-16 (lc0). The first entry is kept whole, the
    // second dropped — not merged in record order, which let an
    // unconditional second entry erase the first one's condition (bug hunt
    // 2026-12-16, pass 4).
    SessionArchive twice = m.capture();
    SessionDebuggerRecord both;
    SessionDebuggerRecord::Breakpoint first, second;
    first.at = {0xE000, {DebugBank::Language, 0, 1}};
    first.hasCondition = true;
    first.condition.value = 1; first.condition.mask = 0xFF;
    second.at = {0xE000, {DebugBank::Language, 0, 2}};
    both.breakpoints = {first, second};
    SessionDebuggerRecord::Watchpoint w1, w2;
    w1.at = {0xE000, {DebugBank::Language, 0, 2}}; w1.access = Debugger::Write;
    w2.at = {0xE000, {DebugBank::Language, 0, 1}}; w2.access = Debugger::Read;
    both.watchpoints = {w1, w2};
    appendSessionDebugger(twice.core, both);
    SessionDebuggerRecord merged;
    assert(readSessionDebugger(twice.core, present, merged, e) && present);
    assert(merged.breakpoints.size() == 1 && merged.breakpoints[0].hasCondition &&
           merged.breakpoints[0].at.bank.segment == 0);
    // The watches merge their modes: one per cell, the access a mask
    // (pass 9; pass 4 kept the first one's Write alone).
    assert(merged.watchpoints.size() == 1 && merged.watchpoints[0].access == Debugger::ReadWrite);
}

void uppercaseSessionSuffix()
{
    Machine m;
    const auto path = pom2test::tempPath("pom2-uppercase-session.POM2SESSION");
    std::string error;
    assert(saveSessionFile(*m.c, path, error));
    assert(loadSessionFile(*m.c, path, error));
    std::filesystem::remove(pom2::fsPath(path));
}

void refused()
{
    std::puts("malformed compressed sessions are refused, the machine untouched");
    Machine m;
    const SessionArchive archive = m.capture();
    const Blob good = encode(archive);
    const uint32_t machine = u32At(good, 12);
    const Blob body = payloadOf(good);
    const uint32_t inflated = u32At(body, 1);
    struct Case { const char* what; Blob file; };
    std::vector<Case> cases;
    { Blob b(body.begin(), body.end() - 9); cases.push_back({"a truncated stream", reframe(8, machine, b)}); }
    { Blob b = body; b[b.size() / 2] ^= 0x5A; cases.push_back({"a corrupted stream", reframe(8, machine, b)}); }
    { Blob b = body; b[b.size() - 1] ^= 0x01; cases.push_back({"a wrong Adler-32", reframe(8, machine, b)}); }
    { Blob b = body; putU32At(b, 1, uint32_t(kMaxSessionBytes - 24 + 1)); cases.push_back({"a stated size over the budget", reframe(8, machine, b)}); }
    { Blob b = body; putU32At(b, 1, 0xFFFFFFFFu); cases.push_back({"a stated size of 4 GiB", reframe(8, machine, b)}); }
    { Blob b = body; putU32At(b, 1, inflated + 1); cases.push_back({"a stated size the stream falls short of", reframe(8, machine, b)}); }
    { Blob b = body; putU32At(b, 1, inflated - 1); cases.push_back({"a stated size the stream runs past", reframe(8, machine, b)}); }
    { Blob b = body; b.push_back(0); cases.push_back({"a byte after the stream", reframe(8, machine, b)}); }
    { Blob b = body; b[0] = 2; cases.push_back({"an unknown encoding", reframe(8, machine, b)}); }
    { Blob b(body.begin(), body.begin() + 3); cases.push_back({"a payload shorter than its header", reframe(8, machine, b)}); }
    cases.push_back({"a newer version", reframe(9, machine, body)});
    cases.push_back({"the compressed payload labelled version 7", reframe(7, machine, body)});
    {
        // A stream that is valid zlib but inflates to records that are not.
        Blob junk(inflated, 0xA5), stream;
        assert(zlibstream::compress(junk.data(), junk.size(), stream));
        Blob b{1, 0, 0, 0, 0};
        putU32At(b, 1, inflated);
        b.insert(b.end(), stream.begin(), stream.end());
        cases.push_back({"valid zlib, invalid records", reframe(8, machine, b)});
    }
    { Blob b = good; b[30] ^= 1; cases.push_back({"a damaged file (CRC)", b}); }

    const std::string path = pom2test::tempPath("pom2-session-container.pom2session");
    const Blob before = encode(m.capture());
    for (const auto& c : cases) {
        SessionArchive decoded; std::string e;
        if (decodeSessionArchive(c.file, decoded, e)) { std::fprintf(stderr, "accepted: %s\n", c.what); assert(false); }
        assert(!e.empty());
        std::printf("  %-44s -> %s\n", c.what, e.c_str());
        { std::ofstream f(path, std::ios::binary); f.write(reinterpret_cast<const char*>(c.file.data()), std::streamsize(c.file.size())); }
        std::string loadError;
        assert(!loadSessionFile(*m.c, path, loadError) && !loadError.empty());
        assert(encode(m.capture()) == before);
    }
    std::error_code ec; std::filesystem::remove(path, ec);
}

void streams()
{
    std::puts("ZlibStream round trips and refusals");
    std::vector<Blob> inputs;
    inputs.push_back({});
    inputs.push_back({0x42});
    { Blob b(70000, 0); inputs.push_back(b); }                                  // one long run, past a stored block
    { Blob b(200000); uint32_t x = 1; for (auto& v : b) { x = x * 1103515245u + 12345u; v = uint8_t(x >> 16); } inputs.push_back(b); }
    { Blob b; for (int i = 0; i < 100000; ++i) b.push_back(uint8_t("ab"[i % 3 == 0] + (i % 7 == 0))); inputs.push_back(b); }
    { Blob b; for (int i = 0; i < 300000; ++i) b.push_back(uint8_t((i % 2) ? 0xFF : 0x00)); inputs.push_back(b); }   // the power-on fill
    for (const auto& in : inputs) {
        Blob z, z2, out; std::string e;
        assert(zlibstream::compress(in.data(), in.size(), z) && zlibstream::compress(in.data(), in.size(), z2) && z == z2);
        assert(z[0] == 0x78 && ((unsigned(z[0]) << 8 | z[1]) % 31) == 0);
        assert(zlibstream::decompress(z.data(), z.size(), in.size(), out, e) && out == in);
        for (size_t cut = 0; cut < z.size(); cut += 1 + z.size() / 61) {
            Blob t(z.begin(), z.begin() + std::ptrdiff_t(cut));
            assert(!zlibstream::decompress(t.data(), t.size(), in.size(), out, e) && out.empty());
        }
        if (!in.empty()) assert(!zlibstream::decompress(z.data(), z.size(), in.size() - 1, out, e));
        assert(!zlibstream::decompress(z.data(), z.size(), in.size() + 1, out, e));
    }
    // A repeated 256-byte alphabet fits the smallest declared window.
    // Inserting one separator moves the match just outside it.
    for (bool separator : {false, true}) {
        Blob alphabet(256);
        for (size_t i = 0; i < alphabet.size(); ++i) alphabet[i] = uint8_t(i);
        Blob in = alphabet;
        if (separator) in.push_back(0x55);
        in.insert(in.end(), alphabet.begin(), alphabet.end());
        Blob z, out;
        std::string error;
        assert(zlibstream::compress(in.data(), in.size(), z));
        assert(zlibstream::decompress(z.data(), z.size(), in.size(), out, error) && out == in);
        z[0] = 0x08; z[1] = 0x1D;  // 256-byte window, valid FCHECK
        assert(zlibstream::decompress(z.data(), z.size(), in.size(), out, error) == !separator);
        if (separator) assert(out.empty() && error.find("window") != std::string::npos);
        else assert(out == in);
    }
    // The zlib reference values: Adler-32 of "Wikipedia" (RFC 1950's example
    // is the algorithm; this is the classic worked value).
    const char* w = "Wikipedia";
    assert(zlibstream::adler32(reinterpret_cast<const uint8_t*>(w), 9) == 0x11E60398u);
    // A preset dictionary (FDICT) is refused: 78 BB = 0x78BB, FDICT set.
    const Blob dict{0x78, 0xBB, 0, 0, 0, 0, 0, 0, 0, 0};
    Blob out; std::string e;
    assert(!zlibstream::decompress(dict.data(), dict.size(), 0, out, e));
}

void sizes()
{
    std::puts("sizes and times");
    for (uint32_t banks : {1u, 16u, 128u}) {
        Machine m(banks);
        const SessionArchive archive = m.capture();
        auto t0 = std::chrono::steady_clock::now();
        const Blob v7 = encode(archive, SessionContainer::Stored);
        const double stored = ms(t0);
        t0 = std::chrono::steady_clock::now();
        const Blob v8 = encode(archive);
        const double compressed = ms(t0);
        SessionArchive back; std::string e;
        t0 = std::chrono::steady_clock::now();
        assert(decodeSessionArchive(v8, back, e));
        const double decoded = ms(t0);
        assert(sameRecords(back, archive));
        std::printf("  RamWorks %4u KB: %9zu -> %8zu bytes; encode %.1f ms stored, %.1f ms compressed; decode %.1f ms\n",
                    banks * 64, v7.size(), v8.size(), stored, compressed, decoded);
        assert(v8.size() < v7.size());
    }
}
}  // namespace

int main()
{
    streams();
    roundTrip();
    optionalSections();
    uppercaseSessionSuffix();
    refused();
    sizes();
    std::puts("session_container: ok");
    return 0;
}
