// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#include "AdtDiskTransfer.h"

#include "AtomicFileReplace.h"
#include "ProDOSImageFile.h"
#include "SerialPort.h"
#include "Utf8Path.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <thread>
#include <vector>

namespace pom2::adt {
namespace {

using Bytes = std::vector<uint8_t>;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

constexpr uint8_t kStart = 0xc1;
constexpr uint8_t kData = 0xd3;
constexpr uint8_t kAck = 6;
constexpr uint8_t kNak = 0x15;
constexpr uint8_t kHome = 0xd8;
constexpr uint8_t kReport = 0xd9;
constexpr unsigned kBlock = 512;
constexpr unsigned kTrackCapture = 26 * kBlock;
constexpr unsigned kTracks = 35;

unsigned word(uint8_t lo, uint8_t hi) { return lo | (static_cast<unsigned>(hi) << 8); }

uint16_t crc16(const uint8_t* bytes, std::size_t count)
{
    uint16_t crc = 0;
    for (std::size_t i = 0; i < count; ++i) {
        crc ^= static_cast<uint16_t>(bytes[i] << 8);
        for (int bit = 0; bit < 8; ++bit)
            crc = static_cast<uint16_t>((crc << 1) ^ ((crc & 0x8000) ? 0x1021 : 0));
    }
    return crc;
}

bool load(const fs::path& path, std::size_t limit, Bytes& bytes)
{
    std::error_code ec;
    if (!fs::is_regular_file(path, ec)) return false;
    const auto size = fs::file_size(path, ec);
    if (ec || size == 0 || size > limit) return false;
    std::ifstream in(path, std::ios::binary);
    bytes.resize(static_cast<std::size_t>(size));
    return static_cast<bool>(in.read(reinterpret_cast<char*>(bytes.data()), bytes.size())) &&
           in.peek() == std::char_traits<char>::eof() && !in.bad();
}

struct Envelope { uint8_t command; unsigned size; };

// ADTPro wide serial framing. The S envelope measures the expanded payload,
// whereas control envelopes measure wire bytes and end in an XOR checksum.
class Link {
public:
    explicit Link(const std::atomic<bool>& stop) : stop_(stop) {}
    SerialPort serial;

    bool read(uint8_t& value, Clock::time_point deadline)
    {
        while (!stop_ && Clock::now() < deadline) {
            if (next_ < used_) { value = buffer_[next_++]; return true; }
            const int count = serial.readSome(buffer_.data(), buffer_.size(), 100);
            if (count < 0) return false;
            next_ = 0;
            used_ = static_cast<std::size_t>(count);
        }
        return false;
    }

    bool header(Envelope& out, Clock::time_point deadline)
    {
        uint8_t start, lo, hi, op, check;
        do {
            if (!read(start, deadline)) return false;
        } while (start != kStart);
        if (!read(lo, deadline) || !read(hi, deadline) || !read(op, deadline) || !read(check, deadline))
            return false;
        if ((start ^ lo ^ hi ^ op) != check) return false;
        out = {op, word(lo, hi)};
        return true;
    }

    bool payload(Envelope header, Bytes& bytes, Clock::time_point deadline)
    {
        if (header.size > 1024 || header.command == kData) return false;
        bytes.resize(header.size);
        uint8_t check = 0;
        for (uint8_t& byte : bytes) {
            if (!read(byte, deadline)) return false;
            check ^= byte;
        }
        uint8_t trailing;
        return bytes.empty() || (read(trailing, deadline) && trailing == check);
    }

    bool write(const Bytes& data) { return serial.writeAll(data.data(), data.size(), 30000, &stop_); }
    bool status(uint8_t value) { return serial.writeAll(&value, 1, 2000, &stop_); }

private:
    const std::atomic<bool>& stop_;
    std::array<uint8_t, 4096> buffer_{};
    std::size_t next_ = 0;
    std::size_t used_ = 0;
};

Bytes packet(const uint8_t* bytes, unsigned size, unsigned block)
{
    const auto lo = static_cast<uint8_t>(size);
    const auto hi = static_cast<uint8_t>(size >> 8);
    Bytes data{kStart, lo, hi, kData, static_cast<uint8_t>(kStart ^ lo ^ hi ^ kData),
               static_cast<uint8_t>(block), static_cast<uint8_t>(block >> 8)};
    data.reserve(size * 2 + 9);
    uint8_t previous = 0;
    for (unsigned base = 0; base < size; base += 256) {
        for (unsigned pos = 0; pos < 256;) {
            const uint8_t value = bytes[base + pos];
            const auto delta = static_cast<uint8_t>(value - previous);
            data.push_back(delta);
            ++pos;
            if (delta == 0) {
                while (pos < 256 && bytes[base + pos] == value) ++pos;
                data.push_back(static_cast<uint8_t>(pos));
            }
            previous = value;
        }
    }
    const auto crc = crc16(bytes, size);
    data.push_back(static_cast<uint8_t>(crc));
    data.push_back(static_cast<uint8_t>(crc >> 8));
    return data;
}

bool readPacket(Link& link, unsigned size, unsigned& block, Bytes& bytes,
                uint16_t& crc, Clock::time_point deadline)
{
    uint8_t lo, hi;
    if (!link.read(lo, deadline) || !link.read(hi, deadline)) return false;
    block = word(lo, hi);
    bytes.resize(size);
    uint8_t previous = 0;
    for (unsigned page = 0; page < size; page += 256) {
        for (unsigned pos = 0; pos < 256;) {
            uint8_t delta;
            if (!link.read(delta, deadline)) return false;
            unsigned end = pos + 1;
            if (delta == 0) {
                uint8_t next;
                if (!link.read(next, deadline)) return false;
                end = next ? next : 256;
                if (end <= pos) return false;
            }
            previous = static_cast<uint8_t>(previous + delta);
            std::fill(bytes.begin() + page + pos, bytes.begin() + page + end, previous);
            pos = end;
        }
    }
    if (!link.read(lo, deadline) || !link.read(hi, deadline)) return false;
    crc = static_cast<uint16_t>(word(lo, hi));
    return true;
}

bool readReport(Link& link, const Bytes& received, unsigned blocks)
{
    Bytes bytes;
    for (unsigned attempt = 0; attempt < 5; ++attempt) {
        Envelope header{};
        const auto deadline = Clock::now() + 90s;
        if (!link.header(header, deadline)) return false;
        if (header.command == kReport)
            return link.payload(header, bytes, deadline) && bytes.size() == 1 && bytes.front() == 0;
        // A sender which missed the final block ACK may resend it before
        // transmitting its summary. Confirm the already received bytes.
        if (header.command != kData || !header.size || header.size % kBlock != 0 ||
            header.size / kBlock > blocks) return false;
        unsigned block = 0;
        uint16_t crc = 0;
        if (!readPacket(link, header.size, block, bytes, crc, deadline)) return false;
        if (block != blocks - header.size / kBlock || crc != crc16(bytes.data(), bytes.size()) ||
            !std::equal(bytes.begin(), bytes.end(), received.end() - header.size) ||
            !link.status(kAck)) return false;
    }
    return false;
}

bool sendDisk(Link& link, const Bytes& disk, unsigned window)
{
    if (!link.status(0)) return false;
    Envelope reply{};
    Bytes ack;
    auto deadline = Clock::now() + 90s;
    if (!link.header(reply, deadline) || reply.command != 0xcb ||
        !link.payload(reply, ack, deadline) || ack != Bytes{kAck, 0, 0}) return false;
    const auto blocks = static_cast<unsigned>(disk.size() / kBlock);
    for (unsigned block = 0; block < blocks;) {
        const auto count = std::min({window, blocks - block, 127u});
        const Bytes data = packet(disk.data() + block * kBlock, count * kBlock, block);
        bool valid = false;
        for (unsigned retry = 0; retry < 5 && !valid; ++retry) {
            if (!link.write(data)) return false;
            deadline = Clock::now() + 90s;
            if (!link.header(reply, deadline) || reply.command != 0xcb ||
                !link.payload(reply, ack, deadline) || ack.size() != 3) return false;
            valid = ack[0] == kAck && word(ack[1], ack[2]) == block + count;
            if (!valid && ack[0] != kNak) return false;
        }
        if (!valid) return false;
        block += count;
    }
    // The serial client finishes downloads with the final block ACK.
    return true;
}

bool receiveBlocks(Link& link, unsigned count, Bytes& disk)
{
    Bytes decoded;
    unsigned next = 0;
    unsigned last = 0;
    unsigned failures = 0;
    const auto start = disk.size();
    disk.resize(start + count * kBlock);
    while (next < count) {
        Envelope header{};
        const auto deadline = Clock::now() + 90s;
        if (!link.header(header, deadline) || header.command != kData || !header.size ||
            header.size % kBlock != 0) return false;
        unsigned block = 0;
        uint16_t crc = 0;
        if (!readPacket(link, header.size, block, decoded, crc, deadline)) return false;
        const unsigned blocks = header.size / kBlock;
        const bool same = crc == crc16(decoded.data(), decoded.size());
        if (same && block == next && blocks <= count - next) {
            std::copy(decoded.begin(), decoded.end(), disk.begin() + start + next * kBlock);
            last = next;
            next += blocks;
            failures = 0;
            if (!link.status(kAck)) return false;
        } else if (same && block == last && block < next && blocks == next - block &&
                   std::equal(decoded.begin(), decoded.end(), disk.begin() + start + block * kBlock)) {
            if (++failures == 5 || !link.status(kAck)) return false;
        } else {
            if (++failures == 5 || !link.status(kNak)) return false;
        }
    }
    return true;
}

bool captureTracks(Link& link, Bytes& disk)
{
    disk.reserve(kTracks * kTrackCapture);
    for (unsigned track = 0; track < kTracks; ++track) {
        if (!receiveBlocks(link, kTrackCapture / kBlock, disk) || !link.status(kAck)) return false;
    }
    return true;
}

std::string leafName(const Bytes& bytes, std::size_t suffix)
{
    if (bytes.size() <= suffix || bytes[bytes.size() - suffix - 1] != 0) return {};
    std::string name;
    for (std::size_t i = 0; i < bytes.size() - suffix - 1; ++i) {
        const auto ch = static_cast<char>(bytes[i] & 0x7f);
        if (ch < ' ' || ch == '/' || ch == '\\' || ch == ':' || ch == 0x7f) return {};
        name.push_back(ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch + ('a' - 'A')) : ch);
    }
    return name;
}

} // namespace

bool transfer(const std::string& port, int baud, Mode mode, const std::string& path,
              const std::atomic<bool>& stop, std::string& error)
{
    const auto local = fsPath(path);
    const bool sending = mode == Mode::Send;
    const bool batch = mode == Mode::Batch || mode == Mode::CaptureBatch;
    const bool capture = mode == Mode::Capture || mode == Mode::CaptureBatch;
    Bytes source;
    std::error_code ec;
    const auto leaf = utf8(local.filename());
    auto extension = utf8(local.extension());
    for (char& ch : extension) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    const auto wanted = capture ? ".adtnib" : ".po";
    const bool dosOrder = extension == ".do" || extension == ".dsk";
    const bool twoImg = extension == ".2mg" || extension == ".2img";
    const bool knownImage = extension == ".po" || extension == ".hdv" || dosOrder || twoImg;
    if (batch ? !fs::is_directory(local, ec) : (sending ? !knownImage : extension != wanted)) {
        error = batch ? "Choose an existing destination directory" :
                sending ? "Expected .po, .hdv, .dsk, .do, .2mg or .2img" :
                std::string("Expected a ") + wanted + " path";
        return false;
    }
    if (!batch && !sending && fs::symlink_status(local, ec).type() != fs::file_type::not_found) {
        error = "The destination already exists or could not be checked";
        return false;
    }
    if (sending) {
        Bytes input;
        prodosfs::ImageFile container;
        if (!load(local, 40u << 20, input) ||
            (dosOrder && input.size() != 143360) ||
            !prodosfs::readImageFile(input, extension, container, source, error) ||
            (twoImg && container.kind != prodosfs::ImageFile::Kind::TwoImg) ||
            source.empty() || source.size() % kBlock != 0 || source.size() / kBlock > 65535) {
            if (error.empty()) error = "Expected a supported sector image of up to 65535 blocks";
            return false;
        }
    }

    Link link(stop);
    if (!link.serial.open(port, baud)) { error = link.serial.lastError(); return false; }
    std::printf("Waiting for the ADTPro serial client on %s\n", port.c_str());
    std::fflush(stdout);
    Envelope header{};
    Bytes request;
    unsigned completed = 0;
    bool finished = false;
    while (!stop) {
        const auto deadline = Clock::now() + 5min;
        if (!link.header(header, deadline) || !link.payload(header, request, deadline)) break;
        if (header.command == kHome) {
            finished = request.empty();
            break;
        }
        if (sending && (header.command == 0xda || header.command == 0xc7)) {
            Bytes nameBytes(leaf.begin(), leaf.end());
            nameBytes.push_back(0);
            const auto name = leafName(request, header.command == 0xda ? 0 : 1);
            const bool match = !name.empty() && name == leafName(nameBytes, 0);
            const auto blocks = match ? static_cast<unsigned>(source.size() / kBlock) : 0;
            if (header.command == 0xda) {
                if (!link.write({static_cast<uint8_t>(blocks), static_cast<uint8_t>(blocks >> 8),
                                 static_cast<uint8_t>(match ? 0 : 2)})) break;
            } else if (!match || request.back() == 0) {
                if (!link.status(2)) break;
            } else if (sendDisk(link, source, request.back())) {
                return true;
            } else break;
            continue;
        }
        if (!sending && header.command == 0xda) {
            if (!link.write({0, 0, 2})) break; // Destination name is chosen by the local operator.
            continue;
        }
        // The client uses different opcodes for a single and a batch upload.
        const uint8_t incoming = capture ? (batch ? 0xcd : 0xce) : (batch ? 0xc2 : 0xd0);
        if (sending || header.command != incoming || leafName(request, 2).empty()) {
            if (!link.status(2)) break;
            continue;
        }
        const unsigned blocks = word(request[request.size() - 2], request.back());
        if (!capture && blocks == 0) { if (!link.status(4)) break; continue; }

        fs::path dest = local;
        if (batch) {
            for (unsigned suffix = 1; suffix <= 10000; ++suffix) {
                dest = local / ("disk-" + std::to_string(suffix) + wanted);
                if (fs::symlink_status(dest, ec).type() == fs::file_type::not_found) break;
                dest.clear();
            }
        }
        if (dest.empty() || fs::symlink_status(dest, ec).type() != fs::file_type::not_found) {
            link.status(2);
            error = "The destination already exists or could not be checked";
            return false;
        }
        Bytes disk;
        if (!link.status(0) ||
            !(capture ? captureTracks(link, disk) : receiveBlocks(link, blocks, disk)) ||
            !readReport(link, disk, capture ? 0u : blocks)) break;
        if (!writeFileAtomic(dest, disk.data(), disk.size(), ec, false)) {
            error = "Could not save " + utf8(dest) + ": " + ec.message();
            return false;
        }
        std::printf("Saved %s\n", utf8(dest).c_str());
        std::fflush(stdout);
        ++completed;
        if (!batch) return true;
    }
    if (batch && completed && (stop || finished)) return true;
    error = stop ? "Transfer cancelled" : "ADTPro transfer incomplete or the Apple reported an error";
    return false;
}

bool bootstrap(const std::string& port, int baud, const std::string& path, uint16_t address,
               bool run, const std::atomic<bool>& stop, std::string& error)
{
    Bytes image;
    if (address < 0x0300 || address >= 0xc000 || !load(fsPath(path), 0xc000 - address, image)) {
        error = "Use a raw binary that fits between the chosen load address and $BFFF";
        return false;
    }
    SerialPort serial;
    if (!serial.open(port, baud)) { error = serial.lastError(); return false; }
    auto send = [&](const char* command) {
        while (*command) {
            const auto byte = static_cast<uint8_t>(*command++);
            if (stop || !serial.writeAll(&byte, 1, 1000, &stop)) return false;
            std::this_thread::sleep_for(8ms);
        }
        std::array<uint8_t, 256> echo{};
        return serial.readSome(echo.data(), echo.size(), 100) >= 0;
    };
    for (std::size_t off = 0; off < image.size(); off += 8) {
        char line[40];
        auto pos = std::snprintf(line, sizeof line, "%04X:", address + static_cast<unsigned>(off));
        for (std::size_t i = off; i < std::min(off + 8, image.size()); ++i)
            pos += std::snprintf(line + pos, sizeof line - pos, " %02X", static_cast<unsigned>(image[i]));
        line[pos++] = '\r';
        line[pos] = 0;
        if (!send(line)) { error = "Monitor upload interrupted"; return false; }
    }
    if (run) {
        char line[16];
        std::snprintf(line, sizeof line, "%04XG\r", static_cast<unsigned>(address));
        if (!send(line)) { error = "Could not send the Monitor run command"; return false; }
    }
    return true;
}

}
