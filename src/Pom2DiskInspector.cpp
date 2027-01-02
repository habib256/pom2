// SPDX-License-Identifier: GPL-3.0-or-later
#include "Pom2DiskInspector.h"
#include "Block512Backing.h"
#include "DiskIICard.h"
#include "DiskInspectorDevices.h"
#include "DiskSurfaceMap.h"
#include "EmulationController.h"
#include "MemoryHeatmap.h"
#include "memoryheatmap/MemoryHeatmapView.h"
#include <algorithm>
#include <cmath>

namespace pom2 {
namespace {
namespace dv = diskview;
using inspector::DriveView;
// The Memory Heatmap's own read and write colours: one language for both tools.
dv::Rgb heatColour(int kind)
{
    const auto c = heatview::kindColour(kind);
    return {c.r, c.g, c.b};
}

void captureSurface(DiskInspectorPane& pane, const DriveView& d, EmulationController& ctl)
{
    std::vector<surface::RowFlux> rows;
    {
        auto state = ctl.lockState();
        for (auto& dev : inspector::devices(state, ctl)) {
            if (dev.id != d.id || !dev.loaded() || dev.path() != d.path) continue;
            if (dev.card) {
                const auto& image = dev.card->driveImage(dev.drive);
                if (image.mountId() != d.mountId) continue;
                pane.trackStep = image.isWoz() ? 1 : 4;
                rows = surface::copyRows(image, pane.trackStep);
            }
        }
    }
    if (!rows.empty()) {
        pane.counts = surface::countRows(rows);
        pane.formats = surface::formatRows(rows);
    }
}

void captureTiming(DiskInspectorPane& pane, const DriveView& d, EmulationController& ctl)
{
    pane.timingDrive = d.id;
    pane.timingMedia = d.mountId;
    pane.timingPath = d.path;
    pane.timingTracks.clear();
    pane.timing = {};
    int period = 0;
    std::vector<int> positions;
    {
        auto state = ctl.lockState();
        for (const auto& dev : inspector::devices(state, ctl)) {
            if (dev.id != d.id || !dev.card || !dev.loaded() || dev.path() != d.path) continue;
            const auto& image = dev.card->driveImage(dev.drive);
            if (image.mountId() != d.mountId) continue;
            for (int qt = 0; qt < DiskImage::kQuarterTracks; ++qt)
                if (image.rawFluxTrack(qt).periodTicks) pane.timingTracks.push_back(qt);
            if (pane.timingTracks.empty()) break;
            if (!std::binary_search(pane.timingTracks.begin(), pane.timingTracks.end(), pane.timingTrack)) {
                pane.timingTrack = *std::min_element(
                    pane.timingTracks.begin(), pane.timingTracks.end(), [&](int a, int b) {
                        return std::abs(a - d.pos) < std::abs(b - d.pos);
                    });
            }
            const auto raw = image.rawFluxTrack(pane.timingTrack);
            if (raw.positions) {
                period = raw.periodTicks;
                positions = *raw.positions;
            }
            break;
        }
    }
    pane.timing = dv::fluxTiming(positions, period);
}

} // namespace

inspector::Host diskInspectorHost(EmulationController& ctl)
{
    inspector::Host host;
    host.read = heatColour(HeatData::Read);
    host.write = heatColour(HeatData::Write);
    const int budget = ctl.getCyclesPerFrame(), base = ctl.getBaseCyclesPerFrame();
    if (ctl.turboOverrideActive() && budget > base && budget > 0)
        host.clockScale = static_cast<double>(base) / budget;
    host.gather = [&ctl](DiskInspectorPane& pane, bool angles, uint32_t& now) {
        auto state = ctl.lockState();
        return inspector::gather(state, ctl, angles, &pane, 1, now, pane.follow && !pane.showTiming);
    };
    host.stopObserving = [&ctl] {
        auto state = ctl.lockState();
        for (auto& dev : inspector::devices(state, ctl)) {
            if (dev.card) dev.card->headTrail(dev.drive).observe(false);
            if (dev.image35) dev.image35->headTrail().observe(false);
            if (dev.blocks) dev.blocks->stopObservingBlocks();
        }
    };
    host.readSurface = [&ctl](DiskInspectorPane& pane, const DriveView& d) { captureSurface(pane, d, ctl); };
    host.readTiming = [&ctl](DiskInspectorPane& pane, const DriveView& d) { captureTiming(pane, d, ctl); };
    return host;
}
}
