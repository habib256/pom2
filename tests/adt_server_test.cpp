// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.

// AdtServer: the VSDrive block protocol served on a host serial port, for a
// REAL Apple II (docs/adt_server_plan.md, step 1). A pseudo-terminal stands
// in for the cable: the test is the Apple, on the master side.
//
//   1. a block read comes back, with its two checksums;
//   2. a block write lands in the image FILE;
//   3. a read-only volume refuses the write and keeps its bytes;
//   4. a request cut short is dropped after a second, and the next request
//      is answered instead of being swallowed as its tail.
//
// What this does NOT prove: anything about a real cable, a baud rate or an
// adapter's handshake lines (the plan's § 4 checklist).

#include "AdtServer.h"
#include "SerialPort.h"

#include <cstdio>
#include <cstdint>
#include <string>
#include <vector>

#if !POM2_HAS_SERIAL || defined(_WIN32)

int main()
{
    std::puts("SKIP: serial pty harness is POSIX-only");
    return 77;   // ctest SKIP_RETURN_CODE
}

#else

#include <algorithm>
#include <atomic>
#include <chrono>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <poll.h>
#include <stdlib.h>
#include <thread>
#include <unistd.h>

namespace {

int failures = 0;
void expect(bool ok, const char* what)
{
    std::printf("%s %s\n", ok ? "[ OK ]" : "FAIL: ", what);
    if (!ok) ++failures;
}

uint8_t xorOf(const uint8_t* p, size_t n) { uint8_t s = 0; for (size_t i = 0; i < n; ++i) s ^= p[i]; return s; }

/// Read exactly `n` bytes from the master, or fewer on a 3 s timeout.
std::vector<uint8_t> readN(int fd, size_t n)
{
    std::vector<uint8_t> out;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (out.size() < n && std::chrono::steady_clock::now() < deadline) {
        pollfd p{fd, POLLIN, 0};
        if (::poll(&p, 1, 100) <= 0) continue;
        uint8_t buf[1024];
        const ssize_t got = ::read(fd, buf, std::min(sizeof buf, n - out.size()));
        if (got > 0) out.insert(out.end(), buf, buf + got);
    }
    return out;
}

void sendAll(int fd, const std::vector<uint8_t>& bytes)
{
    size_t done = 0;
    while (done < bytes.size()) {
        const ssize_t w = ::write(fd, bytes.data() + done, bytes.size() - done);
        if (w > 0) done += static_cast<size_t>(w);
    }
}

std::vector<uint8_t> request(uint8_t cmd, uint16_t block)
{
    std::vector<uint8_t> r = {0xC5, cmd, static_cast<uint8_t>(block), static_cast<uint8_t>(block >> 8)};
    r.push_back(xorOf(r.data(), 4));
    return r;
}

std::filesystem::path makeVolume(const char* name, uint8_t seed)
{
    const auto p = std::filesystem::temp_directory_path() / name;
    std::vector<uint8_t> v(16 * 512);
    for (size_t i = 0; i < v.size(); ++i) v[i] = static_cast<uint8_t>(seed + i / 512 + i);
    std::ofstream(p, std::ios::binary).write(reinterpret_cast<const char*>(v.data()),
                                              static_cast<std::streamsize>(v.size()));
    return p;
}

std::vector<uint8_t> fileBlock(const std::filesystem::path& p, int block)
{
    std::vector<uint8_t> b(512);
    std::ifstream f(p, std::ios::binary);
    f.seekg(block * 512);
    f.read(reinterpret_cast<char*>(b.data()), 512);
    return b;
}

} // namespace

int main()
{
    const int master = ::posix_openpt(O_RDWR | O_NOCTTY);
    if (master < 0 || ::grantpt(master) != 0 || ::unlockpt(master) != 0) {
        std::puts("SKIP: no pseudo-terminal available");
        return 77;
    }
    const std::string slave = ::ptsname(master);

    const std::string tag = std::to_string(static_cast<long>(::getpid()));   // two runs at once
    const auto vol1 = makeVolume(("pom2_adt_" + tag + "_1.po").c_str(), 0x10);
    const auto vol2 = makeVolume(("pom2_adt_" + tag + "_2.po").c_str(), 0x80);

    pom2::AdtServer server;
    pom2::AdtServer::Config config;
    config.port = slave;
    config.volumes = {vol1.string(), vol2.string()};
    config.readOnly = {false, true};            // drive 2 is read-only
    std::atomic<bool> stop{false};
    std::string error;
    bool served = false;
    // The port is opened on the server's thread, and opening it discards
    // what was already written to it: wait for "serving" before the first
    // request, as a person waits for the window to say so.
    std::atomic<bool> up{false};
    std::thread host([&] {
        served = server.serve(config, stop, error, [&](const std::string&) { up.store(true); });
    });
    for (int i = 0; i < 300 && !up.load(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    expect(up.load(), "the server opens the port");

    // 1. Read block 3 of drive 1 (command 3): 4 echo + 4 date + XOR, then
    //    512 bytes + XOR.
    sendAll(master, request(3, 3));
    auto reply = readN(master, 9 + 513);
    const auto want = fileBlock(vol1, 3);
    expect(reply.size() == 522, "a block read answers 522 bytes");
    if (reply.size() == 522) {
        expect(reply[0] == 0xC5 && reply[1] == 3 && reply[2] == 3 && reply[3] == 0,
               "...echoing the request");
        expect(reply[8] == xorOf(reply.data(), 8), "...with the header's checksum");
        expect(std::equal(want.begin(), want.end(), reply.begin() + 9), "...the block's bytes");
        expect(reply[521] == xorOf(reply.data() + 9, 512), "...and the data's checksum");
    }

    // 2. Write block 5 of drive 1 (command 2): lands in the FILE.
    std::vector<uint8_t> data(512);
    for (size_t i = 0; i < 512; ++i) data[i] = static_cast<uint8_t>(0xA5 ^ i);
    auto w = request(2, 5);
    w.insert(w.end(), data.begin(), data.end());
    w.push_back(xorOf(data.data(), 512));
    sendAll(master, w);
    reply = readN(master, 5);
    expect(reply.size() == 5 && reply[4] == xorOf(data.data(), 512), "a block write is acknowledged");
    expect(fileBlock(vol1, 5) == data, "...and is in the image file");

    // 3. The same write to drive 2 (command 4), read-only: refused (the
    //    checksum is off by one), the file untouched.
    const auto before = fileBlock(vol2, 5);
    w = request(4, 5);
    w.insert(w.end(), data.begin(), data.end());
    w.push_back(xorOf(data.data(), 512));
    sendAll(master, w);
    reply = readN(master, 5);
    expect(reply.size() == 5 && reply[4] == static_cast<uint8_t>(xorOf(data.data(), 512) + 1),
           "a write to a read-only volume is refused");
    expect(fileBlock(vol2, 5) == before, "...and the volume keeps its bytes");

    // 4. A write request cut after 100 bytes, then silence: dropped, and the
    //    NEXT request is answered — not swallowed as the rest of that block.
    w = request(2, 7);
    w.insert(w.end(), data.begin(), data.begin() + 95);
    sendAll(master, w);
    // Until the server SAYS it dropped it (a sleep of a fixed length raced the
    // server on a loaded machine).
    for (int i = 0; i < 600 && server.counters().dropped.load() == 0; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    sendAll(master, request(5, 2));              // read drive 2, block 2
    reply = readN(master, 522);
    const auto want2 = fileBlock(vol2, 2);
    expect(reply.size() == 522 && std::equal(want2.begin(), want2.end(), reply.begin() + 9),
           "after a request cut short, the next one is answered");
    expect(server.counters().dropped.load() == 1, "...and the cut one was counted as dropped");

    stop.store(true);
    host.join();
    expect(served, ("the server stops cleanly (" + error + ")").c_str());
    expect(server.counters().requests.load() == 4, "four requests were answered");

    ::close(master);
    std::error_code ec;
    std::filesystem::remove(vol1, ec);
    std::filesystem::remove(vol2, ec);
    if (failures) { std::printf("FAILED: %d\n", failures); return 1; }
    std::puts("PASS: adt_server");
    return 0;
}

#endif
