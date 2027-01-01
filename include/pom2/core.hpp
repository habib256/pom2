// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
//
// This program is free software; you can redistribute it and/or modify it
// under the terms of the GNU General Public License as published by the
// Free Software Foundation; either version 3 of the License, or (at your
// option) any later version.

#ifndef POM2_CORE_HPP
#define POM2_CORE_HPP

#include <array>
#include <cstdint>
#include <memory>
#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace pom2 {

/// CPU silicon selected for the public, deterministic core host.
enum class CpuModel : std::uint8_t {
    NMOS6502,
    CMOS65C02,
};

/// Motherboard timing used by video soft switches and cycle accounting.
enum class VideoTiming : std::uint8_t {
    NTSC,
    PAL,
};

enum class MockingboardModel : std::uint8_t {
    AC,
    SoundII,
    /// One of the two Mockingboards a2heaven's MEGA Audio emulates: an A/C
    /// whose FPGA 6522s interrupt a cycle late and read back differently
    /// (docs/dev/audio-mockingboard.md § Mockingboard: 6522s, bus, interrupts, clocks ▸ MEGA Audio). Attach it twice for both.
    MegaAudio,
};

/// The Apple Mouse Interface Card. AppleMouse runs Apple's own firmware on
/// both chips — the slot EPROM 341-0270-C and the MC68705 MCU's mask ROM
/// 341-0269, emulated as in MAME. AppleMouseAppleWin runs the same slot
/// EPROM against AppleWin's high-level model of the MCU (one ROM).
enum class MouseModel : std::uint8_t {
    AppleMouse,
    AppleMouseAppleWin,
};

/// An RGB card on the video output. LeChatMauveFeline is the //e's
/// aux-slot card; LeChatMauveIIcAdapter is the "Adaptateur IIc" on the //c's
/// DB-15. Both are told their mode by the 80COL/AN3 sequence the guest
/// writes; neither has a slot ROM or I/O space for a program to detect.
enum class RgbCardModel : std::uint8_t {
    LeChatMauveFeline,
    LeChatMauveIIcAdapter,
};

/// What an RGB card makes of double hi-res: 140 cells of 16 colours, 560
/// dots in black and white, or the two mixed per byte (bit 7 of each byte).
enum class RgbDhgrMode : std::uint8_t {
    Color140,
    Mono560,
    Mixed,
};

/// The picture renderFrame() paints: each of the application's CPU renderers.
/// Composite is POM2's composite colour table (the default); the next two are
/// its other tables (medium runs, and a sharp nibble-per-colour one).
/// CompositeOpenEmulator runs OpenEmulator's composite demodulation on the CPU
/// (the GPU shader's twin, 560 wide). The three AppleWin modes are its
/// IIR-filtered NTSC decode as a monitor, a TV, and POM2's saturated variant.
/// The Mono modes are a monochrome monitor (amber with long persistence). Rgb
/// is the RGB card's monitor and needs attachRgbCard(). New modes are added at
/// the end.
enum class DisplayMode : std::uint8_t {
    Composite,
    CompositeMedium,
    CompositeSharp,
    CompositeOpenEmulator,
    AppleWinMonitor,
    AppleWinTv,
    /// POM2's own saturated variant of the AppleWin decoder (the Monitor's
    /// luma, chroma x1.6). Not AppleWin's "Idealized" mode, which is a
    /// different renderer; the name stays for compatibility.
    AppleWinIdealized,
    MonoWhite,
    MonoGreen,
    MonoAmber,
    Rgb,
};

/// The PAL monitor that decodes a PAL //e's composite picture, in the
/// composite colour modes (every other machine, and the //c PAL, which sends
/// no PAL signal, has the one NTSC monitor). The two differ in how they answer
/// a shortened or missing colour burst — TEXT and graphics on one screen —
/// not in an ordinary picture. New models are added at the end.
enum class PalMonitorModel : std::uint8_t {
    JvcTm1010pn,     ///< JVC TM-1010PN: the default, the monitor photographed for POM2
    PhilipsCm8802,   ///< Philips CM8802
};

/// An accelerator in the 6502 socket. On a //c Plus, ZipChip is its own
/// soldered CGGA (4 MHz from reset, Esc held at reset for 1 MHz), not a part
/// the owner added. New models are added at the end.
enum class Accelerator : std::uint8_t {
    None,
    ZipChip,    ///< Zip Chip 8000: 4 MHz, switched by the guest at $C05A/$C05B
    FastChip,   ///< FASTChip //e: up to 16.6 MHz, set at $C06A-$C06F
};

/// A physical RAM bank's cells in place: `data` stays valid, at the same
/// address, for the life of the Core (moves included: it points into the
/// machine, not into the facade). Empty when the machine has no such bank.
struct RamRegion {
    std::uint8_t* data = nullptr;
    std::size_t   size = 0;
};

/// A named machine, or Custom to take `cpu` and `iieMemory` as given.
/// AppleIIPlus = NMOS, II+ memory; AppleIIe = NMOS, //e memory;
/// AppleIIeEnhanced = 65C02, //e memory; AppleIIc = 65C02, //e memory, the
/// //c's built-in mouse on port 4 (its firmware is in the system ROM, so
/// moveMouse()/setMouse() drive it with no attachMouse()), and a 32 KiB ROM
/// loaded as a //c dump (bank 0 at reset). AppleIIcPlus is the //c+: the same,
/// its mouse firmware at $C700, plus the MIG, the IWM and the two 3.5" drives
/// its ROM drives — reached through the SmartPort calls below — and a Disk II
/// in slot 6 from the start. It runs at 1 MHz until setAccelerator(ZipChip)
/// seats its CGGA (then drive it with runVideo). The ROM is still loadRom().
/// AppleII is the 1977 ][ (load its original ROM): the ][+'s board — NMOS,
/// II+ memory — with the colour-burst window of the boards before Revision 7,
/// which renderFrame() follows in the composite colour modes.
/// New machines are added at the end.
enum class Machine : std::uint8_t {
    Custom,
    AppleIIPlus,
    AppleIIe,
    AppleIIeEnhanced,
    AppleIIc,
    AppleIIcPlus,
    AppleII,
};

/// Which motherboard's colour-burst window renderFrame() follows in the
/// composite colour modes — a property of the board, not of its CPU.
/// [B] Sather, *Understanding the Apple II* pp. 8-5, 8-11 (OCR text):
/// Revision 7 moved the gate, which is decoded from the video scanner's
/// counters (HBL·H4·H2' before, HBL·H3·H2 after), not from the 6502.
/// [F] Which revision a model is: AppleII is taken as Revisions 1-6, the
/// ][+ as Revision 7 or later, the //c as the //e's rule (ColourBurst.h).
/// Settled by: a board-revision setting, or a scope on a ][ of each era.
/// FromMachine takes it from `machine`: AppleII has the window of the boards
/// before Revision 7, every other machine (Custom included) the //e's. Name it
/// when the machine cannot: a Custom built as the 1977 ][ with a 65C02 in its
/// socket keeps that board's gate. A value past the last board is
/// FromMachine. It changes only the picture, so it is not part of a saved
/// state: a state crosses boards. New boards are added at the end.
enum class ColourBurstBoard : std::uint8_t {
    FromMachine,
    AppleIIBeforeRevision7,   ///< the 1977 ][: the window of Revisions 1 to 6
    AppleIIe,                 ///< the //e's window: also a ][+ from Revision 7, the //c
};

/// Construction-time machine choices. Slot cards remain opt-in: the public
/// facade starts with an empty expansion bus and never opens a host device.
/// `machine` and `burstBoard` come AFTER the first three so the positional
/// `{cpu, timing, iieMemory}` form written before they existed still compiles
/// and means the same machine.
struct CoreConfig {
    CpuModel   cpu       = CpuModel::NMOS6502;   ///< Custom only
    VideoTiming timing   = VideoTiming::NTSC;
    bool       iieMemory = false;                ///< Custom only
    Machine    machine   = Machine::Custom;
    ColourBurstBoard burstBoard = ColourBurstBoard::FromMachine;   ///< any machine
};

/// Register snapshot taken at an instruction boundary.
struct CpuState {
    std::uint8_t  accumulator  = 0;
    std::uint8_t  x            = 0;
    std::uint8_t  y            = 0;
    std::uint8_t  status       = 0;
    std::uint8_t  stackPointer = 0;
    std::uint16_t programCounter = 0;
    std::uint64_t cycles       = 0;
    bool          halted       = false;
};

/// The video soft switches as the motherboard holds them, read without side
/// effects. On a ][/][+ only the first four (and an3) exist; the others stay
/// false. `doubleHiRes` is the //e's DHIRESON latch ($C05E, AN3 low): the
/// screen shows double hi-res only with !text, hiRes and eightyColumn too.
struct DisplayState {
    bool text         = true;    ///< $C050 off / $C051 on
    bool mixed        = false;   ///< $C052 / $C053
    bool page2        = false;   ///< $C054 / $C055
    bool hiRes        = false;   ///< $C056 / $C057
    bool eightyColumn = false;   ///< 80COL, $C00C / $C00D
    bool doubleHiRes  = false;   ///< $C05E on / $C05F off
    bool an3          = false;   ///< set by $C05F, cleared by $C05E, every machine
    bool altCharSet   = false;   ///< ALTCHAR, $C00E / $C00F
    bool eightyStore  = false;   ///< 80STORE, $C000 / $C001
};

/// Non-owning view of the most recently rendered software framebuffer.
/// Each 32-bit pixel is packed as 0xAABBGGRR. The pointer remains valid until
/// the next renderFrame(), move-assignment, or destruction of its Core.
struct FramebufferView {
    const std::uint32_t* pixels = nullptr;
    int width  = 0;
    int height = 0;
};

/// Where the E-Z Color's jumper JP2 takes the VDP's /INT.
enum class EzColorInterrupt : std::uint8_t { Irq, Nmi, Open };

/// The E-Z Color card's TMS9918A, read the way a debugger reads it: nothing
/// here touches the chip (the status keeps F / 5S / C, the read-ahead and the
/// address latch are left alone).
struct EzColorState {
    std::array<std::uint8_t, 8> registers{};   ///< R0-R7 as last written
    std::uint8_t  status = 0;                   ///< F, 5S, C and the fifth-sprite number
    std::uint16_t address = 0;                  ///< the auto-incrementing VRAM pointer
    bool          irqAsserted = false;          ///< the VDP's /INT is low: R1 IE and F
    EzColorInterrupt interrupt = EzColorInterrupt::Nmi;   ///< jumper JP2
    bool          siliconStrict = true;         ///< the access window is enforced
    /// Port accesses the chip dropped because they came inside a closed
    /// access window — since attachEzColor() or resetEzColorDropCount().
    std::uint64_t droppedAccesses = 0;
};

/// A physical RAM bank, for readRam()/writeRam(). Addresses are the ones the CPU
/// sees: Main and Aux take $0000-$BFFF; a language card's $D000 banks take
/// $D000-$DFFF and its shared upper RAM $E000-$FFFF. The Aux banks need //e
/// memory. Bank 1 and bank 2 name the card's two 4 KiB banks, as $C08x does.
enum class RamBank : std::uint8_t {
    Main,
    Aux,
    LanguageCard1,
    LanguageCard2,
    LanguageCardHigh,
    AuxLanguageCard1,
    AuxLanguageCard2,
    AuxLanguageCardHigh,
};

/// The keyboard, read without touching it: nothing here clears the strobe or
/// promotes a queued key. A key was taken once `strobe` and `queued` are both
/// clear. `key` stays latched after that, as on the machine.
struct KeyboardState {
    std::uint8_t key    = 0;       ///< the latched character, 7 bits
    bool         strobe = false;   ///< $C000 bit 7: not yet cleared by $C010
    std::size_t  queued = 0;       ///< paste bytes behind the latch
};

/// What this archive is. `commit` is the POM2 commit it was built from, with a
/// "-dirty" suffix for a tree with uncommitted changes, or "unknown" outside a
/// Git checkout. `capabilities` names what the facade offers, sorted (the list
/// is in docs/SDK.md § Delivery); a name is added with its API and never reused.
struct SdkInfo {
    std::string version;
    std::string commit;
    std::vector<std::string> capabilities;
};

/// One data record of a program tape, as the Monitor's READ ($FEFD) reads
/// it: the bytes after the sync cycle, the candidate checksum byte checked
/// and removed. An incomplete final byte invalidates the checksum.
struct CassetteRecord {
    std::vector<std::uint8_t> bytes;
    bool checksumOk = false;
};

/// Host-visible cassette transport state. Program tapes remain armed after
/// PLAY until the guest first polls $C060, matching the physical interface.
struct CassetteState {
    bool loaded       = false;
    bool playEngaged  = false;
    bool paused       = false;
    bool rewinding    = false;
    bool hasRecording = false;
    bool audioStream  = false;
};

/// Stable, single-threaded facade over POM2's CPU and motherboard model.
///
/// Core deliberately has no worker thread and performs no wall-clock pacing.
/// The embedding host owns the schedule and calls run() or step(). Instances
/// are independent, movable, and not safe for concurrent access.
class Core final {
public:
    explicit Core(CoreConfig config = {});
    ~Core();

    Core(Core&&) noexcept;
    Core& operator=(Core&&) noexcept;

    Core(const Core&) = delete;
    Core& operator=(const Core&) = delete;

    /// Applied Engineering RamWorks III in a //e's auxiliary slot: `banks`
    /// of 64 KiB, the guest selecting one at $C073 (MAME a2eramworks3.cpp's
    /// model). 1 is the stock 64 KiB card; 4, 8, 16, 48 and 128 are the card's
    /// 256 KiB, 512 KiB, 1, 3 and 8 MiB. Call before loadRom(): it clears
    /// auxiliary memory. Snapshots carry every bank. False on a ][, ][+ or
    /// //c, or for a count outside 1-128.
    bool setRamWorksBanks(int banks);
    int ramWorksBanks() const;

    /// Load an Apple II system ROM: common sizes are 12/16/20/32 KiB.
    /// A 20 KiB dump skips its 4 KiB prefix; other accepted sizes in
    /// 2..64 KiB use the loader's best-effort top-of-memory placement.
    /// For //c-style 32 KiB dumps pass lowerBankFor32K=true; //e combined
    /// dumps use the upper bank. Character ROMs load separately.
    bool loadRom(std::string_view path, bool lowerBankFor32K = false);
    bool loadCharacterRom(std::string_view path, int bank = 0);
    std::string lastError() const;

    /// Install the core's Disk II controller, with its two drives, in `slot`
    /// (1-7, 6 by convention). The P5 boot ROM is optional: left empty, the
    /// controller boots with POM2's own PROM (DOS 3.3 and ProDOS disks); a
    /// //c or //c+ does not use it at all ($C600 is the system ROM). The P6
    /// logic-state-sequencer ROM is optional: without it .dsk/.po/.nib media
    /// run the legacy nibble gate and a WOZ goes through POM2's own sequencer
    /// (the same nibbles and, for RWTS writes, the same flux as Apple's). The
    /// //c+'s built-in controller starts with none: attachDiskII({},
    /// "roms/diskii_p6.rom") gives it Apple's. A second call
    /// replaces the controller, moving it if `slot` differs; a //c's disk
    /// port is wired to slot 6, so another slot is refused there.
    bool attachDiskII(std::string_view bootRom,
                      std::string_view sequencerRom = {},
                      int slot = 6);
    /// Give the attached controller Apple's 13-sector PROMs, the pair a
    /// DOS 3.1/3.2 disk boots through: the 341-0009 boot ROM and, optional,
    /// the 341-0010 sequencer. Without them a 13-sector disk boots through
    /// POM2's own 13-sector PROM (the same page and registers as Apple's at
    /// boot1's entry) and the 16-sector sequencer, which reads 5-and-3
    /// nibbles as well. Apple's boot ROM, when given, always wins; the
    /// 341-0010 is accepted and kept in the state's identity but not run —
    /// the 16-sector sequencer (Apple's P6, or POM2's own without it) reads
    /// the 5-and-3 nibbles. Call it after
    /// attachDiskII; a later attachDiskII starts from POM2's own again.
    bool setDiskII13SectorRoms(std::string_view bootRom13,
                               std::string_view sequencerRom13 = {});
    /// Drive 0 or 1 (drive 1 and drive 2 of the controller).
    bool insertDisk(int drive, std::string_view path);
    bool ejectDisk(int drive);
    bool diskInserted(int drive = 0) const;
    /// True if the selected drive supplied a Disk II data byte within the last
    /// maxBusCycles of the machine's stock bus clock and is still spinning.
    bool diskReadRecently(std::uint64_t maxBusCycles) const;
    /// True while the program is writing a sector to `drive` (selected,
    /// turning, write mode on). A periodic save waits for it to turn false.
    bool diskBeingWritten(int drive) const;
    /// Write `drive`'s guest writes back to its file now, without ejecting.
    /// True when there was nothing to write. During a sector write a .dsk,
    /// .do or .po saves that sector as it was before the write began, and a
    /// WOZ or .nib saves it as far as it is written.
    bool flushDisk(int drive);
    /// Protect the mounted disk, as a sticker over its notch would: the guest
    /// gets the drive's write-protect signal and nothing reaches the image or
    /// its file. Lasts until the disk is ejected or replaced, and does not
    /// touch the file's own read-only bit. Lifting it cannot unprotect a
    /// read-only file, a write-protected WOZ/2IMG, or a run under
    /// POM2_MEDIA_WRITE_DEFAULT=protected.
    bool setDiskWriteProtected(int drive, bool protectedOn);
    /// The protection the guest sees, whatever its cause.
    bool diskWriteProtected(int drive = 0) const;
    /// Detach the mounted disk from its file: the guest may still write, in
    /// memory only, and nothing reaches the host. What loadState gives a
    /// medium with no working copy; for a host that cannot keep one (no save
    /// folder) and must still run as its netplay peers do. Lasts until the
    /// disk is ejected or replaced.
    bool detachDisk(int drive);
    /// The same for a SmartPort 3.5-inch disk.
    bool detachSmartPortDisk(int unit);
    /// The same for the hard disk in drive 1.
    bool detachHardDisk();
    /// Cold boot directly at the controller's boot PROM ($Cn00). Returns
    /// false unless the controller, its boot ROM (on a //c or //c+, whose
    /// $C600 is the system ROM, not needed) and a disk in drive 0 are
    /// present — the PROM boots drive 1 only — and false, after the cold
    /// boot, when the machine maps its own firmware over that page.
    bool bootDisk();

    /// Install a 3.5" SmartPort controller in an empty slot (5 by convention)
    /// with two 800 KiB units, ProDOS drive 1 and drive 2 of that slot. The
    /// card is POM2's block-level model with its synthetic slot ROM — no
    /// Liron dump is read — identifying as a SmartPort controller ($Cn07=$00,
    /// $CnFF=$0A, as the Liron) on a ][+ or //e, and as a ProDOS block device
    /// ($Cn07=$01) on a //c.
    /// It has no mechanical timing: a block costs exactly the CPU cycles of
    /// the driver's 512-byte copy loop, so runs are cycle-reproducible.
    /// On Machine::AppleIIcPlus there is nothing to attach (false): its two
    /// built-in 3.5" drives answer the calls below, unit 0 the internal one
    /// and unit 1 the external one, and bootSlot(5) boots them.
    bool attachSmartPort(int slot = 5);
    /// Mount raw ProDOS-order 400/800 KiB, supported 2IMG or GCR WOZ/MOOF on
    /// unit 0 or 1. Captures are block-write-protected; MFM/1.44 MB is disabled.
    /// Mounting over a disk first writes that disk's changed
    /// blocks back to its file, as insertDisk() does for the Disk II. Guest
    /// writes reach the file on flushSmartPortDisk(), on the next insert or
    /// eject, and when the Core is destroyed. A read-only file mounts
    /// write-protected; POM2_MEDIA_WRITE_DEFAULT=protected protects them all.
    bool insertSmartPortDisk(int unit, std::string_view path);
    bool ejectSmartPortDisk(int unit);
    bool smartPortDiskInserted(int unit = 0) const;
    /// Write the unit's changed blocks back to its image file now, durably
    /// (temp file + rename). True when there was nothing to write.
    bool flushSmartPortDisk(int unit);
    /// Enable or release the write-protect notch on a mounted SmartPort disk.
    /// Container and host write protection remain in force.
    bool setSmartPortDiskWriteProtected(int unit, bool protectedOn);
    bool smartPortDiskWriteProtected(int unit) const;
    /// Cold boot directly at the boot ROM of the card in `slot` ($Cn00).
    /// Returns false unless that slot's ROM carries the ProDOS boot
    /// signature ($Cn01=$20, $Cn03=$00, $Cn05=$03), with RAM untouched; and
    /// false, after the cold boot, when the machine maps its own firmware
    /// over that page out of reset (slot 3 on a //e, slots other than 5 on a
    /// //c). The Disk II's slot is bootDisk(). On a //c+, slot 5 is a cold
    /// boot through the ROM's own scan — internal drive first, the external
    /// one when the internal bay is empty — and needs a 3.5" disk in either.
    bool bootSlot(int slot);

    /// Install the machine's hard disk device, with two empty units. On a
    /// slotted machine it is POM2's ProDOS block card (ProDOSHardDiskCard, no
    /// ROM file) in an empty `slot`, units 0 and 1 being ProDOS drive 1 and
    /// drive 2 of that slot. On Machine::AppleIIc and AppleIIcPlus `slot` is
    /// ignored: the units hang off the rear SmartPort connector and the
    /// machine's own firmware at $C500 serves them (a //c gets a Disk II in
    /// slot 6 if none is attached, because the port is decoded off its soft
    /// switches). A //c+ counts its internal 3.5" first, so unit 0 is drive 2
    /// there and boots only with the internal bay empty. hardDiskSlot() says
    /// where it landed; bootSlot() with that number boots through the
    /// device's firmware.
    bool attachHardDisk(int slot = 7);
    /// The slot or port of the attached device; 0 when there is none.
    int hardDiskSlot() const;
    /// Mount a volume of 1 to 65536 512-byte blocks, whatever its name says:
    /// a raw ProDOS-order file (.hdv, .po) or a ProDOS-order 2IMG. Refused,
    /// and lastError() says why, for a file it cannot read, a 2IMG whose
    /// header is cut short, whose data window leaves the file, whose block
    /// count disagrees with its data length or whose format is not ProDOS, and
    /// any capacity outside that range or not a whole number of blocks. A
    /// refusal never modifies the new file and keeps the outgoing volume
    /// mounted. Mounting over a volume first writes its changed blocks back;
    /// if that fails, the mount is refused and they stay pending.
    bool insertHardDisk(int unit, std::string_view path);
    /// Write back, then drop the volume. A failed save keeps it mounted.
    bool ejectHardDisk(int unit);
    bool hardDiskInserted(int unit = 0) const;
    /// Guest writes land in memory and reach the file on flushHardDisk()
    /// (temp file + rename, keeping a 2IMG's header and trailer), on the next
    /// insert or eject, and when the Core is destroyed — where a failure has
    /// nobody to tell. True when there was nothing to write.
    bool flushHardDisk(int unit);
    /// Blocks written by the guest and not yet in the file.
    std::uint32_t hardDiskUnsavedBlocks(int unit = 0) const;
    /// The volume's real capacity in blocks; 0 when the unit is empty. A guest
    /// STATUS answers in 16 bits, so a 65536-block image reads 65535 there,
    /// with block $FFFF still addressable; only this call tells them apart.
    std::uint32_t hardDiskBlockCount(int unit = 0) const;
    /// Protect the mounted volume: the guest's writes fail with $2B and
    /// nothing reaches its file. Protecting first writes back what the guest
    /// already wrote (a failed save refuses). Lasts until the volume is
    /// ejected or replaced, and leaves the file's read-only bit alone. Lifting
    /// it cannot unprotect a read-only file, a locked 2IMG, or a run under
    /// POM2_MEDIA_WRITE_DEFAULT=protected.
    bool setHardDiskWriteProtected(int unit, bool protectedOn);
    /// The protection the guest sees, whatever its cause.
    bool hardDiskWriteProtected(int unit = 0) const;
    /// Make the hard disk in unit 0 part of saveState(): the snapshot then
    /// carries only the blocks that differ from `basePath`, the image the
    /// mounted one was copied from (a frontend's original content, kept
    /// unchanged), and loadState() rebuilds the disk from that base, reading
    /// from it only the blocks it must put back. Call after insertHardDisk;
    /// another image in the unit ends it. The base must be the same size as
    /// the mounted image. A //c's rear-port hard disk, and unit 1, stay
    /// outside snapshots. False with the reason in lastError().
    bool setHardDiskStateBase(std::string_view basePath);

    /// Load a program tape (.aci/.wav/.mp3/.ogg/.flac). Playback is controlled
    /// by the host transport below, while the guest sees the real $C060 input.
    bool loadCassette(std::string_view path);
    /// Save output captured from guest accesses to $C020. A .wav suffix picks
    /// WAV; other suffixes select ACI. No suffix is appended automatically.
    bool saveCassette(std::string_view path);
    /// Play from where the tape stands, as a deck does: after stopCassette()
    /// it carries on; rewindCassette() (or loadCassette) goes back to the start.
    void playCassette();
    void stopCassette();
    void pauseCassette(bool paused);
    /// The tape winds back at 20x as the machine runs, and releases a pause; a
    /// playCassette() before it is done starts from the beginning all the same.
    void rewindCassette();
    void ejectCassette();
    /// Start/clear capture of the guest's $C020 cassette-output transitions.
    void armCassetteRecording();
    void clearCassetteRecording();
    /// Off: the guest's cassette-output edges are heard but never captured,
    /// so no recording starts behind the host's back — one in progress makes
    /// saveState() refuse. For a host that never saves a tape. On by default.
    void setCassetteCaptureEnabled(bool on);
    CassetteState cassetteState() const;
    /// The data records of the loaded program tape, decoded from its pulse
    /// train before the guest reads it. A checksum-valid 2- or 3-byte header
    /// followed by a checksum-valid program suggests an Integer BASIC or
    /// Applesoft SAVE, respectively. Empty with no tape or an audio-stream tape.
    std::vector<CassetteRecord> cassetteRecords() const;
    /// The same, read from a tape file with no machine: to pick the machine
    /// a tape needs before building it. False with the reason in `error`.
    static bool readCassetteRecords(std::string_view path, std::vector<CassetteRecord>& records,
                                    std::string& error);
    /// Cassette monitor gain in [0, 2]. Values outside the range are clamped.
    void setCassetteVolume(float volume);

    /// Install a stereo Mockingboard in an empty expansion slot (slot 4 by
    /// convention). SoundII adds the SSI263 speech synthesizer; MegaAudio is
    /// the MEGA Audio's emulated Mockingboard. On a Machine::AppleIIc it is
    /// the Mockingboard 4c on the internal connector (`slot` and `model` are
    /// ignored; one 6522 behind $C400 and $C480): dormant until the guest writes into $C400-$C4FF,
    /// then answering that page — over the mouse firmware — until a power
    /// cycle. On AppleIIcPlus it is the 4c+, the same way, over the ROM's
    /// memory-expansion firmware.
    bool attachMockingboard(int slot = 4,
                            MockingboardModel model = MockingboardModel::AC);
    bool mockingboardAttached() const;
    /// The gain of every sound card: Mockingboards and Phasors.
    void setMockingboardVolume(float volume);
    /// Applied Engineering's Phasor in an empty slot (4 by convention): two
    /// 6522s, four AY-3-8910s and two SSI263s, Mockingboard-compatible until
    /// the guest switches it to Phasor mode. A //c refuses it. Mixed by
    /// pullAudio(). Snapshots carry its registers and timers exactly; its
    /// synthesis picks up from them after a restore.
    bool attachPhasor(int slot = 4);
    bool phasorAttached() const;
    /// A Passport MIDI Interface in an empty slot (2 by convention): an
    /// MC6840 timer and an MC6850 ACIA at 31 250 baud, no ROM. A //c refuses
    /// it. Snapshots carry its registers; bytes already sent stay sent.
    bool attachPassportMidi(int slot = 2);
    bool passportMidiAttached() const;
    struct MidiByte {
        std::uint64_t cycle;   ///< CPU cycle the stop bit ended on
        std::uint8_t byte;
        /// The same instant in ticks of the card's slot-bus clock: the stamp
        /// to TIME the output by. A CPU cycle is worth a different time on
        /// each side of an accelerator's change of speed (the //c Plus's 4x
        /// has no slots, but a Zip Chip, a FASTChip or a TransWarp do), so no
        /// single clock converts `cycle`; a bus tick is always
        /// 1 / midiBusHz() seconds of the machine's time.
        std::uint64_t busTick = 0;
    };
    /// The bytes the guest sent since the last call, oldest first. A
    /// restore drops the ones not drained yet: they belong to a timeline
    /// that was left.
    void drainMidi(std::vector<MidiByte>& out);
    /// What one MidiByte::busTick is worth, in ticks a second: the video
    /// standard's clock, whatever an accelerator does. 0 with no card.
    double midiBusHz() const;

    /// The drives' mechanical sounds — motor, head steps, the track-0 rattle,
    /// the door — from MAME's floppy sample set in `sampleDirectory` (POM2
    /// ships it as roms/floppy_samples/, CC0 1.0 per MAME's samples/LICENSE).
    /// The 5.25" set plays for the Disk II, the "35_" set for the //c+'s
    /// 3.5" drives. pullAudio()
    /// mixes them in, centred. Their timing is emulated time, so fast loading
    /// collapses a seek into one click as the application does. Host-side
    /// sound: a snapshot does not carry it. False when the 5.25" samples are
    /// missing.
    bool attachDriveSounds(std::string_view sampleDirectory);
    bool driveSoundsAttached() const;

    /// The Dallas DS1216E "No-Slot Clock" under the motherboard ROM, the
    /// clock ProDOS's NS.CLOCK driver and many //e programs read; no slot.
    /// `startEpoch` < 0 runs it from the host's clock. Otherwise it starts
    /// at that time (seconds since 1970, read as local time) and advances
    /// with EMULATED cycles, so a replayed or restored machine reads the same
    /// date; the snapshot carries the start. A time the guest sets is kept as
    /// an offset, as on the chip. False when a clock is already attached or
    /// `startEpoch` is 2^40 or more (some 34 800 years); a state holding such a
    /// start is refused too.
    bool attachNoSlotClock(std::int64_t startEpoch = -1);
    bool noSlotClockAttached() const;
    /// Drive sound gain in [0, 2]. Values outside the range are clamped.
    void setDriveSoundVolume(float volume);
    /// While false, the drives' movements make no sound: a host that runs
    /// frames whose audio it discards (run-ahead) calls it so that every
    /// motor start and head step is heard once, on the frame it presents.
    void setDriveSoundEventsEnabled(bool enabled);
    /// After a restore: drop what the drive sounds are playing and take the
    /// restored drive's state (its motor turning or not) from now on.
    void resyncDriveSounds();

    /// Install an Apple Mouse card in an empty slot (4 by convention: the
    /// slot Apple sold it for, and the one software that skips the scan
    /// calls). A Machine::AppleIIc has its mouse built in and refuses this.
    /// Reads `mouse_341-0270-c.bin` (and, for AppleMouse,
    /// `mouse_341-0269.bin`) from `romDirectory`. Its interrupts — movement,
    /// button, VBL at the beam's line 192 — reach the 6502 as in the
    /// application.
    bool attachMouse(int slot = 4, MouseModel model = MouseModel::AppleMouse,
                     std::string_view romDirectory = "roms");
    bool mouseAttached() const;
    /// Install an RGB card (slot 7 by convention). The Féline needs //e memory
    /// (refused on a ][ / ][+ and a //c) and the //c adapter a Machine::AppleIIc
    /// or AppleIIcPlus; on a //c `slot` only
    /// names where the adapter is recorded (POM2 keeps it on slot 7).
    /// renderFrame() keeps painting the composite picture until
    /// setRgbMonitor(true) or DisplayMode::Rgb: until then the card only
    /// changes what rgbDhgrMode() reports.
    bool attachRgbCard(int slot = 7,
                       RgbCardModel model = RgbCardModel::LeChatMauveFeline);
    bool rgbCardAttached() const;
    /// Select the card's RGB monitor for renderFrame(); false selects composite.
    /// Enabling it requires an attached RGB card.
    bool setRgbMonitor(bool enabled);
    /// Install the E-Z Color Graphics Interface (Steve Ciarcia, BYTE, August
    /// 1982) in an empty slot: a TMS9918A with 16 KB of VRAM and its own video
    /// output, no ROM. The card decodes A0 only (BYTE's Fig. 4): every even
    /// $C0nX is the data port, every odd one the register / status port. The
    /// VDP's /INT (R1 bit 5 and the frame flag; a $C0n1 read drops it) goes
    /// where jumper JP2 takes it — /NMI by default, as published, see
    /// setEzColorInterrupt(). Any slotted machine, a ][+
    /// as well as a //e; a //c refuses. `siliconStrict` enforces the VDP's
    /// access window as the chip does (POM1's model, openMSX's slot tables:
    /// the gap needed depends on the mode and the beam) and makes R1 bit 7
    /// select 4 KB / 16 KB addressing; it is what the application runs.
    bool attachEzColor(int slot = 4, bool siliconStrict = true);
    bool ezColorAttached() const;
    /// Jumper JP2: where the VDP's /INT goes. `Nmi` (default, bus pin 29, the
    /// wiring BYTE published — edge-triggered, one NMI per frame, not
    /// maskable by SEI, nothing saved: the ROM jumps to $03FB), `Irq` (pin 30,
    /// rewired, as MAME) or `Open` (no interrupt). False with no
    /// card. Can be moved at any time; an NMI fires if /INT is already low.
    bool setEzColorInterrupt(EzColorInterrupt wiring);
    /// The chip's registers and counters, read without side effects; all
    /// zero (strict true) when no card is attached.
    EzColorState ezColorState() const;
    /// Copy up to `len` bytes of VRAM from `from` (wrapping at 16 KB) into
    /// `out`; returns how many were copied (0 with no card).
    std::size_t ezColorVram(std::uint8_t* out, std::size_t len, std::uint16_t from = 0) const;
    void resetEzColorDropCount();
    /// The card's own monitor: 288 × 216, the 256 × 192 picture inside its
    /// R7 border (at x 16, y 12), 0xAABBGGRR like renderFrame() and with the
    /// same lifetime rule. The VDP paints it line by line as its beam passes,
    /// so mid-frame the lines below the beam still show the previous frame.
    /// An empty view with no card.
    FramebufferView renderEzColorFrame();
    /// The card's double hi-res mode now (a reset leaves the card's latch as it
    /// is); Color140, its power-on mode, when no card is attached.
    RgbDhgrMode rgbDhgrMode() const;
    /// Relative motion and the button, what the card's hardware receives.
    /// Exact on every model: each call's motion is banked whole (in steps of
    /// ±127) until the mouse polls it.
    void moveMouse(int dx, int dy, bool button);
    /// Absolute position in the firmware's clamp window (the units of the
    /// screen holes $0478+n / $04F8+n). A closed loop, as in the
    /// application: each call pushes one correction of at most ±127 per
    /// axis toward the target, which the card takes as the guest runs; call
    /// it every frame and a large jump converges in a few. Returns true once
    /// the card reports the target.
    bool setMouse(int x, int y, bool button);

    /// CPU/RAM reset variants: soft reset preserves A/X/Y while updating
    /// PC/P/SP; hard reset clears A/X/Y, and cold boot also clears RAM.
    void softReset();
    void hardReset();
    void coldBoot();

    /// Execute until at least minCycles elapsed. Instructions may overshoot
    /// the requested budget by a few cycles; the actual count is returned.
    int run(int minCycles);
    void step();

    /// Seat (or, with None, remove) a socket accelerator: the guest then
    /// runs faster than the beam. A //e (any machine with //e memory, a
    /// Custom one included) takes either part; a ][, a ][+ or a Custom
    /// without //e memory takes ZipChip only (a 65C02: the guest then runs
    /// 65C02 code); a //c Plus
    /// takes ZipChip, its built-in one; a plain //c ZipChip only. Reset as when
    /// seated. False, nothing changed, for a machine that cannot take it.
    bool setAccelerator(Accelerator model);
    Accelerator accelerator() const;
    /// The CPU's speed now, in multiples of the stock clock (1 without an
    /// accelerator, or with one the guest has slowed).
    double cpuSpeedMultiplier() const;
    /// Run `videoCycles` of the BEAM's time, the way the application paces a
    /// frame: the CPU runs that many cycles times the accelerator's speed,
    /// in slices that follow the guest's speed switches, and every clocked
    /// device (speaker, Mockingboard, drives, the beam) is told the speed.
    /// Returns the beam cycles actually run (a slice ends on an instruction).
    /// Without an accelerator it is exactly run(videoCycles).
    int runVideo(int videoCycles);

    /// Apple II bus accesses. Reads may have hardware side effects, exactly as
    /// they do for the emulated CPU; these are not debugger-style peeks.
    std::uint8_t read(std::uint16_t address);
    void write(std::uint16_t address, std::uint8_t value);

    /// RAM by physical bank, whatever RAMRD, RAMWRT, ALTZP, 80STORE, PAGE2 and
    /// the language card's switches select. Nothing else moves: no soft switch,
    /// no strobe, no CPU cycle, no bus watch. The whole range must lie inside
    /// the bank (see RamBank), or nothing is copied and lastError() says why.
    /// writeRam is a debugger's write: it reaches the cell as a CPU store never
    /// could, and a card or the video scanner sees no bus cycle for it.
    bool readRam(RamBank bank, std::uint16_t address, std::uint8_t* out, std::size_t length);
    bool writeRam(RamBank bank, std::uint16_t address, const std::uint8_t* data, std::size_t length);
    /// The cells readRam() reaches, in place, for a host that maps them
    /// (a libretro memory map, a cheat engine, an achievement runtime).
    /// Main is $0000-$BFFF (48 KiB); LanguageCard1/2 4 KiB each;
    /// LanguageCardHigh 8 KiB; Aux 48 KiB and its language card only with
    /// //e memory. A write through `data` is writeRam()'s debugger write.
    RamRegion ramRegion(RamBank bank);
    KeyboardState keyboardState() const;

    /// The version, commit and capabilities of this archive.
    static SdkInfo sdkInfo();

    bool supportsState() const;

    /// Capture a synchronous machine snapshot in memory. The destination is
    /// replaced on success. State is versioned and binds the configured
    /// firmware and device topology. Taken in the middle of a Disk II sector
    /// write, it also carries that sector as it was before the write, so the
    /// restored drive's flushDisk() and ejectDisk() keep it as described there.
    bool saveState(std::vector<std::uint8_t>& out);

    /// Restore a snapshot into the same configuration — two exceptions: a
    /// state saved by a Core built as AppleIIPlus loads into an AppleII (the
    /// SDK models both on one board, its burst gate aside; how a host had to
    /// name the ][ before AppleII existed), and a state saved as Custom loads
    /// into an AppleII, AppleIIPlus, AppleIIe or AppleIIeEnhanced when its CPU,
    /// memory and firmware are that machine's (a named machine is a Custom
    /// with those fixed; how libretro-v1.3.1 named a machine whose Processor
    /// option was set). The CPU, the memory and the firmware are still
    /// checked: a 65C02 state does not load into an NMOS machine. The board's
    /// burst gate is not part of the state (CoreConfig::burstBoard).
    /// Embedded disks are restored in memory. A trusted path may bind
    /// drive/unit 0 to an existing private working copy. An empty path keeps
    /// its media detached from host writes. After validation, beforeRestore
    /// may veto the commit.
    bool loadState(const void* data, std::size_t size, std::string_view diskBacking = {},
                   std::string_view smartPortBacking = {},
                   const std::function<bool()>& beforeRestore = {});
    /// The same, with a working copy for each drive: `disk[0]` and `disk[1]`
    /// for the Disk II's two drives, `smartPort` for SmartPort unit 0. An
    /// empty path keeps that medium detached, as above.
    struct StateBackings {
        std::string_view disk[2];
        std::string_view smartPort;
    };
    bool loadState(const void* data, std::size_t size, const StateBackings& backings,
                   const std::function<bool()>& beforeRestore = {});
    /// Lowercase hex SHA-256, for a host recording what it ran. sha256File
    /// answers "" when the file cannot be read.
    static std::string sha256(const std::uint8_t* data, std::size_t length);
    static std::string sha256File(std::string_view path);

    /// Inject a 7-bit key. With no pending paste, a newer key replaces an
    /// unread latch value; while paste bytes remain, the key appends to them.
    /// II/II+ memory mode folds ASCII lowercase to uppercase.
    void queueKey(std::uint8_t ascii);
    /// Physical key state for IIe AKD ($C010), independent of the strobe.
    /// Tokens in 0..511 distinguish simultaneous host keys. queueKey still
    /// supplies character/repeat events; these calls do not inject a byte.
    void setKeyHeld(std::uint16_t token, bool down);
    /// Whether `token` is held, as setKeyHeld left it (saved in the state).
    bool keyHeld(std::uint16_t token) const;
    void releaseHeldKeys();
    /// Queue clipboard text, normalizing line endings to CR and filtering
    /// controls except CR/HT. Well-formed UTF-8 uses best-effort ASCII
    /// transliteration; other buffers use Apple high-ASCII masking.
    /// II/II+ mode folds lowercase to uppercase. At most 4096 characters
    /// including pending input are accepted. Returns output characters
    /// queued, not input bytes consumed; it does not wait for guest reads.
    std::size_t pasteText(std::string_view text);

    /// Drive one of the four Apple II paddle inputs directly. Values map to
    /// the RC discharge interval observed at $C064-$C067: 0 is shortest and
    /// 255 longest. Returns false for an index outside 0..3.
    bool setPaddle(int paddle, std::uint8_t value);
    /// Drive one of the three game-port push buttons exposed at $C061-$C063.
    /// Returns false for an index outside 0..2.
    bool setPaddleButton(int button, bool pressed);
    /// Convenience mapping for a modern two-axis joystick. Each finite axis
    /// is clamped from [-1,+1] onto paddles 0/1; non-finite values are centred.
    /// Dead zones, inversion and square-gate policy remain frontend concerns.
    void setJoystickAxes(float x, float y);

    /// Render the current Apple II video state entirely on the CPU. No GL
    /// context is involved; width is 280, 560 or 567 (docs/SDK.md § Rendering, by mode).
    /// At construction this is POM2's composite colour table (setDisplayMode()
    /// selects another CPU renderer, OpenEmulator's composite included). The
    /// CRT glass pass never runs here, so a frame is technical evidence and
    /// does not stand for what the application shows (docs/SDK.md § Rendering).
    FramebufferView renderFrame();
    /// Select the renderer renderFrame() runs. False, with the mode left as
    /// it was, for Rgb without an RGB card. Composite at construction. The
    /// OpenEmulator mode adds a PAL decoder's delay line on a PAL //e (decided
    /// at each renderFrame, so before or after loadRom alike); a //c PAL or a
    /// ][ / ][+ on PAL timing sends no PAL signal.
    bool setDisplayMode(DisplayMode mode);
    DisplayMode displayMode() const;
    /// Which PAL monitor decodes a PAL //e's picture (the application's CRT
    /// Settings ▸ Monitor, setting `pal_monitor`). JvcTm1010pn at
    /// construction. Kept on any machine; it acts only on a PAL //e, in the
    /// composite colour modes. A value past the last model is the default.
    void setPalMonitor(PalMonitorModel model);
    PalMonitorModel palMonitor() const;
    /// How much cross-colour a PAL //e line shows where the Apple's
    /// luminance trap is out: 0 none, 0.5 at construction (the model's own
    /// figure, unmeasured), 1 at most. Clamped to [0, 1]; a NaN is 0. Same
    /// scope as setPalMonitor (the application's setting `pal_cross_colour`).
    void setCrossColour(float amount);
    float crossColour() const;
    /// Machine cycle at which the last FINISHED video frame began. It changes
    /// once per video frame (17030 cycles NTSC, 20280 PAL), so a recorder
    /// that polls it between run() slices shorter than a frame renders every
    /// frame exactly once, in emulated time whatever the host does (UI-021).
    std::uint64_t lastVideoFrameStart() const;

    /// Configure the host PCM rate before running code that drives cassette
    /// audio. Pull methods also apply their sampleRate argument, but cassette
    /// pulses are converted while the guest runs and therefore need the rate
    /// in advance when it differs from the 44100 Hz default.
    void setAudioSampleRate(std::uint32_t sampleRate);

    /// Pull mono float32 samples from the built-in 1-bit speaker. The caller
    /// owns both the buffer and scheduling; call after emulating the matching
    /// span of CPU time. This is the filtered source signal with speaker
    /// gain applied, without the stereo mixer's final [-1, +1] clamp.
    /// Returns frameCount after filling, or zero for a null buffer, zero
    /// frames, or a zero sample rate; it does not advance the CPU.
    std::size_t pullSpeakerAudio(float* monoOutput, std::size_t frameCount,
                                 std::uint32_t sampleRate = 44100);
    /// Speaker gain in [0, 2]. Values outside the range are clamped.
    void setSpeakerVolume(float volume);

    /// Pull the complete interleaved stereo mix: centred built-in speaker,
    /// cassette and drive sounds, plus every attached sound card (a
    /// Mockingboard's AY1 on the left, AY2 on the right). Uses the shared mixer with unity master gain and stereo
    /// output clamped to [-1, +1]. Fills and returns frameCount, or returns
    /// zero for a null buffer, zero frames, or a zero sample rate, without
    /// advancing the CPU. The buffer must hold frameCount * 2 floats. This
    /// consumes the same speaker timeline as pullSpeakerAudio(); a host should
    /// use one API or the other, not both for the same emulated time span.
    std::size_t pullAudio(float* interleavedStereo, std::size_t frameCount,
                          std::uint32_t sampleRate = 44100);

    CpuState cpuState() const;
    /// Overwrite A, X, Y, P, S and PC at the current instruction boundary;
    /// the next step()/run() executes at `programCounter`. `cycles` and
    /// `halted` are ignored, and nothing else moves: the cycle counter, the
    /// soft switches (80STORE, RAMRD/RAMWRT, ALTZP, language card, video)
    /// and a pending IRQ are left as they are — which is what a RESET-vector
    /// trampoline could not do. Bit 5 of P reads 1 on every 6502, so it is
    /// forced. A CPU halted by STP, KIL or WAI is released. Same on the NMOS
    /// 6502 and the 65C02. Call between run()/step().
    void setCpuState(const CpuState& state);

    DisplayState displayState() const;
    /// Speaker toggles (accesses to $C030-$C03F) since the Core was created,
    /// a host read()/write() there included — as on the bus, it clicks.
    std::uint64_t speakerToggleCount() const;

    /// Called for each CPU bus access to a watched address, after it was
    /// performed, with the value read or written and the cycle it lands on
    /// (cpuState().cycles counts the same clock). Opcode fetches, interrupt
    /// stack pushes and soft-switch reads count; read()/write() from the
    /// host do not. A read watch sends every read through the slow path
    /// while armed, so arm only what you watch. Do not call run() or step()
    /// from inside the callback.
    using BusWatch = std::function<void(std::uint16_t address,
                                        std::uint8_t value, bool write,
                                        std::uint64_t cycle)>;
    void setBusWatch(BusWatch watch);                 ///< empty: off
    /// Arm [first, last] for reads and/or writes. Watches add up; returns
    /// false when first > last.
    bool watchAddresses(std::uint16_t first, std::uint16_t last,
                        bool reads, bool writes);
    void clearWatchedAddresses();

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace pom2

#endif // POM2_CORE_HPP
