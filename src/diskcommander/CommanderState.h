// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "DiskCommander_ImGui.h"
#include "DiskCatalog.h"
#include "CatalogOpenJob.h"
#include "DiskFileImport.h"
#include "DosDiskTools.h"
#include "FlatVolume.h"
#include "AnimationPlayback.h"
#include "DiskFilePreview.h"
#include <array>
#include <map>
#include <set>
#include <utility>

namespace pom2 {

// Internal state. The panes borrow their host and keep stable addresses for
// deferred preview readers. Destroy them before destroying the callbacks.
struct DiskCommander_ImGui::State {
    using ListMountedDisks = DiskCommanderHost::ListMountedDisks;
    using CommitCatalogImport = DiskCommanderHost::Commit;
    using PlayCatalogTune = DiskCommanderHost::PlayTune;
    using Action = DiskCommanderHost::Action;
    DiskCommanderHost services;
    explicit State(DiskCommanderHost host)
        : services(std::move(host)), panes_{CatalogPane(services),CatalogPane(services)} {}

    void openCatalog(const std::string& path);
    bool catalogHasFocus() const;
    void renderCatalog();
#ifdef __EMSCRIPTEN__
    void receiveCatalogImport(std::string path, std::string error);
#endif
    struct CatalogPane {
        explicit CatalogPane(const DiskCommanderHost& hostServices) : services_(hostServices) {}
        ~CatalogPane();
        CatalogPane(const CatalogPane&) = delete;
        CatalogPane& operator=(const CatalogPane&) = delete;
        const DiskCommanderHost& services_;
        void releaseTexture();
        void uploadTexture(const uint32_t* pixels, bool smooth);
        static std::string suggestedName(const DiskCatalog&, const DiskCatalog::File&,
                                         const std::vector<uint8_t>* data = nullptr);
        void selectCatalogFile(int index);
        /// `replace`: the native save dialog already asked whether to replace an
        /// existing file; the typed path has no such question and never replaces.
        void extractCatalogFile(int index, const std::string& destination, bool replace);
        void renderCatalogImport(const CommitCatalogImport& commitImport);
        void prepareCatalogImport(const std::string& hostFile, const CommitCatalogImport& commitImport);
        void finishCatalogImport(bool replace, const CommitCatalogImport& commitImport);
        void updateCatalogRows();
        bool renderCatalogFiles(bool keyboard);
        // Opening an image or an archive (CatalogOpenJob.h): `openCatalog`
        // reads and decodes it off the UI thread and the pane shows
        // "Opening…" until `pollOpen` (each frame, State::renderCatalog)
        // swaps the finished catalog in; then `afterOpen_` places the view.
        // Opening something else, a host folder, Cancel or closing the
        // window drops the result. `openCatalogNow` is the same at once,
        // for `refresh` after an edit, whose callers read the new catalog
        // on the next line (the file was just written: it is in the cache).
        struct AfterOpen {
            std::string directory, jump;
            int view = -1;
            bool anyDirectory = false;   // set the directory unchecked (a mirror)
            bool run = false;            // then ask to load or run `jump`
        };
        void openCatalog(const std::string& path, AfterOpen after);
        void openCatalog(const std::string& path);   // no placing (a default argument
                                                     // of a nested aggregate trips GCC)
        void openCatalogNow(const std::string& path);
        void resetForOpen(const std::string& path);
        void finishOpen(CatalogOpenJob::Result result);
        void pollOpen();
        void cancelOpen();
        bool opening() const { return opening_.busy(); }
        CatalogOpenJob opening_;
        AfterOpen afterOpen_;
        void openHost(const std::string& path);
        void refresh();
        void reload();   // the Refresh button: in the background
        void up();
        void renderExpanded();
        void renderExtraction(bool requestExtract);
        void renderPane(bool active, bool keyboard, const ListMountedDisks&, const CommitCatalogImport&);
        bool readableSelection() const;
        bool writableImage() const;
        // A CP/M or Pascal volume edited in place (FlatVolume.h).
        bool flatWritable() const;
        std::unique_ptr<FlatVolume> flatVolume() const;
        using FlatEdit = std::function<bool(FlatVolume&, std::string&)>;
        bool mutateFlat(const CommitCatalogImport&, const FlatEdit&);
        bool finishMutation(const CommitCatalogImport&, const DiskFileImport&);
        bool readPreview(const DiskCatalog::File&, std::vector<uint8_t>&, std::string&, bool records = false);
        std::string hostPath_;
        std::vector<DiskCatalog::File> hostFiles_;
        bool host() const { return !hostPath_.empty(); }
        const auto& entries() const { return host() ? hostFiles_ : catalog_.files(); }
        std::set<int> marks_;
        int sortColumn_ = 0;
        bool descending_ = false;
        void sortRows();
        std::vector<int> selection() const;
        std::string location() const;
        std::string freeSpace_;
        bool revealSelection_ = false;
        int rangeAnchor_ = -1;
        void selectRange(int index);
        void createDirectory(const std::string& name, const CommitCatalogImport& commitImport);
        struct Item {
            std::string source, dest;
            std::vector<uint8_t> data;
            DiskCatalog::File meta;
            bool exists = false, skip = false;
            MediaFileStamp stamp;
        };
        struct Transfer {
            std::vector<Item> items;
            std::vector<int> chosen;
            uint64_t bytes = 0;
            std::string error;
            bool moving = false;
            bool nativeMove = false;
            std::string estimate;
            bool overwrite = false;
            bool running = false;
            size_t cursor = 0;
            std::unique_ptr<prodosfs::ProDOSDisk> pro;
            std::unique_ptr<dos33fs::Dos33Disk> dos;
            std::unique_ptr<FlatVolume> flat;
            std::vector<uint8_t> flatBefore;   // the volume `flat` started from
        };
        Transfer prepareCopy(const CatalogPane& target, bool moving = false) const;
        bool copyTo(CatalogPane& target, const CommitCatalogImport&, Transfer&);
        bool stage(DiskFileImport&, const DiskFileImport::Edit&);
        bool mutate(const CommitCatalogImport&, const DiskFileImport::Edit&);
        bool sameFile(const CatalogPane&) const;
        bool sameVolume(const CatalogPane&) const;
        bool unchangedSinceOpen() const;
        std::vector<int> treeSelection() const;
        bool removeSelected(const CommitCatalogImport&);
        void jump(const std::string& path);
        void markDifferences(CatalogPane& target);
        MediaFileStamp openedVersion_;
        bool physicalOrder_ = false;
        bool miniatures_ = false;
        std::map<int,std::vector<uint32_t>> icons_;
        std::string request_;
        void renderCatalogPreview();
        int adjacentCatalogFile(int direction) const;
        // A disk image or an archive found in the catalog, opened in its place;
        // the catalogs it was found in wait in catalogParents_ (CommanderNested.cpp).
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
        /// After the disk was read again: back into the partition that was open.
        void reopenPartition(const VolumePlace&);
        // Save as a host format (CommanderExport.cpp).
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
        uint64_t catalogPreviewTexture_ = 0;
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
    };
    CatalogPane panes_[2];
    int activePane_ = 0;
    bool quickView_ = false;
    bool swapped_ = false;
    std::array<char, 256> newFolder_{};
    CatalogPane::Transfer transfer_;
    bool restoredPanels_ = false;
    std::vector<DiskFileImport> diskHistory_;
    bool undoing_ = false;
    bool thumbnails_ = false;
    struct CommanderDialog {
        std::string kind, message, original, text;
        std::array<char, 1024> input{};
        std::vector<std::string> lines;
        std::vector<uint8_t> bytes;
        std::vector<prodosfs::DeletedFile> seeds;
        dos33fs::DiskSurvey survey;                  // of a DOS disk (CommanderDosTools.cpp)
        std::vector<dos33fs::DeletedFile> deleted;
        std::vector<char> editor;
        std::array<char,256> extra{};
        std::vector<int> indices;
        std::vector<std::string> details;
        bool basic=false, dirty=false, discard=false, highBit=false, expandTabs=false;
        int choice=0, year=2026, month=1, day=1, hour=0, minute=0;
        std::vector<uint8_t> second;
        int type = 0, aux = 0, access = 0, date = 0, time = 0, row = 0, offset = 0;
        bool confirm = false, cmos = false, hex = false;
    } dialog_;
    void renderCommanderTools(CatalogPane&, CatalogPane&, bool keys, const CommitCatalogImport&);
    void renderCommanderDialog(CatalogPane&, CatalogPane&, const CommitCatalogImport&);
    static bool isDosTool(const std::string& kind);
    void startDosTool(const CatalogPane&, const dos33fs::Dos33Disk&);
    void renderDosTool(const CatalogPane&, const dos33fs::Dos33Disk&, float width);
    void renderTransfer(CatalogPane&, CatalogPane&, const CommitCatalogImport&);
    std::vector<DiskCatalog::Difference> differences_;
    bool catalogFocusRequested_ = false;
    bool catalogOpen_ = false;
};
} // namespace pom2
