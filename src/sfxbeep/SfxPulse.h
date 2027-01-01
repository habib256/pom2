// Pom1 Apple 1 Emulator
// Copyright (C) 2000-2026 Verhille Arnaud
//
// 1-bit beeper SFX → the (cpu-cycles, speaker-level) segments of the beeper
// editor's LIVE PREVIEW. The host queues them into its audio path (POM1:
// CassetteDevice::previewBeep; POM2: SfxPreviewAudio.h, held by Pom2SfxHost),
// with NO $C030 toggling and NO CPU time. The cycles per half-cycle mirror
// dev/lib/beep/beep_sfx.asm's sfx_burst inner loop, so the previewed PITCH is
// the program's. No ImGui / GL / emulator dependency — ports verbatim to
// POM2. Pinned by sfx_asm_export_smoke.

#ifndef SFXBEEP_SFX_PULSE_H
#define SFXBEEP_SFX_PULSE_H

#include <cstdint>
#include <utility>
#include <vector>

#include "sfxbeep/SfxModel.h"

namespace sfxbeep {

// CPU cycles a single speaker half-cycle takes in beep_sfx.asm's sfx_burst for
// pitch `period` (period 0 = the rest's fixed 256-iteration delay). Matches the
// asm inner loop: lda/beq/lda $C030/ldy + (period × dey/bne) + dex/bne ≈ 5·P+16.
uint32_t halfCycleCycles(uint8_t period);

// SFX steps → square-wave segments as (cycles, level) pairs. A tone step
// (period > 0) emits `length` segments of halfCycleCycles(period), the speaker
// level TOGGLING each one (the square wave). A rest step (period 0) emits one
// segment holding the current level for the whole step (silence). The level is
// continuous across steps (starts low). POM2 plays it with
// SfxPreviewAudio::play.
std::vector<std::pair<uint32_t, bool>> sfxToPulses(const std::vector<Step>& steps);

}  // namespace sfxbeep

#endif  // SFXBEEP_SFX_PULSE_H
