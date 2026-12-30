// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
// Disk Commander's tools for a DOS 3.3 disk: allocation map, sector viewer,
// deleted files, repair. The disk itself is never written: what they make is
// saved as a new file, as the ProDOS ones do (CommanderTools.cpp).
#include "CommanderDialogParts.h"
#include "CommanderState.h"
#include "imgui.h"

#include <algorithm>
#include <cstdio>

namespace pom2 {
using commander::exportBytes;
using commander::hexInput;
using dos33fs::DiskSurvey;

bool DiskCommander_ImGui::State::isDosTool(const std::string& kind)
{
    return kind=="Allocation map" || kind=="Sector viewer" || kind=="Recover deleted" || kind=="Repair a copy";
}

void DiskCommander_ImGui::State::startDosTool(const CatalogPane& s, const dos33fs::Dos33Disk& disk)
{
    auto& d=dialog_;
    d.survey=DiskSurvey(disk);
    if (d.kind=="Recover deleted") d.deleted=DiskSurvey::deletedFiles(disk);
    if (d.kind=="Sector viewer" || d.kind=="Allocation map") {
        d.offset=17*disk.sectors();
        if (s.catalogSelection_>=0) {   // where the selected file starts
            const auto& name=s.entries()[s.catalogSelection_].path;
            const auto file=std::find(d.survey.files.begin(),d.survey.files.end(),name)-d.survey.files.begin();
            const auto at=std::find(d.survey.owner.begin(),d.survey.owner.end(),int(file));
            if (at!=d.survey.owner.end()) d.offset=int(at-d.survey.owner.begin());
        }
    }
    if (d.kind=="Sector viewer") {
        d.bytes=DiskSurvey::dosOrder(disk);
        d.row=d.offset*256;
        d.aux=d.bytes[d.row];
    }
}

void DiskCommander_ImGui::State::renderDosTool(const CatalogPane& s, const dos33fs::Dos33Disk& disk, float width)
{
    auto& d=dialog_;
    const auto& survey=d.survey;
    const float em=ImGui::GetFontSize();
    const std::string ext=disk.sectors()==16 ? ".dsk" : ".d13";
    const auto lines=[&](const std::vector<std::string>& text) {
        if (text.empty()) return;
        if (ImGui::BeginChild("##report",{width,em*10},ImGuiChildFlags_Borders))
            for (const auto& line:text) ImGui::TextWrapped("%s",line.c_str());
        ImGui::EndChild();
    };
    if (d.kind=="Allocation map") {
        using Use=DiskSurvey::Use;
        ImGui::TextWrapped("One column a track, sector $0F at the top. Green free · blue file · gold DOS, VTOC, catalog and lists · red marked used but claimed by nothing · white dot marked free but in use.");
        const float u=width/float(survey.tracks);
        const auto start=ImGui::GetCursorScreenPos();
        ImGui::InvisibleButton("##dosmap",{width,u*float(survey.sectors)});
        const auto mouse=ImGui::GetIO().MousePos;
        auto* draw=ImGui::GetWindowDrawList();
        for (std::size_t i=0;i<survey.use.size();++i) {
            const int track=int(i)/survey.sectors, sector=int(i)%survey.sectors;
            const auto use=survey.use[i];
            const auto color=use==Use::Free ? IM_COL32(50,150,95,255) : use==Use::Unclaimed ? IM_COL32(220,65,58,255) :
                use==Use::Data ? IM_COL32(60,108,190,255) : IM_COL32(210,160,50,255);
            const ImVec2 a{start.x+u*float(track),start.y+u*float(survey.sectors-1-sector)}, b{a.x+u-1,a.y+u-1};
            draw->AddRectFilled(a,b,color);
            if (use!=Use::Free && survey.markedFree[i]) draw->AddCircleFilled({(a.x+b.x)/2,(a.y+b.y)/2},u/5,IM_COL32_WHITE);
            const bool mate=survey.owner[i]>=0 && survey.owner[i]==survey.owner[std::size_t(d.offset)];
            if (int(i)==d.offset || mate) draw->AddRect(a,b,IM_COL32_WHITE,0,0,int(i)==d.offset ? 2.f : 1.f);
            if (ImGui::IsItemHovered() && mouse.x>=a.x && mouse.y>=a.y && mouse.x<b.x+1 && mouse.y<b.y+1) {
                ImGui::SetTooltip("%s",survey.describe(i).c_str());
                if (ImGui::IsMouseClicked(0)) d.offset=int(i);
            }
        }
        ImGui::TextWrapped("%s",survey.describe(std::size_t(d.offset)).c_str());
        if (const int file=survey.owner[std::size_t(d.offset)]; file>=0)
            ImGui::Text("Its file: %d sectors",survey.sectorsOf(file));
        if (ImGui::Button("Export allocation report")) {
            std::string report;
            for (std::size_t i=0;i<survey.use.size();++i) report+=survey.describe(i)+"\n";
            exportBytes(services,"SECTORS.txt",{report.begin(),report.end()},d.message);
        }
    } else if (d.kind=="Sector viewer") {
        int track=d.offset/survey.sectors, sector=d.offset%survey.sectors;
        bool moved=hexInput("Track ($)",track,2);
        ImGui::SameLine();
        moved=hexInput("Sector ($)",sector,2) || moved;
        ImGui::SameLine();
        if (ImGui::Button("Previous")) { moved=true; if (--sector<0) {sector=survey.sectors-1;--track;} }
        ImGui::SameLine();
        if (ImGui::Button("Next")) { moved=true; if (++sector>=survey.sectors) {sector=0;++track;} }
        if (moved) {
            d.offset=std::clamp(track,0,survey.tracks-1)*survey.sectors+std::clamp(sector,0,survey.sectors-1);
            d.row=d.offset*256;
            d.aux=d.bytes[d.row];
        }
        ImGui::TextWrapped("%s",survey.describe(std::size_t(d.offset)).c_str());
        if (ImGui::BeginChild("##sector",{width,em*13},ImGuiChildFlags_Borders,ImGuiWindowFlags_HorizontalScrollbar)) {
            for (int n=0;n<256;n+=16) {
                ImGui::Text("%02X",n);
                std::string text;
                for (int j=0;j<16;++j) {
                    const int i=d.offset*256+n+j;
                    char digits[4];
                    std::snprintf(digits,sizeof digits,"%02X",d.bytes[i]);
                    ImGui::SameLine();
                    ImGui::PushID(i);
                    if (ImGui::Selectable(digits,d.row==i,0,{em*1.6f,em})) {d.row=i;d.aux=d.bytes[i];}
                    ImGui::PopID();
                    const char c=char(d.bytes[i]&0x7F);
                    text+=c>=32 && c<127 ? c : '.';
                }
                ImGui::SameLine();
                ImGui::TextUnformatted(text.c_str());
            }
        }
        ImGui::EndChild();
        hexInput("Byte ($)",d.aux,2);
        ImGui::SameLine();
        if (ImGui::Button("Patch in copy")) d.bytes[d.row]=uint8_t(d.aux);
        if (ImGui::Button(("Save edited "+ext).c_str())) exportBytes(services,"PATCHED"+ext,d.bytes,d.message);
        ImGui::SameLine();
        if (ImGui::Button("Extract sector")) exportBytes(services,"SECTOR.bin",
            std::vector<uint8_t>(d.bytes.begin()+d.offset*256,d.bytes.begin()+d.offset*256+256),d.message);
    } else if (d.kind=="Recover deleted") {
        ImGui::TextWrapped("Files deleted from this disk. Click one to save it as a new host file. \"Doubtful\": another deleted file used the same sectors, so check what you get. The last letter of a 30-letter name is lost.");
        if (d.deleted.empty()) ImGui::TextUnformatted("The catalog names no deleted file.");
        else if (ImGui::BeginChild("##recover",{width,em*10},ImGuiChildFlags_Borders)) {
            for (std::size_t n=0;n<d.deleted.size();++n) {
                const auto& file=d.deleted[n];
                const auto label=file.info.name+" · "+dos33fs::typeLetter(file.info.type)+" · "+
                    std::to_string(file.found)+" sectors"+
                    (file.reused ? " · lost, its sectors were used again" : file.doubtful ? " · doubtful" : "");
                ImGui::PushID(int(n));
                ImGui::BeginDisabled(file.reused);
                if (ImGui::Selectable(label.c_str()) && DiskSurvey::readDeleted(disk,file,d.bytes,d.message)) {
                    DiskCatalog::File row;
                    row.path=file.info.name;
                    row.type=file.info.type;
                    d.bytes=dos33fs::Dos33Disk::payload(row.type,d.bytes,&row.aux);
                    exportBytes(services,CatalogPane::suggestedName(s.catalog_,row,&d.bytes),d.bytes,d.message);
                }
                ImGui::EndDisabled();
                ImGui::PopID();
            }
        }
        if (!d.deleted.empty()) ImGui::EndChild();
    } else {   // Repair a copy
        ImGui::TextWrapped("%zu files. %d sectors in use but marked free, %d marked used but claimed by nothing.%s",
                           survey.files.size(),survey.exposed,survey.unclaimed,
                           survey.problems.empty() ? " No other problem found." : "");
        lines(survey.problems);
        if (!survey.problems.empty() && ImGui::Button("Export report")) {
            std::string report;
            for (const auto& line:survey.problems) report+=line+"\n";
            exportBytes(services,"REPORT.txt",{report.begin(),report.end()},d.message);
        }
        const bool possible=disk.sectors()==16 && !s.catalog_.readOnly();
        if (!possible) ImGui::TextWrapped("The table of contents of this disk is not a standard DOS 3.3 one: it is only checked.");
        else if (survey.exposed || survey.unclaimed) {
            ImGui::TextWrapped("The copy gets a corrected map of free sectors. Files, damaged ones included, stay as they are.");
            if (survey.unclaimed) {
                ImGui::BeginDisabled(!survey.complete);
                ImGui::Checkbox("Also free the sectors claimed by nothing",&d.confirm);
                ImGui::EndDisabled();
                ImGui::TextWrapped("%s",survey.complete ?
                    "Some programs keep data there without a file: leave this off if you are not sure." :
                    "Not possible while a file is damaged: they may be its own.");
            }
            ImGui::BeginDisabled(!survey.exposed && !d.confirm);
            if (ImGui::Button("Export repaired .dsk")) {
                auto repaired=disk;
                if (DiskSurvey::repairMap(repaired,d.confirm,d.message))
                    exportBytes(services,"REPAIRED.dsk",DiskSurvey::dosOrder(repaired),d.message);
            }
            ImGui::EndDisabled();
        }
    }
}

} // namespace pom2
