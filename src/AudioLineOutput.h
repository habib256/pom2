// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// AudioLineOutput — one audio OUTPUT of the host used as a signal line, not
// as the emulator's loudspeaker: a stream of its own, mono samples queued by
// one thread and played in order, silence when the queue is empty. A stream
// of its own is NOT a socket of its own: opened on the same output device as
// the emulator's (the system's default, typically), the system mixes the two
// and the emulated machine's sound goes down the same cable. Whoever plays a
// signal through this keeps the emulator quiet meanwhile
// (AdtAudioLink::Config::onPlaying, which the ADTPro Server window uses to
// mute POM2's own Apple II while a tape plays). The ADTPro Server's
// cassette transport plays the Apple II's cassette IN through it
// (adtpro/AdtAudioLink.h). Same backend as AudioDevice (miniaudio), same
// callback rule as AudioCaptureDevice.h (SampleRing.h). Not in the browser.

#ifndef POM2_AUDIO_LINE_OUTPUT_H
#define POM2_AUDIO_LINE_OUTPUT_H

#include "AudioCaptureDevice.h"   // AudioEndpoint

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace pom2 {

class AudioLineOutput
{
public:
    static std::vector<AudioEndpoint> listOutputs(std::string* error = nullptr);

    AudioLineOutput();
    ~AudioLineOutput();
    AudioLineOutput(const AudioLineOutput&) = delete;
    AudioLineOutput& operator=(const AudioLineOutput&) = delete;

    /// Open the output called `name` ("" = the default) and start it.
    /// `rate` 0 = the device's own. False with `error`.
    bool open(const std::string& name, uint32_t rate, std::string& error);
    void close();
    bool        isOpen() const;
    uint32_t    sampleRate() const;
    std::string deviceName() const;

    /// Queue samples; returns how many were taken (the queue holds
    /// kRingSeconds: a long signal is fed a piece at a time). Never blocks.
    std::size_t write(const float* samples, std::size_t count);
    /// Samples queued and not yet handed to the device.
    std::size_t pending() const;
    /// The device stopped by itself (unplugged, the system took it away), or
    /// asked for nothing for kStallSeconds — an output calls back all the
    /// time, silence included. The caller closes, and may open again.
    bool lost() const;

    static constexpr double kRingSeconds = 1.0;
    /// The same as AudioCaptureDevice::kStallSeconds.
    static constexpr double kStallSeconds = 2.0;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace pom2

#endif // POM2_AUDIO_LINE_OUTPUT_H
