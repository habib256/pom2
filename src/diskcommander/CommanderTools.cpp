// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#include "CommanderState.h"
#include "CommanderFormats.h"
#include "CommanderDialogParts.h"
#include "LineEndings.h"
#include "BlockVolumeMap.h"
#include <fstream>
#include <ctime>
#include <cctype>
#include "AtomicFileReplace.h"
#include "Disassembler6502.h"
#include "DiskBuilder.h"
#include "FlatVolume.h"
#include "HostFileTag.h"
#include "diskcommander/CommanderMediaGuard.h"
#include "diskcommander/CopyRules.h"
#include "Utf8Path.h"
#include "imgui.h"
#include "imgui_internal.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <utility>

namespace pom2 {
namespace fs = std::filesystem;
namespace {
using commander::upper;
using commander::criterion;
using commander::exportBytes;
using commander::hexInput;

std::string hexWord(unsigned n)
{
    char buf[16];
    std::snprintf(buf,sizeof buf,"%04X",n);
    return buf;
}

std::string checksum(const std::vector<uint8_t>& bytes)
{
    uint32_t crc=0xffffffff;
    for (uint8_t b:bytes) {
        crc^=b;
        for (int n=0;n<8;++n) crc=(crc>>1)^((crc&1)?0xedb88320u:0);
    }
    return hexWord((~crc)>>16)+hexWord((~crc)&65535);
}

std::string listing(const std::vector<uint8_t>& data,int address,bool cmos)
{
    std::vector<uint8_t> mem(65536);
    const auto len=std::min(data.size(),mem.size()-address);
    std::copy_n(data.data(),len,mem.begin()+address);
    std::string text;
    for (int pc=address;pc<address+int(len);) {
        int n=1;
        const auto mnemonic=disassemble6502(mem.data(),uint16_t(pc),n,cmos);
        if (n<1 || pc+n>address+int(len)) {text+=hexWord(pc)+"  .byte $"+hexWord(mem[pc]).substr(2)+"\n";++pc;continue;}
        text+=hexWord(pc)+"  "+mnemonic+"\n";
        pc+=n;
    }
    if (len<data.size()) text+="End of address space. Remaining bytes omitted.\n";
    return text;
}

std::string dateLabel(int date,int time)
{
    if (!date) return "Undated";
    int year=date>>9;
    char s[40];
    std::snprintf(s,sizeof s,"%04d-%02d-%02d %02d:%02d",year+(year>=40?1900:2000),
                  (date>>5)&15,date&31,time>>8,time&255);
    return s;
}
}

void DiskCommander_ImGui::State::renderCommanderDialog(CatalogPane& s,CatalogPane& t,const CommitCatalogImport& commit)
{
    auto& d=dialog_;
    const bool has=s.catalogSelection_>=0;
    const auto f=has?s.entries()[s.catalogSelection_]:DiskCatalog::File{};
    const auto* pro=s.catalog_.proDisk();
    const auto* dos=s.catalog_.dosDisk();
    const bool writable=s.writableImage() && commit;
    const bool flat=s.flatWritable() && commit;   // CP/M or Pascal (FlatVolume.h)
    const auto hostPath=fsPath(s.hostPath_)/fsPath(f.path);
    const auto inUse=[&](const fs::path& path) {
        std::error_code ec;
        return commanderMediaInUse(utf8(path)) || (!t.host() && fs::equivalent(path,fsPath(t.catalogPath_),ec)) ||
            !fs::is_regular_file(fs::symlink_status(path,ec));
    };
    if (!s.request_.empty()) {
        d={};
        d.kind=std::exchange(s.request_,{});
        d.original=f.path;
        const auto init=[&](const std::string& value){std::snprintf(d.input.data(),d.input.size(),"%s",value.c_str());};
        if (d.kind=="Send page to Paint" || d.kind=="Send shape to Sprite Editor") {
            if (has && services.programAction && s.readPreview(f,d.bytes,s.catalogError_))
                services.programAction(d.kind=="Send page to Paint"?Action::Paint:Action::Sprite,0,d.bytes,s.catalogError_);
            d={};
            return;
        }
        if (d.kind=="Go to path") init(s.host()?s.hostPath_:s.catalogDirectory_);
        if (d.kind=="Batch rename" || d.kind=="Batch date" || d.kind=="Add to CP/M or Pascal copy") {
            d.indices=s.selection();
            if (d.kind=="Batch rename") init("FILE#");
            if (d.kind=="Batch date") {
                const auto now=std::time(nullptr);
                if (auto* dt=std::localtime(&now)) {
                    d.year=1900+dt->tm_year; d.month=1+dt->tm_mon; d.day=dt->tm_mday;
                    d.hour=dt->tm_hour; d.minute=dt->tm_min;
                }
            }
        }
        if (d.kind=="New text file") {
            d.editor.resize(65537);
            init("NOTES");
        }
        if (d.kind=="Convert text" || d.kind=="Identify and fix type") {
            if (!has || !s.readPreview(f,d.bytes,s.catalogError_)) return;
            if (d.kind=="Identify and fix type") {
                const auto hint=commander::identify(d.bytes,f.aux);
                d.type=hint.type; d.aux=hint.aux; d.text=hint.format;
                const auto detected=previewCatalogFile(s.host()?"ProDOS":s.catalog_.filesystem(f),
                    f.type,f.aux,f.path,d.bytes,{},true);
                if (!detected.format.empty()) d.lines.push_back(detected.format);
            }
        }
        if (d.kind=="Convert image" || d.kind=="Compare blocks") {
            d.bytes=commander::blocksOf(s.catalog_);
            if (d.bytes.empty()) {s.catalogError_="No complete block image";return;}
            if (d.kind=="Compare blocks") {
                d.second=commander::blocksOf(t.catalog_);
                if (d.second.empty()) {s.catalogError_="Choose a complete block image opposite";return;}
                for (size_t i=0;i<std::max(d.bytes.size(),d.second.size());i+=512) {
                    if (i>=d.bytes.size() || i>=d.second.size()) {
                        d.lines.push_back("Block "+std::to_string(i/512)+" on one side only");
                        continue;
                    }
                    const auto diff=std::mismatch(d.bytes.begin()+i,d.bytes.begin()+i+512,d.second.begin()+i);
                    if (diff.first!=d.bytes.begin()+i+512)
                        d.lines.push_back("Block "+std::to_string(i/512)+" · first difference +$"+
                                          hexWord(unsigned(diff.first-d.bytes.begin()-i)));
                }
                d.text=std::to_string(d.lines.size())+" different blocks (512 bytes, logical order)";
            }
        }
        if (d.kind=="Allocation map" && pro) {
            diskview::BlockVolumeScan scan;
            const auto peek=[&](uint32_t n)->const uint8_t* {
                return n<pro->totalBlocks()?pro->image().data()+size_t(n)*512:nullptr;
            };
            for (int pass=0;!scan.finished() && pass<4096;++pass) {
                scan.advance(1,pro->totalBlocks(),0,peek);
                scan.digest();
            }
            const auto& map=scan.map();
            if (!scan.finished() || !map.prodos) {s.catalogError_="Incomplete block map";return;}
            std::map<int,std::string> paths;
            for (size_t i=0;i<map.use.size();++i) {
                const auto owner=map.owner[i];
                if (!paths.count(owner)) paths[owner]=map.path(owner);
                d.indices.push_back(int(map.use[i]));
                d.lines.push_back(std::to_string(i)+"  "+diskview::blockUseName(map.use[i])+"  "+paths[owner]);
                if (has && paths[owner]=="/"+pro->volumeName()+"/"+f.path) {
                    if (d.details.empty()) d.row=int(i);
                    d.details.push_back(std::to_string(i));
                }
            }
            d.offset=d.row/512;
        }
        if (d.kind=="Sync") {
            transfer_=s.prepareCopy(t);
            std::map<std::string,std::pair<int,int>> dates;
            for (const auto& entry:t.entries()) dates[upper(entry.path)]={entry.modified,entry.modificationTime};
            const auto stamp=[](int date,int time){
                const int y=date>>9;
                return std::make_pair(((y<40?100:0)+y)*512+(date&511),time);
            };
            for (auto& i:transfer_.items) if (i.exists && !i.meta.directory) {
                const auto old=dates[upper(i.dest)];
                i.skip=!i.meta.modified || !old.first || stamp(i.meta.modified,i.meta.modificationTime)<=stamp(old.first,old.second);
            }
            transfer_.overwrite=true;
            ImGui::OpenPopup("Copy files");
            return;
        }
        if (d.kind=="Directory order" && pro) {
            std::vector<prodosfs::Entry> rows;
            if (pro->list(s.catalogDirectory_,rows,d.message))
                for (const auto& e:rows) d.lines.push_back(e.name);
        }
        if (d.kind=="Recover deleted" && pro) pro->deletedFiles(s.catalogDirectory_,d.seeds,d.message);
        if (d.kind=="Block viewer" && pro) {d.bytes=pro->image();d.aux=d.bytes.front();}
        if (d.kind=="Rename volume" && pro) init(pro->volumeName());
        if (d.kind=="New image") {init("UNTITLED"); d.offset=280;}
        if (d.kind=="Properties" || d.kind=="Rename") {
            if (!has) {s.catalogError_="Select an entry";return;}
            // CP/M: "3/NAME.EXT" whole, so that a rename can change the user area.
            init(dos || s.catalog_.cpmDisk() ? f.path : f.path.substr(f.path.rfind('/')+1));
            d.type=f.type;d.aux=f.aux;d.access=f.access;d.date=f.modified;d.time=f.modificationTime;
        }
        if (dos && isDosTool(d.kind)) startDosTool(s,*dos);
        else if (d.kind=="Verify" || d.kind=="Repair a copy") {
            if (pro) {
                std::vector<uint32_t> lost;
                if (pro->audit(lost,d.message,&d.lines)) {
                    d.offset=int(lost.size());
                    d.text="Allocation checked. "+std::to_string(pro->totalBlocks())+" blocks, "+
                        std::to_string(pro->freeBlocks())+" free, "+std::to_string(lost.size())+" unclaimed. "+
                        std::to_string(d.lines.size())+" files occupy multiple block ranges.";
                    for (auto b:lost) d.lines.push_back("Unclaimed block "+std::to_string(b));
                }
            } else {
                size_t bad=0,checked=0;
                uint64_t remaining=256u<<20;
                for (const auto& e:s.entries()) if (!e.directory) {
                    if (e.size>remaining) {d.message="Read budget exceeded. Partial result.";break;}
                    remaining-=e.size;
                    std::vector<uint8_t> data;
                    std::string error;
                    if (!e.readable || !s.catalog_.read(e.path,data,error)) {d.lines.push_back(e.path+" "+error);++bad;}
                    ++checked;
                }
                d.text=std::to_string(checked)+" entries checked, "+std::to_string(bad)+" unreadable.";
                if (dos && !s.catalog_.missingSectors()) {
                    const dos33fs::DiskSurvey survey(*dos);
                    d.lines.insert(d.lines.end(),survey.problems.begin(),survey.problems.end());
                    d.text+=" "+std::to_string(survey.unclaimed)+" sectors marked used but claimed by nothing.";
                }
            }
        }
        if (d.kind=="Edit" || d.kind=="Load or run" || d.kind=="CRC32" ||
            d.kind=="Compare files" || d.kind=="Disassemble") {
            if (!s.readableSelection() || !s.readPreview(f,d.bytes,s.catalogError_)) return;
            d.aux=dos && f.type==2?0x801:f.aux;
            if (d.kind=="CRC32") d.text=checksum(d.bytes);
            if (d.kind=="Disassemble") d.text=listing(d.bytes,d.aux,false);
            if (d.kind=="Compare files" && t.readableSelection()) {
                std::vector<uint8_t> other;
                if (t.readPreview(t.entries()[t.catalogSelection_],other,d.message)) {
                    const auto diff=std::mismatch(d.bytes.begin(),d.bytes.end(),other.begin(),other.end());
                    d.text=diff.first==d.bytes.end() && diff.second==other.end() ? "Identical bytes" :
                        "First difference at offset $"+hexWord(unsigned(diff.first-d.bytes.begin()));
                }
            }
            if (d.kind=="Edit") {
                if (d.bytes.size()>1024*1024) {s.catalogError_="Editor limit is 1 MiB";return;}
                auto text=d.bytes;
                if (dos && f.type==0) text=dos33fs::Dos33Disk::textFromDos(text);
                const bool cpmText=s.catalog_.cpmDisk() && cpmfs::extensionMeansText(f.path);
                const bool pascalText=!s.host() && s.catalog_.legacyDisk() &&
                    s.catalog_.legacyDisk()->format=="Pascal" && f.type==LegacyCatalog::kPascalText;
                if (cpmText) text=cpmfs::CpmDisk::textFromCpm(text);
                if (pascalText) text=textFromPascal(text);
                d.hex=(!s.host() && !(dos && f.type==0) && !(pro && f.type==4) && !cpmText && !pascalText) ||
                    std::any_of(text.begin(),text.end(),[](uint8_t c){return !c || c>=128;});
                if ((pro && f.type==0xfc) || (dos && f.type==2)) {
                    d.aux=f.aux?f.aux:0x801;
                    d.basic=commander::basicListing(d.bytes,uint16_t(d.aux),d.text);
                    if (!d.basic) d.message="Listing cannot preserve every byte. Showing hex.";
                }
                if (d.basic) d.hex=false;
                else if (d.hex) {
                    for (size_t n=0;n<d.bytes.size();++n) {
                        d.text+=hexWord(d.bytes[n]).substr(2);
                        d.text+=n%16==15?'\n':' ';
                    }
                } else {
                    for (size_t i=0;i<text.size();++i) {
                        if (text[i]=='\r' && i+1<text.size() && text[i+1]=='\n') continue;
                        d.text+=text[i]=='\r'?'\n':char(text[i]);
                    }
                }
                d.editor.resize(d.text.size()+65537);
                std::copy(d.text.begin(),d.text.end(),d.editor.begin());
            }
        }
        ImGui::OpenPopup("Disk tools");
    }
    const float em=ImGui::GetFontSize();
    const float width=std::min(em*38,ImGui::GetIO().DisplaySize.x*.83f);
    if (!ImGui::BeginPopupModal("Disk tools",nullptr,ImGuiWindowFlags_AlwaysAutoResize)) return;
    bool done=d.kind.empty();
    ImGui::TextUnformatted(d.kind.c_str());
    ImGui::PushTextWrapPos(width);
    // A tool on the whole disk names the disk, not the file that is selected.
    static const std::set<std::string> kWholeDisk{"Allocation map","Block viewer","Sector viewer","Compare blocks",
        "Convert image","Duplicate image","New image","Format image","Verify","Rename volume","Directory order",
        "Copy boot blocks","Repair a copy","Recover deleted","Krunch","Rescue files","Undo image write"};
    ImGui::TextDisabled("%s",d.original.empty()||kWholeDisk.count(d.kind)?s.location().c_str():d.original.c_str());
    ImGui::PopTextWrapPos();
    ImGui::Separator();
    ImGui::Dummy({width,0});    // else a dialog of wrapped text alone is a thin column
    const auto input=[&](const char* hint){
        ImGui::SetNextItemWidth(width);
        return ImGui::InputTextWithHint("##value",hint,d.input.data(),d.input.size(),ImGuiInputTextFlags_EnterReturnsTrue);
    };
    auto changed=[&](bool ok) {
        if (ok) {
            done=true;
            if (s.sameFile(t) && (t.catalogParents_.empty() || t.catalog_.place())) t.refresh();
        } else d.message=s.catalogError_.empty()?"Operation refused":s.catalogError_;
    };
    if (dos && isDosTool(d.kind)) renderDosTool(s,*dos,width);
    else if (d.kind=="Undo image write" && !diskHistory_.empty()) {
        const auto& undo=diskHistory_.back();
        ImGui::TextWrapped("Restore the previous image of %s? A cross-disk move has two history entries. Host files are unchanged.",undo.imagePath.c_str());
        if (ImGui::Button("Restore previous image") && commit) {
            undoing_=true;
            const bool ok=commit(undo,false,d.message);
            undoing_=false;
            if (ok) {
                for (auto& pane:panes_) if (pane.catalogPath_==undo.imagePath) pane.refresh();
                diskHistory_.pop_back(); done=true;
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Forget this backup") && !done) {diskHistory_.pop_back();done=true;}
    } else if (d.kind=="Go to path") {
        if (input(s.host()?"Host folder":"Directory or filename from volume root") || ImGui::Button("Go")) {
            std::string path=d.input.data();
            if (s.host()) {
                s.openHost(path);
                done=s.catalogError_.empty();
                if (!done) d.message=s.catalogError_;
            } else {
                if (pro && path.rfind("/"+pro->volumeName()+"/",0)==0) path.erase(0,pro->volumeName().size()+2);
                while (!path.empty() && path.front()=='/') path.erase(0,1);
                while (!path.empty() && path.back()=='/') path.pop_back();
                if (path.empty()) {s.catalogDirectory_.clear();s.selectCatalogFile(-1);s.updateCatalogRows();done=true;}
                for (const auto& entry:s.entries()) if (upper(entry.path)==upper(path)) {
                    if (entry.directory) {
                        s.catalogDirectory_=entry.path+"/";s.catalogSearch_[0]=0;
                        s.selectCatalogFile(-1);s.updateCatalogRows();
                    } else s.jump(entry.path);
                    done=true;break;
                }
                if (!done) d.message="Path not found";
            }
        }
    } else if (d.kind=="Batch rename" || d.kind=="Batch date") {
        const bool rename=d.kind=="Batch rename";
        bool valid=!d.indices.empty();
        if (rename) {
            ImGui::TextWrapped("* = original name, # = sequence number. Existing names are protected.");
            input("Name pattern");
        } else {
            int date[]={d.year,d.month,d.day}, time[]={d.hour,d.minute};
            if (ImGui::InputInt3("Year / month / day",date)) {d.year=date[0];d.month=date[1];d.day=date[2];}
            if (ImGui::InputInt2("Hours / minutes",time)) {d.hour=time[0];d.minute=time[1];}
            valid=valid && commander::validDate(d.year,d.month,d.day,d.hour,d.minute);
        }
        std::set<std::string> names;
        std::vector<std::string> next;
        for (int n:d.indices) {
            const auto& entry=s.entries()[n];
            const auto leaf=dos?entry.path:entry.path.substr(entry.path.rfind('/')+1);
            const auto name=rename?commander::batchName(d.input.data(),entry.path,next.size()+1):leaf;
            const auto path=entry.path.substr(0,entry.path.size()-leaf.size())+name;
            if (!names.insert(upper(path)).second || !entry.readable || name.empty() ||
                (pro && !prodosfs::isValidName(name)) || (dos && name.size()>30)) valid=false;
            next.push_back(name);
        }
        if (rename) for (const auto& entry:s.entries()) if (names.count(upper(entry.path))) valid=false;
        if (ImGui::BeginChild("##batch",{width,em*9},ImGuiChildFlags_Borders))
            for (size_t j=0;j<next.size();++j)
                ImGui::Text("%s  ->  %s",s.entries()[d.indices[j]].path.c_str(),next[j].c_str());
        ImGui::EndChild();
        if (!valid) ImGui::TextWrapped("Check the date, selection, names and collisions.");
        ImGui::BeginDisabled(!valid || !writable);
        if (ImGui::Button("Apply batch")) changed(s.mutate(commit,[&](auto* volume,auto* disk,std::string& error) {
            for (size_t j=next.size();j-->0;) {
                const auto& e=s.entries()[d.indices[j]];
                if (disk) {
                    if (!disk->editEntry(e.path,next[j],e.access!=0,error)) return false;
                } else {
                    prodosfs::Entry info;
                    info.name=next[j];info.fileType=e.type;info.auxType=e.aux;info.access=e.access;
                    info.createDate=e.created;info.createTime=e.creationTime;
                    info.modDate=rename?e.modified:prodosfs::packDate(d.year,d.month,d.day);
                    info.modTime=rename?e.modificationTime:prodosfs::packTime(d.hour,d.minute);
                    if (!volume->editEntry(e.path,info,error,true)) return false;
                }
            }
            return true;
        }));
        ImGui::EndDisabled();
    } else if (d.kind=="Identify and fix type") {
        ImGui::TextWrapped("%s",d.text.c_str());
        if (!d.lines.empty()) ImGui::TextWrapped("Current preview: %s",d.lines.front().c_str());
        if (d.type>=0) {
            ImGui::Text("ProDOS type $%02X / AUX $%04X",d.type,d.aux);
            if (pro && writable) {
                ImGui::Checkbox("Confirm these attributes",&d.confirm);
                if (d.confirm && ImGui::Button("Apply suggested type")) changed(s.mutate(commit,[&](auto* volume,auto*,std::string& error) {
                    prodosfs::Entry info;
                    std::vector<uint8_t> data;
                    if (!volume->readFile(f.path,data,&info,error)) return false;
                    info.fileType=uint8_t(d.type);info.auxType=uint16_t(d.aux);
                    return volume->editEntry(f.path,info,error,true);
                }));
            }
        }
    } else if (d.kind=="Convert text") {
        ImGui::Combo("Line endings",&d.choice,"Apple CR\0Unix LF\0Windows CRLF\0");
        ImGui::Checkbox("Set high bit (otherwise clear)",&d.highBit);
        ImGui::Checkbox("Expand tabs to four-column stops",&d.expandTabs);
        ImGui::Checkbox("Fold Latin-1 UTF-8 accents to ASCII",&d.cmos);
        ImGui::TextWrapped("Export to a new file. Non-ASCII characters can lose information.");
        if (ImGui::Button("Save converted text"))
            exportBytes(services,"CONVERTED.txt",commander::convertText(d.bytes,d.choice,d.highBit,d.expandTabs,d.cmos),d.message);
    } else if (d.kind=="Duplicate image") {
        ImGui::TextWrapped("Copy the complete saved image, including its container. Flush pending drive writes first.");
        if (ImGui::Button("Save exact copy")) {
            std::ifstream in(fsPath(s.catalogPath_),std::ios::binary|std::ios::ate);
            const auto length=in.tellg();
            if (length<=0 || length>64*1024*1024) d.message="Expected a readable image up to 64 MiB";
            else {
                d.bytes.resize(size_t(length));in.seekg(0);
                if (!in.read(reinterpret_cast<char*>(d.bytes.data()),length) ||
                    !matchesMediaVersion(stampMediaFile(s.catalogPath_,d.bytes.data(),d.bytes.size()),s.openedVersion_))
                    d.message="Image changed or unreadable. Refresh first.";
                else exportBytes(services,"COPY"+utf8(fsPath(s.catalogPath_).extension()),d.bytes,d.message);
            }
        }
    } else if (d.kind=="Convert image") {
        ImGui::Combo("Output",&d.choice,"PO\0DSK\0DO\0" "2MG\0");
        const bool dosOrder=d.choice==1 || d.choice==2;
        ImGui::TextWrapped("Logical blocks only. Original container metadata and track timing are omitted.");
        if (dosOrder && d.bytes.size()!=143360) ImGui::TextWrapped("DOS order requires a 140 KiB image.");
        else if (ImGui::Button("Export converted image")) {
            const char* ext[]={".po",".dsk",".do",".2mg"};
            const auto bytes=dosOrder?prodosfs::blockOrderToDosOrder(d.bytes):
                d.choice==3?commander::twoImg(d.bytes):d.bytes;
            prodosfs::ImageFile layout;
            std::vector<uint8_t> check;
            if (!prodosfs::readImageFile(bytes,ext[d.choice],layout,check,d.message) || check!=d.bytes)
                d.message="Conversion did not preserve the logical blocks";
            else exportBytes(services,std::string("DISK")+ext[d.choice],bytes,d.message);
        }
    } else if (d.kind=="Add to CP/M or Pascal copy") {
        ImGui::TextWrapped("Add %zu files to a separate copy of the opposite disk. CP/M uses 8.3 names and 128-byte records. Pascal appends DATA files.",d.indices.size());
        if (t.catalog_.cpmDisk()) {ImGui::InputInt("CP/M user",&d.row);d.row=std::clamp(d.row,0,15);}
        if (ImGui::Button("Export updated disk")) {
            d.message.clear();
            cpmfs::CpmDisk cp;
            LegacyCatalog pas;
            const bool cpm=t.catalog_.cpmDisk()!=nullptr;
            if (cpm) cp=*t.catalog_.cpmDisk();
            else pas=*t.catalog_.legacyDisk();
            for (int i:d.indices) {
                const auto& e=s.entries()[i];
                const auto name=upper(e.path.substr(e.path.rfind('/')+1));
                if (e.directory || !e.readable) {d.message="Select individual files";break;}
                if (!s.readPreview(e,d.bytes,d.message)) break;
                if (cpm) {
                    for (const auto& entry:cp.list()) if (!entry.stranded && entry.user==d.row && upper(entry.name)==name)
                        d.message="CP/M name already exists";
                    if (!d.message.empty() || !cp.writeFile(d.row,name,d.bytes,d.message)) break;
                    if (!cp.readFile(d.row,name,d.second,d.message) || d.second.size()<d.bytes.size() ||
                        !std::equal(d.bytes.begin(),d.bytes.end(),d.second.begin())) {d.message="Verification failed";break;}
                } else if (!pas.appendPascal(name,d.bytes,d.message)) break;
            }
            if (d.message.empty()) exportBytes(services,"UPDATED.po",cpm?cp.imageInOrder(cpmfs::SectorOrder::Prodos):pas.data,d.message);
        }
    } else if (d.kind=="Allocation map" && pro && !d.lines.empty()) {
        ImGui::SliderInt("Page",&d.offset,0,int((d.lines.size()-1)/512),"%d",ImGuiSliderFlags_AlwaysClamp);
        ImGui::TextWrapped("Green free · blue file · gold metadata · red unclaimed. Select a block for details.");
        const float u=width/32;
        const auto start=ImGui::GetCursorScreenPos();
        ImGui::InvisibleButton("##map",{width,16*u});
        const auto mouse=ImGui::GetIO().MousePos;
        for (size_t n=0;n<512 && d.offset*512+n<d.lines.size();++n) {
            const int index=int(n)+d.offset*512;
            const auto use=diskview::BlockUse(d.indices[index]);
            const auto color=use==diskview::BlockUse::Free ? IM_COL32(50,150,95,255) :
                use==diskview::BlockUse::Unowned ? IM_COL32(220,65,58,255) :
                use<=diskview::BlockUse::Index ? IM_COL32(210,160,50,255) : IM_COL32(60,108,190,255);
            const ImVec2 a{start.x+u*(n%32),start.y+u*(n/32)}, b{a.x+u-1,a.y+u-1};
            ImGui::GetWindowDrawList()->AddRectFilled(a,b,color);
            if (index==d.row) ImGui::GetWindowDrawList()->AddRect(a,b,IM_COL32_WHITE);
            if (ImGui::IsItemHovered() && mouse.x>=a.x && mouse.y>=a.y && mouse.x<b.x && mouse.y<b.y) {
                ImGui::SetTooltip("%s",d.lines[index].c_str());
                if (ImGui::IsMouseClicked(0)) d.row=index;
            }
        }
        ImGui::TextWrapped("%s",d.lines[d.row].c_str());
        if (!d.details.empty()) {
            ImGui::Text("Selected file · %zu blocks",d.details.size());
            if (ImGui::BeginChild("##fileblocks",{width,em*4}))
                for (const auto& number:d.details) {
                    if (ImGui::SmallButton(number.c_str())) {d.row=std::atoi(number.c_str());d.offset=d.row/512;}
                    if (ImGui::GetContentRegionAvail().x>6*em && ImGui::GetItemRectMax().x<start.x+width-6*em) ImGui::SameLine();
                }
            ImGui::EndChild();
        }
        if (ImGui::Button("Export allocation report")) {
            std::string report;
            for (const auto& line:d.lines) report+=line+"\n";
            exportBytes(services,"BLOCKS.txt",{report.begin(),report.end()},d.message);
        }
        ImGui::SameLine();
        if (ImGui::Button("Zero free blocks in a copy")) {
            std::vector<uint32_t> lost;
            if (pro->audit(lost,d.message)) {
                auto copy=pro->image();
                for (size_t i=0;i<d.indices.size();++i) if (d.indices[i]==int(diskview::BlockUse::Free))
                    std::fill_n(copy.begin()+i*512,512,0);
                exportBytes(services,"CLEAN.po",copy,d.message);
            }
        }
    } else if (d.kind=="Delete") {
        const auto list=s.treeSelection();
        ImGui::TextWrapped("%zu entries including descendants. %s",list.size(),
            s.host()?"Host files get a .pom2-deleted backup.":"The selected entries will be removed from this image.");
        if (ImGui::BeginChild("##deleting",{width,em*7},ImGuiChildFlags_Borders))
            for (int i:list) ImGui::TextUnformatted(s.entries()[i].path.c_str());
        ImGui::EndChild();
        ImGui::Checkbox("Confirm these entries",&d.confirm);
        const bool busy=s.host() && std::any_of(list.begin(),list.end(),[&](int i) {
            return inUse(fsPath(s.hostPath_)/fsPath(s.entries()[i].path));
        });
        if (busy) ImGui::TextWrapped("Selection includes a directory, link or file in use.");
        ImGui::BeginDisabled(!d.confirm || busy);
        if (ImGui::Button("Delete selected")) changed(s.removeSelected(commit));
        ImGui::EndDisabled();
    } else if (d.kind=="Properties" || d.kind=="Rename") {
        input("Name");
        const std::string name=d.input.data();
        if (flat) ImGui::TextDisabled("%s",s.catalog_.cpmDisk() ? "USER/NAME.EXT, user 0-15" : "1-15 characters");
        if (d.kind=="Properties") {
            ImGui::Text("%u bytes  ·  %u %s",unsigned(f.size),unsigned(f.blocks),dos?"sectors":"blocks");
            if (pro || dos) {
                ImGui::BeginDisabled(f.directory || !writable);
                hexInput("Type ($)",d.type,2);
                ImGui::SameLine();hexInput("Aux ($)",d.aux);
                ImGui::EndDisabled();
                if (pro) {
                    ImGui::Text("Created %s",dateLabel(f.created,f.creationTime).c_str());
                    ImGui::Text("Modified %s",dateLabel(d.date,d.time).c_str());
                    hexInput("Date ($)",d.date);ImGui::SameLine();hexInput("Time ($)",d.time);
                    for (auto pair:{std::pair<const char*,int>{"Read",1},{"Write",2},{"Rename",64},{"Destroy",128},{"Backup",32}}) {
                        bool on=d.access&pair.second;
                        if (ImGui::Checkbox(pair.first,&on)) d.access^=pair.second;
                        if (pair.second!=32) ImGui::SameLine();
                    }
                } else {
                    bool locked=d.access!=0;
                    if (ImGui::Checkbox("Locked",&locked)) d.access=int(locked);
                }
            }
        }
        ImGui::BeginDisabled(!writable && !flat && !s.host());
        if (ImGui::Button("Apply")) {
            if (s.host()) {
                std::error_code ec;
                const auto next=fsPath(s.hostPath_)/fsPath(name);
                if (name.empty() || name=="." || name==".." || name.find_first_of("/\\:")!=std::string::npos ||
                    fs::exists(fs::symlink_status(next,ec)) || f.directory || inUse(hostPath)) {
                    d.message="Choose a new name for an unmounted regular file";
                } else {
                    // Not a hard link: FAT and exFAT (SD cards, USB sticks) have none.
                    if (!pom2::moveFileToNewPath(hostPath,next,ec)) d.message=ec.message();
                    else { s.refresh();s.jump(name);done=true; }
                }
            } else if (flat) changed(s.mutateFlat(commit,[&](FlatVolume& volume,std::string& error) {
                return volume.rename(f.path,name,error);
            }));
            else changed(s.mutate(commit,[&](auto* volume,auto* disk,std::string& error) {
                if (volume) {
                    if ((d.date && (!((d.date>>5)&15) || ((d.date>>5)&15)>12 || !(d.date&31))) ||
                        (d.time>>8)>23 || (d.time&255)>59) {error="Invalid ProDOS date or time";return false;}
                    prodosfs::Entry info;
                    info.name=name;info.access=uint8_t(d.access);info.fileType=uint8_t(d.type);info.auxType=uint16_t(d.aux);
                    info.createDate=f.created;info.createTime=f.creationTime;info.modDate=uint16_t(d.date);info.modTime=uint16_t(d.time);
                    return volume->editEntry(f.path,info,error,true);
                }
                if (d.type!=f.type || d.aux!=f.aux) {
                    if ((d.type!=0 && d.type!=1 && d.type!=2 && d.type!=4) || (d.aux!=f.aux && d.type!=4)) {
                        error="DOS types 00, 01, 02 or 04. Only binary has a load address.";return false;
                    }
                    std::vector<uint8_t> data;
                    if (!s.catalog_.read(f.path,data,error) ||
                        !disk->writeFile(f.path,static_cast<dos33fs::FileType>(d.type),data,uint16_t(d.aux),error)) return false;
                }
                return disk->editEntry(f.path,name,d.access!=0,error);
            }));
        }
        ImGui::EndDisabled();
    } else if (d.kind=="Edit" || d.kind=="New text file") {
        const bool creating=d.kind=="New text file";
        if (creating) input("Filename");
        if (d.basic) ImGui::TextDisabled("Applesoft BASIC · numbered lines");
        else ImGui::TextDisabled("%s",d.hex?"Hex bytes, separated by whitespace":
            s.host()?"Text · the file's line endings are kept":"Text · Apple line endings on disk");
        // ImGui's Escape puts back the text as it was when the field took the
        // focus, which lost everything typed. Here Escape asks to close, with
        // the "Discard unsaved edits?" question below, and the text stays.
        const bool escaped=ImGui::IsKeyPressed(ImGuiKey_Escape,false);
        const bool wasDirty=d.dirty;
        const auto typed=escaped?d.editor:std::vector<char>{};
        if (ImGui::InputTextMultiline("##edit",d.editor.data(),d.editor.size(),{width,em*15},ImGuiInputTextFlags_AllowTabInput)) d.dirty=true;
        if (escaped && ImGui::IsItemDeactivated()) {d.editor=typed;d.dirty=wasDirty;}
        if (ImGui::Button("Revert changes")) {
            std::fill(d.editor.begin(),d.editor.end(),0);
            std::copy(d.text.begin(),d.text.end(),d.editor.begin());
            d.dirty=d.discard=false;
        }
        ImGui::SameLine();
        if (ImGui::Button("Save as text on host")) {
            std::string listingText=d.editor.data();
            exportBytes(services,"EDIT.txt",{listingText.begin(),listingText.end()},d.message);
        }
        ImGui::BeginDisabled(!writable && !flat && !s.host());
        if ((writable || flat) && !creating) {
            ImGui::Checkbox("Save as new disk file",&d.cmos);
            if (d.cmos) input("New name");
        }
        if (ImGui::Button("Save changes")) {
            std::vector<uint8_t> bytes;
            d.message.clear();
            if (d.basic) {
                std::vector<applesoft::TokenizeError> errors;
                if (!applesoft::tokenize(d.editor.data(),bytes,errors,uint16_t(d.aux)))
                    d.message=errors.empty()?"Invalid listing":"Line "+std::to_string(errors[0].sourceLine)+" "+errors[0].message;
            } else if (d.hex) {
                int high=-1;
                for (const unsigned char c:std::string(d.editor.data())) {
                    if (std::isspace(c)) continue;
                    if (!std::isxdigit(c)) {d.message="Invalid hex digit";break;}
                    const int value=c<='9'?c-'0':std::toupper(c)-'A'+10;
                    if (high<0) high=value;
                    else {bytes.push_back(uint8_t(high*16+value));high=-1;}
                }
                if (high>=0) d.message="Incomplete hex byte";
            } else {
                bytes.assign(d.editor.data(),d.editor.data()+std::strlen(d.editor.data()));
                if (dos) bytes=dos33fs::Dos33Disk::textToDos(bytes);
                else if (pro) bytes=textToProdos(bytes);
                else if (s.host()) bytes=commander::restoreLineEndings(d.bytes,d.editor.data());
            }
            if (d.message.empty() && s.host()) {
                const auto stamp=stampMediaFile(utf8(hostPath),true);
                std::error_code ec;
                if (!stamp.known || stamp.hash!=hashMediaBytes(d.bytes.data(),d.bytes.size()) ||
                    inUse(hostPath) || fs::is_symlink(fs::symlink_status(hostPath,ec)))
                    d.message="Source changed, mounted or linked";
                else if (writeFileAtomic(hostPath,bytes.data(),bytes.size(),ec,true)) {s.refresh();done=true;}
                else d.message=ec.message();
            } else if (d.message.empty() && flat) changed(s.mutateFlat(commit,[&](FlatVolume& volume,std::string& error) {
                std::string path=f.path;
                uint8_t kind=f.type;
                if (!d.hex && std::any_of(bytes.begin(),bytes.end(),[](uint8_t c){return c>=128;})) {
                    error="CP/M and Pascal text is plain ASCII";return false;
                }
                if (!creating && !d.hex) {
                    if (volume.cpm()) bytes=cpmfs::CpmDisk::textToCpm(bytes);
                    else {
                        std::vector<uint8_t> pages;
                        if (!textToPascal(bytes,pages,error)) return false;
                        // The first page is the Pascal editor's own: keep it.
                        std::copy_n(d.bytes.begin(),std::min<size_t>(1024,d.bytes.size()),pages.begin());
                        bytes=std::move(pages);
                    }
                }
                if (creating || d.cmos) {
                    FlatVolume::Source from;
                    from.leaf=d.input.data();
                    if (creating) from.prodosType=4;
                    else if (volume.cpm()) {from.cpm=true;from.user=std::atoi(f.path.c_str());}
                    else from.pascalKind=f.type;
                    if (!volume.place(std::move(from),bytes,path,kind,error)) return false;
                    if (std::any_of(s.entries().begin(),s.entries().end(),[&](const auto& e){return upper(e.path)==upper(path);})) {
                        error="Choose a new file name";return false;
                    }
                }
                return volume.write(path,kind,bytes,error);
            }));
            else if (d.message.empty()) changed(s.mutate(commit,[&](auto* volume,auto* disk,std::string& error) {
                if (creating || d.cmos) {
                    const auto name=upper(d.input.data());
                    const auto path=s.catalogDirectory_+name;
                    if (name.empty() || name.back()==' ' || name.find_first_of("/\\:")!=std::string::npos ||
                        std::any_of(s.entries().begin(),s.entries().end(),[&](const auto& e){return upper(e.path)==upper(path);})) {
                        error="Choose a new file name";return false;
                    }
                    const auto type=creating?uint8_t(volume?4:0):f.type;
                    const auto aux=creating?uint16_t(0):f.aux;
                    return volume?volume->writeFile(path,type,aux,bytes,error):
                        disk->writeFile(path,static_cast<dos33fs::FileType>(type),bytes,aux,error);
                }
                return volume?volume->writeFile(f.path,f.type,f.aux,bytes,error,copyrules::isSparse(f)):
                    disk->writeFile(f.path,static_cast<dos33fs::FileType>(f.type),bytes,f.aux,error);
            }));
        }
        ImGui::EndDisabled();
    } else if (d.kind=="Mark by pattern" || d.kind=="Find contents" || d.kind=="Directory tree") {
        const bool mark=d.kind=="Mark by pattern";
        const bool tree=d.kind=="Directory tree";
        if (!tree) {
            const bool enter=input(mark?"*.SYSTEM, TYPE=BIN, AUX=$2000, SIZE>8192 or LOCKED":"Text to find");
            if (!mark) ImGui::InputTextWithHint("##scope","Optional pattern, TYPE=BIN, LOCKED ...",d.extra.data(),d.extra.size());
            if (ImGui::Button(mark?"Mark matches":"Search") || enter) {
                d.lines.clear(); d.details.clear();
                d.message.clear();
                if (mark) {
                    s.marks_.clear();
                    for (int i:s.catalogRows_) if (s.entries()[i].readable && criterion(s.catalog_,s.entries()[i],d.input.data(),s.host()))
                        s.marks_.insert(i);
                    done=true;
                } else if (d.input[0]) {
                    uint64_t budget=128u<<20;
                    size_t skipped=0;
                    for (const auto& entry:s.entries()) if (!entry.directory) {
                        if (d.extra[0] && !criterion(s.catalog_,entry,d.extra.data(),s.host())) continue;
                        std::vector<uint8_t> data;
                        std::string why;
                        if (!entry.readable || entry.size>budget || !s.readPreview(entry,data,why)) {++skipped;continue;}
                        budget-=std::min<uint64_t>(data.size(),budget);
                        for (auto& b:data) b&=127;
                        std::string content(data.begin(),data.end());
                        const auto hit=upper(content).find(upper(d.input.data()));
                        if (hit!=std::string::npos) {
                            d.lines.push_back(entry.path);
                            auto snippet=content.substr(hit>16?hit-16:0,64);
                            for (auto& ch:snippet) if (ch<32 || ch==127) ch=' ';
                            d.details.push_back("$"+hexWord(unsigned(hit))+"  "+snippet);
                        }
                    }
                    d.message=std::to_string(d.lines.size())+" matches, "+std::to_string(skipped)+" skipped";
                }
            }
        }
        if (!mark) {
            if (ImGui::BeginChild("##results",{width,em*14},ImGuiChildFlags_Borders)) {
                if (tree) {
                    std::map<std::string,std::vector<int>> children;
                    std::map<std::string,uint64_t> totals;
                    for (size_t i=0;i<s.entries().size();++i) {
                        const auto& entry=s.entries()[i];
                        const auto slash=entry.path.rfind('/');
                        auto parent=slash==std::string::npos?"":entry.path.substr(0,slash);
                        children[parent].push_back(int(i));
                        while (!parent.empty()) {
                            totals[parent]+=entry.size;
                            const auto pos=parent.rfind('/');
                            if (pos==std::string::npos) break;
                            parent.resize(pos);
                        }
                    }
                    const auto show=[&](auto&& self,const std::string& path,int depth)->void {
                        if (depth>64 || done) return;
                        for (int n:children[path]) {
                            const auto& e=s.entries()[n];
                            const auto leaf=e.path.substr(e.path.rfind('/')+1);
                            ImGui::PushID(n);
                            if (e.directory) {
                                const bool open=ImGui::TreeNodeEx("##dir",ImGuiTreeNodeFlags_OpenOnArrow,
                                    "%s   %llu bytes",leaf.c_str(),(unsigned long long)totals[e.path]);
                                if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0)) {s.jump(e.path);done=true;}
                                if (open) {self(self,e.path,depth+1);ImGui::TreePop();}
                            } else {
                                const auto label=leaf+"   $"+hexWord(e.type).substr(2)+"   "+std::to_string(e.size)+" bytes";
                                if (ImGui::Selectable(label.c_str())) {s.jump(e.path);done=true;}
                            }
                            ImGui::PopID();
                            if (done) break;
                        }
                    };
                    show(show,"",0);
                    if (s.catalog_.cpmDisk()) for (int user=0;user<16;++user) {
                        const auto name=std::to_string(user);
                        for (const auto& area : {name, name+"-unseen"})
                            if (children.count(area) && ImGui::TreeNode(area.c_str())) {show(show,area,1);ImGui::TreePop();}
                    }
                } else for (size_t j=0;j<d.lines.size();++j) {
                    if (ImGui::Selectable(d.lines[j].c_str())) {s.jump(d.lines[j]);done=true;break;}
                    if (j<d.details.size()) ImGui::TextDisabled("%s",d.details[j].c_str());
                }
            }
            ImGui::EndChild();
        }
    } else if (d.kind=="Load or run" || d.kind=="Disassemble") {
        const bool disasm=d.kind=="Disassemble";
        bool rebuild=hexInput("Start address ($)",d.aux);
        if (disasm) {
            ImGui::SameLine();
            if (ImGui::Checkbox("65C02",&d.cmos)) rebuild=true;
            if (rebuild) d.text=listing(d.bytes,d.aux,d.cmos);
            if (ImGui::BeginChild("##asm",{width,em*15},ImGuiChildFlags_Borders)) ImGui::TextUnformatted(d.text.c_str());
            ImGui::EndChild();
            if (ImGui::Button("Copy listing")) ImGui::SetClipboardText(d.text.c_str());
        } else if (services.programAction) {
            if (rebuild) d.second.clear();
            const auto guestType=dos?prodosTypeFromDos33(f.type):f.type;
            if (services.runCommand && (pro || dos) && s.catalogParents_.empty() &&
                (guestType==0xfc || guestType==0xfa || guestType==0xff || guestType==6)) {
                const auto path=pro?"/"+pro->volumeName()+"/"+f.path:f.path;
                const auto command=(guestType==0xff?"-":guestType==6?"BRUN ":"RUN ")+path;
                const bool valid=command.size()<128 && !path.empty() &&
                    path.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789./ ")==std::string::npos;
                ImGui::TextWrapped("%s",command.c_str());
                ImGui::TextWrapped("Requires a mounted volume and the correct idle prompt. DOS uses its current drive. Use Integer BASIC for INT, BASIC.SYSTEM for SYS.");
                ImGui::Checkbox("Prompt ready, replace current program",&d.cmos);
                ImGui::BeginDisabled(!valid || !d.cmos);
                if (ImGui::Button("Run through guest OS")) {
                    if (!matchesMediaVersion(stampMediaFile(s.catalogPath_,true),s.openedVersion_))
                        d.message="Disk changed. Refresh first.";
                    else services.runCommand(s.catalogPath_,command,d.message);
                    d.cmos=false;
                }
                ImGui::EndDisabled();
                ImGui::Separator();
            }
            ImGui::Text("%zu bytes · main RAM",d.bytes.size());
            if (ImGui::Button("Compare with RAM")) {
                if (services.programAction(Action::Compare,uint16_t(d.aux),d.bytes,d.message) && services.readMain)
                    d.second=services.readMain(uint16_t(d.aux),d.bytes.size());
            }
            if (!d.second.empty() && d.second.size()==d.bytes.size()) {
                ImGui::TextDisabled("Address   File / RAM   ·   changed bytes in orange");
                if (ImGui::BeginChild("##diff",{width,em*9},ImGuiChildFlags_Borders,ImGuiWindowFlags_HorizontalScrollbar)) {
                    ImGuiListClipper clip;
                    clip.Begin(int((d.bytes.size()+7)/8));
                    while (clip.Step()) for (int line=clip.DisplayStart;line<clip.DisplayEnd;++line) {
                        ImGui::Text("%04X",d.aux+line*8);
                        for (size_t j=line*8;j<std::min(d.bytes.size(),size_t(line+1)*8);++j) {
                            ImGui::SameLine();
                            const bool diff=d.bytes[j]!=d.second[j];
                            if (diff) ImGui::PushStyleColor(ImGuiCol_Text,ImVec4(1,.6f,.2f,1));
                            ImGui::Text("%02X/%02X",d.bytes[j],d.second[j]);
                            if (diff) ImGui::PopStyleColor();
                        }
                    }
                }
                ImGui::EndChild();
            }
            ImGui::Checkbox("Allow overwriting main RAM",&d.confirm);
            ImGui::BeginDisabled(!d.confirm);
            if (ImGui::Button("Load")) services.programAction(Action::Load,uint16_t(d.aux),d.bytes,d.message);
            ImGui::SameLine();
            if (ImGui::Button("Load in debugger")) services.programAction(Action::Debug,uint16_t(d.aux),d.bytes,d.message);
            ImGui::SameLine();
            if (ImGui::Button("Load and jump")) services.programAction(Action::Run,uint16_t(d.aux),d.bytes,d.message);
            ImGui::EndDisabled();
        }
    } else if (d.kind=="Directory order" && pro) {
        ImGui::TextWrapped("Physical order affects which .SYSTEM starts. Check the first SYS entry before saving.");
        if (ImGui::BeginChild("##order",{width,em*12},ImGuiChildFlags_Borders))
            for (size_t i=0;i<d.lines.size();++i) if (ImGui::Selectable(d.lines[i].c_str(),d.row==int(i))) d.row=int(i);
        ImGui::EndChild();
        if (ImGui::Button("Name")) std::sort(d.lines.begin(),d.lines.end());
        ImGui::SameLine();
        const bool byType=ImGui::Button("Type");
        ImGui::SameLine();
        if (ImGui::Button("Date") || byType) {
            std::map<std::string,uint64_t> keysByName;
            for (const auto& e:s.entries()) {
                const auto y=e.modified>>9;
                const auto date=e.modified?e.modified+(y<40?51200:0):0;
                keysByName[e.path]=byType?e.type:(uint64_t(date)<<16)+e.modificationTime;
            }
            std::sort(d.lines.begin(),d.lines.end(),[&](const auto& a,const auto& b){
                return std::make_pair(keysByName.at(s.catalogDirectory_+a),a)<std::make_pair(keysByName.at(s.catalogDirectory_+b),b);
            });
        }
        ImGui::SameLine();
        if (ImGui::Button("Reset")) {
            std::vector<prodosfs::Entry> rows;
            if (pro->list(s.catalogDirectory_,rows,d.message)) {
                d.lines.clear();
                for (const auto& e:rows) d.lines.push_back(e.name);
            }
        }
        if (ImGui::Button("Up") && d.row>0) {std::swap(d.lines[d.row],d.lines[d.row-1]);--d.row;}
        ImGui::SameLine();
        if (ImGui::Button("Down") && d.row+1<int(d.lines.size())) {std::swap(d.lines[d.row],d.lines[d.row+1]);++d.row;}
        if (s.catalogDirectory_.empty()) {
            for (const auto& name:d.lines) {
                const auto key=upper(name);
                if (key.size()<7 || key.substr(key.size()-7)!=".SYSTEM") continue;
                if (std::any_of(s.entries().begin(),s.entries().end(),[&](const auto& e){
                    return e.path==name && e.type==0xff;
                })) {ImGui::Text("First SYS candidate: %s",name.c_str());break;}
            }
        }
        ImGui::Checkbox("Write directory order",&d.confirm);
        if (d.confirm && ImGui::Button("Save order")) {
            changed(s.mutate(commit,[&](auto* volume,auto*,std::string& error) {
                return volume && volume->reorder(s.catalogDirectory_,d.lines,error);
            }));
            if (done) {s.physicalOrder_=true;s.sortRows();}
        }
    } else if (d.kind=="Rename volume") {
        input("Volume name");
        if (ImGui::Button("Rename volume")) changed(s.mutate(commit,[&](auto* volume,auto*,std::string& error){
            return volume && volume->renameVolume(d.input.data(),error);
        }));
    } else if (d.kind=="Format image") {
        ImGui::TextWrapped("Erase every file including locked entries on %s and create an empty data disk in the same format.",s.catalogParents_.empty()?s.catalogPath_.c_str():s.catalogLocation_.c_str());
        if (pro) ImGui::InputTextWithHint("##volume","New volume name",d.extra.data(),d.extra.size());
        input("Type ERASE to confirm");
        ImGui::BeginDisabled(!writable || std::string(d.input.data())!="ERASE" ||
            (pro && !prodosfs::isValidName(d.extra.data())));
        if (ImGui::Button("Erase and format")) changed(s.mutate(commit,[&](auto* volume,auto* disk,std::string& error) {
            if (volume) {
                auto bytes=prodosfs::ProDOSDisk::format(volume->totalBlocks(),d.extra.data(),error);
                if (bytes.size()!=volume->image().size()) {error="Unexpected volume geometry";return false;}
                return volume->open(std::move(bytes),error);
            }
            auto bytes=diskbuild::blankDos33();
            const auto order=disk->order();
            if (order==dos33fs::SectorOrder::Prodos) bytes=prodosfs::dosOrderToBlockOrder(bytes);
            return disk->open(std::move(bytes),order,error);
        }));
        ImGui::EndDisabled();
    } else if (d.kind=="Krunch") {
        ImGui::TextWrapped("Move the files of this Pascal disk together, so that the free blocks are in one piece. A Pascal file needs one piece.");
        ImGui::TextWrapped("%s",s.catalog_.freeSpace(size_t(std::max(0,s.catalogView_))).c_str());
        if (ImGui::Button("Krunch this disk"))
            changed(s.mutateFlat(commit,[](FlatVolume& volume,std::string& error) { return volume.krunch(error); }));
    } else if (d.kind=="New image") {
        ImGui::Combo("Format",&d.choice,"ProDOS\0DOS 3.3, 140 KB\0CP/M, 140 KB\0Apple Pascal\0");
        enum { ProDOS, Dos, Cpm, Pascal };
        if (d.choice==Pascal) {
            input("Pascal volume name, 1 to 7 characters");
            ImGui::Checkbox("800 KB instead of 140 KB",&d.basic);
        }
        if (d.choice==Cpm) ImGui::TextWrapped("A data disk, without the CP/M system.");
        if (d.choice==ProDOS) {
            input("ProDOS volume name");ImGui::InputInt("Blocks",&d.offset);
            ImGui::Checkbox("2MG container",&d.cmos);
            if (pro) ImGui::Checkbox("Copy boot blocks, PRODOS and BASIC.SYSTEM from this disk",&d.highBit);
        }
        if (ImGui::Button("Save new data disk")) {
            d.message.clear();
            const bool prodos=d.choice==ProDOS;
            auto image=d.choice==Dos ? diskbuild::blankDos33() : d.choice==Cpm ? FlatVolume::blankCpm() :
                d.choice==Pascal ? FlatVolume::blankPascal(d.basic?1600:280,d.input.data(),d.message) :
                prodosfs::ProDOSDisk::format(uint32_t(d.offset),d.input.data(),d.message);
            if (!image.empty() && prodos && d.highBit && pro &&
                !commander::installSystem(*pro,image,d.message)) image.clear();
            if (!image.empty() && prodos && d.cmos) exportBytes(services,"DATA.2mg",commander::twoImg(image),d.message);
            else if (!image.empty()) exportBytes(services,prodos || d.choice==Pascal?"DATA.po":"DATA.dsk",image,d.message);
        }
    } else if (d.kind=="Block viewer" && pro) {
        if (ImGui::InputInt("Block",&d.offset)) {
            d.offset=std::clamp(d.offset,0,int(pro->totalBlocks())-1);
            d.row=d.offset*512;
            d.aux=d.bytes[d.row];
        }
        if (ImGui::BeginChild("##block",{width,em*13},ImGuiChildFlags_Borders,ImGuiWindowFlags_HorizontalScrollbar)) {
            for (int n=0;n<512;n+=16) {
                ImGui::Text("%03X",n);
                for (int j=0;j<16;++j) {
                    const int i=d.offset*512+n+j;
                    ImGui::SameLine();ImGui::PushID(i);
                    if (ImGui::Selectable(hexWord(d.bytes[i]).substr(2).c_str(),d.row==i,0,{em*1.6f,em})) {
                        d.row=i;d.aux=d.bytes[i];
                    }
                    ImGui::PopID();
                }
            }
        }
        ImGui::EndChild();
        hexInput("Byte ($)",d.aux,2);
        ImGui::SameLine();
        if (ImGui::Button("Patch in copy")) d.bytes[d.row]=uint8_t(d.aux);
        if (ImGui::Button("Save edited .po")) exportBytes(services,"PATCHED.po",d.bytes,d.message);
        ImGui::SameLine();
        if (ImGui::Button("Extract block")) exportBytes(services,"BLOCK.bin",
            std::vector<uint8_t>(d.bytes.begin()+d.offset*512,d.bytes.begin()+d.offset*512+512),d.message);
    } else if (d.kind=="Copy boot blocks" && pro && t.catalog_.proDisk()) {
        ImGui::TextWrapped("Save the opposite ProDOS volume with blocks 0 and 1 from this volume.");
        if (ImGui::Button("Save boot copy")) {
            auto out=*t.catalog_.prodosBlocks();
            std::copy_n(pro->image().begin(),1024,out.begin());
            exportBytes(services,"BOOT.po",out,d.message);
        }
    } else if (d.kind=="Recover deleted" && pro) {
        ImGui::TextWrapped("Possible deleted files in this folder. A free block may have been reused. Export to a new host file. \"Doubtful\": the disk does not say which reading or which file is right, so check the exported file.");
        if (ImGui::BeginChild("##recover",{width,em*10},ImGuiChildFlags_Borders)) {
            for (const auto& e:d.seeds) {
                const auto label=e.name+" · block "+std::to_string(e.keyPointer)+
                    (e.doubtful ? " · doubtful" : "")+
                    (e.doubtful && e.swappedIndex ? ", index read as ProDOS 1.3 or later leaves it" : "");
                if (ImGui::Selectable(label.c_str()) && pro->readDeleted(e,d.bytes,d.message))
                    exportBytes(services,hostNameForGuestFile(e.name,e.fileType,e.auxType),d.bytes,d.message);
            }
        }
        ImGui::EndChild();
    } else if (d.kind=="Rescue files") {
        ImGui::TextWrapped("Extract readable files to the opposite host folder. Inaccessible entries and conflicts are logged.");
        if (ImGui::Button("Extract and log")) {
            std::string log;
            size_t count=0;
            uint64_t budget=256u<<20;
            for (const auto& e:s.entries()) if (!e.directory) {
                auto leaf=CatalogPane::suggestedName(s.catalog_,e);
                std::string why;
                std::error_code ec;
                if (leaf.empty() || fsPath(leaf).has_parent_path() || fsPath(leaf).has_root_path() ||
                    !e.readable || e.size>budget || !s.catalog_.read(e.path,d.bytes,why)) {
                    log+="Skipped "+e.path+" "+why+"\n";continue;
                }
                budget-=std::min<uint64_t>(d.bytes.size(),budget);
                leaf=CatalogPane::suggestedName(s.catalog_,e,&d.bytes);
                if (writeFileAtomic(fsPath(t.hostPath_)/fsPath(leaf),d.bytes.data(),d.bytes.size(),ec,false)) ++count;
                else log+="Skipped "+e.path+" "+ec.message()+"\n";
            }
            d.message=std::to_string(count)+" files rescued.\n"+log;
            std::error_code ec;
            if (!writeFileAtomic(fsPath(t.hostPath_)/"RESCUE.LOG",d.message.data(),d.message.size(),ec,false))
                d.message+="Could not save RESCUE.LOG";
            t.refresh();
        }
    } else {
        ImGui::TextWrapped("%s",d.text.c_str());
        if (!d.lines.empty()) {
            if (ImGui::BeginChild("##report",{width,em*10},ImGuiChildFlags_Borders)) {
                ImGuiListClipper clip;
                clip.Begin(int(d.lines.size()));
                while (clip.Step()) for (int j=clip.DisplayStart;j<clip.DisplayEnd;++j)
                    ImGui::TextUnformatted(d.lines[j].c_str());
            }
            ImGui::EndChild();
        }
        if ((d.kind=="Verify" || d.kind=="Compare blocks" || d.kind=="Repair a copy") &&
            ImGui::Button("Export report")) {
            std::string report=d.text+"\n"+d.message+"\n";
            for (const auto& line:d.lines) report+=line+"\n";
            exportBytes(services,"REPORT.txt",{report.begin(),report.end()},d.message);
        }
        if (d.kind=="Repair a copy" && pro && d.offset>0) {
            ImGui::Checkbox("Free unclaimed blocks in a new copy only",&d.confirm);
            if (d.confirm && ImGui::Button("Export repaired .po")) {
                prodosfs::ProDOSDisk repaired;
                if (repaired.open(pro->image(),d.message) && repaired.reclaimLost(d.message))
                    exportBytes(services,"REPAIRED.po",repaired.image(),d.message);
            }
        }
    }
    if (!d.message.empty()) {
        ImGui::PushTextWrapPos(width);
        ImGui::TextUnformatted(d.message.c_str());
        ImGui::PopTextWrapPos();
    }
    if (ImGui::Button("Close") || ImGui::IsKeyPressed(ImGuiKey_Escape,false)) {
        if (d.dirty) d.discard=true;
        else done=true;
    }
    if (d.discard && !done) {
        ImGui::TextUnformatted("Discard unsaved edits?");
        if (ImGui::Button("Discard")) done=true;
        ImGui::SameLine();
        if (ImGui::Button("Keep editing")) d.discard=false;
    }
    if (done) {
        ImGui::CloseCurrentPopup();
        d={};
    }
    ImGui::EndPopup();
}
} // namespace pom2
