// SPDX-License-Identifier: GPL-3.0-or-later
#include "UniDiskProcessor.h"
#include "ResourcePaths.h"
#include "TestTempPath.h"
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>

// A host data packet for unit 1, independent of the drive ROM's receiver.
static uint8_t send(pom2::UniDiskProcessor& drive, uint8_t code,
                    const std::vector<uint8_t>& data)
{
    const size_t odd = data.size() % 7;
    std::vector<uint8_t> frame{0xc3, 0x81, 0x80, 0x82, 0x80, 0x80,
                               uint8_t(0x80 | odd), uint8_t(0x80 | (data.size()/7))};
    uint8_t sum = 0;
    for (size_t i = 1; i < frame.size(); ++i) sum ^= frame[i];
    for (size_t i = 0; i < data.size();) {
        const size_t length = !i && odd ? odd : 7;
        uint8_t high = 0x80;
        for (size_t k = 0; k < length; ++k)
            if (data[i+k] & 0x80) high |= uint8_t(0x40 >> k);
        frame.push_back(high);
        for (size_t k = 0; k < length; ++k) {
            sum ^= data[i];
            frame.push_back(data[i++] | 0x80);
        }
    }
    frame.insert(frame.end(), {uint8_t(sum | 0xaa), uint8_t((sum >> 1) | 0xaa), 0xc8});
    drive.setBusInputs(true, true, true);
    return drive.control(code, data.size(), frame, 1, UINT32_MAX);
}

int main()
{
    if (!std::getenv("POM2_UNIDISK_ROM") && pom2::findResource("roms/unidisk.bin").empty())
        return 77;
    pom2::Disk35Image image;
    pom2::UniDiskProcessor drive(image);
    if (!drive.start()) return 1;
    // DA = $0350, INC $0500 / CLC / ADC $0500 / INX / DEY / SEC / RTS.
    // The accumulator depends on the argument and on mutable drive RAM.
    const std::vector<uint8_t> program{0xee,0x00,0x05,0x18,0x6d,0x00,0x05,0xe8,0x88,0x38,0x60};
    if (send(drive, 6, {0, 5}) || send(drive, 7, {0}) ||
        send(drive, 6, {0x50, 3}) || send(drive, 7, program)) return 1;
    auto execute = [](pom2::UniDiskProcessor& proc, uint8_t expected) {
        if (send(proc, 5, {10, 5, 9, 0x20, 0x50, 3})) return false;
        uint8_t status[8]{};
        proc.status(status);
        return status[4] == expected && status[5] == 6 && status[6] == 8 && (status[7] & 1);
    };
    if (!execute(drive, 11)) return 1;
    std::vector<uint8_t> saved;
    drive.appendState(saved);
    if (!execute(drive, 12) || !execute(drive, 13)) return 1;
    pom2::UniDiskProcessor restored(image);
    if (!restored.restoreState(saved.data(), saved.size(), nullptr) || !execute(restored, 12))
        return 1;
    // Reject a packet crossing the end of physical RAM. It must leave the
    // earlier routine intact and callable.
    if (send(restored, 6, {0xff, 7}) || send(restored, 7, {1, 2}) != 0x21 ||
        !execute(restored, 13)) return 1;
    // A routine that strobes the mechanism's EJECT asks the bay's owner: the
    // private mechanism never takes the medium out, nor writes a file.
    {
        std::vector<uint8_t> blank(819200);
        std::string path = pom2test::tempPath("unidisk-eject.po");
        { std::ofstream f(path, std::ios::binary); f.write(reinterpret_cast<const char*>(blank.data()), 819200); }
        pom2::Disk35Image disk;
        if (!disk.loadFile(path)) return 1;
        pom2::UniDiskProcessor ejecting(disk);
        int asked = 0;
        ejecting.setEjectHandler([&] { ++asked; });
        if (!ejecting.start() || send(ejecting, 6, {0x50, 3}) ||
            send(ejecting, 7, {0xad,1,10, 0xad,3,10, 0xad,5,10, 0xad,6,10,
                               0xad,7,10, 0xad,6,10, 0x60})) return 1;
        send(ejecting, 5, {0, 0, 0, 0x20, 0x50, 3});
        if (!asked || !disk.isLoaded()) { std::puts("EJECT bypassed the bay"); return 1; }
        std::remove(path.c_str());
    }
    std::puts("UniDisk: arguments, carry, drive RAM and resumed execution verified");
}
