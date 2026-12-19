// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

enum class DiskSlotClass {
    Unknown,    // extension/size not recognised — caller reports an error
    Floppy525,  // 5.25" Disk II: .dsk/.do/.nib/.nb2/.woz/.d13, or .po @143360
    Sony35,     // 800K 3.5": .po/.2mg sized ~819200 (±2IMG header slack)
    Hdv,        // ProDOS hard disk: .hdv at any 512-aligned size (exactly 800K too), .2mg by its payload
};
