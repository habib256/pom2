// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
#include "AudioLineOutput.h"

#include "SampleRing.h"

#include <algorithm>
#include <atomic>
#include <chrono>

#ifndef __EMSCRIPTEN__
#if defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#endif
#include "third_party/miniaudio.h"   // declarations; the implementation is in AudioDevice.cpp
#if defined(_WIN32)
#  ifdef min
#    undef min
#  endif
#  ifdef max
#    undef max
#  endif
#endif
#endif

namespace pom2 {

#ifndef __EMSCRIPTEN__

namespace {

int64_t nowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch()).count();
}

} // namespace

struct AudioLineOutput::Impl {
    ma_context  context{};
    ma_device   device{};
    bool        haveContext = false;
    bool        haveDevice = false;
    uint32_t    rate = 0;
    std::string name;
    std::unique_ptr<SampleRing> ring;
    std::atomic<bool> stopped{false};
    std::atomic<bool> closing{false};
    std::atomic<int64_t> lastCallbackMs{0};

    static void onData(ma_device* device, void* output, const void*, ma_uint32 frames)
    {
        auto* self = static_cast<Impl*>(device->pUserData);
        float* out = static_cast<float*>(output);
        if (!out) return;
        const std::size_t got = self && self->ring ? self->ring->read(out, frames) : 0;
        std::fill(out + got, out + frames, 0.0f);
        if (self) self->lastCallbackMs.store(nowMs(), std::memory_order_relaxed);
    }

    static void onNotification(const ma_device_notification* n)
    {
        auto* self = n && n->pDevice ? static_cast<Impl*>(n->pDevice->pUserData) : nullptr;
        if (!self) return;
        if (n->type == ma_device_notification_type_stopped &&
            !self->closing.load(std::memory_order_relaxed))
            self->stopped.store(true, std::memory_order_relaxed);
    }
};

AudioLineOutput::AudioLineOutput() : impl_(std::make_unique<Impl>()) {}

AudioLineOutput::~AudioLineOutput() { close(); }

std::vector<AudioEndpoint> AudioLineOutput::listOutputs(std::string* error)
{
    std::vector<AudioEndpoint> out;
    ma_context context;
    if (ma_context_init(nullptr, 0, nullptr, &context) != MA_SUCCESS) {
        if (error) *error = "the audio system could not be reached";
        return out;
    }
    ma_device_info* playback = nullptr;
    ma_device_info* capture = nullptr;
    ma_uint32 playbackCount = 0, captureCount = 0;
    if (ma_context_get_devices(&context, &playback, &playbackCount, &capture, &captureCount) == MA_SUCCESS) {
        for (ma_uint32 i = 0; i < playbackCount; ++i)
            out.push_back({playback[i].name, playback[i].isDefault != 0});
    } else if (error) {
        *error = "the audio outputs could not be listed";
    }
    ma_context_uninit(&context);
    return out;
}

bool AudioLineOutput::open(const std::string& name, uint32_t rate, std::string& error)
{
    close();
    Impl& d = *impl_;
    if (ma_context_init(nullptr, 0, nullptr, &d.context) != MA_SUCCESS) {
        error = "the audio system could not be reached";
        return false;
    }
    d.haveContext = true;
    ma_device_id id{};
    bool haveId = false;
    if (!name.empty()) {
        ma_device_info* playback = nullptr;
        ma_device_info* capture = nullptr;
        ma_uint32 playbackCount = 0, captureCount = 0;
        if (ma_context_get_devices(&d.context, &playback, &playbackCount, &capture, &captureCount) == MA_SUCCESS) {
            for (ma_uint32 i = 0; i < playbackCount; ++i)
                if (name == playback[i].name) { id = playback[i].id; haveId = true; break; }
        }
        if (!haveId) {
            error = "no audio output called \"" + name + "\"";
            close();
            return false;
        }
    }
    ma_device_config config = ma_device_config_init(ma_device_type_playback);
    config.playback.pDeviceID = haveId ? &id : nullptr;
    config.playback.format = ma_format_f32;
    config.playback.channels = 1;
    config.sampleRate = rate;
    config.dataCallback = &Impl::onData;
    config.notificationCallback = &Impl::onNotification;
    config.pUserData = &d;
    d.stopped.store(false);
    d.closing.store(false);
    if (ma_device_init(&d.context, &config, &d.device) != MA_SUCCESS) {
        error = name.empty() ? "the default audio output could not be opened"
                             : "the audio output \"" + name + "\" could not be opened";
        close();
        return false;
    }
    d.haveDevice = true;
    d.rate = d.device.sampleRate;
    // Sized at the device's real rate: it is stopped until ma_device_start
    // (miniaudio.h, "After initializing the device it will be in a stopped
    // state"), so no callback has run yet. Sized for 192 kHz before the rate
    // was known, it held 4 s at 48 kHz, and a cancelled bootstrap played on.
    d.ring = std::make_unique<SampleRing>(static_cast<std::size_t>(kRingSeconds * d.rate));
    d.name = d.device.playback.name;
    d.lastCallbackMs.store(nowMs());
    if (ma_device_start(&d.device) != MA_SUCCESS) {
        error = "the audio output \"" + d.name + "\" could not be started";
        close();
        return false;
    }
    return true;
}

void AudioLineOutput::close()
{
    Impl& d = *impl_;
    d.closing.store(true);
    if (d.haveDevice) ma_device_uninit(&d.device);
    d.haveDevice = false;
    if (d.haveContext) ma_context_uninit(&d.context);
    d.haveContext = false;
    d.ring.reset();
    d.rate = 0;
}

bool        AudioLineOutput::isOpen() const { return impl_->haveDevice; }
uint32_t    AudioLineOutput::sampleRate() const { return impl_->rate; }
std::string AudioLineOutput::deviceName() const { return impl_->name; }

std::size_t AudioLineOutput::write(const float* samples, std::size_t count)
{
    return impl_->haveDevice && impl_->ring ? impl_->ring->write(samples, count) : 0;
}

std::size_t AudioLineOutput::pending() const
{
    return impl_->haveDevice && impl_->ring ? impl_->ring->available() : 0;
}

bool AudioLineOutput::lost() const
{
    // A device that stops calling back without a "stopped" notification (a
    // stalled driver) left the ADTPro cassette link playing for ever: the
    // same watch as AudioCaptureDevice::lost.
    const Impl& d = *impl_;
    if (!d.haveDevice) return false;
    if (d.stopped.load(std::memory_order_relaxed)) return true;
    return nowMs() - d.lastCallbackMs.load(std::memory_order_relaxed) >
           static_cast<int64_t>(kStallSeconds * 1000.0);
}

#else  // the browser

struct AudioLineOutput::Impl {};
AudioLineOutput::AudioLineOutput() : impl_(std::make_unique<Impl>()) {}
AudioLineOutput::~AudioLineOutput() = default;
std::vector<AudioEndpoint> AudioLineOutput::listOutputs(std::string* error)
{
    if (error) *error = "not available in the browser";
    return {};
}
bool AudioLineOutput::open(const std::string&, uint32_t, std::string& error)
{
    error = "a second audio output is not available in the browser";
    return false;
}
void        AudioLineOutput::close() {}
bool        AudioLineOutput::isOpen() const { return false; }
uint32_t    AudioLineOutput::sampleRate() const { return 0; }
std::string AudioLineOutput::deviceName() const { return {}; }
std::size_t AudioLineOutput::write(const float*, std::size_t) { return 0; }
std::size_t AudioLineOutput::pending() const { return 0; }
bool        AudioLineOutput::lost() const { return false; }

#endif

} // namespace pom2
