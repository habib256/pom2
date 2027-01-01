# Disk Contents — graphics and documents

Inventory of the input formats the file preview recognises. The references are pinned: A2FileCmd XL 1.0 (`70d60f4`, tag `a2filecmd-1.0` of [tool4pom2](https://github.com/habib256/tool4pom2), where A2FileCmd now lives) and Casso Explorer (`c57c591`). Product names are kept where they name a variant or a detection of its own. A line states what the reference can do and serves as a target for POM2.

## Pictures, animations and graphic resources

| Family | A2FileCmd XL 1.0 | Casso Explorer |
|---|---|---|
| Apple II pages | Lo-res, double lo-res/DGR, raw HGR and DHGR, 40/80-column text screens, a2dgrx pixmaps and sprites with their mask | Lo-res, raw HGR and DHGR, colour and monochrome DHGR variants including the A2FC/A2FM names |
| Pages from drawing programs | Dazzle Draw DHGR, KoalaPad/Micro-Illustrator `PICTR.*`, Movie Maker `.BKG` and shape sheets `.SHP` | The page reader takes any file whose size and metadata pass its detection. Published example on an Apple ///: `PIE.PIC` |
| Compressed pages | HGRR and DHRR RLE v1, FOT HGR/DHGR PackBytes, LZ4FH, compacted 816/Paint | FOT HGR/DHGR PackBytes and LZ4FH |
| French graphics | Extasie, Arlequin, Purplesoft GRLOAD/GRSAVE | No reader of its own found for these three families |
| Drawing commands and shapes | Graphics Magician HGR 1982/1984, Graphics Magician DHGR `.DPC`, Applesoft shape tables | Applesoft shape tables |
| Desktop publishing | Print Shop clip art and borders, The Newsroom photos `PH.*`, banners `BN.*`. Panels `PN.*` and layouts `PG.*` give their text, references and positions. NRCLIP also recovers the pages of clip art collections that have no individual files | Apple II Print Shop clip art, Print Shop GS monochrome and colour |
| Fonts and icons | Print Shop and Print Shop Companion, HGR/HRCG including DOS Tool Kit and Beagle, MGTK, Fontrix | Print Shop and Companion, Apple II and Apple /// bitmap HGR fonts, Fontrix, QuickDraw II fonts and IIGS Finder icons with masks |
| Films and compositions | Fantavision, Take 1, Movie Maker films, Pinball Construction Set tables `.PB` | Paintworks IIGS animations and animated GIF |
| MacPaint and common pictures | MacPaint, including PNTG in a MacBinary wrapper | MacPaint, GIF87a/GIF89a, PNG, JPEG, BMP |
| IIGS pictures | See the 816/Paint profile above | Raw Super Hi-Res 320/640, SHR PackBytes, Apple Preferred Format (APF), Paintworks, Brooks 3200 colours, APP/3201, DreamGrafix, raw and compressed QuickDraw II pictures |

Extasie mixes colour and monochrome in one picture. Purplesoft pairs the `.FOTO1` and `.FOTO2` planes of one directory. Take 1 uses the scenes, actors, backgrounds and fonts beside it. The reference rendering of Movie Maker is a 40 × 48 colour preview; that of Pinball Construction Set is a still composition. For Newsroom, reading a page's structure and rendering the printed page have different acceptance criteria. [A2FileCmd manual](https://github.com/habib256/tool4pom2/blob/a2filecmd-1.0/docs/MANUAL.md#pictures-return-or-i) · [A2FileCmd's additional profiles](https://github.com/habib256/tool4pom2/blob/a2filecmd-1.0/docs/V1-FORMATS.md) · [Extasie](https://github.com/habib256/tool4pom2/blob/a2filecmd-1.0/src/plugins/extasie.c)

For Casso, the graphic families come from its decoder registry. The signature checks of its common-picture reader cover four families explicitly. [Casso registry](https://github.com/relmer/Casso/blob/c57c591d719f5d9463a9d48afbbc21b29eeecaca/CassoEmuCore/FileTypes/FileFormatRows.cpp) · [HostImage](https://github.com/relmer/Casso/blob/c57c591d719f5d9463a9d48afbbc21b29eeecaca/CassoEmuCore/FileTypes/HostImage.cpp) · [Super Hi-Res](https://github.com/relmer/Casso/blob/c57c591d719f5d9463a9d48afbbc21b29eeecaca/CassoEmuCore/FileTypes/SuperHiRes.h)

## Text, word processing and publications

| Family | A2FileCmd XL 1.0 | Casso Explorer |
|---|---|---|
| Plain text and records | Apple DOS/ProDOS text, ASCII and high ASCII, wrapped text and Markdown in MDVIEW, fixed-record DOS text in DOSREC | DOS/ProDOS text, fixed-record DOS/ProDOS text. Its host text reader also tells ASCII, CP437, Windows-1252 and UTF-8 apart |
| AppleWorks | AppleWorks Classic Word Processor | AppleWorks Classic Word Processor and **AppleWorks GS Word Processor** |
| Apple documents | Apple Pascal TEXT, Gutenberg/Gutenberg Jr., Magic Window, Teach (data fork) | Apple Pascal TEXT, Gutenberg/Gutenberg Jr., Magic Window, Teach with the styles and rulers of the resource fork |
| Other word processors | Apple Writer, MultiScribe TXT/WPF, Épistole, Papyrus/HomeWord, Bank Street Writer, PFS:Write, WordPerfect Apple II, MouseWrite | No reader of its own found for these families |
| Publications | The Newsroom `PN.*` and `PG.*`, with the limits given above | See the AppleWorks and Teach families |

A Teach document whose text was extracted and one whose typography was reproduced are two levels of support. Likewise A2FileCmd shows the contents of WordPerfect Apple II, MouseWrite and MultiScribe files with layout limits. The reference readers also describe how Gutenberg characters that need an external font are handled. [A2FileCmd manual](https://github.com/habib256/tool4pom2/blob/a2filecmd-1.0/docs/MANUAL.md#read-documents-and-pictures) · [Historical readers](https://github.com/habib256/tool4pom2/blob/a2filecmd-1.0/docs/LEGACY-READERS.md) · [Word processors](https://github.com/habib256/tool4pom2/blob/a2filecmd-1.0/docs/WORD-PROCESSORS.md) · [Teach in Casso](https://github.com/relmer/Casso/blob/c57c591d719f5d9463a9d48afbbc21b29eeecaca/CassoEmuCore/FileTypes/TeachDocument.h)

## Sources and data shown as text

| Family | A2FileCmd XL 1.0 | Casso Explorer |
|---|---|---|
| BASIC programs | Applesoft BASIC, Integer BASIC, Apple /// Business BASIC (`.BA3`) | Applesoft BASIC, Integer BASIC, Apple /// Business BASIC, inspection of Applesoft variables |
| Assembler and Logo sources | Merlin/ED-ASM in high ASCII, S-C Assembler, LISA v2, v3 and LISA 8/16 v4/v5, Apple Logo and Terrapin Logo procedures | Merlin, S-C Assembler, LISA v2 to v5 |
| Spreadsheets | AppleWorks Spreadsheet, VisiCalc, PFS:Plan, Microsoft Multiplan 1.06 | AppleWorks Spreadsheet and VisiCalc |
| Databases and forms | AppleWorks Database, PFS:File, Bank Street Filer AFILER 1.0 | AppleWorks Database |

Multiplan's stored formulas and values, VisiCalc's recalculated cells and AppleWorks records call for different views. Casso's disassembly listings, its Pascal/OMF code inspection and its game maps or states are interpretations of binaries. PNG, RTF and CSV used as the **output** of a converter do not show that it can open that format. [A2FileCmd readers](https://github.com/habib256/tool4pom2/tree/a2filecmd-1.0/src/plugins) · [Casso registry](https://github.com/relmer/Casso/blob/c57c591d719f5d9463a9d48afbbc21b29eeecaca/CassoEmuCore/FileTypes/FileFormatRows.cpp) · [LISA in Casso](https://github.com/relmer/Casso/blob/c57c591d719f5d9463a9d48afbbc21b29eeecaca/CassoEmuCore/FileTypes/LisaSource.h)

## Archives and disks found inside

An archive opens as a catalog, from the Disk Library or from inside another catalog: **Open contents** (or a double click, or Enter) on a disk image or an archive found in a volume shows its files in place, read only (a partition can be edited), without extracting it first. **Up** at its top, or **Close**, goes back to the catalog it was found in. Import still writes only the image on the host.

| Container | Read | Source | Not read |
|---|---|---|---|
| ShrinkIt `.shk` `.sdk` `.bxy` `.sea`, ProDOS `$E0/$8002` | Files, subdirectories and disk records; stored, LZW/1, LZW/2 and Huffman squeeze threads. A disk archive holding one disk opens as that disk, or shows it as a record when it holds no filesystem POM2 reads | [B] File Type Note `$E0/$8002`; [D] NufxLib for what the note leaves out (`NuFxArchive.h`) | LZC, deflate and bzip2 threads are refused by name. Only the data fork is shown; a note says so when there is a resource fork |
| Binary II `.bny` `.bqy`, `$E0/$8000` | Files and partial pathnames; BLU's squeezed files (the flag, or a `.QQ` name) | [B] File Type Note `$E0/$8000`; [D] CiderPress II notes for BLU's habits (`BinaryII.h`) | An encrypted file is listed only. Another compression is shown as stored, and so is a file flagged sparse, with a note: its packing is not described [F] |
| AppleSingle `.as`, `$E0/$0001` | The data fork, under its real name and ProDOS type | [B] Apple's AppleSingle note (`AppleSingle.h`) | The resource fork, left out with a note. A byte-swapped file (CiderPress II's `badmac-utf8name.as`) is not recognised |
| BinSCII `.bsc` `.bsq`, or any file holding its segments that is not a disk image POM2 reads | Every file whose segments are all present, in any order, from several posts pasted together; a file missing segments is listed with how many it has | [B] its author's posts of February 1989; [D] CiderPress II notes for the byte widths (`BinSCII.h`) | A text of more than 65 536 files, the most a catalog lists, is refused |
| Zip `.zip`, 7z `.7z`, gzip `.gz` | Every member, with the type its `NAME#TTAAAA` tag gives, else TXT for `.txt` and BIN; what macOS adds (`__MACOSX`, `.DS_Store`) left out. One disk image alone opens as that disk | [B] PKWARE APPNOTE, RFC 1952 (`ZipMember.h`); the LZMA SDK for 7z (`SevenZipArchive.h`) | A member encrypted, in another method than stored or deflate (LZMA, LZMA2, PPMd or copy for 7z), or whose CRC fails is listed only |
| A hard disk of several volumes | Each ProDOS partition of an Apple partition map, a MicroDrive or a FocusDrive table, or a CFFA dump (a volume every 32 MB). Read from the file one at a time, so the disk may exceed 64 MiB. A single ProDOS partition opens as the disk. Partitions are written in place (`DiskFileImport::place`) | [D] CiderPress II notes @ `3134148d`; [B] CFFA Manual 2.11 (`PartitionTable.h`) | HFS and empty partitions are listed with a note. Pascal ProFile Manager areas are not read. A MicroDrive/Turbo card image and an Apple CD of 1989 were tried; no FocusDrive or CFFA image was |
| A disk image stored as a file | By its name (`.po`, `.dsk`, `.2mg`, …), DiskCopy's type `$E0/$0005`, or the size of a 13-sector, 16-sector or 800 KB disk | — | — |

A MacBinary wrapper around an archive is removed, as it is around a disk image. What archives expand to is bounded at 64 MiB in all, not per level: a ShrinkIt disk archive whose one disk is another such archive gets what the first left, and so on, four levels at most. Squeeze is read from [B] the public-domain SQ/USQ sources of 1984 (`Squeeze.h`). An archive is also recognised by its bytes when its name and type say nothing (a ShrinkIt archive filed as a DOS 3.3 binary, a BinSCII text file): **Open contents** appears once the file is selected. Names that GS/OS and the Mac wrote in Mac OS Roman are shown in UTF-8.

**Archive limits and damaged input.** Disk Commander charges the AppleSingle
data fork and the expanded bytes of squeezed Binary II files against the
remaining catalog budget. A sparse Binary II member stays packed even with
a compression flag. An inconsistent files-to-follow count or an extra
Binary II header immediately after the final padded entry fails the open.
Squeeze checks the entire tree, including unused branches. Archive names
retain valid UTF-8. Invalid sequences use the format's existing legacy
fallback. ASCII controls and DEL appear as `?`. The `archive_boundaries`
test covers these rules with synthetic files.

**Evidence.** `disk_archive` reads NuLib2's archives (`tests/fixtures/nufx/`), Binary II and BinSCII files laid out by the test from their descriptions, and squeezed streams the test encodes from a tree of its own with the bit order USQ reads. On 2026-12-18 the real files of CiderPress II's `TestData` (@ `3134148d`, kept out of the repository: they are third-party) were read with `pom2_disk`: in `bny/SAMPLE.BQY` the two members BLU squeezed expand to the bytes of the two unsqueezed copies beside them; the five parts of `base64/zlink-0*.bsq`, pasted together, give a ShrinkIt archive whose every CRC passes (eight files); `base64/shrinkit.bsc` gives SHRINKIT, 40 649 bytes, with its segment CRCs right; `nufx/Samples.BXY` and three AppleSingle files list with their Mac names. No ShrinkIt archive with a squeezed thread has been found [F]: that path is checked on the test's own streams and, since 2026-12-30, on BLU's two squeezed members with their file header cut off, which is the form [B] File Type Note $E0/$8002 gives.

## Music

A tune on a disk (PT3, YM, VGM, MB1, whatever its name or file type: the AY Keyboard's loader goes by content) shows its title, author, length and clock, and **Play in AY Keyboard** opens Tools ▸ AY Keyboard with it. The original bytes are kept on extraction. An Electric Duet song has no signature: it is offered when its type is $D5/$D0E7, when a BIN is named `M.*` as on Electric Duet's own disk, or when its name ends in `.ED`, and only if every record is sound. It plays as square waves on an AY, so its timbres are not the speaker's. Not read: other speaker music, and Mockingboard players that store their own formats.

## Save as

Beside **Extract to…**, which keeps the original bytes, the preview saves in a form host programs open: a picture as PNG at the shape it is shown (rows repeated a whole number of times, never resampled: a double hi-res page is saved 560 × 384; an HGR page as drawn, 280 × 192), a document as the UTF-8 text the preview shows, a worksheet or a database as RFC 4180 CSV (values, or formulas as the program stored them when **Show formulas** is on). A film saves the picture on screen. The rules are in `PreviewExport.h`, tested by `disk_archive`.

The `document_boundaries` test also checks AppleWorks exports. Numeric
values and formula constants use enough significant digits to recover the
stored double. Fields preserve paragraph breaks, with CRLF counted once.
The reader rejects skips beyond the declared database fields or the 127
spreadsheet columns. The suggested output name replaces characters that
cannot be saved on Windows and prefixes reserved device names with `_`.

## Verification in POM2

Selecting a file in the panel runs the detection. The interpretation menu also chooses the text encoding, the record length, or the width of a sprite or mask sheet. The **Frame** slider pauses playback. When a picture waits for an action, **Next picture** steps one picture on. After the planned number of passes the last picture stays, and **Play** starts again. Readers that need companion files take them from the same directory of the mounted volume.

A file's type decides before its name: a name is used only where the type says nothing.

| Evidence | Verified examples | What the result establishes |
|---|---|---|
| Independent reference ([D] in POM2's grades) | First picture of Graphics Magician `HOUSE.GMAGIC` and of Fantavision `M.BOUNCE` and `M.CURTAIN` on the XL disk. The last one uses a companion backdrop. | The hash of every pixel equals the one from A2FileCmd's reference reader after the same conversion of an HGR page to colours. |
| Comparison or known result | The HGR.RLE, LZ4FH and PACKFOT forms of one card, then raw DHGR and 816/Paint. VisiCalc, Apple /// Business BASIC, PFS, animated GIF, SHR 320/640 lines, fill, APF and Paintworks. | Equal surfaces, expected cell or field contents, pixels, frame counts or delays, depending on the test. |
| Partial evidence | Movie Maker, shapes and fonts, Pinball, some document and animation variants. | Dimensions, and the presence of glyphs, text or frames on the samples available. The exact page layout and every colour variant remain to be qualified. |

The tests run again with `ctest --test-dir build -R 'disk_(file_preview|preview_formats|preview_media)' --output-on-failure`. Comparisons on the XL disk read files by their catalog path. The Take 1 case also checks the diagnostic for a missing companion. [XL disk samples](../../tests/disk_preview_media.cpp) · [Format tests and truncated inputs](../../tests/disk_preview_formats.cpp)

The Disk Contents grid keeps the coordinates of VisiCalc and AppleWorks sheets. For `BUDGET.VC`, the test compares the visible content of the 47 cells with A2FileCmd's reference reader, alignment blanks removed. 46 agree. In B14, POM2 shows `1` and A2FileCmd `1.` for `1/3*3`. The comparison covers the cells of that sheet. [A2FileCmd's VisiCalc reference](https://github.com/habib256/tool4pom2/blob/70d60f4449857016d14150433fe7f2e652250b23/tools/visicalc_ref.py)

**Viewing pictures.** In Disk Contents, *Expand preview* opens the reading view. The left and right arrows walk the file list shown; Escape goes back to the catalog. *Pixel fit* picks a whole horizontal magnification in physical screen pixels where there is room. Reduction uses filtered texture levels, and dragging moves an enlarged picture. On the ten `$F2` files of the Extasie volume `/SLIDE`, the 1 075 200 pixels of Disk Contents agree with A2FileCmd's reference decompression followed by the AppleWin mixed rendering rule of the Chat Mauve test. The XL disk test also checks the hash of the 560 × 192 pixels of its Extasie sample. [Chat Mauve dot comparison](../../tests/chatmauve_dot_rules_test.cpp) · [XL disk test](../../tests/disk_preview_media.cpp)

**Animation timing.** The panel measures elapsed time on a monotonic clock. Late refreshes, the pause, interactive waits and the end of a finite playback are tested. On the owner's gallery the 87 Fantavision films were also replayed and their 22 054 intervals between presentations compared with A2FileCmd's Python reference, with no difference at the rounded millisecond. On the XL disk, the Fantavision intervals of `M.BOUNCE` (32 pictures, a 4.676 s loop) and `M.CURTAIN` (29 pictures, the last reached at 19.946 s) are compared one by one with A2FileCmd's 1.023 MHz model. On `MV.DEMO`, the Take 1 reader renders the reference's 20 page presentations and 258 fade steps. That comparison counts pictures; it does not measure their duration on a physical Apple II. Movie Maker uses the delay of MVMOVIE's normal automatic slide show in A2FileCmd. Graphics Magician advances on demand, as its collection reader does. GIFs follow their delays in hundredths of a second and their repeat count; Paintworks uses 1/60 s ticks. [Fantavision reference](https://github.com/habib256/tool4pom2/blob/70d60f4449857016d14150433fe7f2e652250b23/tools/fantavision_ref.py) · [Take 1 reader](https://github.com/habib256/tool4pom2/blob/70d60f4449857016d14150433fe7f2e652250b23/src/take1/take1.s)

**VidHD scope.** The panel shares the SHR line rendering of POM2's VidHD card. It takes the standard 320/640 pages and their compressed variants, DreamGrafix 256 colours included. The 3 200-colour modes, QuickDraw II resources and AppleWorks GS documents are out of scope. [VidHD manual 1.2](https://www.callapple.org/docs/vidhd/VidHD_Manual_1.2.pdf)

**Rendering limits.** Teach uses the data fork. Newsroom panels and layouts show what the file stores and its references. Rebuilding the printed pages, Purplesoft's rare colour variants and the typographic fidelity of word processors remain to be checked. Newsroom photos present as files are covered. Recovering clips from a raw Newsroom disk with no catalog is another tool's job. A film is read a few milliseconds a frame after it is selected (a second or two in all); the panel counts the pictures read and plays it once complete. Bank Street Writer text is shown as stored; **View as ▸ Apple text, French letters** gives the letters of a French machine. One preview shows at most 1 MiB of text or 65 536 cells.

A disk image found in the catalog is extracted like any other file; the copy then opens in POM2 directly. Navigation between the directories of the current volume stays available.
