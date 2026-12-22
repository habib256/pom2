POM2 — bundled disks

A2FILECMD-PRODOS-XL-1.0.2mg — A2FC XL v1.0 (6502 edition).
Source: https://github.com/habib256/tool4pom2/releases/tag/a2filecmd-1.0
Mount in a ProDOS hard-disk bay (HDV / SmartPort), then boot that slot.
Requires 128 KB and 80 columns; runs on unenhanced and enhanced IIe profiles.

DIX-fix.po — French Touch anthology with POM2's 12-byte menu patch.
Source: https://github.com/Fr3nchT0uch/DIX
Built reproducibly from DIX.po with tools/make_dix_fix.py; patch details:
https://github.com/habib256/pom2/blob/main/docs/test_corpus.md
The recorded //e setup uses PAL timing, 128 KB, slot-2 Mockingboard and a
slot-5 SmartPort/Liron 3.5-inch bay. DIX's loader scans for its Mockingboard;
standalone demos such as MAD EFFECT may instead hard-code slot 4. The browser
uses a PAL //c with its Mockingboard 4c expansion and SmartPort media.
RETURN/SPACE at the fresh menu starts the automatic demo sequence.

DIRTBIKE.dsk — Dirtbike 1.1.
Source: https://github.com/habib256/pom2games/releases/tag/dirtbike-1.1
Use II+ or later with 48 KB; mount as a 5.25-inch disk and boot it.
Keyboard, joystick and paddles supported; best times and scores save to disk.

CHROMABREAK.po — ChromaBreak 1.1.
Source: https://github.com/habib256/pom2games/releases/tag/chromabreak-1.1
Use //e enhanced or //c with 128 KB; mount as a 5.25-inch disk and boot it.

MICRO-SOKOBAN.dsk — Micro-Sokoban 1.3.
Source: https://github.com/habib256/pom2games/releases/tag/micro-sokoban-1.3
Use II+ or later; mount as a 5.25-inch disk and boot it.

ProDOS_2_4_3.po — ProDOS 8 2.4.3 (John Brooks), with BASIC.SYSTEM and Bitsy Bye.
Source: https://prodos8.com/releases/prodos-243/ ; this copy is the one the
AppleWin project distributes (github.com/AppleWin/AppleWin, bin/, commit
d3c98baeca3d1b79651080fcc0fb8a4528bf0b78). Boot it for a ProDOS prompt.

DOS33-System-Master-680-0210-A.dsk — Apple DOS 3.3 System Master, January 1,
1983 (part 680-0210-A), the copy AppleWin distributes (same commit). Boot it,
then INIT a blank disk in drive 2 to make a DOS 3.3 disk of your own.

ADTPRO-2.1.0.DSK, ADTPRO-2.1.0.PO, VDRIVE-2.1.0.DSK — ADTPro 2.1.0 (David
Schmidt and contributors, GPL 2 or later), from its release's disks/ folder:
https://github.com/ADTPro/adtpro/releases/tag/v_2_1_0. Boot ADTPRO on the
Apple II and use Tools → ADTPro Server to move disks between the Apple and
this computer; the ADTPro Server can also start an Apple II with no disk at
all (Speediboot) and send it this disk to make it bootable.

Sources and license notices are available in the linked author repositories.
SHA256SUMS.txt records the pristine images shipped with this release.
The Disk Library lists these alongside your own disks. Games can write saves
in their images, so keep a backup or enable disk protection when preferred.
