# POM2 user guide

[← Back to the README](../README.md)

| Looking for | Section |
|---|---|
| Downloads, Gatekeeper / SmartScreen, file associations, missing ROMs | [Install and first launch](#install-and-first-launch) |
| Display mode, CRT, monitor, MIXED text | [The glow of the screen](#the-glow-of-the-screen) |
| Panels, layouts, interface zoom | [Arrange the workspace](#arrange-the-workspace) |
| Drives window, Disk Library, previews, catalogs | [The chatter of the drive](#the-chatter-of-the-drive) |
| Copying, editing and repairing files on disk images | [Disk Commander](#disk-commander) |
| Rewind, snapshots, sessions | [One more chance](#one-more-chance), [Quick save](#quick-save--quick-load), [session format](session-format.md) |
| Gamepads, Joyport, SNES MAX, on-screen keyboard, printer | [Joysticks, keys and paper](#joysticks-keys-and-paper) |
| Tapes | [Load and record a cassette](#load-and-record-a-cassette) |
| Every key; kiosk mode | [Controls](#controls), [Fullscreen evenings](#fullscreen-evenings) |
| Machines, slots, boot order, ADTPro Server window, VSDrive | [Choose your Apple II](#choose-your-apple-ii) |
| Supported cards; network, FujiNet, VidHD, Liron limits | [Explore the hardware](#explore-the-hardware) |
| Paint, sprite and text-page editors | [Draw](#draw-paint-sprites-and-text-pages) |
| Debugger, memory, beam, page and disk inspectors | [Inspect and debug](#inspect-and-debug), [bank-aware debugger](debugger-banks.md) |
| Mockingboard and AY panels, speech, drive sounds, MIDI, modem | [Sound, serial and network panels](#sound-serial-and-network-panels) |
| Write-back, rescue copies, image formats, host folder | [Your disks and saves](#your-disks-and-saves) |
| `state.cfg`, data folders, ROM filenames and search order | [Screenshots and settings](#screenshots-and-settings) |
| Options, build-and-restart loop, named profiles, speed | [Command line](#command-line) |
| Building, browser links, packaging | [Build from source](#build-from-source) |

## Install and first launch

Desktop packages include fonts, interface artwork and the bundled disks, but no
firmware: the first launch offers to download Apple's ROMs. **Help → ROM Status**
can do it later, or import a dump you already own. Keep the
executable and its accompanying folders together. On Linux, make an AppImage
executable before launching it; if FUSE is unavailable, use
`--appimage-extract-and-run`. On macOS, drag POM2 from the DMG into Applications.
The app is ad-hoc signed, so macOS may require **System Settings → Privacy &
Security → Open Anyway** after the first attempt. A package older than v1.1.2
says "POM2 is damaged" instead and has no **Open Anyway**; run
`xattr -dr com.apple.quarantine /Applications/POM2.app` in Terminal. On Windows, extract the ZIP
and launch `POM2.exe`; if SmartScreen appears, choose **More info → Run anyway**.
Release downloads include `SHA256SUMS.txt` for integrity checks.

To open a disk from the desktop, choose **Open With → POM2** in Finder
or your Linux file manager. macOS registers POM2 as an alternate handler;
Linux packages install the disk-image MIME type and desktop entry. An AppImage
may need desktop integration from your distribution before it appears there.

On Windows, extract the ZIP to its permanent location, open PowerShell in that
folder and run `powershell -NoProfile -ExecutionPolicy Bypass -File .\FileAssociations.ps1`.
This adds POM2 to **Open with** for `.dsk`, `.do`, `.po`, `.nib`, `.nb2`, `.woz`,
`.d13`, `.2mg`, `.2img`, `.hdv` and `.moof` for your account. It needs no administrator
rights and leaves existing defaults alone (including gettext `.po` files).
Choose **Open with → POM2** in Explorer; use Windows Settings if you want it
as the default. Before moving or deleting the package, run the same command
with `-Remove`; register again after moving it. Opening an image mounts it in
the matching drive and boots under the saved machine profile.

File-path fields in the SmartPort, Disk II, HDV, Sony 3.5-inch, Media, cassette,
ADTPro Server, paste-from-file and text-printer panels have a **Browse...** button
when a native chooser is available. Choose the file, then use the panel's
**Mount**, **Insert**, **Load**, **Save** or **Paste** action. Cancelling the
chooser preserves the previous path. Manual entry remains available when the
chooser is unavailable (Linux uses zenity or kdialog; the browser has no native
chooser). ImageWriter's **Save sheet as PNG** and **Save PDF** ask for a
destination directly; cancellation writes nothing. Without a native chooser,
those exports use their existing generated filenames in the printout folder.

### Missing firmware

If POM2 starts with no system ROM it can use, the screen shows **Firmware
missing** and the machine it waits for: the one you asked for, else the enhanced
PAL //e. Choosing a machine whose ROM is missing later is refused, and the
current one keeps running. On desktop, **Download missing ROMs** opens
ROM Status and starts the existing downloader; that panel provides progress,
cancellation and errors. When the download ends, the machine starts by itself,
with the disk you opened before it, if any (a machine already running is left
alone). You can also drop your own ROM onto the window, the download offer
included: the machine that ROM belongs to starts the same way. A `.zip` of
ROMs works too, MAME's `apple2p.zip` and `apple2e.zip` among them. What you gave on the
command line (`--mount`, `--load`, `--run`, `--paste`, `--prodos-folder`...) waits
for the ROM as the disk does, except with `--ai-control`, whose client may load its
own program. **Reload ROM** searches the profile's ROM folders again and
resets the machine on success. Failed reloads leave the guidance visible.

In kiosk mode, **Enter** or the gamepad's A button downloads the missing ROMs
without leaving it; **Open firmware setup** returns to the interface and opens
ROM Status. In the browser, the notice directs you to a machine with bundled
firmware or a supported saved session; it offers no download button.

### First machine and first disk

The first desktop launch uses an enhanced PAL //e. Choose another machine in
**Machine → Profile**, then drop an image onto the window or open **File → Disk
Library**. Selecting a profile resets the emulated machine. **F10** toggles
fullscreen. If the machine keeps trying to boot an empty drive, press **F11**
(Ctrl-Reset) to reach BASIC on an Applesoft-equipped profile.

In the browser, **File > Import disk and boot...** and the empty drives take images
from your computer: [browser disk import](#browser-disk-import).

**Edit > Paste from file... > Choose text file...** uploads a
text listing through the browser selector. Choose **Paste** to queue it at the
Apple II keyboard. Files up to 1 MiB are accepted; the existing paste queue
limit is 4096 characters and truncation is reported. **File > Save/Open
session...** transfers session archives through browser downloads/uploads.
See [session support and automatic resume](session-format.md#using-it) for
supported configurations and IndexedDB checkpoint behavior.

The macOS bundle also receives Dock open events. On Windows an image can also be
passed to `POM2.exe` or dropped on the window.

## Make it yours

### The glow of the screen

Choose composite colour, crisp RGB, white, green or amber phosphor in the
**Display** menu. Then open **Display → CRT Settings** to tune the monitor
you remember. The window edits the look of the display mode on screen, and
shows only the controls that act on it:

- **At the top**, the display mode and how it makes colour: decoded from the
  video signal (the two Composite (OpenEmulator) modes and AppleWin), from a
  colour table (the NTSC (MAME) modes), monochrome, or RGB. Below it, the
  **CRT effects** switch — off, the picture goes to the screen as the mode
  made it — and **Monitor II frame**, the familiar case around the picture
  (it works with the effects on or off).
- **Signal (all display modes)**: what the Apple sends and how the monitor
  decodes it. One setting for every display mode, and none needs the CRT
  effects.
  - **Monitor** names the colour monitor POM2 answers as when a
    beam-synchronised program does unusual things to the video signal. A PAL
    //e chooses between the JVC TM-1010PN (fitted to photographs of a real
    machine, the default) and the Philips CM8802 (the rules another
    emulator's author drew from his own); every other machine, a //c PAL
    included, has the AppleColor Composite Monitor IIe. They differ only on
    such programs, and an ordinary picture is the same on all. On a PAL //e
    the **Cross-colour** slider under it sets how strong the fine coloured
    texture of such lines is; 0 removes it.
  - **PAL decoding (delay line)** decodes the colour as a PAL set does, each
    line averaged with the one above (OpenEmulator modes only).
  - **Crisp full-screen TEXT** shows a screen that is entirely text crisp
    instead of through the colour decoder (OpenEmulator modes only). It does
    nothing on graphics, nor on the four text lines of a MIXED screen.
  - **MIXED text** chooses how the four text lines of a MIXED screen
    (graphics on top) look. An NTSC Apple II sends them with its colour
    signal, so a colour monitor fringes them green and violet; a PAL //e
    never colours them, so the choice is not offered there, nor on
    monochrome or RGB.
    - **As this display mode does** (the default): the OpenEmulator and
      AppleWin modes colour them, as the machine does; the NTSC (MAME) modes
      draw them crisp, as MAME does unless asked. A line under the choice says
      which, for the mode on screen.
    - **Coloured (real NTSC machine)**: every colour mode colours them; the
      NTSC (MAME) modes then put the text through the same colour decoding as
      their graphics.
    - **Crisp, no colour (as on PAL)**: every mode draws them crisp and white.
      Not what an NTSC machine shows, but easier to read, 80-column text above
      all.
- **Picture (this display mode)**: brightness, contrast, saturation, hue,
  sharpness and the cable's bandwidth. On the OpenEmulator modes, Hue and
  **Colour sharpness** belong to the colour decoder and act even with the CRT
  effects off.
- **Glass (this display mode)**: scanlines, shadow mask, curvature, vignette,
  glow, persistence (the phosphor's afterglow), phosphor gamma and luminance
  gain. They need the CRT effects on.

Picture and Glass are remembered **per display mode**: each mode has a
built-in preset, and a control you move is stored for that mode alone and
highlighted; right-click it to put it back, or use **Back to this display
mode's preset** to reset them all. The Signal settings are shared by every
mode.

While you drag a slider in the floating CRT Settings panel, the panel becomes
translucent so you can see the picture underneath. The active slider and its
label stay readable. Release the mouse to restore opacity. Docked panels,
keyboard adjustments and Ctrl-click numeric entry stay opaque.

POM2 follows video changes as the emulated CPU makes them. That matters for
split-screen games and demos that change modes while the beam crosses the
screen. Monochrome keeps the Apple II's fine light-and-dark dot patterns,
including the dotted appearance behind orange and blue hi-res colours.

For a different perspective, open **Display → Extras → 3D voxel view** and orbit
the running picture. The old pixels have a little depth now.

### Arrange the workspace

Turn on **View → Advanced tools** to see debugging and external control
in **Tools** and the **Basic Dev** layout. New configurations start with
compact menus. Existing profiles keep the full menus until you change
this setting. Open windows, shortcuts and the command palette stay available.

Drag panel tabs to dock them together or move them into another part of the
window. **View → Layout** offers up to three arrangements. **Emulation** gives the
screen the most room, with the storage panels on the right. **Mini-Apple II**
places the screen above the keyboard on the left and Drives, Disk Library and
Slot Configuration on the right. **Basic Dev** puts the Apple II screen on
the left and the Debugger on the right, with the Watch window under it; the
tools you open from there (Beam Inspector, Page Inspector, Memory Viewers)
come up as tabs behind the screen. Mini-Apple II also resizes the window to
the size it is drawn for and is the only layout with the Monitor II frame;
the others adapt to the window as it is. Beyond that, arrange the panels your
own way and keep the arrangement with **View → Layout → Save current layout
as…**; **Previous layout** undoes the last layout you chose.

These actions rearrange docking; open a hidden panel from its menu when needed.
Slot-numbered device windows can be docked manually and retain that placement.

In **View → Interface**, choose Amber, Green, Cold blue or Slate accents and
set interface zoom from 75% to 250%. This scales menus, text and controls
in addition to the monitor's display scaling. It does not change the guest's
video mode or phosphor colour. Layout and appearance are saved on ordinary
desktop launches; kiosk persistence follows the rules below.

When no edit or drag is active, move the pointer between panes to change
keyboard focus. Right-click a debugger line and choose **Assemble at**
to start at that address or **Edit instruction here** to change it in place.

### The chatter of the drive

Open **Devices → Drives** for a vertical stack of your configured
drives. The 5.25-inch drives come first, then the other cards from slot 7 down
to slot 1, each card's drives in numerical order. On a //c+ the internal and
external 3.5-inch mechanisms follow the 5.25-inch drives. This is not the boot
order: the //e scans its slots from 7 down, and the //c normally tries its
internal 5.25-inch drive, then SmartPort, without automatically trying the
external 5.25-inch drive. Click an empty drive picture to choose
an image, or drop a file onto it from your computer on desktop or in the
browser canvas. Disk Library drag-and-drop works inside the application. POM2 inserts it into that drive
without restarting your game. Eject a mounted disk before inserting another.
Use **Search disk images** below the mounted disks. The **All media** tab
searches 5¼-inch, 3½-inch, hard-disk and Floppy Emu images together.
Results stay grouped by medium, so a WOZ offered
for more than one drive keeps the correct mount options in each group. The
other tabs narrow the same library to one medium.
On desktop, the file browser lets you explore your whole disk: jump to Home,
the root or mounted volumes, enter a folder path directly, and reveal hidden
folders. In the browser, clicking an empty drive opens your computer's file
selector; the image is uploaded into browser memory.
The doors, activity lights and mounted disk names follow the machine.

Use **File → Recent disks (insert and boot)** to boot a recent image.
Right-click a disk and choose **Add to favourites** to pin it in its tab.
Use **Remove from favourites** to unpin it. Clear the search to see the group.

On desktop, run the program until you see a screen you like. Right-click
its disk and choose **Use current screen as preview**. This saves the Apple II
screen to a local PNG under `thumbnails/Apple - II/Captures/`. Repeat to
replace it. The preview belongs to the selected path, so moving or renaming
the disk requires a fresh capture. It survives writes to the disk.

Hover over a disk to see your capture or, if absent, a cached Libretro title
picture. Enable **Download Libretro thumbnails** to allow online lookups
for this session. The first hover downloads the Apple II DAT if missing.
The server receives the matching game title, including the WOZ META title
when no CRC matches. POM2 keeps the image on this computer.
For offline use put `Apple - II.dat`, optional `woz-a-day.dat` and
`Named_Titles/<title>.png` under `thumbnails/Apple - II/` in the user
data directory. Unknown disks and unavailable pictures have no preview.

Right-click an image in the Disk Library and choose **View contents**
to browse it before mounting. Recognised catalogs: ProDOS (and SOS),
DOS 3.2, DOS 3.3, the 800K UniDOS, AmDOS and OzDOS pairs, CP/M, Apple
Pascal, SSI's RDOS, Gutenberg, Infocom story disks and Wilderness'
SmallDOS. On a hybrid disk, the filesystem name prefixes
each path. CP/M paths include the user number, for example `0/HELLO.TXT`.

A nibble or WOZ image is read even where DOS itself could not: sectors
behind altered marks, and disks with their own nibble table. The volume
name then says so. When some sectors cannot be read (a track never formatted,
a protected area), an amber line gives their number and the files that need
one are listed as unreadable. Nothing is ever written to these images from Disk Commander.

Every kind of disk medium POM2 mounts is read: 5¼-inch, 3½-inch (400 KiB, 800 KiB and
1.44 MB, raw, 2IMG, DiskCopy 4.2, WOZ or MOOF) and hard disks, as well as A2R
captures of 5¼-inch disks and Trackstar `.app` dumps. A disk with no catalog POM2 knows does not
open, and the message says so: many demos and games load themselves by track
and sector and have none, SSG's games and Nibbles Away II's disks among them.

A hard disk image that holds several volumes (Apple SCSI, MicroDrive, FocusDrive or
CFFA) lists its partitions: press **Enter** on one to open it. Macintosh HFS partitions
are listed but not read. A partition is edited like any ProDOS disk, with undo; each write
makes a copy of the whole image first, so it needs that much free room beside it (4 GB at
most), and the disk must not be in a drive. A `.zip`, `.7z` or `.gz` file opens too, directly on the disk when it
holds only one.

Some damaged or unusual disks open to read only, and an amber line says why: an image a
few bytes short or long, a DOS disk whose table of contents has non-standard values, or a
hybrid disk with one damaged catalog. To edit such a disk, copy its files to a new image.
Disks inside archives are read only as well.

### Disk Commander

Open **File → Disk Commander…** to resume the current panels. On first use,
it opens the first mounted image, or the current folder on desktop if no
image is mounted. To open a specific image, choose **View contents** in Disk Library.

On desktop the opposite panel reopens its last location when available.
The first time, it opens the folder containing the image. **Tools → Favorites**
stores up to nine locations. Use
the button at the top left of either panel to choose a mounted drive, image,
archive or host folder. On hybrid disks the same menu selects a filesystem.
**Tab** switches sides, even when only one panel fits. **Ctrl+U** swaps the
two panels and keeps the active folder selected. Click a heading to
sort, again to reverse. Folders stay first, and equal types or sizes follow
the name. Use **↑** and **↓** to move, **Enter** or double-click to open a folder,
image or archive. Double-click **..** at the top or press **Backspace** to go
up. **Home**, **End**, **Page Up** and **Page Down** move through long
lists. **Refresh** (**Ctrl+R**) reopens the outer image. **Compare disks** compares both entire catalogs with matching
filesystems, independently of the current directories and filters.

**Space** marks a file, **Insert** marks and advances, **Ctrl+A** marks all
visible readable files and **Esc** clears the marks. Shift-click or hold Shift
with the arrow keys to select a range. **Ctrl+I** inverts the marks. Changing the filter or
directory also clears them. **M** marks missing or different visible files.
**=** opens the same location opposite. Filter by path, wildcard or Apple II
metadata with `*.SYSTEM`, `LEVEL.?`, `TYPE=BIN`, `AUX=$2000`, `SIZE>8192`
or `LOCKED`. A filter also searches subdirectories of a ProDOS volume.
Click the path above a list to enter a folder or jump to a file. **Alt+1**
through **Alt+9** recall favorite locations. Turn on **Picture thumbnails**
for small previews of recognized Apple II screen pages. **Tools → Selection
and search** offers pattern marking, an expandable tree with cumulative byte
counts and a text search that ignores case and the Apple II high bit. Combine
a search string with a type or wildcard filter to narrow the results. Click
a result to jump to the file. The offset and snippet show its first match.

| Shortcut | Action |
| --- | --- |
| **Ctrl+Q** | Toggle a quick preview in the opposite panel |
| **F3** | Open the viewer. Press **Esc** to return |
| **F4** | Edit Applesoft, text or hex bytes up to 1 MiB |
| **F5** | Copy the marks or current selection to the opposite panel |
| **F6** | Move within ProDOS, or copy and verify before removing the source |
| **Shift+F6** | Rename the current entry |
| **F7** | Create a ProDOS or host folder |
| **F8** | Review and confirm deletion, including ProDOS descendants |
| **Alt+Enter** | Inspect or change the file properties |

While Disk Commander has focus, F3, F4 and F6 leave pause, speed and rewind
alone. Click the Apple II screen to restore those shortcuts.

Turn quick view off to transfer files. Open the destination directory first.
Drag from the active list to the other panel to open the F5 confirmation.
Dragging a marked file includes the other marks. F6 within one ProDOS volume
moves directory entries in place. File data stays allocated, so only a
growing destination directory needs additional space. Resolve name conflicts
before moving. For copies into ProDOS, the space estimate excludes directory
growth and space recovered by replacement.

The confirmation lists the new names, including type and address tags on
host files. Replacement is opt-in. You can skip individual conflicts on
copy. A move requires all conflicts to be resolved. For two ProDOS volumes,
**Sync missing or newer** selects visible entries and proposes replacing
only older dated files. Review the list before accepting. Sync keeps files
unique to the destination.

Transfers include subdirectories and are limited to 64 MiB and 65,536
entries. DOS 3.3, CP/M and Pascal have no directories. Image writes require a
sector or block image (raw or 2IMG, or `.cpm`) with a single DOS 3.3, ProDOS,
CP/M or Apple Pascal filesystem. The entire batch is staged before the image
is replaced. Cancel during staging to discard it. Host copies keep files
already written and verified. A host move stores each original inside a
sibling folder ending in `.pom2-deleted`. F8 on the host backs up regular
files under that suffix and leaves host directories alone. A later backup of
the same name becomes `.pom2-deleted-2`, then `-3`; an earlier one is never
replaced.

**Tools → File operations** creates text files and applies batch renames
on DOS 3.3 and ProDOS. In a rename pattern, `*` stands for the original
name and `#` for a sequence number. Review the list before applying it.
Batch dates use calendar fields on ProDOS. **Identify and fix type** offers
ProDOS attribute suggestions. A match by size alone is tentative. **Convert
text** exports a separate file with selectable line endings, high bit,
tab expansion and optional lossy accent conversion.

F4 checks that an Applesoft listing tokenizes back to the original bytes
before enabling source editing. Nonstandard programs with extra data open
in hex. A host text file keeps its own line endings; where they are mixed, an
unchanged line keeps its own and an edited one takes the ending most lines
have. Escape in the editor keeps the text and, if it was edited, asks
before closing. Revert changes, save a text copy on the host or save under a
new name on the disk. **Undo image write** restores the latest saved image only
if it still matches the expected version. The in-memory history holds up to
eight writes within 64 MiB. A move across two images takes two undo steps.
Restore the source first. History does not cover host file operations.

**Properties** edits ProDOS type, auxiliary type, access and packed modification
date and time. DOS 3.3 has a lock flag and binary load address. **Tools →
Program and data** compares two files, calculates CRC32 and disassembles
6502 or 65C02 code. **Load or run** compares with main RAM, loads bytes below
`$C000`, opens the debugger or jumps to the address. Use machine code for a
jump. The RAM comparison highlights differing byte pairs. **Run through guest
OS** queues a command for the mounted disk. First reach the appropriate
prompt on the Apple II. Use Applesoft for BAS, Integer BASIC for INT and
ProDOS BASIC.SYSTEM for SYS. DOS must be on the correct drive. **Program
favorites** recalls an image and a file for the launch dialog. Send 8 KiB
HGR or 16 KiB DHGR pages (AUX then MAIN) to Paint or the Sprite Editor.

**Tools → Images** duplicates the saved container or converts recognized
logical blocks to PO, 2MG and, for 140 KiB disks, DO or DSK. Flush pending
writes first. Conversion omits track timing and container metadata. Use
**Duplicate image** to preserve these. **Compare blocks** compares 512-byte
blocks, including boot and free space. **Allocation map** shows what each ProDOS
block or DOS 3.3 sector holds, with a report; for ProDOS it also offers a separate copy
with free blocks zeroed.

**CP/M and Apple Pascal** disks are edited in place like DOS 3.3 ones: F4, F5, F6,
Shift+F6, F8 and **New text file**, with the same undo. Neither has directories.

- CP/M: files go to user 0, or keep their user when they come from another CP/M
  disk. Names are cut to 8.3 (the copy window shows the result). Renaming takes
  `USER/NAME.EXT`, so `4/NOTE.TXT` moves a file to user 4. A read-only file and a
  disk whose sector order is uncertain are refused, and so is a copy that would
  make it uncertain (a first file that is empty or begins with zeros). The last file cannot be
  deleted, since only its files tell a CP/M disk (except in a `.cpm` image).
- Pascal: 77 files at most, names of 15 characters. A file needs one free piece
  of the disk, whose size the copy window shows. **Tools → Volume → Krunch**
  joins the free space, as K(runch in the Pascal Filer does; a `.BAD` file, which
  marks damaged blocks, stays in place.
- A text file (`.TXT`, `.ASM`, a ProDOS or DOS TXT...) becomes the target's own text:
  CR LF and ^Z on CP/M, a `.TEXT` file on Pascal. One that is not plain ASCII is
  stored byte for byte, as any other file is.

For an image that cannot be written (WOZ, nibble), **Add to CP/M or Pascal copy**
in **Tools → Images** produces a new PO with the selected files added. SmallDOS (Wilderness) is read-only. Extraction
keeps sector padding because the catalog lacks an exact byte length.

**Tools → Volume** creates empty data disks (ProDOS, DOS 3.3, CP/M or Apple
Pascal) and verifies files. To create a
ProDOS startup disk, open a working template containing PRODOS and
BASIC.SYSTEM and choose **New image**. Enable the option to copy both files
and the loader. Choose PO or 2MG. **Format image** erases the entire selected
DOS 3.3 or ProDOS image after you type `ERASE`. On ProDOS the volume menu
also checks block allocation and directory links, reports fragmentation,
renames the volume and writes physical directory order. The first root SYS
file ending in `.SYSTEM` is a startup candidate. Sorting a column only
changes the display. Patching blocks, copying boot blocks and reclaiming
unclaimed blocks all produce separate `.po` files. Recovery exports possible
deleted files with free block chains. Previously reused blocks may contain
unrelated data. A file marked *doubtful* can be read in two ways (ProDOS 1.3
and later rearrange a deleted file's index) or shares blocks with another
deleted file: export it and check it.

On a DOS 3.3 disk the same menu recovers, repairs and shows sectors:

- **Recover deleted** lists the files DOS deleted, and saves one as a host file. A file
  whose sectors were used again is shown as lost.
- **Repair a copy** compares the map of free sectors with the files, and saves a `.dsk`
  with the map corrected. A file whose sectors are marked free would be written over by
  DOS: that is always put right. Freeing the sectors no file claims is a separate choice,
  because some programs keep data there.
- **Sector viewer** shows a sector by track and number, and saves a patched copy.

On every disk, **Rescue files** extracts readable entries to the opposite
host folder and records skipped files in `RESCUE.LOG`.

The viewer supports text, BASIC and assembler sources, AppleWorks and other
documents, Apple II and common host pictures, fonts and animations. The
preview also supports PackBytes-compressed ProDOS FOT screens. For a standard
32 KiB Apple IIgs Super Hi-Res page (ProDOS type `$C1`, auxiliary type `$0000`),
Disk Commander uses each scan line’s palette and 320- or 640-pixel mode, just
as the emulated VidHD does. Drag the
divider between the panels to resize them. Right-click a
readable file and choose **Extract to…** to save its contents. The file
chooser asks before replacing a file; a path typed by hand never replaces one,
and neither replaces the disk being browsed or a disk in a drive. Entries marked
**!** are unreadable and listed for reference.

VisiCalc worksheets open as a grid of calculated values. Select **Show formulas**
to see the expressions behind those values. Disk Commander recognises a worksheet
saved as `.VC` on a CP/M volume and can also recognise worksheet data in a DOS
or ProDOS text file without that extension.

AppleWorks spreadsheet and database previews can be saved as CSV. In a
spreadsheet, **Show formulas** also selects formulas for export. Turn it off
to save the stored values. A reference outside the supported grid appears
as `#REF`. A row explicitly stored as blank keeps its position in the CSV.

Plain-text previews show up to 64 KiB of input. If the limit falls inside a
UTF-8 character, the preview ends at the preceding complete character.
**Copy text** copies the displayed text. Use **Extract to…** for the full file.

In an animated preview, **Frame** selects a picture and pauses playback.
Use **Next picture** when the animation waits for input. A finite animation
stays on its last picture when it finishes. Choose **Play** to replay it.

Trackstar `.app` captures can be opened as write-protected WOZ disk
images. POM2 preserves recorded track lengths and half tracks and uses
nominal bit timing. To retain nonempty track buffers that TrackStore
couldn't analyze, use `pom2_disk import-trackstar IN.app OUT.woz --recover-unanalysed`.
Those buffers can contain residual data.

### One more chance

Open **Machine → Rewind (time-travel)** and enable **Record** before playing;
recording is off by default. Once history has accumulated, hold **F6** to
rewind, or use the panel's timeline and resume controls.

The graph above the slider plots the CPU program counter (PC) once per
recorded frame. Time runs left to right, with $0000 at the bottom and
$FFFF at the top. Hover to inspect an address and its cycle count without
pausing. Click or drag to restore a frame. Release to keep it paused, then
use **<|** and **|>** to step by frame. A short routine can run between
samples without appearing on the graph.

To find a recorded address, type four hex digits in **PC prefix**. For
example, `C600` highlights only captures at $C600. Type `C6` to highlight
the whole $C600–$C6FF page. Typing leaves the machine running. **Previous**
starts at the most recent match and **Next** moves forward through the
recorded matches. Both stop at the ends. **Clear** removes the filter
without discarding history or resuming execution.

The **history (s)**
slider selects 5–120 seconds; the memory budget can shorten the retained
history. Turning Record back on starts a new timeline. The recording setting
and chosen history length are remembered on ordinary desktop launches.
Playing or stepping from a rewound frame discards later history from the
previous run, even if you pause again before the next frame is recorded.
Snapshots let you save and reload a machine state.

File snapshots restore CPU, RAM and memory/display switches. New captures
check the motherboard and character ROMs, memory configuration and PAL/NTSC
standard before loading; older files load with a compatibility warning.
Cards, mounted media and external connections are not restored by `.pom2snap`
files.

Snapshot files use format v2, with v1 compatibility. A v1 file without extended
memory state restores only CPU/main RAM; auxiliary RAM, Language Card RAM,
paging and display mode keep their current values. A v2 file missing that
required state is refused. The current CPU silicon must also match; a file
snapshot does not select another machine profile. Snapshot file loads are
bounded at 64 MiB, separately from the 32 MiB session limit.

For supported II/II+/IIe and //c-class configurations, `.pom2session` additionally bundles
floppy media, including unsaved writes, WOZ/FLUX and 3.5-inch WOZ/MOOF,
Mockingboard, SNES MAX, Slinky RAM and ThunderClock+ state. On //c-class
machines it also restores the built-in ACIAs, IOU mouse, RGB adapter,
onboard Sony media and SmartPort transfers. Sessions also embed both
ProDOS HDV drives and HDV units in SmartPort chains, including dirty blocks.
Sparse volumes up to 32 MiB fit when the full archive stays within 32 MiB;
they also support CFFA/ATA, Zip Chip, TransWarp, additional audio/game cards,
program tapes and detached copies of host-folder volumes. Use desktop
**File > Save session... / Open session...**, `--session-save` / `--session-load`
or the local `/session/save` and
`/session/load` API. The desktop save dialog asks before replacing an
existing destination, including a file created while the save is being
prepared. Loading automatically rebuilds the recorded profile,
ROMs, CPU, memory and supported cards; unsupported devices are refused. Restored writable disks keep further changes in RAM;
save a new session or use automatic resume to retain them. Their original
files are not overwritten by a restore. See [resumable sessions](session-format.md).

Use the same or a newer build to reopen sessions. An older build may
reject a saved serial interrupt or Ethernet register state, lose one
of two cards selected at `$C800`, or resume a 6522 timer incorrectly
during a reload. Keep the original file when moving between versions.

Disk saves and external devices have their own history: rewind cannot undo a
write already saved to disk or an action performed by a connected FujiNet.

### Joysticks, keys and paper

By default the first analog stick is the Apple II joystick (`PDL(0/1)`) and
the second stick drives `PDL(2/3)`. On a pad without a standard gamepad
mapping, the sticks are the raw axes that rest centred; an axis already at
its end when the pad is plugged in is taken for a trigger.

Each paddle's source can be changed in the Joystick panel, under **Paddle
sources**. A paddle can read either stick's X or Y axis, the L2 or R2
trigger, any raw host axis, or nothing (centred). **Detect** learns the
source: click it, then move the stick or trigger. The panel also shows the
raw axes live, and has deadzone, square-gate and per-paddle inversion
controls.

For a mapped gamepad, B/Circle drives game-port button 0 and A/Cross drives
button 1; PB2 stays released. The D-pad sends Apple II arrow keys, X/Square
sends Space and Y/Triangle sends Return. Raw joysticks instead use buttons 0/1/2
as the three game-port buttons. **Machine → Controller has a third button
($C063)** (not on a //c; off by default) wires the third one as Apple documents:
$C063 reads 0 at rest and 1 pressed. Off, a press pulls a floating $C063 to 0.
In the browser a pad the
browser reports with its standard mapping works the same way; any other pad is raw. Choosing **(no physical controller)**
in the Joystick panel disables automatic binding until you choose a device
again; keyboard and mouse paddle options remain independent.

For games that read two joysticks, set **Second joystick** to **Automatic
(another controller)** or select a specific controller. The first pad drives
PDL0/1 and the second PDL2/3, initially using its left stick. Each has its own
source choices; **Detect** listens to the controller feeding that paddle.
In this mode A/B (raw button 0) fire PB0 for player 1 and PB1 for player 2;
neither physical pad drives PB2. Only the first pad navigates menus or types
keys. Keyboard/mouse fire sources still feed the same PB0/PB1 lines.

The **Joystick** selector also offers **Automatic (first available)**. Both
preferences survive restart. Automatic player 2 keeps its assignment while
connected; an explicitly selected controller is never replaced by another.
Disconnecting either controller centres its axes and releases its fire button;
the players do not swap and PDL2/3 do not fall back to the first pad. Host slots
are saved, not controller serial numbers. Set **Second joystick** back to
**Off (use first pad's sources)** to restore the first pad's original PDL2/3 sources and button mapping.

Under **Paddle sources**, each paddle also has a **Mode**:

- **Joystick** keeps the normal stick response, including deadzone and square
  gate when both axes of the pair use this mode.
- **Velocity (hold position)** turns stick deflection into movement of a
  virtual knob. Releasing the stick holds the reached position. **Speed** is
  full-range travel per second at full deflection (0.1–4; default 1), and
  **Centre** returns that paddle to 128. The stick's deadzone and inversion
  still apply, independently for each axis.
- **Absolute (throttle)** maps the selected axis directly over 0–255, with
  inversion if requested, without deadzone, notch or square gate. Select a
  raw throttle axis or L2/R2 as the source, or use **Detect** to find it.

A pair with mixed modes treats its axes independently so moving a throttle
does not alter the adjacent stick's response. Modes and speeds are saved;
velocity positions start centred on launch. A source/controller/mode/inversion
change or disconnect resets the affected position. Pause, menus, loss of focus
and keyboard/mouse overrides stop velocity accumulation. Updates use host
elapsed time — the time of your hand, not the machine's — independent of the
speed menu and of the disk-loading burst; gaps over 100 ms are discarded
instead of producing a catch-up movement. These modes apply to physical
controller sources; keyboard and mouse retain their existing direct mapping.

**Sirius Joyport** is an optional Atari digital adapter for II/II+/IIe games
that explicitly support it. Start with **Atari: left socket** and select
Joyport in the game (Wavy Navy: Z, then S to start). The first controller
drives the left socket; **Second joystick** drives the right. Stick or D-pad
moves, A/B fires; keyboard arrows and either X/Z can drive the left socket.
Its D-pad/face buttons stop typing keys. Mouse and paddle position modes do
not apply. The rear analogue sockets are not emulated.

**Atari: right socket** forces the second controller. **Atari: centre (software selects)** lets
the game select a socket; its AN0 polarity follows the manual's prose/BASIC but
remains provisional because the manual's table contradicts them. Use a
fixed socket for Wavy Navy. On IIe, enable after boot to avoid the real
active-low inputs triggering self-test. Apple-key/Shift wiring is unavailable
while Joyport is active. The option is unavailable on IIc. A disconnected
game port must first be re-enabled in the Machine menu. Snapshots, rewind
and sessions restore the selector, contacts and game-port connection; old
states restore Joyport off.
[Hardware evidence and game probe](hardware/sirius-joyport.md).

**Bandits:** press Space when its introduction accepts input, then send
**Ctrl+@** (NUL; **Ctrl+2** on a US keyboard layout) to select Joyport in
play. Use **Atari: left socket**. Left/right move, A/B fires, and up activates
the shield. The historical Ctrl+Shift+P chord is the command palette in POM2;
plain Ctrl+P selects analogue controls. Both Asimov images passed the
[gameplay probe](hardware/sirius-joyport.md#bandits-gameplay-probe).

**Keyboard joystick (arrows, X/Z)** in that panel is off by default and
remembered between launches. Arrows drive PDL0/1 to the endpoints, with
opposite directions cancelling to centre; X fires PB0 and Z fires PB1.
Keyboard axes take priority over mouse and physical-controller axes, while
fire buttons combine with the other sources. PDL2/3 keep their normal routing.
Desktop X/Z follow the keyboard layout (including AZERTY); the browser uses
the physical X/Z positions. These six keys stop typing into the Apple II
while the mode is active. Ctrl/Alt/Super shortcuts keep their normal meaning.
Menus, text fields and loss of window focus release the keyboard joystick;
press the keys again after returning to the game. SNES MAX disables this
game-port mapping as well.

With a **SNES MAX** card installed, the first two mapped gamepads feed its
two SNES ports (D-pad, four face buttons, Select/Start and shoulder buttons).
They stop driving the Apple game port and keyboard shortcuts. Use **F1** and **Shift+F2**
for the kiosk menu and keyboard: the pads' Start/Select now belong to the guest.

The clickable **Apple Keyboard** selects the //c photo for //c, //c PAL and
//c+ machines, and the //e photo for other profiles. Both skins are drawn at the //e
photo's 2578 × 908 proportions, with their own clickable key positions. It lets
you type with the mouse and latch Shift, Control and the Apple keys (Option
on the //c). It is also handy for sending guest Ctrl+V,
which the host keyboard normally uses for clipboard paste.

And yes, you can print. Open **Devices → Printers & serial → ImageWriter II (printout)**, connect
a printer interface, and watch the dots appear on the page. The printer handles
text, graphics and colour, with PNG and multi-page PDF export. It prints at
its real speed in the machine's time: faster under the speed menu, stopped
while the machine is paused ([Speed, slow motion and pause](#speed-slow-motion-and-pause)).
The rate follows the font the program uses (draft 250, standard 180, NLQ 45
characters a second, half in bold); **Print speed** can make it instant or
slower. The line under the window's buttons says what the printer is doing,
or why it takes nothing (switched off, deselected, the Error light).

On the Epson FX-80 and RX-80, the same pin skips a column after firing
in high-speed double-density and quadruple-density graphics. For adjacent
dots at 120 dpi, use `ESC L` (mode 1). `ESC Y` (mode 2) uses the same
resolution but leaves gaps in a solid horizontal line.

Like the real printer, an `ESC c` from a program moves no paper: a short
printout with no form feed stays on the platen, and the next job prints
below it on the same sheet. Press **Tear off** between jobs to start each on
a new sheet (that button is POM2's, not the printer's); a sheet reaches the
tray and the print history when the paper moves past its perforation, at
Tear off, and when you quit. The printer's own **Form feed** button sits
with Print quality and Line feed and, as on the real one, works only with
Select off.

The paper and the program's page are two things, as on the printer. A
program can set its own page length (one-inch labels, a 20-inch form) and
its own top of form; the paper view marks where each of its pages begins
(blue) and where the print head is (red). **Paper kind** (Printer settings)
is fanfold by default, endless; you can give it a stack of so many sheets,
or feed cut sheets. When the paper runs out the Error light comes on and
the printer stops, holding what it has: press **Load paper**, then tick
**Select**, and it goes on where it stopped. Each pin prints a round dot the size of the
ImageWriter II's wire, as on paper; **Dots: Square** (Printer settings) gives
the sharper square cells of earlier versions. **Make the Apple II wait for the printer**
(Printer settings) turns on the printer's handshake with every card that has
one — the Grappler+ and the parallel cards' BUSY, the serial cards' and the
//c printer port's DTR: the Apple II then waits for the paper, as it did.

### Load and record a cassette

Open **Devices → Storage → Cassette deck**. On II/II+/IIe, load `.aci`,
`.wav`, `.mp3`, `.ogg` or `.flac`, then press PLAY. A program tape displays
**ARMED - waiting for READ** until the guest polls the cassette input at
`$C060`; pressing PLAY alone does not consume the leader. PLAY carries on
from where the tape stands, as a deck does: STOP then PLAY reaches the next
program of a multi-program tape, and REW (or loading the tape again) goes
back to the start. The //c family
has no cassette port: its `$C020`/`$C060` accesses serve other hardware and
do not record or start program-tape playback.

Program WAV input supports PCM 8/16/24/32-bit and float32, including
WAVE_FORMAT_EXTENSIBLE forms. MP3/OGG/FLAC inputs
are decoded into program pulses. Streamed background audio is a separate
internal deck mode and cannot be embedded in a session.

Guest writes to the cassette output are captured automatically. The deck's
REC control clears the previous capture for a new recording. Save writes
captured output as ACI or WAV and replaces the destination once the export
is complete. If two exports use the same path, the last replacement wins
and the file contains one complete capture. Reset preserves tape position and the capture
buffer. Machine rewind takes the recording back with the machine (the
capture is cut to the rewound frame); `.pom2snap` does not restore tape
state; a
`.pom2session` (v7 or later) does include program-tape position and recording state.

## Controls

| Key or action | What it does |
|---|---|
| **Alt+Enter** / Alt+keypad Enter | Switch between fullscreen with mouse capture and the windowed interface with a free pointer |
| **Ctrl+Alt+G** / middle mouse button | Toggle mouse capture for an installed Mouse Card |
| **F1** | Shortcut help for the focused window. Game menu in fullscreen. |
| **F2** | Change a floppy disk without rebooting, in the window or in kiosk mode. |
| **F3** | Pause or resume emulation outside Disk Commander |
| **F4** | Outside Disk Commander, switch between 1× and the last non-normal speed |
| **F5** | Run to cursor in the focused desktop debugger. In the browser, use the button or **Ctrl+Down**. |
| **F6**, held | Outside Disk Commander, rewind while Record is enabled and history is available |
| **F7** | Step one instruction in the focused debugger. **Shift+F7** steps back and **Ctrl+F7** runs back to the previous breakpoint. |
| **F8** | Step over in the focused debugger |
| **F9** | Save a screenshot |
| **F10** / **Ctrl+Alt+F** | Switch between fullscreen and the windowed interface |
| **F11** | Soft reset / Ctrl-Reset |
| **F12** | Hard reset |
| **Ctrl+Shift+P** | Open the command palette |
| **Ctrl+V** | Paste the host clipboard into the Apple II |
| Left / right Alt | Open-Apple / Solid-Apple, when enabled |
| Enter / Backspace / arrow keys | Return / left arrow / Apple II arrows |
| Delete (forward; fn+delete on a Mac) | DELETE ($7F) on a //e or //c — a ][ / ][+ has no such key |
| Alt+key | Open-Apple / Solid-Apple + that key (AppleWorks commands) |
| Ctrl+A…Z | Apple II control characters; Ctrl+V is intercepted for paste |

Both reset keys preserve RAM. F11 also preserves A/X/Y; F12 clears them.
Use **Machine → Cold boot (wipe RAM)** for a fresh power-on memory state.

**F2** opens **Change disk** in the windowed interface and in kiosk mode.
The selector shows the active or recently used floppy drive and its mounted
image. For a two-disk set, press **Enter** to insert the other disk. For larger
sets, pick a disk with the arrow keys, then press **Enter**. Use **Choose
another image…** to search the library for images compatible with the
selected drive. **Esc** or **F2** cancels. Inserting a disk preserves the
machine's previous running or paused state.

A Mouse Card normally belongs in **slot 4** on a //e: slot 3's internal
80-column firmware can hide it from guest software. **View → Capture mouse**
also controls capture. Switching away from POM2 releases the pointer; clicks
on POM2 menus and panels stay with the interface.

### Fullscreen evenings

Fullscreen is POM2's **kiosk mode**: the Apple II picture fills the view,
without the desktop panels. Switching views leaves the emulated machine running.

In kiosk mode, **F1 / gamepad Start** opens the game menu to change disks,
restart or exit. **Shift+F2 / gamepad Select** opens the live on-screen keyboard. Navigate
with arrows or the D-pad, confirm with Enter / A, and go back with Esc / B.
During play, **F3** pauses or resumes, **F6** rewinds if recording is enabled,
and **F11 / F12** reset. **F4** changes speed and **F9** captures the Apple II
screen even with a menu open. **F10** and **Ctrl+Alt+F** return to the windowed
interface. **Alt+F4** quits.

```bash
POM2 --kiosk "my-game.dsk"
```

Kiosk sessions leave your saved settings and window layout alone. Disk images
can still receive game saves.

## Choose your Apple II

From the original ][ to the //c Plus, choose a profile in **Machine → Profile**.
NTSC profiles run at about 60 Hz; PAL profiles at about 50 Hz. Pick the machine
and timing your software expects, especially for demos.

| Machine | CPU | CLI preset |
|---|---|---|
| Apple ][ (1977) | 6502 | `ii` |
| Apple ][+ (1979) | 6502 | `ii+` |
| Apple //e Unenhanced (1983) | 6502 | `iie-u` |
| Apple //e Enhanced (1985) | 65C02 | `iie` |
| Apple //c (1984) | 65C02 | `iic` |
| Apple //c Plus (1988) | 65C02 | `iic+` |
| Apple //e Unenhanced PAL | 6502 | `iie-u-pal` / `frenchtouch` |
| Apple //e Enhanced PAL — first-launch default | 65C02 | `iie-pal` |
| Apple //c PAL — Le Chat Mauve | 65C02 | `iic-pal` / `chatmauve` |

The default //e Enhanced PAL has Grappler+ in slot 1, Mockingboard in slot 2,
Mouse Card in slot 4, SmartPort in slot 5, Disk II in slot 6 and Le Chat Mauve
in slot 7. Slot 3 is empty; extended 80-column memory uses the AUX connector.

On IIe profiles, a storage card in slot 3 cannot boot through its slot entry
after reset: the motherboard's 80-column firmware owns that ROM page. Use
another slot. The //c family forces its built-in devices, including SmartPort
in slot 5 and the 5¼-inch controller in slot 6, over saved expansion choices.
The //c+ adds its physical Sony drives; //c PAL also forces its RGB adapter.

**Devices → Slot Configuration** lets you change cards and mount or boot disks.
For 1.44 MB MOOF or ProDOS `.po`/`.2mg` images on an Apple IIe, select
**Apple II 3.5 Disk Controller Card (SuperDrive, 1.44 MB)** (`--slot N=superdrive`) in a
free slot, then choose a 3.5-inch media unit and mount the
image. The card provides the ProDOS block interface and accepts 400K/800K GCR
and 1.44 MB MFM images. The 1.44 MB path emulates the card's block service;
direct programming of the original SWIM chip and execution of its 65C02 ROM
are not implemented. The regular SmartPort/Liron and //c+ Sony drives reject
1.44 MB MFM media. Like the real card, it takes two drives: a configuration
saved with more units comes back with two, and a disk in a bay past them
stays where it was, listed as "Not reachable on this card" so you can move it
(a saved session keeps the count it was saved with).
For CFFA3000 storage, choose **CFFA3000 (SmartPort)** (`cffa3`) in a free slot (usually slot 7) and
assign images to its eight SmartPort bays. To use its floppy role, configure
Disk II in another slot (usually slot 6) and mount the floppy image there.
The CFFA3000's CF/USB file browser and automatic virtual-slot assignment
are not emulated. Floppy Emu remains a separate device with its own panel.
**Tools ▸ ADTPro Server** copies whole disks between this computer and an
Apple II running the ADTPro program, serves one or two files as disk drives
of that Apple II (VSDrive), and can start ADTPro on an Apple II that has no
disk at all. A bar at the top stays in view: the state, **Start the server** /
**Stop the server**, the progress of a copy with the time left, the error and
what to do about it, and a disk just copied. Below it, three numbered steps:

1. **Connection** — which cable: **Serial** (a Super Serial Card or a //c
   port; a USB-to-serial adapter on this computer), **Ethernet (network)** (an
   Uthernet card) or **Cassette (audio cables)** (two audio cables to the
   cassette sockets of a II, II+ or //e); and which Apple II: **A real one**,
   or **The one inside POM2**. For a real Apple II on Ethernet, **Who may
   connect** has to be chosen before Start: ADTPro has no password, so serving
   the local network is your decision; the address to type on the Apple II is
   shown once the server runs.
2. **Disks on this computer** — the folder the Apple II sends disks to and
   receives them from (a disk image dropped on the window is copied there),
   and optionally Drive 1 and Drive 2.
3. **On the Apple II** — one task at a time: start ADTPro, copy a disk each
   way, use the drives. For a real Apple II it gives the keys to type; for the
   Apple II inside POM2, once it shows the ] prompt, the **Start ADTPro on
   the Apple II in POM2** button starts the server, types the keys and sends
   ADTPro itself (serial or cassette).

While the server runs, steps 1 and 2 shrink to a summary; **Change the
settings...** stops it after asking. A green check on a step means it is
ready; an amber mark says what is missing.

None of this has been tried on a real Apple II yet; the window says so too.
The same server runs from a terminal as `pom2_adt` (`pom2_adt --help`).

To serve VSDrive volumes, put a Super Serial Card in a free slot (slot 2 is
the usual choice), open **Tools ▸ ADTPro Server** (or the **ADTPro Server...**
button in the Super Serial panel), choose **The Apple II inside POM2**, give one or
two ProDOS-order volumes (`.po`, `.hdv`, or a `.2mg` in ProDOS order) as Drive 1 and Drive 2, and start the server. POM2 then serves
the ADTPro VSDrive block protocol locally on that card; the Apple II program
still needs a VSDrive driver, such as the one in A2 File Cmd. Writes go to
the selected image files unless the file's **Protect** box is ticked. Stop the server before
changing their paths; a volume it serves cannot be mounted in a drive, nor the
other way round. Ordinary desktop settings remember the selected paths
and restart an enabled VSDrive host on the next launch. This is separate from
`.pom2session`: a session saves every Super Serial Card, VSDrive running or
not, but never the VSDrive host itself — the restored card comes back as if
its cable had been pulled, and the host serves it again when its settings say
so. A block request the guest had in flight then times out, as when the host
goes away ([session format](session-format.md#the-cable-is-unplugged-kinds-42-44-serial-kind-7)).
Some standalone French Touch programs, such as MAD EFFECT, address the
Mockingboard in slot 4 directly. DIX's loader scans for the card; the
slot-4 //e configuration is a recorded validation setup, rather than a
universal requirement. DIX does not start without a Mockingboard: every //c
profile comes with a Mockingboard 4c on its internal connector, silent until a
program uses it. Slot Configuration removes it, and the removal is kept.
The //c family's built-in devices are locked to their hardware
positions. Profile changes reset the machine and remount disks where possible.
When no main ROM of its list loads, a profile change is refused and keeps the
current machine and its configuration.

On an Apple ][ or ][+, select **Videx Videoterm** in slot 3. Set **Primary
character ROM** or **Alternate character ROM** to an installed character
set or browse for a raw 2 KiB ROM file. Use **ROM Status** for missing
sets. Choose **French** for accented letters such as é. Then
select **Apply** to cold-boot with the new character sets. Clear a path to
restore the stock set for that socket. Use `PR#3` to switch to the card's
80-column display.

At power-on, the supplied ROMs choose boot devices in this order:

| Machine | Automatic boot |
|---|---|
| Original Apple II | No disk autostart in the original ROM |
| II+ / unenhanced IIe (NTSC or PAL) | Slots 7 → 1, requiring the older four-byte boot signature |
| Enhanced IIe (NTSC or PAL) | Slots 7 → 1; HDV cards qualify too |
| //c (NTSC or PAL, SmartPort-capable ROM) | Internal S6D1, then SmartPort S5; no automatic S6D2 attempt |
| //c+ | Internal Sony, connected external Sonys, external SmartPort, then first 5¼-inch drive |

The Drives window groups controllers and their drives; its row order is not
a per-drive boot sequence. **Insert + boot** (Disk Library) or **Insert and boot** (a drive's file
picker) selects the mounted controller.
If its firmware cannot select the requested drive or unit, POM2 reports why;
on //c+, booting an external SmartPort image requires ejecting Sony disks first.

## Explore the hardware

POM2 aims at the real hardware. Measurements, datasheets, Apple's documents and
ROM disassembly outrank other emulators such as MAME and AppleWin, which remain
useful references, and regression tests pin CPU and device behaviour. The interface leaves room to explore the cards that made
these machines so versatile.

| Area | Available hardware and tools |
|---|---|
| **Video** | Text, lo-res, hi-res, double hi-res and 80 columns; composite NTSC, AppleWin NTSC, monochrome, Video-7, Le Chat Mauve RGB, Videx Videoterm on a ][ or ][+, Videx UltraTerm, E-Z Color (TMS9918A) and VidHD Super Hi-Res on a //e |
| **Memory** | Language Card, IIe auxiliary memory, RamWorks III up to 8 MB, Saturn 128K and Slinky 1 MB expansion |
| **Sound** | Speaker, cassette, Mockingboard A/C, //c Mockingboard 4c (one 6522), Sound II with SSI263 speech, the MEGA Audio's Mockingboard (FPGA 6522, interrupt one cycle late), Phasor with dual SSI263AP, an SSI263 speech card, Echo+ TMS5220C, the A.L.F. Apple Music II (`alf`, three SN76489: left, right and middle), the Mountain Computer MusicSystem (sixteen digital voices; two cards, `mcms1` then `mcms2` in the next slot), S.A.M. DAC, the MEGA Audio's four-DAC S.A.M. (`megaaudio_sam`) and Ediciel Porte Parole (MEA8000, French speech, slot 4); stereo mixing and mono output |
| **Storage** | Disk II, Sony 3½-inch mechanisms, SmartPort, Liron, ProDOS HDV, CFFA 2.0, CFFA3000 SmartPort HLE, SuperDrive, DAN ][, Apple II SCSI Card Rev C (two disks; needs its ROM, `roms/341-0437-a.bin`) and Floppy Emu |
| **Input and printing** | Mouse Card, joysticks/paddles, 4play, SNES MAX, Super Serial, CCS 7710 serial, parallel interfaces and ImageWriter II |
| **Expansion** | Z80 cards for CP/M (Microsoft SoftCard, SoftCard II and Premium SoftCard //e, PCPI Applicard, ALS CP/M Card), TransWarp, Zip Chip and FASTChip socket accelerators, clocks and Apple II Workstation Card |
| **Connections** | Uthernet I/II, FujiNet relay, TNFS disk downloads and a ProDOS host-folder volume |
| **Creative tools** | Paint Editor (HGR, DHGR, GR, DLGR), HGR Sprite Editor, AY Keyboard (a piano and PT3 / VGM / YM / MB1 / Electric Duet player on private AY chips synthesised like the Mockingboard's — no card needed, Tools ▸ AY Keyboard), screenshots and print exports |
| **Inspection** | Memory viewer, bank-aware debugger with symbols, conditional breakpoints, step over/out, source correspondence, profiling and history; OS-call trace; snapshots, resumable sessions and an optional AI-control HTTP API |

For card keys, firmware details and implementation notes, see
[CLAUDE.md](../CLAUDE.md) and [DEV.md](../DEV.md).

<details>
<summary>Networking and a few hardware boundaries</summary>

- **Uthernet II:** TCP/UDP use host sockets on desktop Linux, macOS and Windows.
  With `uthernet_allow_loopback=true`, `LISTEN` accepts local TCP clients at
  `127.0.0.1` on the guest's chosen port (1024 and up, except POM2's own listener ports: 1985, 6502, 6503 and any port configured for the AI control server, a Super Serial Card or FujiNet).
  These W5100 offload LISTEN controls remain local. LAN services can use
  Uthernet I or raw Ethernet modes with the built-in NAT rules below.
  Uthernet I and raw Ethernet modes need a virtual network, and every desktop
  build has one: libslirp where the package includes it (the ARM64, Raspberry
  Pi and Pi 400 Linux packages; for a source build, libslirp's development package — `setup_imgui.sh` tries
  to install it — and `-DPOM2_ENABLE_SLIRP=OFF` turns it off),
  and POM2's own built-in network everywhere else — Windows included. Both
  give the Apple II the same addresses (itself `10.0.2.15`, gateway
  `10.0.2.2`, DNS `10.0.2.3`, or simply DHCP), reach the internet and the
  local network, and do **not** reach programs on your own
  computer unless `uthernet_allow_loopback=true`. The built-in network
  carries IPv4/IPv6 TCP and UDP, DHCP, DNS records, IP fragments and ping to the gateway;
  it has not yet been run on Windows by the author.
- **Two POM2 instances on the same LAN:** with POM2 closed, add these plain
  values to `state.cfg` on each computer, then restart POM2:

  ```ini
  ethernet_backend=builtin
  uthernet_nat_forwards=tcp:0.0.0.0:6502:23;udp:0.0.0.0:6502:6502
  ```

  This publishes host TCP 6502 to guest TCP 23, and host UDP 6502 to guest
  UDP 6502. Adapt the guest ports to the applications you run. Both guests
  may retain `10.0.2.15`; connect to **the other computer's LAN IP**, port
  **6502**. Allow that port in the host firewall. `0.0.0.0` listens on all
  IPv4 interfaces; a specific LAN IP selects one interface. No rule publishes
  no port. This forwards IP services; it does not bridge Ethernet broadcasts
  or non-IP traffic. [Full rule syntax](dev/network-builtin-nat.md#the-built-in-virtual-network-builtinnatbackend).
- **FujiNet:** The macOS, Windows x64 and Linux x64 desktop packages include
  [FujiNet-PC Apple v1.5.2](https://github.com/FujiNetWIFI/fujinet-firmware/releases/tag/v1.5.2)
  and its CONFIG disk. POM2 relays SmartPort calls to that program. Use an II+ / //e profile, add the FujiNet card in slot 7,
  then open **FujiNet** and select **Boot FujiNet / CONFIG**. The button starts
  the TCP link and bundled program, waits for FujiNet to connect, then boots
  its first drive. The bundled program is copied to POM2's per-user data
  directory before launch so its configuration and SD card remain writable.
  A FujiNet board on USB cannot be used: no board firmware speaks the
  SmartPort-over-SLIP protocol (only FujiNet-PC does). The serial transport
  is for FujiNet-PC built with `SLIP_PROTOCOL=COM` on a crossed serial link.
  Linux ARM packages have no bundled FujiNet-PC binary because upstream
  supplies none; a separately built FujiNet-PC can still connect. The bundled program requires macOS 14+
  on Apple Silicon, macOS 15+ on Intel, or Ubuntu 22.04 compatible libraries
  on Linux x64. See `POM2 --help` for connection options.
  Desktop startup enables POM2's built-in `N:` network service by default.
  It serves plain HTTP pages, one at a time; raw TCP, TLS/HTTPS, SSH, JSON parsing and the full FujiNet
  network protocol set require the external peer's implementation. For that
  mode, disable the local service with `fujinet_builtin_network_slot<N>=false`
  in `state.cfg`, where `<N>` is the FujiNet slot number (for example
  `fujinet_builtin_network_slot7=false`). Disks, CONFIG and
  clock services still require the peer when local `N:` is enabled.
  The FujiNet panel's **Timeout (ms)** control adjusts local calls from
  50 to 5000 ms. Remote host/directory operations and mounted-image block I/O
  receive up to five seconds; a slow call can pause the interface while it
  waits for the peer.
- **VidHD:** Super Hi-Res (a program turns it on through `$C029`), the
  IIgs text, background and border colours (`$C022`, `$C034`, followed line
  by line, so a program can split them down the screen) and double hi-res in
  black and white, on a //e. **Devices ▸ Graphics cards ▸ VidHD Control
  Panel** mirrors the card's own panel while one is plugged: Monochrome,
  Video Mode, Show Scan-lines and Wide Borders are kept by POM2; Text,
  Background and Border are the card's registers, so a program may change
  them, and they return to white on black when the machine is switched off.
  Video Modes HDTV and NTSC/PAL draw the Apple's modes in your own display
  mode (the card's artifact rules are not known); HDTV Black & White draws
  in grey; IIGS paints lo-res in the IIgs colours. Ctrl-6 can open the
  panel, as on the card: tick it in the panel. Not modelled: the card's
  extended text modes (80x45 and up) and its text firmware.
- **Workstation Card:** Apple's firmware boots and passes its diagnostics.
  A LocalTalk network and AppleShare netboot are not implemented.
- **//c and //c+:** SmartPort units are supported; the //c+ also boots through
  its internal Sony drive's IWM/MIG path. A UniDisk answers its block
  protocol; with `roms/unidisk.bin` installed its own 65C02 also runs code that
  a program downloads into the drive (Liron card only).
  A real //c with the original 16 KB ROM (ROM 255) cannot reach a UniDisk 3.5
  at all; on that ROM POM2 serves its own boot page so a 3.5-inch or hard-disk
  unit in slot 5 still boots (Boot from the Disk Library or Slot Config).
  On such a //c the SmartPort panel and Internal Disks & Media say so in dim
  text while a unit holds a disk: "A real ROM 255 //c cannot reach a UniDisk
  3.5 (Apple added it in ROM 0). POM2 serves its own boot page here."
- **Drive counts:** Apple supports two UniDisk 3.5 drives per interface card
  or //c (or one UniDisk 3.5 and a Disk IIc on a //c), and at most three
  external drives on a //c+ — 3.5-inch drives first, the 5.25-inch drive last.
  POM2 lets a chain carry more units (up to 14, as modern SmartPort devices
  do); the order on the cable is Apple's.
- **Liron (UniDisk 3.5 interface card):** it drives intelligent UniDisk 3.5
  drives (and SmartPort hard disks) only, like the real card. A plain
  Apple 3.5 Drive needs a //c+ (or, on real hardware, the 1991 Apple II 3.5
  Disk Controller Card); in POM2 it is the //c+'s Sony drives. A Liron bay
  with no disk is no drive: the guest numbers only the bays holding a disk,
  in bay order, when it boots — one disk in bay 5 is unit 1, S5,D1, and boots.
  A disk put into an empty bay is seen at the next scan. A disk taken
  out keeps its unit offline until then. Ctrl-Reset alone keeps the
  assigned numbers. Reboot to scan the bays again. The panels keep
  showing bay numbers.
  With a Super Serial Card and a Liron installed, access `$CFFF` before
  selecting the other card's ROM. Otherwise both can drive `$C800`.
- **Compatibility:** some protected games require older II/II+ hardware.
  Mouse positioning can drift in A2DeskTop / MGTK. Use the issue tracker for
  reproducible problems, including the image format and selected profile.

</details>

## Draw: Paint, sprites and text pages

In **Tools**, the Paint Editor, Text Editor, HGR Sprite Editor, Speaker SFX editor and AY
Keyboard appear under **Creative tools**, directly below the command palette. In the **Debugging** section,
the **Memory** submenu appears after **Watch**, directly above **Memory Heatmap**.
**Beam Inspector**, **Page Inspector** and **Disk Inspector** follow the heatmap.

Picking a page or a mode in the **Paint Editor** or the **Text Editor**
chooses the page you edit; it never changes what the Apple II screen
shows, which stays the running program's. To see the page you edit, tick
**Keep this page on screen** (Paint: **View** menu; Text: **Keep on
screen**). Untick it, or close the window, and the program's own display
comes back.

### Paint Editor

In **Paint Editor**, right-click a swatch to choose the right-button colour
(marked with a dot). Drag near the canvas edge to scroll while drawing.
**Paste** and Ctrl+V start at the top left of the current selection, or at
the page origin if you cleared the selection or changed pages.
HGR colour strokes replace both dots in a colour pair. Each mode and page
keeps its own undo and redo history. The modes share Apple II memory, so
a conflicting undo or redo stops before writing anything. Undo the intervening
edit in the other mode first, or press Ctrl+Z again: the step is undone where
the page still shows it, and what was changed since stays (a Sprite Editor
**Stamp to page**, or a running program's drawing, has no undo of its own).
In DHGR and DLGR a change in main memory leaves the matching auxiliary
byte eligible for undo or redo, and vice versa.
Replacing an existing file keeps its exact name. For a new raw file,
Paint adds the page tag unless you supply a valid one. For example, on
HGR page 1, `trial#2` becomes `trial#2#062000`. If that file exists,
Paint asks before replacing it. Cancelling or failing a save leaves the
next suggested name based on the last successful load, save or PNG export.
For TrueType, drag the size or Ctrl-click it to type a value. Type one
character and choose **Fit to page** to centre its ink before stamping.
Before you stamp, switching between HGR and DHGR fits the character to
the new width. You can visit GR or DLGR and come back without losing
the fit. Click the canvas to position it manually.
Even a period can fill the page. The em size can reach 16,384 px for tiny
marks. The sample and grid use at most 128 px. Glyph bitmaps above four
million pixels (4 MiB) are skipped to keep the editor responsive.

The line under the page gives the position, and beside it the size of the
line, shape or selection you drag or of the clip you place, such as
`x= 10 y=120 [w=30 h=20]`. Both count the mode's own points: blocks in GR
and DLGR. A square on screen is therefore 15 x 30 in DHGR, whose points are
twice as wide as high. Hold **Shift** for a square or a circle; the tool's name changes to
**Square** or **Circle**. When a colour cannot light the dot under the
pointer, *lights x=* names the one it lights.

**Magnifier**, in the toolbar, shows two views: the page zoomed, where you draw,
and the whole page beside it, or under it in a narrow window (a very small one keeps the zoomed view only). A yellow frame marks
the zoomed part. Click or drag in the whole page to move there, and drag the bar
between the views to share the room. You draw in the zoomed view only, and a
floating paste or a shape being dragged shows there until it is on the page. The zoom
buttons and the wheel act on the zoomed view. The choice is kept from one launch to
the next.

A pasted selection replaces everything under it, its black dots included.
On HGR it is copied dot for dot, so pasting it an odd number of columns away
turns blue into orange and violet into green, as on the Apple II. Move it one
column with an arrow key to get the colour back.

The Paint Editor's patterns mix two colours. The pencil, the line, the
shapes and Fill paint the **primary** colour (left-click a swatch) where the
pattern is set and the **secondary** colour (right-click a swatch) where it
is clear. The secondary is black by default. Tick **None** to leave
the page as it is under the clear bits. The arrows button swaps the two
colours of the palette shown. The pattern strip shows each pattern in the two colours. On HGR a
dot alone shows the colour of its column, not white: odd dots are green or
orange, even dots violet or blue. So a white 25 % shows orange or green dots.
Tick **Shift** to move the pattern one dot and get its blue or violet twin.
Violet and green cannot share a byte with blue and orange, because a byte
has one palette bit. A mix of one from each pair is therefore made of whole
bytes, and the panel shows **Mixed by whole bytes**. The Eraser and the
right mouse button paint their colour solid.

The **Rows** pattern, next to 50 %, puts the primary on the even lines and
the secondary on the odd ones, as Blazing Paddles (Baudville) mixes two
colours: violet and orange mix line by line, at full width, without the
whole-byte texture. Below the patterns, the **Shades** row offers the primary
with white and with black at 25, 50 and 75 %, light to dark; for white or
black it offers three greys. Click one to take it. With **Rows** picked,
the Shades row offers instead the pair's six **four-ink shades**, light to
dark, as Blazing Paddles' textured hues: the primary still on the even lines
and the secondary on the odd ones, but each line now carries its own texture
of white or black dots, so a cell can hold four tints (green with white dots,
then orange with black dots, say). The texture stays fixed to the screen, so
strokes and fills join. With a colour and itself you get the shades of that
one colour; with **None** the odd lines are left as they are; **Shift** moves
the texture two dots. Click the outlined shade again for plain Rows. These
shades are HGR only. Tick **Greys** with a
black and white pattern to make it of dot pairs, which shows grey rather
than violet and green stripes. The last row, **Recent**, holds the last mixes
you painted with; click one to get it back.

On HGR and HGR2, **Lock phase** preserves the high bit of each destination
byte. Seven pixels share that bit. A different hue may appear when the chosen
colour needs the other phase. **Compare NTSC** shows the scanline before and
after a brush mark, shape or paste. The strips cover five adjacent bytes.
The totals cover the whole operation, including mirrored marks. The addresses
and hex values below the strips describe changes in that local window.

In **Tools → Paint Editor**, choose **Import** and set **Output target**
before applying the image. **Composite** offers the NTSC models. **Le Chat
Mauve (PAL / RGB)** uses the adapter’s HGR dot colours or its 16-colour palette
in GR, DLGR and DHGR. **Composite + Le Chat Mauve** scores both outputs for a
single page. Switch **Preview** between the two to inspect the same bytes.
DHGR uses 140 colour cells per line for the RGB and shared targets.
**Apply to page** uses the displayed decoder for the editor canvas.

The toolbar's colour / black & white button switches the Apple II screen and the
Paint Editor's canvas together; the editor's **View → Colour** changes the canvas
alone.

The Paint Editor's **Text** tool writes with the built-in 8x8 font, with the
running machine's own characters (**Apple II characters**), or with a font of
yours. The **Font** list holds them all: your **Recent** fonts (the last eight,
each with its settings; one whose file has gone shows "(not found)"), the
fonts that come **With POM2** (DejaVu Sans and DejaVu Sans Mono), **Load font
file...** and **System fonts...**. **System fonts...** lists the font files
installed on the computer: type part of a name (several words narrow it
down), move with Up/Down, and Enter or a click loads it; a line under the list
shows the selected font. You can also drop a `.ttf`, `.ttc`, `.otf` or `.bdf`
file anywhere on POM2's window: the Paint Editor opens on the Text tool with
it. A picture (PNG, BMP, GIF) holding a grid of characters is a font too: load
it, or drop it on the Paint Editor while the Text tool is selected.

A TrueType font has a **Size** (presets 8 to 32; the tooltip says how high the
capitals come out on the page) and a **Weight** (Light, Regular, Bold, or the
slider; raise it when thin strokes break up). For a picture you set the cell
width and height, the **First character** (shown as `65 'A'`), the **Code
page** of its upper half (Latin-1, or CP437 as the built-in font — the default
for a 256-character sheet), **Invert** and **Proportional**. A line in the
chosen font shows under the list, and **Characters...** shows everything the
font holds: click a character to add it to the text.

Click the page to place the caret and type: while the caret is there, the keys
go to the text and never pick a tool. The text appears on the page as it will
be drawn, and **Stamp** or Enter draws it, as one undo step (Ctrl+Z undoes it
from the keyboard); Enter on an empty line moves the caret down a line. Esc
clears the text, a second Esc lifts the caret. A character the font lacks is
drawn as the other case of the letter, the font's default character or "?",
and the panel counts them. The font and its settings are kept for the next
launch; if its file has moved, the panel says so once and goes back to the
built-in font. The lo-res pages (GR, DLGR) take no text. An OpenType font with
TrueType outlines loads; one with PostScript outlines (most `.otf` files) is
not read: the search shows it greyed, and loading it says why.

### HGR Sprite Editor

In **HGR Sprite Editor**, **Paste in Paint** opens a floating selection on
the chosen page. Move it with the mouse or arrow keys and click or press Enter
to place it. Esc cancels. Black is transparent. HGR sprites preserve their dot
pattern. Moving one dot can change the artifact colours, as on the Apple II.
For both HGR and DHGR, **Repeat** keeps the sprite ready for another stamp.
Each placement has its own undo. In HGR you can snap horizontally by 2, 7
or 14 dots. **Opaque** clears the holes in an HGR sprite. **OR**, **XOR**
and **AND** combine its dots with the background while keeping the page's
palette bit. In DHGR the arrows move one colour pixel at a time.

To go the other way, select part of an HGR or DHGR page in Paint and choose
**Edit as sprite**. The selection becomes a new frame and the previous drawing
stays available. The editor rounds the width up to seven dots. It treats all
non-black pixels as one shape with one HGR palette or one DHGR ink.

**Frames** opens a strip of up to 64 shapes. Click a thumbnail to select it,
then choose **Edit frame**. **Duplicate** starts a variation of the selected
frame. **Onion skin** shows the previous shape in blue while drawing.
**Play** previews the shapes in order. **FPS** sets the tick rate, so a frame
with three ticks at 12 FPS stays visible for a quarter of a second. Choose
**Loop** for repetition or **Ping-pong** for a round trip. **Save set** and
**Open set** use a POM2 sprite project (.p2spr). The normal Save command still
writes the current frame as raw bytes. Undo histories stay in memory only.

In **Frames**, set **Pivot X / Y** on each pose. The orange cross marks
the anchor in shape pixels. **Bottom centre** is a useful starting point for
a walk cycle. Align each planted foot to the same anchor. Playback keeps the
pivot fixed even when the frame widths change. **Stamp** places the pivot
at the selected byte column and row on either HGR page, or at the selected
colour pixel and row on DHGR. Anything outside the page is clipped.
**Collision** shows a green rectangle. Enter its top-left corner and size
in shape pixels. The rectangle supplies data for your game to use.

Choose **Frames → Sheet...** to import a PNG, BMP or JPEG. Enter the cell
width and height, the offset of the first cell, and the horizontal and
vertical gaps. Choose light or dark artwork, or **Alpha only** for opaque
silhouettes. Adjust the threshold and inspect the numbered cells. By default
they run across each row. **Columns first** runs down each column.
Incomplete cells are ignored and widths are padded on the right to a
multiple of seven dots. **Replace frames** replaces the entire set and
clears its undo histories. **Cancel** leaves the set untouched.

**Tables...** exports HGR data for the current frame or the entire set in
ca65, ACME, Merlin or raw binary format. It shows the byte count before export.
Merlin labels are cut to 13 characters (`sprite_f0s0d` data, `…m` mask).
**Original** has no shift. **Seven dot offsets** uses phase X modulo 7.
**Fourteen colour phases** requires doubled HGR frames and uses X modulo 14
to preserve the colour of each dot pair. For both shifted modes, start at
byte column floor(X / 7) and allow one extra byte per row, even at phase zero.
Clip writes at column 40. Output order is frame, then phase, then the complete
row-major data block followed by its optional mask. Each mask bit set to one
keeps the corresponding screen bit. Apply (screen AND mask) OR data.
For a nonzero pivot or an enabled collision box, assembly also includes
a geometry label per frame, for example `sprite_f0_geo` (`sprite_f0g` in
Merlin). Read six signed little-endian 16-bit values in order. The first
two give the sprite origin relative to the pivot, followed by the collision
corner relative to the pivot and its width and height. Zero dimensions
disable collision. All six values are scaled for doubled sprites. Add the
origin offset before choosing a phase. The regular assembly export appends
`_geo` to the sprite label.

The binary file has no header or geometry. For DHGR use the regular **Export ASM** button
to get the two planes.

### Text Editor

**Tools → Text Editor** saves an 80-column page as two 1 KB files from the
same view of the page. `NAME#06AAAA` holds the main bank and
`NAME.AUX#06AAAA` holds the auxiliary bank. Keep the two files together and
select either one to load the page. Older 2 KB exports still load as
standalone files. If Save reports an error, the message identifies the
failed file and gives the backup path if the original could not be restored.

## Inspect and debug

### Debugger

The Debugger's **Assemble** tab (under the listing) accepts one 6502/65C02
instruction at a time. Stop the CPU, enter a hexadecimal address and a mnemonic
such as `LDA #$00`, then choose **Assemble and advance**. The byte preview uses
the selected CPU mode; out-of-range branches are rejected. Operands accept
`$hex`, `%binary` and decimal; four hex digits force absolute addressing.
The assembler patches the RAM shown in the listing, including visible
Language Card RAM at `$D000-$FFFF`. To patch visible system or supported
slot ROM temporarily, check **Allow ROM writes** (off by default).
Unchecking it blocks further ROM edits. **Restore all ROMs** removes
the patches. The original ROM files stay unchanged.
The assembler takes numeric operands, not loaded symbols or expressions;
it advances the patch address without changing the CPU's PC. See the
[assembler reference](debugger-banks.md#assemble-instruction) for syntax
and the effects on rewind/debugger history.

The disassembly distinguishes reads from writes on keyboard and paging
switches. For example, `LDA $C003` reads the keyboard latch and
`STA $C003` selects auxiliary memory for reads on a //e. The listing
also names the internal 80-column firmware and public BASIC.SYSTEM
addresses when that software's jump table is visible. Loaded symbols
take precedence.

The debugger also supports bank-qualified breakpoints and watches, such as
`aux1:$0800` or `lc2:$D000`, separate profiling/history for each code bank,
and source-line correspondence through `.p2map` files or a cc65 `.dbg`. Unqualified addresses
continue to match every bank. See [Bank-aware debugger](debugger-banks.md)
for run controls, bank names, symbol syntax and the source-map format.
A breakpoint focuses the Debugger. Each stop or step selects and centres the PC.
An amber triangle marks the PC, a blue background marks a separate selection,
and a solid red dot or hollow grey circle marks an active or disabled breakpoint.
Addresses, machine bytes, operands, immediate values and registers use distinct
colours. Narrow panels hide the byte column to keep the instruction visible.
Going up through code is a guess (nothing in the bytes says where the
instruction before an address began): the listing takes the longest run of
ordinary instructions, lets the PC, what the CPU ran and your breakpoints and
labels override it, and shows bytes it cannot place as `.BYTE`. The wheel and
Page Up / Down move along the lines already shown, so scrolling back returns to
them. After a patch or bank switch the next scroll uses the updated instruction
lengths. Shift+Up / Down moves the listing by one byte. When a line starts at the
wrong byte, right-click it and choose **Disassemble from here**.
Click another instruction to inspect its effective address and byte with the
current X and Y. A conditional branch at the selected PC shows whether it will
be taken. **Right** follows the operand, **Left** goes back one hop and **Tab**
returns to the PC. While stopped, **Right** on RTS or RTI follows the
return address from the current stack. **Shift+Left** uses the RTI frame
when the PC is on RTI and otherwise follows the caller's return address.
Active flags appear in green, grouped as NVZC BI D.
Use the checkbox in **Breakpoints** or the line menu to disable a breakpoint
and keep its conditions and pass count. **Symbols → Show loaded symbols**
hides or restores labels, including zero-page operands.

A second ring means both an all-bank stop and a bank-specific stop match.
Red means at least one is enabled. Right-click for separate conditions,
pass counts, enable switches and removal. The profile selector beside
**Go to** offers Classic, AppleWin, Semantic and High contrast. Operand
symbols are green, operators grey and source directives magenta.

The **PC** row previews the instruction on a private copy of the CPU view.
The cycle count includes branch and page penalties for that opcode. IRQ
entry, DMA and live peripheral responses are outside the prediction. The
last run or step count is measured. Changed registers and flags flash for
1.5 seconds, along with up to two changed bytes in unchanged mappings.

**Symbols** accepts up to 16 files. Toggle a file to exclude its names
from lookup, or use **Up** to give it priority. The first enabled definition
wins. **Reload changed files** checks timestamps while the debugger is
visible. Search by name and select **Refs** for possible references in
the current CPU view. Data bytes may also decode as instructions.
Sessions saved with paths preserve order and individual enable switches.

In the breakpoint's **Conditions** editor, enable **Expression** to use
`PC == entry && [table + X] == $42`. Names resolve when you apply the
condition. Registers A, X, Y, P, SP and PC take precedence over names.
Brackets peek at the mapped CPU byte without triggering I/O. Use decimal,
`$FF` or `0xFF` constants and unsigned 16-bit arithmetic. Operators include
`+`, `-`, `~`, `&`, `|`, `^`, comparisons, `!`, `&&`, `||` and parentheses.
Use **Let the first** to skip qualifying passes. For memory breakpoints
choose BPMR, BPMW or BPMRW and enter an inclusive range such as
`aux0:2000..3FFF`. This replaces the access mode of every watch in the range
and turns disabled watches back on, keeping their conditions and pass counts.
For a PC breakpoint (BP), enter one address or label. For a memory range,
an unqualified end uses the starting bank. A banked end must refer to the
same cell in that bank. Use `$200F` or `0x200F` to force a numeric address
even when a symbol has that spelling.

The [VS Code adapter](../tools/vscode-pom2/README.md) connects to a local
POM2 process to debug assembly by source line with a cc65 or POM2 map.

With the Debugger focused, **Step** (Space or F7) advances one instruction and
**Step Over** (F8 or Ctrl+Space) follows a JSR's return, including calls
with inline arguments. **Run To Cursor** (F5 on the desktop, or Ctrl+Down)
runs to the selected address in its bank. With a SoftCard Z80 holding
the bus, a plain Step advances the Z80; the debugger display and breakpoints
still describe the 6502.

### Memory viewer, banks and heatmap

**Tools → Memory → Memory viewer** shows memory as hex: every row starts with its
address and the bank it is in, as the Debugger names it (`main:$0800`,
`aux0:$0400`, `lc1:$D000`, `rom0:$F800`, `slot6:$C600`), then the bytes, then
the characters they are on the Apple II's text screen (inverse ones boxed,
flashing ones in a dim box). Choose what it reads: the **CPU view** (what the
6502 fetches at each address right now) or one bank (main RAM, an aux or
RamWorks bank, a language-card bank, the ROM, a card's ROM). **CPU** and the
boxes beside it do it in one click, in Hex and in Code: **Main** or **Aux** for
the RAM, **LC1** or **LC2** for the language card, and **ALTZP** for the
auxiliary page zero, stack and language card. They combine as the switches of
the machine do; a second click clears one. In Code the banks chosen stand over
the CPU view. The wheel moves
three lines a notch. The arrows, Page Up/Down, Home and End move too.
In a one-row Hex window, Page Up/Down moves one row. Click a
byte to select it, drag for a range (its start, end and length show at the
bottom), double-click a byte to jump to the 16-bit address stored there
(Alt+← and Alt+→, or the mouse's back and forward buttons, restore the
address and bank). Fixed-width rows scroll horizontally if the window is
too narrow. The status line shows the selected byte's bank and value. Type
two hex digits (or press Enter) to change the selected byte: the CPU view
only, and never in `$C000-$CFFF` — the I/O page shows `--` because reading a
soft switch would flip it. Below `$C000`, Hex edits follow the CPU write
bank. If RAMRD and RAMWRT differ, the byte you see can stay unchanged.
Undo restores the byte replaced in the write bank. An edit targeting an
uninstalled RamWorks bank is refused. When assembling in the CPU view,
every byte of the instruction must have a valid target in the read mapping.
Changed bytes are highlighted: while running, for
a moment; stopped, everything that changed since the previous stop. Right-
click a byte for its breakpoints (BP / BPMR / BPMW), Watch, *Show in the
Debugger*, or *Show in a new Memory Viewer*. **Copy as hex** copies a byte
or a range and uses `--` for unreadable bytes. **Code** turns the window into
the Debugger's own listing, with a breakpoint gutter (`*` on, `o` switched
off) and a menu of its own, which stays where you put it. Double-click an instruction to follow its operand, or press Right
or Enter. Left returns to the instruction, and Tab goes to the PC.
**Shift+double-click** opens the operand in a second Code window so you can
keep the caller in sight. Use the horizontal scrollbar to read long labels
in a narrow tab. **Tools → Memory → New Memory Viewer** opens another one (up to eight), each with
its own place, bank and view. Its title shows Hex or
Code; with a bank chosen, the bank alone in Hex (`aux0`) and `Code aux0` in
Code, so you can identify it among docked tabs. The windows return to their
saved positions at the next launch.

**Ctrl+G** focuses Go to. **Ctrl+F** opens Find, with **Find next** and
**Find previous** for hex bytes or Apple II text. On macOS, use **Cmd**.
Find searches the bank shown, in Hex and in Code.

In **Hex**, open **Compare** and choose **Capture bank** or **Capture
selection**. Run or step the program. The button shows how many bytes now
differ from the reference. Blue highlights mark those bytes, and hovering
shows their old and current values. The arrows jump to the previous or
next difference. Each viewer keeps its own reference while you switch
tabs. If you change banks, the comparison resumes when you return to the
captured bank. To compare against a new snapshot, capture again. **Clear
reference** returns to the ordinary change highlights.

**Tools → Memory → Bank Viewers** opens a grid, a horizontal bar or a vertical bar of
the CPU address space. Each opens in **Regions** by default. Switch between **Read banks**, **Write banks** and
**Regions** in each window. One grid cell represents a 256-byte page. A
contrasting corner shows the other access direction when its colour differs.
Hover for both bank names, or click to open the address in the Memory Viewer.
The PC and SP buttons jump to the instruction and stack pointer addresses.

Open **Memory Heatmap** while recording Rewind to follow the counters
through recorded frames. Keep the panel open. A frozen picture stays
fixed until unfrozen. Older frames outside the retained history show
an empty map. **View → Copy code/data CSV** copies one physical plane's
touched addresses, counts and flags (R read, W write, X executed, D DMA).
A byte with both X and W flags was executed and written during recording.

### Beam Inspector

In **Beam Inspector**, choose **Display + HBL** to inspect all 65 cycles
of a line, including horizontal blanking. The two lines above the picture
are the last two of vertical blanking. The two below are the first two.
Choose **Full VBL** for all blanking lines. Right-click a cycle to run to it.

In **Picture**, a white mark along the left or top edge indicates a video
switch taking effect inside a visible line. With **Beam view** on, the
picture can change at the beam where two frames meet. That join alone
leaves no white mark. Use **Display + HBL** or **Full VBL** to check the
exact cycle of a switch during blanking.

The **Beam Inspector** also names each line's **colour burst** — the four
states after horizontal sync that tell a composite monitor to decode colour,
which TEXT cuts — and what the selected monitor does with it: the line under
the mouse (else the line the top edge reads) in the readout, a summary of the
frame under it (vertical-blanking lines included), and, with **Burst** ticked
in its toolbar, a strip beside the mode column that is blank on a normal line
and marked by shape everywhere else (the **Legend (?)** tooltip explains the
marks). The monitor model is fitted to one monitor. The burst control,
strip and readouts appear only when composite colour decoding applies.

### Page Inspector

**Tools → Page Inspector** shows the video pages as the machine holds them,
live and read-only: it never writes a byte or a soft switch. It opens with
two pages side by side, the page on screen and the page not displayed (the
other page of the same mode, where a double-buffered program draws its next
frame). Use the A and B selectors above their respective images to follow either page or
choose any HGR, GR, DHGR, DLGR or TEXT page. With **Split** enabled, select
**Stack vertically** to put A above B.
The orientation is saved with personal layouts and between sessions. Untick **Split** for one page; the choice is remembered. Hover a
page for the address, bank and value of the byte under the mouse. In split view,
a cross marks the same screen position on both pages. The tooltip shows both
memory locations and values, including the MAIN or AUX bank for each. **Zoom**
fits each image to its column width or enlarges it 1x to 4x. Scroll down
to reach the options in short windows. The Paint Editor is a separate tool:
it edits pages and does not monitor them.

### Disk Inspector

**Tools → Disk Inspector** draws a mounted disk as concentric rings.
Track 0 is at the rim. WOZ images show quarter-tracks, while sector and
nibble images show the whole tracks reconstructed by the emulator. Each
turn starts at the top and runs clockwise. Hover over a ring to read its
track, angle and number of flux transitions in that slice. The colour scale
runs from dark blue (zero) to pale gold (50 or more). With **Formats** ticked
(the default on a 5.25-inch disk), what DOS 3.3 could not read is drawn in orange
(non-standard) or red (damaged); hover it to see why. The fields of Broderbund's
RW18 format (*Prince of Persia*, *Airheart*), DOS sectors behind altered marks and
the 10-sector disks of SSG and Nibbles Away II are named there, with their
track and sector. Untick **Color** for
grayscale. **Show head** marks the head track with a ring and its angular
position with a coral dot. A tilde marks an angle estimated from the nibble
cursor. The head updates live. **Refresh** captures writes to the surface.
The **Disk Commander** button at the bottom opens the selected drive in that
window. Choose **Import file…** to copy a host file into a writable raw or
2IMG disk with a single DOS 3.3 or ProDOS filesystem. On ProDOS, open the
destination directory before choosing the file. The same file types and
`#TTAAAA` tags as the disk command-line tools apply, and a text Applesoft
listing with a `.bas` extension is tokenized. POM2 asks before replacing an
existing file. If the disk is mounted, wait for the motor to stop and guest
writes to finish before importing.

**View disk** shows the live surface or block activity for DOS and
unrecognised volumes. ProDOS floppies offer **View disk** and **Block map**.
ProDOS hard disks show **Block map**, including allocation and live access
in the same view. The block grid adapts to the available space, with the
colour legend below it. Hover a block to see what it holds, or click it to
highlight the blocks it shares with the same file. For 5.25-inch sector
images, **Refresh** rereads the saved allocation from the image.

The **Timing** tab appears when the selected 5.25-inch WOZ disk contains
recorded FLUX tracks.
Select **Timing** for the interval histogram and pick a quarter-track in **Track**. The
chart uses the mounted image's 125 ns ticks, includes the interval across
the end of the revolution, and counts intervals of 16 µs or more separately.
The vertical scale shows the count per bin. Hover a bar for its exact
interval, count and share of all transitions. **Refresh** takes a new snapshot
after writes. Use **View disk** to return to the head and density view.

**Head trail** (on by default) shows head movement as dim rings. Bright
arcs mark reads in blue and writes in red. On a 5.25-inch disk, POM2
matches transfers to recognised data fields and filters DOS address
searches. Custom loaders can give approximate results. On a 3.5-inch
disk, arcs indicate block transfers. The **fade** slider sets how long they last (three seconds unless you move
it, up to a minute; right-click it for three seconds again). They stop fading
while the machine is paused, and last as long on screen while a disk loads at
turbo speed. The same window shows 3.5-inch disks with both
sides side by side (one above the other in a narrow window). With
**Contents** ticked (the default) each sector has the colour of what it holds,
with the same legend as a hard disk, and the file under the mouse is named;
unticked, the disc shows its flux like a 5.25-inch disk. A WOZ or MOOF image
is drawn as it was captured; a `.po` or `.2mg` has no capture, so its sectors
are at their nominal place and its flux is what the drive writes for them (the
window says so). Both heads move together; the one in use is
outlined, the other dimmed. A SmartPort unit has no head of its own; its
head is placed on the last block it served and marked *Derived from block
access*. A hard disk (HDV, CFFA, SmartPort or Liron hard disk) shows a
**block map** instead: every block of the volume in order, in the colour of
what it holds (boot blocks, directories, bit map, indexes, programs, texts,
pictures, other files, free space; the legend counts them), brighter the more
varied its bytes. It lights up when it is read or written, with a faint tint
on blocks used earlier and a ring on the last one. Hover a block for its
number and the file it belongs to. A volume that is not ProDOS shows its
contents only.

Choose a drive at the top of **Disk Inspector**. **Drive in use** is the
default. It follows the drive or volume being read or written, and stays on
it when the machine stops using disks.

In **Devices → Storage → Internal Disks & Media**, expand a drive to browse for an
image, mount it or eject it. **Show unassigned units** reveals empty SmartPort
positions where you can choose a drive type. **Inspect** opens the selected Disk II drive in
the Disk Inspector. The boot button names the drive or unit it starts from.

The Disk II panel's **Magnetic transitions and head** section shows either
drive's quarter-track head position, transition density over a revolution and
a zoomed transition timeline. The angular cursor follows controller time.
Sector images display reconstructed flux rather than an original capture.

## Sound, serial and network panels

### Sound cards

**Devices → Sound → MEGA Audio** can install both Mockingboards at once,
alone or with the A.L.F. Apple Music II and four-DAC S.A.M. Hover to see
the proposed slots. Existing devices are reused and only free slots are
filled. Apply or discard pending edits in Slot Configuration first. Each
Mockingboard can be inspected from the submenu. These controls configure
the logical slots in POM2.

If you have a dump of the physical board’s $C800–$CFFF window, put the
2,048-byte file in `roms/megaaudio-slot4.bin` if slot 4 hosts the board
and is assigned to a MEGA Audio Mockingboard or S.A.M. For the A.L.F.
assignment use `roms/megaaudio-alf-slot4.bin` so a normal A.L.F. can
still run without the panel. Substitute the physical slot number. Supply
only one file per board. In the Apple monitor, enter `CFFF`, `C400` (for slot 4)
and `C800G` on separate lines, as described in the
[a2heaven manual, page 12](https://www.a2heaven.com/webshop/resources/pdf_document/18/86/3.pdf#page=12).
The firmware window is experimental. POM2 models a flat ROM and does not
implement undocumented FPGA control writes or EEPROM programming.
Use the Devices menu for configuration. A saved session includes the
supplied ROM, so bear that in mind before sharing the file.

Open **Devices → Sound → Mockingboard (VIA + AY state)** to inspect a sound driver. If several
cards are installed, choose the slot at the top. **Voices** shows the tone
period, tone and noise switches, and volume for all six voices. **Env** means
the AY envelope controls that voice's level. **IRQ & timers** shows each
VIA's interrupt pin, timer modes, and which flags are pending or masked.
**VIA** lists the register addresses and values. The Mockingboard 4c shows
one shared VIA for its two AYs. **AY registers** compares both banks.
**Bus** shows each AY's selected register and current command alongside the
write, reset and strobe counters. Sound II cards also have a **Speech** tab.

On a //c or //c Plus with a Mockingboard 4c, **Devices → Sound →
Mockingboard 4c: YM-style readback** selects the behaviour of the tone
registers during chip detection. Normally R1, R3 and R5 return their low
four bits. Enable this option for a board that returns the full byte
immediately after a write. Selecting the register again restores the
four-bit read. This setting leaves the sound generators unchanged.
Sessions retain the selection.

Open **AY Inspector** on the Mockingboard or Phasor panel. Select the slot
and chip. **CPU** shows the most recent writes, **Audio** the values at the
last mixer buffer boundary. The register table shows the last write cycle.
The noise shift register and envelope step follow the audio side.
**Freeze** holds the display while playback continues. Choose **All** or a
register and use **Copy timeline CSV** for the last 256 events per chip,
newest first. Register 255 denotes reset.

For SC-01A speech choose **Mockingboard Sound/Speech I** in Slot Configuration.
Install `roms/sc01a.bin` (512 bytes) through ROM Status before plugging the
card. Sound II uses the SSI-263 instead.

Click the toolbar speaker for **Master volume** (0–200%), **Mute** and
**Audio Mixer**. Right-click the speaker to toggle mute directly.

**AY sound chip** in Audio Mixer or Mockingboard selects either the original
AY-3-8910 sound (default) or the AY-3-8913 model based on die 90-32120 001.
Switching restarts the generators with the current register values. The
part that guest software detects still depends on the installed card.

In **Envelope A/B**, click **Capture 3 s** while the music plays, or **Freeze now**
to finish early. Select the socket, then click an R11, R12 or R13 write to place
the cursor on its bus cycle. The upper curve shows the 8910 envelope, the
lower curve the 8913 model. Zoom to inspect the length of the plateau at the
cursor. **Play 8910** and **Play 8913** audition the same socket from that
point to the end. Both models start from the captured registers with freshly
initialised generators. The optional 20 Hz filter applies to both previews.
Capture stops at three seconds of guest time or 65,536 writes, whichever comes first.
For the hardware comparison that motivated this tool, see
[Fenarinarsa and Grouik’s measurements on Digidream 2](https://www.fenarinarsa.com/?p=3183).

Select **Echo+ (TMS5220 + 2xAY)** in a free slot for the real Street
Electronics speech/music card. Its TMS5220C speech is distinct from the
**SSI263 speech card**. Both music chips and speech appear in the mixer.
If a program runs out of speech data, the card immediately accepts commands
again. A new Speak External command needs nine bytes before speech starts.

### Speech voice, drive sounds and MIDI

In **Audio Mixer → Speech chip voice**, **Automatic** plays recorded SSI-263
phonemes until the parameter ROM is available, then switches to the chip model.
**Help → ROM Status → Download missing ROMs** fetches it; **Import ROM
file...** there takes a copy of your own, `ssi263a.bin` or the
Appletini SSI-263A `.mem` table. The choice applies to every SSI-263 in the
machine. If you previously selected **Chip model** and the ROM is missing,
the mixer uses recordings and keeps your chip-model preference.

For drive sounds, the Audio Mixer's **Automatic** mode uses **MAME recordings for classic
Disk II drives** and **Virtual II recordings for //c-family 5¼-inch drives**
when you've supplied them. Without those recordings, it uses MAME. Automatic
mode keeps MAME sounds for 3½-inch drives; manual bank selection is available.

<details>
<summary>Use your own Virtual II recordings</summary>

In **Audio Mixer**, choose **Import sounds...**, enter your sound-folder path,
and click **Validate and use**. Restart POM2 to activate the recordings.
**Help → ROM Status → Virtual II recordings** shows which files POM2 finds in
that folder, including accepted `.wav` alternatives.

Required files, relative to that folder:

```text
lecteur/Disk Rotation.wav
lecteur/Move arm.aiff
lecteur/Disk Insertion.aiff
lecteur/Disk Removal.aiff
```

WAV alternatives to the AIFF files are accepted. The dialog lists missing or
unreadable files. Optional sounds include those under `interface/` and
`imprimante/Matrix Printer.wav`.

POM2 reads your recordings in place. They are user-supplied and are excluded
from release packages.

</details>

In **Audio Mixer → MIDI out**, **Record .mid** starts the exported timeline
at the first MIDI channel message or SysEx event. MIDI clock messages alone
leave the recorder armed. On the Passport card, a byte waiting during
BREAK starts transmitting when the program releases BREAK. In the timer's
frequency measurement mode, writing a new preset leaves the current count
unchanged. POM2 models the gates as fixed low. The desktop supports MIDI
output only.

### Mouse, serial, clock and network panels

**Mouse Inspector** shows where the host pointer is and, when a clamp range
is known, where the Apple mouse cursor is. Open **Details** for raw counters,
firmware fields and CSV logging. In **Phasor**, choose an AY under
**Registers** and optionally compare it with another chip. Registers with
different values are highlighted in the comparison column.

**Super Serial** shows the configured baud, handshake lines and byte
counters for each port. **Traffic** keeps the latest 256 bytes per direction
and can freeze the view, filter RX or TX, and show text or raw hex.

**Ethernet** shows active W5100 sockets with RX and TX queue occupancy.
Expand a socket to see its endpoints. **FujiNet** shows the timeout total
and a rolling rate while the panel is visible.

Without a Thunderware ROM, the ThunderClock+ card supports numeric
reads (`#`) and the rate commands `,` (64 Hz), `.` (256 Hz) and `/`
(2,048 Hz). The ProDOS TUT utility supports only 64 and 256 Hz. Text
formats and setting the time with `!` require the full Thunderware ROM.

For the CCS 7710 serial card, seven-bit receive formats strip the parity
bit. Select an eight-bit format when the program needs all eight bits.

### Call a BBS (Hayes modem)

To call a BBS from the desktop app, stop the listener and choose
**Communications** mode. In **Configuration**, enter a DNS name or IPv4
address in **BBS host** and set **TCP port**. The host defaults to
`127.0.0.1`. Leave raw mode off for Telnet. Click **Start Hayes modem**.
The guest can now call only that host and port. The connection uses
plain TCP. Speaker, carrier and duplex commands (M, L, C, F) are accepted and do
nothing. Carrier detect is always on (`&C0`, the factory setting) until `AT&C1` makes it follow the call; `A/` repeats the last command. **Stop modem** ends access and returns to listener mode.

In ProTERM 3.1, select **Hayes Personal Modem 1200** and **Apple Super
Serial Card**, enter the SSC slot (usually 2) and keep `ATX4&C0&D2`.
Choose **Dial → Quick Dial**, enter **1** and dial. Use **Open Apple-H**
to hang up. In a terminal, send `ATDT1` or the full destination, for
example `ATDT bbs.example.org:2323` followed by Return. To enter command
mode, pause one second before and after `+++` without Return. Use `ATO`
to resume or `ATH` to disconnect. The pauses are the Apple II's own time:
at a faster speed setting they pass faster, and a paused machine never
escapes. `ATS12=10` shortens the guard to 0.2 s; `ATS2=` changes the
escape character. The modem will not call POM2's own ports on this
computer (the AI control server, the telnet listeners, FujiNet) unless
`uthernet_allow_loopback` is set.

## Your disks and saves

Images are **writable by default**. Games can save scores and progress back to
them. Storage panels report pending, saving, saved or failed writes; disk writes
are saved automatically in the background.

If another program rewrites a mounted floppy or hard-disk image, POM2 saves
the guest's version to a separate `.guest-…` copy. This also covers a backup
or sync tool that preserves the image's size and modification date.

Enable **Write-protected** in a media panel or Slot Configuration, or right-click
an image in the Disk Library. This changes the host file's write permissions;
WOZ/2IMG header protection also applies. For a protected collection by default,
launch with `POM2_MEDIA_WRITE_DEFAULT=protected`.
This process policy disables file write-back; it is distinct from a disk's
physical write-protection flag. Some block controllers can still modify
their in-memory copy while write-back is disabled. Use the disk's
**Write-protected** control when the guest must see a protected medium.

If a disk still cannot be saved when POM2 closes — a full drive, a read-only
folder, a hard-disk image file that was deleted or moved, a file held open by
another program — the guest's disk is not thrown away: POM2 writes it whole to a
**rescue copy** named `<name>.guest-<date>-<time>` next to the image, or, when
that folder cannot take it, in the `unsaved-media` folder of POM2's user data
folder (`~/Library/Application Support/POM2` on macOS, `%LOCALAPPDATA%\POM2`
on Windows, `~/.local/share/POM2` on Linux). The image
itself is never touched. Copies that would have the same name get distinct
suffixes. The next launch opens a window listing each copy,
with a button that shows its folder; mount a copy to check it, then rename it
over the image to keep it. The command-line runner and the libretro core write
the same copy and report it in their log.

You can organise your own collection with these folders, in the folder POM2
starts from (on Windows, beside `POM2.exe`). On macOS and with an AppImage the
Disk Library lists only `disks_5.4/`, in the user data folder; open other disks
by dropping them or with **File → Insert disk and boot**.

```text
bundled_disks/  The ten disks shipped in release packages
disks_5.4/     Your 5¼-inch images
disks_3.5/     Your 3½-inch images
hdv/          Your hard-disk images
floppyemu/    Floppy Emu media (created on first run)
roms/         System and peripheral firmware
```

### Pick the right image and drive

For a dropped image or a positional CLI filename, POM2 chooses a controller
from the extension and geometry. The receiving loader then validates the
contents; appearing in the Disk Library does not guarantee that an image is
valid for the selected drive.

| Image | Automatic destination and limits |
|---|---|
| `.dsk`, `.do`, `.d13`, `.nib`, `.nb2`; 140 KiB `.po` | Disk II 5¼-inch. A raw `.dsk` of exactly 400 KiB, 800 KiB or 1.44 MB is routed to a 3½-inch controller instead. |
| `.woz` | The WOZ `INFO` disk type selects 5¼-inch or 3½-inch. Library lists offer WOZ to both drive types; the loader rejects a mismatch. |
| `.moof` | 3½-inch; 400/800 KiB GCR, or 1.44 MB MFM with SuperDrive. |
| Raw 400/800 KiB `.po`, `.dsk`, `.image` | 3½-inch. Ordinary SmartPort/Liron and native Sony mechanisms accept these GCR geometries. |
| Raw 1.44 MB `.po`, `.dsk`, `.image` | 3½-inch routing, but mounting requires a SuperDrive media unit. |
| `.2mg`, `.2img` | The header's payload length determines routing: 5¼-inch sector/nibble geometry, 400/800 KiB or 1.44 MB 3½-inch geometry, otherwise a block-aligned HDV volume. The Disk Library reads the same header (a header it cannot read falls back to the file size), so a `.2mg` is listed in the tab of the drive it routes to; one whose payload fits no drive is not listed, so use the drive's mount control for it. |
| Raw `.po` or `.image` larger than 800 KiB, other than 1.44 MB | ProDOS hard disk, up to 32 MiB (65,536 blocks), a whole number of 512-byte blocks. |
| `.hdv` | A nonempty, 512-byte-aligned hard-disk payload up to 32 MiB (65,536 blocks), including an 800 KiB image; the extension keeps it separate from a Sony floppy of the same size. |

The 3½-inch loader accepts raw block payloads, ProDOS-order 2IMG wrappers and
supported WOZ/MOOF captures. The loader itself does not read DiskCopy 4.2 headers or tag data. On the
desktop, however, a DiskCopy 4.2 image (`.dc`, `.dc42`, or a `.image` whose
header is DiskCopy's) that you drop, choose or name on the command line is
converted first into a local copy that mounts; a raw `.image` mounts as it is. GCR capture block mounts remain
write-protected; native IWM capture writes and SuperDrive MFM sector writes
follow the limits described below.

The Floppy Emu panel routes a selection by its emulation mode: Disk II,
external Sony on //c+, or intelligent SmartPort/Liron media. Its Favorites
menu reads `favdisks.txt` inside the configured SD folder; paths must stay
inside that folder. The `automount N` directive is parsed but does not trigger
startup mounting. See the [SD-folder instructions](../floppyemu/README.txt).

Native IWM drives write GCR WOZ/MOOF captures while retaining flux
timing and unrelated tracks/metadata. Header and file write protection still
apply. SuperDrive writes update existing CRC-valid sectors in 1.44 MB
MFM MOOF captures, preserving the rest of the track and container. GCR
SmartPort block mounts remain protected; use
`.po` conversion for block editing.

A disk image rebuilt by another program (a cross-assembler, a build script) can
be read again without a reboot: **Reload from file** in the Disk II panel, once
the motor and the guest's writes are idle.

### Share a ProDOS folder

Put files in `prodos_folder/`, then mount its **[host folder]** entry from the
HDV panel. It appears to ProDOS as `/HOST/`. Host modification times and
read-only permissions are reflected in the volume; ProDOS file type and aux
type come from extensions or portable `NAME#TTAAAA` names (`TT` is the file
type and `AAAA` the auxiliary type, both hexadecimal). For example,
`PIC#062000` is a BIN file loaded at `$2000`. The names `nulib2 -ee` writes,
such as `PIC#062000.bin`, are read the same way. A name tag is used on export
whenever an extension alone would lose either value; it survives copying the
folder between macOS, Linux and Windows. Enable **Convert host-folder
TXT line endings on next mount** to exchange ProDOS TXT (`$04`) files as CR
inside the Apple II and LF on the host. The option is off by default and
does not change binary files.

The generated volume has no boot blocks. Boot a separate ProDOS disk first,
then access `/HOST/` from that system.

Guest edits are held in memory until ejection or quit. Enable **Sync to host
folder (on eject)** in the HDV or SmartPort panel to save them; it is off by
default, and your choice is remembered. The panel reports pending
guest edits and the mounted text mode. Successful individual or bulk ejection
also preserves guest edits made while the save was in progress. If a host file changes during a mount,
the host version stays in place and the volume's version is saved in the hidden
`.pom2-conflicts/` folder. Repeated distinct conflicts get numbered copies;
review them manually. Conflict detection is conservative: a host file newer
than the mount is kept even if the volume still holds its original snapshot.
Files deleted by the guest are left on the host.
If a ProDOS file points outside the volume, sync reports the file and keeps
any existing host copy intact. A directory link outside the volume also
fails the sync. Files that were saved successfully during the same sync stay
on the host.

### Screenshots and settings

On desktop, screenshots and printouts go into POM2's per-user data directory:

| System | Data directory |
|---|---|
| Linux | `~/.local/share/POM2/` (`XDG_DATA_HOME` is honoured) |
| macOS | `~/Library/Application Support/POM2/` |
| Windows | `%LOCALAPPDATA%\POM2\` |

**F9** writes `screenshots/screenshot_NNN.png`, using lossless RGB PNG at the
renderer framebuffer's native dimensions. Numbering continues after existing
PNG and legacy PPM captures, including across restarts and regardless of
capitalization. If another export takes the same number, POM2 tries the next
number and preserves the existing capture. The capture contains the emulated
picture before the GL CRT effects, monitor artwork and interface are drawn.
The OpenEmulator GPU pipeline uses its CPU demodulation path for capture.
The PNG embeds versioned JSON under the `POM2` international-text metadata
key: POM2 version, machine profile, monitor/display-mode key, PAL/NTSC standard,
CRT enabled state and the resolved CRT parameters. These settings describe
the capture context; `gl_effects_applied: false` explicitly records that GL
post-effects are not baked into the pixels. Metadata contains no media paths.

The status message reports the saved path. In the browser, F9 writes into
the virtual filesystem and hands the PNG to the browser as a download.

Replacement ROMs can go in `roms/` under that directory. Firmware and other
third-party material have their own rights and notices; see
[THIRD-PARTY.md](../THIRD-PARTY.md).

Settings and docking layout use `state.cfg` and `imgui.ini` in the configuration
directory:

| System | Configuration directory |
|---|---|
| Linux | `~/.config/POM2/` (`XDG_CONFIG_HOME` is honoured) |
| macOS | `~/Library/Application Support/POM2/` |
| Windows | `%APPDATA%\POM2\`, falling back to `%LOCALAPPDATA%\POM2\` when the first directory cannot be created or used as a directory |
| Browser | `/persistent/` in the browser's IndexedDB-backed filesystem |

If no configuration directory can be used, desktop settings fall back to
`$HOME/.pom2_state` and the layout to `$HOME/.pom2_imgui.ini`; without HOME,
the fallbacks are `pom2_state.cfg` and `imgui.ini` in the launch directory.
When the normal layout destination is missing, startup attempts to copy a
legacy layout from `~/.config/POM2/imgui.ini` on Unix or the launch directory's
`imgui.ini` on Windows.

Layouts saved with **View → Layout → Save current layout as…** are files in
the `layouts/` folder of the configuration directory, one `.pom2layout` file
each, which can be copied to another machine; `_previous.pom2layout` there is
the arrangement **Previous layout** brings back. Without a configuration
directory, layouts cannot be saved and Previous layout lasts until POM2 quits.

Close POM2 before hand-editing `state.cfg`: settings are loaded at startup,
and a later save can overwrite edits made while it is running. The file is
line-oriented `key=value`, not JSON. A line starting with `#` is a comment;
`#` inside a value is ordinary text. Backslashes are escaped as `\\`, and
`\n`, `\r`, `\t` and `\s` represent newline, carriage return, tab and space.
Unknown keys are preserved. The 4 MiB limit applies both when opening the
file and when saving the encoded settings. A save above that limit leaves
the current file in place. When POM2 saves after a refused read, it moves
the unreadable file to a free `state.cfg.unreadable-…` name. To restore
default settings, keep a backup and move the settings file aside while POM2
is closed. **View → Layout → Mini-Apple II** (the first-launch arrangement) rearranges panels without
resetting machine or audio settings.

Ordinary startup settings remember media paths; they do not embed disk contents
or resume CPU execution. Use a [session archive](session-format.md) for that.
Desktop kiosk mode leaves settings and layout unchanged. When launched with
`--kiosk`, this remains true after returning to the windowed interface.

ROM searches prefer the per-user data directory, then locations relative to
the executable (including `../share/POM2/`), then the working directory and
its two parents. A per-user ROM override therefore takes precedence over a copy
beside the executable or in a checkout.

That directory order applies to each filename separately. Profile switching
tries its filenames in the following order, all under `roms/`:

| Profile | Main ROM filenames, first one that loads |
|---|---|
| `ii` | `apple2o.rom`, `apple2.rom` |
| `ii+` | `apple2p.rom`, `apple2.rom` |
| `iie-u`, `iie-u-pal` | `apple2e_unenh.rom`, `342-0135-b.64.rom`, `apple2e.rom` |
| `iie`, `iie-pal` | `apple2e.rom` |
| `iic`, `iic-pal` | `apple2c-32Kv0.rom`, `apple2c-16K.rom`, `3420033a.256` |
| `iic+` | `apple2cp.rom`, `apple2c-plus.rom`, `apple2c-32Kv0.rom` |

For example, a per-user `apple2.rom` does not override an
`apple2p.rom` found elsewhere for `ii+`; use the preferred filename for an explicit override.
A main ROM that is unreadable or invalid is skipped, with a line in the log,
and the next filename is tried. The change is refused only when none loads.
Character-ROM selection has its own profile order, overridden by a selected
character set. Without its own file, an Unenhanced //e uses the Enhanced //e's
set less MouseText, which is the same; a machine with none draws POM2's
built-in font. The PAL variants reuse their corresponding NTSC firmware
lists; timing comes from the selected profile.

## Command line

```bash
POM2 "my-game.woz"                          # mount and boot
POM2 --preset iic "my-game.dsk"             # choose a machine
POM2 --kiosk "my-game.dsk"                  # fullscreen
POM2 tnfs://host/path/image.po              # fetch, cache and boot
POM2 --snapshot-save session.pom2snap
POM2 --snapshot-load session.pom2snap
POM2 --session-save game.pom2session        # bundle supported machine/media
POM2 --session-load game.pom2session        # reconstruct the saved machine
POM2 --help                                # all options
```

TNFS URLs download to `tnfs_cache` beside `state.cfg` before the window opens.
The download needs no FujiNet card or external firmware. New downloads are
limited to 32 MiB and use a 60-second deadline; an in-flight request can delay
the deadline check. In a terminal, Ctrl+C requests cancellation; a second
Ctrl+C terminates the process. A failed download is logged and startup
continues without that disk.

The cache key includes host, port and path. A cached image opens offline
without checking for server updates. Guest saves follow the normal image
write policy and modify that local copy; they are not uploaded to TNFS.
To fetch a fresh copy, close POM2 and remove the corresponding cached file,
preserving any saves you need first. An image cached by 1.3.2 or earlier has
another kind of name and is no longer opened by its URL alone: the log names the
file, and `--tnfs-open-legacy` opens it with the URL. After a new download, the cache prunes
older entries toward a 512 MiB budget, but only images still exactly as they were
downloaded and in no drive: a disk the guest has saved to is never pruned.

Actions such as snapshot/session load/save, stepping and paste are submitted
in command-line order after startup settles. The first reported failure skips
remaining actions. `--step N` queues work without waiting for it to finish;
a following save is not guaranteed to capture the state after those N steps.
Paste likewise queues characters for the guest to consume.

`--load addr:file` and `--run addr` take hexadecimal addresses, including bare
digits: `--run 2000` means `$2000`. Binary loads below `$C000` target main
RAM regardless of guest paging; spans touching `$C000–$CFFF` are refused.
Language Card loads at `$D000` and above require readable/writable RAM and
are checked by reading back each byte. They are not transactional: a later
failure can leave earlier bytes changed. `--load file` without an address
takes it from the file name's `#06AAAA` tag (ProDOS type BIN, `AAAA` the load
address — CiderPress's convention, the one `pom2_dos33 get` writes): name the
assembler's output `PART5#066000` and it loads at `$6000`. A Windows path
(`C:\demo\PART5#066000`) is a path, not an address. A bank in the
Debugger's syntax may come first — `--load lc2:D000:part.bin`,
`--load aux0:2000:part.bin`: the bytes then go into that bank's physical RAM
whatever is mapped, write-protected Language Card and the other `$D000` bank
included, all or nothing ([banks](debugger-banks.md#loading-a-program-into-a-bank)).
`--run addr` sets the PC
and nothing else (A, X, Y, P, SP and the stack stay as the machine has them)
and starts the machine.

From the first `--session-load`, `--snapshot-load` or `--load` to the `--run`
(or `--step`) after it, the machine is held still: the restored program runs
nothing before the new bytes land and the jump is taken. A sequence that
ends or fails without a `--run` gives the machine back the way it was.

### Restart on every build

When you assemble a whole disk image, leave POM2 open beside your editor and
tick **File → Restart when a disk is rebuilt**, or start it that way:

```bash
POM2 --watch-disks demo.dsk
```

Each time your assembler rewrites `demo.dsk`, POM2 puts the new version in the
same drive and restarts, about a second after the last change to the file.
The Watch list and the machine's settings stay. The menu choice is remembered;
`--watch-disks` is for that run only.

**Breakpoints follow their labels.** With a symbol file loaded (Debugger,
Symbols tab, or `--symbols`), the restart reads it again:

- A breakpoint on a label, BPMR and BPMW included, moves to that label's new
  address with its conditions. The breakpoint list shows the label it follows.
- A breakpoint with no label is **removed**, as is one whose label is gone or
  whose condition names a symbol that is gone: its address means nothing in the
  new build. Put a label where you want a breakpoint to last.
- One on the hardware (`$C000-$CFFF`, or a ROM bank such as `rom0:$FDED`) stays.
- Without symbols, or when a symbol file cannot be read, no breakpoint moves and
  none is removed.

With **View → Advanced tools** on, the hammer to the left of the toolbar's power
button does the same restart when you ask for it, whether the menu option is on
or not. Power-cycle leaves the breakpoints where they are and does not read the
disks again.

- Every drive is watched, not only the first one. A disk rebuilt in drive 2 goes
  back in drive 2. When one build writes two disks, or writes one in several
  steps, there is one restart. If a tool deletes or empties the image during
  the build, POM2 waits for four consecutive checks with the same date and
  nonzero size once the file returns.
- The machine restarts from the slot you last booted by hand. After a power-on
  that found its disk by itself, it starts from the rebuilt disk if it can boot.
- An incomplete image is refused with a message and the old disk stays in the
  drive. The next build is taken as usual.
- What the program had written to the old version is not lost and never lands in
  your build: POM2 saves it beside the image, as `demo.guest-<date-time>.dsk`.
- POM2 looks at the file's date and size: a copy tool that restores the old date
  hides the new version.
- After `--session-load`, a drive that holds the session's own copy of a disk is
  not watched. Add `--session-reopen-disks` or `--mount`.
- A disk opened from an archive or a web address is a copy POM2 made; rebuilding
  the original is not seen.

To go straight to one part of a long production instead of starting from the
boot, use a session, as follows.

### A cross-development loop

Load a long production once, up to the part you are working on, and save a
session there (**File → Save session…**, or stop on a breakpoint first:
`POM2 megademo.dsk --break 6000`). Then, after every assembly:

```bash
POM2 --session-load part4.pom2session --session-reopen-disks --load PART5#066000 --run 6000
```

`--load PART5#066000` takes the address from the file name (see above).
`--symbols part5.lbl --source-map part5.rep` load an ACME label file and
report (or AppleWin `.sym`, VICE/cc65 labels, a cc65 `.dbg`, a `.p2map`) into
the Debugger before the first frame; `--break 6000` before `--run 6000` stops
on the part's first instruction with the Debugger open.

**The session's disks.** A session carries its disks, embedded as they were
when it was saved; loading it never opens an image file, so the same session
gives the same machine, on any computer. Two ways bring in the disk you have
rebuilt since — both a disk *swap*, as you would change a floppy: the drive
keeps the session's head position, motor, phases and sequencer, only the
medium changes, and its write-protect is the new file's. Both run in order —
restore, swap, load, run — with the machine held throughout, and both drop
the embedded copy they replace without writing it anywhere.

- `--session-reopen-disks`, after the `--session-load`: each drive gets back
  the image FILE it was reading when the session was saved. A session saved
  by a person (File → Save session, `--session-save`, HTTP `/session/save`)
  records that path, per drive. A file that is missing, unreadable or of
  another kind than the drive takes leaves that drive with the session's copy;
  the load still succeeds and the log (and the status line, and the HTTP
  reply) names the drive and the reason.
- `--mount sNdM:image` after the `--session-load` puts that image in that
  drive (it wins over the recorded path for that drive); for the //c Plus's
  own 3.5" drives, `--35-disk1/2/3` after the `--session-load` do the same.

Written *before* the `--session-load`, `--mount` and `--35-diskN` keep their
usual meaning: mounted at startup, then replaced by the session's own disks.
They serve every drive the drive rack mounts into — Disk II 5.25", SmartPort
3.5" and HDV units, HDV and CFFA cards, the //c's built-in drives — and the
//c Plus's on-board 3.5" drives. A drive swapped while the restored machine
was in the middle of a block transfer fails that transfer, as pulling a disk
mid-read does: the rest of the block reads `$FF`, a write still streaming
reaches neither disk, and the card's error tells the driver; the next call
reads the new disk.

**Where the guest's writes go.** With the session's embedded copy, a write
stays in memory and reaches no file: save another session to keep it. Once a
source file is reopened or mounted, the drive is an ordinary mounted disk:
writes go to that file under the normal policy — disks are writable by
default, the write-protect notch is the file's read-only bit (tick
*Write-protected* in the drive's panel, or make the file read-only, if the
guest must not write your build output), and the file is saved about a second
after the drive goes quiet. If another program rewrites the file while it is
mounted, a later guest write does not overwrite it: it goes to
`name.guest-<date-time>.dsk` beside it, and the log says so. In this loop
that is the normal case to know about: every reopen or `--mount` reads the
file as your assembler last wrote it, so a fresh launch never inherits that
state; with POM2 left open, re-sending the request below re-reads the
rebuilt file the same way.

**A path is recorded by default — and it is yours.** It is the absolute path
of the image on your computer (your user name, your folders). For a session
you give to someone, save it without: untick *Record disk paths in saved
sessions* under **File > Session options**, or use `--session-save-no-paths file.pom2session`,
or `"omit_paths":true` over HTTP. A POM2 older than this record loads such a
session and ignores the paths. A path recorded on another system (a
`C:\…` path opened on a Mac, a `/home/…` path opened on Windows) is not
looked up at all: that drive keeps the session's copy and the note says
"not a path on this computer".

**Your breakpoints travel with the session.** A session you save carries the
debugger's working state: every breakpoint (on the PC, on a read, on a
write) with its bank qualifier, condition and gate, the Watch list, the
cycle counter's mark, and the paths of the symbol file and source map you
had loaded (the paths only, under the same privacy tick as the disks — the
files are read again at the restore, as your assembler last wrote them). A
gate's "passes to let go by" starts counting again from the restored point.
When you load a session, its breakpoints are restored **only into a debugger
that holds none**; if you have set some since, yours are kept and the status
line says so. Add `--session-replace-debugger` after the `--session-load`
(or tick *Session breakpoints replace mine*, or send `"debugger":"replace"`)
to take the session's anyway, `--session-keep-debugger` (`"debugger":"keep"`)
never to touch them. Files named with `--symbols` / `--source-map` always
win over the session's.

**Stopped or running, as you saved it.** A session you save also records
whether the machine was running or stopped (the debugger's Stop, a
breakpoint, a step). Loaded, a session saved **stopped comes back stopped at
the PC where you saved it**, not one instruction run; one saved running comes
back running. (A session saved by an older POM2 leaves the machine as it
was.) To end any load stopped, whatever the session says, add `--stop`:

```bash
POM2 --session-load part4.pom2session --session-reopen-disks --load PART5#066000 --stop
```

stops at the session's PC with the Debugger in front; with `--run 6000 --stop`
the PC is set to `$6000` and the machine waits there, before its first
instruction, without leaving a breakpoint behind (`--break 6000 --run 6000`
stops at the same place through a breakpoint that stays). `--stop` may be
written anywhere on the line. Over HTTP, `"stopped":true` (or `false`) on
`/session/load` and `/program/load` decides the same, and the reply says
`"stopped"`.

With POM2 already open and `--ai-control` on, one request does the same
without restarting the window:

```bash
curl -X POST http://127.0.0.1:6503/program/load -H 'Content-Type: application/json' \
  -d '{"session":"part4.pom2session","reopen_disks":true,"path":"PART5#066000","run":24576}'
```

`addr` and `run` are decimal (or `0x…`); without `addr` the name's tag gives
the address. `"mount":{"slot":6,"drive":0,"path":"megademo.dsk"}` swaps one
drive explicitly; it has the shape of `POST /disk` (`drive` counts from 0,
`0` is drive 1). `POST /session/load` takes `"reopen_disks":true` too. Paths
go through the server's working-directory fence: start POM2 from your
project's folder (not your home folder) or keep the files in POM2's user
data folder. The fence works on the resolved path: `..\`, `../`, mixed
separators, another drive letter or a UNC path cannot leave that folder, and
on Windows `C:\Dev` and `c:\dev` are the same folder. The reply's
`"notes"` list says what the load did with the debugger.

**On Windows.** Put the JSON in a file and send the file — one line that
works the same in `cmd.exe`, Windows PowerShell 5.1 and PowerShell 7, with no
quoting to get wrong (inline JSON has to be quoted differently in each, and
PowerShell 5.1 strips the inner double quotes it passes to a program):

```bat
curl.exe -X POST http://127.0.0.1:6503/program/load -H "Content-Type: application/json" --data-binary "@body.json"
```

where `body.json` holds
`{"session":"part4.pom2session","reopen_disks":true,"path":"PART5#066000","run":24576}`.
Write `curl.exe`, not `curl`: in Windows PowerShell 5.1 `curl` is an alias
of `Invoke-WebRequest`, which takes none of these options. In JSON a
backslash is doubled: `"C:\\dev\\part5.bin"`, or write `C:/dev/part5.bin`,
which Windows accepts too. On the command line, Windows paths work as
written — `--load C:\dev\demo\PART5#066000` (a drive letter is not an
address), `--load 6000:C:\dev\part5.bin`, `--mount s6d1:C:\dev\megademo.dsk`,
a UNC path `\\server\share\x.bin`, names with spaces (quoted), accents or any
script (`C:\Users\Jérôme\demo\part5.bin`, a folder in Japanese) — in POM2,
the host tools (`pom2_disk`, `pom2_prodos`, `pom2_dos33`, `pom2_cpm`,
`pom2_headless`) and the RetroArch core alike, whatever language Windows is
set to. Paths over 260 characters are not supported. A `#` needs no quoting in `cmd.exe` and none
in PowerShell inside a word (`PART5#066000`); PowerShell only reads `#` as
a comment at the start of a word, so quote such a name: `'#066000.bin'`.
One shape is an address: one letter, a colon and no separator — `C:x` is
`$000C` and the file `x`; write `.\x` or the full `C:\…\x` for a file.

Use `pom2_disk inspect IMAGE`, `pom2_disk compare BEFORE AFTER` and
`pom2_disk extract IMAGE FILE OUTPUT` for the same catalog operations
from a script. For a 5¼-inch nibble image, `inspect` reads the same tracks
from a raw `.nib` or `.nb2` file and from a `.2mg` or `.2img` container.
Pass the path printed by `inspect` to `extract`, including any filesystem
prefix or CP/M user number. CP/M reads 48 directory entries: a file found past
them is under `0-unseen/` (user 0), apart from any file CP/M sees under the same
name, and `pom2_cpm IMAGE get --unseen NAME HOSTFILE` and `rm --unseen NAME`
reach it without touching that one. Of a file split between the two, `get`
gives what CP/M sees and `get --unseen` the rest. Compare prints `+`, `-` and `~` for added, removed
and changed paths. Exit status 0 means the comparison completed,
including when differences were found. Use
`pom2_disk import-trackstar IN.app OUT.woz` to save a Trackstar conversion.

For a real Apple II, `pom2_adt serve` is the ADTPro Server of **Tools ▸
ADTPro Server** on the command line: `--port DEVICE` (a serial cable),
`--udp=ADDRESS` (Ethernet) or `--audio` (the cassette sockets), with
`pom2_adt wav` and `unwav` for the cassette signal as files. Like
`pom2_disk`, `wav` and `unwav` need `--force` to replace an existing file
and never write over their own input. See [starting the Apple's
side](adt_server_plan.md#2-starting-the-apples-side); nothing of it has
been tried on real hardware yet.

`pom2_disk new`, `boot` and `recover` require `--force` to replace an
occupied destination, including when another process takes the name during
the write. When extracting a file or saving a listing from a disk image,
choose an output that is separate from the source image. The tools reject
alternate paths and links to the source as output destinations.

### Named configurations

On the desktop, choose **Machine → Save configuration profile as…** to save the
current Apple II model, cards, display, speed, and window layout under a
new name. Choose **Machine → Open configuration profile…**, select your
profile, and click **Restart and open**. POM2 closes the current machine
and starts with the selected settings. Select **Default configuration**
to return to your usual settings. Both commands are in the command palette.

You can also select a named profile at launch.

```sh
POM2 --config-profile "French Touch PAL"
```

Each named configuration keeps its own settings and layout. Changes made
while running it are saved there. Use **Save configuration profile as…** with a
new name to make another copy, or with the name of an existing profile to
update it: POM2 asks before replacing it, writes the new profile completely
first, and keeps the old one if the save fails (a running profile keeps its
personal layouts). Use **Save session** to capture the running
program and memory as well.

Two profiles are built in, first in the list, for beginners:

- **Basic //e**: an Apple //e Enhanced, 128 KB, NTSC, with the composite
  picture, a Mockingboard, a hard disk, two 3.5" drives and two 5.25" drives.
- **Basic //c**: a PAL Apple //c with the RGB picture, a Mockingboard 4c, a
  hard disk, a 3.5" drive and 5.25" drives.

Both run at normal speed with sound, show the Apple II screen large with the
drives beside it, and open no developer tools. **Simple setup for beginners**
in the Welcome window offers them, and `POM2 --config-profile "Basic //e"` or
`"Basic //c"` opens one (any letter case). Your changes stay in it like in any
profile; **Restore original…** in the Open dialog moves them to
`deleted-profiles`, and the next opening starts from the original again. ROMs,
disks and saves are found as in your usual configuration. The single **Basic**
of POM2 1.3.3 stays in the list, with your changes, if you had opened it. A
profile of your own with one of these names is kept, and `--config-profile`
opens yours.

To delete a profile, select it in **Machine → Open configuration profile…**,
click **Delete…**, then confirm with **Delete profile**. To delete the
current profile, open another profile or **Default configuration** first.
POM2 moves the profile from `profiles` to `deleted-profiles` in the same
configuration directory. On macOS, the default directory is
`~/Library/Application Support/POM2`. To recover a deleted profile, move
its folder back to `profiles` with its original folder name: `profile-` followed by the name in lower case (remove any ` (2)` that `deleted-profiles` added).

### Quick save / quick load

Desktop only, one key each, on the top row of every keyboard (laptops
included):

| Keys | Does |
|---|---|
| `Ctrl+Alt+Shift+1` … `9` | Save to slot 1 … 9 |
| `Ctrl+Alt+1` … `9` | Load slot 1 … 9 |
| `Ctrl+Alt+Shift+0` | Save to a new timestamped file, adding a suffix when the name is taken |
| `Ctrl+Alt+0` | Undo the last quick load in this window (again: redo it) |

The same in **File → Quick save / load** (with the shortcuts shown) and in
the command palette (`Ctrl+Shift+P`, "Quick save…"); the Debugger's
**Save state here** button, while stopped, saves to a new file. A slot is an
ordinary session file with your breakpoints in it. They live **beside the
session you last opened by name** — after `--session-load part4.pom2session`,
slot 1 is `part4-slot1.pom2session` next to it, so each project keeps its own
— and before any such load in POM2's user data folder, `quicksaves/`. The
status line names the file, the time and the size after each save; an empty
slot does nothing and says so. A quick load first saves the machine as it
was, so `Ctrl+Alt+0` brings it back after the session clears the rewind
history. Undo is available for the lifetime of the window. If that first
save fails, the quick load reports that undo is unavailable.
The keys do nothing while you are typing in a text field (a Debugger
address box, say), and the Windows AltGr key never triggers them — AltGr+3
still types `#` on a French keyboard. They are the keys' positions, so on
AZERTY they are the top-row keys whatever they print.

### Speed, slow motion and pause

Seen from inside the machine, nothing distinguishes a 2× universe from a
normal one. Two different things change speed:

- **The speed menu** (2×, 4×, 8×, MAX, slow motion from 50 % down to 0.1 %),
  `--speed`, `--cpu-max` and **pause** change how fast the *whole* machine
  runs against your clock — the processor, every card, the drives, the
  picture, the cassette, the printer, every sound. The Apple II cannot tell:
  a program does exactly what it does at 1×, only sooner or later.
- **An accelerator** (Zip Chip, FASTChip //e, TransWarp, the //c Plus's
  4 MHz) is part of the machine: it speeds up only the processor. Music,
  speech, timers, drives and the printer keep their own pace, as on the
  real card, and a session saves it. A TransWarp runs programs about 3.3 times
  faster, and about twice as fast while they do nothing but write to the
  screen, as the real board does.

The two multiply: a Zip Chip at 4× in a 2× universe is a processor eight
times faster than a real Apple II, with everything else at 2×.

Press **F4** to switch between 1× and the last non-normal speed selected
since launch. Select a speed in the toolbar first. You can also find
**Toggle 1x / last speed** in the command palette.

`--speed` sets a cycles-per-frame budget: normal
speed is one video frame: 17030 for NTSC or 20280 for PAL. `--cpu-max` fast-forwards emulated time while keeping the machine’s device clocks consistent;
the achievable emulation speed depends on the host.
CLI speed values above 2000000 are clamped with a warning; the HTTP `/speed`
endpoint rejects out-of-range values instead.

Sound follows the speed menu like a tape played fast: at 2× every sound —
the speaker, the Mockingboard, speech cards, DACs, even the drive's motor —
plays twice as fast and an octave higher; at 50 % half as fast and an octave
lower. The printer prints twice as fast at 2× (its noise too) and stops while
the machine is paused; a program waiting on the printer sees it take each
byte at the same moment of its own time at any speed. The cassette deck's
audio files play twice as fast as well. A held key repeats at the keyboard's
own rate, whatever the speed: after about two-thirds of a second on a //e
(about a second on a //c), then 15 times a second (on a PAL machine, such as the default //e, the delay is a fifth longer and the rate 12.5 times a second); a ][ or ][+ keyboard does
not repeat (it had a REPT key, which POM2 does not have). At MAX the Apple II is
silent, and a WAV recording made then too: the sound could not keep up. It comes
back when you choose another speed. During the automatic burst of speed while a
disk loads, sound keeps the pitch of the speed you chose and skips what cannot be
played in time. An accelerator changes neither pitch
nor pace. What lies outside the Apple II keeps your time: a clock card reads
the real date, a network or serial connection talks to the real world, and
MIDI notes sent to the computer's synthesiser follow the tempo but not the
pitch.

### More startup options

For the //c+, `--35-disk1`, `--35-disk2` and `--35-disk3` mount GCR
400/800 KiB media in the internal Sony, first external Sony and second
external Sony respectively. They accept supported raw/2IMG and GCR WOZ/MOOF
images. These startup options mount without booting and are ignored with a
warning on other profiles; use `--preset iic+` to select the required machine.
Slot-based SmartPort/Liron drives use their panel or the Disk Library.

Cassette output saves as ACI by default or WAV with `--save-tape-format wav`.
An explicit `.aci`/`.wav` suffix wins over that hint; other suffixes receive
an appended format suffix, so `--save-tape out.mp3` creates `out.mp3.aci`.
MP3 is an input format, not a recording encoder.

Other options cover speed, display mode, cassette recording, blank disks,
ProDOS host folders, FujiNet and automation. Optional values use `=`:
`--ai-control=6503`, for example. CLI `--rewind` rewinds the **cassette**;
F6 and the Rewind panel control machine time-travel.

For desktop automation, `--ai-control=6503` starts the optional loopback HTTP
server. It exposes CPU/memory inspection and editing, keyboard/mouse input,
Disk II insertion, image synchronization and snapshot/session operations.
See the [HTTP reference and examples](dev/ai-control-server.md#ai-control-server-aicontrolserver-security-http-threading)
for request shapes, authentication, path limits and available routes.

An MCP client can use the same local server at
`http://127.0.0.1:6503/mcp`. Configure Streamable HTTP and the same
`X-POM2-Token` header as the other requests. See the
[MCP debugger workflow](dev/debugger-mcp.md#mcp-debugger-workflow).

## Copy and inspect screen text

**Edit → Copy screen text** copies the motherboard's Apple text rows to the
clipboard. For automation, `GET /screen/text` returns the same text as JSON,
and `pom2_headless --screen-text` prints it after the requested frames.
`--text-dump` remains an alias, now with the same page and 80-column handling.

The capture follows the current video switches: 24 rows in text mode, the
bottom four rows in mixed mode, and no rows in pure graphics. Trailing spaces
are removed from each row; blank rows and the final newline are preserved.
In pure graphics the menu leaves the clipboard unchanged and reports that
there are no Apple text rows.

This reads text RAM, not pixels: inverse/flashing attributes are removed,
MouseText becomes `?`, and custom/international character-ROM glyphs, raster
splits and video cards' own text memory (such as Videx) are not decoded.
The capture also works while the machine is paused. For example, with your
ROM and DOS 3.3 disk:

```sh
build/pom2_headless --rom roms/apple2.rom --disk path/to/dos33.dsk \
  --no-setup --frames 900 --type '10:HOME:PRINT 6*7\r' --screen-text
```

As with other headless captures, a completely flat framebuffer exits with
code 3; an empty text capture in graphics mode alone is not an error.

## Build from source

### Linux and macOS

You need Git, a C++17 compiler, CMake 3.16 or newer and GLFW. The setup script installs
platform dependencies and fetches the pinned Dear ImGui docking revision.

```bash
git clone https://github.com/habib256/pom2.git
cd pom2
./setup_imgui.sh
python3 tools/fetch_test_media.py   # ROMs + test disks, from archive.org
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel 3
./build/POM2
```

On Raspberry Pi, configure with `-DPOM2_GLES=ON` and install the GLES/EGL
development packages. See the [Raspberry Pi guide](../packaging/raspberry/README.md)
for native builds and performance tuning.

<details>
<summary>Windows build</summary>

Install Visual Studio's C++ workload, CMake, Git and vcpkg. Fetch the same
Dear ImGui revision used by setup and CI; the pin lives in `imgui_pin.env`.
Run these commands in PowerShell from the repository root:

```powershell
git clone https://github.com/ocornut/imgui.git
$imguiPin = ((Get-Content imgui_pin.env | Where-Object { $_ -match '^IMGUI_COMMIT=' }) -split '=', 2)[1]
git -C imgui checkout $imguiPin
vcpkg install --triplet x64-windows-static
cmake -S . -B build "-DCMAKE_TOOLCHAIN_FILE=$env:VCPKG_INSTALLATION_ROOT/scripts/buildsystems/vcpkg.cmake" -DVCPKG_TARGET_TRIPLET=x64-windows-static -DPOM2_ENABLE_TESTS=OFF
cmake --build build --config Release --parallel 3
./build/Release/POM2.exe
```

The manifest supplies the dependencies. The static triplet matches the release
build's CRT and avoids shipping extra DLLs.

This recipe builds the application. To run the same portable core tests as
Windows CI, use a separate build directory with the same toolchain/triplet:

```powershell
cmake -S . -B build-portable "-DCMAKE_TOOLCHAIN_FILE=$env:VCPKG_INSTALLATION_ROOT/scripts/buildsystems/vcpkg.cmake" -DVCPKG_TARGET_TRIPLET=x64-windows-static -DPOM2_ENABLE_TESTS=ON -DPOM2_PORTABLE_TESTS_ONLY=ON
cmake --build build-portable --config Release --parallel 3
ctest --test-dir build-portable -C Release --output-on-failure --no-tests=error --parallel 2
```

The registered subset is defined in `tests/cmake/Pom2PortableTests.cmake`;
the full suite includes POSIX-specific harnesses and is run on Linux/macOS.

</details>

<details>
<summary>WebAssembly build</summary>

Activate an [Emscripten SDK](https://emscripten.org/docs/getting_started/downloads.html)
and populate `imgui/` with the pinned revision. To build and serve on port
8080, run:

```bash
./build_wasm.sh --serve
```

To build once and let the system choose a free port, run:

```bash
./build_wasm.sh
python3 wasm/serve.py 0
```

Open the loopback URL printed by the server. You can also pass a specific
port to `serve.py`.

The local server supplies COOP/COEP headers, but the current browser build is
single-threaded and does not require SharedArrayBuffer or a pthread worker.
The asset
list comes from [the package manifest](../packaging/bundle.manifest), including
the curated disks. `--with-data` adds the local `disks_3.5/` collection for
**development only**; do not publish that larger personal bundle.

The browser opens a PAL Apple //c and boots DIX-fix by default, with the
Apple II Screen alone; open **Devices → Drives** for the drives. URL parameters
`?preset=...&disk=...` override the machine and boot image; `?nodisk=1`
starts without a disk. Changing only `preset` keeps the default DIX-fix image.

**File > Boot A2FileCmd** downloads its 32 MiB image on first use. It is
excluded from the startup packfile; DIX and the small games remain available
immediately. A `?disk=bundled_disks/A2FILECMD-PRODOS-XL-1.0.2mg` link also
downloads it before starting the machine. The same link works with a path
from the emulator’s filesystem root (`?disk=/bundled_disks/…`). Per-drive
links can use a relative path such as `?s7d1=./bundled_disks/…`.
Reusing it within the page preserves
guest writes; save a session or enable Automatic resume to keep those writes
across reloads.
For a //e without a boot image, use `?preset=iie&nodisk=1`. The browser
version carries only the //e and //c ROMs: `ii` and `ii+` are not available
there, and such a link keeps the machine already on screen.

`?url=` boots an image from another site: the page downloads it, then
starts the machine on it. The server must allow cross-origin downloads —
`raw.githubusercontent.com` does, so a GitHub repository can link its own
disks:

```text
https://habib256.github.io/pom2/wasm/?preset=iie&url=https://raw.githubusercontent.com/habib256/pom2games/main/dist/SNAKE.dsk
```

The address must be http(s), its file name must carry one of the disk
extensions listed below (an archive of one included: `.zip`, `.7z`, `.gz`),
and the file is limited to 64 MiB. For both remote disk links and on-demand
bundled disks, POM2 cancels the transfer if the server reports an HTTP error
or if the declared or received size exceeds the limit.

`?s6d1=`, `?s6d2=`, `?s5d1=`… put a disk in one drive each (slot 1–7, drive
1–14): an http(s) address, or a disk of this page. Drive 1 of the highest slot
boots, or the drive 1 named by `?boot=s6d1`; the others are mounted without
booting. `?embed=1` shows the Apple II screen alone, for a page that embeds
POM2.

**File > Copy link to this setup** gives an archive's
link back for the disk it booted; another disk of the same archive, swapped
in from the drive's menu, cannot go in a link, nor can a disk in a //c Plus's
own 3.5" drives; POM2 says how many were left out. `url` wins
over `disk` and `nodisk`; if the download fails, POM2 says why and starts
without a disk. The downloaded copy lives only in the tab: like an imported
disk, it is gone on reload unless a session keeps it.

Host socket networking and the listening AI-control HTTP server are unavailable
in the browser.

<a id="browser-disk-import"></a>

### Import a disk in the browser

Drop an image from your computer onto the browser canvas to mount and boot
it, or onto an empty drive picture to insert without rebooting. These drops
are handled by GLFW/Emscripten and use the normal media routing and loaders.
You can also use **File > Import disk and boot...** to choose a local image
and boot it through the normal Disk II, 3.5-inch or HDV routing. To insert
without rebooting, click an empty drive in **Drives**, or choose its Insert
entry under **File**. The selected drive must accept that image type.
The file selector and remote disk links accept `.dsk`, `.do`, `.d13`, `.po`, `.nib`, `.nb2`, `.woz`, `.moof`,
`.2mg` (also named `.2img`), `.hdv` and `.image`, and a `.zip`, `.7z` or `.gz` holding one: the
archive is unpacked in the tab as on the desktop (a 7z packed with LZMA,
LZMA2 or PPMd), its first disk mounted and the others offered by the drive's
change button — in the order of the archive's own `.m3u`, when it has one. The file selector limits uploads to 64 MiB per
file; normal format/drive limits still apply. Each selector upload has a
separate virtual file, so choosing the same filename twice cannot overwrite
a mounted disk. Drag-and-drop uses filename-based copies instead; use the
selector when importing distinct disks with the same filename.
The local source file remains unchanged. Uploaded disks and their writes live
in browser memory: **Save session...** downloads supported media with the
machine, and **Automatic resume** preserves supported configurations across
reloads. If the latest checkpoint cannot be loaded, POM2 tries the previous
one with its saved running or paused state. Session size/device limits still apply. Text upload is a separate
paste workflow.
Saving settings alone does not preserve an uploaded disk. See the
[session contract](session-format.md#using-it) for supported configurations
and the separate 32 MiB session limit.

The browser toolbar's power-cycle and soft-reset buttons relaunch the
startup boot image when one was configured by the default launch or URL.
Importing a disk does not change that startup image. **F11/F12** and the
Machine menu retain their normal reset operations on the current machine.

Settings and automatic-resume archives are stored in this browser's IndexedDB,
rather than beside a desktop executable.
If IndexedDB is blocked or its startup read times out, POM2 starts with fresh
in-memory state; changes may not survive a reload. The browser console reports
the storage failure. The preloaded firmware/media remain available independently
of that persistent store.

</details>

### Tests and packages

On Linux and macOS, configure and run the full native suite:

```bash
cmake -S . -B build -DPOM2_ENABLE_TESTS=ON
cmake --build build --parallel 3
ctest --test-dir build --parallel 2 --output-on-failure
```

[CONTRIBUTING.md](../CONTRIBUTING.md) explains the test suite, source guards and
requirements for fixes. [PERFORMANCE.md](PERFORMANCE.md) covers
measurements and profiling.

Release notes live in `docs/releases/`. A version tag triggers the
[release workflow](../.github/workflows/release.yml); a manual workflow run builds
artifacts without publishing a release. All platforms read the same
[package manifest](../packaging/bundle.manifest).

Local packaging: `./build_dist.sh` on Linux, `./package_macos_release.sh` on macOS,
and `package_windows_release.bat` on Windows.

| Script | Build and output contract |
|---|---|
| Linux `build_dist.sh` | Configures a Release build in `build-dist/` and writes the relocatable tarball to `DIST/`. `--tests` runs CTest before packaging; `--clean` removes that build directory first. `.deb` and AppImage creation are best-effort when `dpkg-deb` and `linuxdeploy` are available; success does not guarantee all formats were produced. |
| macOS `package_macos_release.sh` | Builds in `build-macos/`, then creates `dist/POM2.app` and `dist/POM2-macOS-v<version>.dmg`. The default is Universal 2 (`arm64;x86_64`); `POM2_MACOS_ARCHS` overrides it. Supply a matching GLFW through `CMAKE_PREFIX_PATH`. The app is ad-hoc signed, not notarized. |
| Windows `package_windows_release.bat` | Stages an existing `build/Release/POM2.exe`, falling back to `build/POM2.exe`, into `dist/POM2-Windows/` and creates the versioned ZIP in `dist/`. Build the static-runtime executable first; the script does not compile or collect dependency DLLs. Git Bash, Python, CMake and PowerShell are used during packaging. |

Linux and macOS build parallelism can be overridden with `POM2_JOBS`.
The scripts also stage hash-checked FujiNet-PC downloads on supported desktop
targets, so packaging needs access to those upstream archives. Generic asset
selection follows the manifest; source libraries and user state are excluded.

## Credits and project links

POM2 is by Arnaud Verhille. It draws on MAME, AppleWin, OpenEmulator and
MicroM8 hardware and video work; the Monitor II and Disk II artwork is based
on [sscanf/apple2e-emulator](../pic/retro/). French Touch and other Apple II
authors made the included demos, games and tools. Full licenses and notices
are in [THIRD-PARTY.md](../THIRD-PARTY.md).

[Report an issue](https://github.com/habib256/pom2/issues) ·
[Security reports](../SECURITY.md) ·
[License](../LICENSE) ·
[Changelog](../CHANGELOG.md) ·
[Developer guide](../DEV.md) ·
[Backlog](../TODO.md)
