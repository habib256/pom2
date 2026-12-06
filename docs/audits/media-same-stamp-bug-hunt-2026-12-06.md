# Same-date disk replacement audit — 2026-12-06

A restore or sync tool can replace disk bytes while preserving the original
modification date and size. The audit rewrote mounted `.dsk` and `.hdv`
files in that order, restored their dates, then triggered a guest save.
The same case was exercised on the working copies made after a diversion.

Before the fix, the metadata fast path treated those files as unchanged.
POM2 overlaid guest data onto the externally rewritten files. The
regressions now require the external file to keep its bytes and the guest
disk to be saved in full under a new name.

The shared comparison uses the recorded content hash when one is available
and reads a file only if its size could match one of the eligible versions.
An identical file with a changed date still qualifies. Metadata-only
records, including those from individual VSDrive writes, retain the
size-and-date check.

`media_external_change` exercises the Disk II source and working copy.
`block512_notch_flush` covers the source and working copy for block devices.
