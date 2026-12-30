// POM2 — GPL-3.0-or-later
#include "Disk35Image.h"
#include "Sony35Drive.h"
#include "SmartPortCard.h"
#include "SmartPort35Unit.h"
#include "Woz35Fixture.h"
#include <algorithm>
#include <cassert>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <vector>
using namespace pom2::test;
namespace {
std::vector<uint8_t> read(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), {}};
}
std::vector<int64_t> ticks(const std::vector<uint8_t>& cells) {
    std::vector<int64_t> events;
    for (size_t i = 0; i < cells.size(); ++i) if (cells[i]) events.push_back(int64_t(i) * 16);
    return events;
}
void test(bool moof) {
    std::vector<std::vector<uint8_t>> tracks(160);
    std::vector<uint8_t> payload(12 * 512);
    for (int s = 0; s < 12; ++s) fillBlock(payload.data() + s * 512, s);
    tracks[0] = encodeTrack(0, 0, payload.data());
    tracks[2] = encodeTrack(1, 0, payload.data());
    auto bytes = buildWoz(tracks);
    if (moof) {
        std::memcpy(bytes.data(), "MOOF\xFF\x0A\x0D\x0A", 8);
        bytes[20] = 1; bytes[24] = 16;
    }
    bytes[88 + 1] = 0; // Both heads alias descriptor 0; writing one must split it.
    const std::vector<uint8_t> metadata = {'M','E','T','A',5,0,0,0,'h','e','l','l','o',
                                          'X','T','R','A',3,0,0,0,0xA5,0x5A,0x69};
    bytes.insert(bytes.end(), metadata.begin(), metadata.end());
    const auto path = writeTemp(moof ? "pom2-write35.moof" : "pom2-write35.woz", bytes);
    pom2::Disk35Image image;
    assert(image.loadFile(path.string())); image.setWriteBackEnabled(true);
    assert(!image.isWriteProtected() && image.isBlockWriteProtected());
    uint8_t block[512] = {}; assert(!image.writeBlock(0, block));
    const auto original = *image.originalFluxTicks(0, 0);
    const auto farSide = *image.originalFluxTicks(0, 1);
    const auto neighbor = *image.originalFluxTicks(1, 0);
    const auto period = image.trackPeriod125ns(0, 0);
    const int64_t transitions[] = {int64_t(period) - 5, int64_t(period) + 7, int64_t(period) + 31};
    assert(image.writeFlux125ns(0, 0, period - 30, int64_t(period) + 40, transitions, 3, period));
    auto expected = original;
    expected.erase(std::remove_if(expected.begin(), expected.end(), [&](uint32_t t) { return t >= period - 30 || t < 40; }), expected.end());
    expected.insert(expected.end(), {period - 5, 7, 31}); std::sort(expected.begin(), expected.end());
    assert(*image.originalFluxTicks(0, 0) == expected);
    assert(*image.originalFluxTicks(0, 1) == farSide && *image.originalFluxTicks(1, 0) == neighbor);
    assert(image.saveDirty());
    const auto saved = read(path);
    assert(saved != bytes && std::search(saved.begin(), saved.end(), metadata.begin(), metadata.end()) != saved.end());
    pom2::Disk35Image loaded;
    assert(loaded.loadFile(path.string())); loaded.setWriteBackEnabled(true);
    // [B] MOOF / WOZ 2.1: every non-255 byte is a transition, the last one
    // included — a stream always closes on a transition at position 0. The
    // write erased the one at 0, so the saved loop is ROTATED to start on
    // its first transition (7): same intervals, same sub-cell times, and no
    // pulse invented at the seam (audit parite-flopimg-as_dsk-wozfdc,
    // constat 1). The IWM sees no index, so the rotation is invisible.
    const uint32_t shift = expected.front();
    auto rotated = expected;
    for (auto& t : rotated) t -= shift;
    assert(shift == 7 && rotated.front() == 0);
    assert(*loaded.originalFluxTicks(0, 0) == rotated && loaded.trackPeriod125ns(0, 0) == period);
    assert(*loaded.originalFluxTicks(0, 1) == farSide && *loaded.originalFluxTicks(1, 0) == neighbor);
    // A second save/reload preserves sub-cell times from the first capture.
    const int64_t more[] = {333};
    assert(loaded.writeFlux125ns(0, 0, 320, 340, more, 1, period));
    assert(loaded.saveDirty());
    assert(std::filesystem::file_size(path) == saved.size()); // reuse the existing FLUX allocation
    pom2::Disk35Image again; assert(again.loadFile(path.string())); again.setWriteBackEnabled(true);
    assert(std::binary_search(again.originalFluxTicks(0, 0)->begin(), again.originalFluxTicks(0, 0)->end(), 7 - shift));
    assert(std::binary_search(again.originalFluxTicks(0, 0)->begin(), again.originalFluxTicks(0, 0)->end(), 333));
    const int64_t newTrack[] = {123};
    assert(again.writeFlux125ns(2, 1, 0, 1000, newTrack, 1, 1000000));
    assert(again.saveDirty());
    pom2::Disk35Image formatted; assert(formatted.loadFile(path.string()));
    assert(formatted.trackPeriod125ns(2, 1) == 1000000);
    // One transition per revolution: the stream closes on it, so it reloads
    // at the seam (rotated from 123 to 0), one period apart as written.
    assert(*formatted.originalFluxTicks(2, 1) == std::vector<uint32_t>{0});
    // Entire-track rewrite refreshes the block projection from actual GCR.
    std::fill(payload.begin(), payload.end(), 0x5A);
    const auto newCells = encodeTrack(0, 0, payload.data()); const auto newTicks = ticks(newCells);
    assert(newCells.size() == tracks[0].size());
    assert(again.writeFlux125ns(0, 0, 0, period, newTicks.data(), int(newTicks.size()), period));
    assert(again.readBlock(0, block));
    assert(std::all_of(std::begin(block), std::end(block), [](uint8_t b) { return b == 0x5A; }));
    // The same track at another angle: one of block 0's data transitions sits
    // in the last half cell of the turn. It belongs to cell 0, not to none.
    {
        const int64_t middle = *std::find_if(newTicks.begin(), newTicks.end(), [](int64_t t) { return t >= 3000 * 16; });
        std::vector<int64_t> turned;
        for (auto t : newTicks) turned.push_back((t - middle - 3 + 2 * int64_t(period)) % period);
        std::sort(turned.begin(), turned.end());
        assert(turned.back() == int64_t(period) - 3);
        assert(again.writeFlux125ns(0, 0, 0, period, turned.data(), int(turned.size()), period));
        assert(again.readBlock(0, block));
        assert(std::all_of(std::begin(block), std::end(block), [](uint8_t b) { return b == 0x5A; }) &&
               "a transition in the last half cell of the turn was dropped");
        assert(again.writeFlux125ns(0, 0, 0, period, newTicks.data(), int(newTicks.size()), period));
    }
    // As a controller lays it: one bit every 14 IWM ticks, where the medium's
    // cell is 14.3. The blocks must read back, live and from the file.
    {
        const auto p3 = writeTemp(moof ? "pom2-write35-iwm.moof" : "pom2-write35-iwm.woz", bytes);
        pom2::Disk35Image img; assert(img.loadFile(p3.string())); img.setWriteBackEnabled(true);
        pom2::Sony35Drive head; head.setImage(&img); head.notifyMediaChange();
        std::vector<int64_t> stamps;
        for (size_t i = 0; i < newCells.size(); ++i) if (newCells[i]) stamps.push_back(int64_t(i) * 14);
        assert(int64_t(newCells.size()) * 14 < head.ticksPerRev());
        head.writeFlux(0, head.ticksPerRev(), stamps.data(), int(stamps.size()), 0, 14);
        const auto whole = [&](const pom2::Disk35Image& disk) {
            for (uint32_t b = 0; b < 12; ++b) {
                uint8_t got[512];
                if (!disk.readBlock(b, got) ||
                    !std::all_of(std::begin(got), std::end(got), [](uint8_t v) { return v == 0x5A; })) return false;
            }
            return true;
        };
        assert(whole(img) && "a track written at the IWM's bit period lost its blocks");
        assert(img.saveDirty());
        pom2::Disk35Image reloaded; assert(reloaded.loadFile(p3.string()));
        assert(whole(reloaded) && "... and after a save and a reload");
        std::filesystem::remove(p3);
    }
    // Real Sony/IWM write path updates capture data and reaches the file.
    pom2::Sony35Drive drive; drive.setImage(&again); drive.notifyMediaChange();
    const int64_t nativePeriod = drive.ticksPerRev();
    drive.writeFlux(0, nativePeriod, nullptr, 0, 0, 0);
    assert(again.originalFluxTicks(0, 0)->empty());
    assert(again.saveDirty());
    pom2::Disk35Image erased; assert(erased.loadFile(path.string()));
    // A track with NO transition cannot be written as a flux stream (its last
    // byte is always one): it comes back with the single closing pulse.
    assert(*erased.originalFluxTicks(0, 0) == std::vector<uint32_t>{0} &&
           *erased.originalFluxTicks(0, 1) == farSide);
    // Header and host notches still refuse physical writes.
    erased.setWriteBackEnabled(true); erased.setHostWriteProtected(true);
    assert(!erased.writeFlux125ns(0, 0, 0, 100, more, 1, period));
    auto protectedBytes = saved; protectedBytes[22] = 1;
    std::fill(protectedBytes.begin() + 8, protectedBytes.begin() + 12, 0); // CRC omitted, as permitted by the format.
    const auto protectedPath = writeTemp(moof ? "pom2-write35-locked.moof" : "pom2-write35-locked.woz", protectedBytes);
    pom2::Disk35Image locked; assert(locked.loadFile(protectedPath.string())); locked.setWriteBackEnabled(true);
    assert(locked.isWriteProtected() && !locked.writeFlux125ns(0, 0, 0, 100, more, 1, period));
    std::filesystem::remove(path); std::filesystem::remove(protectedPath);
    {   // STORAGE-012: phase 1 (under stateMutex) keeps a reference to the
        // track capture; the re-encode + CRC32 runs in phase 2, unlocked.
        const auto p2 = writeTemp(moof ? "pom2-write35-p2.moof" : "pom2-write35-p2.woz", bytes);
        pom2::Disk35Image img; assert(img.loadFile(p2.string())); img.setWriteBackEnabled(true);
        const int64_t first[] = {333};
        assert(img.writeFlux125ns(0, 0, 320, 340, first, 1, period));
        auto cap = img.takeWriteBack();
        assert(cap.valid && cap.bytes.empty() && cap.bitstream && "nothing serialised under the lock");
        const int64_t later[] = {555};
        assert(img.writeFlux125ns(0, 0, 540, 560, later, 1, period));   // copy-on-write: not in `cap`
        std::string err; assert(pom2::Disk35Image::commitWriteBack(std::move(cap), err));
        pom2::Disk35Image r1; assert(r1.loadFile(p2.string()));
        const auto* t1 = r1.originalFluxTicks(0, 0);
        assert(std::binary_search(t1->begin(), t1->end(), 333));
        assert(!std::binary_search(t1->begin(), t1->end(), 555) && "the capture moved after phase 1");
        assert(img.saveDirty());
        pom2::Disk35Image r2; assert(r2.loadFile(p2.string()));
        const auto* t2 = r2.originalFluxTicks(0, 0);
        assert(std::binary_search(t2->begin(), t2->end(), 555));
        std::filesystem::remove(p2);
    }
    if (!moof) {
        // Valid old short INFO can be read, but lacks the fields needed to
        // publish FLUX. It mounts write-protected (STORAGE-012): accepting
        // writes the serialiser must refuse kept the disk dirty for ever.
        auto old = bytes; old[16] = 44;
        std::copy_n("JUNK", 4, old.begin() + 64);
        old[68] = 8;
        std::fill(old.begin() + 69, old.begin() + 80, 0);
        const auto shortPath = writeTemp("pom2-write35-short-info.woz", old);
        pom2::SmartPortCard card(5);
        auto unit = std::make_unique<pom2::SmartPort35Unit>();
        assert(unit->loadImage(shortPath.string()));
        auto& medium = unit->image(); medium.setWriteBackEnabled(true);
        assert(medium.isWriteProtected() && "an unrewritable layout mounts protected");
        assert(!medium.writeFlux125ns(0, 0, 0, 100, more, 1, period));
        assert(!medium.hasUnsavedChanges());
        card.setUnit(0, std::move(unit));
        pom2::MountableMediaCard::PendingBayFlush pending; std::string error;
        assert(card.prepareFlushBay(0, pending, error) && !pending.valid && error.empty());
        assert(read(shortPath) == old);
        // Explicitly discard this synthetic fixture's rejected dirty state.
        medium.setWriteBackEnabled(false); std::filesystem::remove(shortPath);
    }
}
}
// A write to a track the capture does not have (TMAP $FF) must create it,
// through the drive as the firmware writes (bug hunt 2026-11-07): the cache
// for an absent MOOF / WOZ track was empty and Sony35Drive::writeFlux
// returned without a word.
void testWriteCreatesAbsentTrack(bool moof) {
    std::vector<std::vector<uint8_t>> tracks(160);
    std::vector<uint8_t> payload(12 * 512);
    for (int s = 0; s < 12; ++s) fillBlock(payload.data() + s * 512, s);
    tracks[2] = encodeTrack(1, 0, payload.data());     // track 0 head 0 absent
    auto bytes = buildWoz(tracks);
    if (moof) {
        std::memcpy(bytes.data(), "MOOF\xFF\x0A\x0D\x0A", 8);
        bytes[20] = 1; bytes[24] = 16;
    }
    const auto path = writeTemp(moof ? "pom2-absent35.moof" : "pom2-absent35.woz", bytes);
    pom2::Disk35Image image;
    assert(image.loadFile(path.string())); image.setWriteBackEnabled(true);
    assert(!image.isWriteProtected());
    assert(image.trackPeriod125ns(0, 0) == 0);          // absent before
    pom2::Sony35Drive drive; drive.setImage(&image); drive.notifyMediaChange();
    const int64_t period = drive.ticksPerRev();
    const int64_t fluxes[] = { period / 8, period / 4, period / 2 };
    drive.writeFlux(0, period, fluxes, 3, 0, 0);
    assert(image.trackPeriod125ns(0, 0) != 0 && "the write created no track");
    assert(image.originalFluxTicks(0, 0) && !image.originalFluxTicks(0, 0)->empty());
    assert(image.saveDirty());
    pom2::Disk35Image again; assert(again.loadFile(path.string()));
    assert(again.trackPeriod125ns(0, 0) != 0 && "the new track did not reach the file");
}
// A FLUX entry hides the TMAP entry of the same slot, and a reader without FLUX
// still follows that one: a write elsewhere must not take its descriptor.
void testHiddenTmapEntryKeepsItsTrack() {
    std::vector<std::vector<uint8_t>> tracks(160);
    std::vector<uint8_t> payload(12 * 512);
    for (int s = 0; s < 12; ++s) fillBlock(payload.data() + s * 512, s);
    tracks[0] = encodeTrack(0, 0, payload.data());
    auto bytes = buildWoz(tracks);
    bytes[88 + 1] = 0;                                  // head 1 is descriptor 0 too
    const auto path = writeTemp("pom2-hidden35.woz", bytes);
    const auto write = [&](int part) {   // a transition elsewhere each time, or nothing changes
        pom2::Disk35Image image;
        assert(image.loadFile(path.string())); image.setWriteBackEnabled(true);
        const int64_t period = image.trackPeriod125ns(0, 0), at[] = {period / part};
        assert(image.writeFlux125ns(0, 0, period / 6, period / 2, at, 1, period) && image.saveDirty());
        return read(path);
    };
    auto saved = write(3);                              // head 0 now has a FLUX track of its own
    const char id[] = {'F', 'L', 'U', 'X', char(0xF8), 1, 0, 0};
    const auto flux = std::search(saved.begin(), saved.end(), std::begin(id), std::end(id),
                                  [](uint8_t a, char b) { return a == uint8_t(b); });
    assert(flux != saved.end() && flux[8] != 0xFF && saved[88 + 1] == 0);
    flux[9] = flux[8];                                  // head 1: the same, over its TMAP entry
    std::fill_n(saved.begin() + 8, 4, uint8_t(0));      // no CRC
    std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(saved.data()), std::streamsize(saved.size()));
    const auto again = write(5);
    assert(again[88 + 1] == 0 && std::equal(saved.begin() + 256, saved.begin() + 264, again.begin() + 256));
    const size_t start = (saved[256] | saved[257] << 8) * 512u, size = (saved[258] | saved[259] << 8) * 512u;
    assert(size && std::equal(saved.begin() + start, saved.begin() + start + size, again.begin() + start));
}
int main() { testHiddenTmapEntryKeepsItsTrack(); test(false); test(true); testWriteCreatesAbsentTrack(false); testWriteCreatesAbsentTrack(true); }
