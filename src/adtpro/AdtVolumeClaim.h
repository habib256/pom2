// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// AdtVolumeClaim — "one image, one writer" for the VSDrive volumes an ADTPro
// server holds, whichever Apple II it serves: the real one on the host's
// serial port (AdtServer) or the one inside POM2 (AdtMachineTransport).
//
// Until 2026-12-08 only the real Apple's server claimed. The emulated
// machine's opened its volumes and told nobody, so the same `.po` could be
// served to both targets at once, mounted in a hard-disk card while served,
// or put on both VSDrive drives — and inside ONE process no safety net
// catches that: each writer records its commits as this process's own
// (`noteOwnBlockWrite`), so the other's `mediaFileIsOurs` takes them for
// its own and neither diverts. Two memory copies, one file, a cross-linked
// ProDOS volume (bug hunt 2026-12-08). The rule now has one home.
//
// What is refused, and the order (check, hold, check the drives again) are
// described in AdtServer.h, "one image, one writer". File I/O (the claims'
// lock files, the `stat`s): never under `stateMutex`.

#ifndef POM2_ADT_VOLUME_CLAIM_H
#define POM2_ADT_VOLUME_CLAIM_H

#include "MediaAutosave.h"   // mediaFileIsMounted, mediaFileHeldByDrive, heldMediaSideFiles
#include "ServedMediaFiles.h"
#include "Utf8Path.h"

#include <array>
#include <cstddef>
#include <filesystem>
#include <string>
#include <system_error>

namespace pom2 {

class AdtVolumeClaim
{
public:
    using Volumes = std::array<std::string, 2>;

    /// Claim `volumes` ("" = no volume on that drive) for a server that
    /// calls itself `servedBy` in a refusal another mount shows. Any earlier
    /// claim is given up first. False with `error`, nothing held, when a
    /// volume is on both drives, in a drive of this process (or one of its
    /// side files), served already, or in use by another POM2.
    bool claim(const Volumes& v, const std::string& servedBy, std::string& error)
    {
        release();
        if (!v[0].empty() && !v[1].empty() && sameFile(v[0], v[1])) {
            error = v[0] + " is on both drives: one image, one drive.";
            return false;
        }
        // Before the claim: everything POM2 knows of, here and in another
        // POM2 process on this computer (its lock files).
        for (const std::string& path : v) {
            if (path.empty()) continue;
            if (inADriveHere(path)) {
                error = path + " is mounted in the emulator: eject it there first.";
                return false;
            }
            if (std::string by; mediaFileServed(path, &by)) {
                error = path + " is already served by " + by + ".";
                return false;
            }
            if (mediaFileIsMounted(path)) {
                error = path + " is in use by another POM2 on this computer (in a drive, or "
                               "served by its ADTPro Server window or pom2_adt): free it there first.";
                return false;
            }
            // Its "served" lock, which the other server takes on the image's
            // canonical form as well: its plain lock is on the path as IT
            // named it, so a claim through another link or the real name
            // passed the check above (bug hunt 2026-12-22).
            if (mediaFileServedElsewhere(path)) {
                error = path + " is being served by another POM2 on this computer (its ADTPro "
                               "Server window, or pom2_adt): stop serving it there first.";
                return false;
            }
        }
        for (std::size_t d = 0; d < v.size(); ++d) holds_[d].hold(v[d], servedBy);
        // After it: a mount of this process that passed its check before
        // the claim, and took its own claim since, is in the table now.
        for (const std::string& path : v) {
            if (path.empty() || !inADriveHere(path)) continue;
            release();
            error = path + " is mounted in the emulator: eject it there first.";
            return false;
        }
        volumes_ = v;
        held_ = true;
        return true;
    }

    void release()
    {
        for (auto& h : holds_) h.release();
        volumes_ = {};
        held_ = false;
    }

    /// True while a claim for exactly `v` is held.
    bool holds(const Volumes& v) const { return held_ && volumes_ == v; }

private:
    /// One FILE, whatever the spelling (as `pom2::sameImageFile` reads it,
    /// which lives in MediaMount.cpp — a file the host tool does not link).
    static bool sameFile(const std::string& a, const std::string& b)
    {
        std::error_code ec;
        if (std::filesystem::equivalent(pom2::fsPath(a), pom2::fsPath(b), ec) && !ec) return true;
        return mediaPathKey(a) == mediaPathKey(b);
    }

    /// A drive of THIS process holds `path`, or saves into it beside its
    /// image (a diverted mount's `.guest-…` copy, a refused save's
    /// `.recovered.woz`). The table only, no lock file: true after the
    /// server's own claim only when a drive has it too.
    static bool inADriveHere(const std::string& path)
    {
        if (mediaFileHeldByDrive(path)) return true;
        for (const std::string& side : heldMediaSideFiles())
            if (sameFile(side, path)) return true;
        return false;
    }

    std::array<ServedMediaFileHold, 2> holds_;
    Volumes                            volumes_;   ///< what `holds_` hold
    bool                               held_ = false;
};

} // namespace pom2

#endif // POM2_ADT_VOLUME_CLAIM_H
