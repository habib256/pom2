// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#include "CatalogTune.h"

#include "ZipMember.h"
#include "aykeys/AyTimeline.h"
#include "aykeys/AyTuneLoader.h"
#include "aykeys/ElectricDuet.h"

#include <cstdio>

namespace pom2 {

std::string catalogTuneName(const std::string& leaf, uint8_t type, uint16_t aux)
{
    const bool song = (type == 0xD5 && aux == 0xD0E7) ||
        (type == 0x06 && leaf.size() > 2 && (leaf[0] == 'M' || leaf[0] == 'm') && leaf[1] == '.');
    return song && !aykeys::isElectricDuetName(leaf) ? leaf + ".ED" : leaf;
}

bool describeCatalogTune(const std::vector<uint8_t>& bytes, std::string& summary, const std::string& name)
{
    // 32 MiB: AyKeysEditor::loadBytes' own bound (kMaxFileBytes). A larger
    // member was offered as playable, parsed whole here, then refused there.
    if (bytes.empty() || bytes.size() > (32u << 20)) return false;
    if (aykeys::detectTune(bytes.data(), bytes.size()) == aykeys::TuneFormat::Unknown &&
        !aykeys::isElectricDuetName(name)) return false;
    aykeys::AyTimeline tune;
    std::string error;
    // The AY Keyboard's own bound on an inflated tune (Pom2AyKeysHost::gunzip).
    const aykeys::Gunzip inflate = [](const std::vector<uint8_t>& gz, std::vector<uint8_t>& out) {
        std::string why;
        return gunzip(gz, out, why, 32u * 1024u * 1024u);
    };
    if (!aykeys::loadTune(bytes, tune, error, inflate, name)) return false;
    std::string text = "Format: " + tune.format + "\n";
    if (!tune.title.empty()) text += "Title: " + tune.title + "\n";
    if (!tune.author.empty()) text += "Author: " + tune.author + "\n";
    if (!tune.comment.empty()) text += "Comment: " + tune.comment + "\n";
    if (tune.tickRate) {
        const unsigned seconds = tune.lengthTicks / tune.tickRate;
        char length[32];
        std::snprintf(length, sizeof length, "%u:%02u", seconds / 60, seconds % 60);
        text += std::string("Length: ") + length + (tune.hasLoop ? ", then loops" : "") + "\n";
    }
    text += std::string("Chips: ") + (tune.chips == 2 ? "two AY" : "one AY") + "\n";
    char clock[64];
    std::snprintf(clock, sizeof clock, "%.0f Hz", tune.clockHz);
    text += std::string("Written for: ") + clock + (tune.clockName.empty() ? "" : " (" + tune.clockName + ")") + "\n";
    for (const auto& note : tune.notes) text += note + "\n";
    summary = std::move(text);
    return true;
}

} // namespace pom2
