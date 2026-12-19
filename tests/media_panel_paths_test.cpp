// SPDX-License-Identifier: GPL-3.0-or-later
#include "MediaPanelPaths.h"
#include "mediapanel/MediaPanel.h"
#include <cstdio>

#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "Line %d: %s\n", __LINE__, #expr); return 1; } } while (false)

int main()
{
    using namespace pom2::mediapanel;
    Card card;
    card.bays.resize(pom2::MediaPanelPaths::maxBays);
    auto& last = card.bays.back();
    last.info.supportsTypeSelect = true;
    CHECK(last.unassigned() && !last.canEject());
    last.info.persistenceError = "save failed";
    CHECK(!last.unassigned());
    last.info.persistenceError.clear();
    last.info.lastError = "load failed";
    CHECK(!last.unassigned());
    last.info.lastError.clear();
    last.info.loaded = true;
    last.info.path = "(session disk)";
    CHECK(!last.unassigned() && !last.canEject());
    last.info.path = "disk.po";
    CHECK(last.canEject());
    CHECK(card.bootBay() == -1);
    card.kind = Kind::Liron;
    CHECK(card.bootBay() == 13);
    card.bays[4].info.loaded = true;
    CHECK(card.bootBay() == 4);
    card.kind = Kind::DiskII;
    card.bays.resize(2);
    card.bays[1].info.loaded = true;
    CHECK(card.bootBay() == -1);
    card.bays[0].info.loaded = true;
    CHECK(card.bootBay() == 0);

    pom2::MediaPanelPaths paths;
    paths.syncTopology(1);
    auto& bay = paths.bays[7][13];  // last unit of a Liron chain
    auto& drive = paths.drives[6][1];
    std::string longPath;
    for (int i = 0; i < 80; ++i) longPath += u8"/répertoire";
    longPath += "/system.po";
    CHECK(bay.sync(longPath) == longPath);
    CHECK(bay.sync("mounted.po") == "mounted.po");
    bay.sync("mounted.po") = longPath;
    drive.sync("old.dsk") = "draft.dsk";
    paths.syncTopology(1);
    CHECK(bay.sync("external.po") == longPath);
    CHECK(drive.sync("") == "draft.dsk");

    // Once mounted, the field follows subsequent swaps again.
    CHECK(bay.sync(longPath) == longPath);
    CHECK(bay.sync("new.po") == "new.po");
    drive = {};
    CHECK(drive.sync("") == "");
    drive.sync("") = "pending.dsk";
    bay.sync("new.po") = "pending.po";

    pom2::MediaPanelPaths other;
    other.syncTopology(1);
    CHECK(other.drives[6][1].sync("other.dsk") == "other.dsk");
    CHECK(drive.sync("") == "pending.dsk");
    paths.syncTopology(2);
    CHECK(drive.sync("replacement.dsk") == "replacement.dsk");
    CHECK(bay.sync("") == "");
}
