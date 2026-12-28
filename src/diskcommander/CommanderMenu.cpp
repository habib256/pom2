// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#include "CommanderState.h"
#include "CommanderFormats.h"
#include "imgui.h"
#include <algorithm>
#include <map>

namespace pom2 {
using commander::upper;

void DiskCommander_ImGui::State::CatalogPane::jump(const std::string& path)
{
    const auto& files=entries();
    const auto it=std::find_if(files.begin(),files.end(),[&](const auto& f){return f.path==path;});
    if (it==files.end()) {catalogError_="Entry no longer available";return;}
    catalogDirectory_=!host() && catalog_.hierarchical(*it) ? path.substr(0,path.rfind('/')+1) : "";
    catalogSearch_[0]=0;
    catalogView_=-1;
    updateCatalogRows();
    selectCatalogFile(int(it-files.begin()));
    revealSelection_=true;
}

void DiskCommander_ImGui::State::CatalogPane::markDifferences(CatalogPane& target)
{
    std::map<std::string,const DiskCatalog::File*> opposite;
    for (int i:target.catalogRows_) {
        const auto& f=target.entries()[i];
        opposite[upper(f.path.substr(target.catalogDirectory_.size()))]=&f;
    }
    marks_.clear();
    uint64_t budget=128u<<20;
    for (int index:catalogRows_) {
        const auto& file=entries()[index];
        if (!file.readable || file.directory) continue;
        const auto it=opposite.find(upper(file.path.substr(catalogDirectory_.size())));
        if (it==opposite.end() || it->second->directory || file.size!=it->second->size ||
            (!host() && !target.host() && (file.type!=it->second->type || file.aux!=it->second->aux))) {
            marks_.insert(index);
        } else {
            if (2ull*file.size>budget) {catalogError_="Partial comparison. Read budget exhausted.";return;}
            budget-=2ull*file.size;
            std::vector<uint8_t> left,right;
            std::string error;
            if (!readPreview(file,left,error) || !target.readPreview(*it->second,right,error)) {
                catalogError_="Partial comparison. "+error;return;
            }
            if (left!=right) marks_.insert(index);
        }
    }
    catalogError_="Compared visible files and contents";
}

void DiskCommander_ImGui::State::renderCommanderTools(CatalogPane& s,CatalogPane& t,bool keys,const CommitCatalogImport& commit)
{
    const auto& io=ImGui::GetIO();
    const bool plain=keys && !io.KeyAlt && !io.KeyCtrl && !io.KeySuper && !io.KeyShift;
    const bool selected=s.catalogSelection_>=0;
    const bool file=s.readableSelection();
    const bool pro=s.catalog_.proDisk()!=nullptr;
    const bool dos=s.catalog_.dosDisk()!=nullptr && !s.catalog_.missingSectors();
    const bool writable=s.writableImage() && commit;
    const bool flat=s.flatWritable() && commit;
    if (plain && ImGui::IsKeyPressed(ImGuiKey_M,false)) s.markDifferences(t);
    if (keys && io.KeyAlt && ImGui::IsKeyPressed(ImGuiKey_Enter,false) && selected) s.request_="Properties";
    const auto mirror=[&] {
        if (s.host()) t.openHost(s.hostPath_);
        else if (!s.catalogPath_.empty() && s.catalogParents_.empty()) {
            CatalogPane::AfterOpen after;
            after.directory=s.catalogDirectory_;
            after.anyDirectory=true;
            after.view=s.catalogView_;
            t.openCatalog(s.catalogPath_,std::move(after));
        }
    };
    if (plain && ImGui::IsKeyPressed(ImGuiKey_Equal,false)) mirror();
    if (keys && io.KeyAlt && !io.KeyCtrl && !io.KeySuper && !io.KeyShift && services.readFavorite) {
        for (int n=1;n<=9;++n) if (ImGui::IsKeyPressed(ImGuiKey(ImGuiKey_0+n),false)) {
            const auto fav=services.readFavorite(n);
            const auto sep=fav.find('|');
            if (fav.empty()) continue;
            if (sep==std::string::npos) s.openHost(fav);
            else {
                CatalogPane::AfterOpen after;
                after.directory=fav.substr(sep+1);
                s.openCatalog(fav.substr(0,sep),std::move(after));
            }
            return;
        }
    }
    if (ImGui::Button("Tools")) ImGui::OpenPopup("Commander tools");
    if (!ImGui::BeginPopup("Commander tools")) return;
    auto item=[&](const char* name,bool enabled=true,const char* key=nullptr) {
        if (ImGui::MenuItem(name,key,false,enabled)) s.request_=name;
    };
    item("Properties",selected,"Alt+Enter");
    item("Rename",selected && (writable || flat || s.host()),"Shift+F6");
    item("Edit",file,"F4");
    if (ImGui::BeginMenu("File operations")) {
        item("New text file",writable || flat);
        item("Batch rename",writable && !s.selection().empty());
        item("Batch date",pro && writable && !s.selection().empty());
        item("Identify and fix type",file);
        item("Convert text",file);
        item("Undo image write",commit && !diskHistory_.empty());
        ImGui::EndMenu();
    }
    item("Go to path",s.catalogParents_.empty());
    ImGui::MenuItem("Picture thumbnails",nullptr,&thumbnails_);
    if (ImGui::BeginMenu("Images")) {
        const auto blockImage=[](const auto& cat){
            return cat.proDisk() || cat.dosDisk() || cat.cpmDisk() ||
                (cat.legacyDisk() && cat.legacyDisk()->format=="Pascal");
        };
        item("Convert image",blockImage(s.catalog_));
        item("Compare blocks",blockImage(s.catalog_) && blockImage(t.catalog_));
        item("Duplicate image",!s.host() && s.catalogParents_.empty() && s.catalog_.viewCount());
        item("Allocation map",pro || dos);
        item("Add to CP/M or Pascal copy",!s.selection().empty() && (t.catalog_.cpmDisk() ||
             (t.catalog_.legacyDisk() && t.catalog_.legacyDisk()->format=="Pascal")));
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Program favorites")) {
        for (int i=1;i<=9;++i) {
            ImGui::PushID(20+i);
            const auto fav=services.readFavorite?services.readFavorite(20+i):"";
            const auto sep=fav.rfind('|');
            const auto name=std::to_string(i)+"  "+(sep==std::string::npos?"Empty":fav.substr(sep+1));
            if (ImGui::MenuItem(name.c_str(),nullptr,false,sep!=std::string::npos)) {
                CatalogPane::AfterOpen after;
                after.jump=fav.substr(sep+1);
                after.run=true;
                s.openCatalog(fav.substr(0,sep),std::move(after));
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("Set") && services.saveFavorite && s.readableSelection() &&
                !s.host() && s.catalogParents_.empty()) {
                const auto val=s.catalogPath_+"|"+s.entries()[s.catalogSelection_].path;
                if (val.find_first_of("\r\n")==std::string::npos) services.saveFavorite(20+i,val);
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("Clear") && services.saveFavorite) services.saveFavorite(20+i,"");
            if (i>1 && services.readFavorite && services.saveFavorite) {
                ImGui::SameLine();
                if (ImGui::SmallButton("Up")) {services.saveFavorite(20+i,services.readFavorite(19+i));services.saveFavorite(19+i,fav);}
            }
            ImGui::PopID();
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Selection and search")) {
        item("Mark by pattern");
        if (ImGui::MenuItem("Mark differences","M")) s.markDifferences(t);
        item("Find contents");
        item("Directory tree");
        if (ImGui::MenuItem("Same folder opposite","=",false,s.catalogParents_.empty())) mirror();
        if (ImGui::MenuItem("Disk order",nullptr,s.physicalOrder_,!s.host())) {
            s.physicalOrder_=!s.physicalOrder_;
            s.sortRows();
        }
        if (ImGui::MenuItem("Sync missing or newer",nullptr,false,
                            pro && t.catalog_.proDisk() && t.writableImage() && !quickView_)) {
            s.marks_.clear();
            for (int i:s.catalogRows_) if (s.entries()[i].readable) s.marks_.insert(i);
            if (!s.marks_.empty()) s.request_="Sync";
            else s.catalogError_="No visible files to sync";
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Favorites")) {
        for (int i=1;i<=9;++i) {
            ImGui::PushID(i);
            const auto fav=services.readFavorite?services.readFavorite(i):"";
            const auto sep=fav.find('|');
            const std::string label=std::to_string(i)+"  "+(fav.empty()?"Empty":fav);
            if (ImGui::MenuItem(label.c_str(),nullptr,false,!fav.empty())) {
                if (sep==std::string::npos) s.openHost(fav);
                else {
                    CatalogPane::AfterOpen after;
                    after.directory=fav.substr(sep+1);
                    s.openCatalog(fav.substr(0,sep),std::move(after));
                }
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("Set") && services.saveFavorite && s.catalogParents_.empty()) {
                const auto value=s.host()?s.hostPath_:s.catalogPath_+"|"+s.catalogDirectory_;
                if (value.find_first_of("\r\n")==std::string::npos) services.saveFavorite(i,value);
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("Clear") && services.saveFavorite) services.saveFavorite(i,"");
            if (i>1 && services.readFavorite && services.saveFavorite) {
                ImGui::SameLine();
                if (ImGui::SmallButton("Up")) {services.saveFavorite(i,services.readFavorite(i-1));services.saveFavorite(i-1,fav);}
            }
            ImGui::PopID();
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Program and data")) {
        if (file && services.programAction) {
            const auto& f=s.entries()[s.catalogSelection_];
            if (f.size==8192 || f.size==16384) {
                item("Send page to Paint");
                item("Send shape to Sprite Editor");
            }
        }
        item("Disassemble",file);
        item("Load or run",file && bool(services.programAction));
        item("CRC32",file);
        item("Compare files",file && t.readableSelection());
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Volume")) {
        item("New image");
        item("Format image",writable);
        item("Verify",!s.host());
        item("Rename volume",pro && writable);
        item("Directory order",pro && writable);
        item(dos ? "Sector viewer" : "Block viewer",pro || dos);
        item("Copy boot blocks",pro && t.catalog_.proDisk());
        item("Repair a copy",pro || dos);
        item("Recover deleted",pro || dos);
        item("Krunch",flat && s.catalog_.legacyDisk());
        item("Rescue files",!s.host() && t.host());
        ImGui::EndMenu();
    }
    ImGui::EndPopup();
}

} // namespace pom2
