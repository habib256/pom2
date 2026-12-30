// SPDX-License-Identifier: GPL-3.0-or-later
#include "UniDiskProcessor.h"
#include "ResourcePaths.h"
#include "ByteIO.h"
#include "Logger.h"
#include "Sha256.h"
#include "Utf8Path.h"
#include <algorithm>
#include <cstdlib>
#include <fstream>

namespace pom2 {

// [B] Apple memo "Macintosh versus IIgs Sector Sizes and Two-to-One
// Interleave", 2 May 1988, p. 1 (page image; bitsavers, apple/disk/sony/
// Mac_v_IIgs_sectors.pdf): UniDisk 3.5, FCLK 7.8336 MHz, 2.04248366 us a cell.
// [C] ROM $E58A/$EBFD: the IWM in its 8 MHz mode, 16 clocks a cell.
// [B] UniDisk TN #5: downloaded code runs "at slightly under 2 MHz". So the
// CPU is FCLK / 4, 1.9584 MHz: inferred, [F] for the divider itself. Settled
// by: a scope on the 65C02's clock pin. [A] That chip is a GTE G65SC02P-2
// (bitsavers, apple/disk/sony/Liron/liron_t.jpg, a photo of the board).
// IWMDevice accepts groups of seven ticks. Convert absolute timestamps
// so the fractional remainder carries across sparse register accesses.
static constexpr double kDriveIwmHz = 7'833'600.0;
static constexpr uint64_t driveTime(uint64_t cycles)
{
    return cycles * 4 / POM2_IWM_TICKS_PER_CPU_CYCLE;
}

UniDiskProcessor::UniDiskProcessor(Disk35Image& image) : image_(image)
{
    memory_.setForeignBus(this);
    cpu_.setDiagnostics(false);
    cpu_.setCpuMode(M6502::CpuMode::CMOS);
    // [B] GTE 1987 data book p. 1-11 (page image): on that G65SC02 the X3, X7,
    // XB and XF opcodes are one-byte NOPs, as on NCR's part: no RMB, BBR, WAI, STP.
    cpu_.setNcr65C02(true);
    drive_.setStandardClock(kDriveIwmHz / POM2_IWM_TICKS_PER_CPU_CYCLE);
    drive_.setImage(&image_);
    // Not an Apple 3.5 Drive port. [C] unidisk.bin strobes MotorOn at
    // $E61C-$E623, when /MOTORON reads 1, from its start-up with a disk in
    // ($E9FD-$EA04) and before a transfer ($E49D) only. An EXECUTE passes
    // through neither, so a /ENBL preset (Sony35Drive::monW) could leave a
    // downloaded routine with a stopped motor (see control). [F] How the
    // UniDisk board gates its mechanism's enable and motor. Settled by: its
    // schematic; bitsavers' Unidisk_Schematic.pdf is another drive's interface chip.
    drive_.setEnablePresets(false);
    iwm_.setPhasesCallback([this](uint8_t phases) {
        if (!(gate0_ & 2) && (gate1_ & 2)) drive_.seekPhaseW(phases, iwm_.emuCycles());
    });
}

bool UniDiskProcessor::loadFirmware()
{
    // Read wide on Windows (envUtf8): a narrow getenv spells the name in the
    // ANSI code page.
    const std::string overridePath = envUtf8("POM2_UNIDISK_ROM");
    const auto path = !overridePath.empty() ? overridePath : findResource("roms/unidisk.bin");
    std::ifstream file(fsPath(path), std::ios::binary);
    if (!file.read(reinterpret_cast<char*>(rom_.data()), rom_.size()) || file.peek() != EOF ||
        sha256Hex(rom_.data(), rom_.size()) !=
        "9f9f9160938f0b69c6f532f9acf194e3b48de8b195b6b47faad8423d6c1e3cce") return false;
    return true;
}

bool UniDiskProcessor::start()
{
    if (!loadFirmware()) return false;
    // [A] SPCOMPARE on A2M2053: STATUS $05 ends in $FF at idle.
    // [C] $ED96 sends RAM $56-$5D. Seed this byte only on startup so
    // downloads and restored sessions retain their own value.
    ram_[0x5d] = 0xff;
    cpu_.hardReset();
    return runUntil(0xe79c); // [C] reset and initialize the drive's RAM vectors.
}

bool UniDiskProcessor::busReset()
{
    // The bus reset is the drive CPU's RESET, not a power cycle.
    // [C] UniDisk ROM: only the reset vector ($E761) leads to $E9A4, which
    // makes the drive ready for a new INIT; the host's scan after a bus reset
    // would find no unnumbered drive otherwise. That path tests a signature
    // in $00-$07 ($E5A5) and rebuilds the hook and mark tables only when it is
    // gone (power-up). It clears no RAM; $62/$63, FORMAT's interleave and
    // sides, always go back to $04/$80 ($E7BC).
    // [B] UniDisk TN #4: those two "are set to defaults whenever the INIT call
    // is issued"; IIgs Firmware Reference (1987) p. 145 (OCR): the hooks "are
    // reset when power up occurs or a reset control call is issued".
    request_ = busEnabled_ = false;
    gate0_ = gate1_ = 0;
    iwm_.releaseSony35();
    cpu_.hardReset();
    if (!runUntil(0xe79c)) return false;
    // [C] $E79C: once numbered, the drive passes the enable to the next one.
    // The host's INIT is answered by SmartPortBusDevice, so do it here.
    cpu_.setAccumulator(0x44);
    return call(0xe67c);
}

uint8_t UniDiskProcessor::read(uint16_t address)
{
    if (address < ram_.size()) return ram_[address];
    if (address >= 0xe000) return rom_[address - 0xe000];
    iwm_.tick(driveTime(memory_.getCycleCounter()));
    if (address >= 0xa00 && address < 0xc00) {
        const auto value = iwm_.read(address & 15);
        if (gate0_ & 2) {
            const auto select = iwm_.control() & 0xc0;
            if (select == 0x40) {
                if (incoming_ && wireOffset_ == incoming_->size() &&
                    (gate0_ & 8) && !(iwm_.phases() & 1)) {
                    ackSeen_ = true;
                    request_ = false;
                }
                receiving_ = request_ && busEnabled_ && iwm_.isActive();
                return uint8_t((value & 0x7f) | (receiving_ ? 0x80 : 0));
            }
            if (select == 0 && incoming_) {
                if (!receiving_ || wireOffset_ == incoming_->size()) return 0;
                return (*incoming_)[wireOffset_++];
            }
        }
        return value;
    }
    if (address >= 0x800 && address < 0xa00) {
        // [C] Drive ROM, disassembly brouhaha/a2-liron @ 3984c767 liron.asm:205-212:
        // the names and bits. [D] Casso c57c591 UniDisk35Drive::ReadGateArray. IWMDIR
        // selects REQ on the cable or the sense register of the mechanism.
        // The last-drive bit's polarity: [B] Apple, "Pin assignment on Apple
        // floppy disk drive" (1985; page 4 of that PDF, page image): DB-19 pin 16
        // is ground on an input port, +5 V through 2k on the output port. [A]
        // robertrico/a2m2053_controller @ 9eb1d0f7, research_notes.md § 10: the
        // pin reaches the drive's gate array. High: no drive behind.
        if (address & 1) {
            const bool sense = (gate0_ & 2) ? request_ && busEnabled_
                : !(gate1_ & 2) || drive_.senseR(iwm_.emuCycles());
            return uint8_t((sense ? 0x10 : 0) | (busEnabled_ ? 2 : 0) | (iwm_.phases() & 1));
        }
        return uint8_t((lastOnChain_ ? 0x10 : 0) | (busEnabled_ ? 0 : 8) |
                       ((iwm_.control() & 0x80) ? 4 : 0) |
                       (iwm_.isActive() ? 0 : 2) | (gate0_ & 1));
    }
    return 0xff;
}

void UniDiskProcessor::write(uint16_t address, uint8_t value)
{
    if (address < ram_.size()) { ram_[address] = value; return; }
    if (address >= 0xc00) return;
    iwm_.tick(driveTime(memory_.getCycleCounter()));
    if (address >= 0xa00) { iwm_.write(address & 15, value); return; }
    if (address & 1) {
        gate1_ = value;
        if (!(value & 0x10)) iwm_.reset();
    } else {
        gate0_ = value;
        drive_.ssW(value & 1);
    }
    if (!(gate0_ & 2) && (gate1_ & 2)) iwm_.setSony35(&drive_);
    else iwm_.releaseSony35();
}

bool UniDiskProcessor::runUntil(uint16_t address)
{
    // An uploaded routine may never RTS (e.g. a missing disk mark).
    // Bound a synchronous command so a faulty guest cannot block the UI.
    const auto start = memory_.getCycleCounter();
    while (cpu_.getProgramCounter() != address) {
        if (cpu_.isHalted() || memory_.getCycleCounter() - start >= 2500000) return false;
        cpu_.step();
    }
    return true;
}

bool UniDiskProcessor::call(uint16_t entry, uint16_t stop)
{
    // Stack an RTS address in unmapped memory as the packet dispatch return.
    cpu_.setStackPointer(0xfd);
    ram_[0x1fe] = 0xfe;
    ram_[0x1ff] = 0xdf;
    cpu_.setProgramCounter(entry);
    return runUntil(stop);
}

void UniDiskProcessor::strobe(uint8_t reg)
{
    drive_.seekPhaseW(reg, iwm_.emuCycles());
    drive_.seekPhaseW(reg | 8, iwm_.emuCycles());
    drive_.seekPhaseW(reg, iwm_.emuCycles());
}

void UniDiskProcessor::selectBlock(uint32_t block)
{
    // The block service and the downloaded routine operate on the same
    // spindle. Reconstruct the head position left by the last block access.
    unsigned track = 0;
    for (; track < 79; ++track) {
        const unsigned n = image_.sectorsForTrack(track) * image_.headCount();
        if (block < n) break;
        block -= n;
    }
    const bool side = block >= unsigned(image_.sectorsForTrack(track));
    drive_.ssW(false);
    strobe(drive_.track() > int(track) ? 4 : 0);
    while (drive_.track() != int(track)) strobe(1);
    strobe(2);
    drive_.ssW(side);
    ram_[0x16] = uint8_t(track | (side ? 0x80 : 0));
}

uint8_t UniDiskProcessor::control(uint8_t code, size_t count,
                                  const std::vector<uint8_t>& wire, uint8_t unit,
                                  uint32_t lastBlock)
{
    // Reject malformed parameter sizes before the ROM receives into RAM.
    const size_t dest = ram_[0x64] | (ram_[0x65] << 8);
    // [C] ROM $ECFD, $ED0F, $ED38: the drive never looks at a list's length and
    // takes the first bytes, so a longer one is served. A shorter one leaves
    // it old bytes of its buffer for an address: $21 is POM2's choice there.
    if ((code == 5 && count < 6) || (code == 6 && count < 2) ||
        (code == 7 && (dest > ram_.size() || count > ram_.size()-dest)) ||
        code < 5 || code > 7 || wire.size() < 11 || wire[1] != (0x80 | unit)) return 0x21;

    // INIT is handled by the host-facing responder. The drive ROM compares
    // this assigned ID with the wire destination in its receiver at $EA4C
    // (`CMP $0B`).
    ram_[0x0b] = uint8_t(0x80 | unit);
    ram_[0x13] = 0; // $E825-$E832 selects mechanism one for this ID.
    incoming_ = &wire;
    wireOffset_ = 0;
    receiving_ = ackSeen_ = false;
    // [C] ROM entries include the call into the packet receiver. It selects
    // IWMDIR, polls REQ, decodes high bits, checks the checksum/end marker,
    // asserts ACK and waits for REQ to fall before touching the mechanism.
    const uint16_t entries[]{0xed0f, 0xed38, 0xed31};
    bool ok = call(entries[code-5], code == 5 ? 0xed12 : 0xdfff);
    if (ok && code == 5) {
        // The firmware has reselected the mechanism after the packet.
        if (lastBlock < image_.blockCount()) selectBlock(lastBlock);
        else if (image_.isLoaded() && !drive_.isMotorOn()) {
            // The ROM started on an empty bay and strobed no MotorOn, the disk
            // came later, and no block was read since: a stopped platter
            // passes no flux (Sony35Drive), and the routine read noise. The
            // motor is on for it, the head left where it is. Decided here, so
            // a power cycle and a restored session are covered too.
            // [A] robertrico/a2m2053_controller @ 9eb1d0f7, research_notes.md:
            // the mechanism spins "for about 0.5 s on its own" at an insertion,
            // then stops. [B] ERS 699-0452-A sheet 36 § 3.6 (page image): "for 2 seconds
            // maximum". [F] So whether an EXECUTE after that finds it
            // turning. Settled by: that EXECUTE on the iron.
            const bool side = drive_.side1();
            drive_.ssW(false);   // MotorOn is register 2: SEL low
            strobe(2);
            drive_.ssW(side);
        }
        ok = runUntil(0xdfff);
    }
    incoming_ = nullptr;
    if (!ok || !ackSeen_) return 0x27;
    // [C] $E79C after enumeration: pass enable down the chain, release
    // ENBUS before waiting for another packet. Run the gate-write routine.
    cpu_.setAccumulator(0x44);
    if (!call(0xe67c)) return 0x27;
    cpu_.setAccumulator(0x08);
    return call(0xe67c) ? 0 : 0x27;
}

void UniDiskProcessor::clearCallStatus()
{
    // [C] UniDisk ROM $E837-$E842, run: a command other than STATUS clears RAM
    // $56-$5C before it is dispatched; $5D is left alone.
    // [B] Apple IIc Technical Reference Manual (Addison-Wesley, 1987) p. 132
    // (page image): "The last four bytes of the status list are set only after
    // a CONTROL call with control code = $05, and are 0 after any other call
    // (STATUS calls do not clear the status bytes)." Its four take in $5D,
    // which reads $FF at idle on the iron ([A], see start): the ROM decides.
    std::fill_n(ram_.begin() + 0x56, 7, uint8_t{0});
}

void UniDiskProcessor::resetHooks()
{
    // [C] UniDisk ROM $ECF1 JMP $E7D9: CONTROL $00 puts back the hook vectors
    // at $70-$8C and the mark tables at $8D-$A2, and nothing else.
    // [B] Same manual p. 138 (OCR): "performs a warm reset of the device".
    (void)call(0xe7d9);
}

void UniDiskProcessor::status(uint8_t* result) const
{
    // [C] UniDisk ROM, STATUS $05: the drive sends its RAM $56-$5D, and
    // EXECUTE leaves A/X/Y/P in $59-$5C — A is byte 3. [B] Apple IIc
    // Technical Reference 2nd ed. p. 242 (page image) agrees; the IIgs
    // Firmware Reference p. 143 shows A at byte 4, and POM2 followed it
    // until 2026-12-20. Both tables leave Y out; the Addison-Wesley IIc
    // Technical Reference Manual (1987) p. 131 (page image) has $00, Error,
    // Retries, $00, then A, X, Y, P at bytes 4-7. Three readings: the ROM
    // decides. [B] Same manual p. 132 (page image), byte 1: bit 5 address
    // mark or checksum, 4 data checksum, 3 bitslip, 2 seek; byte 2 is the
    // number of address fields passed. Both stay 0 after a block call here:
    // the block service reads the image, it does not search the track.
    std::copy_n(ram_.begin()+0x56, 8, result);
}

void UniDiskProcessor::appendState(std::vector<uint8_t>& out) const
{
    out.insert(out.end(), ram_.begin(), ram_.end());
    byteio::putU64(out, memory_.getCycleCounter());
    out.insert(out.end(), {gate0_, gate1_, cpu_.getAccumulator(), cpu_.getXRegister(),
                          cpu_.getYRegister(), cpu_.getStatusRegister(), cpu_.haltCode()});
    // A snapshot is taken between commands. call() supplies the PC and stack
    // pointer at the next invocation. The cached disk angle and flux do persist.
    std::vector<uint8_t> iwm, mechanism, write;
    iwm_.appendSnapshotState(iwm);
    drive_.appendSnapshotState(mechanism);
    drive_.appendSessionWriteState(write);
    for (const auto* part : {&iwm, &mechanism, &write}) {
        byteio::putU32(out, uint32_t(part->size()));
        out.insert(out.end(), part->begin(), part->end());
    }
}

bool UniDiskProcessor::restoreState(const uint8_t* data, size_t size,
                                    const UniDiskProcessor* previous)
{
    // Called on a staged processor. No live register or medium is changed
    // until the surrounding card has accepted every bay.
    if (size < ram_.size() + 15) return false;
    byteio::Reader r(data, size);
    std::copy_n(data, ram_.size(), ram_.begin());
    r.pos = ram_.size();
    const auto cycles = r.u64();
    if (cycles > uint64_t(INT64_MAX)/7) return false;
    memory_.setCycleCounter(cycles);
    gate0_ = r.u8(); gate1_ = r.u8();
    cpu_.setAccumulator(r.u8()); cpu_.setXRegister(r.u8()); cpu_.setYRegister(r.u8());
    cpu_.setStatusRegister(r.u8());
    const uint8_t halt = r.u8();
    if (halt > 2) return false;
    cpu_.setHaltCode(halt);
    for (int section = 0; section < 3; ++section) {
        if (!r.has(4)) return false;
        const size_t n = r.u32();
        if (n > size - r.pos) return false;
        const auto* part = data + r.pos;
        r.pos += n;
        bool ok;
        if (section == 0) {
            iwm_.setRestoring(true);
            if (!(gate0_ & 2) && (gate1_ & 2)) iwm_.setSony35(&drive_);
            ok = iwm_.loadSnapshotState(part, n);
            iwm_.setRestoring(false);
        } else if (section == 1) ok = drive_.loadSnapshotState(part, n);
        else ok = drive_.loadSessionWriteState(part, n);
        if (!ok) return false;
    }
    if (r.pos != size) return false;
    if (previous) { rom_ = previous->rom_; return true; }
    if (loadFirmware()) return true;
    log().warn("Liron", "this session ran a UniDisk 3.5's own processor: it needs "
                        "roms/unidisk.bin, which is not installed");
    return false;
}
}
