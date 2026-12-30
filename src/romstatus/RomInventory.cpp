// SPDX-License-Identifier: GPL-3.0-or-later
#include "RomInventory.h"
#include "ResourcePaths.h"
#include "CharRomCatalog.h"
#include "FloppySoundDevice.h"
#include "PrinterSoundDevice.h"
#include "RomCatalog.h"
#include "RomFetch.h"
#include "SystemProfile.h"
#include "VirtualIISoundCatalog.h"
#include "Utf8Path.h"

#include <array>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;

namespace pom2 {

namespace {

// Plain CRC-32 (IEEE, reflected): the same law as RomFetch.cpp's install gate
// (crc32Bytes). Written when the WOZ path only wrote the "not computed"
// sentinel; a WOZ save computes one since 2026-11-05 (DiskImage::wozCrc32).
const std::array<std::uint32_t, 256>& crcTable()
{
    static const std::array<std::uint32_t, 256> t = [] {
        std::array<std::uint32_t, 256> a{};
        for (std::uint32_t i = 0; i < 256; ++i) {
            std::uint32_t c = i;
            for (int k = 0; k < 8; ++k)
                c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            a[i] = c;
        }
        return a;
    }();
    return t;
}

bool virtualIIFileDecodes(const fs::path& root, const std::string& path)
{
    for (const auto& file : virtualIISoundFiles(path))
        if (FloppySoundDevice::canDecodeSample(pom2::utf8(root / pom2::fsPath(file)))) return true;
    return false;
}

}  // namespace

std::uint32_t RomInventory::crc32File(const std::string& path,
                                         std::uint64_t& sizeOut)
{
    sizeOut = 0;
    std::ifstream f(pom2::fsPath(path), std::ios::binary);
    if (!f) return 0;
    const auto& tbl = crcTable();
    std::uint32_t c = 0xFFFFFFFFu;
    char buf[64 * 1024];
    while (f.read(buf, sizeof(buf)) || f.gcount() > 0) {
        const std::streamsize n = f.gcount();
        sizeOut += static_cast<std::uint64_t>(n);
        for (std::streamsize i = 0; i < n; ++i)
            c = tbl[(c ^ static_cast<unsigned char>(buf[i])) & 0xFFu] ^ (c >> 8);
    }
    return c ^ 0xFFFFFFFFu;
}

void RomInventory::scanProbe(Probe& p, bool decodeAudio)
{
    p.usedIndex = -1;
    for (std::size_t i = 0; i < p.files.size(); ++i) {
        FileState& fsx = p.files[i];
        fsx.resolved = pom2::findResource(p.baseDir.empty()
            ? fsx.candidate
            : pom2::utf8(pom2::fsPath(p.baseDir) / pom2::fsPath(fsx.candidate)));
        fsx.found    = !fsx.resolved.empty();
        fsx.unreadableAudio = false;
        fsx.size     = 0;
        fsx.crc      = 0;
        fsx.sizeOk   = true;
        fsx.crcOk    = false;
        if (!fsx.found) continue;
        if (decodeAudio)
            fsx.unreadableAudio =
                !FloppySoundDevice::canDecodeSample(fsx.resolved);
        fsx.crc    = crc32File(fsx.resolved, fsx.size);
        fsx.sizeOk = (p.requiredSize == 0) ||
                     (fsx.size == static_cast<std::uint64_t>(p.requiredSize));
        // `crcOk` needs the catalogue's reference value, which only the
        // caller has — scan() fills it in right after this returns.
        if (p.usedIndex < 0 && !fsx.unreadableAudio)
            p.usedIndex = static_cast<int>(i);
    }
    p.fallback = (p.usedIndex > 0);
}

void RomInventory::scan(const std::string& virtualIIPath)
{
    machine.clear();
    charRom.clear();
    locale.clear();
    cards.clear();
    sounds.clear();
    virtualII.clear();
    virtualIIRoot.clear();
    searchRoots.clear();
    romDir.clear();
    missingRequired = 0;
    missingOptional = 0;
    missingImportOnly = 0;

    for (const auto& d : pom2::resourceSearchDirs()) {
        std::error_code ec;
        // The empty entry is the working directory: shown as a blank bullet
        // until 2026-12-17.
        if (d.empty()) {
            const auto cwd = fs::current_path(ec);
            searchRoots.push_back((ec ? std::string(".") : pom2::utf8(cwd)) + "  (the current folder)");
        } else {
            searchRoots.push_back(pom2::utf8(d));
        }
        if (romDir.empty() && fs::is_directory(d / "roms", ec)) {
            // Absolute: with several search roots (CWD, exe dir, install
            // prefix) "roms" alone does not say which one won.
            const fs::path abs = fs::absolute(d / "roms", ec);
            romDir = ec ? pom2::utf8(d / "roms") : pom2::utf8(abs.lexically_normal());
        }
    }

    // ── Machine firmware + character generator, straight from the profile
    //    table so this panel can never drift from the real probe order.
    for (SystemProfile sp : pom2::allProfiles()) {
        const auto& cfg = pom2::profileConfig(sp);

        Probe m;
        m.group = "Machine firmware";
        m.name  = std::string(cfg.displayName);
        m.note  = "The profile cannot start: POM2 falls back to whatever "
                  "generic dump resolves, and warns that it may not match.";
        for (const auto& c : cfg.romProbeOrder) m.files.emplace_back(c);
        scanProbe(m);
        if (m.usedIndex < 0 ||
            !m.files[static_cast<std::size_t>(m.usedIndex)].sizeOk)
            ++missingRequired;
        machine.push_back(std::move(m));

        Probe c;
        c.group = "Character generator";
        c.name  = std::string(cfg.displayName);
        c.note  = "Text mode renders from the built-in fallback glyphs.";
        for (const auto& cc : cfg.charRomProbeOrder) c.files.emplace_back(cc);
        scanProbe(c);
        const bool usable = c.usedIndex >= 0 &&
            c.files[static_cast<std::size_t>(c.usedIndex)].sizeOk;
        c.standIn = pom2::loadProfileCharRom(sp).rebuilt
            ? "rebuilt from the Enhanced //e's set" : usable ? "" : "built-in font";
        if (!usable) ++missingOptional;
        charRom.push_back(std::move(c));
    }

    // ── Selectable character generators (the toolbar's character-set dropdown). The
    //    locale catalogue is a SEPARATE list from the per-profile probe
    //    order above: those are what a profile falls back to, these are
    //    what the user can pick by hand, and a missing one silently greys
    //    its dropdown entry. Listing them here is the only place the whole
    //    set is visible.
    for (const auto& e : pom2::charRomCatalog()) {
        if (!e.path || !*e.path) continue;      // ProfileDefault has no file
        Probe p;
        p.group = "International character sets";
        p.name  = e.displayName;
        p.note  = "The entry is offered but cannot be selected — "
                  "the toolbar's character-set list falls back to the "
                  "profile default.";
        if (e.addMouseText) p.note += " Also needs the Enhanced //e's set, for its MouseText.";
        p.requiredSize = e.size ? e.size : (e.isIIeClass ? 4096u : 2048u);
        p.files.emplace_back(e.path);
        scanProbe(p);
        if (e.addMouseText && !pom2::charRomPresent(e)) p.usedIndex = -1;   // half of it is not a set
        if (p.usedIndex < 0 ||
            !p.files[static_cast<std::size_t>(p.usedIndex)].sizeOk)
            ++missingOptional;
        locale.push_back(std::move(p));
    }

    // ── Floppy mechanical samples. Not ROMs, but the same class of
    //    user-supplied asset with the same failure mode: absent means a
    //    feature silently does nothing, and nothing on screen says why.
    //    The set is [D] MAME's `floppy_sound` samples (imagedev/floppy.cpp:1665-1685
    //    @ mame0289), named `<ff>_<stem>.wav` under roms/floppy_samples/, one bank per
    //    form factor — see FloppySoundDevice::loadSamples.
    {
        static const char* kStems[] = {
            "seek_2ms", "seek_6ms", "seek_12ms", "seek_20ms",
            "spin_empty", "spin_loaded", "spin_start_empty",
            "spin_start_loaded", "spin_end", "step_1_1",
        };
        struct Bank { const char* prefix; const char* label; };
        static const Bank kBanks[] = {
            { "525", "5.25\" drive" }, { "35", "3.5\" drive" },
        };
        for (const Bank& b : kBanks) {
            for (const char* stem : kStems) {
                Probe p;
                p.group = std::string("Floppy sounds — ") + b.label;
                p.name  = stem;
                p.note  = "That mechanical sound is simply not played; the "
                          "rest of the bank still works.";
                p.files.emplace_back(std::string("roms/floppy_samples/") +
                                     b.prefix + "_" + stem + ".wav");
                scanProbe(p);
                if (p.usedIndex < 0) ++missingOptional;
                sounds.push_back(std::move(p));
            }
        }
    }

    // Virtual II's recordings are local user assets. Match the Audio
    // Mixer's directory order, preferring the first complete drive bank;
    // alternatives with .wav are as valid as the original .aiff files.
    std::string firstExisting;
    std::vector<std::string> inspectedVirtualDirs;
    const auto virtualDirs = virtualIISoundDirectories(virtualIIPath);
    for (const auto& candidate : virtualDirs) {
        if (candidate.empty()) continue;
        const std::string resolved = pom2::findResource(candidate);
        std::error_code ec;
        if (resolved.empty() || !fs::is_directory(pom2::fsPath(resolved), ec)) continue;
        inspectedVirtualDirs.push_back(resolved);
        if (firstExisting.empty()) firstExisting = resolved;
        bool complete = true;
        for (const auto& asset : kVirtualIISoundAssets)
            if (asset.required && !virtualIIFileDecodes(pom2::fsPath(resolved), asset.path))
                complete = false;
        if (complete) { virtualIIRoot = resolved; break; }
    }
    if (virtualIIRoot.empty())
        virtualIIRoot = !firstExisting.empty() ? firstExisting
            : !virtualIIPath.empty() ? virtualIIPath : "roms/virtual_ii_sons";

    for (const auto& asset : kVirtualIISoundAssets) {
        Probe p;
        p.group = "Virtual II recordings";
        p.name = pom2::utf8(pom2::fsPath(asset.path).stem());
        p.note = asset.required
            ? "The Virtual II drive bank needs this recording; POM2 uses "
              "MAME drive sounds when the required set is incomplete."
            : "Optional recording; the rest of the bank remains usable.";
        p.missingEffect = asset.required ? Probe::Missing::Degraded
                                         : Probe::Missing::Optional;
        p.baseDir = virtualIIRoot;
        for (const auto& file : virtualIISoundFiles(asset.path))
            p.files.emplace_back(file);
        scanProbe(p, true);
        p.fallback = false; // .wav is an accepted format, not a degraded ROM.
        virtualII.push_back(std::move(p));
    }
    Probe printer;
    printer.group = "Virtual II recordings";
    printer.name = "Matrix Printer";
    printer.note = "Optional printer recording; synthetic printer audio remains available.";
    printer.missingEffect = Probe::Missing::Optional;
    // The startup loop can load the printer from an earlier, incomplete
    // drive folder, and each later folder replaces it. Probe those visited
    // folders in reverse to show the last usable candidate.
    for (auto it = inspectedVirtualDirs.rbegin();
         it != inspectedVirtualDirs.rend(); ++it)
        for (const auto& file : virtualIISoundFiles(kVirtualIIPrinterSound))
            printer.files.emplace_back(pom2::utf8(pom2::fsPath(*it) / pom2::fsPath(file)));
    if (printer.files.empty())
        printer.files.emplace_back(
            pom2::utf8(pom2::fsPath(virtualIIRoot) / pom2::fsPath(kVirtualIIPrinterSound)));
    scanProbe(printer);
    printer.usedIndex = -1;
    for (std::size_t i = 0; i < printer.files.size(); ++i) {
        auto& file = printer.files[i];
        if (!file.found) continue;
        file.unreadableAudio =
            !PrinterSoundDevice::canDecodeSample(file.resolved);
        if (!file.unreadableAudio && printer.usedIndex < 0)
            printer.usedIndex = static_cast<int>(i);
    }
    printer.fallback = false;
    virtualII.push_back(std::move(printer));

    // ── Peripheral cards, from the catalogue.
    for (const auto& e : pom2::romCatalog()) {
        Probe p;
        p.group        = e.group;
        p.name         = e.name;
        p.note         = e.whenMissing;
        switch (e.effect) {
        case pom2::RomMissingEffect::Degraded:    p.missingEffect = Probe::Missing::Degraded;    break;
        case pom2::RomMissingEffect::Unavailable: p.missingEffect = Probe::Missing::Unavailable; break;
        case pom2::RomMissingEffect::Unused:      p.missingEffect = Probe::Missing::Unused;      break;
        }
        p.crcLabel     = e.knownCrcLabel ? e.knownCrcLabel : "";
        p.requiredSize = e.size;
        bool anyDownloadable = false, anyImportOnly = false;
        for (const char* c : e.candidates) {
            FileState f;
            f.candidate = c;
            f.crcKnown  = (e.knownCrc != 0);
            p.files.push_back(std::move(f));
            if (pom2::romImportOnly(c)) { anyImportOnly = true; continue; }
            for (const auto& x : pom2::romFetchCatalog())
                if (x.destRel && std::string(x.destRel) == c && pom2::romDownloadable(x))
                    anyDownloadable = true;
        }
        p.importOnly = anyImportOnly && !anyDownloadable;
        scanProbe(p);
        // Re-evaluate the reference CRC now that the bytes are hashed.
        for (auto& f : p.files)
            if (f.found && f.crcKnown) f.crcOk = (f.crc == e.knownCrc);
        if (p.missingEffect != Probe::Missing::Unused &&
            (p.usedIndex < 0 ||
             !p.files[static_cast<std::size_t>(p.usedIndex)].sizeOk)) {
            // Absent and import-only: no download would bring it, so it is
            // not in the count the Download button is offered against.
            if (p.importOnly && p.usedIndex < 0) ++missingImportOnly;
            else                                 ++missingOptional;
        }
        cards.push_back(std::move(p));
    }

}

} // namespace pom2
