// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#include "CommanderState.h"
#include "AtomicFileReplace.h"
#include "HostFileImport.h"
#include "HostFileTag.h"
#include "diskcommander/CommanderMediaGuard.h"
#include "diskcommander/CopyRules.h"
#include "Utf8Path.h"
#include "imgui.h"
#include <algorithm>
#include <fstream>
#include <ctime>
#include <map>
#include <utility>

namespace pom2 {
namespace fs = std::filesystem;
namespace {
std::string folded(std::string s)
{
    for (auto& ch : s) if (ch >= 'a' && ch <= 'z') ch -= 'a'-'A';
    return s;
}

bool safeLeaf(const std::string& name)
{
    return !name.empty() && name != "." && name != ".." &&
        name.find_first_of("/\\:") == std::string::npos && name.find('\0') == std::string::npos;
}

bool protectedPath(const fs::path& path)
{
    return commanderMediaInUse(utf8(path));
}

bool readHost(const fs::path& path, std::vector<uint8_t>& bytes)
{
    std::error_code ec;
    if (!fs::is_regular_file(fs::symlink_status(path, ec))) return false;
    const auto size = fs::file_size(path,ec);
    if (ec || size > (64u<<20)) return false;
    bytes.resize(size);
    std::ifstream in(path, std::ios::binary);
    return in.read(reinterpret_cast<char*>(bytes.data()), size) &&
           in.peek() == std::char_traits<char>::eof() && !in.bad();
}

bool descendant(const std::string& child, const std::string& parent)
{
    return child == parent || child.rfind(parent+"/",0) == 0;
}

// The nth name for the backup of a host file: ".pom2-deleted", then
// ".pom2-deleted-2", "-3"… An earlier backup is never written over.
constexpr int kMaxBackups = 9999;
fs::path backupName(const fs::path& path, int n)
{
    auto backup = path;
    backup += n < 2 ? std::string(".pom2-deleted") : ".pom2-deleted-"+std::to_string(n);
    return backup;
}

bool occupied(const fs::path& path)
{
    std::error_code ec;
    return fs::exists(fs::symlink_status(path,ec));
}
}

bool DiskCommander_ImGui::State::CatalogPane::stage(DiskFileImport& pending, const DiskFileImport::Edit& edit)
{
    if (!writableImage()) { catalogError_ = "Select a writable DOS 3.3 or ProDOS image"; return false; }
    pending.place = catalog_.place();
    return pending.stage(catalogPath_, catalog_.viewName(0), [&](auto* pro, auto* dos, std::string& error) {
        const auto* original = catalog_.prodosBlocks();
        if ((pro && (!original || pro->image() != *original)) ||
            (dos && (!catalog_.dosDisk() || dos->image() != catalog_.dosDisk()->image()))) {
            error = "Disk changed. Refresh before editing.";
            return false;
        }
        return edit(pro,dos,error);
    }, catalogError_);
}

bool DiskCommander_ImGui::State::CatalogPane::mutate(const CommitCatalogImport& commit, const DiskFileImport::Edit& edit)
{
    DiskFileImport pending;
    return commit && stage(pending,edit) && finishMutation(commit,pending);
}

bool DiskCommander_ImGui::State::CatalogPane::mutateFlat(const CommitCatalogImport& commit, const FlatEdit& edit)
{
    const auto volume = flatVolume();
    if (!commit || !volume) { catalogError_ = "Select a writable CP/M or Pascal image"; return false; }
    const auto before = volume->blocks();
    if (!edit(*volume,catalogError_)) return false;
    // Only its files tell a CP/M disk from another one (DiskCatalog.cpp): an
    // emptied one would not open again, unless its name says CP/M.
    if (volume->cpm() && volume->empty() && DiskFileImport::supports(catalogPath_)) {
        catalogError_ = "A CP/M disk is recognised by its files: the last one stays";
        return false;
    }
    // Nor may the edit leave a disk whose sector order can no longer be told:
    // the next write would be refused, or land in the wrong one (CpmDiskFs.cpp).
    if (!volume->empty() && !volume->reopens()) {
        catalogError_ = "The files left would not tell this disk's sector order: they begin with "
                        "zeros or are empty. Copy another file first.";
        return false;
    }
    DiskFileImport pending;
    return pending.stageBlocks(catalogPath_,before,volume->blocks(),volume->order(),catalogError_) &&
        finishMutation(commit,pending);
}

bool DiskCommander_ImGui::State::CatalogPane::finishMutation(const CommitCatalogImport& commit, const DiskFileImport& pending)
{
    if (!commit(pending,false,catalogError_)) return false;
    if (!pending.saved()) {
        catalogError_ = "Saved image failed verification. Refresh the panel.";
        return false;
    }
    const auto notice = catalogError_;
    refresh();
    if (catalogError_.empty()) catalogError_ = notice;
    return true;
}

bool DiskCommander_ImGui::State::CatalogPane::sameFile(const CatalogPane& other) const
{
    std::error_code ec;
    return !host() && !other.host() && fs::equivalent(fsPath(catalogPath_),fsPath(other.catalogPath_),ec);
}

// Two partitions of one disk are two volumes.
bool DiskCommander_ImGui::State::CatalogPane::sameVolume(const CatalogPane& other) const
{
    return sameFile(other) && catalog_.place() == other.catalog_.place();
}

bool DiskCommander_ImGui::State::CatalogPane::unchangedSinceOpen() const
{
    if (catalog_.place())
        return catalog_.prodosBlocks() &&
            DiskFileImport::placeHolds(catalogPath_,*catalog_.place(),*catalog_.prodosBlocks());
    return matchesMediaVersion(stampMediaFile(catalogPath_,true),openedVersion_);
}

std::vector<int> DiskCommander_ImGui::State::CatalogPane::treeSelection() const
{
    const auto chosen = selection();
    std::set<int> result(chosen.begin(),chosen.end());
    for (int i : chosen) if (entries()[i].directory) {
        const auto prefix = entries()[i].path+"/";
        for (size_t j=0; j<entries().size(); ++j)
            if (entries()[j].path.rfind(prefix,0)==0) result.insert(int(j));
    }
    return {result.begin(),result.end()};
}

bool DiskCommander_ImGui::State::CatalogPane::removeSelected(const CommitCatalogImport& commit)
{
    const auto chosen = treeSelection();
    if (host()) {
        // Keep host files recoverable. Never recursively unlink a host directory.
        for (int i : chosen) {
            const auto path = fsPath(hostPath_)/fsPath(entries()[i].path);
            std::error_code ec;
            if (entries()[i].directory || protectedPath(path) || !fs::is_regular_file(fs::symlink_status(path,ec))) {
                catalogError_ = "Only unmounted regular host files can be moved to backup";
                return false;
            }
        }
        for (int i : chosen) {
            const auto path = fsPath(hostPath_)/fsPath(entries()[i].path);
            std::error_code ec;
            // Not a hard link: FAT and exFAT (SD cards, USB sticks) have none.
            // The move refuses a taken name by itself, so a name taken since
            // the check only means the next one.
            bool moved = false;
            for (int n = 1; n <= kMaxBackups && !moved; ++n) {
                const auto backup = backupName(path,n);
                if (occupied(backup)) { ec = std::make_error_code(std::errc::file_exists); continue; }
                moved = pom2::moveFileToNewPath(path,backup,ec);
                if (!moved && !occupied(backup)) break;
            }
            if (!moved) {
                // Files before this one have moved: list the folder as it is now.
                const auto why = "Backup stopped at "+entries()[i].path+": "+ec.message();
                refresh();
                catalogError_ = why;
                return false;
            }
        }
        refresh();
        return true;
    }
    if (flatWritable()) return mutateFlat(commit,[&](FlatVolume& volume, std::string& error){
        for (int i : chosen) if (!volume.remove(entries()[i].path,error)) return false;
        return true;
    });
    return mutate(commit,[&](auto* pro, auto* dos, std::string& error){
        for (auto it=chosen.rbegin(); it!=chosen.rend(); ++it) {
            const auto& file = entries()[*it];
            if (!file.readable || file.storage == 5 || file.storage == 4) {
                error = "Unsupported or unreadable entry: "+file.path;
                return false;
            }
            if (!(pro ? pro->removeFile(file.path,error) : dos->removeFile(file.path,error))) return false;
        }
        return true;
    });
}

DiskCommander_ImGui::State::CatalogPane::Transfer
DiskCommander_ImGui::State::CatalogPane::prepareCopy(const CatalogPane& target, bool moving) const
{
    Transfer plan;
    plan.moving = moving;
    auto& error = plan.error;
    plan.chosen = treeSelection();
    if (plan.chosen.empty()) { error="Select files first"; return plan; }
    const auto roots = selection();
    std::error_code ec;
    const bool same = sameVolume(target);
    if (same && catalogDirectory_ == target.catalogDirectory_) { error="Both panels show the same directory"; return plan; }
    const auto flat = target.host() ? nullptr : target.flatVolume();
    if (!target.host() && !flat && !target.writableImage()) { error="Read-only destination"; return plan; }
    if (moving && !host() && !writableImage() && !flatWritable()) { error="Read-only source"; return plan; }
    if (host() && target.host() && hostPath_ == target.hostPath_) { error="Same host folder"; return plan; }
    const bool dosTarget = target.catalog_.dosDisk() != nullptr;
    std::map<std::string,bool> existing;
    for (const auto& f : target.entries()) existing[folded(f.path)] = f.directory;
    if (same && moving && catalog_.proDisk()) {
        if (!target.catalog_.proDisk() || *catalog_.prodosBlocks()!=*target.catalog_.prodosBlocks()) {
            error="Refresh both panels before moving"; return plan;
        }
        plan.nativeMove=true;
        for (int i:roots) {
            const auto& file=entries()[i];
            if (std::any_of(roots.begin(),roots.end(),[&](int other){
                return i!=other && descendant(file.path,entries()[other].path);
            })) continue;
            Item item;
            item.meta=file;
            item.source=file.path;
            item.dest=target.catalogDirectory_+file.path.substr(file.path.rfind('/')+1);
            if (!file.readable || existing.count(folded(item.dest)) ||
                (file.directory && descendant(folded(item.dest),folded(file.path)))) {
                error="Choose a new, non-overlapping location for "+file.path;
                return plan;
            }
            plan.items.push_back(std::move(item));
        }
        plan.estimate="ProDOS directory entries only. Data blocks stay in place.";
        return plan;
    }
    std::set<std::string> paths;
    auto add = [&](DiskCatalog::File row, const std::string& relative) {
        Item item;
        item.meta = row;
        item.source = row.path;
        const auto slash = relative.rfind('/');
        const auto folder = catalog_.cpmDisk() ? std::string{} : relative.substr(0,slash+1);
        std::string leaf = relative.substr(slash+1);
        if (!row.readable || row.storage == 4 || row.storage == 5) { error="Unsupported entry: "+row.path; return; }
        if (row.directory && dosTarget) { error="DOS 3.3 cannot store directories"; return; }
        if (row.directory && flat) { error="CP/M and Pascal disks have no directories: select the files"; return; }
        if (host()) {
            const auto path = fsPath(hostPath_)/fsPath(row.path);
            if (protectedPath(path) || (!target.host() && fs::equivalent(path,fsPath(target.catalogPath_),ec))) {
                error="Source is a disk in use"; return;
            }
            if (!row.directory) {
                if (!readHost(path,item.data)) { error="Cannot read "+row.path; return; }
                item.stamp = stampMediaFile(utf8(path),item.data.data(),item.data.size());
                if (!target.host() && !flat) {
                    ImportedFile parsed;
                    if (!importHostFile(utf8(path),item.data,parsed,error)) return;
                    leaf=parsed.name;
                    item.meta.type=parsed.type;
                    item.meta.aux=parsed.aux;
                    item.data=std::move(parsed.data);
                }
            }
        } else if (!row.directory) {
            if (!catalog_.read(row.path,item.data,error)) return;
            if (target.host()) leaf = suggestedName(catalog_,row,&item.data);
            else if (flat) {
                if (row.disk) { error="Extract this format to a host folder first"; return; }
                if (catalog_.usesDosTypes(row) && row.type==0) item.data=dos33fs::Dos33Disk::textFromDos(item.data);
            }
            else if (catalog_.usesDosTypes(row)) {
                item.meta.type=prodosTypeFromDos33(row.type);
                if (row.type==2) item.meta.aux=applesoftLoadAddress(item.data);
                item.meta.access=row.access ? 1 : 0xe3;
                if (row.type==0 && !dosTarget) item.data=textToProdos(dos33fs::Dos33Disk::textFromDos(item.data));
            } else if (catalog_.legacyDisk() && catalog_.legacyDisk()->format=="SmallDOS") {
                item.meta.access=0xe3;
                for (auto& ch:leaf) if (ch==' ') ch='.';
            } else if (catalog_.cpmDisk() || (catalog_.legacyDisk() && catalog_.legacyDisk()->format=="Pascal")) {
                item.dest.clear();
                item.meta.type=6;
                item.meta.access=0xe3;
            } else if (!catalog_.prodosTyped(row) || row.disk) {
                error="Extract this format to a host folder first"; return;
            }
        }
        if (!target.host() && !flat && !row.directory && (host() || row.hostFile || (!catalog_.usesDosTypes(row) && dosTarget)) && item.meta.type==4)
            item.data=dosTarget ? dos33fs::Dos33Disk::textToDos(item.data) : textToProdos(item.data);
        if (flat) {
            FlatVolume::Source from;
            from.leaf=leaf;
            from.host=host();
            if (!host()) {
                const auto* legacy=catalog_.legacyDisk();
                from.cpm=catalog_.cpmDisk()!=nullptr;
                if (from.cpm) from.user=std::atoi(row.path.c_str());   // "3/NAME.EXT"
                else if (legacy && legacy->format=="Pascal") from.pascalKind=row.type;
                else if (catalog_.usesDosTypes(row)) from.prodosType=prodosTypeFromDos33(row.type);
                else if (catalog_.prodosTyped(row)) from.prodosType=row.type;
            }
            uint8_t kind=0;
            if (!flat->place(std::move(from),item.data,item.dest,kind,error)) return;
            item.meta.type=kind;
            item.meta.access=catalog_.cpmDisk() && !host() ? row.access : 0;
            item.exists=existing.count(folded(item.dest))!=0;
            if (!paths.insert(folded(item.dest)).second) { error="Two of these files would be named "+item.dest; return; }
            plan.bytes+=item.data.size();
            if (plan.bytes > (64u<<20) || plan.items.size()>=65536) { error="Transfer exceeds 64 MiB or 65536 entries"; return; }
            plan.items.push_back(std::move(item));
            return;
        }
        if (!safeLeaf(leaf)) { error="Invalid destination name: "+leaf; return; }
        item.dest = folder+leaf;
        if (target.host()) {
            auto path=fsPath(target.hostPath_);
            for (const auto& part : fsPath(item.dest)) {
                if (!safeLeaf(utf8(part))) { error="Unsafe output path"; return; }
                path/=part;
                const auto status=fs::symlink_status(path,ec);
                if (fs::is_symlink(status) || (ec && ec!=std::errc::no_such_file_or_directory)) {
                    error="Unsafe or inaccessible path: "+utf8(path); return;
                }
            }
            if (protectedPath(path) || (!host() && fs::equivalent(path,fsPath(catalogPath_),ec))) {
                error="Cannot replace an image in use"; return;
            }
            item.exists=fs::exists(path,ec);
            if (item.exists && fs::is_directory(path,ec)!=row.directory) { error="File/folder conflict"; return; }
            if (item.exists && !row.directory) {
                if (host() && moving) { error="Move to a new host filename"; return; }
                item.stamp=stampMediaFile(utf8(path),true);
            }
        } else {
            item.dest=target.catalogDirectory_+folded(item.dest);
            const auto found=existing.find(folded(item.dest));
            item.exists=found!=existing.end();
            if (item.exists && found->second!=row.directory) { error="File/folder conflict"; return; }
            if (same && (descendant(item.dest,item.source) || descendant(item.source,item.dest))) {
                error="Overlapping source and destination"; return;
            }
        }
        if (!paths.insert(folded(item.dest)).second) { error="Duplicate target "+item.dest; return; }
        plan.bytes+=item.data.size();
        if (plan.bytes > (64u<<20) || plan.items.size()>=65536) { error="Transfer exceeds 64 MiB or 65536 entries"; return; }
        plan.items.push_back(std::move(item));
    };
    for (int i : plan.chosen) {
        const auto& row=entries()[i];
        std::string relative=row.path.substr(catalogDirectory_.size());
        if (!host()) {
            for (int root : roots) {
                const auto& top=entries()[root];
                if (descendant(row.path,top.path)) { relative=row.path.substr(top.path.rfind('/')+1); break; }
            }
            if (same && row.directory && descendant(target.catalogDirectory_.substr(0,target.catalogDirectory_.size()-1),row.path)) {
                error="Cannot copy a directory into itself"; break;
            }
        }
        add(row,relative);
        if (!error.empty()) break;
        if (host() && row.directory) {
            auto root=fsPath(hostPath_)/fsPath(row.path);
            if (fs::is_symlink(fs::symlink_status(root,ec)) ||
                (target.host() && descendant(target.hostPath_,utf8(root)))) {
                error="Choose a separate destination and a folder without links."; break;
            }
            ec.clear();
            for (fs::recursive_directory_iterator it(root,ec),end; !ec && it!=end; it.increment(ec)) {
                DiskCatalog::File child;
                child.path=utf8(it->path().lexically_relative(fsPath(hostPath_)));
                const auto status=it->symlink_status(ec);
                child.directory=fs::is_directory(status);
                if (ec || (!child.directory && !fs::is_regular_file(status))) {error="Unsupported entry: "+child.path;break;}
                add(child,child.path);
                if (!error.empty()) break;
                ec.clear();
            }
            if (ec && error.empty()) error=ec.message();
            if (!error.empty()) break;
        }
    }
    if (flat) plan.estimate=flat->room();
    if (const auto* pro=target.catalog_.proDisk()) {
        uint64_t need=0;
        for (const auto& item:plan.items) {
            if (item.meta.directory) { need+=!item.exists; continue; }
            need+=!host() && copyrules::isSparse(item.meta) ? item.meta.blocks
                                                          : copyrules::denseBlocks(uint32_t(item.data.size()));
        }
        plan.estimate="Estimated "+std::to_string(need)+" blocks before replacements and directory growth, "+
            std::to_string(pro->freeBlocks())+" free";
    }
    return plan;
}

bool DiskCommander_ImGui::State::CatalogPane::copyTo(CatalogPane& target, const CommitCatalogImport& commit,
                                            Transfer& plan)
{
    if (!plan.error.empty() || plan.items.empty()) return false;
    catalogError_.clear();
    std::error_code ec;
    const bool same=sameVolume(target);
    const auto skip=[&](const Item& i){return i.exists && !i.meta.directory && (i.skip || !plan.overwrite);};
    const bool moving=plan.moving && std::none_of(plan.items.begin(),plan.items.end(),skip);
    if (plan.moving && !moving) {catalogError_="Resolve all conflicts before moving";return false;}
    // Process a bounded batch per frame. Only the private disk copy changes
    // before the final version check and commit on the emulator thread.
    if (!plan.cursor && !target.host()) {
        if (auto* volume=target.catalog_.proDisk()) {
            // Catalog mode tolerates layouts that are unsafe to write.
            plan.pro=std::make_unique<prodosfs::ProDOSDisk>();
            if (!plan.pro->open(volume->image(),catalogError_)) return false;
            const auto now=std::time(nullptr);
            if (const auto* local=std::localtime(&now))
                plan.pro->setTimestamp(prodosfs::packDate(local->tm_year+1900,local->tm_mon+1,local->tm_mday),
                                       prodosfs::packTime(local->tm_hour,local->tm_min));
        } else if (auto* disk=target.catalog_.dosDisk())
            plan.dos=std::make_unique<dos33fs::Dos33Disk>(*disk);
        else if ((plan.flat=target.flatVolume())) plan.flatBefore=plan.flat->blocks();
        else { catalogError_="Unsupported destination"; return false; }
    }
    const size_t end=std::min(plan.items.size(),plan.cursor+4);
    if (target.host()) {
        for (; plan.cursor<end; ++plan.cursor) {
            const auto& i=plan.items[plan.cursor];
            if (skip(i)) continue;
            const auto path=fsPath(target.hostPath_)/fsPath(i.dest);
            const auto parent=fs::canonical(path.parent_path(),ec);
            if (ec || parent!=path.parent_path() || protectedPath(path) || fs::is_symlink(fs::symlink_status(path,ec))) {
                catalogError_="Destination changed: "+i.dest; return false;
            }
            ec.clear();
            if (i.meta.directory) {
                fs::create_directory(path,ec);
                if (ec) { catalogError_=ec.message();return false; }
                continue;
            }
            if (i.exists && !matchesMediaVersion(stampMediaFile(utf8(path),true),i.stamp)) {
                catalogError_="Destination changed: "+i.dest;return false;
            }
            if (!writeFileAtomic(path,i.data.data(),i.data.size(),ec,i.exists)) {
                catalogError_=i.dest+" — "+ec.message();return false;
            }
            std::vector<uint8_t> check;
            if (!readHost(path,check) || check!=i.data) {catalogError_="Verification failed: "+i.dest;return false;}
        }
        if (end<plan.items.size()) return true;
        target.refresh();
    } else {
        const auto batch=[&](auto* pro,auto* dos,std::string& error) {
            for (; plan.cursor<end; ++plan.cursor) {
                const auto& i=plan.items[plan.cursor];
                if (skip(i)) continue;
                if (plan.nativeMove) {
                    if (!pro || !pro->relocate(i.source,target.catalogDirectory_,error)) return false;
                    continue;
                }
                if (i.meta.directory) {
                    if (!i.exists && (!pro || !pro->makeDirectory(i.dest,error))) return false;
                    continue;
                }
                if (plan.flat) {   // write() reads back by itself
                    if (!plan.flat->write(i.dest,i.meta.type,i.data,error) ||
                        !plan.flat->setAccess(i.dest,i.meta.access,error)) return false;
                    continue;
                }
                std::vector<uint8_t> check;
                if (pro) {
                    if (!pro->writeFile(i.dest,i.meta.type,i.meta.aux,i.data,error,copyrules::isSparse(i.meta))) return false;
                    prodosfs::Entry entry;
                    if (!pro->readFile(i.dest,check,&entry,error)) return false;
                    if (!host()) {
                        entry.access=i.meta.access;
                        // A source without dates leaves the ones just stamped.
                        if (i.meta.created) { entry.createDate=i.meta.created; entry.createTime=i.meta.creationTime; }
                        if (i.meta.modified) { entry.modDate=i.meta.modified; entry.modTime=i.meta.modificationTime; }
                        if (!pro->editEntry(i.dest,entry,error)) return false;
                    }
                } else {
                    uint8_t type;
                    if (!dos33TypeFromProdos(i.meta.type,type)) {error="No DOS type for "+i.source;return false;}
                    if (!dos->writeFile(i.dest,static_cast<dos33fs::FileType>(type),i.data,i.meta.aux,error) ||
                        !dos->readFile(i.dest,check,error)) return false;
                    check=dos33fs::Dos33Disk::payload(type,check);
                    if (!host() && !(i.meta.access & 2) && !dos->editEntry(i.dest,i.dest,true,error)) return false;
                }
                if (pro ? check!=i.data : !copyrules::sameOnDos33(check,i.data)) {error="Verification failed: "+i.dest;return false;}
            }
            return true;
        };
        if (!batch(plan.pro.get(),plan.dos.get(),catalogError_)) return false;
        if (end<plan.items.size()) return true;
        if (!host() && (writableImage() || flatWritable()) && !same && !unchangedSinceOpen()) {
            catalogError_="Source changed. Refresh before copying.";
            return false;
        }
        const bool ok=plan.flat ? target.mutateFlat(commit,[&](FlatVolume& volume,std::string& error){
            if (volume.blocks()!=plan.flatBefore) { error="Destination changed"; return false; }
            volume=std::move(*plan.flat);
            return true;
        }) : target.mutate(commit,[&](auto* pro,auto* dos,std::string& error){
            if (pro && plan.pro) *pro=std::move(*plan.pro);
            else if (dos && plan.dos) *dos=std::move(*plan.dos);
            else { error="Destination changed"; return false; }
            if (!plan.nativeMove && pro && catalog_.proDisk()) {
                // Apply directory permissions last so children can be created.
                for (auto it=plan.items.rbegin();it!=plan.items.rend();++it) {
                    if (!it->meta.directory || it->exists) continue;
                    prodosfs::Entry entry;
                    entry.name=it->dest.substr(it->dest.rfind('/')+1);
                    entry.access=it->meta.access;
                    entry.createDate=it->meta.created;
                    entry.createTime=it->meta.creationTime;
                    entry.modDate=it->meta.modified;
                    entry.modTime=it->meta.modificationTime;
                    if (!pro->editEntry(it->dest,entry,error)) return false;
                }
            }
            if (moving && same && !plan.nativeMove) for (auto it=plan.items.rbegin();it!=plan.items.rend();++it)
                if (!(pro ? pro->removeFile(it->source,error) : dos->removeFile(it->source,error))) return false;
            return true;
        });
        if (!ok) {catalogError_=target.catalogError_;return false;}
        if (!target.catalog_.viewCount()) {catalogError_="Cannot confirm updated volume";return false;}
    }
    if (moving && !same) {
        if (treeSelection()!=plan.chosen) { catalogError_="Copied. Selection changed, source retained.";return false; }
        if (host()) {
            // Recheck the whole tree before retiring any source. A new child
            // must never disappear into the backup without being copied.
            const auto root=fsPath(hostPath_);
            std::set<std::string> expected;
            for (const auto& i:plan.items) {
                const auto path=root/fsPath(i.source);
                const auto status=fs::symlink_status(path,ec);
                if (ec || protectedPath(path) || (i.meta.directory ? !fs::is_directory(status) :
                    (!fs::is_regular_file(status) || !matchesMediaVersion(stampMediaFile(utf8(path),true),i.stamp)))) {
                    catalogError_="Copied. Host source changed or in use, originals retained."; return false;
                }
                expected.insert(i.source);
            }
            for (int n:plan.chosen) {
                const auto& file=entries()[n];
                expected.erase(file.path);
                if (!file.directory) continue;
                const auto path=root/fsPath(file.path);
                for (fs::recursive_directory_iterator it(path,ec),last; !ec && it!=last; it.increment(ec)) {
                    if (!expected.erase(utf8(it->path().lexically_relative(root)))) {
                        catalogError_="Copied. Folder changed, originals retained.";return false;
                    }
                }
                if (ec) {catalogError_="Copied. "+ec.message();return false;}
            }
            if (!expected.empty()) {catalogError_="Copied. Folder changed, originals retained.";return false;}
            for (int n:plan.chosen) {
                const auto path=root/fsPath(entries()[n].path);
                int number=1;
                while (number<kMaxBackups && occupied(backupName(path,number))) ++number;
                const auto backup=backupName(path,number);
                if (fs::create_directory(backup,ec)) fs::rename(path,backup/path.filename(),ec);
                else if (!ec) ec=std::make_error_code(std::errc::file_exists);
                if (ec) {
                    const auto why=ec.message();
                    refresh();
                    catalogError_="Copied. Source backup stopped: "+why;
                    return false;
                }
            }
            refresh();
        } else if (!removeSelected(commit)) {catalogError_="Copied and verified. Source retained. "+catalogError_;return false;}
    }
    if (sameFile(target)) refresh();
    marks_.clear();
    catalogError_=moving ? "Move verified" : "Copy verified";
    return true;
}

void DiskCommander_ImGui::State::renderTransfer(CatalogPane& source,CatalogPane& dest,const CommitCatalogImport& commit)
{
    if (!ImGui::BeginPopupModal("Copy files",nullptr,ImGuiWindowFlags_AlwaysAutoResize)) return;
    auto& t=transfer_;
    const float em=ImGui::GetFontSize();
    const float width=std::min(em*40,ImGui::GetIO().DisplaySize.x*.84f);
    ImGui::PushTextWrapPos(width);
    ImGui::Text("%s %zu entries · %llu bytes",t.moving?"Move":"Copy",t.items.size(),(unsigned long long)t.bytes);
    ImGui::Text("From %s",source.location().c_str());
    ImGui::Text("To %s",dest.location().c_str());
    if (!t.estimate.empty()) ImGui::TextWrapped("%s",t.estimate.c_str());
    if (t.moving && source.host()) ImGui::TextWrapped("Keep originals in sibling .pom2-deleted folders after verification.");
    if (!t.error.empty()) ImGui::TextUnformatted(t.error.c_str());
    ImGui::PopTextWrapPos();
    if (t.running) {
        ImGui::ProgressBar(float(t.cursor)/t.items.size(),{width,0});
        ImGui::TextWrapped("%s",t.items[t.cursor].source.c_str());
        const bool cancel=ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape);
        if (cancel || !source.copyTo(dest,commit,t) || t.cursor==t.items.size()) {
            if (cancel) source.catalogError_="Cancelled. Source retained.";
            if (dest.host()) dest.refresh();
            t={};
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
        return;
    }
    const auto conflicts=std::count_if(t.items.begin(),t.items.end(),[](const auto& i){return i.exists && !i.meta.directory;});
    if (conflicts) {
        ImGui::Checkbox("Allow replacing existing files",&t.overwrite);
        ImGui::TextDisabled("Unchecked conflicts will be skipped. Moves require every file.");
    }
    bool ready=t.error.empty() && !t.items.empty();
    int accepted=0;
    if (ImGui::BeginChild("##names",{width,em*10},ImGuiChildFlags_Borders,ImGuiWindowFlags_HorizontalScrollbar)) {
        for (size_t n=0;n<t.items.size();++n) {
            auto& i=t.items[n];
            if (i.exists && !i.meta.directory) {
                ImGui::PushID(int(n));
                bool replace=t.overwrite && !i.skip;
                ImGui::BeginDisabled(!t.overwrite);
                if (ImGui::Checkbox("Replace",&replace)) i.skip=!replace;
                ImGui::EndDisabled();
                ImGui::PopID();ImGui::SameLine();
                if (t.moving && !replace) ready=false;
                if (replace) ++accepted;
            } else ++accepted;
            ImGui::Text("%s  ->  %s",i.source.c_str(),i.dest.c_str());
        }
    }
    ImGui::EndChild();
    ImGui::BeginDisabled(!ready || !accepted);
    const bool apply=ImGui::Button(t.moving?"Move and verify":"Copy and verify");
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (apply) t.running=true;
    else if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        t={}; ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}
} // namespace pom2
