# ProDOS host folder (`prodos_folder/`)

How does a host directory become a ProDOS volume, and what protects the user's files when guest writes go back?

Files: `src/ProDOSVolume.{h,cpp}`, `src/ProDOSHostNameMap.{h,cpp}`, `src/HostFileTag.{h,cpp}`, `src/Block512Backing.{h,cpp}`, `src/StorageCoordinator.{h,cpp}` (`mountBlockBytes`)

`ProDOSVolume` synthesises a volume the guest can write in RAM. Persisting back to
the folder is an **opt-in**, `prodos_folder_sync` (default false; the tick "Sync to
host folder" in the HDV and SmartPort panels, kept apart from the bay's write-back
flag): syncing a guest DELETE into someone's real directory is a different hazard
from touching an image file. Guest deletions are not mirrored.

## Mounting

The HDV panel's Library shows a `[host folder] prodos_folder/` entry. Click →
`buildVolumeFromFolder` → `StorageCoordinator::mountBlockBytes` into the first HDV
card's drive 1 (`primaryHdvCard()`, `MainWindow_StoragePanels.cpp`; slot 5 on the
default map, whichever slot holds the card otherwise). **No auto-boot**, block 0 is zero: boot ProDOS elsewhere, then
`/HOST/` is that slot's drive 1 (`CAT,S5,D1` on the default map). With the sync ON,
guest writes decode back into the folder on eject/quit. The synth persistence label
describes pending guest edits, not the state of external host files.

**Re-mounting the same folder with unsaved writes re-synthesises after the flush.**
`mountBlockBytes` takes bytes built *before* the command flushes the outgoing volume
into that folder; installing them as they are would mount the pre-save snapshot, and
its next flush would revert the guest's save. So the synth path rebuilds from the
folder after a successful same-folder commit, taking the volume name back out of the
image it was handed (the file-image path re-reads under the lock,
`Block512Backing::adoptImage`). A guest that writes again while the save runs gets
another round, save and rebuild, four at most; past that the re-mount is refused and
the mounted volume stays. Pinned by `storage_coordinator` and
`storage_folder_eject_race`.

## Volume layout and limits

| Item | Value |
|---|---|
| Blocks 0-1 | boot, zeroed |
| Blocks 2-5 | volume directory, key + 3 ext: always 4 blocks, 51 entries max (the ProDOS root limit) |
| Block 6 on | bitmap (one block per 4096 volume blocks), then data and file indexes |
| Volume | at most 65535 blocks (`kMaxVolumeBlocks`) |
| Files | seedling / sapling / tree, built and decoded, to the 24-bit EOF limit (16 MiB minus one); a tree has a master index and one sapling index per 256 data blocks |
| Staged files | under 512 MiB (`kMaxLogicalBytes`; a sparse file costs its EOF there and few blocks on the volume) |
| Free slack | 10 % of the content, at least 64 blocks (32 KB), at most 4096 (2 MB) |

Directories are recursive. **The slack** (`slackBlocks`) is what keeps the guest
from DISK FULL on a small file. It is given back first if it would push the volume
past the limit, and bounded because the image is a RAM allocation carried in the
snapshot payload. It is usable because `decodeVolumeToFolder` walks the directory
graph and writes back every seedling/sapling/tree entry, whoever created it.

Both ProDOS dates of a file come from the host modification time. Host read-only
maps to ProDOS access `$01`, otherwise `$E3`.

## Names and types

**Type and aux, in**: from the extension (a `.bas` gets aux `$0801`, the address
BASIC.SYSTEM writes) or from a CiderPress `NAME#TTAAAA` tag, also in the form
`nulib2 -ee` writes, `PIC#062000.bin` (read, never written: a guest change of type
or aux renames such a file to `PIC#064000`). Any other extension after the digits,
as in `NOTES#123456.txt`, makes it no tag (`hostFileTagLength`, `HostFileTag.h`).

**Type and aux, out** (`hostNameForType`, `HostFileTag.cpp`): a plain extension only
when the build would derive exactly that (type, aux) pair back from it, otherwise
`NAME#TTAAAA`. An extension names a *type* and nothing else: composing one
regardless would lose a `BSAVE`'s load address and turn an AppleWorks `$1A` into a
BIN. No platform extended attributes are needed. The convention's home:
[conventions](../conventions.md).

**Sanitising, in**: names map to `A-Z/0-9/.`. A collision keeps a known extension
(`hello.bas` + `hello.txt` → `HELLO` + `HELLO.TXT`) before falling back to `.1/.2` …
`.999`. A host file left with no free spelling (the thousand-and-first of one name)
is skipped and counted, never served under a name a sibling holds.

**DOS device names are steered on the way IN**: refusing one on decode would lose
the user's edit. `sanitiseProDOSName` appends an `X` to any device stem
(`isDosDeviceStem`: `CON/PRN/AUX/NUL`, `COM1-9`, `LPT1-9`), so `aux.txt` enters as
`AUXX` and round-trips. On the way out `isHostSafeProDOSName` rejects them: a guest
`AUX` has no host spelling and fails the save.

**A guest name that starts with a period leaves under an escape**:
`.PROFILE` ↔ **`%2ePROFILE#040000`**. [B] ProDOS 8 TRM § 2.1 (a filename "must begin
with a letter") is the MLI's rule, not the directory's, and [C] A2osX 0.95 keeps
`/ROOT/.PROFILE` (the one entry of its release image's 238 that does not). The host
must still not receive a dotfile. The escape is the tag convention's own ([B]
CiderPress II manual, § NAPS: `%` + two hex digits, un-escaped for a name that
carries its `#TTAAAA`). Three deliberate limits (`hostEscapeLeadingDot` /
`stripHostLeadingDotEscape`, `HostFileTag.h`):

- it is the ONE escape POM2 writes and reads;
- a FILE is un-escaped only when tagged, so a host file called `%2eNOTES.txt` keeps
  its name;
- a DIRECTORY cannot carry a tag, so there the prefix alone decides (POM2's own;
  NAPS does not escape directories).

Pinned by `prodos_dot_names`; checked on the real A2osX image: 213 files decode,
rebuild and decode again with nothing rewritten.

**TXT mode** (panel opt-in) converts only type `$04`: host LF/CRLF to guest CR, guest
CR to host LF. It is captured with each mounted backing, so the checkbox only affects
the next mount.

## Write-back

**Each entry finds its source file** by the names the folder was served under
(`HostNameMap`, recorded by the build). The mapping from host file to ProDOS name is
a function of the directory listing alone (`nameHostDir`, called by both sides); the
pass is replayed only for a directory the map does not hold.

On POSIX a backslash belongs to the filename. Only Windows treats it as a
directory separator when matching a folder to its mount record. An invalid
record in the mount's in-memory sync history is treated as unknown. The
original mount map remains the reference. If two entries need the same
host spelling, the search for a free numeric suffix continues past 9999.
The suffix precedes the type extension or preservation tag.

- A source whose derived (type, aux) equals the entry's is written **in place**,
  however lossy the name was (`README!` → `README.`, `Hello World.txt` →
  `HELLO.WORLD`, a third `Foo*.bin` → `FOO..1`).
- One whose pair differs is the guest's metadata change and is **renamed** to a host
  name that carries it: `doc.bin` turned into an AppleWorks document becomes
  `DOC#1A0000`, not a second file beside it.
- A file added to the folder since the mount can shift a collision suffix onto a
  neighbour: its bytes are not the mount's, and the preserve rule refuses to touch it.

**A host file this mount did not write is never overwritten.** The test is on bytes:
a host file whose bytes are not those the mount served or last wrote is kept,
whatever its date (a move, `cp -p` and the Finder keep the old one); one dated after
the mount stamp is kept too. When the guest
changed its side too, the volume's copy goes to `.pom2-conflicts/`, with a numeric
suffix if another distinct guest version is there. That hidden tree is excluded from
the next scan and needs manual review. This favours retaining data over guessing the
two sides' intent.

**The mount stamp** (`mountTime_`, carried in `PendingWriteBack`) is refreshed by
`Block512Backing::saveDirty` with the commit's own timestamp on every synth flush.
The flush path leaves the medium mounted, so without it the files just rewritten
would read as host-newer and the guest's second save would be preserved away. A
failed flush re-stamps too: a half-finished pass leaves the files it did write
host-newer.

**Two ProDOS entries can want one host name.** The decode strips trailing dots, so
`README` and `README.` (legal in ProDOS, and what a host `README` + `README!`
becomes) both give `README`. Host names are reserved per decoded directory
(`reserveHostName`), subdirectories included; a clash takes a numeric suffix. The
reservation covers THIS pass only, never what is already on disk, so a repeated
write-back stays idempotent. A host directory in the way of a file sends that file to
its tagged name; a numeric suffix goes before the tag or extension
(`PIC.1#062000`), so the type survives.

**A save that could not place a file fails and names it.** `ProDOSDecodeResult`
carries `filesUnsaved` + `unsavedNames`; a **legal** ProDOS name the host refuses
sets them, with `ok == false` and the names in `error`. A **crafted** entry
(`../PWNED`, an embedded NUL) is skipped quietly and counted in `filesSkipped`,
deliberately: a hostile image must not jam every future save.

**Damaged structures.** A sapling or tree that stops short of its EOF because a block
pointer is out of range is discarded before any rename, conflict copy or write. Zero
pointers fill sparse holes, and so does what a seedling's or a sapling's blocks do
not reach before the EOF (SET_EOF leaves the storage type alone, on ProDOS 1.1.1 to
2.4.3); the next build lays such a file out as a sparse one of the same EOF. An
out-of-range directory link marks the walk incomplete and fails the save. Valid files
written during the walk stay on the host, and the failed sync keeps the guest blocks
dirty for retry.

**Nothing leaves the served root.** Symlinks pointing out of the folder are refused
on the scan. `destStaysInsideRoot` refuses a destination that is a symlink, or that
`weakly_canonical` puts outside the root (`create_directories` would otherwise
dereference the symlink the scan hid). Dotfiles are refused on both sides, so a guest
cannot plant a `.bashrc` or a `.git`.

`writeFileAtomic` copies the original's permission bits onto the temp file before the
rename.

## Tests

| Test | Pins |
|---|---|
| `prodos_volume_smoke` | build and decode; `testTypeAndAuxSurviveTheWriteBack`, `testKnownExtensionSiblingsDoNotAccrete`, `testLossyHostNamesRoundTripInPlace`, `testWriteBackCarriesFileMode` |
| `prodos_host_sync` | the sync opt-in and the preserve / conflict rules |
| `prodos_dot_names` | the leading-dot escape |
| `storage_coordinator`, `storage_folder_eject_race` | same-folder re-mount |
