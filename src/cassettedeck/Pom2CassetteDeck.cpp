// SPDX-License-Identifier: GPL-3.0-or-later
#include "Pom2CassetteDeck.h"
#include "CassetteDevice.h"
#include "EmulationController.h"

namespace pom2 {
CassetteDeck_ImGui::DeckSnapshot captureCassetteDeck(EmulationController& ctrl)
{
    CassetteDeck_ImGui::DeckSnapshot snap;
    auto state = ctrl.lockState();
    const CassetteDevice& d = ctrl.cassette();
    snap.loadedTape          = d.hasLoadedTape();
    snap.playbackActive      = d.isPlaybackActive();
    snap.playbackArmed       = d.isPlaybackArmed();
    snap.rewinding           = d.isRewinding();
    snap.audioAvailable      = d.isAudioAvailable();
    snap.playbackPaused      = d.isPlaybackPaused();
    snap.audioStreamMode     = d.isAudioStreamMode();
    snap.playbackPositionSec = d.getPlaybackPositionSeconds();
    snap.playbackTotalSec    = d.getPlaybackTotalSeconds();
    snap.tapePositionSec     = d.tapePositionSeconds();
    snap.recordedSec         = d.recordedSeconds();
    snap.loadedTransitions   = d.getLoadedTransitionCount();
    snap.recordedTransitions = d.getRecordedTransitionCount();
    snap.volume              = d.getVolume();
    snap.muted               = d.isMuted();
    snap.loadedTapePath      = d.getLoadedTapePath();
    snap.loadInfo            = d.getLoadInfo();
    return snap;
}

// Each controller operation takes its own lock. Preserve the order of
// compound actions such as Stop + Seek and Eject + ClearCapture.
void applyCassetteCommands(EmulationController& ctrl,
                           const std::vector<CassetteDeck_ImGui::Command>& commands)
{
    using Command = CassetteDeck_ImGui::Command;
    for (const auto& cmd : commands) {
        switch (cmd.kind) {
        case Command::Play:         ctrl.playTape(); break;
        case Command::Stop:         ctrl.stopTape(); break;
        case Command::Pause:        ctrl.pauseTape(true); break;
        case Command::Resume:       ctrl.pauseTape(false); break;
        case Command::Rewind:       ctrl.rewindTape(); break;
        case Command::Seek:         ctrl.seekTapeRelative(cmd.value); break;
        case Command::Eject:        ctrl.ejectTape(); break;
        case Command::ClearCapture: ctrl.clearTapeCapture(); break;
        case Command::Mute:         ctrl.setCassetteMuted(true); break;
        case Command::Unmute:       ctrl.setCassetteMuted(false); break;
        case Command::Volume:       ctrl.setCassetteVolume(static_cast<float>(cmd.value)); break;
        }
    }
}
} // namespace pom2
