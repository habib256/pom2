POM2 — ADTPro files for the ADTPro Server (Tools → ADTPro Server)

These are unmodified files from ADTPro 2.1.0 by David Schmidt and contributors,
GNU General Public License version 2 or later (LICENSE-ADTPro.txt). Three of
them ADTPro carries but did not write: PDSpeed.raw and PD.raw are ProDOS 8
2.4.2 (John Brooks's release, built on Apple's ProDOS; "Copyright Apple
Computer, Inc., 1983-93" inside), and BSpeed.raw is Apple's BASIC.SYSTEM 1.6
("COPYRIGHT APPLE 1983-92" inside). The GPL does not cover those three.
Release:  https://github.com/ADTPro/adtpro/releases/tag/v_2_1_0
          (ADTPro-2.1.0.zip, SHA-256
          1c24cf98e422ad65bfb72d70d496b04e302cab340a5d4fd6db24f00eefbdcfe6)
Source:   https://github.com/ADTPro/adtpro (the same tag)

They come from lib/ADTPro-2.1.0.jar, org/adtpro/resources/, and are what
ADTPro's own server sends for Speediboot (Bootstrapping → ProDOS → Speediboot):

  grub2.dmp          the loader typed at the Apple's ] prompt after IN#2
                     (its CALL -151 enters the Monitor)
  PDSpeed.raw        ProDOS 8 2.4.2, sent when the loader asks for '2'
  adtpro.raw         the ADTPro serial client, sent for '6'
  vsdrive_speed.raw  the VSDrive driver, sent for '7'
  BSpeed.raw         BASIC.SYSTEM, sent for '8'

and for its audio bootstrap (Bootstrapping → ProDOS → Send ProDOS, then
Send ADTPro Audio / Serial / Ethernet Client), read by the Apple's Monitor
from its cassette input:

  PD.raw             ProDOS 8 2.4.2, read at $2000 and started with 2003G
  adtproaud.raw      the ADTPro cassette client, read at $0800, 800G
  adtproeth.raw      the ADTPro Ethernet client, the same way
                     (adtpro.raw, the serial client, goes the same way too)

The 5.25" and 3.5" ADTPro disks (ADTPRO-2.1.0.DSK / .PO) and the VSDrive
disk (VDRIVE-2.1.0.DSK) are in bundled_disks/, from the same release's
disks/ folder.

SHA-256:
c676b85df88e5c2115227640123ed7eb54993eded69c667806b5d94e1875ae03  adtpro.raw
5b11397b971da0fbdaf4a3be75e915f61facf3c108c5ece98242515c36dbafd8  adtproaud.raw
77cfbce34cb0cc8d3779f3593852af634e3457b4d25ffdf1cea69ef910c94104  adtproeth.raw
57c7bb078d71eaa94a3eb9d2b004806bab98a599472bf258b74f5a4d4fff0e7f  BSpeed.raw
0c4e4d125ca70811f6c39f974fae262cf91e12c9a2b8ee054fb2382ca025e186  grub2.dmp
3a4535919ccc8fa2935373e75bfe72b305db4c16c15acbe5a426ca1fbe7b6d86  PD.raw
4c8d617c4d0b9d00aa7bbbd3f47e860ccbaa1a0ec0fb77f274598f93f4fac47f  PDSpeed.raw
2c4836457d117e4c15cc624b5499e2ae6a22e487feaf4e7fdcdf5d834fc246eb  vsdrive_speed.raw
