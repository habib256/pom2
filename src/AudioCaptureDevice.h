// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// AudioCaptureDevice — one audio INPUT of the host (a line-in, a microphone
// jack), opened through the backend POM2 already plays with (miniaudio,
// compiled in AudioDevice.cpp): its inputs by name, one of them open at a
// chosen rate, its samples (mono float) through a lock-free ring to whoever
// reads them. The first user is the ADTPro Server's cassette transport
// (adtpro/AdtAudioLink.h), which listens to a real Apple II's cassette OUT.
//
// One concern: the device. No decoding here — keep it thin: a live input
// cannot be tested in CI, so everything above it works from sample buffers.
//
// The callback runs on the backend's audio thread: it copies into the ring
// and updates atomics — no lock, no allocation, no file (SampleRing.h).
//
// macOS asks the user before an application may listen: the bundle's
// Info.plist carries NSMicrophoneUsageDescription
// (packaging/macos/Info.plist.in). Refused, or not answered yet, the system
// delivers samples that are all exactly zero — no error. A real input is
// never exactly silent, so `onlyDigitalSilence()` is how a caller tells the
// user ("no access to the microphone, or the input is muted").
//
// The browser build has no capture: open() fails there and says so.

#ifndef POM2_AUDIO_CAPTURE_DEVICE_H
#define POM2_AUDIO_CAPTURE_DEVICE_H

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace pom2 {

/// One audio device of the host, as its system names it.
struct AudioEndpoint {
    std::string name;
    bool        isDefault = false;
};

class AudioCaptureDevice
{
public:
    /// The host's inputs, the default one flagged. Empty with `error` when
    /// the audio system cannot be reached; empty without when there is none.
    static std::vector<AudioEndpoint> listInputs(std::string* error = nullptr);

    AudioCaptureDevice();
    ~AudioCaptureDevice();
    AudioCaptureDevice(const AudioCaptureDevice&) = delete;
    AudioCaptureDevice& operator=(const AudioCaptureDevice&) = delete;

    /// Open the input called `name` ("" = the system's default) and start
    /// it. `rate` 0 = the device's own rate. False with `error`.
    bool open(const std::string& name, uint32_t rate, std::string& error);
    /// Stop and close. Safe when not open; joins the audio thread.
    void close();
    bool        isOpen() const;
    uint32_t    sampleRate() const;
    std::string deviceName() const;

    /// Up to `max` samples captured since the last call; never blocks.
    std::size_t read(float* out, std::size_t max);

    /// The device stopped by itself (unplugged, the system took it away), or
    /// delivered nothing for kStallSeconds. The caller closes, and may open
    /// again.
    bool lost() const;
    /// At least kSilenceSeconds were captured and every sample was exactly
    /// zero (see the file comment).
    bool onlyDigitalSilence() const;
    uint64_t framesCaptured() const;
    /// Samples the reader was too slow to take.
    uint64_t framesDropped() const;

    static constexpr double kStallSeconds = 2.0;
    static constexpr double kSilenceSeconds = 2.0;
    /// The ring holds this much; a reader slower than that loses samples.
    static constexpr double kRingSeconds = 4.0;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace pom2

#endif // POM2_AUDIO_CAPTURE_DEVICE_H
