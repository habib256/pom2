// POM2 — GPL-3.0-or-later
#pragma once
#include "SessionArchive.h"
#include "Disk35Image.h"
#include <array>
#include <memory>
class Memory;
class SlotPeripheral;
namespace pom2 {
bool describeIIcSessionDevice(SlotPeripheral* card, SessionArchive::Slot& out, std::string& error);
bool captureIIcSessionDevice(SlotPeripheral* card, std::vector<uint8_t>& out, size_t& mediaBytes, std::string& error);
bool prepareIIcSessionDevice(SlotPeripheral* card, const SessionArchive::Slot& record, int slot,
                             std::unique_ptr<SlotPeripheral>& out, size_t& mediaBytes, std::string& error, bool allowWritable, bool allowBlocks,
                             double machineHz = 0.0);
void applyIIcSessionDevice(SlotPeripheral* card, SlotPeripheral* prepared);
struct SessionSonyMedia {
    std::array<std::unique_ptr<Disk35Image>, 3> images;
    std::array<std::vector<uint8_t>, 3> writes;
    /// Each drive's declared DiskCopy format byte (-1: none), from D35FMT.
    std::array<int, 3> declared{{-1, -1, -1}};
    auto& operator[](size_t index) { return images[index]; }
};
/// The optional core section `D35FMT`: the DiskCopy format byte each
/// on-board Sony medium declares (Disk35Image::declaredFormatByte), which
/// the session's raw block record drops with the 2IMG envelope. Layout:
/// u8 version (1), u8 count (1-3), count × { u8 drive (0-2, ascending),
/// u8 byte }. An older POM2 skips the section (SnapshotIO) and lays such a
/// disk out from its volume, as it always did. Written only when a medium
/// declares one.
void appendSessionSonyFormats(Memory& memory, std::vector<uint8_t>& core);
/// Read it into `out.declared`; false with `error` when malformed.
bool readSessionSonyFormats(const std::vector<uint8_t>& core, SessionSonyMedia& out, std::string& error);
bool captureSessionSonyMedia(Memory& memory, SessionArchive::Slot& record, size_t& mediaBytes, std::string& error);
/// `replaceUnsaved`: an SDK restore, whose host flushed what it keeps (see
/// SessionIIc.cpp); a session file never replaces unsaved writes.
bool prepareSessionSonyMedia(Memory& memory, const SessionArchive::Slot& record, SessionSonyMedia& out,
                             size_t& mediaBytes, std::string& error, bool allowWritable,
                             bool replaceUnsaved = false);
void applySessionSonyMedia(Memory& memory, SessionSonyMedia& prepared);
/// The mounted //c+ 3.5" medium that holds `path`, or nullptr: a restore
/// onto that same copy keeps its stamp and lineage (Disk35Image::bindSnapshotBacking).
const Disk35Image* liveSonyImage(Memory& memory, const std::string& path);
}
