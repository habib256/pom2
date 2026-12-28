// POM2 — GPL-3.0-or-later
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace pom2 {
/// The largest session FILE, and — since the compressed container — the
/// largest session CONTENT: a version-8 file's records inflate to at most
/// this minus the 24-byte frame, exactly what a version-7 file could hold.
inline constexpr size_t kMaxSessionBytes = 32u * 1024u * 1024u;
inline constexpr size_t kMaxSessionCardBytes = kMaxSessionBytes - 24;
/// The file format a save writes (docs/session-format.md § Wire layout):
/// version 8 is the version-7 RECORDS in a DEFLATE-compressed container
/// (2026-11-30). A build older than it refuses the file ("unsupported
/// session version"); this one reads versions 1-8.
inline constexpr uint32_t kSessionFileVersion = 8;
/// The record format inside it — `SessionArchive::version` — still 7.
inline constexpr uint32_t kSessionRecordVersion = 7;
struct SessionArchive {
    // Numbered on the wire: append, never renumber (docs/session-format.md).
    // 22-26 joined v7 on 2026-11-29: the Mouse Card (AppleWin HLE, then the
    // 68705 LLE), the Grappler+, the Grappler (1981) and the Apple Parallel
    // Interface.
    enum class Card : uint8_t { Empty, DiskII, Mockingboard, SoundII, SnesMax, Slinky, Clock, Serial, IIcMouse, ChatMauve, SmartPort, SonyMedia, HardDisk, Cffa, Transwarp, Phasor, EchoPlus, Sam, FourPlay, EchoTms, PorteParole, PassportMidi,
                                MouseAppleWin, MouseMcu, GrapplerPlus, GrapplerClassic, AppleParallel,
                                // 27-32 (2026-11-29): the cards whose rewind blob was already
                                // the whole bus state.
                                Printer, VidHD, Saturn, Videoterm, UltraTerm, EzColor,
                                // 33-41 (2026-11-29): the cards with their own CPU or
                                // their own bus traffic (SessionCardsCpu.cpp). 37 lives
                                // in slot 0, the //e auxiliary slot.
                                SoftCardZ80 = 33, SoftCardII = 34, AlsCpm = 35, Applicard = 36,
                                PremiumSoftCard = 37, Workstation = 38, Liron = 39, Dan2 = 40,
                                Ccs7710 = 41,
                                // 42-44 (2026-11-29): the cards wired to the outside
                                // world (SessionCardsNet.cpp). Explicit, so the gap
                                // cannot shift them: never let 33-41 grow into 42.
                                UthernetI = 42, UthernetII = 43, FujiNet = 44,
                                // 45 (2026-11-29): the A.L.F. Apple Music II, three
                                // SN76489s (AlfMusicCard). The MEGA Audio's four-DAC
                                // S.A.M. is kind 17 (Sam) with identity {1}.
                                Alf = 45, ScsiRevC = 46,
                                // 47-48 (2026-12-28): the two MusicSystem cards. All the
                                // state is card 1's; card 2's record is empty.
                                MusicSystem1 = 47, MusicSystem2 = 48 };
    /// The highest kind this build reads: an older reader's bound refuses
    /// anything past its own ("invalid session card record").
    static constexpr Card kLastCard = Card::MusicSystem2;
    /// A kind this build can decode. 0-41 are contiguous since the 33-41
    /// joined; keep any future gap out of reach of a card decoder.
    static constexpr bool knownKind(uint8_t kind)
    {
        return kind <= uint8_t(Card::Ccs7710) ||
               (kind >= uint8_t(Card::UthernetI) && kind <= uint8_t(kLastCard));
    }
    struct Slot {
        Card kind = Card::Empty;
        std::vector<uint8_t> identity, state;
    };
    /// The RECORD format (1-7): what the slots and the core may hold. A
    /// file of version 8 decodes to 7 — its records are version 7's.
    uint32_t version = kSessionRecordVersion, machineId = 0;
    std::vector<uint8_t> configuration, core, cassette;
    std::array<Slot, 8> slots;
};
/// How the records are framed in the file. `Compressed` (every save) writes
/// a version-7 archive as a version-8 file; an archive of an older record
/// version is always written in its own, uncompressed layout. `Stored` writes
/// a version-7 archive the way every POM2 before the compressed container
/// did — TEST-ONLY, kept for the tests that prove those files still load. It
/// writes the records it is given: a file as a released POM2 wrote it also
/// needs its Disk II records in their released form, both copies of a
/// writable surface (`DiskIICard::appendSessionState(…, false)`).
enum class SessionContainer { Compressed, Stored };
// Encoding, compression and checksum verification run outside the machine
// state lock (SessionFiles.cpp, InputRecording.cpp): they never touch it.
bool encodeSessionArchive(const SessionArchive& session, std::vector<uint8_t>& out,
                          std::string& error,
                          SessionContainer container = SessionContainer::Compressed);
bool decodeSessionArchive(const std::vector<uint8_t>& bytes, SessionArchive& out,
                          std::string& error);
}
