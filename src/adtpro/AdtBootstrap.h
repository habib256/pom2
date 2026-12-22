// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// AdtBootstrap — where the ADTPro Server finds what it sends: ADTPro 2.1.0's
// Speediboot files (`adtpro/` in a package, `packaging/adtpro/` in a source
// tree; README there) and the folder the Apple's client works in.

#ifndef POM2_ADT_BOOTSTRAP_H
#define POM2_ADT_BOOTSTRAP_H

#include "adtpro/AdtEngine.h"

#include <cstdint>
#include <memory>
#include <string>

namespace pom2 {

/// The Speediboot files, read whole; null with `error` when the folder or a
/// required file (loader, ProDOS, client) is missing.
std::shared_ptr<const AdtBootstrapFiles> loadAdtBootstrapFiles(std::string& error);
/// The same from a given folder (`pom2_adt serve --bootstrap DIR`, tests).
std::shared_ptr<const AdtBootstrapFiles> loadAdtBootstrapFilesFrom(const std::string& dir,
                                                                    std::string& error);

/// The folder a fresh install serves: `<user data>/ADTPro disks`, created on
/// demand and given a copy of the ADTPro disks the package carries
/// (ADTPRO-2.1.0.DSK / .PO, VDRIVE-2.1.0.DSK) when they are not there yet,
/// so the client can receive the disk that makes it bootable. The package's
/// own folder is not served: it is read-only on macOS, and writing into it
/// would break the application's signature. Empty when it cannot be made.
std::string defaultAdtFolder();

/// What became of a disk image copied into the disk folder.
struct AdtFolderCopy {
    enum class Result { Copied, AlreadyThere, NoFolder, Unreadable, Failed };
    Result      result = Result::Failed;
    std::string name;    ///< Copied: the file name it got in the folder
    std::string error;   ///< Failed: why
};

/// Copy `source` into `folder` (the ADTPro Server window's drop): never over
/// a file already there. A name the folder already holds — in any letter
/// case, ASCII or not, in either Unicode normalisation: whatever the folder's
/// file system takes for the same name — gets " (2)", " (3)"… instead. Each
/// name is claimed by an exclusive publish (writeFileAtomic, no replace), so
/// a failure never touches the file that holds it: until 2026-12-22 a failed
/// copy_file was followed by a remove() of the destination, and on a
/// case-insensitive volume that deleted the user's own disk of a name the
/// ASCII-only look had missed (bug hunt 2026-12-22). At most `maxBytes`.
/// File I/O: the caller's thread, no lock held.
AdtFolderCopy copyDiskIntoAdtFolder(const std::string& folder, const std::string& source,
                                    std::uintmax_t maxBytes);

} // namespace pom2

#endif // POM2_ADT_BOOTSTRAP_H
