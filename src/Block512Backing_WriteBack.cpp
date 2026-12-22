// POM2 — GPL-3.0-or-later
#include "Block512Backing.h"
#include "Logger.h"
#include "MediaRescue.h"
#include "Utf8Path.h"
#include <algorithm>
#include <cctype>
#include <string>

namespace pom2 {

void Block512Backing::collectWriteBack()
{
    if (!backgroundWrite_ || !backgroundWrite_->ready())
        return;
    const auto result = backgroundWrite_->wait();
    backgroundWrite_ = {};
    if (backgroundGeneration_ != mountGeneration_) return;
    if (result.ok) {
        for (auto [block, version] : backgroundVersions_)
            if (block < blockVersions_.size() && blockVersions_[block] == version)
                dirtyBlocks_[block] = false;
        anyDirty_ = std::find(dirtyBlocks_.begin(), dirtyBlocks_.end(), true)
                    != dirtyBlocks_.end();
        persistenceError_.clear();
    } else {
        // Dirty flags were kept throughout the commit. The next attempt
        // therefore includes every failed byte plus any subsequent edits.
        persistenceError_ = result.error;
        log().warn("HDV", "Background save failed: " + result.error);
    }
    backgroundVersions_.clear();
    // A commit that found the file replaced or gone is followed at once by
    // the save that diverts; any other failure waits.
    const bool actNow = !result.ok && fileVerdict_->load() != 0;
    // A save that keeps failing (a copy that cannot be created, a read-only
    // folder) is retried less and less often: 5 s, 10 s, … 80 s. Each retry
    // of a diverted mount copies the volume under the machine lock.
    failedSaves_ = result.ok || actNow ? 0 : std::min(failedSaves_ + 1, 5u);
    // A success re-arms the gather: the next write starts a fresh one-second
    // wait from the poll that first sees it (pollWriteBack). It used to set
    // "now + 1 s" here, which had long passed when the guest next wrote, so
    // every batch after a mount's first was captured at the first poll — the
    // first block of a ProDOS SAVE committed alone, its bitmap a commit later
    // (bug hunt 2026-12-22).
    if (result.ok) nextWriteBack_ = {};
    else nextWriteBack_ = std::chrono::steady_clock::now() +
        (actNow ? std::chrono::seconds(0) : std::chrono::seconds(5 << (failedSaves_ - 1)));
}

const char* Block512Backing::persistenceState() const
{
    if (!loaded_) return "unmounted";
    if (detachedSession_) return "session";
    if (synth_) {
        if (!persistenceError_.empty()) return "error";
        if (!folderSync_) return anyDirty_ ? "off (guest edits in memory)" : "off";
        return anyDirty_ ? "pending eject/quit" : "no guest edits pending";
    }
    if (!persistenceError_.empty()) return "error";
    if (backgroundWrite_ && backgroundGeneration_ == mountGeneration_)
        return "saving";
    if (anyDirty_) return writeBack_ ? "pending" : "disabled";
    return diverted_ ? "diverted" : "saved";
}

std::shared_ptr<Block512Backing::WriteBackOperation>
Block512Backing::pollWriteBack(bool force)
{
    collectWriteBack();
    // Host-folder synchronization has its own opt-in and conflict policy.
    if (detachedSession_ || !writeBackExecutor_ || !loaded_ || synth_ || !anyDirty_ || !writeBack_ ||
        isMediumLocked() || !supportsWriteBack_)
        return backgroundWrite_;
    const auto now = std::chrono::steady_clock::now();
    if (!force) {
        if (backgroundWrite_) return backgroundWrite_;
        if (nextWriteBack_ == std::chrono::steady_clock::time_point{})
            nextWriteBack_ = now + std::chrono::seconds(1);
        if (now < nextWriteBack_) return {};
    }
    const auto oldVersions = backgroundVersions_;
    const auto oldGeneration = backgroundGeneration_;
    auto pending = takeWriteBack();
    // Unlike eject, an autosave keeps dirty state until the file has landed.
    // Per-block versions prevent completion from clearing a newer write to
    // the same block. A later eject captures these bytes too and commits
    // after this transaction through PendingWriteBack's ordering barrier.
    restoreDirty(pending.dirtyIndices);
    backgroundVersions_.clear();
    for (auto block : pending.dirtyIndices)
        backgroundVersions_.emplace_back(block, blockVersions_[block]);
    backgroundGeneration_ = mountGeneration_;
    try {
        backgroundWrite_ = writeBackExecutor_->submit(std::move(pending), backgroundWrite_);
    } catch (const std::exception& e) {
        backgroundVersions_ = oldVersions;
        backgroundGeneration_ = oldGeneration;
        persistenceError_ = e.what();
        nextWriteBack_ = now + std::chrono::seconds(5);
        // No dirty bytes were retired, even if thread creation failed.
        return {};
    }
    return backgroundWrite_;
}

// The last copy (MediaRescue.h): the bare volume, as a diverted mount's copy
// is made (takeWriteBack), under a rescue name. A background save still
// running is waited for first: it may yet land, and its failure is what
// leaves the blocks dirty (they are kept dirty throughout a commit).
std::string Block512Backing::rescueUnsaved(const char* tag)
{
    if (backgroundWrite_) {
        (void)backgroundWrite_->wait();   // a shared future: collect reads it again
        collectWriteBack();
    }
    if (detachedSession_ || !loaded_ || synth_ || !anyDirty_ || !writeBack_ ||
        isMediumLocked() || !supportsWriteBack_)
        return {};
    const std::string& image = diverted_ ? divertedFrom_ : path_;
    std::string ext = pom2::utf8(pom2::fsPath(image).extension());
    for (auto& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (ext == ".2mg" || ext == ".2img" || ext.empty()) ext = ".hdv";   // the bare volume
    const std::string why = !lastError_.empty() ? lastError_ : persistenceError_;
    const MediaRescueResult r = rescueMediumBytes(image, image_, ext, {}, tag, why);
    if (!r.written) return {};
    std::fill(dirtyBlocks_.begin(), dirtyBlocks_.end(), false);
    anyDirty_ = false;
    return r.path;
}

} // namespace pom2
