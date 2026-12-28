// SPDX-License-Identifier: GPL-3.0-or-later
// Debugger_ImGui: the breakpoints of a program that was just assembled again
// (SymbolStops.h has the rule).
#include "Debugger_ImGui.h"
#include "EmulationController.h"

#include <cstdio>
#include <string>
#include <vector>

namespace pom2 {

void Debugger_ImGui::observeStops(EmulationController& ctrl)
{
    std::vector<SymbolStops::Key> stops;
    {
        auto state = ctrl.lockState();
        stops = SymbolStops::stopsOf(ctrl.debugger());
    }
    symbolStops_.observe(stops, symbols_);
}

bool Debugger_ImGui::reloadSymbolLayer(const std::string& path)
{
    const std::string typed = symbolPath_;   // the File field is the user's
    const bool ok = loadSymbolFile(path);
    std::snprintf(symbolPath_, sizeof(symbolPath_), "%s", typed.c_str());
    return ok;
}

std::string Debugger_ImGui::followRebuiltProgram(EmulationController& ctrl)
{
    observeStops(ctrl);                      // under the labels of the old build
    std::string failed;
    for (std::size_t i = 0; i < layers_.size(); ++i) {
        if (!layers_[i].enabled) continue;
        const std::string path = layers_[i].path;
        if (!reloadSymbolLayer(path) && failed.empty()) failed = path + ": " + symbolStatus_;
    }
    // Without the new labels nothing says where a breakpoint belongs, and
    // nothing says it is lost either.
    if (!failed.empty()) return "breakpoints not updated, " + failed;
    if (!symbols_.size()) return {};
    SymbolStops::Counts counts;
    {
        auto state = ctrl.lockState();
        counts = symbolStops_.apply(ctrl.debugger(), state.cpu(), symbols_);
        ctrl.syncDebugHook();
    }
    if (!counts.removed) return {};
    return std::to_string(counts.removed) + (counts.removed == 1 ? " breakpoint" : " breakpoints") +
           " without a label removed";
}

} // namespace pom2
