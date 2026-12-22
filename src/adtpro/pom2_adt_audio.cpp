// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// pom2_adt's cassette commands (pom2_adt.cpp has the rest): the host's audio
// devices, a bootstrap file as a WAV to play into the Apple's cassette IN,
// and what a recorded WAV of the Apple's cassette OUT holds. The signal is
// AdtAudioCodec.h; no sound card is opened here.

#include "adtpro/pom2_adt_audio.h"

#include "AtomicFileReplace.h"
#include "AudioCaptureDevice.h"
#include "AudioLineOutput.h"
#include "MediaNotch.h"
#include "Utf8Path.h"
#include "adtpro/AdtAudioBootstrap.h"
#include "adtpro/AdtAudioCodec.h"

#include <charconv>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace pom2 {
namespace {

bool number(std::string_view text, int& out)
{
    const auto end = text.data() + text.size();
    const auto r = std::from_chars(text.data(), end, out);
    return r.ec == std::errc{} && r.ptr == end;
}

bool readFile(const std::string& path, std::vector<uint8_t>& out)
{
    std::ifstream in(fsPath(path), std::ios::binary);
    if (!in) return false;
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return true;
}

} // namespace

bool parseAdtAudioBoot(const std::string& name, AdtAudioBoot& out)
{
    if (name == "prodos") out = AdtAudioBoot::ProDOS;
    else if (name == "audio" || name == "cassette") out = AdtAudioBoot::AudioClient;
    else if (name == "serial") out = AdtAudioBoot::SerialClient;
    else if (name == "ethernet") out = AdtAudioBoot::EthernetClient;
    else return false;
    return true;
}

int adtAudioDevicesCommand()
{
    std::string error;
    const auto inputs = AudioCaptureDevice::listInputs(&error);
    if (!error.empty()) { std::fprintf(stderr, "pom2_adt: %s\n", error.c_str()); return 1; }
    std::printf("inputs (the Apple's cassette OUT):\n");
    for (const auto& d : inputs) std::printf("  %s%s\n", d.name.c_str(), d.isDefault ? "  (default)" : "");
    if (inputs.empty()) std::printf("  none\n");
    const auto outputs = AudioLineOutput::listOutputs(&error);
    std::printf("outputs (the Apple's cassette IN):\n");
    for (const auto& d : outputs) std::printf("  %s%s\n", d.name.c_str(), d.isDefault ? "  (default)" : "");
    if (outputs.empty()) std::printf("  none\n");
    return 0;
}

std::string adtOutputRefusal(const std::string& out, const std::string& input, bool force)
{
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path target = fsPath(out);
    if (!input.empty() && fs::exists(target, ec) && fs::equivalent(target, fsPath(input), ec) && !ec)
        return out + " is the input file itself: choose another name for --out";
    fs::path parent = target.parent_path();
    if (parent.empty()) parent = fs::path(".");
    if (!fs::is_directory(parent, ec)) return "the folder " + utf8(parent) + " does not exist";
    if (fs::exists(target, ec)) {
        if (fs::is_directory(target, ec)) return out + " is a folder";
        if (mediaFileIsReadOnly(out)) return out + " is write-protected: it is not replaced";
        if (!force) return out + " exists: --force replaces it";
    }
    return {};
}

int adtWavCommand(int argc, char** argv, std::string& why)
{
    std::string bootName, file, out, bootstrapDir;
    int leader = adtaudio::kBootstrapLeaderCycles, rate = 44100, load = -1;
    bool force = false;
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        const bool more = i + 1 < argc;
        if (a == "--force") { force = true; continue; }
        if (!more && (a == "--boot" || a == "--file" || a == "--out" || a == "--bootstrap" || a == "--leader" ||
                      a == "--rate" || a == "--load")) {
            why = a + " needs a value";
            return 2;
        }
        if (a == "--boot") bootName = argv[++i];
        else if (a == "--file") file = argv[++i];
        else if (a == "--out") out = argv[++i];
        else if (a == "--bootstrap") bootstrapDir = argv[++i];
        else if (a == "--leader") {
            if (!number(argv[++i], leader) || leader < 1 || leader > 100000) { why = "--leader expects 1..100000 cycles"; return 2; }
        } else if (a == "--rate") {
            if (!number(argv[++i], rate) || rate < 8000 || rate > 192000) { why = "--rate expects 8000..192000 Hz"; return 2; }
        } else if (a == "--load") {
            const std::string_view v = argv[++i];
            const auto r = std::from_chars(v.data(), v.data() + v.size(), load, 16);
            if (r.ec != std::errc{} || r.ptr != v.data() + v.size() || load < 0 || load > 0xBFFF) {
                why = "--load expects a hexadecimal address, 0..BFFF";
                return 2;
            }
        } else {
            why = "unknown option " + a;
            return 2;
        }
    }
    if (out.empty()) { why = "--out FILE.wav is missing"; return 2; }
    if (bootName.empty() == file.empty()) { why = "give one of --boot NAME and --file F"; return 2; }

    AdtAudioBootFile boot;
    std::string error;
    if (!bootName.empty()) {
        AdtAudioBoot which;
        if (!parseAdtAudioBoot(bootName, which)) { why = "--boot expects prodos, audio, serial or ethernet"; return 2; }
        const bool ok = bootstrapDir.empty() ? loadAdtAudioBootFile(which, boot, error)
                                             : loadAdtAudioBootFileFrom(bootstrapDir, which, boot, error);
        if (!ok) { std::fprintf(stderr, "pom2_adt: %s\n", error.c_str()); return 1; }
    } else {
        if (!readFile(file, boot.bytes) || boot.bytes.empty()) {
            std::fprintf(stderr, "pom2_adt: cannot read %s\n", file.c_str());
            return 1;
        }
        boot.title = file;
        boot.load = boot.run = static_cast<uint16_t>(load < 0 ? 0x0800 : load);
        // The Monitor's R stores each byte with STA (A1L,X) ([C] $FF19; [B]
        // Apple II Reference Manual (1979) p. 169, Monitor listing, page
        // image): from $C000 up a byte lands on a soft switch, then ROM. The
        // bootstrap files obey the same bound (AdtAudioBootstrap.cpp).
        if (boot.load >= 0xC000u || boot.bytes.size() > 0xC000u - boot.load) {
            std::fprintf(stderr, "pom2_adt: %s does not fit below $C000 from $%04X\n", file.c_str(), boot.load);
            return 1;
        }
    }
    if (const std::string refusal = adtOutputRefusal(out, file, force); !refusal.empty()) {
        std::fprintf(stderr, "pom2_adt: %s\n", refusal.c_str());
        return 1;
    }
    std::vector<float> samples;
    adtaudio::renderSamples(adtaudio::encodeHalfCycles(boot.bytes.data(), boot.bytes.size(), leader),
                            static_cast<uint32_t>(rate), 0.8f, samples, 0.5, 0.5);
    const std::vector<uint8_t> wav = adtaudio::wavFile(samples, static_cast<uint32_t>(rate));
    std::error_code ec;
    if (!writeFileAtomic(fsPath(out), wav.data(), wav.size(), ec, true)) {
        std::fprintf(stderr, "pom2_adt: cannot write %s: %s\n", out.c_str(), ec.message().c_str());
        return 1;
    }
    std::printf("pom2_adt: %s, %zu bytes, %.0f s of sound in %s\n", boot.title.c_str(), boot.bytes.size(),
                static_cast<double>(samples.size()) / rate, out.c_str());
    std::printf("On the Apple II (CALL -151 first):  %s   then play the file; a beep, then:  %s\n",
                boot.readCommand().c_str(), boot.runCommand().c_str());
    return 0;
}

int adtUnwavCommand(int argc, char** argv, std::string& why)
{
    std::string in, out;
    bool force = false;
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--force") force = true;
        else if (a == "--out") {
            if (i + 1 >= argc) { why = "--out needs a value"; return 2; }
            out = argv[++i];
        } else if (!a.empty() && a[0] != '-' && in.empty()) in = a;
        else { why = (a.empty() || a[0] == '-') ? "unknown option " + a : "one recording at a time: " + a + " is a second"; return 2; }
    }
    if (in.empty()) { why = "the recording to read is missing"; return 2; }
    std::vector<uint8_t> file;
    if (!readFile(in, file)) { std::fprintf(stderr, "pom2_adt: cannot read %s\n", in.c_str()); return 1; }
    if (!out.empty()) {
        if (const std::string refusal = adtOutputRefusal(out, in, force); !refusal.empty()) {
            std::fprintf(stderr, "pom2_adt: %s\n", refusal.c_str());
            return 1;
        }
    }
    std::vector<float> samples;
    uint32_t rate = 0;
    const char* problem = "";
    if (!adtaudio::parseWav(file, samples, rate, problem)) {
        std::fprintf(stderr, "pom2_adt: %s: %s\n", in.c_str(), problem);
        return 1;
    }
    adtaudio::SampleSlicer slicer(rate);
    adtaudio::HalfCycleDecoder decoder;
    slicer.push(samples.data(), samples.size(), decoder);
    decoder.silence();
    std::vector<uint8_t> all;
    adtaudio::Packet p;
    int count = 0, badCount = 0;
    while (decoder.take(p)) {
        ++count;
        if (!p.checksumOk) ++badCount;
        std::printf("transmission %d: %zu byte(s), checksum %s\n", count, p.bytes.size(),
                    p.checksumOk ? "good" : "BAD");
        std::printf("  ");
        for (std::size_t i = 0; i < p.bytes.size() && i < 32; ++i) std::printf("%02X ", p.bytes[i]);
        std::printf(p.bytes.size() > 32 ? "...\n" : "\n");
        all.insert(all.end(), p.bytes.begin(), p.bytes.end());
    }
    if (count == 0) {
        std::printf("pom2_adt: no transmission found in %s (%u Hz, %.1f s)\n", in.c_str(), rate,
                    rate ? static_cast<double>(samples.size()) / rate : 0.0);
        return 1;
    }
    if (badCount > 0)
        std::fprintf(stderr, "pom2_adt: %d of %d transmission(s) arrived damaged (bad checksum)%s\n", badCount, count,
                     out.empty() ? "" : force ? "; written all the same (--force)" : ": --out not written (--force writes it)");
    if (!out.empty() && (badCount == 0 || force)) {
        std::error_code ec;
        if (!writeFileAtomic(fsPath(out), all.data(), all.size(), ec, true)) {
            std::fprintf(stderr, "pom2_adt: cannot write %s: %s\n", out.c_str(), ec.message().c_str());
            return 1;
        }
    }
    return badCount > 0 ? 1 : 0;
}

} // namespace pom2
