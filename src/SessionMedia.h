// POM2 — GPL-3.0-or-later
// SessionMedia — a session's disks and the host's files.
//
// A session embeds every disk it carries and never reopens a file: the same
// .pom2session gives the same machine, on any computer. Two things reach out
// to the host anyway, both only when asked:
//
//   * a drive SWAP after a load — `--session-load s --mount s6d1:demo.dsk`,
//     POST /program/load's "mount" — the image put in the restored drive the
//     way a user changes a floppy (mountSessionDrive);
//   * reopening the source files — `--session-reopen-disks` — for which a
//     session RECORDS, per drive, the path of the file it was using when it
//     was saved (the HOSTPATH section, below). Recording is the default of
//     the saves a person makes (File ▸ Save session, --session-save, HTTP
//     /session/save) and can be refused at each; checkpoints, input
//     recordings and tests record nothing.
//
// ── The HOSTPATH record ─────────────────────────────────────────────────
// A section of the session's CORE snapshot, named "HOSTPATH": every reader
// of a snapshot skips a section it does not know (SnapshotIO), so a POM2
// older than the record loads such a session and ignores it — the disks are
// embedded, nothing is lost. Layout, little-endian:
//
//     u8  version (1)
//     u8  count (1..kMaxSessionHostPaths)
//     count × { u8 slot (0-7), u8 drive, u16 length, length bytes UTF-8 }
//
// slot 1-7 + drive 0-13: a slot card's drive or bay (0-based). slot 0 +
// drive 0-2: the //c-class on-board Sony mechanisms (internal, external 1,
// external 2). Strict: a wrong version, a duplicate drive, a path that is
// empty, longer than kMaxSessionHostPathBytes, not UTF-8 or carrying a
// control byte (NUL included), or a byte past the last entry, and the
// record is MALFORMED — the session is refused, and no byte of it ever
// reaches a file call.
#pragma once
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

class EmulationController;
class Memory;

namespace pom2 {

struct SessionHostPath {
    int slot  = 0;          ///< 1-7, or 0 for the //c-class on-board Sony drives
    int drive = 0;          ///< 0-based
    std::string path;       ///< UTF-8, absolute on the computer that saved it
};

inline constexpr char        kSessionHostPathSection[] = "HOSTPATH";
inline constexpr std::size_t kMaxSessionHostPathBytes  = 4096;
inline constexpr std::size_t kMaxSessionHostPaths      = 128;

/// Optional sections of a session's CORE snapshot (HOSTPATH here, DEBUGGER in
/// SessionDebugger.h): framed by SnapshotWriter itself, so every snapshot
/// reader walks — and an older one skips — exactly these bytes.
void appendSessionCoreSection(std::vector<uint8_t>& core, const char* name,
                              const std::vector<uint8_t>& payload);
/// The payload of section `name`, `found` false when absent. False with
/// `error` when it appears twice or exceeds `maxBytes`.
bool findSessionCoreSection(const std::vector<uint8_t>& core, const char* name,
                            std::size_t maxBytes, std::vector<uint8_t>& payload,
                            bool& found, std::string& error);

/// How a recorded host path reads on THIS computer, from its text alone —
/// no file call: a Windows path ("C:\\x", "C:/x") on a Mac is foreign, a
/// POSIX one ("/home/x") on Windows is foreign.
///
/// Network: a path that names ANOTHER MACHINE, on any host — a UNC path
/// ("\\\\server\\share\\…", "//server/share/…"), a Win32 device or
/// long-path prefix ("\\\\?\\…", "\\\\.\\…", which reach UNC through
/// "\\\\?\\UNC\\"), and the automounter's "/net/<host>/…" (macOS, and Linux
/// autofs's -hosts map; a Mac also spells it on its data volume,
/// "/System/Volumes/Data/net/<host>/…"). A session file is data anyone
/// can hand over: on Windows merely probing "\\\\attacker\\x" opens an SMB
/// connection that carries the user's NTLM credentials, and "/net/attacker/x" makes the
/// automounter dial out. So such a path is never followed — no file call is
/// made on it, the caller only reports it skipped.
enum class HostPathShape { Native, Foreign, Relative, Network };
HostPathShape hostPathShape(const std::string& utf8, bool hostIsWindows);
/// hostPathShape for this build's host.
HostPathShape hostPathShapeHere(const std::string& utf8);
/// Why a RECORDED path is not followed here: "is a network path; it was not
/// opened", "is not a path on this computer" (foreign or relative — a save
/// records absolute paths), "is missing" (a folder on its way is not there,
/// POSIX), or empty for a native one. The one wording for disks and
/// debugger files alike. Judged from the text, then by the walk of
/// physicallyReachesAutomount, whose calls mount nothing.
std::string unfollowedHostPathReason(const std::string& utf8);
/// The text half of unfollowedHostPathReason, with no file call. For a
/// caller whose own path fence walks the path (the AI control server): the
/// fence answers in the same words whether a path outside it exists, links
/// anywhere or not, and a walk run before it would tell them apart.
std::string unfollowedHostPathTextReason(const std::string& utf8);
/// True when the absolute POSIX path `utf8`, walked the way the kernel walks
/// it, may reach the automounter although its text does not:
/// "/var/run/../net/host/x" where /var/run is a link to /run, or
/// "/proc/self/root/net/host/x". A lexical test cannot see a symlink, so the
/// walk goes from directory descriptors (fstatat, readlinkat, openat with
/// O_NOFOLLOW — none of which mounts anything), ".." is taken from the
/// directory itself, and the walk stops BEFORE the first lookup under /net
/// by name, or in an autofs mount whose map takes any host, however the path
/// got there (macOS: the map fstatfs names; Linux: the one
/// /proc/self/mountinfo names for the directory's device — a -hosts map
/// mounted at /nfs, or /net bind-mounted elsewhere, is caught). Linux: a
/// procfs link with an absolute target (/proc/<pid>/root, …) is not followed
/// and counts as a component that cannot be looked up. Also true when a
/// component before the last cannot be
/// looked up that way: the kernel may read that text otherwise (macOS
/// "/.nofollow/…"), and a plain path missing a folder opens nothing anyway.
/// A missing LAST component is fine (a file about to be made). `inside`: a
/// canonical directory already on /net (a working directory on a share) —
/// its ancestors and the paths under it are the user's own choice. On
/// Windows the same walk for a drive path ("C:\\…"), from the text Win32
/// normalisation makes of it (GetFullPathNameW) and with literal ("\\\\?\\")
/// lookups: a symbolic link or a junction is read, never followed, and true
/// as soon as one names a share ("\\\\host\\share", stored as "\\??\\UNC\\…")
/// or cannot be read; `inside` there spares a link on the way to the working
/// directory, or one to the share a canonical `inside` ("\\\\nas\\dev\\…")
/// already sits on. Always false for a relative path.
bool physicallyReachesAutomount(const std::string& utf8,
                                const std::filesystem::path& inside = {});
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
/// What the Linux walk of physicallyReachesAutomount learns from one line of
/// /proc/self/mountinfo: AnyHost for a mount where looking a name up mounts
/// whatever that name says — an INDIRECT autofs mount whose map is the
/// built-in "-hosts" or a program (automountMapTakesAnyName), or the FUSE
/// automounters smbnetfs and afuse; Proc for procfs, whose absolute links
/// are not followed; Other for the rest, a map of home folders included.
/// The walk refuses a lookup in a directory on an AnyHost mount, matched by
/// its st_dev ("major:minor"), whatever the directory is called. False for
/// a line that is not one.
enum class LinuxMountKind { Other, Proc, AnyHost };
bool readMountinfoLine(const std::string& line, unsigned long& devMajor,
                       unsigned long& devMinor, LinuxMountKind& kind);
/// The map an indirect autofs mount names (its mountinfo source): true when
/// a lookup there may mount any host — "-hosts", a program map (by path,
/// or by bare name in /etc/autofs or /etc), a map file that cannot be read,
/// or a bare name no map directory holds while nsswitch.conf names files
/// only (this process's /etc is not the automounter's). False for a file
/// of entries and a directory-service map.
bool automountMapTakesAnyName(const std::string& source);
#endif
/// What a path fence hands back for `given` once it approved its canonical
/// form `canonical` (weakly_canonical of its absolute form). Usually
/// `canonical`. But a mapped drive letter (Z: on \\nas\dev) canonicalises to
/// its UNC form, which every later screen reads as a share: a disk mounted
/// through the fence was recorded as "\\nas\dev\…" and refused at the next
/// session load, and a debugger file the same. So when `canonical` reads as
/// a share while the caller's own absolute spelling does not, and that
/// spelling resolves to the very same place, the spelling is returned.
std::string approvedHostPathSpelling(const std::string& given,
                                     const std::filesystem::path& canonical);
/// True when `utf8`, resolved LEXICALLY against `base` (an absolute
/// directory, the working directory), lands on another machine that `base`
/// is not already inside: "../../../net/host/x" from a local folder. The
/// text alone says Relative there, and the first stat of a canonicalisation
/// would already dial out. No file call.
bool reachesNetworkFrom(const std::string& utf8, const std::filesystem::path& base);

/// "s6d1", or "the //c+ internal 3.5\" drive" / "external 3.5\" drive N".
std::string sessionDriveName(int slot, int drive);

/// True for a non-empty, valid UTF-8 string of at most
/// kMaxSessionHostPathBytes with no control byte.
bool validSessionHostPathText(const std::string& text);
/// True when `text` is well-formed UTF-8 (no overlong form, no surrogate,
/// nothing past U+10FFFF), whatever its length. A path text must pass it
/// before pom2::fsPath: on Windows its stray bytes would name another file
/// than the text checked.
bool wellFormedUtf8(const std::string& text);

/// The drives that hold a FILE now (not a session's detached copy, not a
/// synthesised host-folder volume), with that file's path as the drive knows
/// it. Caller holds `stateMutex`: `memory` is the StateAccess's.
void collectSessionHostPaths(EmulationController& controller, Memory& memory,
                             std::vector<SessionHostPath>& out);

/// With NO lock: make each path absolute (UTF-8), drop the ones that are not
/// valid text (named in `dropped`) and, silently, the ones that are not a
/// regular file (a session's own copy, a host-folder label, a file gone),
/// and append the
/// HOSTPATH section to a finished session core. Nothing appended when none
/// remains.
void appendSessionHostPaths(std::vector<uint8_t>& core,
                            std::vector<SessionHostPath> paths,
                            std::vector<std::string>* dropped = nullptr);

/// The record of a session core: true and `out` empty when it has none;
/// false with `error` when it is malformed.
bool readSessionHostPaths(const std::vector<uint8_t>& core,
                          std::vector<SessionHostPath>& out, std::string& error);

/// Swap the medium in `slot`, drive `drive` (0-based; slot 0 = the on-board
/// Sony drives) for the image at `path` — the new disk under the drive's
/// restored head, motor and phases, the way a user changes a floppy. Runs
/// where loadSessionFile runs: on the UI owner through its queue (the drive
/// rack's mount, every drive kind it serves), or, with no UI, here (a Disk
/// II, a card's bay, an on-board Sony drive, each in two phases). The medium
/// replaced — usually a session's detached copy — is dropped, never written.
/// A block transfer the guest had in flight on that drive fails
/// (MountableMediaCard::failInterruptedTransfer). A Disk II drive the guest is
/// writing to takes the disk as well: that write ends on the session's copy,
/// and the new file never receives the rest of the sector
/// (DiskIICard::endWriteForMediaChange).
bool mountSessionDrive(EmulationController& controller, int slot, int drive,
                       const std::string& path, std::string& error);

/// `--session-reopen-disks`: swap each recorded file back into its drive.
/// Drives in `explicitDrives` (slot, drive) are left alone — an explicit
/// mount for that drive wins. A file that is missing, unreadable or of a
/// kind the drive does not take leaves the drive with the session's copy;
/// each such drive is named in `kept` with the reason. Returns the number
/// of drives reopened. No lock held by the caller.
///
/// Each path is screened from its text first (unfollowedHostPathReason) —
/// unless `screened`: the caller already screened every RECORDED text and
/// may have replaced it with a fence's canonical form, which is not judged
/// again (under a working directory on a share it reads as a network path,
/// yet the fence approved it). Only the AI control server passes true.
///
/// Every drive reopened is named — logged, and added to `opened` when given
/// ("s6d1 reopened /path (the guest's writes go to that file)") — before
/// the caller lets the machine run: the path came from the session, and the
/// file is now an ordinary writable mount.
int reopenSessionDisks(EmulationController& controller,
                       const std::vector<SessionHostPath>& recorded,
                       const std::vector<std::pair<int, int>>& explicitDrives,
                       std::vector<std::string>& kept, bool screened = false,
                       std::vector<std::string>* opened = nullptr);

}
