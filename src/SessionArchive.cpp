// POM2 — GPL-3.0-or-later
#include "SessionArchive.h"
#include "SessionIO.h"
#include "ZlibStream.h"

#include <array>
#include <cstring>
#include <string>
#include <utility>

namespace pom2 {
namespace {
uint32_t crc32(const uint8_t* data, size_t n)
{
    static const auto table = [] {
        std::array<uint32_t, 256> values{};
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t v = i;
            for (int bit = 0; bit < 8; ++bit) v = (v >> 1) ^ ((v & 1) ? 0xEDB88320u : 0);
            values[i] = v;
        }
        return values;
    }();
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; ++i) crc = table[(crc ^ data[i]) & 255] ^ (crc >> 8);
    return crc ^ 0xFFFFFFFFu;
}
// The 24-byte frame around every version: magic, version, machine, payload
// length, then the CRC32 of everything before it.
std::vector<uint8_t> frame(uint32_t version, uint32_t machineId, const std::vector<uint8_t>& payload)
{
    std::vector<uint8_t> bytes{'P','O','M','2','S','E','S','S'};
    bytes.reserve(payload.size() + 24);
    byteio::putU32(bytes, version);
    byteio::putU32(bytes, machineId);
    byteio::putU32(bytes, uint32_t(payload.size()));
    // Include the header in the checksum as well as the payload.
    bytes.insert(bytes.end(), payload.begin(), payload.end());
    byteio::putU32(bytes, crc32(bytes.data(), bytes.size()));
    return bytes;
}

// Version 8's payload: encoding byte 1 (a zlib stream, RFC 1950/1951), the
// records' length once inflated, then the stream.
constexpr uint8_t kZlibEncoding = 1;
constexpr size_t kCompressedHeader = 5;

// The records of `version` (1-7), as every version up to 7 stores them
// straight after the frame, and as a version-8 payload inflates to.
bool parseRecords(const uint8_t* data, size_t size, SessionArchive& staged, std::string& error)
{
    sessionio::Reader r(data, size);
    const size_t cardLimit = staged.version == 1 ? 1024u * 1024u : kMaxSessionCardBytes;
    if (!r.blob(staged.configuration, 64) || !r.blob(staged.core, 17u * 1024u * 1024u)) {
        error = "invalid session core/configuration length"; return false;
    }
    if (staged.version >= 7 && !r.blob(staged.cassette, 9u << 20)) {
        error = "invalid session cassette length"; return false;
    }
    for (auto& slot : staged.slots) {
        slot.kind = SessionArchive::Card(r.u8());
        if (uint8_t(slot.kind) > uint8_t(staged.version >= 7 ? SessionArchive::kLastCard :
                      staged.version >= 6 ? SessionArchive::Card::HardDisk :
                      staged.version >= 4 ? SessionArchive::Card::SonyMedia :
                      staged.version >= 3 ? SessionArchive::Card::Clock
                                                             : SessionArchive::Card::SnesMax) ||
            !SessionArchive::knownKind(uint8_t(slot.kind)) ||
            !r.blob(slot.identity, 16384) || !r.blob(slot.state, cardLimit) ||
            (slot.kind == SessionArchive::Card::Empty &&
             (!slot.identity.empty() || !slot.state.empty()))) {
            error = "invalid session card record"; return false;
        }
    }
    if (!r.done()) { error = "trailing or truncated session data"; return false; }
    return true;
}
}
bool encodeSessionArchive(const SessionArchive& session, std::vector<uint8_t>& out,
                          std::string& error, SessionContainer container)
{
    if ((session.version < 1 || session.version > kSessionRecordVersion) || !session.machineId ||
        session.core.size() > 17u * 1024u * 1024u ||
        session.configuration.size() > 64 || session.cassette.size() > (9u << 20) ||
        (session.version < 7 && !session.cassette.empty())) {
        error = "invalid session machine/core/configuration"; return false;
    }
    const size_t cardLimit = session.version == 1 ? 1024u * 1024u : kMaxSessionCardBytes;
    // Bound the total before allocating/copying the payload, even for
    // callers that construct an archive directly rather than decoding one.
    size_t total = 8 + session.configuration.size() + session.core.size() +
                   (session.version >= 7 ? 4 + session.cassette.size() : 0);
    for (const auto& slot : session.slots) {
        const size_t room = kMaxSessionBytes - 24;
        if (slot.identity.size() > 16384 || slot.state.size() > cardLimit ||
            total > room || 9 + slot.identity.size() + slot.state.size() > room - total) {
            error = "session exceeds card or archive size limit"; return false;
        }
        total += 9 + slot.identity.size() + slot.state.size();
    }
    std::vector<uint8_t> payload;
    payload.reserve(total);
    sessionio::blob(payload, session.configuration);
    sessionio::blob(payload, session.core);
    if (session.version >= 7) sessionio::blob(payload, session.cassette);
    for (const auto& slot : session.slots) {
        if (slot.identity.size() > 16384 || slot.state.size() > cardLimit ||
            uint8_t(slot.kind) > uint8_t(session.version >= 7 ? SessionArchive::kLastCard :
                      session.version >= 6 ? SessionArchive::Card::HardDisk :
                      session.version >= 4 ? SessionArchive::Card::SonyMedia :
                      session.version >= 3 ? SessionArchive::Card::Clock
                                                              : SessionArchive::Card::SnesMax) ||
            !SessionArchive::knownKind(uint8_t(slot.kind)) ||
            (slot.kind == SessionArchive::Card::Empty &&
             (!slot.identity.empty() || !slot.state.empty()))) {
            error = "invalid session card record"; return false;
        }
        payload.push_back(uint8_t(slot.kind));
        sessionio::blob(payload, slot.identity);
        sessionio::blob(payload, slot.state);
    }
    if (payload.size() > kMaxSessionBytes - 24) {
        error = "session exceeds 32 MiB"; return false;
    }
    if (session.version < kSessionRecordVersion || container == SessionContainer::Stored) {
        out = frame(session.version, session.machineId, payload);
        return true;
    }
    // Version 8: the same records, compressed. The limit stays the one on
    // the CONTENT (above), so a file holds exactly what version 7 could; and
    // incompressible content at that limit, a little longer once framed, is
    // refused rather than written larger than any reader accepts.
    std::vector<uint8_t> stream;
    if (!zlibstream::compress(payload.data(), payload.size(), stream)) {
        error = "session compression failed"; return false;
    }
    std::vector<uint8_t> body;
    body.reserve(kCompressedHeader + stream.size());
    body.push_back(kZlibEncoding);
    byteio::putU32(body, uint32_t(payload.size()));
    body.insert(body.end(), stream.begin(), stream.end());
    if (body.size() > kMaxSessionBytes - 24) {
        error = "session exceeds 32 MiB"; return false;
    }
    out = frame(kSessionFileVersion, session.machineId, body);
    return true;
}

bool decodeSessionArchive(const std::vector<uint8_t>& bytes, SessionArchive& out,
                          std::string& error)
{
    if (bytes.size() < 24 || bytes.size() > kMaxSessionBytes ||
        std::memcmp(bytes.data(), "POM2SESS", 8)) {
        error = "not a supported POM2 session"; return false;
    }
    sessionio::Reader r(bytes.data(), bytes.size());
    r.pos = 8;
    SessionArchive staged;
    const uint32_t fileVersion = r.u32();
    if (fileVersion > kSessionFileVersion) {
        error = "unsupported session version " + std::to_string(fileVersion) +
                " (saved by a newer POM2)";
        return false;
    }
    if (fileVersion < 1) { error = "unsupported session version"; return false; }
    staged.machineId = r.u32();
    const uint32_t payload = r.u32();
    if (!staged.machineId || payload != bytes.size() - 24) {
        error = "invalid session header/length"; return false;
    }
    sessionio::Reader checksum(bytes.data() + bytes.size() - 4, 4);
    if (crc32(bytes.data(), bytes.size() - 4) != checksum.u32()) {
        error = "session checksum mismatch"; return false;
    }
    const uint8_t* body = bytes.data() + 20;
    if (fileVersion <= kSessionRecordVersion) {
        staged.version = fileVersion;
        if (!parseRecords(body, payload, staged, error)) return false;
        out = std::move(staged);
        return true;
    }
    // Version 8. Every bound is checked BEFORE the allocation the inflater
    // makes, and that allocation is the bound: a file a user is handed cannot
    // ask for more than a version-7 file could hold, and the inflater refuses
    // a stream that runs past it, ends short of it, or fails its Adler-32.
    staged.version = kSessionRecordVersion;
    if (payload < kCompressedHeader) { error = "invalid compressed session payload"; return false; }
    sessionio::Reader head(body, kCompressedHeader);
    if (head.u8() != kZlibEncoding) { error = "unknown session payload encoding"; return false; }
    const uint32_t inflated = head.u32();
    if (inflated > kMaxSessionBytes - 24) {
        error = "session content exceeds 32 MiB"; return false;
    }
    std::vector<uint8_t> records;
    std::string why;
    if (!zlibstream::decompress(body + kCompressedHeader, payload - kCompressedHeader, inflated,
                                records, why)) {
        error = "corrupt compressed session: " + why; return false;
    }
    if (!parseRecords(records.data(), records.size(), staged, error)) return false;
    out = std::move(staged);
    return true;
}
}
