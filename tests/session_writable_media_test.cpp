// POM2 — GPL-3.0-or-later
#include "DiskImage.h"
#include "Disk35Image.h"
#include "DiskIICard.h"
#include "EmulationController.h"
#include "Block512Backing.h"
#include "MediaAutosave.h"
#include "SessionMachine.h"
#include "SessionMedia.h"
#include "SessionSnapshot.h"
#include "SystemProfile.h"
#include "Sony35Drive.h"
#include "TestTempPath.h"
#include "Woz35Fixture.h"
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <utility>

namespace {
using Blob = std::vector<uint8_t>;
struct NoHostCommits final : pom2::MediaCommitExecutor {
    int calls = 0;
    std::shared_ptr<pom2::MediaCommitOperation> submit(std::function<pom2::MediaCommitResult()>) override {
        ++calls; return {};
    }
};
Blob read(const std::string& path) {
    std::ifstream f(path, std::ios::binary); return {std::istreambuf_iterator<char>(f), {}};
}
std::string makeDisk(const char* name, size_t size) {
    const auto path = pom2test::tempPath(name);
    Blob bytes(size, 0xAA);
    std::ofstream f(path, std::ios::binary); f.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    return path;
}
void framing() {
    const auto path = makeDisk("pom2-session-framing.dsk", DiskImage::kBytesPerImage);
    const Blob original = read(path);
    auto image = std::make_unique<DiskImage>(), restored = std::make_unique<DiskImage>();
    // Session memory limits include the heap-backed nibble buffers, even
    // before a medium is loaded or any derived bit/flux streams are built.
    assert(image->sessionStorageBytes() >= sizeof(DiskImage) +
           size_t(DiskImage::kTracks) * DiskImage::kNibblesPerTrack);
    image->setWriteBackEnabled(true); assert(image->loadFile(path));
    const int64_t ticks[] = {0, 8, 24, 40, 56, 64, 80, 96, 112, 120, 136, 152, 160, 176, 192};
    image->writeFlux(0, 0, 29, 15, ticks, 0); // capture in the middle of a nibble/cell
    const auto epoch = pom2::mediaWriteEpoch().load();
    Blob saved; std::string error;
    assert(image->appendSessionMedia(saved, error));
    assert(pom2::mediaWriteEpoch().load() == epoch && read(path) == original);
    assert(!restored->loadSessionMedia(saved.data(), saved.size(), error, false));
    assert(restored->loadSessionMedia(saved.data(), saved.size(), error, true));
    assert(restored->isSessionMedia() && !restored->isWriteProtected());
    image->writeFlux(0, 29, 208, 15, ticks, 0);
    restored->writeFlux(0, 29, 208, 15, ticks, 0);
    for (int i = 0; i < DiskImage::kNibblesPerTrack; ++i) assert(image->nibbleAt(0, i) == restored->nibbleAt(0, i));
    Blob a, b; assert(image->appendSessionMedia(a, error)); assert(restored->appendSessionMedia(b, error));
    assert(a == b);
    DiskImage::PendingWriteBack pending;
    assert(restored->takeWriteBack(pending) && !pending.valid);
    assert(restored->saveDirty() && read(path) == original);
    NoHostCommits executor; assert(!restored->pollAutosave(executor, true) && !executor.calls);
    assert(restored->persistence().state == "session");
    assert(!std::filesystem::exists("(session disk)"));
    // Malformed framing and unknown flag bits must leave the loaded medium intact.
    const auto value = restored->nibbleAt(0, 0);
    auto bad = saved; bad[4] = 0x80;
    assert(!restored->loadSessionMedia(bad.data(), bad.size(), error, true));
    bad = saved; bad.back() = 0x7F;
    assert(!restored->loadSessionMedia(bad.data(), bad.size(), error, true));
    assert(restored->nibbleAt(0, 0) == value && restored->isSessionMedia());
    std::filesystem::remove(path);
}
void diskII() {
    const auto path = makeDisk("pom2-session-writable.dsk", DiskImage::kBytesPerImage);
    const auto original = read(path);
    auto ctrl = std::make_unique<EmulationController>();
    ctrl->setMachineId(pom2::snapshotMachineId(pom2::SystemProfile::AppleIIe));
    std::string error;
    auto state = ctrl->lockState(); state.memory().setIIEMode(true);
    auto card = std::make_unique<DiskIICard>(6); auto* disk = card.get();
    card->setWriteBackEnabled(true); assert(card->insertDisk(path));
    state.memory().slotBus().plug(6, std::move(card));
    disk->driveImage(0).writeNibbleAt(0, 25, 0xD5);
    state.cpu().setProgramCounter(0x2345);
    pom2::SessionArchive session;
    assert(pom2::captureSession(session, state.cpu(), state.memory(), ctrl->machineId(), error));
    assert(session.version == 7 && read(path) == original);
    const auto pc = state.cpu().getProgramCounter();
    assert(!pom2::restoreSession(session, state.cpu(), state.memory(), ctrl->machineId(), error));
    assert(state.cpu().getProgramCounter() == pc); // don't discard outgoing dirty host media
    disk->driveImage(0).eject(); // test deliberately drops its temporary unsaved source
    if (!pom2::restoreSession(session, state.cpu(), state.memory(), ctrl->machineId(), error)) {
        std::fprintf(stderr, "writable Disk II restore: %s\n", error.c_str()); assert(false);
    }
    assert(!disk->driveImage(0).isWriteProtected() && disk->driveImage(0).isSessionMedia());
    assert(disk->driveImage(0).nibbleAt(0, 25) == 0xD5);
    disk->driveImage(0).writeNibbleAt(0, 25, 0xAB);
    pom2::SessionArchive changed;
    assert(pom2::captureSession(changed, state.cpu(), state.memory(), ctrl->machineId(), error));
    assert(pom2::restoreSession(session, state.cpu(), state.memory(), ctrl->machineId(), error));
    assert(disk->driveImage(0).nibbleAt(0, 25) == 0xD5);
    assert(pom2::restoreSession(changed, state.cpu(), state.memory(), ctrl->machineId(), error));
    assert(disk->driveImage(0).nibbleAt(0, 25) == 0xAB);
    pom2::SessionArchive recaptured;
    assert(pom2::captureSession(recaptured, state.cpu(), state.memory(), ctrl->machineId(), error));
    Blob a, b; assert(pom2::encodeSessionArchive(changed, a, error));
    assert(pom2::encodeSessionArchive(recaptured, b, error) && a == b);
    assert(disk->driveImage(0).saveDirty() && read(path) == original);
    auto legacy = changed; legacy.version = 4;
    assert(!pom2::restoreSession(legacy, state.cpu(), state.memory(), ctrl->machineId(), error));
    std::filesystem::remove(path);
}
// A session saved while the controller writes a sector to a sector image
// carries the copy of each track that write reached, as the write found it
// (the core's PREWRITE section): restored, the drive has it again, and a
// recapture is the same file. A session without the section — a POM2 older
// than it — loads as before, with no copy; one naming a slot that holds no
// Disk II is refused, the machine untouched.
void diskIIPreWrite() {
    const auto path = makeDisk("pom2-session-prewrite.dsk", DiskImage::kBytesPerImage);
    auto ctrl = std::make_unique<EmulationController>();
    ctrl->setMachineId(pom2::snapshotMachineId(pom2::SystemProfile::AppleIIe));
    std::string error;
    auto state = ctrl->lockState(); state.memory().setIIEMode(true);
    auto card = std::make_unique<DiskIICard>(6); auto* disk = card.get();
    card->setWriteBackEnabled(true); assert(card->insertDisk(path));
    state.memory().slotBus().plug(6, std::move(card));
    disk->deviceSelectRead(0x9); disk->deviceSelectRead(0xF);   // motor on, Q7 high
    for (int i = 0; i < 100; ++i) { disk->deviceSelectWrite(0xC, 0x96); disk->advanceCycles(32); }
    assert(disk->writeSessionOpen(0) && !disk->driveImage(0).trackHoldsEverySector(0));
    Blob record; disk->appendPreWriteRecord(record); assert(!record.empty());
    pom2::SessionArchive session;
    assert(pom2::captureSession(session, state.cpu(), state.memory(), ctrl->machineId(), error));
    const char name[] = "PREWRITE";
    const auto at = size_t(std::find_end(session.core.begin(), session.core.end(), name, name + 8) -
                           session.core.begin());
    assert(at < session.core.size() && "no PREWRITE section in a session saved mid-write");
    disk->driveImage(0).eject();   // the test drops its unsaved source, as diskII() does
    const auto copyNow = [&] { Blob r; disk->appendPreWriteRecord(r); return r; };
    assert(pom2::restoreSession(session, state.cpu(), state.memory(), ctrl->machineId(), error));
    assert(disk->writeSessionOpen(0) && copyNow() == record);
    pom2::SessionArchive recaptured;
    assert(pom2::captureSession(recaptured, state.cpu(), state.memory(), ctrl->machineId(), error));
    Blob a, b; assert(pom2::encodeSessionArchive(session, a, error));
    assert(pom2::encodeSessionArchive(recaptured, b, error) && a == b);
    auto older = session; older.core.resize(at);   // PREWRITE is the last section a capture writes
    assert(pom2::restoreSession(older, state.cpu(), state.memory(), ctrl->machineId(), error));
    assert(disk->writeSessionOpen(0) && copyNow().empty());
    {   // Version 1 (no write end per track, the build of 2026-12-02 morning)
        // still loads: the copy comes back, the end unknown (0xFFFF).
        const size_t p = at + 8 + 4;
        const Blob v2(session.core.begin() + std::ptrdiff_t(p), session.core.end());
        assert(v2.size() > 7 && v2[0] == 2 && v2[1] == 1);
        const Blob rec(v2.begin() + 7, v2.end());   // version, count, slot, u32 length
        Blob v1rec{rec[0], rec[1]}, expected{rec[0], rec[1]};
        size_t q = 2;
        for (int i = 0; i < rec[1]; ++i) {
            const size_t len = size_t(rec[q + 11]) | size_t(rec[q + 12]) << 8;
            v1rec.insert(v1rec.end(), rec.begin() + std::ptrdiff_t(q), rec.begin() + std::ptrdiff_t(q + 13 + len));
            expected.insert(expected.end(), rec.begin() + std::ptrdiff_t(q), rec.begin() + std::ptrdiff_t(q + 13 + len));
            expected.push_back(0xFF); expected.push_back(0xFF);
            q += 13 + len + 2;
        }
        assert(q == rec.size() && rec == record);
        Blob v1{1, 1, v2[2]};
        for (int k = 0; k < 4; ++k) v1.push_back(uint8_t(v1rec.size() >> (8 * k)));
        v1.insert(v1.end(), v1rec.begin(), v1rec.end());
        auto first = session; first.core.resize(at);
        pom2::appendSessionCoreSection(first.core, name, v1);
        if (!pom2::restoreSession(first, state.cpu(), state.memory(), ctrl->machineId(), error)) {
            std::fprintf(stderr, "a version-1 PREWRITE section: %s\n", error.c_str()); assert(false);
        }
        assert(disk->writeSessionOpen(0) && copyNow() == expected);
    }
    auto noDisk = session; noDisk.core[at + 8 + 4 + 2] = 5;   // the entry's slot: version, count, slot
    const auto pc = state.cpu().getProgramCounter();
    assert(!pom2::restoreSession(noDisk, state.cpu(), state.memory(), ctrl->machineId(), error));
    assert(error.find("PREWRITE") != std::string::npos && state.cpu().getProgramCounter() == pc);
    std::filesystem::remove(path);
}
// A session saved inside a head step's cancel window (the //c firmware raises
// PH1 and, four cycles later, PH3: the step never happens). The pending step
// is in no card record, so the restored machine kept the head it had moved,
// half a track off, until the D2STEP section (2026-12-24).
void diskIIHeadStep() {
    auto ctrl = std::make_unique<EmulationController>();
    ctrl->setMachineId(pom2::snapshotMachineId(pom2::SystemProfile::AppleIIe));
    std::string error;
    auto state = ctrl->lockState(); state.memory().setIIEMode(true);
    state.memory().slotBus().plug(6, std::make_unique<DiskIICard>(6));
    auto* disk = static_cast<DiskIICard*>(state.memory().slotBus().peripheral(6));
    const auto capture = [&] {
        pom2::SessionArchive s;
        assert(pom2::captureSession(s, state.cpu(), state.memory(), ctrl->machineId(), error));
        return s;
    };
    const auto load = [&](const pom2::SessionArchive& s) {
        return pom2::restoreSession(s, state.cpu(), state.memory(), ctrl->machineId(), error);
    };
    const char name[] = "D2STEP";
    const auto section = [&](const pom2::SessionArchive& s) {
        Blob payload; bool found = false;
        assert(pom2::findSessionCoreSection(s.core, name, 4096, payload, found, error));
        assert(found != payload.empty());
        return payload;
    };
    disk->deviceSelectRead(0x9); disk->advanceCycles(1000);
    const int home = disk->getQuarterTrack(0);
    const auto still = capture();
    assert(section(still).empty() && "a card with no step pending writes a section");
    disk->deviceSelectRead(0x3); disk->advanceCycles(2);   // PH1 on
    const int moved = disk->getQuarterTrack(0);
    assert(moved != home);
    const auto session = capture();
    const auto oppose = [&] {
        disk->advanceCycles(2); disk->deviceSelectRead(0x7);   // PH3 on
        return disk->getQuarterTrack(0);
    };
    assert(oppose() == home);
    if (!load(session)) { std::fprintf(stderr, "a pending head step: %s\n", error.c_str()); assert(false); }
    assert(disk->getQuarterTrack(0) == moved);
    Blob a, b; assert(pom2::encodeSessionArchive(session, a, error));
    assert(pom2::encodeSessionArchive(capture(), b, error) && a == b);
    assert(oppose() == home && "a restored session kept a step the run cancels");
    // The section taken out, what an older POM2 wrote: loads, no cancel.
    const Blob payload = section(session);
    assert(payload.size() == 2 + 21 && payload[2] == 6);
    auto older = session;
    older.core.resize(older.core.size() - payload.size() - 12);
    assert(section(older).empty() && load(older) && oppose() == moved);
    // Malformed: refused, the machine untouched. A later version: skipped.
    const auto pc = state.cpu().getProgramCounter();
    const auto with = [&](std::size_t at, uint8_t value) {
        Blob bad = payload; bad[at] = value;
        auto s = older; pom2::appendSessionCoreSection(s.core, name, bad);
        return s;
    };
    state.cpu().setProgramCounter(uint16_t(pc + 1));
    for (const auto& [at, value] : {std::pair<std::size_t, uint8_t>{1, 0}, {1, 2}, {2, 5}, {2, 0}, {3, 'X'},
                                    {7 + 6, 1}, {15, 9}, {16, 200}, {18, 2}, {22, 1}}) {
        assert(!load(with(at, value)));
        if (error.find("head step") == std::string::npos && error.find("D2STEP") == std::string::npos) {
            std::fprintf(stderr, "byte %zu: %s\n", at, error.c_str()); assert(false);
        }
        assert(state.cpu().getProgramCounter() == uint16_t(pc + 1));
    }
    assert(load(with(0, 2)));
    assert(load(still));
}
// Half a track toward the spindle (dir -1) or the rim (dir +1): the magnet
// next to the one the head sits under.
void stepHalfTrack(DiskIICard& card, int dir) {
    const int phase = (card.getQuarterTrack(0) / 2 + dir) & 3;
    card.deviceSelectRead(uint8_t(phase * 2 + 1)); card.advanceCycles(2000);
    card.deviceSelectRead(uint8_t(phase * 2));     card.advanceCycles(2000);
}
// A write with the head past the image's last track (a 40-track DOS, a
// copier stepping beyond 34): the image has no such track, so no copy of it
// is kept, and a state saved there loads — it was refused, under libretro's
// run-ahead every frame. A step back onto track 34 with the write still on
// keeps that track, which the next state carries.
void diskIIPastTrack34() {
    for (const int halfTracks : {70, 90}) {
        const auto path = makeDisk("pom2-session-track35.dsk", DiskImage::kBytesPerImage);
        auto ctrl = std::make_unique<EmulationController>();
        ctrl->setMachineId(pom2::snapshotMachineId(pom2::SystemProfile::AppleIIe));
        std::string error;
        auto state = ctrl->lockState(); state.memory().setIIEMode(true);
        auto card = std::make_unique<DiskIICard>(6); auto* disk = card.get();
        card->setWriteBackEnabled(true); assert(card->insertDisk(path));
        state.memory().slotBus().plug(6, std::move(card));
        disk->deviceSelectRead(0x9);
        for (int i = 0; i < halfTracks; ++i) stepHalfTrack(*disk, +1);
        if (halfTracks == 90) {   // two magnets on: the last quarter track, 159
            const int h = disk->getQuarterTrack(0) / 2;
            disk->deviceSelectRead(uint8_t((h & 3) * 2 + 1));
            disk->deviceSelectRead(uint8_t(((h + 1) & 3) * 2 + 1)); disk->advanceCycles(4000);
            assert(disk->getQuarterTrack(0) == 159);
            disk->deviceSelectRead(uint8_t((h & 3) * 2));
            disk->deviceSelectRead(uint8_t(((h + 1) & 3) * 2)); disk->advanceCycles(2000);
        }
        assert(disk->getQuarterTrack(0) >= 140);
        disk->deviceSelectRead(0xF);
        for (int i = 0; i < 100; ++i) { disk->deviceSelectWrite(0xC, 0x96); disk->advanceCycles(32); }
        Blob record; disk->appendPreWriteRecord(record);
        assert(disk->writeSessionOpen(0) && record.empty());
        pom2::SessionArchive session;
        assert(pom2::captureSession(session, state.cpu(), state.memory(), ctrl->machineId(), error));
        disk->driveImage(0).eject();   // the test drops its unsaved source, as diskII() does
        if (!pom2::restoreSession(session, state.cpu(), state.memory(), ctrl->machineId(), error)) {
            std::fprintf(stderr, "a state saved past track 34: %s\n", error.c_str()); assert(false);
        }
        assert(disk->writeSessionOpen(0));
        while (DiskImage::wholeTrackOf(disk->getQuarterTrack(0)) > 34) stepHalfTrack(*disk, -1);
        for (int i = 0; i < 20; ++i) { disk->deviceSelectWrite(0xC, 0x96); disk->advanceCycles(32); }
        record.clear(); disk->appendPreWriteRecord(record);
        assert(record.size() > 3 && record[1] == 1 && record[2] == 34);
        assert(pom2::captureSession(session, state.cpu(), state.memory(), ctrl->machineId(), error));
        assert(pom2::restoreSession(session, state.cpu(), state.memory(), ctrl->machineId(), error));
        Blob again; disk->appendPreWriteRecord(again);
        assert(again == record);
        std::filesystem::remove(path);
    }
}
// The save a load makes first, of a disk being written whose file another
// program has changed meanwhile: the guest's disk goes to a `.guest-…` copy,
// and the drive is told, as after any save that diverts — it saves there
// from then on, its settings key follows, and the log says so. Seen on a load
// refused for another reason, which leaves the machine running.
void diskIIDivertedBeforeLoad() {
    const auto path = makeDisk("pom2-session-divert.dsk", DiskImage::kBytesPerImage);
    auto ctrl = std::make_unique<EmulationController>();
    ctrl->setMachineId(pom2::snapshotMachineId(pom2::SystemProfile::AppleIIe));
    std::string error;
    DiskIICard* disk = nullptr;
    pom2::SessionArchive bad;
    {
        auto state = ctrl->lockState(); state.memory().setIIEMode(true);
        auto card = std::make_unique<DiskIICard>(6); disk = card.get();
        card->setWriteBackEnabled(true); assert(card->insertDisk(path));
        state.memory().slotBus().plug(6, std::move(card));
        disk->deviceSelectRead(0x9); disk->deviceSelectRead(0xF);
        for (int i = 0; i < 100; ++i) { disk->deviceSelectWrite(0xC, 0x96); disk->advanceCycles(32); }
        assert(disk->writeSessionOpen(0) && disk->driveImage(0).hasPendingWriteBack());
        assert(pom2::captureSession(bad, state.cpu(), state.memory(), ctrl->machineId(), error));
    }
    const char name[] = "PREWRITE";
    const auto at = size_t(std::find_end(bad.core.begin(), bad.core.end(), name, name + 8) - bad.core.begin());
    assert(at < bad.core.size());
    bad.core[at + 8 + 4 + 2] = 5;   // a slot with no Disk II: the load is refused
    const Blob external(DiskImage::kBytesPerImage, 0x11);
    { std::ofstream f(path, std::ios::binary); f.write(reinterpret_cast<const char*>(external.data()), std::streamsize(external.size())); }
    std::filesystem::last_write_time(path, std::filesystem::last_write_time(path) + std::chrono::seconds(5));
    assert(!pom2::reconstructSession(*ctrl, bad, error) && error.find("PREWRITE") != std::string::npos);
    assert(read(path) == external);
    std::vector<std::filesystem::path> copies;
    const auto stem = std::filesystem::path(path).stem().string();
    for (const auto& e : std::filesystem::directory_iterator(std::filesystem::path(path).parent_path()))
        if (e.path().filename().string().rfind(stem + ".guest-", 0) == 0) copies.push_back(e.path());
    assert(copies.size() == 1);
    {
        auto state = ctrl->lockState();
        assert(disk->driveImage(0).persistence().state == "diverted");
        disk->setWriteBackEnabled(false);
    }
    ctrl.reset();
    for (const auto& c : copies) std::filesystem::remove(c);
    std::filesystem::remove(path);
}
void diskIIPendingBurst() {
    const auto path = makeDisk("pom2-session-pending-burst.nib",
                               size_t(DiskImage::kTracks) * DiskImage::kNibblesPerTrack);
    auto source = std::make_unique<DiskIICard>(6);
    source->setWriteBackEnabled(true); assert(source->insertDisk(path));
    source->deviceSelectWrite(0x9, 0); // motor on
    source->deviceSelectWrite(0xF, 0); // write mode
    Blob runtime; source->appendSnapshotState(runtime);
    // Construct a valid captured controller burst without a firmware fixture.
    // The v3 media blocks precede v4's count, line level and start timestamp.
    size_t burst = DiskIICard::kSnapFixedBytes;
    for (int d = 0; d < DiskIICard::kDriveCount; ++d)
        if (runtime[burst++]) burst += 8 + DiskImage::kMediaSnapshotBytes;
    const auto put64 = [&](size_t pos, uint64_t value) {
        for (int i = 0; i < 8; ++i) runtime[pos + size_t(i)] = uint8_t(value >> (8 * i));
    };
    // lssCycle and cpuCycleTotal precede the two per-drive clock arrays.
    const size_t clocks = DiskIICard::kSnapFixedBytes - 2 * DiskIICard::kDriveCount * 8 - 16;
    runtime[9] = 1; // MODE_ACTIVE, including on hosts without a P6 ROM
    put64(clocks, 128); put64(clocks + 8, 64);
    runtime[burst] = 1;
    put64(burst + 5, 0);
    runtime.insert(runtime.begin() + burst + 13, 8, 0);
    put64(burst + 13, 8);
    source->loadSnapshotState(runtime.data(), runtime.size());
    Blob captured; source->appendSnapshotState(captured);
    assert(captured[burst] == 1); // capture really contains an unflushed transition
    Blob saved; std::string error;
    assert(source->appendSessionState(saved, error));
    auto target = std::make_unique<DiskIICard>(6);
    DiskIICard::SessionRestore prepared;
    // Rejected file input must not execute its untrusted write burst during
    // validator destruction. This span overflows the nibble cell count if
    // flushed, producing a length_error instead of an ordinary refusal.
    Blob invalid = saved;
    const uint64_t excessive = uint64_t{1} << 34;
    for (int i = 0; i < 8; ++i) invalid[4 + clocks + size_t(i)] = uint8_t(excessive >> (8 * i));
    assert(!target->prepareSessionState(invalid.data(), invalid.size(), prepared, error, true, true));
    assert(error == "invalid session Disk II timeline");
    // A consistent CPU/LSS pair must not conceal an enormous pending write.
    for (int i = 0; i < 8; ++i)
        invalid[4 + clocks + 8 + size_t(i)] = uint8_t((excessive / 2) >> (8 * i));
    assert(!target->prepareSessionState(invalid.data(), invalid.size(), prepared, error, true, true));
    assert(error == "invalid session Disk II timeline");
    for (uint64_t span : {uint64_t{400000}, uint64_t{400002}}) {
        Blob boundary = saved;
        for (int i = 0; i < 8; ++i) {
            boundary[4 + clocks + size_t(i)] = uint8_t(span >> (8 * i));
            boundary[4 + clocks + 8 + size_t(i)] = uint8_t((span / 2) >> (8 * i));
        }
        assert(target->prepareSessionState(boundary.data(), boundary.size(), prepared, error, true, true)
               == (span == 400000));
    }
    // Capture also refuses unsupported spans rather than writing an archive
    // that its own loader cannot restore. Leave the destination untouched.
    Blob excessiveRuntime = runtime;
    for (int i = 0; i < 8; ++i) {
        excessiveRuntime[clocks + size_t(i)] = uint8_t(excessive >> (8 * i));
        excessiveRuntime[clocks + 8 + size_t(i)] = uint8_t((excessive / 2) >> (8 * i));
    }
    source->loadSnapshotState(excessiveRuntime.data(), excessiveRuntime.size());
    Blob refused{0x45};
    assert(!source->appendSessionState(refused, error));
    assert(refused == Blob{0x45});
    source->loadSnapshotState(runtime.data(), runtime.size());
    // The temporary validator must not flush after moving its track buffers.
    assert(target->prepareSessionState(saved.data(), saved.size(), prepared, error, true, true));
    assert(prepared.media[0]->isLoaded());
    assert(prepared.runtime.size() == runtime.size());
    source->driveImage(0).eject(); // discard this test's synthetic host write
    std::filesystem::remove(path);
}
void raw35() {
    const auto path = makeDisk("pom2-session-writable35.po", pom2::Disk35Image::kBytesPerImage);
    const auto original = read(path);
    pom2::Disk35Image image, restored;
    image.setWriteBackEnabled(true); assert(image.loadFile(path));
    uint8_t data[512]; std::memset(data, 0x56, sizeof(data)); assert(image.writeBlock(17, data));
    Blob saved; std::string error;
    assert(image.appendSessionMedia(saved, error) && image.hasUnsavedChanges());
    assert(!restored.loadSessionMedia(saved.data(), saved.size(), error, false));
    assert(restored.loadSessionMedia(saved.data(), saved.size(), error, true));
    uint8_t got[512]; assert(restored.readBlock(17, got) && !std::memcmp(data, got, 512));
    assert(restored.isSessionMedia() && !restored.isWriteProtected());
    std::memset(data, 0xA7, sizeof(data)); assert(restored.writeBlock(17, data));
    assert(restored.saveDirty() && !restored.takeWriteBack().valid && read(path) == original);
    NoHostCommits executor; assert(!restored.pollAutosave(executor, true) && !executor.calls);
    assert(restored.persistence().state == "session");
    assert(restored.appendSessionMedia(saved = {}, error));
    assert(image.sessionReplaceable() == false);
    image.eject(); assert(image.loadSessionMedia(saved.data(), saved.size(), error, true));
    assert(image.readBlock(17, got) && !std::memcmp(data, got, 512));
    std::filesystem::remove(path);
}
void captured35() {
    std::vector<std::vector<uint8_t>> tracks(160);
    Blob payload(12 * 512, 0x5A);
    tracks[0] = pom2::test::encodeTrack(0, 0, payload.data());
    const auto bytes = pom2::test::buildWoz(tracks);
    const auto path = pom2::test::writeTemp("pom2-writable-session35.woz", bytes);
    pom2::Disk35Image image, restored; image.setWriteBackEnabled(true);
    assert(image.loadFile(path.string()));
    const int64_t ticks[] = {101, 125};
    assert(image.writeFlux125ns(0, 0, 100, 140, ticks, 2, 0));
    Blob media; std::string error;
    assert(image.appendSessionMedia(media, error));
    assert(restored.loadSessionMedia(media.data(), media.size(), error, true));
    assert(*image.originalFluxTicks(0, 0) == *restored.originalFluxTicks(0, 0));
    assert(!restored.isWriteProtected());
    const int64_t more[] = {333}; assert(restored.writeFlux125ns(0, 0, 320, 340, more, 1, 0));
    assert(restored.saveDirty() && read(path.string()) == bytes);
    Blob another; assert(restored.appendSessionMedia(another, error));
    pom2::Disk35Image third; assert(third.loadSessionMedia(another.data(), another.size(), error, true));
    assert(*third.originalFluxTicks(0, 0) == *restored.originalFluxTicks(0, 0));
    std::filesystem::remove(path);
}
void sonyPartialWrite() {
    const auto path = makeDisk("pom2-session-sony-write.po", pom2::Disk35Image::kBytesPerImage);
    pom2::Disk35Image image, restored;
    image.setWriteBackEnabled(true); assert(image.loadFile(path));
    pom2::Sony35Drive drive, next;
    drive.setImage(&image); drive.notifyMediaChange();
    drive.seekPhaseW(2); drive.seekPhaseW(10); drive.seekPhaseW(2); // MotorOn
    drive.writeStart();
    const int64_t ticks[] = {0, 14, 42, 70, 98, 126};
    drive.writeFlux(0, 64, ticks, 6, 0, 14);
    Blob media, mechanism, writeState; std::string error;
    assert(image.appendSessionMedia(media, error));
    drive.appendSnapshotState(mechanism); drive.appendSessionWriteState(writeState);
    assert(next.loadSessionWriteState(writeState.data(), writeState.size(), false));
    assert(restored.loadSessionMedia(media.data(), media.size(), error, true));
    next.setImage(&restored);
    assert(next.loadSnapshotState(mechanism.data(), mechanism.size()));
    assert(next.loadSessionWriteState(writeState.data(), writeState.size()));
    assert(drive.debugCellStream() == next.debugCellStream());
    drive.writeFlux(64, 144, ticks, 6, 0, 14);
    next.writeFlux(64, 144, ticks, 6, 0, 14);
    assert(drive.debugCellStream() == next.debugCellStream());
    Blob a, b; drive.appendSessionWriteState(a); next.appendSessionWriteState(b);
    assert(a == b);
    auto bad = writeState; bad.back() = 2;
    assert(!next.loadSessionWriteState(bad.data(), bad.size()));
    Blob after; next.appendSessionWriteState(after); assert(after == b);
    std::filesystem::remove(path);
}
// One write longer than a turn, cut in two by the IWM's full buffer, with the
// session saved between: the track takes the controller's cell count and the
// bits of both halves, one cell a bit, restored or not.
void sonyWholeTurnWrite(int first) {
    const auto path = makeDisk("pom2-session-sony-turn.po", pom2::Disk35Image::kBytesPerImage);
    pom2::Disk35Image image, restored;
    image.setWriteBackEnabled(true); assert(image.loadFile(path));
    pom2::Sony35Drive drive, next;
    drive.setImage(&image); drive.notifyMediaChange();
    drive.seekPhaseW(2); drive.seekPhaseW(10); drive.seekPhaseW(2); // MotorOn
    drive.writeStart();
    constexpr int bits = 81427;
    const auto lay = [&](pom2::Sony35Drive& d, int from, int to) {
        std::vector<int64_t> flux;                      // half a bit in, as the IWM's
        for (int b = from; b < to; ++b) if (b % 3 == 0) flux.push_back(int64_t(b) * 14 + 7);
        d.writeFlux(int64_t(from) * 14, int64_t(to) * 14, flux.data(), int(flux.size()), 0, 14);
    };
    lay(drive, 0, first);
    Blob media, mechanism, writeState; std::string error;
    assert(image.appendSessionMedia(media, error));
    drive.appendSnapshotState(mechanism); drive.appendSessionWriteState(writeState);
    assert(writeState[3] == 2);
    assert(restored.loadSessionMedia(media.data(), media.size(), error, true));
    next.setImage(&restored);
    assert(next.loadSnapshotState(mechanism.data(), mechanism.size()));
    for (const size_t cut : {size_t(1), size_t(16)}) {
        const Blob brief(writeState.begin(), writeState.end() - std::ptrdiff_t(cut));
        assert(!next.loadSessionWriteState(brief.data(), brief.size(), false));
    }
    assert(next.loadSessionWriteState(writeState.data(), writeState.size()));
    lay(drive, first, bits); lay(next, first, bits);
    const auto cells = drive.debugCellStream();
    const int turn = int((drive.ticksPerRev() + 7) / 14);
    assert(int(cells.size()) == turn && turn > 77000 && turn < 78500);
    for (int b = bits - turn; b < bits; ++b) assert(cells[size_t(b % turn)] == (b % 3 == 0));
    assert(next.debugCellStream() == cells);
    Blob after; drive.appendSessionWriteState(after);
    assert(after[3] == 1);          // whole: the record 1.3.3 reads
    std::filesystem::remove(path);
}
// A stamp earlier than the window it is in: no real IWM makes one, a damaged
// session can. It lands nowhere (it wrote before the cells), and the loader
// drops it; the ones a machine writes, the window's first tick included, stay.
void fluxBeforeItsWindow() {
    const auto path = makeDisk("pom2-session-early-flux.po", pom2::Disk35Image::kBytesPerImage);
    pom2::Disk35Image image, same;
    image.setWriteBackEnabled(true); assert(image.loadFile(path));
    same.setWriteBackEnabled(true);  assert(same.loadFile(path));
    pom2::Sony35Drive drive, clean;
    drive.setImage(&image); clean.setImage(&same);
    for (auto* d : {&drive, &clean}) {
        d->notifyMediaChange();
        d->seekPhaseW(2); d->seekPhaseW(10); d->seekPhaseW(2);   // MotorOn
        d->writeStart();
    }
    const int64_t start = 1000 * 14, flux[] = {0, start - 700, start - 7, start + 7, start + 35};
    drive.writeFlux(start, start + 140, flux, 5, 0, 14);
    clean.writeFlux(start, start + 140, flux + 3, 2, 0, 14);
    assert(drive.debugCellStream() == clean.debugCellStream());

    pom2::IWMDevice iwm;
    Blob blob; iwm.appendSnapshotState(blob);
    const auto put = [](Blob& b, size_t at, uint64_t v, int n) { for (int i = 0; i < n; ++i) b[at + size_t(i)] = uint8_t(v >> (8 * i)); };
    // Header: magic, eight u64 (the window's start is the seventh), the count.
    put(blob, 4 + 6 * 8, 5000, 8);
    put(blob, 4 + 8 * 8, 4, 4);
    Blob stamps(32);
    const uint64_t ticks[] = {4999, 5000, 5007, 5021};
    for (size_t i = 0; i < 4; ++i) put(stamps, i * 8, ticks[i], 8);
    blob.insert(blob.begin() + 72, stamps.begin(), stamps.end());
    assert(iwm.loadSnapshotState(blob.data(), blob.size()));
    Blob again; iwm.appendSnapshotState(again);
    assert(again[68] == 3 && std::equal(stamps.begin() + 8, stamps.end(), again.begin() + 72));
    std::filesystem::remove(path);
}
}
int main() {
    framing(); diskII(); diskIIPreWrite(); diskIIHeadStep(); diskIIPastTrack34(); diskIIDivertedBeforeLoad(); diskIIPendingBurst(); raw35(); captured35(); sonyPartialWrite(); sonyWholeTurnWrite(70000);
    sonyWholeTurnWrite(77500);      // past the nominal 76950 cells, short of the turn
    fluxBeforeItsWindow();
    std::puts("writable session media: all passed");
}
