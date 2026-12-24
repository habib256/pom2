// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
#include "TestTempPath.h"
#include "adtpro/VsDriveProtocol.h"
#include "Block512Backing.h"
#include "MediaAutosave.h"   // noteOwnMediaWrite: an HDV-shaped commit of POM2's own

#include <array>
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

uint8_t xorBytes(const uint8_t* data, size_t count)
{
    uint8_t value = 0;
    for (size_t i = 0; i < count; ++i) value ^= data[i];
    return value;
}

std::array<uint8_t, 5> request(uint8_t command, uint16_t block)
{
    std::array<uint8_t, 5> bytes{0xC5, command,
        static_cast<uint8_t>(block), static_cast<uint8_t>(block >> 8), 0};
    bytes[4] = xorBytes(bytes.data(), 4);
    return bytes;
}

void feed(pom2::VsDriveProtocol& host, const std::vector<uint8_t>& bytes,
          std::vector<uint8_t>& reply)
{
    host.feed(bytes.data(), bytes.size(), reply);
}

} // namespace

int main()
{
    namespace fs = std::filesystem;
    const auto path1 = pom2test::tempDir() / "pom2-vsdrive-protocol-1.po";
    const auto path2 = pom2test::tempDir() / "pom2-vsdrive-protocol-2.po";
    {
        std::array<uint8_t, 1024> disk1{};
        std::array<uint8_t, 512> disk2{};
        for (size_t i = 0; i < 512; ++i) {
            disk1[512 + i] = static_cast<uint8_t>(i ^ 0xA5);
            disk2[i] = static_cast<uint8_t>(i ^ 0x5A);
        }
        std::ofstream(path1, std::ios::binary).write(
            reinterpret_cast<const char*>(disk1.data()), disk1.size());
        std::ofstream(path2, std::ios::binary).write(
            reinterpret_cast<const char*>(disk2.data()), disk2.size());
    }

    pom2::VsDriveProtocol host;
    std::string error;
    assert(host.open({path1.string(), path2.string()}, error));
    std::vector<uint8_t> reply;

    // A2FileCmd's driver transmits the envelope byte by byte. No answer
    // should appear before the fifth byte, and noise before $C5 is ignored.
    const auto read1 = request(3, 1);
    const uint8_t noise[] = {0, 0xFF, read1[0], read1[1]};
    host.feed(noise, sizeof(noise), reply);
    assert(reply.empty());
    host.feed(read1.data() + 2, 3, reply);
    assert(reply.size() == 9 + 512 + 1);
    for (size_t i = 0; i < 4; ++i) assert(reply[i] == read1[i]);
    assert(reply[8] == xorBytes(reply.data(), 8));
    for (size_t i = 0; i < 512; ++i)
        assert(reply[9 + i] == static_cast<uint8_t>(i ^ 0xA5));
    assert(reply.back() == xorBytes(reply.data() + 9, 512));

    // $01: ADTPro's original read — drive 1, no timestamp. A 4-byte echo,
    // its checksum, then the block and its checksum (CommsThread.java). It
    // used to be refused, and a client using it hung.
    reply.clear();
    const auto read01 = request(1, 1);
    host.feed(read01.data(), read01.size(), reply);
    assert(reply.size() == 4 + 1 + 512 + 1);
    for (size_t i = 0; i < 4; ++i) assert(reply[i] == read01[i]);
    assert(reply[4] == xorBytes(reply.data(), 4));
    assert(reply[5] == static_cast<uint8_t>(0 ^ 0xA5));
    assert(reply.back() == xorBytes(reply.data() + 5, 512));

    // Drive 2 has its own image. A missing block is signaled by a bad
    // header checksum and no payload, exactly as the guest driver expects.
    reply.clear();
    const auto read2 = request(5, 0);
    host.feed(read2.data(), read2.size(), reply);
    assert(reply.size() == 522);
    assert(reply[9] == 0x5A);
    reply.clear();
    const auto missing = request(5, 1);
    host.feed(missing.data(), missing.size(), reply);
    assert(reply.size() == 9);
    assert(reply[8] != xorBytes(reply.data(), 8));

    // A write is one 5-byte envelope plus 512 data bytes and their XOR.
    // Check the reply and then read from the actual image to prove persistence.
    const auto write1 = request(2, 0);
    std::vector<uint8_t> write(write1.begin(), write1.end());
    for (size_t i = 0; i < 512; ++i)
        write.push_back(static_cast<uint8_t>(i * 7));
    write.push_back(xorBytes(write.data() + 5, 512));
    reply.clear();
    const uint64_t epochBefore = pom2::mediaWriteEpoch().load();
    host.feed(write.data(), 100, reply);
    assert(reply.empty());
    host.feed(write.data() + 100, write.size() - 100, reply);
    assert(reply.size() == 5);
    for (size_t i = 0; i < 4; ++i) assert(reply[i] == write[i]);
    assert(reply[4] == write.back());
    std::array<uint8_t, 512> persisted{};
    std::ifstream(path1, std::ios::binary).read(
        reinterpret_cast<char*>(persisted.data()), persisted.size());
    for (size_t i = 0; i < 512; ++i)
        assert(persisted[i] == static_cast<uint8_t>(i * 7));
    // The block landed in the host file: a rewind may not cross it.
    assert(pom2::mediaWriteEpoch().load() != epochBefore);
    // …a rewind of the Apple II that wrote it. A REAL Apple II's writes (the
    // ADTPro Server on a serial port) are no effect POM2's rewind can cross,
    // and they cleared the emulated machine's history at every block (bug
    // hunt 2026-12-09).
    host.setNotesMachineWrites(false);
    reply.clear();
    const uint64_t epochReal = pom2::mediaWriteEpoch().load();
    feed(host, write, reply);
    assert(reply.size() == 5 && reply[4] == write.back());
    assert(pom2::mediaWriteEpoch().load() == epochReal);
    host.setNotesMachineWrites(true);

    // Corrupt write checksum: the reply must fail and the image stay intact.
    write.back() ^= 0x80;
    reply.clear();
    const uint64_t epochRejected = pom2::mediaWriteEpoch().load();
    feed(host, write, reply);
    assert(reply.size() == 5 && reply[4] != xorBytes(write.data() + 5, 512));
    assert(pom2::mediaWriteEpoch().load() == epochRejected);   // nothing written
    std::ifstream(path1, std::ios::binary).read(
        reinterpret_cast<char*>(persisted.data()), persisted.size());
    for (size_t i = 0; i < 512; ++i)
        assert(persisted[i] == static_cast<uint8_t>(i * 7));

    // One bit of the data flipped on the line, the checksum intact and odd: the
    // refusal must not equal the CLIENT's checksum, which is how vsdrivemain.asm
    // WRITEBLK recognises a written block. Its xor + 1 did, for bit 0.
    for (int bit = 0; bit < 8; ++bit)
        for (uint8_t odd : { uint8_t{0}, uint8_t{1} }) {
            auto hit = write;
            hit[5] = static_cast<uint8_t>(hit[5] ^ odd);
            hit.back() = xorBytes(hit.data() + 5, 512);
            hit[100] ^= static_cast<uint8_t>(1u << bit);
            reply.clear();
            feed(host, hit, reply);
            assert(reply.size() == 5 && reply[4] != hit.back());
            assert(reply[4] != xorBytes(hit.data() + 5, 512));
            assert(pom2::mediaWriteEpoch().load() == epochRejected);
        }

    // Reject a corrupt envelope and recover for the next valid request.
    reply.clear();
    auto bad = read1;
    bad[4] ^= 1;
    host.feed(bad.data(), bad.size(), reply);
    assert(reply.empty());
    host.feed(read1.data(), read1.size(), reply);
    assert(reply.size() == 522);

    const auto readFile = [](const fs::path& p) {
        std::vector<uint8_t> bytes(static_cast<size_t>(fs::file_size(p)));
        std::ifstream(p, std::ios::binary).read(
            reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        return bytes;
    };
    const auto writeBlock0 = [&](uint8_t seed) {
        auto w = write;                       // block 0, drive 1
        for (size_t i = 0; i < 512; ++i) w[5 + i] = static_cast<uint8_t>(i * 3 + seed);
        w.back() = xorBytes(w.data() + 5, 512);
        reply.clear();
        feed(host, w, reply);
        return reply.size() == 5 && reply[4] == w.back();   // accepted
    };

    // Another mount of the same image (an HDV card's autosave) commits by
    // ATOMIC REPLACE and records what it wrote in the shared `own` stamp
    // (Block512Backing: noteOwnMediaWrite). That file is POM2's own: VSDrive
    // follows the path, not the unlinked old inode where every block was lost.
    {
        const auto tmp = path1.string() + ".replace";
        fs::copy_file(path1, tmp, fs::copy_options::overwrite_existing);
        fs::rename(tmp, path1);
        const auto mine = readFile(path1);
        pom2::noteOwnMediaWrite(path1.string(), mine.data(), mine.size());
        assert(writeBlock0(1));
        const auto back = readFile(path1);
        for (size_t i = 0; i < 512; ++i)
            assert(back[i] == static_cast<uint8_t>(i * 3 + 1) && "the write went to the replaced file");
    }

    // A second VsDriveProtocol on the same image writes in place through the
    // protocol's own commit path: still POM2's file, the first stays writable.
    {
        pom2::VsDriveProtocol other;
        assert(other.open({path1.string(), ""}, error));
        auto w = write;
        w[2] = 1; w[4] = xorBytes(w.data(), 4);   // block 1
        for (size_t i = 0; i < 512; ++i) w[5 + i] = static_cast<uint8_t>(0x40 + i);
        w.back() = xorBytes(w.data() + 5, 512);
        std::vector<uint8_t> otherReply;
        other.feed(w.data(), w.size(), otherReply);
        assert(otherReply.size() == 5 && otherReply[4] == w.back());
        assert(writeBlock0(2) && "a file POM2 itself wrote is recognised");
        assert(!host.foreignFile(0));
    }

    // Another program's file, put over `p` with a date an hour back (a
    // backup restored, a sync client's older version): never the time this
    // process recorded for its own last write, on any file system's clock.
    const auto putStranger = [](const fs::path& p, const std::vector<uint8_t>& bytes) {
        const auto tmp = fs::path(p.string() + ".stranger");
        std::ofstream(tmp, std::ios::binary).write(
            reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        fs::last_write_time(tmp, fs::file_time_type::clock::now() - std::chrono::hours(1));
        fs::rename(tmp, p);
    };
    const auto blockOf = [](const std::vector<uint8_t>& bytes, size_t block) {
        return std::vector<uint8_t>(bytes.begin() + static_cast<std::ptrdiff_t>(block * 512),
                                    bytes.begin() + static_cast<std::ptrdiff_t>(block * 512 + 512));
    };
    const auto pattern = [](uint8_t seed, uint8_t step) {
        std::vector<uint8_t> b(512);
        for (size_t i = 0; i < 512; ++i) b[i] = static_cast<uint8_t>(i * step + seed);
        return b;
    };
    const auto guestCopies = [&]() {
        std::vector<fs::path> out;
        const std::string stem = path1.stem().string() + ".guest-";
        for (const auto& e : fs::directory_iterator(path1.parent_path()))
            if (e.path().filename().string().rfind(stem, 0) == 0) out.push_back(e.path());
        return out;
    };
    for (const auto& old : guestCopies()) fs::remove(old);   // a crashed earlier run's

    // A file ANOTHER PROGRAM replaced while writes the guest had been told
    // were done still waited to be committed — the emulated Super Serial
    // Card's queue (AdtMachineTransport.cpp: the engine's worker), modelled here by a sink that only
    // queues. CLAUDE.md, "a commit never replaces a file it does not
    // recognise": the stranger's file stays byte-identical. And the guest's
    // data is not lost: the commit that finds the stranger DIVERTS the drive
    // — its whole volume as the memory copy holds it, every answered write
    // included, goes to `<name>.guest-<timestamp><ext>` beside the image, and
    // the queue and every later write follow it there. Until 2026-12-04 the
    // drive refused writes from then on and the queued blocks were dropped.
    {
        host.close();
        assert(host.open({path1.string(), path2.string()}, error));
        struct Queued { std::size_t drive; uint32_t block; std::vector<uint8_t> data; };
        std::vector<Queued> queue;
        host.setWriteSink([&](std::size_t d, uint32_t b, const uint8_t* data) {
            queue.push_back({d, b, std::vector<uint8_t>(data, data + 512)});
            return true;
        });
        const auto commitQueue = [&]() {
            for (const auto& q : queue) assert(host.commitBlock(q.drive, q.block, q.data.data()));
            queue.clear();
        };
        // Two writes answered "written", neither in the file yet.
        assert(writeBlock0(7) && "answered at once: the block is in the memory copy");
        auto w1 = write;
        w1[2] = 1; w1[3] = 0; w1[4] = xorBytes(w1.data(), 4);   // block 1
        for (size_t i = 0; i < 512; ++i) w1[5 + i] = static_cast<uint8_t>(0x60 + i);
        w1.back() = xorBytes(w1.data() + 5, 512);
        reply.clear();
        feed(host, w1, reply);
        assert(reply.size() == 5 && reply[4] == w1.back());
        assert(queue.size() == 2);

        auto stranger = readFile(path1);
        for (auto& b : stranger) b = static_cast<uint8_t>(b ^ 0x5A);
        putStranger(path1, stranger);
        commitQueue();   // the writer thread's turn
        assert(host.foreignFile(0));
        assert(readFile(path1) == stranger && "(a) the stranger's file is byte-identical");
        const std::string copy = host.divertedTo(0);
        assert(!copy.empty() && fs::exists(pom2::fsPath(copy)));
        assert(guestCopies().size() == 1 && fs::path(copy).extension() == ".po");
        assert(host.servedPath(0) == copy && "the settings remember the guest's volume");
        assert(host.paths()[0] == path1.string());
        auto saved = readFile(copy);
        assert(saved.size() == 1024);
        assert(blockOf(saved, 0) == pattern(7, 3) && "(b) the copy holds every answered write");
        assert(blockOf(saved, 1) == std::vector<uint8_t>(w1.begin() + 5, w1.begin() + 517));

        // Later writes go to the copy; the stranger's file is never touched.
        assert(writeBlock0(8));
        commitQueue();
        assert(blockOf(readFile(copy), 0) == pattern(8, 3));
        assert(readFile(path1) == stranger);
        reply.clear();
        const auto read0 = request(3, 0);
        host.feed(read0.data(), read0.size(), reply);
        assert(reply.size() == 522 && reply[9] == 8 && "reads go on from the memory copy");

        // The copy is a file like any other: rewritten by another program
        // (here with another size), it is left as it is too, and the volume
        // goes whole to a fresh copy.
        const std::vector<uint8_t> junk(3 * 512, 0xEE);
        putStranger(copy, junk);
        assert(writeBlock0(9));
        commitQueue();
        assert(readFile(copy) == junk && "the rewritten copy is left alone");
        const std::string second = host.divertedTo(0);
        assert(!second.empty() && second != copy && guestCopies().size() == 2);
        saved = readFile(second);
        assert(saved.size() == 1024 && blockOf(saved, 0) == pattern(9, 3) &&
               blockOf(saved, 1) == std::vector<uint8_t>(w1.begin() + 5, w1.begin() + 517));

        // The last copy (MediaRescue.h), for a transport stopping with writes
        // still failing: the memory copy, whole, beside the file it serves.
        assert(host.rescueUnsaved(0, "test"));
        assert(guestCopies().size() == 3 && readFile(path1) == stranger);
        host.setWriteSink({});
        for (const auto& c : guestCopies()) {
            if (fs::equivalent(c, copy)) continue;
            assert(readFile(c).size() == 1024 && blockOf(readFile(c), 0) == pattern(9, 3));
        }
        host.close();
        assert(host.divertedTo(0).empty() && !host.foreignFile(0));
        for (const auto& c : guestCopies()) fs::remove(c);
    }

    // A replacement of ANOTHER size is another volume, and the range the
    // client sees is the memory copy's (bug hunt 2026-12-04). Following it
    // used to re-read the size from the new file while the copy kept the
    // old one: a read past the copy's end sent heap bytes to the client and
    // a write past it overran the heap. Both are refused now. With no sink
    // (no production caller since 2026-12-08: both servers run AdtEngine,
    // which sets one) the commit runs before
    // the answer, and diverts the same way.
    {
        host.close();
        assert(host.open({path1.string(), path2.string()}, error));
        const auto opened = readFile(path1);
        const auto tmp = path1.string() + ".larger";
        std::vector<uint8_t> larger(8 * 512, 0xEE);
        std::ofstream(tmp, std::ios::binary).write(
            reinterpret_cast<const char*>(larger.data()), static_cast<std::streamsize>(larger.size()));
        fs::rename(tmp, path1);
        // Past the end first: refused by the range, before any commit has
        // looked at the file.
        reply.clear();
        const auto pastRead = request(3, 5);
        host.feed(pastRead.data(), pastRead.size(), reply);
        assert(reply.size() == 9 && reply[8] != xorBytes(reply.data(), 8) &&
               "a block past the opened image is not served");
        auto pastWrite = write;
        pastWrite[2] = 5; pastWrite[3] = 0;
        pastWrite[4] = xorBytes(pastWrite.data(), 4);
        pastWrite.back() = xorBytes(pastWrite.data() + 5, 512);
        reply.clear();
        feed(host, pastWrite, reply);
        assert(reply.size() == 5 && reply[4] != pastWrite.back() &&
               "a block past the opened image is not written");
        assert(!host.foreignFile(0));
        reply.clear();
        const auto back0 = request(3, 0);
        host.feed(back0.data(), back0.size(), reply);
        assert(reply.size() == 522 && reply[9] == opened[0]);
        assert(writeBlock0(9) && "the file of another size is a stranger's: the write is diverted");
        assert(host.foreignFile(0));
        assert(readFile(path1) == larger && "the file of another size was left alone");
        const std::string copy = host.divertedTo(0);
        assert(!copy.empty() && guestCopies().size() == 1);
        auto saved = readFile(copy);
        assert(saved.size() == opened.size() && blockOf(saved, 0) == pattern(9, 3) &&
               blockOf(saved, 1) == blockOf(opened, 1));
        host.close();
        for (const auto& c : guestCopies()) fs::remove(c);
    }

    host.close();
    assert(host.open({path1.string(), ""}, {true, false}, error));
    assert(host.readOnly()[0]);
    write.back() ^= 0x80; // restore valid payload checksum
    reply.clear();
    feed(host, write, reply);
    assert(reply.size() == 5 && reply[4] != xorBytes(write.data() + 5, 512));
    host.close();
    assert(!host.open({path1.string(), path1.string() + ".missing"}, error));
    assert(!error.empty());
    fs::remove(path1);
    fs::remove(path2);
}
