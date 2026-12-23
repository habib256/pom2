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

// pom2_corpus — the compatibility corpus, headless (VALIDATION-006).
//
// Boots every title of a manifest on its profile through the SDK facade
// (`pom2::Core`, include/pom2/core.hpp — the same machine a library consumer
// gets, single-threaded, cycle-reproducible), plays its script of keys and
// emulated seconds, hashes the frame at each `check`, compares with the
// recorded expectation and prints a pass rate. `--bless` records the frames
// instead. Format and workflow: tests/corpus/README.md.
//
// What a hash is: `Core::renderFrame()`, POM2's composite colour table on the
// CPU, of the last video frame the beam finished — beam-raced splits
// included. It is technical evidence that a frame did or did not change, not
// the picture the application shows (docs/SDK.md § Rendering), and it is a
// function of the firmware as much as of POM2: every expectation carries the
// fingerprint of the dumps that produced it, and a run with other dumps skips
// the title with that reason instead of failing it.
//
// Media are COPIED to a scratch directory before they are mounted, so a guest
// that writes never touches the tree (CLAUDE.md: media write by default).
// A title whose media or firmware is absent is skipped with the reason, never
// failed. Exit: 0 = nothing failed, 1 = a check changed or is unrecorded, a
// setup failed; 2 = usage or manifest error, an expectations file that cannot
// be read, a bless or a report that cannot be written; 77 = no title could run.

#include "AtomicFileReplace.h"
#include "BurstMonitor.h"
#include "CorpusManifest.h"
#include "CpuClock.h"
#include "ResourcePaths.h"
#include "Sha256.h"
#include "SystemProfile.h"

#include <pom2/core.hpp>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#if !defined(_WIN32)
#include <unistd.h>
#else
#include <process.h>
#endif

// stb's PNG writer for --frames. Its own sprintf is not ours to fix.
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#endif
// UTF-8 file names on Windows too (Utf8Path.h): stb converts them to UTF-16.
#define STBIW_WINDOWS_UTF8
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"
#include "Utf8Path.h"
#include "Utf8Args.h"
#if defined(__clang__) || defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
#include "PngFile.h"

namespace fs = std::filesystem;
using pom2::corpus::Device;
using pom2::corpus::Step;
using pom2::corpus::Title;

namespace {

void usage()
{
    std::fprintf(stderr,
        "Usage: pom2_corpus [options]\n"
        "\n"
        "  --manifest FILE   titles to run      (default tests/corpus/corpus.manifest)\n"
        "  --expected FILE   recorded frames    (default tests/corpus/corpus.expected)\n"
        "  --root DIR        media paths are relative to it (default: the current\n"
        "                    directory, i.e. run it from the source tree)\n"
        "  --tag TAG         only the titles carrying TAG (e.g. ci)\n"
        "  --title ID        only that title (repeatable)\n"
        "  --bless           record this run's frames into --expected instead of\n"
        "                    comparing (only the titles that ran are replaced)\n"
        "  --report FILE.md  write the result as a Markdown table (docs/audits/)\n"
        "  --frames DIR      write every checked frame as DIR/<title>__<check>.png\n"
        "  --video DIR       write EVERY video frame of each title, in emulated time,\n"
        "                    as DIR/<title>/NNNNN.png with frames.txt (index, hash);\n"
        "                    each check must equal the last frame written. With\n"
        "                    ffmpeg on the PATH, also DIR/<title>.mp4\n"
        "  --list            print the titles and exit\n"
        "\n"
        "Exit 0: nothing failed. 1: a frame changed, is unrecorded, or a setup\n"
        "failed. 2: usage or manifest error, an expectations file that cannot be\n"
        "read, a bless or a report that cannot be written. 77: no title could run.\n");
}

bool readFile(const fs::path& p, std::vector<std::uint8_t>& out)
{
    std::ifstream in(p, std::ios::binary);
    if (!in) return false;
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return true;
}

/// The recorded frames, line endings as '\n'. Only an ABSENT file is an empty
/// baseline (the first bless): one that is there and cannot be read whole is
/// false. Taken as empty, a bless replaced it with the titles that ran and
/// lost every other line.
bool readExpected(const fs::path& p, std::string& text)
{
    text.clear();
    std::error_code ec;
    const fs::file_status st = fs::status(p, ec);
    if (st.type() == fs::file_type::not_found) return true;
    if (!fs::exists(st) || fs::is_directory(st)) return false;
    std::ifstream in(p, std::ios::binary);
    if (!in) return false;
    text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    if (in.bad()) return false;
    // A read error ends the stream like an end of file (libc++): the size tells.
    if (fs::is_regular_file(st)) {
        const auto size = fs::file_size(p, ec);
        if (ec || text.size() < size) return false;
    }
    text.erase(std::remove(text.begin(), text.end(), '\r'), text.end());
    return true;
}

std::optional<pom2::SystemProfile> profileFor(const std::string& key)
{
    for (pom2::SystemProfile p : pom2::allProfiles())
        if (pom2::profileKey(p) == key) return p;
    return std::nullopt;
}

pom2::Machine machineFor(pom2::SystemProfile p)
{
    using P = pom2::SystemProfile;
    switch (p) {
    case P::AppleII:               return pom2::Machine::AppleII;   // its own burst gate
    case P::AppleIIPlus:           return pom2::Machine::AppleIIPlus;
    case P::AppleIIeUnenhanced:
    case P::AppleIIeUnenhancedPAL: return pom2::Machine::AppleIIe;
    case P::AppleIIe:
    case P::AppleIIePAL:           return pom2::Machine::AppleIIeEnhanced;
    case P::AppleIIc:
    case P::AppleIIcPAL:           return pom2::Machine::AppleIIc;
    case P::AppleIIcPlus:          return pom2::Machine::AppleIIcPlus;
    }
    return pom2::Machine::AppleIIPlus;
}

// The firmware a title ran on: every dump loaded, by name and content. The
// short form goes into the expectations; the list goes into the report.
struct Firmware {
    std::string concatenated;
    std::vector<std::string> names;
    void add(const std::string& path, const std::vector<std::uint8_t>& bytes)
    {
        const std::string name = pom2::utf8(pom2::fsPath(path).filename());
        names.push_back(name);
        concatenated += name + "=" + pom2::sha256Hex(bytes.data(), bytes.size()) + ";";
    }
    std::string fingerprint() const
    {
        const auto* p = reinterpret_cast<const std::uint8_t*>(concatenated.data());
        return pom2::sha256Hex(p, concatenated.size()).substr(0, 12);
    }
};

// First probe that resolves, read whole. "" when none does.
std::string firstResource(const std::vector<std::string>& probes,
                          std::vector<std::uint8_t>& bytes)
{
    for (const std::string& rel : probes) {
        const std::string p = pom2::findResource(rel);
        if (!p.empty() && readFile(pom2::fsPath(p), bytes)) return p;
    }
    return {};
}

enum class Outcome { Pass, Fail, New, Skip };

struct CheckResult {
    std::string name;
    std::string hash;
    enum class State { Match, Changed, Unrecorded } state = State::Unrecorded;
};

struct TitleResult {
    const Title* title = nullptr;
    Outcome outcome = Outcome::Skip;
    std::string reason;
    std::string firmware;
    std::vector<std::string> firmwareFiles;
    std::vector<CheckResult> checks;
    bool completed = false; // every script step ran, independent of frame matches
    double seconds = 0;   // emulated
    double wall = 0;      // host seconds
    int videoFrames = 0;  // --video: frames written
    std::string videoMp4; // --video: the MP4, when ffmpeg made one
};

const char* outcomeName(Outcome o)
{
    switch (o) {
    case Outcome::Pass: return "PASS";
    case Outcome::Fail: return "FAIL";
    case Outcome::New:  return "NEW";
    case Outcome::Skip: return "SKIP";
    }
    return "?";
}

struct Options {
    fs::path manifest = "tests/corpus/corpus.manifest";
    fs::path expected = "tests/corpus/corpus.expected";
    fs::path root = ".";
    std::string tag;
    std::vector<std::string> only;
    bool bless = false;
    bool list = false;
    fs::path report;
    fs::path frames;
    fs::path video;   // UI-021: every video frame of each title
};

fs::path scratchDir()
{
    std::error_code ec;
    fs::path base = fs::temp_directory_path(ec);
    if (ec) base = ".";
#if defined(_WIN32)
    const long pid = static_cast<long>(_getpid());
#else
    const long pid = static_cast<long>(getpid());
#endif
    return base / pom2::fsPath("pom2_corpus_" + std::to_string(pid));
}

TitleResult runTitle(const Title& t, const Options& opt,
                     const pom2::corpus::Expectations& expected,
                     const fs::path& scratch)
{
    TitleResult r;
    r.title = &t;
    const auto wallStart = std::chrono::steady_clock::now();
    auto skip = [&](std::string why) { r.outcome = Outcome::Skip; r.reason = std::move(why); return r; };
    auto fail = [&](std::string why) { r.outcome = Outcome::Fail; r.reason = std::move(why); return r; };

    const pom2::SystemProfile profile = *profileFor(t.profile);
    const pom2::ProfileConfig& cfg = pom2::profileConfig(profile);
    const pom2::Machine machine = machineFor(profile);
    const bool iicClass = machine == pom2::Machine::AppleIIc ||
                          machine == pom2::Machine::AppleIIcPlus;
    const bool pal = cfg.videoStandard == VideoStandard::PAL;
    const double clockHz = pom2VideoTiming(cfg.videoStandard).cpuClockHz;

    // ── Media first: an absent disk is the commonest skip, and it costs
    // nothing to find out before the firmware is read.
    struct Mount { const Device* device; fs::path copy; };
    std::vector<Mount> mounts;
    const fs::path titleScratch = scratch / pom2::fsPath(t.id);
    for (const Device& d : t.devices) {
        if (d.media.empty()) continue;
        const fs::path src = opt.root / pom2::fsPath(d.media);
        std::vector<std::uint8_t> bytes;
        if (!readFile(src, bytes))
            return skip("media not present: " + d.media +
                        " (see this corpus's setup instructions)");
        if (!d.sha256.empty() && pom2::sha256Hex(bytes.data(), bytes.size()) != d.sha256)
            return skip("media differs from the manifest's sha256: " + d.media);
        std::error_code ec;
        fs::create_directories(titleScratch, ec);
        const fs::path copy = titleScratch /
            pom2::fsPath(std::to_string(mounts.size()) + "_" + d.kind + std::to_string(d.unit) + "_" + pom2::utf8(src.filename()));
        std::ofstream out(copy, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(bytes.data()),
                  static_cast<std::streamsize>(bytes.size()));
        out.close();   // the last buffer goes out here: a full disk shows now
        if (!out) return fail("cannot copy " + d.media + " to " + pom2::utf8(copy));
        mounts.push_back({&d, copy});
    }

    // ── Firmware.
    Firmware fw;
    std::vector<std::uint8_t> romBytes, charBytes;
    const std::string rom = firstResource(cfg.romProbeOrder, romBytes);
    if (rom.empty()) return skip("no system ROM for " + t.profile + " (ROM Status)");
    const std::string chr = firstResource(cfg.charRomProbeOrder, charBytes);
    if (chr.empty()) return skip("no character ROM for " + t.profile);
    fw.add(rom, romBytes);
    fw.add(chr, charBytes);

    pom2::CoreConfig cc;
    cc.machine = machine;
    cc.timing = pal ? pom2::VideoTiming::PAL : pom2::VideoTiming::NTSC;
    pom2::Core core(cc);
    // The manifest's monitor lines, only where a title names them: what it
    // does not name keeps the SDK's own default. The name was checked at
    // load (main).
    if (!t.palMonitor.empty())
        core.setPalMonitor(pom2::palMonitorFromKey(t.palMonitor.c_str()) == pom2::PalMonitor::PhilipsCm8802
                               ? pom2::PalMonitorModel::PhilipsCm8802
                               : pom2::PalMonitorModel::JvcTm1010pn);
    if (t.crossColour) core.setCrossColour(*t.crossColour);
    if (!core.loadRom(rom, pom2::profileUsesLowerRomHalf(profile)))
        return fail("loadRom: " + core.lastError());
    if (!core.loadCharacterRom(chr)) return fail("loadCharacterRom: " + core.lastError());

    bool diskII = false, smartPort = false, hdd = false;
    for (const Device& d : t.devices) {
        if (d.kind == "diskii") diskII = true;
        if (d.kind == "smartport") smartPort = true;
        if (d.kind == "hdd") hdd = true;
    }
    if (diskII) {
        std::vector<std::uint8_t> boot, seq;
        // A //c's $C600 is its system ROM. Elsewhere, Apple's PROM when it is
        // there, POM2's own otherwise — and either way the fingerprint says.
        const std::string bootRom = iicClass ? std::string() : firstResource({"roms/disk2.rom"}, boot);
        const std::string seqRom = firstResource({"roms/diskii_p6.rom"}, seq);
        if (!bootRom.empty()) fw.add(bootRom, boot);
        if (!seqRom.empty()) fw.add(seqRom, seq);
        if (!core.attachDiskII(bootRom, seqRom, 6))
            return fail("attachDiskII: " + core.lastError());
    }
    if (smartPort && machine != pom2::Machine::AppleIIcPlus && !core.attachSmartPort(5))
        return fail("attachSmartPort: " + core.lastError());
    if (hdd && !core.attachHardDisk(7))
        return fail("attachHardDisk: " + core.lastError());
    for (const Device& d : t.devices) {
        if (d.kind == "mockingboard") {
            const auto model = d.model == "soundii"   ? pom2::MockingboardModel::SoundII
                             : d.model == "megaaudio" ? pom2::MockingboardModel::MegaAudio
                                                      : pom2::MockingboardModel::AC;
            if (!core.attachMockingboard(d.slot, model))
                return fail("attachMockingboard: " + core.lastError());
        } else if (d.kind == "mouse") {
            const bool appleWin = d.model == "applewin";
            std::vector<std::uint8_t> eprom, mcu;
            const std::string ep = firstResource({"roms/mouse_341-0270-c.bin"}, eprom);
            if (ep.empty()) return skip("no mouse ROM (mouse_341-0270-c.bin)");
            fw.add(ep, eprom);
            if (!appleWin) {
                const std::string m = firstResource({"roms/mouse_341-0269.bin"}, mcu);
                if (m.empty()) return skip("no mouse MCU ROM (mouse_341-0269.bin)");
                fw.add(m, mcu);
            }
            const auto model = appleWin ? pom2::MouseModel::AppleMouseAppleWin
                                        : pom2::MouseModel::AppleMouse;
            if (!core.attachMouse(d.slot, model, pom2::utf8(pom2::fsPath(ep).parent_path())))
                return fail("attachMouse: " + core.lastError());
        } else if (d.kind == "rgb") {
            const auto model = d.model == "iic" ? pom2::RgbCardModel::LeChatMauveIIcAdapter
                                                : pom2::RgbCardModel::LeChatMauveFeline;
            if (!core.attachRgbCard(d.slot, model))
                return fail("attachRgbCard: " + core.lastError());
        }
    }
    r.firmware = fw.fingerprint();
    r.firmwareFiles = fw.names;

    // A check recorded with other dumps cannot be compared: say so first.
    for (const Step& s : t.steps) {
        if (s.kind != Step::Kind::Check) continue;
        const auto it = expected.find({t.id, s.text});
        if (!opt.bless && it != expected.end() && it->second.firmware != r.firmware)
        {
            std::string files;
            for (const auto& n : fw.names) files += (files.empty() ? "" : ", ") + n;
            return skip("recorded with firmware " + it->second.firmware +
                        ", this run has " + r.firmware + " (" + files + ")");
        }
    }

    for (const Mount& m : mounts) {
        if (m.device->deferred) continue;
        const int unit = m.device->unit - 1;
        bool ok = false;
        if (m.device->kind == "diskii") ok = core.insertDisk(unit, pom2::utf8(m.copy));
        else if (m.device->kind == "smartport") ok = core.insertSmartPortDisk(unit, pom2::utf8(m.copy));
        else if (m.device->kind == "hdd") ok = core.insertHardDisk(unit, pom2::utf8(m.copy));
        if (!ok) return fail("mounting " + m.device->media + ": " + core.lastError());
    }

    if (t.bootSlot == 0) {
        core.coldBoot();
    } else if (!core.bootSlot(t.bootSlot)) {
        return fail("boot slot " + std::to_string(t.bootSlot) + ": " + core.lastError());
    }

    // --video: one PNG per finished video frame. Run slices (4096 cycles)
    // are shorter than a frame, so polling the frame's start after each one
    // sees every frame once — the emulated frame, not the host's refresh.
    const fs::path videoDir = opt.video.empty() ? fs::path() : opt.video / pom2::fsPath(t.id);
    std::ofstream videoIndex;
    std::uint64_t videoStart = core.lastVideoFrameStart();
    int videoFrames = 0;
    std::string videoLastHash;
    if (!videoDir.empty()) {
        std::error_code ec;
        fs::remove_all(videoDir, ec);
        fs::create_directories(videoDir, ec);
        videoIndex.open(videoDir / "frames.txt");
        if (!videoIndex) return fail("--video: cannot write " + pom2::utf8(videoDir / "frames.txt"));
    }
    auto captureVideo = [&] {
        if (videoDir.empty() || core.lastVideoFrameStart() == videoStart) return;
        videoStart = core.lastVideoFrameStart();
        const pom2::FramebufferView f = core.renderFrame();
        if (!f.pixels) return;
        videoLastHash = pom2::corpus::hashHex(pom2::corpus::frameHash(f.pixels, f.width, f.height));
        char name[16];
        std::snprintf(name, sizeof name, "%05d.png", videoFrames);
        std::error_code pngEc;
        if (!pom2::writeRgbaPng(videoDir / name, f.pixels, f.width, f.height, pngEc))
            std::fprintf(stderr, "cannot write %s: %s\n", name, pngEc.message().c_str());
        videoIndex << videoFrames << ' ' << videoLastHash << '\n';
        ++videoFrames;
    };

    long long cycles = 0;
    bool anyChanged = false, anyUnrecorded = false;
    for (const Step& s : t.steps) {
        switch (s.kind) {
        case Step::Kind::Run: {
            const long long end = cycles + static_cast<long long>(s.seconds * clockHz);
            // 4096-cycle slices: the chunk the application's worker runs.
            while (cycles < end) {
                cycles += core.run(static_cast<int>(std::min<long long>(4096, end - cycles)));
                captureVideo();
            }
            break;
        }
        case Step::Kind::Swap: {
            const Device* device = &t.devices.at(s.deviceIndex);
            const auto mount = std::find_if(mounts.begin(), mounts.end(),
                [device](const Mount& m) { return m.device == device; });
            if (mount == mounts.end() || !core.insertDisk(device->unit - 1, pom2::utf8(mount->copy)))
                return fail("swapping " + device->media + ": " + core.lastError());
            break;
        }
        case Step::Kind::Key:
            core.queueKey(s.key);
            break;
        case Step::Kind::Text:
            core.pasteText(s.text);
            break;
        case Step::Kind::Check: {
            const pom2::FramebufferView f = core.renderFrame();
            CheckResult c;
            c.name = s.text;
            c.hash = pom2::corpus::hashHex(pom2::corpus::frameHash(f.pixels, f.width, f.height));
            // UI-021's acceptance, checked on every run that records: the
            // check is the frame the video holds at that moment.
            if (!videoDir.empty() && videoFrames > 0 && c.hash != videoLastHash)
                return fail("--video: check " + s.text + " is " + c.hash +
                            ", the last video frame is " + videoLastHash);
            const auto it = expected.find({t.id, s.text});
            if (it == expected.end()) {
                c.state = CheckResult::State::Unrecorded;
                anyUnrecorded = true;
            } else if (it->second.hash == c.hash) {
                c.state = CheckResult::State::Match;
            } else {
                c.state = CheckResult::State::Changed;
                anyChanged = true;
            }
            if (!opt.frames.empty() && f.pixels) {
                std::error_code ec;
                fs::create_directories(opt.frames, ec);
                const fs::path png = opt.frames / pom2::fsPath(t.id + "__" + s.text + ".png");
                if (!pom2::writeRgbaPng(png, f.pixels, f.width, f.height, ec))
                    std::fprintf(stderr, "cannot write %s: %s\n", pom2::utf8(png).c_str(), ec.message().c_str());
            }
            r.checks.push_back(std::move(c));
            break;
        }
        }
    }
    r.completed = true;
    r.seconds = static_cast<double>(cycles) / clockHz;
    if (!videoDir.empty()) {
        videoIndex.close();
        if (!videoIndex) return fail("--video: cannot write " + pom2::utf8(videoDir / "frames.txt"));
        r.videoFrames = videoFrames;
        // An MP4 beside the frames when ffmpeg is there: nearest-neighbour to
        // 560x384 (a 280-wide frame doubles, the 80-column 560 keeps its
        // pixels), at the standard's exact frame rate.
        const auto& vt = pom2VideoTiming(cfg.videoStandard);
        const std::string rate = std::to_string(static_cast<long long>(vt.cpuClockHz)) + "/" +
                                 std::to_string(vt.cyclesPerFrame);
        const std::string mp4 = pom2::utf8(opt.video / pom2::fsPath(t.id + ".mp4"));
        // Each path quoted for the shell that std::system runs: POSIX single
        // quotes (a ' closes, escapes, reopens) — a --video directory holding
        // " $ or ` broke or expanded the command (bug hunt 2026-11-19);
        // Windows double quotes (a Windows path cannot hold a ").
        auto quote = [](const std::string& p) {
#if defined(_WIN32)
            return "\"" + p + "\"";
#else
            std::string q = "'";
            for (char c : p) q += (c == '\'') ? std::string("'\\''") : std::string(1, c);
            return q + "'";
#endif
        };
        // ffmpeg reads the whole -i string as a printf pattern: a '%' in the
        // directory is doubled, or the MP4 was silently not made (bug hunt
        // 2026-12-09).
        std::string dirText = pom2::utf8(videoDir);
        for (std::size_t at = 0; (at = dirText.find('%', at)) != std::string::npos; at += 2)
            dirText.insert(at, 1, '%');
        const std::string cmd = "ffmpeg -loglevel error -y -framerate " + rate + " -i " +
            quote(dirText + "/%05d.png") + " -vf scale=560:384:flags=neighbor "
            "-pix_fmt yuv420p " + quote(mp4);
#if defined(_WIN32)
        const char* probe = "ffmpeg -version > NUL 2>&1";
#else
        const char* probe = "ffmpeg -version > /dev/null 2>&1";
#endif
        // UTF-8 to the OS (CLAUDE.md § paths): the CRT's narrow system()
        // read the command in the ANSI code page on Windows, and a path with
        // an accent gave ffmpeg no frames (bug hunt 2026-12-09).
#if defined(_WIN32)
        const auto run = [](const std::string& utf8Cmd) {
            const int n = MultiByteToWideChar(CP_UTF8, 0, utf8Cmd.c_str(), -1, nullptr, 0);
            std::wstring wide(static_cast<std::size_t>(n > 0 ? n : 1), L'\0');
            if (n > 0) MultiByteToWideChar(CP_UTF8, 0, utf8Cmd.c_str(), -1, wide.data(), n);
            return _wsystem(wide.c_str());
        };
#else
        const auto run = [](const std::string& utf8Cmd) { return std::system(utf8Cmd.c_str()); };
#endif
        if (videoFrames > 0 && std::system(probe) == 0)
            r.videoMp4 = run(cmd) == 0 ? mp4 : std::string();
    }
    if (core.cpuState().halted) r.reason = "CPU halted (KIL/STP) at the end";
    r.outcome = anyChanged ? Outcome::Fail : anyUnrecorded ? Outcome::New : Outcome::Pass;
    r.wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - wallStart).count();
    return r;
}

std::string checkSummary(const TitleResult& r)
{
    int match = 0;
    std::string changed, unrecorded;
    for (const CheckResult& c : r.checks) {
        if (c.state == CheckResult::State::Match) ++match;
        else if (c.state == CheckResult::State::Changed) changed += (changed.empty() ? "" : ", ") + c.name;
        else unrecorded += (unrecorded.empty() ? "" : ", ") + c.name;
    }
    std::string s = std::to_string(match) + "/" + std::to_string(r.checks.size()) + " checks";
    if (!changed.empty()) s += " — changed: " + changed;
    if (!unrecorded.empty()) s += " — unrecorded: " + unrecorded;
    return s;
}

std::string today()
{
    const std::time_t now = std::time(nullptr);
    char buf[16];
    std::strftime(buf, sizeof buf, "%Y-%m-%d", std::localtime(&now));
    return buf;
}

}  // namespace

int main(int argc, char** argv)
{
    pom2::Utf8Args utf8Args(argc, argv);   // UTF-8 on Windows too (Utf8Args.h)
    Options opt;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto value = [&]() -> std::string {
            if (i + 1 >= argc) { std::fprintf(stderr, "%s needs a value\n", a.c_str()); std::exit(2); }
            return argv[++i];
        };
        if (a == "--manifest") opt.manifest = pom2::fsPath(value());
        else if (a == "--expected") opt.expected = pom2::fsPath(value());
        else if (a == "--root") opt.root = pom2::fsPath(value());
        else if (a == "--tag") opt.tag = value();
        else if (a == "--title") opt.only.push_back(value());
        else if (a == "--bless") opt.bless = true;
        else if (a == "--report") opt.report = pom2::fsPath(value());
        else if (a == "--frames") opt.frames = pom2::fsPath(value());
        else if (a == "--video") opt.video = pom2::fsPath(value());
        else if (a == "--list") opt.list = true;
        else if (a == "-h" || a == "--help") { usage(); return 0; }
        else { std::fprintf(stderr, "unknown option %s\n", a.c_str()); usage(); return 2; }
    }

    pom2::corpus::Manifest manifest;
    {
        std::ifstream in(opt.manifest);
        if (!in) { std::fprintf(stderr, "cannot read %s\n", pom2::utf8(opt.manifest).c_str()); return 2; }
        std::string error;
        if (!pom2::corpus::parseManifest(in, manifest, error)) {
            std::fprintf(stderr, "%s: %s\n", pom2::utf8(opt.manifest).c_str(), error.c_str());
            return 2;
        }
    }
    for (const Title& t : manifest.titles) {
        if (!profileFor(t.profile)) {
            std::fprintf(stderr, "%s:%d: unknown profile '%s' (canonical keys: ii, ii+, "
                         "iie-u, iie, iic, iic+, iie-u-pal, iie-pal, iic-pal)\n",
                         pom2::utf8(opt.manifest).c_str(), t.line, t.profile.c_str());
            return 2;
        }
        pom2::PalMonitor monitor{};
        if (!t.palMonitor.empty() && !pom2::parsePalMonitorKey(t.palMonitor.c_str(), monitor)) {
            std::fprintf(stderr, "%s:%d: unknown PAL monitor '%s' (%s or %s)\n",
                         pom2::utf8(opt.manifest).c_str(), t.palMonitorLine, t.palMonitor.c_str(),
                         pom2::palMonitorKey(pom2::PalMonitor::JvcTm1010pn),
                         pom2::palMonitorKey(pom2::PalMonitor::PhilipsCm8802));
            return 2;
        }
    }
    pom2::corpus::Expectations expected;
    {
        std::string text, error;
        if (!readExpected(opt.expected, text)) {
            std::fprintf(stderr, "cannot read %s\n", pom2::utf8(opt.expected).c_str());
            return 2;
        }
        std::istringstream in(text);
        if (!pom2::corpus::parseExpectations(in, expected, error)) {
            std::fprintf(stderr, "%s: %s\n", pom2::utf8(opt.expected).c_str(), error.c_str());
            return 2;
        }
    }

    std::vector<const Title*> selected;
    for (const Title& t : manifest.titles) {
        if (!opt.tag.empty() && !t.hasTag(opt.tag)) continue;
        if (!opt.only.empty() &&
            std::find(opt.only.begin(), opt.only.end(), t.id) == opt.only.end()) continue;
        selected.push_back(&t);
    }
    if (opt.list) {
        for (const Title* t : selected) {
            std::string tags;
            for (const auto& g : t->tags) tags += " " + g;
            std::printf("%-28s %-10s%s\n", t->id.c_str(), t->profile.c_str(), tags.c_str());
        }
        return 0;
    }
    if (selected.empty()) {
        std::fprintf(stderr, "no title selected\n");
        return 2;
    }

    const pom2::SdkInfo sdk = pom2::Core::sdkInfo();
    std::printf("pom2_corpus — POM2 %s (%s), %zu title(s) from %s\n", sdk.version.c_str(),
                sdk.commit.c_str(), selected.size(), pom2::utf8(opt.manifest).c_str());

    const fs::path scratch = scratchDir();
    std::vector<TitleResult> results;
    for (const Title* t : selected) {
        TitleResult r = runTitle(*t, opt, expected, scratch);
        std::error_code ec;
        fs::remove_all(scratch / pom2::fsPath(t->id), ec);
        std::string line = std::string("  ") + outcomeName(r.outcome) + "  " + t->id +
                           "  [" + t->profile + "]";
        if (r.outcome != Outcome::Skip) {
            char timing[800];   // GCC sizes %f for DBL_MAX
            std::snprintf(timing, sizeof timing, "  %.0f s emulated in %.1f s", r.seconds, r.wall);
            line += "  " + checkSummary(r) + timing;
            if (!opt.video.empty())
                line += "  — " + std::to_string(r.videoFrames) + " video frames in " +
                        std::to_string(r.seconds) + " s" +
                        (r.videoMp4.empty() ? std::string() : " (" + r.videoMp4 + ")");
        }
        if (!r.reason.empty()) line += "  — " + r.reason;
        std::printf("%s\n", line.c_str());
        std::fflush(stdout);
        results.push_back(std::move(r));
    }
    std::error_code ec;
    fs::remove_all(scratch, ec);

    int ran = 0, passed = 0, failed = 0, fresh = 0, skipped = 0, checks = 0, checksOk = 0;
    for (const TitleResult& r : results) {
        if (r.outcome == Outcome::Skip) { ++skipped; continue; }
        ++ran;
        if (r.outcome == Outcome::Pass) ++passed;
        if (r.outcome == Outcome::Fail) ++failed;
        if (r.outcome == Outcome::New) ++fresh;
        for (const CheckResult& c : r.checks) {
            ++checks;
            if (c.state == CheckResult::State::Match) ++checksOk;
        }
    }
    auto pct = [](int a, int b) { return b ? 100.0 * a / b : 0.0; };
    char rate[1024];   // GCC sizes %f for DBL_MAX
    std::snprintf(rate, sizeof rate,
                  "Pass rate: %d/%d titles (%.1f%%), %d/%d checks (%.1f%%); "
                  "%d failed, %d unrecorded, %d skipped",
                  passed, ran, pct(passed, ran), checksOk, checks, pct(checksOk, checks),
                  failed, fresh, skipped);

    if (opt.bless && ran > 0) {
        pom2::corpus::Expectations next = expected;
        int recorded = 0, executionFailed = 0;
        for (const TitleResult& r : results) {
            if (r.outcome == Outcome::Skip) continue;
            // A failed mount can occur after checks (a disk swap). Never
            // replace a complete baseline with a partial script. Completed
            // runs with changed hashes remain eligible for an intentional bless.
            if (!r.completed) { ++executionFailed; continue; }
            for (auto it = next.begin(); it != next.end();)
                it = it->first.first == r.title->id ? next.erase(it) : std::next(it);
            for (const CheckResult& c : r.checks) {
                next[{r.title->id, c.name}] = {c.hash, r.firmware};
                ++recorded;
            }
        }
        if (recorded) {
            // Through a flushed sibling and a rename: truncating the baseline
            // in place lost every title's lines to a full disk or a kill,
            // those that had not run included (bug hunt 2026-11-18).
            const std::string text = pom2::corpus::formatExpectations(next);
            std::error_code writeEc;
            if (!pom2::writeFileAtomic(opt.expected, text.data(), text.size(), writeEc)) {
                std::fprintf(stderr, "cannot write %s: %s\n", pom2::utf8(opt.expected).c_str(),
                             writeEc.message().c_str());
                return 2;
            }
        }
        std::printf("Blessed: %d check(s) recorded into %s\n", recorded, pom2::utf8(opt.expected).c_str());
        if (executionFailed) {
            std::fprintf(stderr, "%d title(s) did not complete and kept their old lines\n",
                         executionFailed);
            return 1;
        }
    } else {
        std::printf("%s\n", rate);
    }

    if (!opt.report.empty()) {
        std::ofstream md(opt.report, std::ios::binary | std::ios::trunc);
        md << "# Compatibility corpus — " << today() << "\n\n"
           << "POM2 " << sdk.version << " (`" << sdk.commit << "`), `pom2_corpus --manifest "
           << pom2::utf8(opt.manifest) << (opt.tag.empty() ? "" : " --tag " + opt.tag)
           << "`.\n\n**" << rate << ".**\n\n"
           << "| Title | Profile | Result | Checks | Firmware | Note |\n"
           << "|---|---|---|---|---|---|\n";
        for (const TitleResult& r : results) {
            std::string files;
            for (const auto& n : r.firmwareFiles) files += (files.empty() ? "" : ", ") + n;
            md << "| `" << r.title->id << "` | `" << r.title->profile << "` | "
               << outcomeName(r.outcome) << " | "
               << (r.outcome == Outcome::Skip ? std::string("—") : checkSummary(r)) << " | "
               << (r.firmware.empty() ? std::string("—") : "`" + r.firmware + "` (" + files + ")")
               << " | " << r.reason << " |\n";
        }
        md.close();
        if (!md) {
            std::fprintf(stderr, "cannot write %s\n", pom2::utf8(opt.report).c_str());
            return 2;
        }
        std::printf("Report: %s\n", pom2::utf8(opt.report).c_str());
    }

    if (ran == 0) {
        std::printf("SKIP: no title could run (see the reasons above)\n");
        return 77;
    }
    if (opt.bless) return 0;
    return (failed || fresh) ? 1 : 0;
}
