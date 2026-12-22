// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
//
// The one test the Disk Commander asks before it writes over a host file: is
// that file a disk image something else holds? A drive of this POM2 or of
// another (`mediaFileIsMounted`, which also asks this process's ADTPro
// server), or a volume the ADTPro server of ANOTHER POM2 process (an ADTPro
// Server window, `pom2_adt serve`) serves — its "served" lock, which
// `mediaFileIsMounted` does not ask. Copy/Move and the Tools dialog asked all
// of them; Extract and Save as asked only the first, so a Save dialog's
// "Replace" could write over a volume a real Apple II was using (bug hunt
// 2026-12-22). One rule, in one place (CLAUDE.md, ADTPro row: "a volume
// either server holds is a mounted file").
//
// Stats and lock-file probes: never with `stateMutex` held.

#ifndef POM2_COMMANDER_MEDIA_GUARD_H
#define POM2_COMMANDER_MEDIA_GUARD_H

#include "MediaAutosave.h"
#include "ServedMediaFiles.h"

#include <string>

namespace pom2 {

inline bool commanderMediaInUse(const std::string& path)
{
    return mediaFileIsMounted(path) || mediaFileServed(path) || mediaFileServedElsewhere(path);
}

} // namespace pom2

#endif // POM2_COMMANDER_MEDIA_GUARD_H
