# ROM Status panel

How POM2 tells a missing, wrong or fallback ROM, and where its lists come from.
Downloading and importing dumps: [ROM download and import](rom-fetch.md).

Files: `src/romstatus/RomStatus_ImGui.cpp`, `src/romstatus/RomInventory.cpp`, `src/romstatus/RomInventory.h`, `src/RomCatalog.h`

Help → ROM Status, setting `show_rom_status`, palette `panel.romstatus`.
`RomInventory` checks local files, CRCs, profile fallbacks and audio samples without
ImGui or a running emulator. The panel triggers scans on demand and owns the
download worker, import dialogs and rescan listener.

**Two sources, neither duplicated.** Machine firmware and character generators are
read from `profileConfig()` (`romProbeOrder` / `charRomProbeOrder`) for every entry
of `allProfiles()`, so a new profile shows up with no edit here. The peripheral side
is `RomCatalog.h`, which mirrors each card's probe list at its plug site
(`SlotCardFactory.cpp` / `ClockCard.cpp`) and adds the required size and *what POM2
does when the dump is absent*: most card ROMs degrade (synthetic stub, embedded
default) rather than fail, and that is the column users need.

| Verdict | Meaning |
|---|---|
| **Missing** | error for machine firmware (the profile can't start), warning elsewhere |
| **Size** | the only hard check: 256 B PROM, 4 KB EPROM; a mismatch is a wrong file, not a variant |
| **CRC32** | always shown, *judged* only where `RomCatalogEntry::knownCrc` names a dump POM2 can vouch for (most card ROMs; the Disk II P6 sequencer PROMs, its 13-sector boot PROM, the Liron, the Grappler+ and the ThunderClock+ carry none). Asserting an unverified checksum would turn legitimate variants into false alarms |
| **`(fallback)`** | the probe resolved, but not to its first choice: the //e Unenhanced profile silently running Enhanced firmware when `apple2e_unenh.rom` is absent |

CRC-32 (IEEE, reflected) is implemented locally, since POM2 links no zlib; the WOZ
save has its own `DiskImage::wozCrc32`.
