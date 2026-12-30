// POM2 — GPL-3.0-or-later
#include "SessionArchive.h"
#include "SessionFiles.h"
#include "SessionMedia.h"
#include "SessionMachine.h"
#include "SessionIO.h"
#include "SessionSnapshot.h"
#include "DiskIICard.h"
#include "ClockCard.h"
#include "EmulationController.h"
#include "Mockingboard.h"
#include "SnesMaxCard.h"
#include "SlinkyCard.h"
#include "PremiumSoftCard.h"
#include "SnapshotIO.h"
#include "SystemProfile.h"
#include "TestTempPath.h"
#include "ByteIO.h"

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace {
using Blob = std::vector<uint8_t>;
using pom2::SessionArchive;
struct Unsupported final : SlotPeripheral {
    std::string_view name() const override { return "unsupported session card"; }
};
struct Fixture {
    EmulationController ctrl;
    DiskIICard* disk = nullptr;
    MockingboardCard* mb = nullptr;
    pom2::SnesMaxCard* pad = nullptr;
    std::string source = pom2test::tempPath("pom2-session-source.dsk");
    std::string bundle = pom2test::tempPath("pom2-roundtrip.pom2session");
    std::string error;
    explicit Fixture(MockingboardCard::Variant variant = MockingboardCard::Variant::SoundII,
                     bool bitLss = false)
    {
        Blob bytes(DiskImage::kBytesPerImage);
        for (size_t i = 0; i < bytes.size(); ++i) bytes[i] = uint8_t(i * 13 + i / 256);
        { std::ofstream f(source, std::ios::binary); f.write(reinterpret_cast<const char*>(bytes.data()), bytes.size()); assert(f.good()); }
        auto card = std::make_unique<DiskIICard>(6);
        if (bitLss) {
            const auto prom = std::filesystem::path(__FILE__).parent_path().parent_path() /
                              "roms" / "diskii_p6.rom";
            assert(card->loadLssRom(prom.string()));
        }
        assert(card->insertDisk(source));
        card->driveImage(0).setHostWriteProtected(true);
        card->setIwmHost(false);
        disk = card.get();
        auto sound = std::make_unique<MockingboardCard>(4, variant);
        mb = sound.get();
        auto controller = std::make_unique<pom2::SnesMaxCard>(5);
        pad = controller.get();
        ctrl.setMachineId(pom2::snapshotMachineId(pom2::SystemProfile::AppleIIe));
        auto state = ctrl.lockState();
        state.memory().setIIEMode(true);
        state.memory().slotBus().plug(4, std::move(sound));
        state.memory().slotBus().plug(5, std::move(controller));
        state.memory().slotBus().plug(6, std::move(card));
        state.memory().setCycleCounter(5000);
        mb->setCpu(&state.cpu());
        disk->setCpu(&state.cpu());
        disk->setIWM(&ctrl.iwm());
        state.cpu().setProgramCounter(0x2000);
        state.memory().writeRamUnchecked(0x2000, 0xE8); // INX
        state.memory().writeRamUnchecked(0x2001, 0x4C); // JMP $2000
        state.memory().writeRamUnchecked(0x2002, 0x00);
        state.memory().writeRamUnchecked(0x2003, 0x20);
        mb->slotRomWrite(0x44, 0x34); // VIA timer + SSI register alias
        mb->slotRomWrite(0x45, 0x12);
        pad->setButtons(0, pom2::SnesMaxCard::A | pom2::SnesMaxCard::B);
        pad->deviceSelectWrite(0, 0);
        pad->advanceCycles(7);
        disk->deviceSelectRead(9); // motor on, non-default read state
        disk->advanceCycles(1000);
    }
    ~Fixture() {
        std::error_code ec;
        std::filesystem::remove(source, ec);
        std::filesystem::remove(bundle, ec);
    }
    SessionArchive capture()
    {
        SessionArchive out;
        auto state = ctrl.lockState();
        const bool ok = pom2::captureSession(out, state.cpu(), state.memory(), ctrl.machineId(), error);
        if (!ok) std::fprintf(stderr, "capture: %s\n", error.c_str());
        assert(ok);
        return out;
    }
    Blob encoded()
    {
        Blob bytes;
        assert(pom2::encodeSessionArchive(capture(), bytes, error));
        return bytes;
    }

};

void roundtrip(MockingboardCard::Variant variant, bool bitLss)
{
    auto fixture = std::make_unique<Fixture>(variant, bitLss);
    auto& f = *fixture;
    {
        auto state = f.ctrl.lockState();
        f.mb->setCpu(nullptr);  // advance the card independently of the CPU
        f.mb->slotRomWrite(0x0B, 0x10);
        f.mb->slotRomWrite(0x08, 0x14);
        f.mb->slotRomWrite(0x09, 1);
        f.mb->advanceCycles(22); // T2L rolled over, reload due next cycle
        assert(f.mb->peekViaRegister(0, 8) == 0xFF && f.mb->peekViaRegister(0, 9) == 0);
        f.mb->setCpu(&state.cpu());
    }
    const Blob original = f.encoded();
    assert(pom2::saveSessionFile(f.ctrl, f.bundle, f.error));
    auto diskTrace = [&]() {
        Blob trace;
        auto state = f.ctrl.lockState();
        for (int i = 0; i < 512; ++i) {
            f.disk->advanceCycles(32);
            trace.push_back(f.disk->deviceSelectRead(0xC));
        }
        return trace;
    };
    const Blob expectedTrace = diskTrace();
    {
        auto state = f.ctrl.lockState();
        state.cpu().setProgramCounter(0x3333);
        state.memory().writeRamUnchecked(0x2000, 0xEA);
        f.mb->onPowerCycle();
        f.pad->onPowerCycle();
        assert(f.disk->ejectDisk());
    }
    assert(std::filesystem::remove(f.source)); // bundle must not need it
    if (!pom2::loadSessionFile(f.ctrl, f.bundle, f.error)) {
        std::fprintf(stderr, "load: %s\n", f.error.c_str()); assert(false);
    }
    assert(f.encoded() == original);
    assert(diskTrace() == expectedTrace);
    {
        auto state = f.ctrl.lockState();
        f.mb->setCpu(nullptr);
        f.mb->advanceCycles(1);
        assert(f.mb->peekViaRegister(0, 8) == 0x14);
        f.mb->setCpu(&state.cpu());
        assert(f.disk->isDiskLoaded());
        assert(f.disk->driveImage(0).isFileWriteProtected());
        assert(f.disk->getDiskPath() == "(session disk)");
        const uint8_t first = f.disk->driveImage(0).nibbleAt(0, 0);
        f.disk->driveImage(0).writeNibbleAt(0, 0, first ^ 1);
        assert(f.disk->driveImage(0).nibbleAt(0, 0) == first);
        const auto oldX = state.cpu().getXRegister();
        state.cpu().run(20);
        assert(state.cpu().getXRegister() != oldX); // execution resumes in restored RAM
    }
    // Strictly different magic: loading as a CPU-only snapshot cannot
    // accidentally report success while dropping cards and embedded media.
    pom2::SnapshotReader oldReader(original.data(), original.size());
    assert(!oldReader.good());
}

void malformed()
{
    auto fixture = std::make_unique<Fixture>();
    auto& f = *fixture;
    const SessionArchive good = f.capture();
    auto legacy = good; legacy.version = 1;
    Blob oldBytes; SessionArchive oldArchive;
    assert(pom2::encodeSessionArchive(legacy, oldBytes, f.error));
    assert(pom2::decodeSessionArchive(oldBytes, oldArchive, f.error));
    assert(oldArchive.version == 1);
    { auto state = f.ctrl.lockState();
      assert(pom2::restoreSession(oldArchive, state.cpu(), state.memory(), f.ctrl.machineId(), f.error)); }
    legacy.version = 2;
    assert(pom2::encodeSessionArchive(legacy, oldBytes, f.error));
    assert(pom2::decodeSessionArchive(oldBytes, oldArchive, f.error));
    assert(oldArchive.version == 2);
    { auto state = f.ctrl.lockState();
      assert(pom2::restoreSession(oldArchive, state.cpu(), state.memory(), f.ctrl.machineId(), f.error)); }

    Blob bytes;
    assert(pom2::encodeSessionArchive(good, bytes, f.error));
    SessionArchive parsed;
    assert(pom2::decodeSessionArchive(bytes, parsed, f.error));
    for (size_t pos : {size_t(0), size_t(8), size_t(12), size_t(16), size_t(20), bytes.size() - 5}) {
        Blob bad = bytes; bad[pos] ^= 1;
        assert(!pom2::decodeSessionArchive(bad, parsed, f.error));
    }
    for (size_t n : {size_t(0), size_t(23), bytes.size() - 1}) {
        Blob bad(bytes.begin(), bytes.begin() + n);
        assert(!pom2::decodeSessionArchive(bad, parsed, f.error));
    }
    auto reject = [&](SessionArchive bad) {
        auto state = f.ctrl.lockState();
        state.memory().memWrite(0xC050, 0);
        state.memory().beginVideoEventFrame();
        state.memory().memWrite(0xC051, 0);
        state.memory().memWrite(0xC050, 0);
        SessionArchive before;
        assert(pom2::captureSession(before, state.cpu(), state.memory(), f.ctrl.machineId(), f.error));
        assert(!pom2::restoreSession(bad, state.cpu(), state.memory(), f.ctrl.machineId(), f.error));
        SessionArchive after;
        assert(pom2::captureSession(after, state.cpu(), state.memory(), f.ctrl.machineId(), f.error));
        Blob a, b;
        assert(pom2::encodeSessionArchive(before, a, f.error));
        assert(pom2::encodeSessionArchive(after, b, f.error));
        assert(a == b);
        assert(state.memory().takeVideoEvents().size() == 2);
    };
    auto bad = good; bad.machineId ^= 1; reject(bad);
    bad = good; bad.configuration[2] ^= 1; reject(bad);
    bad = good; bad.slots[6].identity[2] ^= 1; reject(bad);
    bad = good; bad.slots[6].state.pop_back(); reject(bad);
    bad = good;
    // Canonical but impossible clocks must not reach an active sequencer.
    for (size_t i = 0; i < 8; ++i) bad.slots[6].state[4 + 59 + i] = 0xFF;
    reject(bad);
    bad = good; bad.slots[4].state[0] ^= 1; reject(bad);
    bad = good;
    for (size_t i = 0; i < 4; ++i) bad.slots[4].state[6 + 9 + i] = 0xFF;
    reject(bad);
    bad = good; bad.slots[5].state[0] ^= 1; reject(bad);
    bad = good; bad.core.pop_back(); reject(bad);
    bad = good; bad.slots[1].kind = SessionArchive::Card::SnesMax; reject(bad);
    // No file writes when the suffix is wrong, and failures leave the
    // previous session file intact rather than partially replacing it.
    assert(pom2::saveSessionFile(f.ctrl, f.bundle, f.error));
    assert(!pom2::saveSessionFile(f.ctrl, f.source, f.error));
    { auto state = f.ctrl.lockState(); state.memory().slotBus().plug(1, std::make_unique<Unsupported>()); }
    assert(!pom2::saveSessionFile(f.ctrl, f.bundle, f.error));
    { auto state = f.ctrl.lockState(); state.memory().slotBus().unplug(1); }
    assert(pom2::loadSessionFile(f.ctrl, f.bundle, f.error));
    { auto state = f.ctrl.lockState(); f.disk->driveImage(0).setHostWriteProtected(false); }
    // Embedded media have a physical header lock that the host notch cannot clear.
    assert(pom2::saveSessionFile(f.ctrl, f.bundle, f.error));
    { auto state = f.ctrl.lockState(); f.ctrl.cassette().armRecording(); }
    assert(pom2::saveSessionFile(f.ctrl, f.bundle, f.error));
}

void writableRefusal()
{
    auto fixture = std::make_unique<Fixture>();
    auto& f = *fixture;
    const auto saved = f.capture();
    auto state = f.ctrl.lockState();
    f.disk->driveImage(0).setHostWriteProtected(false);
    SessionArchive out;
    assert(pom2::captureSession(out, state.cpu(), state.memory(), f.ctrl.machineId(), f.error));
    // A dirty outgoing disk must not disappear when loading an older session.
    const uint8_t old = f.disk->driveImage(0).nibbleAt(0, 0);
    f.disk->driveImage(0).writeNibbleAt(0, 0, old ^ 1);
    assert(f.disk->driveImage(0).hasUnsavedChanges());
    const auto pc = state.cpu().getProgramCounter();
    assert(!pom2::restoreSession(saved, state.cpu(), state.memory(), f.ctrl.machineId(), f.error));
    assert(state.cpu().getProgramCounter() == pc);
    assert(f.disk->driveImage(0).nibbleAt(0, 0) == uint8_t(old ^ 1));
    f.disk->setWriteBackEnabled(false); // fixture changes must never reach its source
}

void slinkySessions()
{
    auto fixture = std::make_unique<Fixture>();
    auto& f = *fixture;
    Blob rom(pom2::SlinkyCard::kRomBytes, 0xA5);
    auto card = std::make_unique<pom2::SlinkyCard>(2);
    assert(card->loadRom(rom));
    auto* slinky = card.get();
    {
        auto state = f.ctrl.lockState();
        state.memory().slotBus().plug(2, std::move(card));
        slinky->deviceSelectWrite(0, 0x34);
        slinky->deviceSelectWrite(1, 0x12);
        slinky->deviceSelectWrite(2, 0x07);
        slinky->deviceSelectWrite(3, 0x5A);
        slinky->deviceSelectWrite(0, 0x34); // reload the saved pointer
    }
    const auto saved = f.capture();
    assert(saved.version == 7);
    assert(saved.slots[2].kind == SessionArchive::Card::Slinky);
    assert(saved.slots[2].identity == rom);
    Blob encoded;
    SessionArchive decoded;
    assert(pom2::encodeSessionArchive(saved, encoded, f.error));
    assert(pom2::decodeSessionArchive(encoded, decoded, f.error));
    {
        auto state = f.ctrl.lockState();
        state.cpu().setProgramCounter(0x3333);
        slinky->deviceSelectWrite(3, 0x11);
        assert(slinky->ramAt(0x71234) == 0x11);
        assert(pom2::restoreSession(decoded, state.cpu(), state.memory(), f.ctrl.machineId(), f.error));
        assert(state.cpu().getProgramCounter() == 0x2000);
        assert(slinky->ramAt(0x71234) == 0x5A);
        assert(slinky->livePointer() == 0x71234);

        // A malformed sparse page record must be rejected before core/RAM
        // changes. The outer archive remains well-formed and checksummed.
        auto corrupt = decoded;
        corrupt.slots[2].state.push_back(0);
        const auto pc = state.cpu().getProgramCounter();
        assert(!pom2::restoreSession(corrupt, state.cpu(), state.memory(), f.ctrl.machineId(), f.error));
        assert(state.cpu().getProgramCounter() == pc);
        assert(slinky->ramAt(0x71234) == 0x5A);

        rom[0] ^= 1;
        assert(slinky->loadRom(rom));
        assert(!pom2::restoreSession(decoded, state.cpu(), state.memory(), f.ctrl.machineId(), f.error));
        assert(state.cpu().getProgramCounter() == pc);
        rom[0] ^= 1;
        assert(slinky->loadRom(rom));
    }
    // Older formats retain their exact card-kind vocabulary.
    auto legacy = saved;
    legacy.version = 2;
    assert(!pom2::encodeSessionArchive(legacy, encoded, f.error));
    { auto state = f.ctrl.lockState();
      assert(!pom2::restoreSession(legacy, state.cpu(), state.memory(), f.ctrl.machineId(), f.error)); }

    // A populated 1 MB card exceeds v1's 1 MB per-card record limit once
    // sparse page indices are included. V3 must carry the whole RAM disk.
    {
        auto state = f.ctrl.lockState();
        for (uint32_t page = 0; page < 4096; ++page) {
            const uint32_t address = page * 256;
            slinky->deviceSelectWrite(0, uint8_t(address));
            slinky->deviceSelectWrite(1, uint8_t(address >> 8));
            slinky->deviceSelectWrite(2, uint8_t(address >> 16));
            slinky->deviceSelectWrite(3, uint8_t(page % 254));
        }
    }
    const auto full = f.capture();
    assert(full.slots[2].state.size() > 1024u * 1024u);
    assert(pom2::encodeSessionArchive(full, encoded, f.error));
    assert(pom2::decodeSessionArchive(encoded, decoded, f.error));
    { auto state = f.ctrl.lockState();
      assert(pom2::restoreSession(decoded, state.cpu(), state.memory(), f.ctrl.machineId(), f.error));
      assert(slinky->ramAt(0xFFF00) == 31); }
}

void clockSessions()
{
    auto fixture = std::make_unique<Fixture>();
    auto& f = *fixture;
    auto card = std::make_unique<ClockCard>(1);
    auto* clock = card.get();
    Blob expected;
    {
        auto state = f.ctrl.lockState();
        clock->setCpuClock(pom2VideoTiming(state.memory().videoStandard()).cpuClockHz);
        state.memory().slotBus().plug(1, std::move(card));
        clock->deviceSelectRead(0);        // STA $C080,Y's dummy read: re-arm
        clock->deviceSelectWrite(0, 0x20); // TP 64 Hz, STB low
        clock->deviceSelectWrite(0, 0x24); // latch timer
        clock->deviceSelectWrite(0, 0x40); // enable IRQ
        clock->advanceCycles(18000);
        assert(clock->tpRateHz() == 64 && clock->slotIrqAsserted());
        clock->appendSnapshotState(expected);
    }
    const auto saved = f.capture();
    assert(saved.slots[1].kind == SessionArchive::Card::Clock);
    assert(saved.slots[1].state == expected);
    assert(saved.slots[1].identity.size() == (clock->takesC800() ? 2305u : 257u));
    Blob encoded;
    SessionArchive decoded;
    assert(pom2::encodeSessionArchive(saved, encoded, f.error));
    assert(pom2::decodeSessionArchive(encoded, decoded, f.error));
    {
        auto state = f.ctrl.lockState();
        clock->onReset();
        state.cpu().setProgramCounter(0x3333);
        assert(!clock->slotIrqAsserted());
        assert(pom2::restoreSession(decoded, state.cpu(), state.memory(), f.ctrl.machineId(), f.error));
        Blob restored;
        clock->appendSnapshotState(restored);
        assert(restored == expected && clock->slotIrqAsserted());
        assert(state.cpu().getProgramCounter() == 0x2000);

        auto reject = [&](SessionArchive bad) {
            const auto pc = state.cpu().getProgramCounter();
            Blob before, after;
            clock->appendSnapshotState(before);
            assert(!pom2::restoreSession(bad, state.cpu(), state.memory(), f.ctrl.machineId(), f.error));
            clock->appendSnapshotState(after);
            assert(before == after && state.cpu().getProgramCounter() == pc);
        };
        auto bad = saved; bad.slots[1].identity[1] ^= 1; reject(bad);
        bad = saved; bad.slots[1].state[21] = 0x01; reject(bad); // impossible TP rate
        bad = saved;
        for (int i = 0; i < 8; ++i) bad.slots[1].state[13 + i] = 0x7F;
        reject(bad); // absurd time offset
        bad = saved; bad.slots[1].state[25] ^= 1; reject(bad); // timer/clock mismatch
        bad = saved; bad.slots[1].state[35] = 3; reject(bad); // no such request state
        clock->deviceSelectRead(8);        // held clear
        Blob held, back;
        clock->appendSnapshotState(held);
        assert(held.size() == expected.size() && held[35] == 2);
        auto good = saved; good.slots[1].state = held;
        clock->onReset(); clock->deviceSelectRead(0);
        assert(pom2::restoreSession(good, state.cpu(), state.memory(), f.ctrl.machineId(), f.error));
        clock->appendSnapshotState(back);
        assert(back == held);
    }
}

// Small synthetic tracks, including distinct quarter-tracks and raw FLUX
// deltas. No downloaded/protected software is needed for this regression.
Blob sessionWoz(bool v2, bool flux, uint8_t timing)
{
    Blob out{'W','O','Z',uint8_t(v2 ? '2' : '1'),0xFF,0x0A,0x0D,0x0A,0,0,0,0};
    auto chunk = [&](const char* id, const Blob& data) {
        out.insert(out.end(), id, id + 4);
        pom2::byteio::putU32(out, uint32_t(data.size()));
        out.insert(out.end(), data.begin(), data.end());
    };
    Blob info(60, 0); info[0] = flux ? 3 : (v2 ? 2 : 1);
    info[1] = 1; info[2] = 1; info[39] = timing;
    if (flux) { info[46] = 5; info[48] = 1; }
    chunk("INFO", info);
    Blob map(160, 0xFF);
    map[0] = 0; map[1] = 1; map[2] = 0; map[4] = 1; map[159] = 1;
    chunk("TMAP", map);
    Blob tracks(v2 ? 2304 : 2 * 6656, 0);
    for (size_t i = 0; i < 2; ++i) {
        const uint32_t bits = 1003 + uint32_t(i) * 28;
        const size_t offset = v2 ? 1280 + i * 512 : i * 6656;
        for (size_t b = 0; b < 160; ++b) tracks[offset + b] = uint8_t(0xD5 ^ (b * 17 + i * 39));
        if (v2) {
            tracks[i * 8] = uint8_t(3 + i); tracks[i * 8 + 2] = 1;
            for (int b = 0; b < 4; ++b) tracks[i * 8 + 4 + b] = uint8_t(bits >> (8 * b));
        } else {
            tracks[offset + 6646] = 160;
            tracks[offset + 6648] = uint8_t(bits);
            tracks[offset + 6649] = uint8_t(bits >> 8);
        }
    }
    if (flux) {
        const Blob deltas{31,17,255,255,9,32,10,6};
        for (size_t i = 0; i < deltas.size(); ++i) tracks[1792 + i] = deltas[i];
        tracks[12] = uint8_t(deltas.size()); tracks[13] = 0;
    }
    chunk("TRKS", tracks);
    if (flux) {
        assert(out.size() == 2560);
        Blob indices(160, 0xFF); indices[1] = indices[4] = indices[159] = 1;
        chunk("FLUX", indices);
    }
    // A legal opaque chunk exercises the v2 card limit beyond v1's 1 MiB.
    if (v2) chunk("META", Blob(1100 * 1024, 'x'));
    return out;
}

void wozSessions()
{
    for (int mode = 0; mode < 4; ++mode) {
        auto fixture = std::make_unique<Fixture>();
        auto& f = *fixture;
        const std::string path = pom2test::tempPath("pom2-session-source.woz");
        Blob raw = sessionWoz(mode != 0, mode == 2, mode == 1 ? 40 : 28);
        if (mode == 3) raw[22] = 0; // protection supplied by the host notch
        { std::ofstream file(path, std::ios::binary); file.write(reinterpret_cast<const char*>(raw.data()), raw.size()); assert(file.good()); }
        {
            auto state = f.ctrl.lockState();
            assert(f.disk->insertDisk(path));
            assert(f.disk->insertDisk(1, path)); // both drives embedded
            if (mode == 3) {
                f.disk->driveImage(0).setHostWriteProtected(true);
                f.disk->driveImage(1).setHostWriteProtected(true);
            }
            f.disk->deviceSelectRead(9); f.disk->advanceCycles(1000);
            f.disk->deviceSelectRead(0xC);
        }
        const auto original = f.capture();
        assert(original.version == 7);
        auto previous = original; previous.version = 2;
        Blob previousBytes;
        SessionArchive previousDecoded;
        assert(pom2::encodeSessionArchive(previous, previousBytes, f.error));
        assert(pom2::decodeSessionArchive(previousBytes, previousDecoded, f.error));
        { auto state = f.ctrl.lockState();
          assert(pom2::restoreSession(previousDecoded, state.cpu(), state.memory(), f.ctrl.machineId(), f.error)); }
        assert(pom2::saveSessionFile(f.ctrl, f.bundle, f.error));
        auto trace = [&] {
            Blob result;
            for (int i = 0; i < 256; ++i) {
                f.disk->advanceCycles(7);
                result.push_back(f.disk->deviceSelectRead(0xC));
            }
            return result;
        };
        Blob expected;
        auto reference = std::make_unique<DiskImage>();
        assert(reference->loadFile(path));
        { auto state = f.ctrl.lockState(); expected = trace(); assert(f.disk->ejectDisk()); assert(f.disk->ejectDisk(1)); }
        std::filesystem::remove(path);
        assert(pom2::loadSessionFile(f.ctrl, f.bundle, f.error));
        Blob before, after;
        assert(pom2::encodeSessionArchive(original, before, f.error));
        assert(pom2::encodeSessionArchive(f.capture(), after, f.error));
        assert(before == after);
        { auto state = f.ctrl.lockState(); assert(trace() == expected); }
        for (int drive = 0; drive < 2; ++drive) {
            const auto& restored = f.disk->driveImage(drive);
            assert(restored.isWoz() && restored.isFileWriteProtected());
            assert(restored.getPath() == "(session disk)");
            for (int qt = 0; qt < DiskImage::kQuarterTracks; ++qt) {
                assert(restored.trackBitLength(qt) == reference->trackBitLength(qt));
                assert(restored.trackPeriod(qt) == reference->trackPeriod(qt));
                assert(restored.fluxEvents(qt) == reference->fluxEvents(qt));
                for (int bit = 0; bit < reference->trackBitLength(qt); ++bit)
                    assert(restored.bitAt(qt, bit) == reference->bitAt(qt, bit));
            }
        }
        auto bad = original;
        bad.version = 1; // v1 must never silently gain WOZ semantics
        auto state = f.ctrl.lockState();
        const auto pc = state.cpu().getProgramCounter();
        assert(!pom2::restoreSession(bad, state.cpu(), state.memory(), f.ctrl.machineId(), f.error));
        assert(state.cpu().getProgramCounter() == pc);
        // Invalid nested WOZ must be caught even with a valid outer CRC.
        bad = original;
        auto& card = bad.slots[6].state;
        uint32_t runtime = 0;
        for (int b = 0; b < 4; ++b) runtime |= uint32_t(card[b]) << (8 * b);
        card[4 + runtime + 4 + 4 + 4] ^= 1; // first WOZ sentinel byte
        Blob encoded;
        assert(pom2::encodeSessionArchive(bad, encoded, f.error));
        SessionArchive parsed;
        assert(pom2::decodeSessionArchive(encoded, parsed, f.error));
        assert(!pom2::restoreSession(parsed, state.cpu(), state.memory(), f.ctrl.machineId(), f.error));
        assert(state.cpu().getProgramCounter() == pc);
    }
}

void writableWozSessions()
{
    for (bool flux : {false, true}) {
        auto fixture = std::make_unique<Fixture>(MockingboardCard::Variant::AC, true);
        auto& f = *fixture;
        const auto path = pom2test::tempPath("pom2-session-writable.woz");
        auto source = sessionWoz(true, flux, 32); source[22] = 0;
        { std::ofstream file(path, std::ios::binary); file.write(reinterpret_cast<const char*>(source.data()), source.size()); }
        auto state = f.ctrl.lockState();
        assert(f.disk->insertDisk(path)); f.disk->setWriteBackEnabled(true);
        const int qt = flux ? 1 : 0;
        const int64_t ticks[] = {16, 32, 48};
        f.disk->driveImage(0).writeFlux(qt, 0, 64, 3, ticks, 0);
        pom2::SessionArchive saved, again;
        // On a FLUX track the window, starting at 0, overwrites the
        // transition at angular position 0 — and a FLUX stream must CLOSE on
        // a transition ([B] WOZ 2.1 TRKS: every byte is one, the last
        // included), so the saved track comes back rotated onto its first
        // remaining transition (woz_writeback_smoke::
        // testFluxStreamEndsOnTransition pins it). Rotate the expectation
        // the same way: the surface is a loop and no Apple drive has an
        // index sensor, so the guest cannot tell. A bit-cell track keeps
        // its origin and round-trips as is.
        // The rotation is exact in TICKS, which is what the file holds. Seen
        // in LSS cycles it is exact to one cycle: a cycle is 176/45 ticks
        // (DiskImage.h, fluxBusHz_), so floor((t - t0)·r) and
        // floor(t·r) - floor(t0·r) may differ by one. Hence the tolerance on
        // a FLUX track, and none on a bit-cell one.
        auto expected = f.disk->driveImage(0).fluxEvents(qt);
        if (flux && !expected.empty() && expected.front() != 0) {
            const int period = f.disk->driveImage(0).trackPeriod(qt);
            const int shift = expected.front();
            for (auto& e : expected) e = (e - shift + period) % period;
            std::sort(expected.begin(), expected.end());
        }
        assert(pom2::captureSession(saved, state.cpu(), state.memory(), f.ctrl.machineId(), f.error));
        assert(f.disk->driveImage(0).hasUnsavedChanges());
        f.disk->driveImage(0).eject();
        std::filesystem::remove(path);
        if (!pom2::restoreSession(saved, state.cpu(), state.memory(), f.ctrl.machineId(), f.error)) {
            std::fprintf(stderr, "writable WOZ: %s\n", f.error.c_str()); assert(false);
        }
        assert(!f.disk->driveImage(0).isWriteProtected());
        const auto& restored = f.disk->driveImage(0).fluxEvents(qt);
        bool same = restored.size() == expected.size();
        for (size_t i = 0; same && i < expected.size(); ++i) {
            const int d = restored[i] - expected[i];
            same = flux ? (d >= -1 && d <= 1) : d == 0;
        }
        if (!same) {
            std::fprintf(stderr, "writable WOZ flux=%d period=%d\n  expected:", int(flux), f.disk->driveImage(0).trackPeriod(qt));
            for (int e : expected) std::fprintf(stderr, " %d", e);
            std::fprintf(stderr, "\n  got:     ");
            for (int e : f.disk->driveImage(0).fluxEvents(qt)) std::fprintf(stderr, " %d", e);
            std::fprintf(stderr, "\n");
            assert(false);
        }
        assert(pom2::captureSession(again, state.cpu(), state.memory(), f.ctrl.machineId(), f.error));
        Blob a, b; assert(pom2::encodeSessionArchive(saved, a, f.error));
        assert(pom2::encodeSessionArchive(again, b, f.error) && a == b);
        const int64_t more[] = {80, 96};
        f.disk->driveImage(0).writeFlux(qt, 64, 112, 2, more, 0);
        assert(f.disk->driveImage(0).hasUnsavedChanges());
        assert(f.disk->driveImage(0).saveDirty());
        assert(!std::filesystem::exists("(session disk)"));
    }
}

// The Disk II record keeps a writable surface ONCE (2026-11-30): the media
// record carries the tracks, the runtime blob only flag 2 and the identity.
// A save taken MID-READ and MID-WRITE, on a .dsk (both drives), a .nib and
// a WOZ, is loaded into a fresh machine; the original and the restored card
// then do the same accesses and must read the same bytes, write the same
// tracks and recapture the same record. A record in the released form (both
// copies) still loads to the same prepared state; one whose copies disagree
// is refused, as it always was; a flag 2 on a drive with no writable surface
// is refused.
void diskIIMidTransfer()
{
    for (int kind = 0; kind < 3; ++kind) {
        for (bool writing : {false, true}) {
            auto fixture = std::make_unique<Fixture>(MockingboardCard::Variant::AC, false);
            auto& f = *fixture;
            const char* leaf = kind == 0 ? "pom2-midtransfer.dsk" : kind == 1 ? "pom2-midtransfer.nib" : "pom2-midtransfer.woz";
            const std::string path = pom2test::tempPath(leaf), second = pom2test::tempPath("pom2-midtransfer-2.dsk");
            Blob bytes;
            if (kind == 2) { bytes = sessionWoz(true, false, 32); bytes[22] = 0; }
            else {
                bytes.resize(kind == 1 ? size_t(DiskImage::kTracks) * DiskImage::kNibblesPerTrack : DiskImage::kBytesPerImage);
                for (size_t i = 0; i < bytes.size(); ++i) bytes[i] = uint8_t(kind == 1 ? (0x96 + (i % 105)) | 0x80 : i * 29 + i / 256);
            }
            { std::ofstream o(path, std::ios::binary); o.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size())); }
            { Blob b(DiskImage::kBytesPerImage, 0x5C); std::ofstream o(second, std::ios::binary); o.write(reinterpret_cast<const char*>(b.data()), std::streamsize(b.size())); }
            int writableDrives = 0;
            {
                auto state = f.ctrl.lockState();
                state.cpu().setCpuMode(M6502::CpuMode::CMOS);   // the enhanced //e's soldered 65C02
                assert(f.disk->insertDisk(0, path));
                f.disk->driveImage(0).setHostWriteProtected(false);
                if (kind == 0) { assert(f.disk->insertDisk(1, second)); f.disk->driveImage(1).setHostWriteProtected(false); }
                f.disk->setWriteBackEnabled(true);
                writableDrives = kind == 2 ? 0 : kind == 0 ? 2 : 1;   // a WOZ keeps its writes elsewhere
                f.disk->deviceSelectRead(0xA); f.disk->deviceSelectRead(9); f.disk->advanceCycles(1000);
                if (!writing) {
                    for (int i = 0; i < 300; ++i) { f.disk->advanceCycles(7); (void)f.disk->deviceSelectRead(0xC); }
                } else {
                    (void)f.disk->deviceSelectRead(0xD); f.disk->deviceSelectWrite(0xF, 0xFF);
                    for (int i = 0; i < 40; ++i) {
                        f.disk->deviceSelectWrite(0xD, uint8_t(0x96 + i)); f.disk->advanceCycles(4);
                        (void)f.disk->deviceSelectRead(0xC); f.disk->advanceCycles(28);
                    }
                }
            }
            const auto saved = f.capture();
            Blob compact, full;
            {
                auto state = f.ctrl.lockState();
                assert(f.disk->appendSessionState(compact, f.error));
                assert(f.disk->appendSessionState(full, f.error, false));
            }
            assert(compact == saved.slots[6].state);
            assert(full.size() - compact.size() == size_t(writableDrives) * DiskImage::kMediaSnapshotBytes);
            auto restoredCtrl = std::make_unique<EmulationController>(AudioDevice::OutputMode::Offline);
            restoredCtrl->setMachineId(pom2::snapshotMachineId(pom2::SystemProfile::AppleIIPlus));
            if (!pom2::reconstructSession(*restoredCtrl, saved, f.error)) {
                std::fprintf(stderr, "mid-transfer load (kind %d): %s\n", kind, f.error.c_str()); assert(false);
            }
            auto* other = dynamic_cast<DiskIICard*>(restoredCtrl->memory().slotBus().peripheral(6));
            assert(other);
            // The same accesses on both: the rest of the burst (then read
            // mode), or the rest of the read — and what the guest sees.
            auto proceed = [&](EmulationController& c, DiskIICard& card) {
                Blob seen;
                auto state = c.lockState();
                if (writing) {
                    for (int i = 40; i < 120; ++i) {
                        card.deviceSelectWrite(0xD, uint8_t(0x96 + i)); card.advanceCycles(4);
                        (void)card.deviceSelectRead(0xC); card.advanceCycles(28);
                    }
                    (void)card.deviceSelectRead(0xE);   // Q7L: read again
                }
                for (int i = 0; i < 700; ++i) { card.advanceCycles(7); seen.push_back(card.deviceSelectRead(0xC)); }
                return seen;
            };
            assert(proceed(f.ctrl, *f.disk) == proceed(*restoredCtrl, *other));
            SessionArchive a = f.capture(), b;
            {
                auto state = restoredCtrl->lockState();
                assert(pom2::captureSession(b, state.cpu(), state.memory(), restoredCtrl->machineId(), f.error));
            }
            Blob ea, eb;
            assert(pom2::encodeSessionArchive(a, ea, f.error) && pom2::encodeSessionArchive(b, eb, f.error) && ea == eb);
            if (kind != 2)
                for (int t = 0; t < DiskImage::kTracks; ++t)
                    for (int i = 0; i < DiskImage::kNibblesPerTrack; ++i)
                        assert(f.disk->driveImage(0).nibbleAt(t, i) == other->driveImage(0).nibbleAt(t, i));
            // The released form still loads, to the same prepared state.
            DiskIICard validator(6);
            Blob identity; f.disk->appendSessionIdentity(identity);
            assert(validator.installSessionIdentity(identity));
            DiskIICard::SessionRestore fromCompact, fromFull;
            {
                auto state = f.ctrl.lockState();
                Blob c2, f2;
                assert(f.disk->appendSessionState(c2, f.error) && f.disk->appendSessionState(f2, f.error, false));
                assert(validator.prepareSessionState(c2.data(), c2.size(), fromCompact, f.error, true, true));
                assert(validator.prepareSessionState(f2.data(), f2.size(), fromFull, f.error, true, true));
                assert(fromCompact.runtime == fromFull.runtime);
                if (writableDrives) {
                    // Copies that disagree, in the released form: the
                    // runtime's copy is applied over the media record's, the
                    // track it changes becomes owed, and the canonical
                    // round trip then refuses the record — as it always did.
                    Blob odd = f2;
                    const size_t at = 4 + DiskIICard::kSnapFixedBytes + 1 + 8;   // drive 0, track 0, nibble 0
                    assert(odd[4 + DiskIICard::kSnapFixedBytes] == 1);
                    odd[at] = uint8_t(odd[at] ^ 0x40);
                    DiskIICard::SessionRestore fromOdd;
                    assert(!validator.prepareSessionState(odd.data(), odd.size(), fromOdd, f.error, true, true));
                    // Flag 2 where the media record holds no writable surface.
                    pom2::sessionio::Reader r(c2.data(), c2.size());
                    Blob runtime, m0, m1;
                    assert(r.blob(runtime, 1u << 20) && r.blob(m0, 32u << 20) && r.blob(m1, 32u << 20));
                    Blob forged;
                    pom2::sessionio::blob(forged, runtime);
                    pom2::sessionio::blob(forged, Blob{'D','R','O','1',0});
                    pom2::sessionio::blob(forged, m1);
                    DiskIICard::SessionRestore refused;
                    assert(!validator.prepareSessionState(forged.data(), forged.size(), refused, f.error, true, true));
                    assert(f.error == "invalid session Disk II surface reference");
                }
            }
            // This test's writes reach no host file: drop them unsaved.
            {
                auto state = f.ctrl.lockState();
                f.disk->driveImage(0).eject(); f.disk->driveImage(1).eject();
            }
            std::error_code ec;
            std::filesystem::remove(path, ec); std::filesystem::remove(second, ec);
            std::printf("  ok: Disk II mid-%s on a %s: compact record %zu bytes (both copies: %zu)\n",
                        writing ? "write" : "read", leaf + 17, compact.size(), full.size());
        }
    }
}

void diskFormats()
{
    for (bool nib : {false, true}) {
        const std::string path = pom2test::tempPath(nib ? "pom2-session-format.nib" : "pom2-session-format.d13");
        Blob bytes(nib ? size_t(DiskImage::kTracks) * DiskImage::kNibblesPerTrack
                       : DiskImage::kBytesPerImage13, 0xA6);
        { std::ofstream f(path, std::ios::binary); f.write(reinterpret_cast<const char*>(bytes.data()), bytes.size()); assert(f.good()); }
        auto original = std::make_unique<DiskImage>();
        auto restored = std::make_unique<DiskImage>();
        assert(original->loadFile(path));
        original->setHostWriteProtected(true);
        Blob state;
        std::string error;
        assert(original->appendReadOnlySession(state, error));
        std::filesystem::remove(path);
        assert(restored->loadReadOnlySession(state.data(), state.size(), error));
        assert(original->is13Sector() == restored->is13Sector());
        assert(original->isNib() == restored->isNib());
        for (int track = 0; track < DiskImage::kTracks; ++track) {
            for (int i = 0; i < DiskImage::kNibblesPerTrack; ++i)
                assert(original->nibbleAt(track, i) == restored->nibbleAt(track, i));
            assert(original->trackBitLength(track * 4) == restored->trackBitLength(track * 4));
        }
    }
}
}
// Slot 0 is the //e auxiliary slot, which no Slot Config row shows. The
// Premium SoftCard //e saves there since 2026-11-29 (kind 37,
// session_cards_cpu); any other card there is refused, and the refusal
// names the card, not "slot 0".
void premiumSoftCardRefusal()
{
    auto fixture = std::make_unique<Fixture>(MockingboardCard::Variant::AC, false);
    auto& f = *fixture;
    {
        auto state = f.ctrl.lockState();
        auto psc = std::make_unique<PremiumSoftCard>();
        psc->setMemory(&state.memory());
        state.memory().slotBus().plug(PremiumSoftCard::kAuxSlot, std::move(psc));
        SessionArchive out;
        std::string error;
        assert(pom2::captureSession(out, state.cpu(), state.memory(), f.ctrl.machineId(), error));
        assert(out.slots[0].kind == SessionArchive::Card::PremiumSoftCard);
        state.memory().slotBus().plug(PremiumSoftCard::kAuxSlot, std::make_unique<Unsupported>());
        error.clear();
        assert(!pom2::captureSession(out, state.cpu(), state.memory(), f.ctrl.machineId(), error));
        assert(error.find("unsupported session card") != std::string::npos);
        assert(error.find("slot 0") == std::string::npos);
        state.memory().slotBus().plug(PremiumSoftCard::kAuxSlot, nullptr);
    }
}

// The HOSTPATH record (SessionMedia.h): written by the saves a person makes
// unless refused, absent from everything else, ignored by a reader that does
// not know it, and refused — the whole session — when malformed, before any
// byte of a path reaches a file call.
Blob withRecord(const Blob& cleanCore, const Blob& payload)
{
    // Framed by SnapshotWriter itself, minus its 16-byte file header.
    Blob header, framed, core = cleanCore;
    { pom2::SnapshotWriter w(header, 0); (void)w.finish(); }
    { pom2::SnapshotWriter w(framed, 0); w.writeSection("HOSTPATH", payload.data(), payload.size()); (void)w.finish(); }
    core.insert(core.end(), framed.begin() + static_cast<std::ptrdiff_t>(header.size()), framed.end());
    return core;
}

Blob entry(uint8_t slot, uint8_t drive, const std::string& path)
{
    Blob e{slot, drive, uint8_t(path.size()), uint8_t(path.size() >> 8)};
    e.insert(e.end(), path.begin(), path.end());
    return e;
}

void hostPathRecord()
{
    auto fixture = std::make_unique<Fixture>();
    auto& f = *fixture;
    // Saved with the record: the Disk II's source, as an absolute path.
    assert(pom2::saveSessionFile(f.ctrl, f.bundle, f.error, /*recordPaths=*/true));
    Blob bytes; SessionArchive saved;
    assert(pom2::readSnapshotFileBytes(f.bundle, bytes, f.error) &&
           pom2::decodeSessionArchive(bytes, saved, f.error));
    std::vector<pom2::SessionHostPath> paths;
    assert(pom2::readSessionHostPaths(saved.core, paths, f.error));
    const auto expected = std::filesystem::absolute(std::filesystem::u8path(f.source)).lexically_normal();
    assert(paths.size() == 1 && paths[0].slot == 6 && paths[0].drive == 0 &&
           std::filesystem::u8path(paths[0].path) == expected);
    // Loaded with it: the record comes back, the machine is the session's.
    std::vector<pom2::SessionHostPath> back;
    assert(pom2::loadSessionFile(f.ctrl, f.bundle, f.error, &back) && back.size() == 1);
    // An older reader skips the section: the strict restore underneath every
    // version takes the archive as it is.
    {
        auto state = f.ctrl.lockState();
        assert(pom2::restoreSession(saved, state.cpu(), state.memory(), f.ctrl.machineId(), f.error));
    }
    // Refused at the save: no record at all, and it reads back empty.
    assert(pom2::saveSessionFile(f.ctrl, f.bundle, f.error, /*recordPaths=*/false));
    SessionArchive clean;
    assert(pom2::readSnapshotFileBytes(f.bundle, bytes, f.error) &&
           pom2::decodeSessionArchive(bytes, clean, f.error));
    assert(pom2::readSessionHostPaths(clean.core, paths, f.error) && paths.empty());
    assert(clean.core.size() < saved.core.size());
    // And the default of saveSessionFile (checkpoints, recordings) records none.
    assert(pom2::saveSessionFile(f.ctrl, f.bundle, f.error));
    assert(pom2::readSnapshotFileBytes(f.bundle, bytes, f.error) &&
           pom2::decodeSessionArchive(bytes, saved, f.error) && saved.core == clean.core);

    // Malformed records: each refuses the whole session, nothing replaced.
    const std::string good = "/tmp/a.dsk";
    std::string overlong(4097, 'a'); overlong[0] = '/';
    const std::vector<std::pair<const char*, Blob>> bad = {
        {"version", [&] { Blob b{2, 1}; auto e = entry(6, 0, good); b.insert(b.end(), e.begin(), e.end()); return b; }()},
        {"count 0", Blob{1, 0}},
        {"NUL in the path", [&] { Blob b{1, 1}; auto e = entry(6, 0, std::string("/tmp/a\0b.dsk", 12)); b.insert(b.end(), e.begin(), e.end()); return b; }()},
        {"not UTF-8", [&] { Blob b{1, 1}; auto e = entry(6, 0, "/tmp/\xC3\x28.dsk"); b.insert(b.end(), e.begin(), e.end()); return b; }()},
        {"overlong", [&] { Blob b{1, 1}; auto e = entry(6, 0, overlong); b.insert(b.end(), e.begin(), e.end()); return b; }()},
        {"empty path", [&] { Blob b{1, 1}; auto e = entry(6, 0, ""); b.insert(b.end(), e.begin(), e.end()); return b; }()},
        {"slot 8", [&] { Blob b{1, 1}; auto e = entry(8, 0, good); b.insert(b.end(), e.begin(), e.end()); return b; }()},
        {"Sony 3", [&] { Blob b{1, 1}; auto e = entry(0, 3, good); b.insert(b.end(), e.begin(), e.end()); return b; }()},
        {"duplicate drive", [&] { Blob b{1, 2}; for (int i = 0; i < 2; ++i) { auto e = entry(6, 0, good); b.insert(b.end(), e.begin(), e.end()); } return b; }()},
        {"length past the end", [&] { Blob b{1, 1}; auto e = entry(6, 0, good); e[2] = 200; b.insert(b.end(), e.begin(), e.end()); return b; }()},
        {"trailing byte", [&] { Blob b{1, 1}; auto e = entry(6, 0, good); b.insert(b.end(), e.begin(), e.end()); b.push_back(0); return b; }()},
    };
    const uint16_t pc = [&] { auto st = f.ctrl.lockState(); return st.cpu().getProgramCounter(); }();
    for (const auto& [what, payload] : bad) {
        SessionArchive forged = clean;
        forged.core = withRecord(clean.core, payload);
        Blob encoded;
        assert(pom2::encodeSessionArchive(forged, encoded, f.error));
        { std::ofstream o(f.bundle, std::ios::binary | std::ios::trunc);
          o.write(reinterpret_cast<const char*>(encoded.data()), static_cast<std::streamsize>(encoded.size())); }
        { auto st = f.ctrl.lockState(); st.cpu().setProgramCounter(0x4321); }
        f.error.clear();
        if (pom2::loadSessionFile(f.ctrl, f.bundle, f.error)) {
            std::fprintf(stderr, "malformed host-path record accepted: %s\n", what);
            assert(false);
        }
        assert(f.error.find("host-path") != std::string::npos);
        auto st = f.ctrl.lockState();
        assert(st.cpu().getProgramCounter() == 0x4321 && "nothing was replaced");
    }
    { auto st = f.ctrl.lockState(); st.cpu().setProgramCounter(pc); }
    // Two records in one core: refused too.
    {
        SessionArchive forged = clean;
        Blob one{1, 1}; auto e = entry(6, 0, good); one.insert(one.end(), e.begin(), e.end());
        forged.core = withRecord(withRecord(clean.core, one), one);
        assert(!pom2::readSessionHostPaths(forged.core, paths, f.error));
    }
    std::puts("session host-path record: saved, omitted, ignored when absent, refused when malformed");
}

int main()
{
    hostPathRecord();
    for (bool bitLss : {false, true}) {
        roundtrip(MockingboardCard::Variant::AC, bitLss);
        roundtrip(MockingboardCard::Variant::SoundII, bitLss);
    }
    malformed();
    writableRefusal();
    slinkySessions();
    clockSessions();
    diskFormats();
    wozSessions();
    writableWozSessions();
    premiumSoftCardRefusal();
    diskIIMidTransfer();
    std::puts("session_snapshot: all ok");
}
