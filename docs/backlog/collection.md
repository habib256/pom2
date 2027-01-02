# Collection and real Apple II ownership

[Planning index](../../TODO.md) · [Storage](storage.md) · [Hardware validation](validation.md)

Requested on 2027-01-02. These are planned workflows. Each can ship independently.

<a id="collection-001"></a>
## COLLECTION-001 — Personal library and disk sets

**State** — Ready for design.

Group sides and volumes under a title, keep editions separate and attach notes,
manuals, a preferred machine profile and a working copy for saved games.
Use the existing Disk Library for search and previews.

**Acceptance** — Import a two-sided game and a second edition, select an
edition, boot with its profile and swap sides from the same entry. After
a restart, the chosen edition, attachments and save disk are still available.

<a id="collection-002"></a>
## COLLECTION-002 — Archive physical disks

**State** — Ready for design. Physical transfer validation depends on
[STORAGE-019](storage.md#storage-019).

Keep each original capture, provenance, box location, label photos and read
errors. Compare repeated reads and flag duplicates. Distinguish sector
images from flux captures when reporting what was preserved.

**Acceptance** — Archive both sides, detect a repeated capture and identify
a changed sector on a subsequent read. Boot a working copy, save a game,
then verify that all original hashes are unchanged.

<a id="collection-003"></a>
## COLLECTION-003 — Exchange files with a real machine

**State** — Blocked on the transfer choice and hardware checks in
[STORAGE-019](storage.md#storage-019).

Start in Disk Commander. Offer file exchange through a shared volume or a
supported transfer client and export to Floppy Emu media. Show conflicts
before replacing either copy.

**Acceptance** — Send an Applesoft program to a real //e or //c, run it,
bring back a modified file and verify its bytes, file type and auxiliary
type. A cancelled transfer preserves both existing copies.

<a id="collection-004"></a>
## COLLECTION-004 — Machine profiles and diagnostic history

**State** — Ready for design.

Store a named physical machine, its ROM revision, slots, peripherals and
dated measurements from the [//e](../calibration_disk.md) and
[//c](../calibration_disk_iic.md) calibration disks. Mark unknowns and
manual choices separately from measured results.

**Acceptance** — Record two machines, create a matching emulator profile
from each and compare two diagnostic runs on one machine without losing
the previous run or changing the other profile.
