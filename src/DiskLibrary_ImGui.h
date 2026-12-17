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

// DiskLibrary_ImGui — unified browser over every disk image POM2 can
// mount: 5.25" floppies (disks_5.4/), 3.5" Sony disks (disks_3.5/),
// ProDOS HDV / 2IMG (hdv/) and the Floppy Emu's SD card (floppyemu/).
// One panel, five tabs (All media, then one per group). Replaces the
// per-card "Library:" child-list section (which each card duplicated)
// with a single search-and-sort UI.
//
// Click semantics, parallel to what the per-card panels offered:
//   • 5.25" left-click  → insert into the primary DiskII card + cold boot
//     5.25" right-click → context menu (per drive: insert + boot / insert only; eject)
//   • 3.5"  left-click  → mount drive 1 + boot via the active path
//                          (//c+ on-board OR slot-plugged SmartPortCard)
//     3.5"  right-click → context menu (drive 1/2 × mount-only/boot)
//   • HDV   left-click  → mount + boot
//     HDV   right-click → context menu (mount + boot / mount only into the
//                          next free unit / eject)
//   • Emu   left-click  → insert + boot, drive chosen from the FILE
//     Emu   right-click → context menu (insert + boot / insert only)
//   Every context menu also offers View contents, the favourite toggle and
//   Write-protected.
//
// The Floppy Emu tab lists the same folder its OLED browses, so an image
// on the SD card can be booted with one click instead of walked to with
// PREV/NEXT/SELECT. The two disagree on purpose about WHERE an image
// goes: the OLED honours the emulated device mode (that is what a Floppy
// Emu *is*), a library click classifies the file like every other tab.
//
// Filesystem scan happens here (mtime + size sniff for size-bucketed
// dispatch). The "All media" tab searches the four cached groups together;
// a Refresh button forces a new scan.

#ifndef POM2_DISK_LIBRARY_IMGUI_H
#define POM2_DISK_LIBRARY_IMGUI_H

#include "diskcontents/DiskCatalog.h"
#include "diskcontents/DiskFileImport.h"
#include "diskcontents/AnimationPlayback.h"
#include "diskcontents/DiskFilePreview.h"
#include "DriveRack_ImGui.h"

#include "LibretroPreview.h"
#include <array>
#include <memory>
#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <ctime>
#include <string>
#include <vector>

enum class DiskSlotClass;

namespace pom2 {

class DiskLibrary_ImGui
{
public:
    ~DiskLibrary_ImGui();
    /// Paths the host considers currently mounted — used to flag entries
    /// with a dot glyph (ICON_FA_CIRCLE_DOT) so a re-click is recognisable. Empty strings
    /// = nothing in that slot.
    struct CurrentlyMounted {
        // Every mounted 5.25" path (any card, any drive) — for the mounted mark.
        std::vector<std::string> diskII;
        // Per plugged DiskII card: its slot + each drive's mounted path
        // (empty = empty drive). Lets the 5.25" right-click menu offer every
        // present drive as a target, not just the primary card's drive 1.
        struct DiskIICardInfo {
            int         slot = 6;
            std::string drive1;   // empty = no disk in drive 1
            std::string drive2;   // empty = no disk in drive 2
            // The notch on each mounted disk (its own protection: host
            // read-only bit, 2IMG lock, WOZ) — for the header's lock button.
            bool        drive1Protected = false;
            bool        drive2Protected = false;
        };
        std::vector<DiskIICardInfo> diskIICards;
        std::array<bool, 3>       sony35{};
        std::string              disk35Internal;
        std::string              disk35External;
        std::string              disk35ExternalSecond;
        bool                     disk35InternalProtected = false;
        bool                     disk35ExternalProtected = false;
        bool                     disk35ExternalSecondProtected = false;
        /// Every mounted hard-disk volume: the dedicated block card's, each
        /// SmartPort bay of HDV kind that holds an image (2026-09-08 — one
        /// card answers for up to fourteen), the SmartPort 3.5" units past the
        /// second, and every loaded bay of every other MountableMediaCard
        /// (Liron, DAN ][, SCSI, a second block card). `slot`/`bay` address an eject.
        struct HdvEntry {
            int         slot = 0;
            int         bay  = 0;
            std::string path;
            bool        protectedNow = false;
        };
        std::vector<HdvEntry>    hdvs;
    };

    struct Result {
        std::string requestTargetMount;
        // 5.25" floppy — empty string = no action.
        std::string request525InsertAndBoot;
        std::string request525InsertOnly;
        // Target for the insert above: DiskII card slot (-1 = primary/lowest)
        // and drive (0 = drive 1, 1 = drive 2). Set by the right-click menu so
        // an image can be mounted into ANY present 5.25" drive.
        int         request525Slot  = -1;
        int         request525Drive = 0;
        // Path to eject (only the card(s)/drive(s) currently holding this path
        // are ejected). Empty = no eject.
        std::string request525EjectPath;
        // Set by a header row, which names ONE drive: only that slot/drive is
        // ejected. Every detached session disk has the same placeholder path,
        // so a path match ejected all of them (-1 = match by path).
        int         request525EjectSlot  = -1;
        int         request525EjectDrive = -1;
        // 3.5" Sony disk.
        std::string request35MountAndBoot;
        int         request35BootDrive   = 0;
        std::string request35MountOnly;
        int         request35MountDrive  = 0;
        // -1 = no eject; 0 = drive 1; 1 = drive 2; 2 = drive 3 (the //c+'s second external Sony).
        int         request35EjectDrive  = -1;
        // ProDOS HDV / 2IMG.
        std::string requestHdvMountAndBoot;
        /// "Mount only": ADDS the volume into the first free bay.
        std::string requestHdvMountOnly;
        /// Index into CurrentlyMounted::hdvs; -1 = no eject.
        int         requestHdvEject      = -1;
        // Floppy Emu SD card (floppyemu/). The host routes these through the
        // same insert-and-boot path a positional CLI disk takes, so the file
        // decides the drive — a library click is file-driven, unlike the OLED
        // panel where the DEVICE MODE decides.
        std::string requestFloppyEmuMountAndBoot;
        std::string requestFloppyEmuMountOnly;
        // Eject every loaded image at once (header-row "Eject All" button).
        bool        requestEjectAllDisks = false;
        // Header-row "New Blank" button: put a diskette that has NEVER been
        // formatted into a Disk II drive — no address fields, the medium an
        // INIT has to create. The host makes the backing file and mounts it
        // (MainWindow::insertBlankDiskette); the panel only asks, and does
        // not name the file, because the name it would pick could collide
        // with one of the user's.
        bool        requestNewBlankDisk  = false;
        /// 0 = drive 1, 1 = drive 2. Drive 2 is the default: drive 1 usually
        /// holds the disk you booted, and the one you format is the other
        /// one — which is also what `INIT HELLO,D2` says.
        int         requestNewBlankDrive = 1;
        /// What is on the new diskette: 0 nothing at all (unformatted), 1 an
        /// empty DOS 3.3 data disk, 2 an empty ProDOS volume. The two
        /// formatted ones carry no operating system (POM2 ships none): they
        /// are data disks, and say so if booted (DiskBuilder.h).
        int         requestNewBlankFormat = 0;
        // The notch (MediaNotch.h): the user flipped the write-protect of
        // THIS image — mounted or not, it is the disk's property. The host
        // applies it through StorageCoordinator::setMediaNotch (file bit +
        // every mounted copy) and then calls `noteNotch` so the row updates
        // without a rescan. Empty = no change.
        std::string toggleNotchPath;
        bool        toggleNotchProtect = false;
        // Set by the "Mounted" header's lock: the path is the disk IN A
        // DRIVE, named as the drive shows it, and the host applies it through
        // StorageCoordinator::setDriveMediaNotch, as every drive-level tick
        // does: a mount diverted to a copy beside its image shows the image
        // but saves into the copy, and the copy is the disk to notch. Through
        // setMediaNotch it notched the other program's image and left the
        // guest's copy writable (bug hunt 2026-12-17).
        bool        toggleNotchThroughDrive = false;
        // Path whose favourite state the user flipped (right-click menu).
        // Empty = no change. The host owns the set and persists it.
        std::string toggleFavourite;
    };

    /// Host-owned lists the panel renders but does not own.
    ///
    /// Favourites and recents live in `MainWindow` (persisted to `state.cfg`
    /// as `library_favourites` / `library_recents`) rather than here, for the
    /// same reason the mounted paths do: this panel has no Settings access and
    /// no business acquiring one. It reports a toggle through `Result` and the
    /// host decides what to keep.
    struct Lists {
        std::vector<std::string> favourites;   ///< Any tab, matched by full path.
        std::vector<std::string> recents;      ///< Most-recent first.
    };

    Result render(const char*               title,
                  bool&                     open,
                  const CurrentlyMounted&   mounted,
                  const Lists&              lists);
    void beginDiskSwap(std::vector<DrivePicture> drives, std::size_t selected);
    /// True when the dialog closes. A nonempty path requests insertion.
    bool renderDiskSwap(DrivePicture& drive, std::string& path, bool cancel);

    /// The catalog window is drawn independently of Disk Library.
    void openCatalog(const std::string& path);
    struct MountedDisk {
        std::string location;
        std::string path;
    };
    using ListMountedDisks = std::function<std::vector<MountedDisk>()>;
    using CommitCatalogImport = std::function<bool(const DiskFileImport&, bool, std::string&)>;
    /// Plays an AY tune found on a disk (its bytes, its name); false with the reason.
    using PlayCatalogTune = std::function<bool(const std::vector<uint8_t>&, const std::string&, std::string&)>;
    void renderCatalog(const ListMountedDisks& listMounted = {}, const CommitCatalogImport& commitImport = {},
                       const PlayCatalogTune& playTune = {});
#ifdef __EMSCRIPTEN__
    void receiveCatalogImport(std::string path, std::string error);
#endif

    /// Force a re-scan on the next frame. The host calls this when IT
    /// changed the folder the panel lists — a new blank diskette, say —
    /// because the panel has no way to know a file appeared.
    void requestRescan() { needsRescan_ = true; }
    /// The folder the Floppy Emu's OLED browses (FloppyEmuDevice::sdRoot):
    /// the tab lists it. It scanned a cwd-relative floppyemu/ instead, empty
    /// in a packaged install whose SD folder is under the user's data (bug
    /// hunt 2026-12-09).
    void setFloppyEmuRoot(const std::string& root)
    {
        if (root != floppyEmuRoot_) { floppyEmuRoot_ = root; needsRescan_ = true; }
    }

    /// The host applied a notch toggle it got from `Result`: update the
    /// cached row (a rescan would re-stat ~1000 files for one bit).
    void noteNotch(const std::string& path, bool protect);

private:
    /// The "Mounted" block at the top of the window: one row per loaded medium — an eject button, a lock button
    /// for the notch, then "S6 D1: name". See renderMountedHeader.
    void renderMountedHeader(const CurrentlyMounted& mounted, Result& r);

private:
    std::string floppyEmuRoot_;   ///< setFloppyEmuRoot
    // ── Filesystem cache ──────────────────────────────────────────────
    struct Entry {
        std::string displayName;    // path relative to scan root
        std::string fullPath;
        uint64_t    sizeBytes  = 0;
        std::time_t mtime      = 0;
        bool        readOnly   = false;   // the notch: host file not writable
    };
    std::vector<Entry> disk525_;
    std::vector<Entry> disk35_;
    std::vector<Entry> hdv_;
    std::vector<Entry> floppyEmu_;

    // UI state — survive between frames so search input / sort choice
    // stick.
    char searchBuf_[128]   = "";
    char swapSearch_[128] = "";
    std::vector<DrivePicture> swapDrives_;
    std::size_t swapDrive_ = 0;
    int swapSide_ = -1;
    bool swapOpening_ = false, swapBrowse_ = false, swapFocusSearch_ = false;
    bool needsRescan_      = true;
    void selectCatalogFile(int index);
    /// `replace`: the native save dialog already asked whether to replace an
    /// existing file; the typed path has no such question and never replaces.
    void extractCatalogFile(int index, const std::string& destination, bool replace);
    void renderCatalogImport(const CommitCatalogImport& commitImport);
    void prepareCatalogImport(const std::string& hostFile, const CommitCatalogImport& commitImport);
    void finishCatalogImport(bool replace, const CommitCatalogImport& commitImport);
    void updateCatalogRows();
    bool renderCatalogFiles();
    void renderCatalogPreview();
    int adjacentCatalogFile(int direction) const;
    // A disk image or an archive found in the catalog, opened in its place;
    // the catalogs it was found in wait in catalogParents_ (DiskContents_Nested.cpp).
    struct CatalogLevel {
        DiskCatalog catalog;
        std::string location, directory;
        int selection = -1, view = -1;
    };
    std::vector<CatalogLevel> catalogParents_;
    std::string catalogLocation_;
    void openNestedCatalog(int index);
    /// canOpen, or the selected file's bytes looked like an archive.
    bool catalogFileOpenable(int index) const;
    bool catalogContentOpenable_ = false;
    void closeNestedCatalog();
    void renderCatalogLocation();
    // Save as a host format (DiskContents_Export.cpp).
    void renderCatalogSaveAs();
    void saveCatalogPreview(const std::string& destination, bool replace);
    std::vector<uint32_t> catalogStill_;     // the still picture shown, kept for Save as
    std::array<char, 4096> catalogSaveOutput_{};
    bool catalogSaveTyped_ = false;
    // The selected file when it is an AY tune (aykeys/AyTuneLoader.h).
    std::vector<uint8_t> catalogTune_;
    PlayCatalogTune playTune_;
    std::string catalogDirectory_;
    DiskCatalog catalog_;
    DiskFilePreview catalogPreview_;
    bool catalogExpanded_ = false;
    bool catalogResetImageScroll_ = false;
    bool catalogPictureHasAlpha_ = false;
    int catalogImageZoom_ = 0;
    int catalogTextSize_ = 1;
    bool catalogWrapText_ = true;
    bool catalogFormulas_ = false;
    int catalogInterpretation_ = 0;
    int catalogRecordSize_ = 256;
    int catalogSpriteWidth_ = 40;
    int catalogFrame_ = -1;
    AnimationPlayback catalogPlayback_;
#ifndef __EMSCRIPTEN__
    std::future<thumbnail::Picture> thumbnailJob_;
    /// Set by the destructor: a download still running stops at once instead
    /// of holding the quit for curl's own time-out (LibretroPreview.h fetch).
    std::shared_ptr<std::atomic<bool>> thumbnailCancel_ = std::make_shared<std::atomic<bool>>(false);
    std::string thumbnailPath_;
    bool thumbnailOnline_ = false, thumbnailReady_ = false;
    unsigned int thumbnailTexture_ = 0;
    float thumbnailAspect_ = 1;
    void hoverPicture(const std::string& path);
#endif
    unsigned int catalogPreviewTexture_ = 0;
    std::string catalogPath_, catalogError_, captureReview_;
    std::array<char, 4096> catalogOutput_{};
    std::array<char, 4096> catalogInput_{};
    DiskFileImport catalogImport_;
#ifdef __EMSCRIPTEN__
    std::string catalogUpload_, catalogUploadImage_, catalogUploadDirectory_;
#endif
    std::array<char, 128> catalogSearch_{};
    std::vector<int> catalogRows_;
    std::vector<uint8_t> catalogHexBytes_;
    size_t catalogHexPage_ = 0;
    bool catalogHex_ = false;
    int catalogView_ = -1;
    int catalogSelection_ = -1;
    int catalogExtraction_ = -1;
    bool catalogPreviewResetScroll_ = false;
    bool catalogFocusRequested_ = false;
    bool catalogOpen_ = false;
    // Stashed for the duration of render() so the 5.25" context-menu callback
    // can enumerate every plugged DiskII card/drive as a mount target.
    const CurrentlyMounted* mounted_ = nullptr;
    // Ditto for the host's favourite / recent lists, so the shared row
    // renderer and the context menus can consult them without threading an
    // extra parameter through every callback signature.
    const Lists*            lists_   = nullptr;

    void rescan();
    void rescanInto(std::vector<Entry>& out,
                    const std::vector<const char*>& roots,
                    DiskSlotClass target);
    void applySort(std::vector<Entry>& entries) const;
    // Returns true if `name` (case-insensitive) contains the current
    // search filter. Empty filter matches everything.
    bool passesFilter(const std::string& name) const;

    /// True when `path` is in the host's favourites list.
    bool isFavourite(const std::string& path) const;

    // ── Folder tree ───────────────────────────────────────────────────
    // Built per frame from the filtered entry list. The first cut rendered
    // folders as FLAT labels carrying their full prefix ("demo/French Touch
    // Demos" as a sibling of "demo"), which is not a tree — it reads as a
    // list of unrelated folders and gives no indentation to follow. This is
    // a real nested structure: `demo` > `French Touch Demos`.
    //
    // `kids` is a std::map so siblings come out name-ordered without a
    // separate sort, and folders render before files at each level.
    struct TreeNode {
        std::vector<const Entry*>      files;   // files directly in this dir
        std::map<std::string, TreeNode> kids;   // subdirectories, name-ordered
    };

    /// Everything renderRow needs, bundled so the recursive tree walk doesn't
    /// carry six parameters down every level.
    struct RowContext {
        const std::vector<std::string>* markPaths;
        void (DiskLibrary_ImGui::*onLeftClick)(const std::string&, Result&);
        void (DiskLibrary_ImGui::*onContextMenu)(const std::string&, int, Result&);
        bool showSizeDate;
    };

    void renderTreeNode(const TreeNode& node, const RowContext& ctx, Result& r);

    /// Draw one table row (full-row selectable + favourite star + name + size
    /// + date) and route clicks. Shared by the flat list, the folder tree and
    /// the Favourites / Recent sections so all four look and behave alike.
    /// `nameOverride` is used by the tree to show a basename instead of the
    /// full relative path.
    void renderRow(const Entry&      e,
                   const char*       nameOverride,
                   const RowContext& ctx,
                   Result&           r);

    // Build the selectable list for one tab and route clicks back to
    // `r`. Caller picks the action functor so the same renderer powers
    // every tab. `markPaths` is indexed: one entry per mounted 5.25" path,
    // three for 3.5" (internal, external 1, external 2), one per `hdvs`
    // entry for HDV. A path mounted in slot i sets
    // bit i in the mask passed to the context-menu callback so eject
    // items can target the right drive.
    void renderTab(const std::vector<Entry>&               entries,
                   const std::vector<std::string>&         markPaths,
                   const char*                             emptyHint,
                   void (DiskLibrary_ImGui::*onLeftClick)(const std::string&,
                                                          Result&),
                   void (DiskLibrary_ImGui::*onContextMenu)(const std::string&,
                                                            int mountedMask,
                                                            Result&),
                   Result&                                 r);

    /// One search over all four cached media groups. Each row keeps its
    /// group's mount and context actions, including ambiguous WOZ targets.
    void renderAllTab(const CurrentlyMounted& mounted, Result& r,
                      const DrivePicture* target = nullptr);
    void renderSearch();
    void onTargetLeft(const std::string& path, Result& r);

    void on525Left   (const std::string& path, Result& r);
    void on525Ctx    (const std::string& path, int mountedMask, Result& r);
    void on35Left    (const std::string& path, Result& r);
    void on35Ctx     (const std::string& path, int mountedMask, Result& r);
    void onHdvLeft   (const std::string& path, Result& r);
    void onHdvCtx    (const std::string& path, int mountedMask, Result& r);
    void onFloppyEmuLeft(const std::string& path, Result& r);
    void onFloppyEmuCtx (const std::string& path, int mountedMask, Result& r);
};

} // namespace pom2

#endif // POM2_DISK_LIBRARY_IMGUI_H
