// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
#include "adtpro/AdtAudioBootstrap.h"

#include "ResourcePaths.h"
#include "Utf8Path.h"
#include "adtpro/AdtAudioCodec.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <system_error>

namespace pom2 {
namespace {

struct Entry { const char* title; const char* file; uint16_t load; uint16_t run; };

Entry entryFor(AdtAudioBoot which)
{
    switch (which) {
    case AdtAudioBoot::ProDOS:         return {"ProDOS", "PD.raw", 0x2000, 0x2003};
    case AdtAudioBoot::AudioClient:    return {"the ADTPro cassette client", "adtproaud.raw", 0x0800, 0x0800};
    case AdtAudioBoot::SerialClient:   return {"the ADTPro serial client", "adtpro.raw", 0x0800, 0x0800};
    case AdtAudioBoot::EthernetClient: return {"the ADTPro Ethernet client", "adtproeth.raw", 0x0800, 0x0800};
    }
    return {"", "", 0, 0};
}

std::string hex4(unsigned v)
{
    char buf[8];
    std::snprintf(buf, sizeof buf, "%04X", v & 0xFFFF);
    return buf;
}

} // namespace

std::string AdtAudioBootFile::readCommand() const
{
    char start[8];
    std::snprintf(start, sizeof start, "%X", static_cast<unsigned>(load));
    return std::string(start) + "." + hex4(static_cast<unsigned>(load + bytes.size() - 1)) + "R";
}

std::string AdtAudioBootFile::runCommand() const
{
    char buf[8];
    std::snprintf(buf, sizeof buf, "%X", static_cast<unsigned>(run));
    return std::string(buf) + "G";
}

double AdtAudioBootFile::seconds(int leaderCycles) const
{
    double total = 0.0;
    for (double h : adtaudio::encodeHalfCycles(bytes.data(), bytes.size(), leaderCycles)) total += h;
    return total;
}

bool loadAdtAudioBootFile(AdtAudioBoot which, AdtAudioBootFile& out, std::string& error)
{
    // Found by a file, not by the folder's name (AdtBootstrap.cpp says why).
    const std::string loader = findFirstResource({"adtpro/grub2.dmp", "packaging/adtpro/grub2.dmp"});
    if (loader.empty()) {
        error = "The ADTPro files are missing (adtpro/ beside POM2).";
        return false;
    }
    return loadAdtAudioBootFileFrom(utf8(fsPath(loader).parent_path()), which, out, error);
}

bool loadAdtAudioBootFileFrom(const std::string& dir, AdtAudioBoot which, AdtAudioBootFile& out,
                              std::string& error)
{
    const Entry e = entryFor(which);
    const std::filesystem::path p = fsPath(dir) / e.file;
    std::error_code ec;
    const auto size = std::filesystem::file_size(p, ec);
    // The Monitor reads up to an address: the file must end below $C000.
    if (ec || size == 0 || size > 0xC000u - e.load) {
        error = std::string("The ADTPro folder ") + dir + " lacks " + e.file + ".";
        return false;
    }
    std::ifstream in(p, std::ios::binary);
    out.bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    if (out.bytes.size() != size) {
        error = std::string("Could not read ") + e.file + ".";
        return false;
    }
    out.title = e.title;
    out.fileName = e.file;
    out.load = e.load;
    out.run = e.run;
    return true;
}

} // namespace pom2
