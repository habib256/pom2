// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
#include "AudioCaptureDevice.h"

#include "SampleRing.h"

#include <atomic>
#include <chrono>
#include <cstring>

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

struct AudioCaptureDevice::Impl {
    ma_context  context{};
    ma_device   device{};
    bool        haveContext = false;
    bool        haveDevice = false;
    uint32_t    rate = 0;
    std::string name;
    std::unique_ptr<SampleRing> ring;
    std::atomic<uint64_t> captured{0}, dropped{0};
    std::atomic<bool>     nonZero{false};
    std::atomic<bool>     stopped{false};      // the backend said so
    std::atomic<bool>     closing{false};
    std::atomic<int64_t>  lastCallbackMs{0};

    static void onData(ma_device* device, void*, const void* input, ma_uint32 frames)
    {
        auto* self = static_cast<Impl*>(device->pUserData);
        if (!self || !input || !self->ring) return;
        const float* in = static_cast<const float*>(input);
        if (!self->nonZero.load(std::memory_order_relaxed)) {
            for (ma_uint32 i = 0; i < frames; ++i)
                if (in[i] != 0.0f) { self->nonZero.store(true, std::memory_order_relaxed); break; }
        }
        const std::size_t taken = self->ring->write(in, frames);
        if (taken < frames) self->dropped.fetch_add(frames - taken, std::memory_order_relaxed);
        self->captured.fetch_add(frames, std::memory_order_relaxed);
        self->lastCallbackMs.store(nowMs(), std::memory_order_relaxed);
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

AudioCaptureDevice::AudioCaptureDevice() : impl_(std::make_unique<Impl>()) {}

AudioCaptureDevice::~AudioCaptureDevice() { close(); }

std::vector<AudioEndpoint> AudioCaptureDevice::listInputs(std::string* error)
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
        for (ma_uint32 i = 0; i < captureCount; ++i)
            out.push_back({capture[i].name, capture[i].isDefault != 0});
    } else if (error) {
        *error = "the audio inputs could not be listed";
    }
    ma_context_uninit(&context);
    return out;
}

bool AudioCaptureDevice::open(const std::string& name, uint32_t rate, std::string& error)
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
    std::string chosen = name;
    if (!name.empty()) {
        ma_device_info* playback = nullptr;
        ma_device_info* capture = nullptr;
        ma_uint32 playbackCount = 0, captureCount = 0;
        if (ma_context_get_devices(&d.context, &playback, &playbackCount, &capture, &captureCount) == MA_SUCCESS) {
            for (ma_uint32 i = 0; i < captureCount; ++i)
                if (name == capture[i].name) { id = capture[i].id; haveId = true; break; }
        }
        if (!haveId) {
            error = "no audio input called \"" + name + "\"";
            close();
            return false;
        }
    }

    ma_device_config config = ma_device_config_init(ma_device_type_capture);
    config.capture.pDeviceID = haveId ? &id : nullptr;
    config.capture.format = ma_format_f32;
    config.capture.channels = 1;
    config.sampleRate = rate;                 // 0: the device's own
    config.dataCallback = &Impl::onData;
    config.notificationCallback = &Impl::onNotification;
    config.pUserData = &d;
    d.captured.store(0);
    d.dropped.store(0);
    d.nonZero.store(false);
    d.stopped.store(false);
    d.closing.store(false);
    if (ma_device_init(&d.context, &config, &d.device) != MA_SUCCESS) {
        error = chosen.empty() ? "the default audio input could not be opened (is there one?)"
                               : "the audio input \"" + chosen + "\" could not be opened";
        close();
        return false;
    }
    d.haveDevice = true;
    d.rate = d.device.sampleRate;
    // Sized at the device's real rate, as AudioLineOutput does: the device
    // is stopped until ma_device_start (miniaudio.h, "After initializing the
    // device it will be in a stopped state"), so no callback has run yet —
    // and one that did would find no ring and return (onData). Sized for
    // 192 kHz before the rate was known, it held 16 s at 48 kHz, not 4.
    d.ring = std::make_unique<SampleRing>(static_cast<std::size_t>(kRingSeconds * d.rate));
    d.name = d.device.capture.name;
    d.lastCallbackMs.store(nowMs());
    if (ma_device_start(&d.device) != MA_SUCCESS) {
        error = "the audio input \"" + d.name + "\" could not be started";
        close();
        return false;
    }
    return true;
}

void AudioCaptureDevice::close()
{
    Impl& d = *impl_;
    d.closing.store(true);
    if (d.haveDevice) ma_device_uninit(&d.device);    // joins the audio thread
    d.haveDevice = false;
    if (d.haveContext) ma_context_uninit(&d.context);
    d.haveContext = false;
    d.ring.reset();
    d.rate = 0;
}

bool        AudioCaptureDevice::isOpen() const { return impl_->haveDevice; }
uint32_t    AudioCaptureDevice::sampleRate() const { return impl_->rate; }
std::string AudioCaptureDevice::deviceName() const { return impl_->name; }

std::size_t AudioCaptureDevice::read(float* out, std::size_t max)
{
    return impl_->haveDevice && impl_->ring ? impl_->ring->read(out, max) : 0;
}

bool AudioCaptureDevice::lost() const
{
    const Impl& d = *impl_;
    if (!d.haveDevice) return false;
    if (d.stopped.load(std::memory_order_relaxed)) return true;
    return nowMs() - d.lastCallbackMs.load(std::memory_order_relaxed) >
           static_cast<int64_t>(kStallSeconds * 1000.0);
}

bool AudioCaptureDevice::onlyDigitalSilence() const
{
    const Impl& d = *impl_;
    return d.haveDevice && d.rate != 0 && !d.nonZero.load(std::memory_order_relaxed) &&
           static_cast<double>(d.captured.load(std::memory_order_relaxed)) >= kSilenceSeconds * d.rate;
}

uint64_t AudioCaptureDevice::framesCaptured() const { return impl_->captured.load(std::memory_order_relaxed); }
uint64_t AudioCaptureDevice::framesDropped() const { return impl_->dropped.load(std::memory_order_relaxed); }

#else  // the browser: no capture

struct AudioCaptureDevice::Impl {};
AudioCaptureDevice::AudioCaptureDevice() : impl_(std::make_unique<Impl>()) {}
AudioCaptureDevice::~AudioCaptureDevice() = default;
std::vector<AudioEndpoint> AudioCaptureDevice::listInputs(std::string* error)
{
    if (error) *error = "not available in the browser";
    return {};
}
bool AudioCaptureDevice::open(const std::string&, uint32_t, std::string& error)
{
    error = "audio capture is not available in the browser";
    return false;
}
void        AudioCaptureDevice::close() {}
bool        AudioCaptureDevice::isOpen() const { return false; }
uint32_t    AudioCaptureDevice::sampleRate() const { return 0; }
std::string AudioCaptureDevice::deviceName() const { return {}; }
std::size_t AudioCaptureDevice::read(float*, std::size_t) { return 0; }
bool        AudioCaptureDevice::lost() const { return false; }
bool        AudioCaptureDevice::onlyDigitalSilence() const { return false; }
uint64_t    AudioCaptureDevice::framesCaptured() const { return 0; }
uint64_t    AudioCaptureDevice::framesDropped() const { return 0; }

#endif

} // namespace pom2
