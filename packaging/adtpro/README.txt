POM2 — ADTPro files for the ADTPro Server (Tools → ADTPro Server)

These are unmodified files from ADTPro 2.1.0 by David Schmidt and contributors,
GNU General Public License version 2 or later (LICENSE-ADTPro.txt).
Release:  https://github.com/ADTPro/adtpro/releases/tag/v_2_1_0
          (ADTPro-2.1.0.zip, SHA-256
          1c24cf98e422ad65bfb72d70d496b04e302cab340a5d4fd6db24f00eefbdcfe6)
Source:   https://github.com/ADTPro/adtpro (the same tag)

They come from lib/ADTPro-2.1.0.jar, org/adtpro/resources/, and are what
ADTPro's own server sends for Speediboot (Bootstrapping → ProDOS → Speediboot):

  grub2.dmp          the loader typed into the Apple's Monitor after IN#2
  PDSpeed.raw        ProDOS 8 2.4.2, sent when the loader asks for '2'
  adtpro.raw         the ADTPro serial client, sent for '6'
  vsdrive_speed.raw  the VSDrive driver, sent for '7'
  BSpeed.raw         BASIC.SYSTEM, sent for '8'

The 5.25" and 3.5" ADTPro disks (ADTPRO-2.1.0.DSK / .PO) and the VSDrive
disk (VDRIVE-2.1.0.DSK) are in bundled_disks/, from the same release's
disks/ folder.

SHA-256:
c676b85df88e5c2115227640123ed7eb54993eded69c667806b5d94e1875ae03  adtpro.raw
57c7bb078d71eaa94a3eb9d2b004806bab98a599472bf258b74f5a4d4fff0e7f  BSpeed.raw
0c4e4d125ca70811f6c39f974fae262cf91e12c9a2b8ee054fb2382ca025e186  grub2.dmp
4c8d617c4d0b9d00aa7bbbd3f47e860ccbaa1a0ec0fb77f274598f93f4fac47f  PDSpeed.raw
2c4836457d117e4c15cc624b5499e2ae6a22e487feaf4e7fdcdf5d834fc246eb  vsdrive_speed.raw
