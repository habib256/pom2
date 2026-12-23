// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// Slot-routing class for a disk image — which kind of card/slot the image
/// belongs in. Coarser than `DiskImage::ImageKind`: it only answers "5.25"
/// Disk II vs 800K Sony 3.5" vs ProDOS hard-disk (HDV)", which is what the
/// 1-click "insert + boot" path (Disk Library UI and the `--kiosk` / CLI
/// positional disk launcher) needs to pick a target slot.
enum class DiskSlotClass {
    Unknown,    // extension/size not recognised — caller reports an error
    Floppy525,  // 5.25" Disk II: .dsk/.do/.nib/.nb2/.woz/.d13, or .po @143360
    Sony35,     // 800K 3.5": .po/.2mg sized ~819200 (±2IMG header slack)
    Hdv,        // ProDOS hard disk: .hdv at any 512-aligned size (exactly 800K too), .2mg by its payload,
                // a raw .po/.image over 800K other than 1.44 MB
};

/// The file names each kind of drive takes, for the panels' Browse filters and
/// folder lists (comma-separated, no dot). A name only: the loader checks the
/// contents, and an ambiguous one (.po, .2mg) is in several lists.
namespace pom2::image_files {
inline constexpr const char* kFloppy525 = "dsk,do,po,d13,nib,nb2,woz,2mg,2img";
inline constexpr const char* kFloppy35  = "po,2mg,2img,woz,moof,dsk,image";
inline constexpr const char* kHardDisk  = "hdv,po,2mg,2img,image";
/// A SmartPort / Liron bay: a 3.5" disk or a hard disk.
inline constexpr const char* kBlockBay  = "po,hdv,2mg,2img,woz,moof,dsk,image";
}
