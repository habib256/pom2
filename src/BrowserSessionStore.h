// POM2 — GPL-3.0-or-later
#pragma once
#include <array>
#include <optional>
#include <string>
class EmulationController;
namespace pom2 {
// UI-thread lifecycle for optional browser checkpoints. Unsupported or failed
// restores suspend writes, preserving the last checkpoint for recovery.
// A capture the machine refuses is skipped and retried at the next
// checkpoint (`error()` says why); only a failed write suspends.
class BrowserSessionStore {
public:
    explicit BrowserSessionStore(std::string directory = "/persistent");
    void initialize(EmulationController& controller);
    /// A page opened from a link (?sNdM=) or embedded (?embed=1) asked for
    /// ITS setup: read the visitor's resume state without restoring it, and
    /// hold the checkpoints, so the saved machine is neither loaded over the
    /// link nor overwritten by it. "Retry" in the menu checkpoints the
    /// current machine on purpose (bug hunt 2026-11-19, round 2).
    void initializeWithoutRestore();
    bool setEnabled(EmulationController& controller, bool enabled);
    void checkpoint(EmulationController& controller, bool running);
    bool enabled() const { return enabled_; }
    bool suspended() const { return suspended_; }
    const std::string& error() const { return error_; }
private:
    bool readMarker(bool& running);
    bool publishMarker(int generation, bool running);

    std::array<std::string, 2> sessionPaths_;
    std::string markerPath_, error_;
    int active_ = -1;
    std::optional<bool> repairMarkerRunning_;
    bool initialized_ = false, enabled_ = false, suspended_ = false;
};
}
