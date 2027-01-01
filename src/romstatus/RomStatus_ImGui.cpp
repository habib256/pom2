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

// RomStatus_ImGui — see the header for why this panel exists.

#include "RomStatus_ImGui.h"

#include "IconsFontAwesome6.h"
#include "Pom2Theme.h"
#include "ResourcePaths.h"
#include "RomFetch.h"
#include "RomImport.h"
#include "NativeFileDialog.h"
#include "PersistentFs.h"
#include "ThreadGuard.h"

#include "imgui.h"
#include "Utf8Path.h"

#include <cstdio>
#include <filesystem>

namespace fs = std::filesystem;

namespace pom2 {

namespace {

ImVec4 colOk()    { return ImVec4(0.42f, 0.80f, 0.45f, 1.0f); }
ImVec4 colWarn()  { return ImVec4(0.95f, 0.72f, 0.25f, 1.0f); }
ImVec4 colBad()   { return ImVec4(0.90f, 0.36f, 0.34f, 1.0f); }

std::string humanSize(std::uint64_t n)
{
    char buf[32];
    if (n >= 1024 && (n % 1024) == 0)
        std::snprintf(buf, sizeof(buf), "%llu KB",
                      static_cast<unsigned long long>(n / 1024));
    else
        std::snprintf(buf, sizeof(buf), "%llu B",
                      static_cast<unsigned long long>(n));
    return buf;
}

}  // namespace

RomStatus_ImGui::~RomStatus_ImGui()
{
    // Ask first, then join. A bare join here made quitting POM2 block behind
    // whatever curl was doing — up to 90 seconds per remaining catalog entry,
    // with the window already gone and nothing on screen to explain it.
    fetchCancel_.store(true);
    if (fetchThread_.joinable()) fetchThread_.join();
}

void RomStatus_ImGui::startRetroBiosFetch()
{
#if defined(__EMSCRIPTEN__)
    return;   // curl and a worker thread: native only (startDownload, the button)
#else
    if (fetchRunning_.load()) return;
    if (fetchThread_.joinable()) {
        fetchThread_.join();
        fetchJoin_.store(false);
        rescan();
    }
    fetchDone_.store(0);
    fetchTotal_.store(0);
    fetchJoin_.store(false);
    fetchCancel_.store(false);
    {
        std::lock_guard<std::mutex> lk(fetchMutex_);
        fetchLine_    = "Starting ROM download…";
        fetchSummary_.clear();
    }
    fetchOutcome_ = {};
    outcomeReady_ = false;
    fetchRunning_.store(true);
    const fs::path dest = pom2::writableRomsDir();
    const bool started = pom2::startGuardedThread(fetchThread_, "RomFetch", [this, dest] {
        // RAII, not a pair of stores at the end of the body: `fetchRunning_`
        // gates the Download button, and anything that threw on the way out
        // (readAll's SIZE_MAX resize did exactly this) left it true forever —
        // the button stayed disabled for the rest of the session and no
        // message anywhere said why. ThreadGuard catches the exception; this
        // makes sure the flag comes down with it.
        struct DoneGuard {
            RomStatus_ImGui* p;
            ~DoneGuard()
            {
                p->fetchRunning_.store(false);
                p->fetchJoin_.store(true);
            }
        } done{this};
        const auto result = pom2::fetchMissingRoms(
            dest,
            [this](int doneN, int total, const char* label) {
                fetchDone_.store(doneN);
                fetchTotal_.store(total);
                std::lock_guard<std::mutex> lk(fetchMutex_);
                if (label && *label)
                    fetchLine_ = std::string(label);
            },
            [this] { return fetchCancel_.load(); });
        {
            std::lock_guard<std::mutex> lk(fetchMutex_);
            fetchSummary_ = result.summary;
            fetchLine_.clear();
            fetchOutcome_ = {result.saved, result.failed == 0 && result.error.empty()};
        }
    });
    if (!started) {
        // As a body that ended at once with nothing saved: DoneGuard never ran.
        std::lock_guard<std::mutex> lk(fetchMutex_);
        fetchLine_.clear();
        fetchSummary_ = "The system has no thread for the download. Try again later.";
        fetchRunning_.store(false);
        fetchJoin_.store(true);
    }
#endif
}

void RomStatus_ImGui::pollFetchJoin()
{
    if (!fetchJoin_.load()) return;
    if (fetchThread_.joinable()) fetchThread_.join();
    fetchJoin_.store(false);
    outcomeReady_ = true;
    rescan();
}

std::optional<RomStatus_ImGui::DownloadOutcome> RomStatus_ImGui::takeFinishedDownload()
{
    pollFetchJoin();
    if (!outcomeReady_) return std::nullopt;
    outcomeReady_ = false;
    return fetchOutcome_;
}

void RomStatus_ImGui::appendToSummary(const std::string& text)
{
    std::lock_guard<std::mutex> lk(fetchMutex_);
    fetchSummary_ += text;
}

void RomStatus_ImGui::noteImport(const std::string& summary)
{
    {
        std::lock_guard<std::mutex> lk(fetchMutex_);
        fetchSummary_ = summary;
    }
    imported_ = true;
    rescan();
}

std::string RomStatus_ImGui::downloadLine()
{
    const std::lock_guard<std::mutex> lock(fetchMutex_);
    return fetchRunning_.load() ? fetchLine_ : fetchSummary_;
}

void RomStatus_ImGui::startDownload()
{
#if !defined(__EMSCRIPTEN__)
    if (!fetchRunning_.load()) startRetroBiosFetch();
#endif
}

void RomStatus_ImGui::rescan()
{
    inventory_.scan(virtualIIPath_);
    scanned_ = true;
    if (onRescan_) onRescan_();
}

void RomStatus_ImGui::renderTable(const char* id, std::vector<Probe>& rows,
                                  const std::string& highlight)
{
    constexpr ImGuiTableFlags kFlags =
        ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
        ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_PadOuterX;
    if (!ImGui::BeginTable(id, 4, kFlags)) return;

    // The part column carries the Apple part number, which is the whole
    // point of the row — give it the room and hover for the full string.
    ImGui::TableSetupColumn("Part / profile", ImGuiTableColumnFlags_WidthStretch, 0.44f);
    ImGui::TableSetupColumn("File used",      ImGuiTableColumnFlags_WidthStretch, 0.27f);
    ImGui::TableSetupColumn("Size",           ImGuiTableColumnFlags_WidthStretch, 0.10f);
    ImGui::TableSetupColumn("CRC32",          ImGuiTableColumnFlags_WidthStretch, 0.19f);
    ImGui::TableHeadersRow();

    for (auto& p : rows) {
        ImGui::TableNextRow();
        ImGui::PushID(&p);

        // ── Part / profile, with the status LED up front.
        ImGui::TableNextColumn();
        const bool have = p.usedIndex >= 0;
        const FileState* used = have ? &p.files[static_cast<std::size_t>(p.usedIndex)]
                                     : nullptr;
        const bool bad = have && !used->sizeOk;
        // A missing dump whose card still runs one level down is a warning,
        // one nothing reads is not even that; only "the card is gone" is red.
        const bool softMissing = !have &&
            (p.missingEffect == Probe::Missing::Degraded ||
             p.missingEffect == Probe::Missing::Unused ||
             p.missingEffect == Probe::Missing::Optional);
        const ImVec4 missingCol =
            (p.missingEffect == Probe::Missing::Unused ||
             p.missingEffect == Probe::Missing::Optional)
                ? ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled)
          : p.missingEffect == Probe::Missing::Degraded ? colWarn() : colBad();
        ImGui::TextColored(bad ? colBad() : (have ? (p.fallback ? colWarn() : colOk())
                                                  : missingCol),
                           "%s", bad     ? ICON_FA_TRIANGLE_EXCLAMATION
                                 : have  ? (p.fallback ? ICON_FA_TRIANGLE_EXCLAMATION
                                                       : ICON_FA_CIRCLE_CHECK)
                                 : softMissing ? ICON_FA_TRIANGLE_EXCLAMATION
                                               : ICON_FA_CIRCLE_XMARK);
        ImGui::SameLine();
        const bool isActive = !highlight.empty() && p.name == highlight;
        if (isActive) ImGui::PushStyleColor(ImGuiCol_Text,
                                            ImGui::GetStyleColorVec4(ImGuiCol_CheckMark));
        ImGui::TextUnformatted(p.name.c_str());
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", p.name.c_str());
        if (isActive) {
            ImGui::PopStyleColor();
            ImGui::SameLine();
            ImGui::TextDisabled("(running)");
        }

        // ── File used + the full probe order behind a tooltip.
        ImGui::TableNextColumn();
        if (!p.standIn.empty()) {
            ImGui::TextColored(colWarn(), "%s", p.standIn.c_str());
        } else if (have) {
            ImGui::TextUnformatted(used->candidate.c_str());
        } else if (p.importOnly) {
            // No source serves it yet: say how it gets here instead of a
            // "missing" the Download button cannot answer.
            ImGui::TextDisabled("import only (no download source yet)");
        } else {
            switch (p.missingEffect) {
            case Probe::Missing::Degraded:
                // The card still runs, one level down — the state the
                // Abstraction Levels panel calls "degraded".
                ImGui::TextColored(colWarn(), "missing — degraded");
                break;
            case Probe::Missing::Unavailable:
                ImGui::TextColored(colBad(), "missing — card unavailable");
                break;
            case Probe::Missing::Unused:
                ImGui::TextDisabled("missing (not used)");
                break;
            case Probe::Missing::Optional:
                ImGui::TextDisabled("missing (optional)");
                break;
            case Probe::Missing::Unknown:
                ImGui::TextColored(colBad(), "missing");
                break;
            }
        }
        if (ImGui::IsItemHovered()) {
            ImGui::BeginTooltip();
            ImGui::TextUnformatted("Probed in this order:");
            for (std::size_t i = 0; i < p.files.size(); ++i) {
                const FileState& f = p.files[i];
                ImGui::BulletText("%s — %s", f.candidate.c_str(),
                                  f.unreadableAudio ? "unreadable audio" :
                                  f.found ? "found" : "not found");
                if (f.found && !f.resolved.empty()) {
                    ImGui::SameLine();
                    ImGui::TextDisabled("(%s)", f.resolved.c_str());
                }
            }
            if (p.requiredSize)
                ImGui::Text("Required size: %s",
                            humanSize(p.requiredSize).c_str());
            if (!p.crcLabel.empty())
                ImGui::Text("Reference dump: %s", p.crcLabel.c_str());
            if (p.standIn.rfind("rebuilt", 0) == 0)
                ImGui::TextUnformatted("The 1983 set is the 1985 one less its 32 MouseText glyphs: exact.");
            else if (!have && !p.note.empty()) {
                ImGui::Separator();
                ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28.0f);
                ImGui::TextUnformatted(p.note.c_str());
                ImGui::PopTextWrapPos();
            }
            ImGui::EndTooltip();
        }
        if (p.fallback && have) {
            ImGui::SameLine();
            ImGui::TextColored(colWarn(), "(fallback)");
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip(
                    "Not the preferred dump for this entry — POM2 is running "
                    "on a substitute.\nFirst choice: %s",
                    p.files.front().candidate.c_str());
        }

        // ── Size.
        ImGui::TableNextColumn();
        if (have) {
            if (used->sizeOk) {
                ImGui::TextUnformatted(humanSize(used->size).c_str());
            } else {
                ImGui::TextColored(colBad(), "%s", humanSize(used->size).c_str());
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("Wrong size — expected %s. This is a "
                                      "different file, not a variant.",
                                      humanSize(p.requiredSize).c_str());
            }
        } else {
            ImGui::TextDisabled("—");
        }

        // ── CRC32: identification, and a verdict only where there is a
        //    reference to compare against.
        ImGui::TableNextColumn();
        if (!have) {
            ImGui::TextDisabled("—");
        } else if (used->crcKnown) {
            ImGui::TextColored(used->crcOk ? colOk() : colWarn(),
                               "%08X %s", used->crc,
                               used->crcOk ? "" : "(unknown dump)");
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip(used->crcOk
                    ? "Matches the reference dump: %s"
                    : "Does not match POM2's reference dump (%s).\nIt may "
                      "still be a legitimate variant — the size is what POM2 "
                      "actually requires.",
                    p.crcLabel.c_str());
        } else {
            ImGui::TextDisabled("%08X", used->crc);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Shown for identification. POM2 has no "
                                  "reference dump to check this one against.");
        }

        ImGui::PopID();
    }
    ImGui::EndTable();
}

void RomStatus_ImGui::render(bool* open, const std::string& activeProfileName,
                             const std::string& virtualIISoundPath)
{
    // Reap a finished fetch worker even when the panel is CLOSED. This is the
    // only place the thread is ever joined, and closing the window while a
    // download runs is the natural thing to do — the joinable std::thread then
    // outlived the panel with nobody left to notice it had finished.
    pollFetchJoin();
    if (!open || !*open) return;
    if (virtualIIPath_ != virtualIISoundPath) {
        virtualIIPath_ = virtualIISoundPath;
        scanned_ = false;
    }
    if (!scanned_) rescan();

    ImGui::SetNextWindowSize(ImVec2(760, 560), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("ROM Status", open)) {
        ImGui::End();
        return;
    }

    // ── Where POM2 is looking, and the headline count.
    if (inventory_.romDir.empty()) {
        ImGui::TextColored(colBad(), ICON_FA_TRIANGLE_EXCLAMATION
                           " No roms/ directory found in any search root.");
    } else {
        ImGui::TextDisabled("ROMs directory:");
        ImGui::SameLine();
        ImGui::TextUnformatted(inventory_.romDir.c_str());
    }
    if (ImGui::IsItemHovered() && !inventory_.searchRoots.empty()) {
        ImGui::BeginTooltip();
        ImGui::TextUnformatted("Search roots, first hit wins:");
        for (const auto& r : inventory_.searchRoots) ImGui::BulletText("%s", r.c_str());
        ImGui::EndTooltip();
    }

    if (inventory_.missingRequired > 0)
        ImGui::TextColored(colBad(), ICON_FA_CIRCLE_XMARK
                           " %d profile%s missing usable firmware.",
                           inventory_.missingRequired, inventory_.missingRequired == 1 ? "" : "s");
    if (inventory_.missingOptional > 0)
        ImGui::TextColored(colWarn(), ICON_FA_TRIANGLE_EXCLAMATION
                           " %d optional ROM or sample%s missing or invalid — "
                           "hover a row for the impact.",
                           inventory_.missingOptional, inventory_.missingOptional == 1 ? "" : "s");
    if (inventory_.missingImportOnly > 0)
        ImGui::TextDisabled(ICON_FA_FILE_IMPORT
                            " %d optional ROM%s not here that no source can download yet — "
                            "import %s (button below, or drop the file on the window).",
                            inventory_.missingImportOnly, inventory_.missingImportOnly == 1 ? "" : "s",
                            inventory_.missingImportOnly == 1 ? "it" : "them");
    if (inventory_.missingRequired == 0 && inventory_.missingOptional == 0)
        ImGui::TextColored(colOk(), ICON_FA_CIRCLE_CHECK
                           " Firmware and optional ROMs/samples are available "
                           "(reference dumps and Virtual II recordings excluded).");

    ImGui::Spacing();
    if (ImGui::Button(ICON_FA_ARROW_ROTATE_RIGHT " Rescan")) rescan();
    ImGui::SameLine();
#if defined(__EMSCRIPTEN__)
    ImGui::BeginDisabled();
    ImGui::Button(ICON_FA_DOWNLOAD " Download missing ROMs");
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("ROM download is not available in the browser build.");
#else
    {
        const bool busy = fetchRunning_.load();
        ImGui::BeginDisabled(busy);
        if (ImGui::Button(ICON_FA_DOWNLOAD " Download missing ROMs"))
            startRetroBiosFetch();
        ImGui::EndDisabled();
        if (busy) {
            // The first-launch notice has always pointed here for Cancel, and
            // there was none: a download on a dead network held Download,
            // Import and Reload ROM disabled until the user quit.
            ImGui::SameLine();
            const bool stopping = fetchCancel_.load();
            ImGui::BeginDisabled(stopping);
            if (ImGui::Button(stopping ? "Cancelling..." : ICON_FA_XMARK " Cancel"))
                fetchCancel_.store(true);
            ImGui::EndDisabled();
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::BeginTooltip();
            ImGui::PushTextWrapPos(ImGui::GetFontSize() * 32.0f);
            ImGui::TextUnformatted(
                "Fetches the Apple II firmware POM2 knows how to use from "
                "POM2's ROM archive (archive.org/details/pom2_firm_202612), and "
                "anything it cannot supply from the RetroBIOS collection "
                "(github.com/Abdess/retrobios). Every file is checked against "
                "its SHA-256 before it is installed. A file already present "
                "is kept if it is the expected dump; if it is not, it is "
                "replaced and the old one is copied to the roms-replaced "
                "folder first.");
            ImGui::TextDisabled("Saving into: %s",
                                pom2::displayPath(pom2::writableRomsDir()).c_str());
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
        }
    }
#endif
    if (pom2::nativeFileDialogAvailable()) {
        ImGui::SameLine();
        ImGui::BeginDisabled(fetchRunning_.load());
        if (ImGui::Button(ICON_FA_FILE_IMPORT " Import ROM file...")) {
            std::string picked;
            if (pom2::nativeFileDialog(false, "Import a ROM dump or MAME romset",
                                       "", "", "", picked) ==
                pom2::FileDialogResult::Selected) {
                const pom2::RomImportResult r =
                    pom2::importRoms({ pom2::fsPath(picked) },
                                     pom2::writableRomsDir());
                if (r.installed) pom2::markPersistentStateDirty();
                noteImport(r.summary);
            }
        }
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::BeginTooltip();
            ImGui::PushTextWrapPos(ImGui::GetFontSize() * 32.0f);
            ImGui::TextUnformatted(
                "Installs a dump you already have under the name POM2 looks "
                "for, whatever the file is called: it is identified by its "
                "SHA-256. MAME ZIP files and the Appletini SSI-263A .mem table are supported. A file POM2 cannot "
                "identify is not installed. Dropping files onto the window "
                "does the same.");
            ImGui::TextDisabled("Saving into: %s",
                                pom2::displayPath(pom2::writableRomsDir()).c_str());
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
        }
    }
    if (fetchRunning_.load()) {
        const int done  = fetchDone_.load();
        const int total = fetchTotal_.load();
        std::string line;
        {
            std::lock_guard<std::mutex> lk(fetchMutex_);
            line = fetchLine_;
        }
        ImGui::SameLine();
        if (total > 0)
            ImGui::TextDisabled("%d / %d  %s", done, total, line.c_str());
        else
            ImGui::TextDisabled("%s", line.c_str());
        if (total > 0)
            ImGui::ProgressBar(static_cast<float>(done) /
                               static_cast<float>(total),
                               ImVec2(-1.0f, 0.0f), "");
    } else {
        std::lock_guard<std::mutex> lk(fetchMutex_);
        if (!fetchSummary_.empty()) {
            ImGui::SameLine();
            ImGui::TextWrapped("%s", fetchSummary_.c_str());
        } else {
            ImGui::SameLine();
            ImGui::TextDisabled("Drop dumps or MAME .zip romsets onto the "
                                "window, or download the missing ones.");
        }
    }
    ImGui::Separator();

    ImGui::BeginChild("##romlist", ImVec2(0, 0));
    if (ImGui::CollapsingHeader("Machine firmware"))
        renderTable("##mach", inventory_.machine, activeProfileName);
    if (ImGui::CollapsingHeader("Character generators"))
        renderTable("##chr", inventory_.charRom, activeProfileName);
    if (ImGui::CollapsingHeader("International character sets", ImGuiTreeNodeFlags_DefaultOpen))
        renderTable("##loc", inventory_.locale, std::string());
    if (ImGui::CollapsingHeader("Floppy mechanical sounds", ImGuiTreeNodeFlags_DefaultOpen)) {
        std::string cur;
        std::vector<Probe> bucket;
        auto flush = [&] {
            if (bucket.empty()) return;
            ImGui::SeparatorText(cur.c_str());
            renderTable(cur.c_str(), bucket, std::string());
            bucket.clear();
        };
        for (auto& p : inventory_.sounds) {
            if (p.group != cur) { flush(); cur = p.group; }
            bucket.push_back(p);
        }
        flush();
    }
    if (ImGui::CollapsingHeader("Virtual II recordings", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::TextDisabled("Local audio files checked in: %s", inventory_.virtualIIRoot.c_str());
        ImGui::TextDisabled("These user-supplied recordings are not included in POM2 packages.");
        renderTable("##virtualii", inventory_.virtualII, std::string());
    }
    if (ImGui::CollapsingHeader("Peripheral cards")) {
        // The catalogue is already grouped; draw one table per group so the
        // Disk II PROM quartet doesn't read as four unrelated lines.
        std::string current;
        std::vector<Probe> bucket;
        auto flush = [&] {
            if (bucket.empty()) return;
            ImGui::SeparatorText(current.c_str());
            renderTable(current.c_str(), bucket, activeProfileName);
            bucket.clear();
        };
        for (auto& p : inventory_.cards) {
            if (p.group != current) { flush(); current = p.group; }
            bucket.push_back(p);
        }
        flush();
    }
    ImGui::EndChild();

    ImGui::End();
}

}  // namespace pom2
