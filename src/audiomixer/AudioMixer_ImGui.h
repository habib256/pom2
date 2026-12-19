// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "AudioCoordinator.h"
#include <optional>
#include <string>

namespace pom2::audiomixer {

// Values for one frame. A missing pan means the stereo placement belongs
// to the bus or card wiring. No audio device is retained by the widgets.
struct Channel {
    float volume;
    bool muted;
    float peak;
    float clicks;
    std::optional<float> pan = std::nullopt;
};

void drawChannel(const char* label, const char* id, Channel& channel, bool disabled = false);
void drawStereo(float left, float right, bool& mono);
std::optional<AudioCoordinator::MixerCardCommand> drawCard(const AudioCoordinator::MixerCardSnapshot&);
const char* drawBank(const std::string& mode, bool virtualReady, bool virtualActive);
bool drawImport(const std::string& savedFolder, std::string& folder, std::string& status);
bool drawPrinterRecording(bool& recorded);
std::optional<std::uint32_t> drawBuffer(const AudioCoordinator::BufferSnapshot&);
} // namespace pom2::audiomixer
