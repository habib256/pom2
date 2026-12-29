// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// adt_volumes — what the ADTPro Server does with the FILES it is given, as a
// user meets it (the findings of the 2026-12-09 user-perspective review):
//   * which file can be a VSDrive volume, and the words when it cannot: a
//     .2mg in ProDOS order is served — its header and what follows its blocks
//     kept, its "locked" flag honoured —, a DOS-order or nibble image is
//     refused by name;
//   * a volume whose notch is set while it is served is not written into;
//     the notch is refused from POM2 while a server holds the file;
//   * a diversion to a `.guest-…` copy is said (the engine's status notice
//     and its log), and the copy of a 2IMG is a 2IMG;
//   * closing the engine lands the writes still queued; an image that cannot
//     be written leaves one whole copy, and the other drive is saved;
//   * a disk the Apple sends under the name of a volume being served is
//     refused at the request;
//   * a disk folder that is not there is said at Start;
//   * the advice under an error follows what failed, not words in a path;
//   * pom2_adt's wav / unwav never write over their input or a protected
//     file, nor an existing one without --force;
//   * the serial devices listed for a cable, and the addresses shown for a
//     direct Ethernet cable.

#include "TestTempPath.h"
#include "AdtTestClient.h"
#include "EmulationController.h"
#include "HostAddresses.h"
#include "MediaNotch.h"
#include "SerialPort.h"
#include "ServedMediaFiles.h"
#include "StorageCoordinator.h"
#include "adtpro/AdtAdvice.h"
#include "adtpro/AdtEngine.h"
#include "adtpro/AdtLegacySettings.h"
#include "adtpro/AdtUdpEnvelope.h"
#include "adtpro/AdtVolumeClaim.h"
#include "adtpro/VsDriveProtocol.h"
#include "adtpro/pom2_adt_audio.h"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

#ifndef _WIN32
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;
using namespace adttest;
using namespace pom2;

namespace {

int g_fail = 0;
#define CHECK(cond) do { if (!(cond)) { \
    std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); ++g_fail; } } while (0)

void put32(Bytes& b, std::size_t at, uint32_t v)
{
    for (int i = 0; i < 4; ++i) b[at + static_cast<std::size_t>(i)] = static_cast<uint8_t>(v >> (8 * i));
}

/// A 2IMG file: the 64-byte header, `blocks` of data, a comment after them.
/// [B] 2IMG specification (field offsets in VsDriveProtocol.h).
Bytes twoImg(const Bytes& data, uint32_t format, bool locked, const std::string& comment = "kept")
{
    Bytes f(64, 0);
    std::memcpy(f.data(), "2IMG", 4);
    std::memcpy(f.data() + 4, "TEST", 4);
    f[8] = 64;
    f[10] = 1;
    put32(f, 12, format);
    put32(f, 16, locked ? 0x80000000u : 0u);
    put32(f, 20, static_cast<uint32_t>(data.size() / 512));
    put32(f, 24, 64);
    put32(f, 28, static_cast<uint32_t>(data.size()));
    put32(f, 32, static_cast<uint32_t>(64 + data.size()));
    put32(f, 36, static_cast<uint32_t>(comment.size()));
    f.insert(f.end(), data.begin(), data.end());
    f.insert(f.end(), comment.begin(), comment.end());
    return f;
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

Bytes talk(AdtEngine& e, const Bytes& in)
{
    e.feed(in.data(), in.size());
    Bytes out;
    CHECK(waitUntil([&] { e.take(out, 1 << 20, 0.0); return e.quiet(); }));
    e.take(out, 1 << 20, 0.0);
    return out;
}

Bytes vsRead(uint8_t drive, uint16_t block)
{
    Bytes r{0xC5, static_cast<uint8_t>(drive == 0 ? 0x01 : 0x05), static_cast<uint8_t>(block),
            static_cast<uint8_t>(block >> 8), 0};
    r[4] = static_cast<uint8_t>(r[0] ^ r[1] ^ r[2] ^ r[3]);
    return r;
}

Bytes vsWriteRequest(uint8_t drive, uint16_t block, const Bytes& data)
{
    Bytes r{0xC5, static_cast<uint8_t>(drive == 0 ? 0x02 : 0x04), static_cast<uint8_t>(block),
            static_cast<uint8_t>(block >> 8), 0};
    r[4] = static_cast<uint8_t>(r[0] ^ r[1] ^ r[2] ^ r[3]);
    uint8_t sum = 0;
    for (uint8_t b : data) sum ^= b;
    r.insert(r.end(), data.begin(), data.end());
    r.push_back(sum);
    return r;
}

/// The write request and whether the server answered "written".
bool vsWrite(AdtEngine& e, uint8_t drive, uint16_t block, const Bytes& data)
{
    const Bytes r = vsWriteRequest(drive, block, data);
    const Bytes out = talk(e, r);
    return out.size() == 5 && out[4] == r.back();
}

/// The `.guest-…` copies beside `image`.
std::vector<fs::path> guestCopies(const fs::path& image)
{
    std::vector<fs::path> out;
    const std::string stem = image.stem().string() + ".guest-";
    for (const auto& f : fs::directory_iterator(image.parent_path()))
        if (f.path().filename().string().rfind(stem, 0) == 0) out.push_back(f.path());
    return out;
}

#ifndef _WIN32
/// The handles this process has on `image` go read-only: every write fails
/// while the file stays the one that was opened, as when another Windows
/// program holds a lock on it. Returns how many.
int makeHandlesReadOnly(const fs::path& image)
{
    struct stat want{};
    if (::stat(image.c_str(), &want) != 0) return 0;
    int changed = 0;
    for (int fd = 3; fd < 256; ++fd) {
        struct stat st{};
        if (::fstat(fd, &st) != 0 || st.st_dev != want.st_dev || st.st_ino != want.st_ino) continue;
        const int ro = ::open(image.c_str(), O_RDONLY);
        if (ro < 0) continue;
        if (::dup2(ro, fd) == fd) ++changed;
        ::close(ro);
    }
    return changed;
}
#endif

bool layoutOk(const std::string& name, const Bytes& file, std::string* reason = nullptr)
{
    VsDriveProtocol::Layout l;
    std::string why;
    const bool ok = VsDriveProtocol::volumeLayout(name, file.data(), file.size(), file.size(), l, why);
    if (reason) *reason = why;
    return ok;
}

} // namespace

int main()
{
    const fs::path dir = pom2test::tempDir() / "pom2_adt_volumes_test";
    fs::remove_all(dir);
    fs::create_directories(dir / "folder");
    const Bytes blocks = pattern(40 * 512, 6);

    // ── Which file can be a drive, and the words when it cannot ─────────
    {
        std::string why;
        VsDriveProtocol::Layout l;
        CHECK(VsDriveProtocol::volumeLayout("x.po", blocks.data(), blocks.size(), blocks.size(), l, why) &&
              l.offset == 0 && l.blocks == 40 && !l.locked);
        CHECK(layoutOk("BIG.HDV", blocks));
        CHECK(!layoutOk("game.dsk", Bytes(143360, 0), &why) && why.find("DOS 3.3 sector order") != std::string::npos);
        CHECK(!layoutOk("game.DO", Bytes(143360, 0), &why) && why.find("DOS 3.3") != std::string::npos);
        CHECK(!layoutOk("game.nib", Bytes(232960, 0), &why) && why.find("nibble") != std::string::npos);
        CHECK(!layoutOk("game.woz", Bytes(1024, 0), &why) && why.find("flux") != std::string::npos);
        CHECK(!layoutOk("odd.po", Bytes(1000, 0), &why) && why.find("512-byte blocks") != std::string::npos);
        const Bytes good = twoImg(blocks, 1, false);
        CHECK(VsDriveProtocol::volumeLayout("a.2mg", good.data(), good.size(), good.size(), l, why) &&
              l.offset == 64 && l.blocks == 40 && !l.locked);
        const Bytes lockedImg = twoImg(blocks, 1, true);
        CHECK(VsDriveProtocol::volumeLayout("a.2mg", lockedImg.data(), lockedImg.size(), lockedImg.size(), l, why) && l.locked);
        // A 2IMG whose data length is 0 is sized by its block count (TwoImgHeader.h).
        Bytes noLength = good;
        put32(noLength, 28, 0);
        std::memcpy(noLength.data() + 4, "WOOF", 4);
        CHECK(VsDriveProtocol::volumeLayout("a.2mg", noLength.data(), noLength.size(), noLength.size(), l, why) && l.blocks == 40);
        // The 52-byte header some tools write.
        Bytes shortHeader = good;
        shortHeader.erase(shortHeader.begin() + 52, shortHeader.begin() + 64);
        shortHeader[8] = 52;
        put32(shortHeader, 24, 52);
        CHECK(VsDriveProtocol::volumeLayout("a.2mg", shortHeader.data(), shortHeader.size(), shortHeader.size(), l, why) &&
              l.offset == 52 && l.blocks == 40);
        CHECK(!layoutOk("a.2mg", twoImg(Bytes(143360, 0), 0, false), &why) && why.find("DOS 3.3 sector order") != std::string::npos);
        CHECK(!layoutOk("a.2mg", twoImg(blocks, 2, false), &why) && why.find("nibbles") != std::string::npos);
        Bytes cut = good;
        cut.resize(64 + 512);   // the header promises 40 blocks
        CHECK(!layoutOk("a.2mg", cut, &why) && why.find("damaged") != std::string::npos);
        CHECK(!layoutOk("a.2mg", blocks, &why) && why.find("no 2IMG header") != std::string::npos);
        // A 2IMG under another name is read as one all the same.
        CHECK(layoutOk("renamed.po", good));
        // On disk.
        put(dir / "a.dsk", Bytes(143360, 0));
        CHECK(VsDriveProtocol::volumeProblem((dir / "a.dsk").string()).find("DOS 3.3") != std::string::npos);
        CHECK(VsDriveProtocol::volumeProblem((dir / "none.po").string()) == "does not exist.");
        CHECK(VsDriveProtocol::volumeProblem((dir / "folder").string()) == "is not a file.");
        put(dir / "ok.2mg", good);
        CHECK(VsDriveProtocol::volumeProblem((dir / "ok.2mg").string()).empty());
    }

    // ── A .2mg served: its blocks at their offset, the rest of the file kept
    {
        const fs::path vol = dir / "disk.2mg", lockedVol = dir / "locked.2mg";
        const Bytes file = twoImg(blocks, 1, false, "a comment after the blocks");
        put(vol, file);
        put(lockedVol, twoImg(blocks, 1, true));
        AdtEngine e;
        AdtEngine::Config cfg;
        cfg.volumes = {vol.string(), lockedVol.string()};
        std::string err;
        CHECK(e.open(cfg, err));
        const Bytes got = talk(e, vsRead(0, 3));
        CHECK(got.size() == 518 && std::equal(got.begin() + 5, got.begin() + 517, blocks.begin() + 3 * 512));
        const Bytes fresh = pattern(512, 90);
        CHECK(vsWrite(e, 0, 7, fresh));
        const Bytes back = talk(e, vsRead(0, 7));
        CHECK(back.size() == 518 && std::equal(fresh.begin(), fresh.end(), back.begin() + 5));
        CHECK(talk(e, vsRead(0, 40)).size() == 5);                // past its 40 blocks: an error, no data
        // The 2IMG's own lock: read, not written — whatever the file's bit.
        CHECK(e.vsDriveReadOnly(1) && !e.vsDriveReadOnly(0));
        CHECK(!vsWrite(e, 1, 2, fresh));
        e.close();
        const Bytes after = slurp(vol);
        CHECK(after.size() == file.size());
        CHECK(std::equal(file.begin(), file.begin() + 64, after.begin()));                       // the header
        CHECK(std::equal(file.end() - 26, file.end(), after.end() - 26));                        // the comment
        CHECK(std::equal(fresh.begin(), fresh.end(), after.begin() + 64 + 7 * 512));             // the block
        CHECK(std::equal(file.begin() + 64, file.begin() + 64 + 7 * 512, after.begin() + 64));   // its neighbours
        CHECK(slurp(lockedVol) == twoImg(blocks, 1, true));
        // What cannot be served is refused at open, in words.
        put(dir / "dos.dsk", Bytes(143360, 0));
        cfg.volumes = {(dir / "dos.dsk").string(), ""};
        CHECK(!e.open(cfg, err) && err.rfind("Drive 1: ", 0) == 0 && err.find("DOS 3.3 sector order") != std::string::npos);
    }

    // ── A file changed by another program: the copy, and the notice ─────
    {
        const fs::path vol = dir / "changed.2mg";
        put(vol, twoImg(blocks, 1, false));
        std::vector<std::string> said;
        AdtEngine e;
        AdtEngine::Config cfg;
        cfg.volumes = {vol.string(), ""};
        std::string err;
        CHECK(e.open(cfg, err, [&said](const std::string& line) { said.push_back(line); }));
        CHECK(e.status().notices == 0 && e.status().notice.empty());
        Bytes other = twoImg(pattern(40 * 512, 77), 1, false);
        put(vol, other);                                           // another program rewrites it
        const Bytes fresh = pattern(512, 91);
        CHECK(vsWrite(e, 0, 1, fresh));
        CHECK(waitUntil([&] { return e.status().notices != 0; }));
        const AdtEngine::Status st = e.status();
        CHECK(st.notices == 1);
        const std::string copy = e.vsDrivePath(0);
        CHECK(copy != vol.string() && copy.find(".guest-") != std::string::npos);
        CHECK(st.notice.find("Drive 1") != std::string::npos && st.notice.find(copy) != std::string::npos &&
              st.notice.find("changed.2mg") != std::string::npos);
        bool logged = false;
        for (const std::string& line : said) logged = logged || line == st.notice;
        CHECK(logged);
        e.close();
        CHECK(slurp(vol) == other);                                // left as the other program wrote it
        const Bytes saved = slurp(fs::path(copy));
        CHECK(saved.size() == other.size() && std::memcmp(saved.data(), "2IMG", 4) == 0);   // the copy is a 2IMG
        CHECK(std::equal(fresh.begin(), fresh.end(), saved.begin() + 64 + 512));
        CHECK(std::equal(blocks.begin(), blocks.begin() + 512, saved.begin() + 64));        // the volume as the Apple saw it
    }

    // ── The notch set while served: nothing more is written into the file
    {
        const fs::path vol = dir / "notched.po";
        put(vol, blocks);
        AdtEngine e;
        AdtEngine::Config cfg;
        cfg.volumes = {vol.string(), ""};
        std::string err;
        CHECK(e.open(cfg, err));
        const Bytes first = pattern(512, 92), second = pattern(512, 93);
        CHECK(vsWrite(e, 0, 2, first));
        CHECK(waitUntil([&] { return e.quiet(); }));
        CHECK(setMediaNotch(vol.string(), true, err));            // from outside POM2's own tick
        const Bytes atNotch = slurp(vol);
        CHECK(std::equal(first.begin(), first.end(), atNotch.begin() + 2 * 512));
        CHECK(vsWrite(e, 0, 3, second));                           // the Apple is not refused…
        CHECK(waitUntil([&] { return e.status().notices != 0; }));
        CHECK(e.status().notices == 1 && e.status().notice.find("write-protected") != std::string::npos);
        const std::string copy = e.vsDrivePath(0);
        e.close();
        CHECK(slurp(vol) == atNotch);                              // …and the protected file is untouched
        CHECK(mediaFileIsReadOnly(vol.string()));
        const Bytes saved = slurp(fs::path(copy));
        CHECK(saved.size() == blocks.size() && std::equal(second.begin(), second.end(), saved.begin() + 3 * 512));
        CHECK(setMediaNotch(vol.string(), false, err));
    }

    // ── Close with writes still queued: they land in the images, with no
    //    copy (the end of a Windows session relies on it) ────────────────
    {
        const fs::path a = dir / "land_a.po", b = dir / "land_b.po";
        const Bytes empty(200 * 512, 0), full = pattern(200 * 512, 41);
        put(a, empty);
        put(b, empty);
        AdtEngine e;
        AdtEngine::Config cfg;
        cfg.volumes = {a.string(), b.string()};
        std::string err;
        CHECK(e.open(cfg, err));
        Bytes line;
        for (uint16_t n = 0; n < 200; ++n)
            for (uint8_t d = 0; d < 2; ++d) {
                const Bytes w = vsWriteRequest(d, n, Bytes(full.begin() + n * 512, full.begin() + n * 512 + 512));
                line.insert(line.end(), w.begin(), w.end());
            }
        e.feed(line.data(), line.size());                          // all answered, few in the files yet
        e.close();
        CHECK(slurp(a) == full && slurp(b) == full);
        CHECK(guestCopies(a).empty() && guestCopies(b).empty());
    }

#ifndef _WIN32
    // ── The same with an image that cannot be written: one whole copy, the
    //    image untouched, no second copy; the OTHER drive's writes land in
    //    its image (they were dropped from the queue and rescued too) ─────
    {
        const fs::path bad = dir / "unsavable.po", good = dir / "savable.po";
        const Bytes before = pattern(40 * 512, 43);
        put(bad, before);
        put(good, before);
        const Bytes one = pattern(512, 44), two = pattern(512, 45);
        {
            AdtEngine e;
            AdtEngine::Config cfg;
            cfg.volumes = {bad.string(), good.string()};
            std::string err;
            CHECK(e.open(cfg, err));
            CHECK(makeHandlesReadOnly(bad) == 1);
            Bytes line = vsWriteRequest(0, 3, one);
            for (const Bytes& w : {vsWriteRequest(1, 5, one), vsWriteRequest(0, 9, two), vsWriteRequest(1, 6, two)})
                line.insert(line.end(), w.begin(), w.end());
            e.feed(line.data(), line.size());
            e.close();
            CHECK(guestCopies(bad).size() == 1);
            e.close();                                             // the session end, then the quit
        }                                                          // and the destructor
        const auto with = [&](std::size_t first, std::size_t second) {
            Bytes v = before;
            std::copy(one.begin(), one.end(), v.begin() + static_cast<std::ptrdiff_t>(first * 512));
            std::copy(two.begin(), two.end(), v.begin() + static_cast<std::ptrdiff_t>(second * 512));
            return v;
        };
        const auto copies = guestCopies(bad);
        CHECK(copies.size() == 1 && slurp(copies[0]) == with(3, 9));
        CHECK(slurp(bad) == before);
        CHECK(slurp(good) == with(5, 6));
        CHECK(guestCopies(good).empty());
    }
#endif

    // ── POM2's own Write-protected tick refuses a file being served ─────
    {
        const fs::path vol = dir / "served.po";
        put(vol, blocks);
        EmulationController controller(AudioDevice::OutputMode::Offline);
        StorageCoordinator storage;
        AdtVolumeClaim claim;
        std::string err;
        CHECK(claim.claim({vol.string(), ""}, "the ADTPro Server (Tools > ADTPro Server), for a real Apple II", err));
        const auto refused = storage.setMediaNotch(controller, vol.string(), true);
        CHECK(!refused.ok && refused.error.find("is being served by the ADTPro Server") != std::string::npos &&
              refused.error.find("for a real Apple II") != std::string::npos);
        CHECK(!mediaFileIsReadOnly(vol.string()));
        claim.release();
        CHECK(storage.setMediaNotch(controller, vol.string(), true).ok && mediaFileIsReadOnly(vol.string()));
        CHECK(storage.setMediaNotch(controller, vol.string(), false).ok);
    }

    // ── A volume ANOTHER POM2 serves is refused by its "served" lock, which
    //    that server takes on the image's canonical form too (a lock held by
    //    hand here, as the other process holds it): through the file's own
    //    name and through a link. Its plain lock is on the name IT used, so
    //    the claim's other checks passed (bug hunt 2026-12-22) ─────
    {
        const fs::path vol = dir / "served_elsewhere.po";
        put(vol, blocks);
        std::error_code ec;
        const std::string real = pom2::utf8(fs::weakly_canonical(vol, ec));
        MediaFileLock otherServer(real + kServedLockSuffix);
        if (!otherServer.locked()) {
            std::puts("note: no lock folder here, the served-elsewhere claim is skipped");
        } else {
            AdtVolumeClaim claim;
            std::string err;
            CHECK(!claim.claim({pom2::utf8(vol), ""}, "the test server", err) &&
                  err.find("another POM2") != std::string::npos);
            const fs::path link = dir / "served_elsewhere_link.po";
            fs::remove(link, ec);
            fs::create_symlink(vol.filename(), link, ec);
            if (ec) {
                std::printf("note: skipped: no symbolic link here (%s)\n", ec.message().c_str());
            } else {
                err.clear();
                CHECK(!claim.claim({"", pom2::utf8(link)}, "the test server", err) &&
                      err.find("another POM2") != std::string::npos);
                fs::remove(link, ec);
            }
            CHECK(!claim.holds({pom2::utf8(vol), ""}));
        }
    }

    // ── A disk sent under the name of a side file a drive or a diverted
    //    VSDrive saves into (a `.guest-…` copy): refused like the volume
    //    itself (bug hunt 2026-12-09: it replaced the guest's writes) ─────
    {
        const fs::path side = dir / "folder" / "SIDE.po";
        put(side, blocks);
        const auto holder = std::make_shared<int>(0);
        holdMediaSideFile(side.string(), holder);
        AdtEngine e;
        AdtEngine::Config cfg;
        cfg.folder = (dir / "folder").string();
        std::string err;
        CHECK(e.open(cfg, err));
        CHECK((talk(e, request(0xD0, "SIDE", {40, 0})) == Bytes{0x02}));
        talk(e, home());
        e.close();
        CHECK(slurp(side) == blocks);
        unholdMediaSideFile(side.string(), holder);
    }

    // ── A disk sent under the name of a volume being served ─────────────
    {
        const fs::path vol = dir / "folder" / "VOL.po";
        put(vol, blocks);
        std::vector<std::string> said;
        AdtEngine e;
        AdtEngine::Config cfg;
        cfg.folder = (dir / "folder").string();
        cfg.volumes = {vol.string(), ""};
        std::string err;
        CHECK(e.open(cfg, err, [&said](const std::string& line) { said.push_back(line); }));
        CHECK((talk(e, request(0xD0, "VOL", {40, 0})) == Bytes{0x02}));       // "unable to write"
        bool logged = false;
        for (const std::string& line : said)
            logged = logged || (line.find("Receive VOL") != std::string::npos &&
                                line.find("VSDrive volume being served") != std::string::npos);
        CHECK(logged);
        CHECK((talk(e, request(0xD0, "OTHER", {40, 0})) == Bytes{0x00}));     // another name is taken
        talk(e, home());
        e.close();
        CHECK(slurp(vol) == blocks);
        // A folder that is not there is said at Start.
        cfg.volumes = {"", ""};
        cfg.folder = (dir / "nowhere").string();
        CHECK(!e.open(cfg, err) && err.rfind("The disk folder ", 0) == 0 && err.find("does not exist") != std::string::npos);
        cfg.folder = vol.string();
        CHECK(!e.open(cfg, err) && err.find("is a file, not a folder") != std::string::npos);
    }

    // ── The advice follows what failed ──────────────────────────────────
    {
        using K = AdtCableKind;
        const auto step2 = [](const std::string& a) { return a.find("step 2") != std::string::npos; };
        // A missing volume on a SERIAL cable: the file, not the adapter —
        // and a path with "audio", "input", "baud" in it changes nothing.
        const std::string missing = "Cannot open VSDrive 1: /Users/x/audio input/baud/games.po";
        for (K k : {K::Serial, K::Ethernet, K::Cassette}) {
            CHECK(step2(adtAdviceFor(missing, k, false)) && adtAdviceFor(missing, k, false).find("adapter") == std::string::npos &&
                  adtAdviceFor(missing, k, false).find("sound") == std::string::npos);
            CHECK(step2(adtAdviceFor("Drive 2: /d/x.dsk is a floppy image in DOS 3.3 sector order (.dsk): …", k, true)));
            CHECK(adtAdviceFor("The disk folder /gone does not exist.", k, false).find("disk folder again in step 2") != std::string::npos);
            CHECK(adtAdviceFor("/d/a.po is mounted in the emulator: eject it there first.", k, false).find("Eject") == 0);
            CHECK(adtAdviceFor("/d/a.po is on both drives: one image, one drive.", k, false).find("different file") != std::string::npos);
            CHECK(adtAdviceFor("/d/a.po is already served by pom2_adt.", k, false).find("other server") != std::string::npos);
        }
        // The cable's own causes, each on its cable only.
        CHECK(adtAdviceFor("the serial device went away: Device not configured", K::Serial, false).find("unplugged") != std::string::npos);
        CHECK(adtAdviceFor("open /dev/cu.x: Input/output error", K::Serial, false).find("adapter") != std::string::npos);
        CHECK(adtAdviceFor("open /dev/cu.x: Input/output error", K::Serial, false).find("sound") == std::string::npos);
        CHECK(adtAdviceFor("open /dev/cu.x: Input/output error", K::Serial, false).find("Port name") != std::string::npos);
        CHECK(adtAdviceFor("could not set 230400 baud: Invalid argument", K::Serial, false).find("speed") != std::string::npos);
        CHECK(adtAdviceFor("could not bind UDP 0.0.0.0:6502: Address already in use", K::Ethernet, false).find("Another program") == 0);
        CHECK(adtAdviceFor("could not bind UDP 0.0.0.0:80: Permission denied", K::Ethernet, false).find("6502") != std::string::npos);
        CHECK(adtAdviceFor("could not bind UDP 0.0.0.0:80: Permission denied", K::Ethernet, false).find("Another program") == std::string::npos);
        CHECK(adtAdviceFor("the UDP socket failed: Network is down", K::Ethernet, false).find("network port stopped") != std::string::npos);
        CHECK(adtAdviceFor("the default audio input could not be opened (is there one?)", K::Cassette, false).find("sound devices") != std::string::npos);
        CHECK(adtAdviceFor("the audio input \"USB\" went away", K::Cassette, false).find("unplugged") != std::string::npos);
        CHECK(adtAdviceFor("That network card is gone (the machine changed).", K::Ethernet, true).find("The Apple II in POM2 changed") == 0);
        // A restart at launch that failed on a file: the file's advice.
        CHECK(step2(adtAdviceFor("The ADTPro server saved for the serial port in slot 2 did not start: "
                                 "Cannot open VSDrive 1: /gone/hd.po", K::Serial, true)));
        CHECK(adtAdviceFor("That serial port is gone (the machine changed).", K::Serial, true).find("serial port again") != std::string::npos);
    }

    // ── pom2_adt wav / unwav: what they refuse to write over ────────────
    {
        const fs::path in = dir / "recording.wav", other = dir / "other.bin", locked = dir / "locked.bin";
        put(in, Bytes(100, 1));
        put(other, Bytes(10, 2));
        put(locked, Bytes(10, 3));
        std::string err;
        CHECK(adtOutputRefusal(in.string(), in.string(), false).find("the input file itself") != std::string::npos);
        CHECK(adtOutputRefusal(in.string(), in.string(), true).find("the input file itself") != std::string::npos);   // --force too
        CHECK(adtOutputRefusal(other.string(), in.string(), false).find("--force replaces it") != std::string::npos);
        CHECK(adtOutputRefusal(other.string(), in.string(), true).empty());
        CHECK(setMediaNotch(locked.string(), true, err));
        CHECK(adtOutputRefusal(locked.string(), in.string(), true).find("write-protected") != std::string::npos);
        CHECK(setMediaNotch(locked.string(), false, err));
        CHECK(adtOutputRefusal((dir / "no" / "such" / "out.wav").string(), in.string(), false).find("does not exist") != std::string::npos);
        CHECK(adtOutputRefusal((dir / "folder").string(), in.string(), true).find("is a folder") != std::string::npos);
        CHECK(adtOutputRefusal((dir / "new.wav").string(), in.string(), false).empty());
        CHECK(adtOutputRefusal((dir / "new.wav").string(), "", false).empty());
    }

    // ── pom2_adt wav --file: the file must end below $C000, where the
    //    Monitor's R stores with STA (A1L,X) ($FF19) — from $C000 up a byte
    //    hits a soft switch, then ROM. It accepted anything below $10000
    //    (bug hunt 2026-12-22) ───────────────────────────────────────────
    {
        const fs::path bin = dir / "eight.bin", wav = dir / "eight.wav";
        put(bin, Bytes(8192, 0x5A));
        const auto run = [&](const char* load) {
            std::string a0 = "pom2_adt", a1 = "wav", a2 = "--file", a3 = bin.string(), a4 = "--load", a5 = load,
                        a6 = "--out", a7 = wav.string();
            char* argv[] = {a0.data(), a1.data(), a2.data(), a3.data(), a4.data(), a5.data(), a6.data(), a7.data()};
            std::string why;
            return adtWavCommand(8, argv, why);
        };
        CHECK(run("B000") == 1 && !fs::exists(wav));   // $B000 + 8 KiB runs past $BFFF
        CHECK(run("C000") == 2 && !fs::exists(wav));   // no address from $C000 up
        CHECK(run("0800") == 0 && fs::exists(wav));
        fs::remove(wav);
    }

    // ── The devices listed for a serial cable (macOS names) ─────────────
    {
        CHECK(SerialPort::isCableDeviceName("cu.usbserial-1420") && SerialPort::isCableDeviceName("cu.KeySerial1") &&
              SerialPort::isCableDeviceName("cu.PL2303-00002014") && SerialPort::isCableDeviceName("cu.usbmodem14201") &&
              SerialPort::isCableDeviceName("cu.wchusbserial1410"));
        CHECK(!SerialPort::isCableDeviceName("cu.Bluetooth-Incoming-Port") && !SerialPort::isCableDeviceName("cu.debug-console") &&
              !SerialPort::isCableDeviceName("cu.wlan-debug") && !SerialPort::isCableDeviceName("tty.usbserial-1420") &&
              !SerialPort::isCableDeviceName("ttyUSB0"));
        // What a window may choose by itself: an adapter by its name, not a
        // paired Bluetooth device (macOS lists both under /dev/cu.*).
        CHECK(SerialPort::isLikelyAdapter("/dev/cu.usbserial-1420") && SerialPort::isLikelyAdapter("/dev/cu.KeySerial1") &&
              SerialPort::isLikelyAdapter("/dev/cu.PL2303-00002014") && SerialPort::isLikelyAdapter("/dev/cu.SLAB_USBtoUART") &&
              SerialPort::isLikelyAdapter("/dev/ttyUSB0") && SerialPort::isLikelyAdapter("/dev/ttyS0") &&
              SerialPort::isLikelyAdapter("COM3"));
        CHECK(!SerialPort::isLikelyAdapter("/dev/cu.JoyXtra-4B9C") && !SerialPort::isLikelyAdapter("/dev/cu.AirPods-Pro"));
        // The live list never throws, and what the FujiNet panel lists is in it.
        const auto cables = SerialPort::enumerateCables();
        for (const auto& p : SerialPort::enumerate()) {
            bool found = false;
            for (const auto& c : cables) found = found || c.path == p.path;
            CHECK(found);
        }
    }

    // ── Coming from v1.3.1: the VSDrive files saved per serial card ─────
    {
        Settings s;
        CHECK(adtLegacyVsDrive(s).slot == 0);
        s.setString("vsdrive_path1_slot3", "/d/first.po");               // typed, never started
        s.setString("vsdrive_path1_slot5", "/d/a.po");
        s.setString("vsdrive_path2_slot5", "/d/b.hdv");
        s.setBool("vsdrive_read_only2_slot5", true);
        AdtLegacyVsDrive old = adtLegacyVsDrive(s);
        CHECK(old.slot == 3 && old.volumes[0] == "/d/first.po" && old.volumes[1].empty());
        s.setBool("vsdrive_enabled_slot5", true);                        // the one that runs wins
        old = adtLegacyVsDrive(s);
        CHECK(old.slot == 5 && old.volumes[0] == "/d/a.po" && old.volumes[1] == "/d/b.hdv" &&
              !old.readOnly[0] && old.readOnly[1]);
        // Once the window saved its own choice — even "no drive" — the old
        // keys are no longer its drafts.
        s.setString("adtpro_volume1", "");
        CHECK(adtLegacyVsDrive(s).slot == 0);
    }

    // ── A direct Ethernet cable: the self-assigned address ──────────────
    {
        CHECK(isLinkLocalAddress(0xA9FE0A0B) && isLinkLocalAddress(0xA9FEFFFE));
        CHECK(!isLinkLocalAddress(0xA9FD0001) && !isLinkLocalAddress(0xC0A80101) && !isLinkLocalAddress(0x7F000001));
        CHECK(!isLanAddress(0xA9FE0A0B));                          // shown apart, labelled
        CHECK(adtudp::isPrivateAddress(0xA9FE0A0B));               // and the server answers it
        for (const std::string& a : hostLinkLocalAddresses()) CHECK(a.rfind("169.254.", 0) == 0);
    }

    std::error_code ec;
    fs::remove_all(dir, ec);
    if (g_fail) { std::fprintf(stderr, "%d check(s) failed\n", g_fail); return 1; }
    std::printf("adt_volumes: OK\n");
    return 0;
}
