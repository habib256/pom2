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

// WavRecorder — see the header.

#include "WavRecorder.h"

#include "AtomicFileReplace.h"
#include "Utf8Path.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace pom2 {

namespace {

void le16(uint8_t* p, uint16_t v) { p[0] = static_cast<uint8_t>(v); p[1] = static_cast<uint8_t>(v >> 8); }
void le32(uint8_t* p, uint32_t v) { for (int i = 0; i < 4; ++i) p[i] = static_cast<uint8_t>(v >> (8 * i)); }

// [B] Microsoft WAVEFORMATEX, nBlockAlign and nAvgBytesPerSec: PCM uses
// channels × bytes per sample per frame, and rate × frame size per second.
void buildHeader(uint8_t h[44], uint32_t rate, int channels, uint64_t frames)
{
    const uint32_t blockAlign = static_cast<uint32_t>(channels) * 2;
    const uint64_t data64 = frames * blockAlign;
    // Past 4 GB the RIFF sizes cannot say it: clamp to the largest WHOLE
    // number of frames that fits, so a reader never splits a sample. The
    // writer stops there too (WavFileWriter::write), so this is a guard.
    const uint64_t cap = WavFileWriter::kMaxDataBytes / blockAlign * blockAlign;
    const uint32_t data = static_cast<uint32_t>(data64 > cap ? cap : data64);
    std::copy_n("RIFF", 4, h);       le32(h + 4, 36 + data);
    std::copy_n("WAVE", 4, h + 8);
    std::copy_n("fmt ", 4, h + 12);  le32(h + 16, 16);
    le16(h + 20, 1);                 le16(h + 22, static_cast<uint16_t>(channels));
    le32(h + 24, rate);              le32(h + 28, rate * blockAlign);
    le16(h + 32, static_cast<uint16_t>(blockAlign));
    le16(h + 34, 16);
    std::copy_n("data", 4, h + 36);  le32(h + 40, data);
}

} // namespace

WavFileWriter::~WavFileWriter() { discard(); }

bool WavFileWriter::open(const std::filesystem::path& path, uint32_t sampleRate,
                         int channels, std::string& error)
{
    if (channels <= 0 || channels > UINT16_MAX / 2 || sampleRate == 0 ||
        sampleRate > UINT32_MAX / (2u * channels)) {
        error = "invalid PCM sample rate or channel count";
        return false;
    }
    auto target = path;
    auto temp = tempSiblingPath(target);
    std::error_code ec;
    if (!prepareTempPath(temp, ec)) { error = "cannot prepare " + pom2::utf8(temp) + ": " + ec.message(); return false; }
    auto* file = pom2::fopenUtf8(pom2::utf8(temp), "wb");
    if (!file) { error = "cannot create " + pom2::utf8(temp); return false; }
    uint8_t h[44];
    buildHeader(h, sampleRate, channels, 0);
    if (std::fwrite(h, 1, sizeof h, file) != sizeof h || std::fflush(file) != 0) {
        std::fclose(file);
        std::filesystem::remove(temp, ec);
        error = "cannot write WAV header: " + pom2::utf8(temp);
        return false;
    }
    discard();
    target_ = std::move(target);
    temp_ = std::move(temp);
    file_ = file;
    rate_ = sampleRate;
    channels_ = channels;
    frames_ = 0;
    writeFailed_ = false;
    full_ = false;
    error.clear();
    return true;
}

void WavFileWriter::write(const float* interleaved, std::size_t frames)
{
    if (!file_ || frames == 0 || writeFailed_ || full_) return;   // the take ends here
    // No more than the header can name: past it the bytes would be on disk
    // and unplayable, and the save would look normal.
    const uint64_t capFrames = maxDataBytes_ / (2u * static_cast<uint64_t>(channels_));
    if (frames_ + frames > capFrames) {
        full_ = true;
        frames = static_cast<std::size_t>(capFrames - std::min(frames_, capFrames));
        if (frames == 0) return;
    }
    const std::size_t n = frames * static_cast<std::size_t>(channels_);
    scratch_.resize(n);
    uint8_t* out = reinterpret_cast<uint8_t*>(scratch_.data());
    for (std::size_t i = 0; i < n; ++i) {
        const float sample = interleaved[i];
        const float v = std::isnan(sample) ? 0.0f : std::clamp(sample, -1.0f, 1.0f);
        const int s = static_cast<int>(std::lround(v * 32767.0f));
        le16(out + i * 2, static_cast<uint16_t>(static_cast<int16_t>(s)));   // little-endian on any host
    }
    const std::size_t got = std::fwrite(out, 1, n * 2, file_);
    if (got != n * 2) writeFailed_ = true;
    frames_ += got / (2 * static_cast<std::size_t>(channels_));
}

bool WavFileWriter::close(std::string& error, const std::filesystem::path& publishAs)
{
    return closeImpl(error, publishAs, nullptr);
}

bool WavFileWriter::closeNew(std::string& error, std::filesystem::path& path)
{
    return closeImpl(error, path, &path);
}

bool WavFileWriter::closeImpl(std::string& error, const std::filesystem::path& publishAs,
                             std::filesystem::path* createdPath)
{
    if (!publishAs.empty()) target_ = publishAs;
    if (!file_) { error = "no recording in progress"; return false; }
    uint8_t h[44];
    buildHeader(h, rate_, channels_, frames_);
    bool ok = !writeFailed_ && std::fseek(file_, 0, SEEK_SET) == 0
              && std::fwrite(h, 1, sizeof h, file_) == sizeof h;
    ok = (std::fclose(file_) == 0) && ok;
    file_ = nullptr;
    std::error_code ec;
    if (!ok) {
        // The disk filled: what reached it is still the start of the take.
        if (!keepPrefix()) {
            error = "write failed: " + pom2::utf8(temp_);
            std::filesystem::remove(temp_, ec);
            return false;
        }
        std::string why;
        ok = publishTake(why, createdPath);
        error = "the disk is full: only the first " +
                std::to_string(frames_ / std::max<uint64_t>(1, rate_)) + " s were recorded" +
                (ok ? ", saved as " + pom2::utf8(target_) : "; " + why);
        return false;
    }
    if (!publishTake(error, createdPath)) return false;
    if (full_) {
        error = "the WAV size limit (4 GiB) was reached: only the first " +
                std::to_string(frames_ / std::max<uint64_t>(1, rate_)) +
                " s were recorded, saved as " + pom2::utf8(target_);
        return false;
    }
    return true;
}

bool WavFileWriter::keepPrefix()
{
    std::error_code ec;
    const auto size = std::filesystem::file_size(temp_, ec);
    const uint64_t perFrame = 2u * static_cast<uint64_t>(channels_);
    if (ec || size < 44 + perFrame) return false;
    frames_ = std::min<uint64_t>(frames_, (size - 44) / perFrame);
    std::filesystem::resize_file(temp_, 44 + frames_ * perFrame, ec);
    if (ec) return false;
    uint8_t h[44];
    buildHeader(h, rate_, channels_, frames_);
    FILE* f = pom2::fopenUtf8(pom2::utf8(temp_), "r+b");   // over bytes it already has
    if (!f) return false;
    const bool wrote = std::fwrite(h, 1, sizeof h, f) == sizeof h;
    return std::fclose(f) == 0 && wrote;
}

bool WavFileWriter::publishTake(std::string& error, std::filesystem::path* createdPath)
{
    std::error_code ec;
    const auto publish = [&](const std::filesystem::path& from, std::error_code& publishError) {
        return createdPath ? publishNewFileAtomic(from, target_, publishError)
                           : replaceFileAtomic(from, target_, publishError);
    };
    const auto requested = target_;
    for (uint64_t suffix = 2;; ++suffix) {
        if (publish(temp_, ec)) {
            if (createdPath) *createdPath = target_;
            return true;
        }
        if (!createdPath || ec != std::errc::file_exists) break;
        target_ = requested.parent_path() / pom2::fsPath(
            pom2::utf8(requested.stem()) + "-" + std::to_string(suffix) + pom2::utf8(requested.extension()));
    }
    // The take streams beside the PROVISIONAL name; the one asked for at the
    // end may be on another volume (an external disk, a tmpfs), where a
    // rename fails (EXDEV) — and deleting the temp then lost the whole take
    // (bug hunt 2026-11-19). Copy it next to the target and publish that;
    // if even this fails, KEEP the take and say where it is.
    const std::string renameError = ec.message();
    const std::filesystem::path besideTarget = tempSiblingPath(target_);
    std::error_code cec;
    if (prepareTempPath(besideTarget, cec) &&
        std::filesystem::copy_file(temp_, besideTarget, std::filesystem::copy_options::overwrite_existing, cec) &&
        publish(besideTarget, cec)) {
        std::filesystem::remove(temp_, cec);
        if (createdPath) *createdPath = target_;
        return true;
    }
    std::filesystem::remove(besideTarget, cec);
    // Keep a real .wav name beside the temp: *.pom2tmp is swept at a later
    // launch. Publishing must refuse an existing name atomically, including
    // one created by another instance. The old exists()/rename() pair raced,
    // and its 1000-name cap overwrote an earlier take on POSIX.
    std::filesystem::path keep;
    for (uint64_t n = 1;; ++n) {
        keep = temp_.parent_path() / pom2::fsPath(pom2::utf8(target_.stem()) +
            (n == 1 ? std::string(".kept.wav") : ".kept-" + std::to_string(n) + ".wav"));
        if (publishNewFileAtomic(temp_, keep, cec)) break;
        if (cec == std::errc::file_exists) continue;
        // A filesystem without exclusive rename or hard links can still
        // copy into a new file. Keep the original until the copy is durable.
        if (std::filesystem::copy_file(temp_, keep, std::filesystem::copy_options::none, cec)) {
            if (syncFileContents(keep, cec)) {
                syncParentDirectory(keep);
                std::error_code ignored;
                std::filesystem::remove(temp_, ignored);
            }
            break;
        }
        if (cec != std::errc::file_exists) break;
    }
    error = "cannot publish " + pom2::utf8(target_) + " (" + renameError +
            "); the recording is kept as " + pom2::utf8(cec ? temp_ : keep);
    return false;
}

void WavFileWriter::discard()
{
    if (!file_) return;
    std::fclose(file_);
    file_ = nullptr;
    std::error_code ec;
    std::filesystem::remove(temp_, ec);
}

AudioCaptureRing::AudioCaptureRing(std::size_t capacityFrames, uint32_t sampleRate)
    : capacity_(capacityFrames), sampleRate_(sampleRate)
{
    if (capacityFrames > buf_.max_size() / kChannels)
        throw std::length_error("audio capture ring capacity");
    buf_.resize(capacityFrames * kChannels);
}

std::size_t AudioCaptureRing::drainTo(WavFileWriter& writer)
{
    const std::size_t tail = tail_.load(std::memory_order_relaxed);
    const std::size_t head = head_.load(std::memory_order_acquire);
    const std::size_t available = distance(head, tail);
    if (available == 0) return 0;
    const std::size_t slot = tail % capacity_;
    const std::size_t first = std::min(available, capacity_ - slot);
    writer.write(buf_.data() + slot * kChannels, first);
    if (first < available) writer.write(buf_.data(), available - first);
    tail_.store(advance(tail, available), std::memory_order_release);
    return available;
}

} // namespace pom2
