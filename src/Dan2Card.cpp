// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.

// DAN ][ Controller — see Dan2Card.h.

#include "Dan2Card.h"

#include "SlotRomAsm.h"

#include <algorithm>
#include <array>
#include <cstring>

namespace {
constexpr uint8_t kMagic = 0xAC;
constexpr uint8_t kOk = 0x00, kIoErr = 0x27, kNoDev = 0x28, kWriteProt = 0x2B;
// Snapshot: "DAN1", port C (b3 the control word is the firmware's $FA), flags
// (b0 in command; b7..1 any other word's D6..0 XOR its reset value: an older
// POM2 reads the whole byte as b0), the command bytes (count +
// 6), the write in flight (unit + 1, block, count + bytes; unit + 1 = 3 is a
// write whose disk left mid-block, taken and dropped), the reply queue.
constexpr char kSnapMagic[4] = { 'D', 'A', 'N', '1' };
} // namespace

Dan2Card::Dan2Card(int slot) : slot_(slot), disks_(slot)
{
    buildOwnFirmware();
}

// POM2's page: the Dan ][ protocol as the EPROM speaks it, without its boot
// menu. ID bytes as the EPROM's (CPX #$20 / LDY #$00 / CPX #$03 / LDX #$3C:
// $Cn01/03/05/07 = $20/$00/$03/$3C, ProDOS and the Autostart ROM); boot =
// SAFEREAD of block 0 to $0800 and JMP $0801 with X = $n0, or on to the next
// slot (SLOOP, $FABA) when nothing is there and the autostart scan is what
// entered the page — ERR and BASIC otherwise; the ProDOS driver at $CnFF.
void Dan2Card::buildOwnFirmware()
{
    rom_.assign(256, 0x00);
    std::array<uint8_t, 256> page{};
    const uint8_t s = uint8_t(slot_ << 4);
    const uint8_t pA = uint8_t(0x80 + s), pC = uint8_t(0x82 + s), ctl = uint8_t(0x83 + s);
    pom2::SlotRomAsm a(page, slot_, "DAN ][ (POM2)");
    a.region("id", 0x00, 0x08)
     .emit({ 0xE0, 0x20, 0xA0, 0x00, 0xE0, 0x03, 0xA2, 0x3C });
    a.region("boot", 0x08, 0x30)
     .emit({ 0xA9, 0x0A, 0x85, 0x42 })               // SAFEREAD
     .emit({ 0xA9, s, 0x85, 0x43 })                  // unit: drive 1 of this slot
     .emit({ 0xA9, 0x00, 0x85, 0x44, 0x85, 0x46, 0x85, 0x47 })   // buffer $0800, block 0
     .emit({ 0xA9, 0x08, 0x85, 0x45 })
     .jsr("drv")
     .branch(0xB0, "next")                           // BCS: nothing to boot
     .emit({ 0xA2, s }).emit({ 0x4C, 0x01, 0x08 })   // LDX #$n0 / JMP $0801
     .label("next")
     .jmp("bootFail");                               // was JMP $FABA unchecked
    a.region("drv", 0x30, 0xFC)
     .emit({ 0xA9, 0xFA, 0x8D, ctl, 0xC0 })          // 8255: mode 2 on port A
     .emit({ 0xA9, kMagic }).jsr("send")
     .emit({ 0xA0, 0x00 })
     .label("cmd")
     .emit({ 0xB9, 0x42, 0x00 }).jsr("send")         // LDA $0042,Y
     .emit({ 0xC8, 0xC0, 0x06 }).branch(0xD0, "cmd")
     .jsr("recv")
     .branch(0xF0, "ok")
     .emit({ 0x38, 0x60 })                           // an error: SEC / RTS
     .label("ok")
     .emit({ 0xA5, 0x42 }).branch(0xF0, "status")
     .emit({ 0xC9, 0x03 }).branch(0xF0, "done")      // FORMAT: nothing follows
     .emit({ 0xC9, 0x02 }).branch(0xF0, "write")
     .emit({ 0xA0, 0x00 })                           // READ / SAFEREAD: 512 bytes in
     .label("rd1").jsr("recv").emit({ 0x91, 0x44, 0xC8 }).branch(0xD0, "rd1")
     .emit({ 0xE6, 0x45 })
     .label("rd2").jsr("recv").emit({ 0x91, 0x44, 0xC8 }).branch(0xD0, "rd2")
     .emit({ 0xC6, 0x45 })
     .label("done")
     .emit({ 0xA9, 0x00, 0x18, 0x60 })               // LDA #0 / CLC / RTS
     .label("status")
     .emit({ 0xA2, 0xFF, 0xA0, 0xFF, 0xA9, 0x00, 0x18, 0x60 })   // $FFFF blocks, as the EPROM
     .label("write")
     .emit({ 0xA0, 0x00 })
     .label("wr1").emit({ 0xB1, 0x44 }).jsr("send").emit({ 0xC8 }).branch(0xD0, "wr1")
     .emit({ 0xE6, 0x45 })
     .label("wr2").emit({ 0xB1, 0x44 }).jsr("send").emit({ 0xC8 }).branch(0xD0, "wr2")
     .emit({ 0xC6, 0x45 })
     .jmp("done")
     .label("send")
     .emit({ 0x8D, pA, 0xC0 })                       // STA port A
     .label("sw").emit({ 0xAD, pC, 0xC0 }).branch(0x10, "sw")    // until /OBF
     .emit({ 0x60 })
     .label("recv")
     .emit({ 0xAD, pC, 0xC0, 0x29, 0x20 }).branch(0xF0, "recv")  // until IBF
     .emit({ 0xAD, pA, 0xC0, 0x60 })
     // Boot failure. [C] Liron ROM $E90-$ED3 (roms/liron.rom), the rule
     // ProDOSHardDiskCard's page follows: the autostart scan left $00 = 0 and
     // $01 = $07F8 = $Cn ([C] ][+ / //e Monitor $FAB4-$FAD2), and $FABA must
     // be SLOOP's LDY #imm ($A0) — it is JSR $F954 on a 1977 ][ and LDA $AC
     // on a //c (roms/apple2o.rom, apple2c-32Kv0.rom, read 2026-12-20). Then
     // on to the next slot down; anything else (PR#n, Cn00G, POM2's Boot)
     // prints ERR and cold-starts BASIC. Until then the page jumped to $FABA
     // unchecked. The real card rarely gets here: its ATmega answers a failed
     // SAFEREAD with its boot-menu program ([C] ThorstenBr/Apple2Card @
     // 28e95956, Apple2Arduino.ino), which POM2 does not carry — and the real
     // EPROM, too, jumps to $FABA unchecked on ESC at its prompt.
     .label("bootFail")
     .emit({ 0xA6, 0x01, 0xEC, 0xF8, 0x07 }).branch(0xD0, "bootMsg")   // LDX $01 / CPX $07F8
     .emit({ 0xAD, 0xBA, 0xFA, 0x49, 0xA0, 0x05, 0x00 })               // LDA $FABA / EOR #$A0 / ORA $00
     .branch(0xD0, "bootMsg")
     .emit({ 0x4C, 0xBA, 0xFA })                                       // JMP $FABA: the next slot down
     .label("bootMsg")
     .emit({ 0x20, 0x93, 0xFE, 0x20, 0x89, 0xFE,                       // SETVID / SETKBD
             0x20, 0x8E, 0xFD, 0x20, 0x2D, 0xFF,                       // CROUT / PRERR
             0x4C, 0x00, 0xE0 });                                      // JMP $E000
    a.region("tail", 0xFC, 0x100)
     .emit({ 0x00, 0x00, 0xB7 }).byteOf("drv");      // 0 blocks = ask STATUS; $B7 as the EPROM
    romLayoutError_ = !a.finish();
    std::copy(page.begin(), page.end(), rom_.begin());
}

bool Dan2Card::loadEprom(const std::vector<uint8_t>& bytes)
{
    if (bytes.size() != 512) return false;
    rom_ = bytes;
    epromLoaded_ = true;
    return true;
}

void Dan2Card::useOwnFirmware()
{
    epromLoaded_ = false;
    buildOwnFirmware();
}

uint8_t Dan2Card::slotRomRead(uint8_t low8)
{
    const std::size_t page = rom_.size() > 256 ? std::size_t(portC_ & 1) : 0;
    return rom_[page * 256 + low8];
}

bool Dan2Card::peekSlotRom(uint8_t low8, uint8_t& out) const
{
    const std::size_t page = rom_.size() > 256 ? std::size_t(portC_ & 1) : 0;
    out = rom_[page * 256 + low8];
    return true;
}

uint8_t Dan2Card::deviceSelectRead(uint8_t low4)
{
    switch (low4 & 3) {
    case 0: {
        if (out_.empty()) return 0;
        const uint8_t v = out_.front();
        out_.pop_front();
        return v;
    }
    case 2:
        // [B] Intersil 82C55A FN2969 rev. 11, p. 14, fig. 16 "Mode 2 status
        // word format" (page image read): D7 /OBFA, D6 INTE1, D5 IBFA, D4
        // INTE2, D3 INTRA; D2..D0 Group B's, here mode-0 outputs (the mode
        // word $FA, fig. 4, p. 5), PC0 the EPROM's A8. /OBF is always high
        // (the ATmega takes every byte at once); IBF while a reply byte waits.
        // INTE1 and INTE2 are the PC6 and PC4 bit set/reset flags (p. 14,
        // "Set/Reset Port C Bit"). INTRA: [B] same sheet p. 12, figs. 12 and
        // 13 (page image): the OR of INTE1 AND PC7, INTE2 AND PC5, with the
        // four strobes at rest. No DAN ][ firmware sets an INTE, and PC3 is
        // not connected on the card.
        return uint8_t(0x80 | (out_.empty() ? 0x00 : 0x20) | (portC_ & 0x50) | (portC_ & 7)
                       | ((portC_ & 0x40) || (!out_.empty() && (portC_ & 0x10)) ? 0x08 : 0x00));
    case 3:
        // [B] FN2969 rev. 11, p. 4 (page image): "The control word register
        // can be both written and read"; D7 then reads 1.
        return control_;
    default:   // port B: page jumpers and the J4 header, not modelled
        return 0;
    }
}

void Dan2Card::deviceSelectWrite(uint8_t low4, uint8_t v)
{
    switch (low4 & 3) {
    case 0:
        command(v);
        break;
    case 3:
        if (!(v & 0x80)) {                       // port C bit set / reset
            const int bit = (v >> 1) & 7;
            if (v & 1) portC_ = uint8_t(portC_ | (1u << bit));
            else       portC_ = uint8_t(portC_ & ~(1u << bit));
        } else {
            // [B] FN2969 rev. 11, Mode Selection (pp. 5-6): a mode set
            // clears the output registers, including the PC0 page latch.
            portC_ = 0;
            control_ = v;
        }
        break;
    default:
        break;
    }
}

void Dan2Card::command(uint8_t b)
{
    if (writeUnit_ >= 0) {                       // the 512 bytes of a write
        writeBuf_.push_back(b);
        if (writeBuf_.size() == 512) {
            if (writeUnit_ != kDiscardWrite)     // its disk left mid-block
                disks_.backing(writeUnit_).writeBlock(writeBlock_, writeBuf_.data());
            writeUnit_ = -1;
            writeBuf_.clear();
        }
        return;
    }
    if (!inCommand_) {
        if (b == kMagic) { inCommand_ = true; cmd_.clear(); }
        return;                                  // anything else: firmware upload sync, ignored
    }
    cmd_.push_back(b);
    // [C] Apple2Arduino.ino @ 28e95956, do_command and do_version:
    // VERSION and the EPROM sync probe answer immediately after the opcode.
    // So does its default case, $27: only these opcodes read parameters.
    const bool shortCommand = cmd_.size() == 1 &&
        b > 0x0A && b != 0x8D && b != 0xA0 && b != 0xA3;
    // [C] Dan ][ EPROM +$07B sends $AC, then $0042..$0047 in ascending order.
    if (!shortCommand && cmd_.size() < 6) return;
    inCommand_ = false;
    // [B] FN2969 rev. 11, Mode 2: port A has one output latch.
    // [C] write_dataport waits for IBFA to clear before strobing each byte.
    // The final byte can still be unread when the firmware accepts another
    // command. POM2 buffers whole replies, bounded to fit a session record.
    if (out_.size() > kMaxUnreadReply) out_.clear();
    execute();
}

void Dan2Card::replyBlock(const uint8_t* data512)
{
    reply(kOk);
    out_.insert(out_.end(), data512, data512 + 512);
}

// [C] ThorstenBr/Apple2Card @ 28e95956, Apple2Arduino.ino, do_command.
void Dan2Card::execute()
{
    const uint8_t cmd = cmd_[0];
    std::array<uint8_t, 512> buf{};
    if (cmd == 0x0B) {
        // [C] fwversion.h and do_version: version, MCU, feature bits,
        // then 507 reserved zero bytes. POM2 models the disk-only profile.
        buf[0] = 3; buf[1] = 4; buf[2] = 2; buf[3] = 3; buf[4] = 0xC0;
        replyBlock(buf.data());
        return;
    }
    if (cmd_.size() < 6) { reply(kIoErr); return; }   // $FF, or an opcode it does not have
    const int bay = (cmd_[1] & 0x80) ? 1 : 0;
    const uint32_t block = uint32_t(cmd_[4] | cmd_[5] << 8);
    pom2::Block512Backing& b = disks_.backing(bay);
    switch (cmd) {
    case 0: case 3:                              // STATUS, FORMAT
        // [C] do_format calls do_status, which reports an open failure as $27.
        reply(b.isLoaded() ? kOk : kIoErr);
        break;
    case 1: case 10:                             // READ, SAFEREAD
        if (!b.isLoaded() && cmd == 10 && block == 0 && epromLoaded_) {
            // The boot read of an empty bay, under the REAL EPROM. The card
            // answers it with its boot-menu program ([C] Apple2Arduino.ino @
            // 28e95956, do_read + read_bootblock), which POM2 does not carry;
            // answered $28, the EPROM returned (SEC / RTS) into whatever RAM
            // held at $0801 — its BRK goes to $0008. So the answer is OK and
            // a block of POM2's own: the guard of POM2's own page
            // (buildOwnFirmware, bootFail), at $0801.
            static constexpr uint8_t kNoVolume[] = {
                0x01,                                     // $0800
                0xA6, 0x01, 0xEC, 0xF8, 0x07, 0xD0, 0x0C, // LDX $01 / CPX $07F8 / BNE msg
                0xAD, 0xBA, 0xFA, 0x49, 0xA0, 0x05, 0x00, // LDA $FABA / EOR #$A0 / ORA $00
                0xD0, 0x03, 0x4C, 0xBA, 0xFA,             // BNE msg / JMP $FABA
                0x20, 0x93, 0xFE, 0x20, 0x89, 0xFE,       // msg: SETVID / SETKBD
                0x20, 0x8E, 0xFD, 0x20, 0x2D, 0xFF,       // CROUT / PRERR
                0x4C, 0x00, 0xE0 };                       // JMP $E000
            std::copy(std::begin(kNoVolume), std::end(kNoVolume), buf.begin());
            replyBlock(buf.data());
        }
        else if (!b.isLoaded())            reply(kNoDev);
        else if (block >= b.blockCount() || !b.readBlock(block, buf.data())) reply(kIoErr);
        else                               replyBlock(buf.data());
        break;
    case 2:                                      // do_write starts with do_status
        if (!b.isLoaded())                 reply(kIoErr);
        // POM2's own: the firmware defines $2B and never sends it (a write
        // answers $00 or $27, [C] Apple2Arduino.ino @ 28e95956 do_write) —
        // kept so a protected image is told to ProDOS as what it is.
        else if (b.isWriteProtected())     reply(kWriteProt);
        else if (block >= b.blockCount())  reply(kIoErr);
        else { reply(kOk); writeUnit_ = bay; writeBlock_ = uint16_t(block); writeBuf_.clear(); }
        break;
    case 4: case 8:                              // set volume, one-byte answer
        reply(kOk);
        break;
    case 6: case 7:                              // set volume, 512-byte answer
        replyBlock(buf.data());
        break;
    case 5: case 9:                              // get volume: one image per SD slot
        buf[0] = 1; buf[1] = 1;
        replyBlock(buf.data());
        break;
    default:                                     // incl. the boot-menu program's reads
        reply(kIoErr);
        break;
    }
}

int Dan2Card::transferInFlight(int bay) const
{
    if (bay < 0 || bay > 1 || writeUnit_ != bay) return 0;
    const int n = static_cast<int>(writeBuf_.size());
    return n < 1 ? 1 : (n > 511 ? 511 : n);
}

void Dan2Card::failInterruptedTransfer(int bay, int /*offset*/)
{
    if (bay >= 0 && bay <= 1 && writeUnit_ == bay) writeUnit_ = kDiscardWrite;
}

// [B] FN2969 rev. 11, Mode Selection (p. 5): RESET makes all ports inputs.
// Page 0 then: [B] DAN ][ schematic rev 1.1.1 (Apple2Card-schematic.pdf,
// page image): R2, 4.7k to ground, holds the EPROM's A8 low. The bus /RES,
// inverted, drives the 82C55A's RESET. [B] FN2969 p. 4: RESET "initializes
// the control register to 9Bh".
void Dan2Card::onReset()
{
    portC_ = 0;
    control_ = kResetControl;
    inCommand_ = false;
    cmd_.clear();
    writeUnit_ = -1;
    writeBuf_.clear();
    out_.clear();
}

void Dan2Card::appendSnapshotState(std::vector<uint8_t>& out) const
{
    out.insert(out.end(), kSnapMagic, kSnapMagic + 4);
    const bool fw = control_ == kFirmwareControl;
    out.push_back(uint8_t((portC_ & 0x57) | (fw ? 0x08 : 0)));
    out.push_back(uint8_t((inCommand_ ? 1 : 0) | (fw ? 0 : ((control_ ^ kResetControl) & 0x7F) << 1)));
    out.push_back(uint8_t(cmd_.size()));
    for (std::size_t i = 0; i < 6; ++i) out.push_back(i < cmd_.size() ? cmd_[i] : 0);
    out.push_back(uint8_t(writeUnit_ + 1));
    out.push_back(uint8_t(writeBlock_)); out.push_back(uint8_t(writeBlock_ >> 8));
    out.push_back(uint8_t(writeBuf_.size())); out.push_back(uint8_t(writeBuf_.size() >> 8));
    out.insert(out.end(), writeBuf_.begin(), writeBuf_.end());
    out.push_back(uint8_t(out_.size())); out.push_back(uint8_t(out_.size() >> 8));
    out.insert(out.end(), out_.begin(), out_.end());
}

bool Dan2Card::restoreRuntime(const uint8_t* d, std::size_t len)
{
    if (!d || len < 4 + 3 + 6 + 3 + 2 || std::memcmp(d, kSnapMagic, 4) != 0) return false;
    std::size_t p = 4;
    const uint8_t pc = d[p++], flags = d[p++], n = d[p++];
    const bool inCmd = (flags & 1) != 0;
    // A command still collecting has under 6 bytes (the 6th executes it),
    // and a write in flight under 512 (the 512th commits it): a record
    // saying otherwise wedged the parser, every later byte growing a vector.
    if (n > 6 || (inCmd && n >= 6)) return false;
    const uint8_t* c = d + p; p += 6;
    const int wu = int(d[p++]) - 1;
    const uint16_t wb = uint16_t(d[p] | d[p + 1] << 8); p += 2;
    if (p + 2 > len) return false;
    const std::size_t wn = std::size_t(d[p] | d[p + 1] << 8); p += 2;
    if (wn > 512 || wu > kDiscardWrite || (wu >= 0 && wn >= 512) ||
        (wu < 0 && wn != 0) || p + wn + 2 > len) return false;
    const uint8_t* w = d + p; p += wn;
    const std::size_t on = std::size_t(d[p] | d[p + 1] << 8); p += 2;
    if (p + on > len || on > kMaxUnreadReply + 513) return false;
    portC_ = pc & 0x57;
    inCommand_ = inCmd;
    control_ = (pc & 0x08) ? kFirmwareControl
                           : uint8_t(kResetControl ^ (flags >> 1));   // an older record: the reset word
    cmd_.assign(c, c + n);
    writeUnit_ = wu;
    writeBlock_ = wb;
    writeBuf_.assign(w, w + wn);
    out_.assign(d + p, d + p + on);
    return true;
}

void Dan2Card::loadSnapshotState(const uint8_t* d, std::size_t len)
{
    (void)restoreRuntime(d, len);
}
