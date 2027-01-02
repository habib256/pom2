// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.

#include "DiskInspectorDevices.h"

#include "Block512Backing.h"
#include "Disk35Image.h"
#include "DiskIICard.h"
#include "EmulationController.h"
#include "LironCard.h"
#include "Memory.h"
#include "SlotBus.h"
#include "Sony35Drive.h"
#include "MediaSource.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace pom2::inspector {

bool Device::loaded() const
{
    if (card) return card->driveImage(drive).isLoaded();
    if (image35) return image35->isLoaded();
    return blocks && blocks->isLoaded();
}

std::string Device::path() const
{
    if (card) return card->driveImage(drive).getPath();
    if (image35) return image35->path();
    return blocks ? blocks->path() : std::string();
}

std::vector<Device> devices(const StateAccess& state, EmulationController& ctl)
{
    std::vector<Device> out;
    Memory& mem = state.memory();
    auto& bus = mem.slotBus();
    for (int slot = 0; slot < SlotBus::kSlotCount; ++slot) {
        SlotPeripheral* p = bus.peripheral(slot);
        if (!p) continue;
        const std::string s = "S" + std::to_string(slot);
        if (auto* card = dynamic_cast<DiskIICard*>(p)) {
            for (int d = 0; d < DiskIICard::kDriveCount; ++d) {
                Device dev;
                dev.id = slot * DiskIICard::kDriveCount + d;
                dev.label = s + " D" + std::to_string(d + 1);
                dev.card = card;
                dev.drive = d;
                out.push_back(dev);
            }
            continue;
        }
        auto* liron = dynamic_cast<LironCard*>(p);
        const auto media = p->autosavedMedia();
        for (std::size_t i = 0; i < media.size() && i < 20; ++i) {
            auto* image = dynamic_cast<Disk35Image*>(media[i]);
            if (!image || !image->isLoaded()) continue;
            Device dev;
            dev.id = 100 + slot * 20 + static_cast<int>(i);
            dev.kind = Kind::Floppy35;
            dev.label = s + " U" + std::to_string(i + 1);
            dev.image35 = image;
            // Bays 0-1 sit behind real Sony mechanisms only when the bus
            // responder is off (LironCard.h); with it on, they serve blocks.
            if (liron && i < static_cast<std::size_t>(LironCard::kDrives) && !liron->busResponderEnabled())
                dev.sony = &liron->sessionDrive(static_cast<int>(i));
            out.push_back(dev);
        }
        const auto backings = p->blockBackings();
        for (std::size_t i = 0; i < backings.size() && i < 20; ++i) {
            if (!backings[i] || !backings[i]->isLoaded()) continue;
            Device dev;
            dev.id = 300 + slot * 20 + static_cast<int>(i);
            dev.kind = Kind::Blocks;
            dev.label = s + " U" + std::to_string(i + 1);
            dev.blocks = backings[i];
            out.push_back(dev);
        }
    }
    if (mem.isIIcPlus()) {
        for (int d = 0; d < EmulationController::kSony35Drives; ++d) {
            Disk35Image& image = ctl.disk35(d);
            if (d > 0 && !image.isLoaded()) continue;
            Device dev;
            dev.id = 500 + d;
            dev.kind = Kind::Floppy35;
            dev.label = d == 0 ? "Internal 3.5\"" : "External 3.5\" " + std::to_string(d);
            dev.image35 = &image;
            if (d == 0 || ctl.externalSony35Connected(d)) dev.sony = &ctl.sony35(d);
            out.push_back(dev);
        }
    }
    return out;
}

namespace {
bool hasRawFlux(const DiskImage& image)
{
    if (!image.isWoz()) return false;
    for (int qt = 0; qt < DiskImage::kQuarterTracks; ++qt)
        if (image.rawFluxTrack(qt).periodTicks) return true;
    return false;
}

// The beam's clock: machine time, which an accelerator does not speed up.
uint64_t beamNow(const void* memory) { return static_cast<const Memory*>(memory)->videoNow(); }

// The Disk II card stamps on its own stock bus clock; every other trail the
// window reads is on the beam's. Both count the same crystal at the machine's
// rate (an accelerator touches neither), so one offset, read now, moves the
// card's marks onto the beam's clock — one timebase for the fade and for
// "Drive in use".
void onBeamClock(HeadTrail::View& t, uint32_t beamNow)
{
    const int64_t offset = static_cast<int64_t>(beamNow) - static_cast<int64_t>(t.now);
    const auto move = [offset](uint32_t& s) {
        if (s) s = static_cast<uint32_t>(std::max<int64_t>(1, static_cast<int64_t>(s) + offset));
    };
    for (std::size_t p = 0; p < t.read.size(); ++p) { move(t.read[p]); move(t.write[p]); }
    for (auto& a : t.accesses) move(a.at);
    move(t.lastAt);
    t.now = beamNow;
}

uint32_t newest(const HeadTrail::View& t)
{
    uint32_t n = 0;
    for (std::size_t p = 0; p < t.read.size(); ++p) n = std::max({n, t.read[p], t.write[p]});
    return n;
}
}  // namespace

std::vector<DriveView> gather(const StateAccess& state, EmulationController& ctl, bool angles,
                              DiskInspectorPane* panes, int paneCount, uint32_t& now, bool observeAll)
{
    const TrailClock beam{&beamNow, &state.memory()};
    now = beam.stamp();
    bool observing = false;
    std::vector<DriveView> out;
    for (auto& dev : devices(state, ctl)) {
        DriveView d;
        d.id = dev.id;
        d.kind = dev.kind;
        d.loaded = dev.loaded();
        d.path = dev.path();
        d.label = dev.label + "  " + (d.loaded ? mediaDisplayName(d.path) : "Empty");
        bool shown = observeAll && d.loaded;
        for (int n = 0; n < paneCount; ++n)
            if (panes[n].drive == dev.id && !panes[n].showTiming && d.loaded) shown = true;
        observing |= shown;
        if (dev.card) {
            dev.card->headTrail(dev.drive).observe(shown);
            d.pos = dev.card->getQuarterTrack(dev.drive);
            d.turn = angles ? dev.card->headTurn(dev.drive) : -1.f;
            d.estimated = !dev.card->usingBitLss();
            d.spinning = dev.card->isMotorOn() && dev.card->getActiveDrive() == dev.drive;
            d.writing = d.spinning && dev.card->writeSessionOpen(dev.drive) &&
                        !dev.card->driveImage(dev.drive).isWriteProtected();
            d.headKnown = true;
            d.trail = dev.card->headTrail(dev.drive).take(0);
            onBeamClock(d.trail, now);
            if (d.loaded) {
                const auto& image = dev.card->driveImage(dev.drive);
                d.mountId = image.mountId();
                d.hasRawFlux = hasRawFlux(image);
                d.active = d.spinning;
                d.lastAccess = newest(d.trail);
            }
        } else if (dev.image35) {
            d.mountId = dev.image35->mountId();
            d.blockCount = dev.image35->blockCount();
            d.sides = dev.image35->headCount();
            d.interleave = dev.image35->gcrFormat().interleave;
            auto& blocks = dev.image35->headTrail();
            blocks.observe(shown);
            if (!blocks.clock) blocks.clock = beam;
            d.trail = blocks.take(dev.image35->mountId());
            d.lastAccess = d.trail.lastAt;
            if (dev.sony) {
                auto& head = dev.sony->headTrail();
                if (!head.clock) head.clock = beam;
                const auto mech = head.take(dev.image35->mountId());
                for (std::size_t p = 0; p < d.trail.read.size(); ++p) {
                    d.trail.read[p] = std::max(d.trail.read[p], mech.read[p]);
                    d.trail.write[p] = std::max(d.trail.write[p], mech.write[p]);
                }
                d.pos = dev.sony->track() * 2 + (dev.sony->side1() ? 1 : 0);
                d.spinning = d.loaded && dev.sony->isMotorOn();
                d.headKnown = true;
                d.active = d.spinning;
                d.lastAccess = std::max(d.lastAccess, newest(mech));
            } else if (d.trail.lastPos >= 0) {
                // The window shows it while the access is fresh (headAt).
                d.headAt = d.trail.lastAt;
                d.pos = d.trail.lastPos;
                d.derived = d.headKnown = true;
                const auto arc = diskview::sectorArc35(d.pos / 2, d.trail.lastSector, d.blockCount, d.interleave);
                d.turn = arc.start + arc.length * .5f;
            }
            if (!d.loaded) { d.active = false; d.lastAccess = 0; }
            for (int n = 0; n < paneCount; ++n) {
                if (panes[n].drive != dev.id || panes[n].showTiming || !d.loaded) continue;
                panes[n].surface35.advance(*dev.image35);
                // Two tracks a frame at most: decoding flux is a millisecond.
                if (dev.image35->refreshDecoded(2))
                    panes[n].volume.advance(dev.image35->mountId(), d.blockCount, dev.image35->contentSerial(),
                                            [&](uint32_t b) { return dev.image35->peekBlock(b); });
            }
        } else if (dev.blocks) {
            d.mountId = dev.blocks->mountId();
            d.blockCount = static_cast<uint32_t>(dev.blocks->blockCount());
            dev.blocks->setActivityClock(beam);
            if (const uint32_t last = dev.blocks->lastAccessStamp(); last <= now) d.lastAccess = last;
            if (shown) {
                dev.blocks->observeBlocks(beam);
                for (int n = 0; n < paneCount; ++n)
                    if (panes[n].drive == dev.id && !panes[n].showTiming) {
                        dev.blocks->takeBlockTrail(panes[n].blocks);
                        panes[n].volume.advance(dev.blocks->mountId(), d.blockCount, panes[n].blocks.writes,
                            [&](uint32_t b) { return dev.blocks->peekBlock(b); });
                    }
            } else {
                dev.blocks->stopObservingBlocks();
            }
        }
        out.push_back(std::move(d));
    }
    // A pane is not told of writes to a medium it left: it scans afresh when
    // it comes back.
    for (int n = 0; n < paneCount; ++n) {
        const auto on = [&](Kind kind) {
            return std::any_of(out.begin(), out.end(), [&](const DriveView& d) {
                return d.id == panes[n].drive && d.kind == kind && d.loaded;
            });
        };
        if (!on(Kind::Floppy35) && panes[n].surface35.mediaId()) panes[n].surface35.reset();
        if (!on(Kind::Floppy35) && !on(Kind::Blocks) && panes[n].volume.mediaId()) panes[n].volume.reset();
    }
    if (paneCount > 0) panes[0].observing = observing;
    return out;
}

}  // namespace pom2::inspector
