POM2 — Floppy drive mechanical sound samples
=============================================

Two sample sets from the MAME project drive POM2's FloppySoundDevice
(a port of MAME's src/devices/imagedev/floppy.cpp::floppy_sound_device):

  525_*.wav  — a Chinon FZ502 5.25" drive (MAME floppy.cpp), used for every 5.25" drive
  35_*.wav   — Sony 3.5" / SmartPort mechanisms. Both form factors are
               loaded by MainWindow and wired to their drive sound sinks.

The optional Virtual ][ recordings are a separate local-only bank. They are
not part of this sample directory's package contract and are excluded from
release payloads. Select available banks/levels in the audio controls.

Source
------
https://github.com/mamedev/mame/tree/master/samples/floppy
(fetched 2026-05-14 from master; on 2026-12-22 all twenty files were
byte-identical to https://github.com/mamedev/mame/tree/mame0289/samples/floppy)

Files (per form factor — prefix `525_` for 5.25", `35_` for 3.5")
-----------------------------------------------------------------
{prefix}_seek_2ms.wav           short seek (track-to-track)
{prefix}_seek_6ms.wav           medium seek
{prefix}_seek_12ms.wav          long seek
{prefix}_seek_20ms.wav          very long seek
{prefix}_step_1_1.wav           single head-step click (also reused for
                                disk insert/eject click)
{prefix}_spin_start_empty.wav   motor spin-up, no media
{prefix}_spin_start_loaded.wav  motor spin-up, disk inserted
{prefix}_spin_empty.wav         motor steady-state, no media (looped)
{prefix}_spin_loaded.wav        motor steady-state, disk inserted (looped)
{prefix}_spin_end.wav           motor spin-down

License
-------
CC0 1.0 Universal (public domain dedication). MAME's samples/ folder
carries its own LICENSE (the CC0 1.0 text) and README.md ("Licensed under
CC0 1.0 Universal"), added in MAME commit d4fe78a48a (2016-03-05) and
unchanged at tag mame0289:
  https://github.com/mamedev/mame/blob/mame0289/samples/LICENSE
  https://github.com/mamedev/mame/blob/mame0289/samples/README.md
The WAV files carry no notice of their own. The samples are therefore
neither under MAME's GPL nor under the BSD-3-Clause of the floppy.cpp
source file that plays them in MAME (POM2's FloppySoundDevice is the port
of that file; THIRD-PARTY.md lists it with the other MAME ports).
No attribution is required; POM2 credits the MAME project anyway.
