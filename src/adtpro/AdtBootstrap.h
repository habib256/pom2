// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// AdtBootstrap — where the ADTPro Server finds what it sends: ADTPro 2.1.0's
// Speediboot files (`adtpro/` in a package, `packaging/adtpro/` in a source
// tree; README there) and the folder the Apple's client works in.

#ifndef POM2_ADT_BOOTSTRAP_H
#define POM2_ADT_BOOTSTRAP_H

#include "adtpro/AdtEngine.h"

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

} // namespace pom2

#endif // POM2_ADT_BOOTSTRAP_H
