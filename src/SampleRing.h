// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// SampleRing — a lock-free ring of mono float samples between ONE producer
// thread and ONE consumer thread, one of which is an audio callback: no
// lock, no allocation, no system call on either side (the rule WavRecorder.h's
// AudioCaptureRing follows for the stereo mix; this one is mono and has a
// reader of its own). Used by AudioCaptureDevice (callback writes) and
// AudioLineOutput (callback reads).

#ifndef POM2_SAMPLE_RING_H
#define POM2_SAMPLE_RING_H

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <vector>

namespace pom2 {

class SampleRing
{
public:
    explicit SampleRing(std::size_t capacity) : buf_(capacity + 1, 0.0f) {}

    std::size_t capacity() const { return buf_.size() - 1; }

    /// Producer: as many of `count` as fit; returns how many were taken.
    std::size_t write(const float* in, std::size_t count) noexcept
    {
        const std::size_t size = buf_.size();
        const std::size_t head = head_.load(std::memory_order_relaxed);
        const std::size_t tail = tail_.load(std::memory_order_acquire);
        const std::size_t room = (tail + size - head - 1) % size;
        const std::size_t n = std::min(count, room);
        const std::size_t first = std::min(n, size - head);
        std::copy_n(in, first, buf_.data() + head);
        std::copy_n(in + first, n - first, buf_.data());
        head_.store((head + n) % size, std::memory_order_release);
        return n;
    }

    /// Consumer: up to `max` samples; returns how many were read.
    std::size_t read(float* out, std::size_t max) noexcept
    {
        const std::size_t size = buf_.size();
        const std::size_t tail = tail_.load(std::memory_order_relaxed);
        const std::size_t head = head_.load(std::memory_order_acquire);
        const std::size_t have = (head + size - tail) % size;
        const std::size_t n = std::min(max, have);
        const std::size_t first = std::min(n, size - tail);
        std::copy_n(buf_.data() + tail, first, out);
        std::copy_n(buf_.data(), n - first, out + first);
        tail_.store((tail + n) % size, std::memory_order_release);
        return n;
    }

    /// Samples waiting (either side; a moment's truth).
    std::size_t available() const noexcept
    {
        const std::size_t size = buf_.size();
        return (head_.load(std::memory_order_acquire) + size - tail_.load(std::memory_order_acquire)) % size;
    }

private:
    std::vector<float>       buf_;
    std::atomic<std::size_t> head_{0};   // next write
    std::atomic<std::size_t> tail_{0};   // next read
};

} // namespace pom2

#endif // POM2_SAMPLE_RING_H
