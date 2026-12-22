// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.

// WavRecorder — the mixed audio bus, recorded to a WAV file (AUDIO-013).
//
// Two halves, because the bus is mixed on the REALTIME audio thread, where a
// file write (or a lock a writer could hold) is a dropout:
//
//   AudioCaptureRing  single-producer single-consumer ring, allocated once.
//                     `AudioDevice::mixSources` pushes the post-master,
//                     post-clamp interleaved stereo before inspector audio.
//                     A full ring drops frames and counts them. A rate
//                     change stops capture. Neither path blocks or allocates.
//   WavFileWriter     16-bit PCM, streamed to a temporary sibling and
//                     published under the real name only on `close()` (the
//                     header's sizes patched first), so a crash mid-take
//                     never leaves a truncated file under the user's name.
//
// The UI thread drains the ring into the writer once a frame. In the
// headless tool the device is OFFLINE and the same thread mixes and drains,
// sample counts derived from emulated cycles — so two runs of one program
// give the same file, byte for byte.

#ifndef POM2_WAV_RECORDER_H
#define POM2_WAV_RECORDER_H

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

namespace pom2 {

class WavFileWriter
{
public:
    /// The most data a RIFF header can name: its 32-bit sizes count the data
    /// plus the 36 header bytes after the RIFF size field. 4 GiB is 6 h 12 min
    /// of 48 kHz stereo.
    static constexpr uint64_t kMaxDataBytes = 0xFFFFFFFFull - 36;
    /// `maxDataBytes` below kMaxDataBytes is for tests: the limit is reached
    /// without writing gigabytes.
    explicit WavFileWriter(uint64_t maxDataBytes = kMaxDataBytes)
        : maxDataBytes_(std::min(maxDataBytes, kMaxDataBytes)) {}
    ~WavFileWriter();

    /// Start a 16-bit PCM file. On failure, set `error` and keep any active take.
    bool open(const std::filesystem::path& path, uint32_t sampleRate, int channels,
              std::string& error);
    bool isOpen() const { return file_ != nullptr; }

    /// Interleaved float frames clamped to [-1, 1] and rounded to 16 bits.
    /// NaN samples are written as silence. Once the file holds the most a
    /// header can name, the rest of the take is dropped (`reachedLimit`) and
    /// close() says so: it used to keep writing past 4 GiB, into bytes no
    /// reader plays, and report a normal save (bug hunt 2026-12-22).
    void write(const float* interleaved, std::size_t frames);

    /// Patch the header, sync, and publish under the name given to open() —
    /// or under `publishAs` when one is given (the GUI asks for the name
    /// when the take ends, as the MIDI recorder does).
    bool close(std::string& error, const std::filesystem::path& publishAs = {});
    /// Publish an automatic save under a fresh name beside the provisional file.
    /// Returns the chosen name in `path` on success.
    bool closeNew(std::string& error, std::filesystem::path& path);
    /// Drop the take: nothing appears under the target name.
    void discard();

    uint64_t framesWritten() const { return frames_; }
    bool reachedLimit() const { return full_; }
    uint32_t sampleRate() const { return rate_; }

private:
    bool closeImpl(std::string& error, const std::filesystem::path& publishAs,
                   std::filesystem::path* createdPath);

    std::FILE* file_ = nullptr;
    std::filesystem::path target_, temp_;
    uint32_t rate_ = 0;
    int      channels_ = 0;
    uint64_t frames_ = 0;
    /// After a failed write: cut the file to the whole frames it holds.
    bool keepPrefix();
    bool publishTake(std::string& error, std::filesystem::path* createdPath);
    bool     writeFailed_ = false;
    uint64_t maxDataBytes_;
    bool     full_ = false;           // the size limit was reached: see write()
    std::vector<int16_t> scratch_;
};

class AudioCaptureRing
{
public:
    /// `capacityFrames` of interleaved stereo at the WAV header's rate.
    AudioCaptureRing(std::size_t capacityFrames, uint32_t sampleRate);

    /// Audio thread. Never blocks, never allocates. Inline: AudioDevice calls
    /// it, and every binary that links AudioDevice need not link the writer.
    void push(const float* interleavedStereo, int frames, uint32_t sampleRate) noexcept;

    /// Consumer thread: everything pushed so far, into the writer.
    std::size_t drainTo(WavFileWriter& writer);

    uint64_t droppedFrames() const { return dropped_.load(std::memory_order_relaxed); }
    bool sampleRateChanged() const { return sampleRateChanged_.load(std::memory_order_relaxed); }

private:
    // Positions run over two laps so equal slots distinguish empty and full
    // without depending on the machine counter's overflow boundary.
    std::size_t distance(std::size_t head, std::size_t tail) const noexcept
    {
        return head >= tail ? head - tail : 2 * capacity_ - (tail - head);
    }

    std::size_t advance(std::size_t cursor, std::size_t frames) const noexcept
    {
        const std::size_t untilWrap = 2 * capacity_ - cursor;
        return frames < untilWrap ? cursor + frames : frames - untilWrap;
    }

    static constexpr int kChannels = 2;
    std::vector<float> buf_;
    const std::size_t capacity_;
    const uint32_t sampleRate_;
    std::atomic<std::size_t> head_{0};        // producer position
    std::atomic<std::size_t> tail_{0};        // consumer position
    std::atomic<uint64_t> dropped_{0};
    std::atomic<bool> sampleRateChanged_{false};
};

inline void AudioCaptureRing::push(const float* in, int frames, uint32_t sampleRate) noexcept
{
    if (frames <= 0 || capacity_ == 0) return;
    if (sampleRate != sampleRate_) {
        sampleRateChanged_.store(true, std::memory_order_relaxed);
        return;
    }
    if (sampleRateChanged()) return;

    const std::size_t head = head_.load(std::memory_order_relaxed);
    const std::size_t tail = tail_.load(std::memory_order_acquire);
    const std::size_t room = capacity_ - distance(head, tail);
    const std::size_t n = std::min<std::size_t>(static_cast<std::size_t>(frames), room);
    const std::size_t slot = head % capacity_;
    const std::size_t first = std::min(n, capacity_ - slot);
    std::copy_n(in, first * kChannels, buf_.data() + slot * kChannels);
    if (first < n)
        std::copy_n(in + first * kChannels, (n - first) * kChannels, buf_.data());
    head_.store(advance(head, n), std::memory_order_release);
    if (n < static_cast<std::size_t>(frames))
        dropped_.fetch_add(static_cast<uint64_t>(frames) - n, std::memory_order_relaxed);
}

} // namespace pom2

#endif // POM2_WAV_RECORDER_H
