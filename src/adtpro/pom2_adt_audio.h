// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// pom2_adt's cassette commands (pom2_adt_audio.cpp). Each returns the
// process's exit code; 2 = the arguments were wrong, and `why` says what.

#ifndef POM2_ADT_TOOL_AUDIO_H
#define POM2_ADT_TOOL_AUDIO_H

#include "adtpro/AdtAudioBootstrap.h"

#include <string>

namespace pom2 {

/// "prodos", "audio" (or "cassette"), "serial", "ethernet".
bool parseAdtAudioBoot(const std::string& name, AdtAudioBoot& out);
/// `pom2_adt audio-devices`
int adtAudioDevicesCommand();
/// `pom2_adt wav (--boot NAME | --file F [--load HEX]) --out X.wav [--force] [--leader N] [--rate HZ] [--bootstrap DIR]`
int adtWavCommand(int argc, char** argv, std::string& why);
/// `pom2_adt unwav RECORDING.wav [--out BYTES] [--force]` — 1 when a
/// transmission's checksum is bad (and then --out is written only with --force).
int adtUnwavCommand(int argc, char** argv, std::string& why);

/// Why `out` may not be written, or "": it is the input itself (never,
/// whatever --force), it exists (without `force`), it is write-protected,
/// or its folder does not exist. pom2_disk's rules (docs/USER-GUIDE.md).
std::string adtOutputRefusal(const std::string& out, const std::string& input, bool force);

} // namespace pom2

#endif // POM2_ADT_TOOL_AUDIO_H
