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

// Scc8530Device — see Scc8530Device.h for what is ported and what is not.
// Every function carries the MAME `z80scc.cpp` symbol and line it came
// from (commit 588eeb33707f8d392701716c41b0420a48c41f28).

#include "Scc8530Device.h"

#include "ByteIO.h"

#include <cstring>



namespace pom2 {

namespace {

// ─── Register bit definitions — MAME z80scc.cpp:144-365 @ mame0289, verbatim ────────

enum : uint8_t {
    RR0_RX_CHAR_AVAILABLE = 0x01,
    RR0_ZC                = 0x02,
    RR0_TX_BUFFER_EMPTY   = 0x04,
    RR0_DCD               = 0x08,
    RR0_SYNC_HUNT         = 0x10,
    RR0_CTS               = 0x20,
    RR0_TX_UNDERRUN       = 0x40,
    RR0_BREAK_ABORT       = 0x80,
};

enum : uint8_t {
    RR1_ALL_SENT          = 0x01,
    RR1_RESIDUE_CODE_MASK = 0x0e,
    RR1_PARITY_ERROR      = 0x10,
    RR1_RX_OVERRUN_ERROR  = 0x20,
    RR1_CRC_FRAMING_ERROR = 0x40,
    RR1_END_OF_FRAME      = 0x80,
};

// Universal Bus WR0 commands for the 85X30 family.
enum : uint8_t {
    WR0_REGISTER_MASK         = 0x07,
    WR0_COMMAND_MASK          = 0x38,
    WR0_NULL                  = 0x00,
    WR0_POINT_HIGH            = 0x08,
    WR0_RESET_EXT_STATUS      = 0x10,
    WR0_SEND_ABORT            = 0x18,
    WR0_ENABLE_INT_NEXT_RX    = 0x20,
    WR0_RESET_TX_INT          = 0x28,
    WR0_ERROR_RESET           = 0x30,
    WR0_RESET_HIGHEST_IUS     = 0x38,
};

enum : uint8_t {
    WR1_EXT_INT_ENABLE      = 0x01,
    WR1_TX_INT_ENABLE       = 0x02,
    WR1_PARITY_IS_SPEC_COND = 0x04,
    WR1_RX_INT_MODE_MASK    = 0x18,
    WR1_RX_INT_DISABLE      = 0x00,
    WR1_RX_INT_FIRST        = 0x08,
    WR1_RX_INT_ALL          = 0x10,
    WR1_RX_INT_PARITY       = 0x18,
    WR1_WREQ_ON_RX_TX       = 0x20,
    WR1_WREQ_FUNCTION       = 0x40,
    WR1_WREQ_ENABLE         = 0x80,
};

enum : uint8_t {
    WR3_RX_ENABLE              = 0x01,
    WR3_SYNC_CHAR_LOAD_INHIBIT = 0x02,
    WR3_ADDRESS_SEARCH_MODE    = 0x04,
    WR3_RX_CRC_ENABLE          = 0x08,
    WR3_ENTER_HUNT_MODE        = 0x10,
    WR3_AUTO_ENABLES           = 0x20,
    WR3_RX_WORD_LENGTH_MASK    = 0xc0,
};

enum : uint8_t {
    WR4_PARITY_ENABLE   = 0x01,
    WR4_PARITY_EVEN     = 0x02,
    WR4_STOP_BITS_MASK  = 0x0c,
    WR4_STOP_BITS_1     = 0x04,
    WR4_STOP_BITS_1_5   = 0x08,
    WR4_STOP_BITS_2     = 0x0c,
    WR4_SYNC_MODE_MASK  = 0x30,
    WR4_CLOCK_RATE_MASK = 0xc0,
    WR4_CLOCK_RATE_X1   = 0x00,
    WR4_CLOCK_RATE_X16  = 0x40,
    WR4_CLOCK_RATE_X32  = 0x80,
    WR4_CLOCK_RATE_X64  = 0xc0,
};

enum : uint8_t {
    WR5_TX_CRC_ENABLE       = 0x01,
    WR5_RTS                 = 0x02,
    WR5_CRC16               = 0x04,
    WR5_TX_ENABLE           = 0x08,
    WR5_SEND_BREAK          = 0x10,
    WR5_TX_WORD_LENGTH_MASK = 0x60,   // Tx bits/char — see txWordLength
    WR5_DTR                 = 0x80,
};

enum : uint8_t {
    WR9_CMD_MASK        = 0xc0,
    WR9_CMD_NORESET     = 0x00,
    WR9_CMD_CHNB_RESET  = 0x40,
    WR9_CMD_CHNA_RESET  = 0x80,
    WR9_CMD_HW_RESET    = 0xc0,
    WR9_BIT_VIS         = 0x01,
    WR9_BIT_NV          = 0x02,
    WR9_BIT_DLC         = 0x04,
    WR9_BIT_MIE         = 0x08,
    WR9_BIT_SHSL        = 0x10,
    WR9_BIT_IACK        = 0x20,
};

enum : uint8_t {
    WR11_RCVCLK_TYPE     = 0x80,
    WR11_RCVCLK_SRC_MASK = 0x60,
    WR11_RCVCLK_SRC_RTXC = 0x00,
    WR11_RCVCLK_SRC_TRXC = 0x20,
    WR11_RCVCLK_SRC_BR   = 0x40,
    WR11_RCVCLK_SRC_DPLL = 0x60,
    WR11_TRACLK_SRC_MASK = 0x18,
    WR11_TRACLK_SRC_RTXC = 0x00,
    WR11_TRACLK_SRC_TRXC = 0x08,
    WR11_TRACLK_SRC_BR   = 0x10,
    WR11_TRACLK_SRC_DPLL = 0x18,
};

enum : uint8_t {
    WR14_DPLL_CMD_MASK  = 0xe0,
    WR14_BRG_ENABLE     = 0x01,
    WR14_BRG_SOURCE     = 0x02,
    WR14_DTR_REQ_FUNC   = 0x04,
    WR14_AUTO_ECHO      = 0x08,
    WR14_LOCAL_LOOPBACK = 0x10,
};

enum : uint8_t {
    WR15_WR7PRIME   = 0x01,
    WR15_ZEROCOUNT  = 0x02,
    WR15_STATUS_FIFO= 0x04,
    WR15_DCD        = 0x08,
    WR15_SYNC       = 0x10,
    WR15_CTS        = 0x20,
    WR15_TX_EOM     = 0x40,
    WR15_BREAK_ABORT= 0x80,
};

// MAME register indices (z80scc.h). Only the names actually reachable on
// an NMOS 8530 after `scc_register_read`'s remap are spelled out here.
enum : uint8_t {
    REG_RR0_STATUS          = 0,
    REG_RR1_SPEC_RCV_COND   = 1,
    REG_RR2_INTERRUPT_VECT  = 2,
    REG_RR3_INTERUPPT_PEND  = 3,
    REG_RR8_RECEIVE_DATA    = 8,
    REG_RR10_MISC_STATUS    = 10,
    REG_RR12_LO_TIME_CONST  = 12,
    REG_RR13_HI_TIME_CONST  = 13,
    REG_RR14_WR7_OR_R10     = 14,
    REG_RR15_WR15_EXT_STAT  = 15,
};

/// MAME `bitswap<4>(src, 3, 0, 1, 2)` for the Status High vector layout
/// (z80scc.cpp:702 @ mame0289). Bit 3 stays put; bits 2,1,0 are reordered 0,1,2.
inline uint8_t bitswap4_3012(uint8_t v)
{
    return static_cast<uint8_t>(((v >> 3) & 1) << 3 | ((v >> 0) & 1) << 2 |
                                ((v >> 1) & 1) << 1 | ((v >> 2) & 1) << 0);
}

} // namespace

// ─────────────────────────────────────────────────────────────────────────
//  Construction / reset
// ─────────────────────────────────────────────────────────────────────────

Scc8530Device::Scc8530Device()
{
    // MAME `z80scc_channel::z80scc_channel` (z80scc.cpp:995 @ mame0289) zeroes every
    // register; the Channel member initialisers already did that. What is
    // left is the power-on reset the machine performs on top.
    reset();
}

void Scc8530Device::setPclk(uint32_t hz)
{
    pclk_ = hz ? hz : 1;
    updateSerial(CHAN_A);
    updateSerial(CHAN_B);
    updateBaudTimer(CHAN_A);
    updateBaudTimer(CHAN_B);
}

void Scc8530Device::setRtxc(int channel, uint32_t hz)
{
    ch_[channel & 1].rtxc = hz;
    updateSerial(channel & 1);
    updateBaudTimer(channel & 1);
}

/// MAME `z80scc_channel::device_reset` (z80scc.cpp:1125 @ mame0289). Channel reset:
/// the values the SCC user manual gives for a Channel Reset command, which
/// is also what a hardware reset applies before the device-level overrides.
void Scc8530Device::channelReset(int index)
{
    Channel& c = ch_[index];

    // "Reset RS232 emulation": receive/transmit shift registers.
    c.txHalfBits = 0;
    c.txAcc = 0;

    // empty fifos
    c.rxFifoWp = c.rxFifoRp = 0;
    c.txFifoWp = c.txFifoRp = 0;
    for (bool& e : c.rxEof) e = false;
    c.txFrame.clear();       // SDLC (datasheet, not MAME)
    c.rxPending.clear();     // SDLC (datasheet, not MAME)
    c.rxPendingCrc = false;

    c.wr0  = 0x00;
    c.wr1 &= 0x24;
    // [B] Zilog SCC/ESCC User Manual UM010902-0609 p. 35 (page image; the
    // 1992 manual's Table 2-7 p. 2-15 agrees): WR3 keeps D7-D1 and clears Rx
    // Enable; WR4 only forces D2; WR5 keeps D6, D5 and D0 (MAME's masks, which
    // POM2 had copied, are the inverses).
    c.wr3 &= 0xfe;
    c.wr4 |= 0x04;
    c.wr5 &= 0x61;
    // MAME sets WR7' = 0x20 for 85C30/ESCC only — not this part.
    wr9_ &= 0xdf;
    c.wr10 &= 0x60;
    c.wr11 &= 0xff;
    c.wr14 &= 0xc3;
    c.wr14 |= 0x20;
    c.wr15  = 0xf8;
    c.rr0  &= 0xfc;
    c.rr0  |= 0x44;
    c.rr1  &= 0x07;
    c.rr1  |= 0x06;            // required reset value
    c.rr1  |= RR1_ALL_SENT;    // "don't care" in the manual, drivers hang without it
    // No `rr3 = 0` here: RR3 lives in channel A only, and a channel B reset
    // zeroing ITS unused copy while leaving channel A's bits for channel B
    // standing was the pinned port's bug. `resetInterrupts(index)` clears
    // exactly this channel's three RR3 bits instead (master 1169, 1176).
    c.rr10 &= 0x40;

    // reset external lines
    setRts(index, c.rts = (c.wr5 & WR5_RTS) ? 0 : 1);
    setDtr(index, c.dtr = (c.wr14 & WR14_DTR_REQ_FUNC) ? 0 : ((c.wr5 & WR5_DTR) ? 0 : 1));

    // reset interrupts - for THIS channel, whichever it is. The pinned port
    // ran the device-wide wipe from channel A's reset only, so WR9 "Channel
    // A Reset" also dropped channel B's pending and in-service interrupts
    // and "Channel B Reset" dropped none of its own: /INT stayed asserted
    // for a channel that had just been reset. MAME master z80scc.cpp:1176 @ b84b1638.
    resetInterrupts(index);

    c.extIntLatch = 0;
    c.extIntStates = c.rr0;
    c.brgTimerRate = 0;   // MAME: m_baudtimer->adjust(attotime::never)
    c.brgAcc = 0;
}

/// MAME `z80scc_device::device_reset_after_children` (z80scc.cpp:502 @ mame0289).
/// device_t resets children first, so both channel resets run before these
/// hardware-only overrides land.
void Scc8530Device::reset()
{
    channelReset(CHAN_A);
    channelReset(CHAN_B);

    // Hardware reset: WR9 = 110000xx — clears D5-D2 (IACK, SH/SL, MIE, DLC)
    // and keeps NV/VIS (D1/D0). MAME's `&= 0x3c` keeps exactly the wrong half:
    // a WR9 $C9 (reset + MIE + VIS) lost VIS, and MIE survived a /RESET.
    wr9_ &= 0x03;
    wr9_ |= 0xc0;
    ch_[CHAN_A].wr10 = 0x00;
    ch_[CHAN_B].wr10 = 0x00;
    ch_[CHAN_A].wr11 = 0x08;
    ch_[CHAN_B].wr11 = 0x08;
    // WR14 after a HARDWARE reset — two primary readings (page images):
    // [B] Zilog SCC User's Manual (1992) Table 2-7 p. 2-15, and SCC/ESCC
    //     User Manual UM010902-0609 p. 35: XX110000 — D5 and D4 (Local
    //     Loopback) SET; a CHANNEL reset gives XX1000XX (D4 clear), so the
    //     two resets differ by design.
    // [B] AMD Am8530H/Am85C30 Technical Manual (1992) Table 7-3 p. 7-7 and
    //     Fig. 2-4 p. 2-13: ..100000 (D4 clear). That table also disagrees
    //     with its own Fig. 2-4 on RR1 (01000110 vs 00000110).
    // [D] MAME z80scc.cpp:513-516 @ mame0289 = Zilog. POM2 follows the
    //     designer's two revisions (until 2026-12-22 it followed AMD). With
    //     D4 set, RxD is ignored until a driver writes WR14, which every
    //     driver does. [F] Settled by: a real Z8530's receiver straight
    //     after /RESET, before any WR14 write.
    ch_[CHAN_A].wr14 &= 0xf0;
    ch_[CHAN_A].wr14 |= 0x30;
    ch_[CHAN_B].wr14 &= 0xf0;
    ch_[CHAN_B].wr14 |= 0x30;

    wr0PtrBits_ = 0;

    updateSerial(CHAN_A);
    updateSerial(CHAN_B);
}

// ─────────────────────────────────────────────────────────────────────────
//  Interrupts
// ─────────────────────────────────────────────────────────────────────────

/// MAME `z80scc_device::z80daisy_irq_state` (master z80scc.cpp:560-591 @ b84b1638).
// [B] Zilog SCC/ESCC User Manual UM010902-0609 p. 36: Rx A > Tx A >
// Ext/Status A > Rx B > Tx B > Ext/Status B. intState_ is indexed by the
// *_PRIO values (Ext 0, Tx 1, Rx 2; +3 for channel B), so walking it in index
// order served Ext/Status before Rx — MAME master's INT_PRIORITY is this order.
static constexpr int kSccPriority[6] = { 2, 1, 0, 5, 4, 3 };

int Scc8530Device::daisyIrqState() const
{
    int state = 0;
    for (int k : kSccPriority) {
        const uint8_t elem = intState_[k];
        // if we're servicing a request, don't indicate more interrupts
        if (elem & kDaisyIeo) { state |= kDaisyIeo; break; }
        state |= elem;
    }
    // The IP bits are set whatever MIE says (they can be polled in RR3), but
    // with MIE clear they do not request an interrupt: "This bit, when
    // reset, has the same effect as pulling the IEI pin Low". MAME master
    // z80scc.cpp:579-583 @ b84b1638.
    if (!(wr9_ & WR9_BIT_MIE))
        state &= ~kDaisyInt;
    // Last chance to keep the control of the interrupt line
    state |= (wr9_ & WR9_BIT_DLC) ? kDaisyIeo : 0;
    return state;
}

/// MAME `z80scc_device::check_interrupts` (z80scc.cpp:651 @ mame0289).
void Scc8530Device::checkInterrupts()
{
    bool state = (daisyIrqState() & kDaisyInt) != 0;
    if (outIntState_ != state) {
        outIntState_ = state;
        if (intCb_) intCb_(state);
    }
}

/// MAME master `z80scc_device::reset_interrupts(int index)`
/// (z80scc.cpp:671-684 @ b84b1638). A channel reset "resets all IPs and IUSs and
/// disables all interrupts in that channel" - that channel's three daisy
/// entries and its three RR3 bits, nothing of the other channel's.
void Scc8530Device::resetInterrupts(int index)
{
    const int base = (index == CHAN_A) ? 0 : 3;
    for (int i = 0; i < 3; i++)
        intState_[base + i] = 0;
    ch_[CHAN_A].rr3 &= static_cast<uint8_t>(~(0x07 << ((index == CHAN_A) ? 3 : 0)));
    checkInterrupts();
}

/// MAME `z80scc_device::modify_vector` (z80scc.cpp:679 @ mame0289).
uint8_t Scc8530Device::modifyVector(uint8_t vec, int index, uint8_t src) const
{
    src &= 3;
    src |= (index == CHAN_A ? 0x04 : 0x00);

    if (wr9_ & WR9_BIT_SHSL) {      // affect V4-V6
        src = bitswap4_3012(src);
        vec &= 0x8f;
        vec |= static_cast<uint8_t>(src << 4);
    } else {                        // affect V1-V3
        vec &= 0xf1;
        vec |= static_cast<uint8_t>(src << 1);
    }
    return vec;
}

/// MAME `z80scc_device::get_extint_priority` (z80scc.cpp:714 @ mame0289).
int Scc8530Device::extIntPriority(int type)
{
    switch (type) {
    case INT_RECEIVE:  return INT_RECEIVE_PRIO;
    case INT_EXTERNAL: return INT_EXTERNAL_PRIO;
    case INT_TRANSMIT: return INT_TRANSMIT_PRIO;
    case INT_SPECIAL:  return INT_SPECIAL_PRIO;
    default:           return -1;   // MAME logs "Bad interrupt source"
    }
}

/// MAME `z80scc_device::trigger_interrupt` (master z80scc.cpp:740-797 @ b84b1638).
void Scc8530Device::triggerInterrupt(int index, int type)
{
    uint8_t vector = ch_[CHAN_A].rr2;

    // The Master Interrupt Enable (MIE) bit, WR9 D3, gates the REQUEST, not
    // the IP bit: "Another way of polling SCC is to enable one of the
    // interrupt modes and then reset the MIE bit in WR9. The processor may
    // then poll the IP bits in RR3A". The pinned port returned here, so RR3
    // read zero in polled mode for ever. MIE is applied in daisyIrqState()
    // and intAck() instead. MAME master z80scc.cpp:750-754 @ b84b1638.

    int source = type;
    int prioLevel = extIntPriority(type);
    if (source < INT_TRANSMIT || source > INT_SPECIAL || prioLevel < 0 || prioLevel > 2)
        return;

    if (wr9_ & WR9_BIT_VIS)
        vector = modifyVector(vector, index, static_cast<uint8_t>(source));

    ch_[CHAN_B].rr2 = vector;

    // Interrupt source priority order: A Rx, A Tx, A Ext, B Rx, B Tx, B Ext
    int priority = prioLevel + (index == CHAN_A ? 0 : 3);

    intState_[priority] |= kDaisyInt;
    intSource_[priority] = source;

    // Prio levels are aligned with the bit order of RR3, so this works.
    ch_[CHAN_A].rr3 |= static_cast<uint8_t>(1 << (prioLevel + ((index == CHAN_A) ? 3 : 0)));

    checkInterrupts();
}

/// MAME `z80scc_device::update_extint` (z80scc.cpp:793 @ mame0289).
int Scc8530Device::updateExtInt(int index)
{
    int ret = 1;    // assume there are more external/status interrupts to serve
    const uint8_t rr0  = ch_[index].rr0;
    const uint8_t wr15 = ch_[index].wr15;
    const uint8_t lrr0 = ch_[index].extIntStates;

    if (((lrr0 & wr15 & 0xf8) ^ (rr0 & wr15 & 0xf8)) == 0) {
        // All serviced: reset the IP bit for external interrupts in both the
        // internal structure and RR3 (z80scc.cpp:806-811 @ mame0289).
        intState_[INT_EXTERNAL_PRIO + (index == CHAN_A ? 0 : 3)] = 0;
        ch_[CHAN_A].rr3 &= static_cast<uint8_t>(
            ~(1 << (INT_EXTERNAL_PRIO + ((index == CHAN_A) ? 3 : 0))));
        ret = 0;
    } else {
        // z80scc.cpp:819-826 @ b84b1638 — "Update latched value to match current
        // status". This branch was missing, and its absence is a LATCH THAT
        // NEVER RELEASES: extIntStates is what the next Reset Ext/Status
        // compares RR0 against, so leaving it at the pre-change value means
        // the difference the command was issued to acknowledge is still there
        // afterwards. The external/status IP bit then stays set for ever, the
        // condition re-asserts on every pass, and the Workstation Card ROM's
        // Ext/Status ISR at $EE13 — which loops "Reset Ext/Status, re-read
        // RR0, are we done?" — never leaves. One source moving (a DCD edge, a
        // break) was enough; two made it certain.
        ch_[index].extIntStates = rr0;
    }
    return ret;
}

/// MAME `z80scc_device::z80daisy_irq_ack` (z80scc.cpp:592 @ mame0289), reached
/// through `m1_r` (z80scc.cpp:823 @ mame0289).
int Scc8530Device::intAck()
{
    int ret = -1;   // "use the CPU's default vector"
    for (int k : kSccPriority) {
        uint8_t& elem = intState_[k];
        // "No IUS bit is set after the MIE bit is cleared to zero" - MAME
        // master z80scc.cpp:605-606 @ b84b1638.
        if ((elem & kDaisyInt) && (wr9_ & WR9_BIT_MIE)) {
            elem = kDaisyIeo;   // set IUS
            checkInterrupts();
            if (wr9_ & WR9_BIT_NV)
                break;          // autovector requested
            ret = ch_[CHAN_B].rr2;
            break;
        }
    }
    return ret;
}

// ─────────────────────────────────────────────────────────────────────────
//  Bus access
// ─────────────────────────────────────────────────────────────────────────

/// MAME `z80scc_device::ab_dc_r` (z80scc.cpp:946 @ mame0289).
uint8_t Scc8530Device::readAbDc(uint8_t offset)
{
    const int ab = (offset >> 1) & 1;
    const int dc = offset & 1;
    return dc ? dataRead(ab ? CHAN_A : CHAN_B) : controlRead(ab ? CHAN_A : CHAN_B);
}

/// MAME `z80scc_device::ab_dc_w` (z80scc.cpp:967 @ mame0289).
void Scc8530Device::writeAbDc(uint8_t offset, uint8_t data)
{
    const int ab = (offset >> 1) & 1;
    const int dc = offset & 1;
    if (dc) dataWrite(ab ? CHAN_A : CHAN_B, data);
    else    controlWrite(ab ? CHAN_A : CHAN_B, data);
}

/// MAME `z80scc_device::dc_ab_r` (z80scc.cpp:903 @ mame0289).
uint8_t Scc8530Device::readDcAb(uint8_t offset)
{
    const int ab = offset & 1;
    const int dc = (offset >> 1) & 1;
    return dc ? dataRead(ab ? CHAN_A : CHAN_B) : controlRead(ab ? CHAN_A : CHAN_B);
}

/// MAME `z80scc_device::dc_ab_w` (z80scc.cpp:923 @ mame0289).
void Scc8530Device::writeDcAb(uint8_t offset, uint8_t data)
{
    const int ab = offset & 1;
    const int dc = (offset >> 1) & 1;
    if (dc) dataWrite(ab ? CHAN_A : CHAN_B, data);
    else    controlWrite(ab ? CHAN_A : CHAN_B, data);
}

/// MAME `z80scc_channel::control_read` (z80scc.cpp:1716 @ mame0289).
uint8_t Scc8530Device::controlRead(int channel)
{
    const int index = channel & 1;
    int reg = wr0PtrBits_;
    const int regmask = (WR0_REGISTER_MASK | (wr0PtrBits_ & WR0_POINT_HIGH));

    wr0PtrBits_ = 0;
    reg &= regmask;

    if (reg != 0)
        ch_[index].wr0 &= static_cast<uint8_t>(~regmask);   // mask out register index

    return registerRead(index, static_cast<uint8_t>(reg));
}

/// MAME `z80scc_channel::control_write` (z80scc.cpp:2333 @ mame0289).
void Scc8530Device::controlWrite(int channel, uint8_t data)
{
    const int index = channel & 1;
    uint8_t reg = wr0PtrBits_;
    const uint8_t regmask =
        static_cast<uint8_t>(WR0_REGISTER_MASK | (wr0PtrBits_ & WR0_POINT_HIGH));

    wr0PtrBits_ = 0;    // "Point High" is only valid for one access
    reg &= regmask;

    if (reg != 0)
        ch_[index].wr0 &= static_cast<uint8_t>(~regmask);

    registerWrite(index, reg, data);
}

/// MAME `z80scc_channel::scc_register_read` (z80scc.cpp:1656 @ mame0289).
///
/// The variant fold: this is an NMOS part with no Status FIFO, so MAME's
/// first branch (`BIT(m_wr15, 2) == 0 || SET_NMOS`) is always taken and
/// the remap below is unconditional. That makes RR4-RR7, RR9 and RR11
/// unreachable — they are images of RR0/RR1/RR2/RR3, RR13 and RR15 — which
/// is why no handler exists for them here.
uint8_t Scc8530Device::registerRead(int index, uint8_t reg)
{
    Channel& c = ch_[index];

    if (reg > 3 && reg < 8) reg &= 0x03;
    else if (reg == 9)  reg = 13;
    else if (reg == 11) reg = 15;

    switch (reg) {
    case REG_RR0_STATUS:         return doRr0(index);
    case REG_RR1_SPEC_RCV_COND:  return rr1View(index);
    case REG_RR2_INTERRUPT_VECT: return doRr2(index);
    case REG_RR3_INTERUPPT_PEND: return doRr3(index);
    case REG_RR8_RECEIVE_DATA:   return dataRead(index);
    case REG_RR10_MISC_STATUS:   return c.rr10;   // MAME: "feature not implemented"
    case REG_RR12_LO_TIME_CONST: return c.wr12;
    case REG_RR13_HI_TIME_CONST: return c.wr13;
    case REG_RR14_WR7_OR_R10:    return c.rr10;   // NMOS: image of RR10
    case REG_RR15_WR15_EXT_STAT: return static_cast<uint8_t>(c.wr15 & 0xfa);
    default:                     return 0;
    }
}

/// MAME `z80scc_channel::do_sccreg_rr0` (z80scc.cpp:1433 @ mame0289).
uint8_t Scc8530Device::doRr0(int index) const
{
    const Channel& c = ch_[index];
    uint8_t rr0 = c.rr0;

    if (c.extIntLatch == 1) {
        // clear enabled bits, saving 2 unrelated bits, then set the
        // enabled ones from the latched states
        const uint8_t keep = static_cast<uint8_t>(~c.wr15) | WR15_WR7PRIME | WR15_STATUS_FIFO;
        rr0 = static_cast<uint8_t>((rr0 & keep) | (c.extIntStates & ~keep));
    }
    return rr0;
}

/// MAME `z80scc_channel::do_sccreg_rr2` (z80scc.cpp:1467 @ mame0289).
uint8_t Scc8530Device::doRr2(int index)
{
    // Assume the unmodified value in polled mode.
    ch_[index].rr2 = ch_[CHAN_A].wr2;

    // Channel B always returns the modified vector, VIS or not.
    if (index == CHAN_B) {
        // With nothing pending the status is still modified: V3-V1 = 011
        // ("If no interrupts are pending, the status is V3,V2,V1 -011",
        // [B] UM010902-0609 p. 180; MAME master modify_vector(..., CHAN_B, SPECIAL)).
        bool any = false;
        for (int i : kSccPriority) {
            if (intState_[i] & kDaisyInt) {
                ch_[index].rr2 = modifyVector(ch_[index].rr2,
                                              i < 3 ? CHAN_A : CHAN_B,
                                              static_cast<uint8_t>(intSource_[i] & 3));
                // MAME acks here only for ESCC/CMOS parts with WR9 IACK
                // set; the NMOS 8530 does not.
                any = true;
                break;
            }
        }
        if (!any)
            ch_[index].rr2 = modifyVector(ch_[index].rr2, CHAN_B, INT_SPECIAL);
    }
    return ch_[index].rr2;
}

/// [B] Zilog SCC/ESCC User Manual, Read Register 3: channel A exposes
/// both channels' pending bits. Channel B returns zero.
uint8_t Scc8530Device::doRr3(int index) const
{
    return (index == CHAN_A) ? static_cast<uint8_t>(ch_[CHAN_A].rr3 & 0x3f) : 0;
}

// ─────────────────────────────────────────────────────────────────────────
//  Write registers
// ─────────────────────────────────────────────────────────────────────────

/// MAME `z80scc_channel::scc_register_write` (z80scc.cpp:2287 @ mame0289).
void Scc8530Device::registerWrite(int index, uint8_t reg, uint8_t data)
{
    Channel& c = ch_[index];
    switch (reg) {
    case 0:  doWr0(index, data); break;
    case 1:  doWr1(index, data); checkInterrupts(); break;
    case 2:  doWr2(index, data); break;
    case 3:  doWr3(index, data); break;
    case 4:  doWr4(index, data); break;
    case 5:  doWr5(index, data); break;
    case 6:  // do_sccreg_wr6 — transmit sync / SDLC address
        c.syncPattern = static_cast<uint16_t>((c.syncPattern & 0xff00) | data);
        break;
    case 7:  // do_sccreg_wr7 — receive sync / SDLC flag. WR7' is 85C30/ESCC
             // only, so the NMOS part always lands in the sync-pattern leg.
        c.syncPattern = static_cast<uint16_t>((data << 8) | (c.syncPattern & 0xff));
        break;
    case 8:  dataWrite(index, data); break;
    case 9:  doWr9(index, data); break;
    case 10: c.wr10 = data; break;   // MAME: "not implemented" beyond latching
    case 11: c.wr11 = data; updateSerial(index); break;
    case 12: c.wr12 = data; updateSerial(index); break;
    case 13: c.wr13 = data; updateSerial(index); break;
    case 14: doWr14(index, data); break;
    case 15: doWr15(index, data); break;
    default: break;
    }
}

/// MAME `z80scc_channel::do_sccreg_wr0` (z80scc.cpp:1739 @ mame0289).
void Scc8530Device::doWr0(int index, uint8_t data)
{
    Channel& c = ch_[index];
    c.wr0 = data;

    wr0PtrBits_ = static_cast<uint8_t>(data & WR0_REGISTER_MASK);

    switch (data & WR0_COMMAND_MASK) {
    case WR0_POINT_HIGH:
        // Adds eight to the register pointer so WR8-WR15 can be reached.
        wr0PtrBits_ |= 8;
        break;

    case WR0_RESET_EXT_STATUS:
        // Release the latch if no other external/status source is active.
        c.extIntLatch = static_cast<uint8_t>(updateExtInt(index));
        if (c.extIntLatch == 0)
            checkInterrupts();
        break;

    case WR0_RESET_HIGHEST_IUS:
        for (int k : kSccPriority) {
            uint8_t& elem = intState_[k];
            if (elem & kDaisyIeo) {
                elem = 0;
                checkInterrupts();
                break;
            }
        }
        // re-assert the interrupt if the condition is still present
        checkReceiveInterrupt(index);
        break;

    case WR0_ERROR_RESET:
        // Reset the error state in the FIFO and unlock it: unlock == step
        // to the next slot.
        // SDLC (datasheet, not MAME): End Of Frame is a special receive
        // condition, so this is also what clears RR1 D7 and releases the
        // FIFO lock the frame's last byte took.
        // "Resets the error bits in RR1" — End Of Frame, CRC/framing,
        // overrun and parity (Zilog manual, WR0 Error Reset).
        {
            const uint8_t mode = c.wr1 & WR1_RX_INT_MODE_MASK;
            const bool held = (mode == WR1_RX_INT_FIRST || mode == WR1_RX_INT_PARITY) &&
                c.rxFifoWp != c.rxFifoRp &&
                (c.rxEof[c.rxFifoRp] ||
                 (c.rxError[c.rxFifoRp] & (RR1_CRC_FRAMING_ERROR | RR1_RX_OVERRUN_ERROR |
                     ((c.wr1 & WR1_PARITY_IS_SPEC_COND) ? RR1_PARITY_ERROR : 0))));
            c.rr1 &= static_cast<uint8_t>(~(RR1_END_OF_FRAME | RR1_RESIDUE_CODE_MASK |
                RR1_CRC_FRAMING_ERROR | RR1_RX_OVERRUN_ERROR | RR1_PARITY_ERROR));
            c.rr1 |= 0x06;      // the reset residue value (z80scc.cpp:1155 @ mame0289)
            // Only the HELD character is released (it was already read).
            // Stepping whenever the FIFO was non-empty threw away a good,
            // unread character in every mode that does not hold.
            if (held) {
                c.rxEof[c.rxFifoRp] = false;
                c.rxError[c.rxFifoRp] = 0;
                rxFifoRpStep(index);
            }
        }
        // Error Reset is what clears the Special Receive Condition's IP. The
        // locked byte's read never stepped the FIFO, so the IP outlived it:
        // after an SDLC frame (whose last byte is End Of Frame) /INT stayed
        // asserted with nothing left to read (bug hunt 2026-10-23). Cleared
        // when the FIFO is empty; re-raised for what is still waiting.
        if (c.rxFifoWp == c.rxFifoRp) {
            intState_[INT_RECEIVE_PRIO + (index == CHAN_A ? 0 : 3)] = 0;
            ch_[CHAN_A].rr3 &= static_cast<uint8_t>(
                ~(1 << (INT_RECEIVE_PRIO + ((index == CHAN_A) ? 3 : 0))));
            checkInterrupts();
        } else {
            checkReceiveInterrupt(index);
        }
        pumpRxPending(index);   // SDLC: a slot just freed
        break;

    case WR0_SEND_ABORT:
        // SDLC (datasheet, not MAME): flush the transmitter and send 8-13
        // '1' bits. The frame in flight is destroyed, not delivered.
        c.txFrame.clear();
        c.txHalfBits = 0;
        // ...and the TRANSMIT BUFFER is part of the transmitter. RR0 D2 is
        // the definition of "there is room in the transmit buffer", and the
        // abort left it CLEAR with the aborted frame's next byte still in
        // the one slot: `dataWrite` then discarded the byte the driver wrote
        // for the RETRANSMISSION (on a 1-slot FIFO its `full` test is
        // exactly !TBE) and loaded the stale one instead. A LocalTalk frame
        // resent after a collision therefore opened with a byte from the
        // frame that collided, and lost its own first byte. Emptying the
        // slot is what "flush the transmitter" means.
        c.txFifoRp = c.txFifoWp = 0;
        c.rr0 |= RR0_TX_BUFFER_EMPTY;
        c.rr0 |= RR0_TX_UNDERRUN;
        c.rr1 |= RR1_ALL_SENT;
        break;

    case WR0_NULL:
        break;

    case WR0_ENABLE_INT_NEXT_RX:
        c.rxFirst = 1;
        // ...and a character ALREADY WAITING must interrupt now. The Zilog
        // SCC/ESCC User Manual (1992), WR0 command descriptions, fetched and
        // quoted verbatim: "Enable Interrupt On Next Rx Character Command
        // (100). If the interrupt on First Received Character mode is
        // selected, this command is used to reactivate that mode after each
        // message is received. The next character to enter the Receive FIFO
        // causes a Receive interrupt. ALTERNATIVELY, THE FIRST PREVIOUSLY
        // STORED CHARACTER IN THE FIFO CAUSES A RECEIVE INTERRUPT."
        //
        // Only the first sentence was implemented, and MAME master has the
        // same gap (`case WR0_ENABLE_INT_NEXT_RX: m_rx_first = 1; break;`):
        // a datasheet-over-MAME call, like SDLC. It matters on the
        // Workstation Card: its ROM issues this right after re-enabling the
        // receiver (WR3 $DD then WR0 $20, $C3D8/$DF82) in mode 01, and at
        // 230.4 kbit/s (a byte = ~35 cycles of its 65C02) the next frame's
        // first byte is nearly always in the FIFO already. Without this only
        // the first frame interrupted — the likely cause of DEV.md § SCC /
        // CARDS-002's "the driver keeps enquiring". `checkReceiveInterrupt`
        // gates on RR0 D0 and clears `rxFirst` itself.
        checkReceiveInterrupt(index);
        break;

    case WR0_RESET_TX_INT:
        c.txIntDisarm = 1;
        intState_[INT_TRANSMIT_PRIO + (index == CHAN_A ? 0 : 3)] = 0;
        ch_[CHAN_A].rr3 &= static_cast<uint8_t>(
            ~(1 << (INT_TRANSMIT_PRIO + ((index == CHAN_A) ? 3 : 0))));
        checkInterrupts();
        break;

    default:
        break;
    }

    // The CRC initialisation codes in D7/D6 are all "not implemented" in
    // MAME (z80scc.cpp:1841-1856 @ mame0289). Only the last one has an effect POM2 can
    // carry at a byte seam, and it is the one that matters:
    //
    // SDLC (datasheet, not MAME) — "Reset Tx Underrun/EOM Latch". The driver
    // issues it right after loading the first byte of a frame, which arms
    // the underrun at the END of that frame to mean End Of Message. Without
    // it the transmitter would just idle and no frame would ever close.
    if ((data & 0xC0) == 0xC0) {
        c.rr0 &= static_cast<uint8_t>(~RR0_TX_UNDERRUN);
        if (sdlcMode(index) && c.txFrame.empty())
            c.rr1 &= static_cast<uint8_t>(~RR1_ALL_SENT);
    }

    wr0PtrBits_ &= static_cast<uint8_t>(~WR0_REGISTER_MASK);
    wr0PtrBits_ |= static_cast<uint8_t>(c.wr0 & WR0_REGISTER_MASK);
}

/// MAME `z80scc_channel::do_sccreg_wr1` (master z80scc.cpp:1877-1934 @ b84b1638).
void Scc8530Device::doWr1(int index, uint8_t data)
{
    Channel& c = ch_[index];
    // [D] MAME z80scc.cpp:1899-1900 @ master (commit `2071f9aa`, 2026-10-12,
    // "Interrupt on the first character once that mode is selected"):
    // entering "Rx Int on First Character or Special Condition" ARMS that
    // first character. The WR0 $20 command only RE-arms it after each
    // message — which is what the Zilog text quoted at `doWr0` says, and it
    // presupposes that selecting the mode arms it in the first place.
    // `docs/audits/parite-z80scc-2026-11-01.md`, constat 2. [B] Zilog 00-2057-03
    // § 4 (OCR): "first select the mode and wait for the receive character
    // available interrupt".
    if ((data & WR1_RX_INT_MODE_MASK) == WR1_RX_INT_FIRST &&
        (c.wr1 & WR1_RX_INT_MODE_MASK) != WR1_RX_INT_FIRST)
        c.rxFirst = 1;
    c.wr1 = data;
    checkDmaRequest(index);

    // A source only has its IP set while its IE is set: "If the
    // corresponding IE bit is not set, the IP for that source of interrupt
    // will never be set". Turning an enable OFF therefore withdraws a
    // pending request (the pinned port left it, /INT and all); the latched
    // external/status and receive conditions come back with the enable.
    // MAME master z80scc.cpp:1913-1932 @ b84b1638.
    const auto resetIp = [this, index](int prio) {
        intState_[prio + (index == CHAN_A ? 0 : 3)] &= static_cast<uint8_t>(~kDaisyInt);
        ch_[CHAN_A].rr3 &= static_cast<uint8_t>(
            ~(1 << (prio + ((index == CHAN_A) ? 3 : 0))));
    };
    if (!(data & WR1_EXT_INT_ENABLE))
        resetIp(INT_EXTERNAL_PRIO);
    else if (c.extIntLatch)
        triggerInterrupt(index, INT_EXTERNAL);
    if (!(data & WR1_TX_INT_ENABLE))
        resetIp(INT_TRANSMIT_PRIO);
    if ((data & WR1_RX_INT_MODE_MASK) == WR1_RX_INT_DISABLE)
        resetIp(INT_RECEIVE_PRIO);
    else
        checkReceiveInterrupt(index);

    checkInterrupts();
}

/// [B] Zilog SCC User Manual, WR2: both channels write one interrupt vector.
void Scc8530Device::doWr2(int /*index*/, uint8_t data)
{
    ch_[CHAN_A].wr2 = data;
    ch_[CHAN_A].rr2 = data;
    ch_[CHAN_B].rr2 = data;
    checkInterrupts();
}

/// MAME `z80scc_channel::do_sccreg_wr3` (z80scc.cpp:1925 @ mame0289).
void Scc8530Device::doWr3(int index, uint8_t data)
{
    Channel& c = ch_[index];
    c.wr3 = data;

    if ((c.wr3 & WR3_ENTER_HUNT_MODE) || ((c.wr3 & WR3_RX_ENABLE) == 0))
        c.rr0 |= RR0_SYNC_HUNT;

    updateSerial(index);
    // MAME also calls receive_register_reset() here; the byte-granular
    // receiver has no partial state to throw away.
    resumeTransmit(index);  // [D] z80scc.cpp:2016 @ `c80d0854`
}

/// MAME `z80scc_channel::do_sccreg_wr4` (z80scc.cpp:1945 @ mame0289).
void Scc8530Device::doWr4(int index, uint8_t data)
{
    Channel& c = ch_[index];
    if (data == c.wr4)
        return;     // MAME suppresses the Tx re-init on an identical write
    c.wr4 = data;
    updateSerial(index);
    // safe_transmit_register_reset() — MAME logs when the shifter is busy
    c.txHalfBits = 0;
}

/// [D] MAME `z80scc_channel::do_sccreg_wr5`, z80scc.cpp:2034-2061 @ master
/// (commit `17842be9`, 2026-10-12). **A change confined to RTS, DTR or Send
/// Break does NOT re-init the transmitter** — those three drive output pins
/// and nothing in the Zilog ties them to the shift register. The pinned
/// revision (`588eeb33`) reset it on every WR5 write, and POM2 ported that
/// faithfully: a driver that toggled RTS or DTR mid-character lost the
/// character, never saw TBE come back, and hung. The Workstation Card's own
/// ROM does exactly that (`$E200-$E238` toggles DTR by WR5 for flow control,
/// `$DD6D` rewrites RTS alone). Found by
/// `docs/audits/parite-z80scc-2026-11-01.md`, constat 1; pinned by
/// `scc8530_smoke`.
void Scc8530Device::doWr5(int index, uint8_t data)
{
    Channel& c = ch_[index];
    if (data == c.wr5)
        return;
    const uint8_t changed = static_cast<uint8_t>(data ^ c.wr5);
    c.wr5 = data;
    constexpr uint8_t kPinsOnly =
        static_cast<uint8_t>(WR5_RTS | WR5_DTR | WR5_SEND_BREAK);
    if (changed & static_cast<uint8_t>(~kPinsOnly)) {
        updateSerial(index);
        c.txHalfBits = 0;   // safe_transmit_register_reset()
    }
    updateRts(index);       // also updates DTR
    resumeTransmit(index);  // [D] z80scc.cpp:2067 @ `c80d0854`
    checkDmaRequest(index);
}

/// MAME `z80scc_channel::do_sccreg_wr9` (z80scc.cpp:2014 @ mame0289).
void Scc8530Device::doWr9(int /*index*/, uint8_t data)
{
    wr9_ = data;    // one WR9, written from either channel

    switch (data & WR9_CMD_MASK) {
    case WR9_CMD_NORESET:
        break;
    case WR9_CMD_CHNB_RESET:
        channelReset(CHAN_B);
        break;
    case WR9_CMD_CHNA_RESET:
        channelReset(CHAN_A);
        break;
    case WR9_CMD_HW_RESET:
        // "Identical to a hardware reset, except that the Shift Right /
        // Shift Left bit is not changed and the MIE, Status High/Status
        // Low and DLC bits take the programmed values." The Shift bits are
        // Z80X30-only, so only the second clause applies here.
        reset();
        wr9_ &= static_cast<uint8_t>(~(WR9_BIT_MIE | WR9_BIT_SHSL | WR9_BIT_DLC));
        wr9_ |= static_cast<uint8_t>(data & (WR9_BIT_MIE | WR9_BIT_SHSL | WR9_BIT_DLC));
        break;
    default:
        break;
    }

    // MIE gates the pending interrupts onto /INT, so a write that clears it
    // must drop the line (and one that sets it raise a pending request).
    // MAME master z80scc.cpp:2087-2089 @ b84b1638.
    checkInterrupts();
}

/// MAME `z80scc_channel::do_sccreg_wr14` (z80scc.cpp:2178 @ mame0289). The DPLL
/// commands in D7-D5 are all logged as "not implemented" by MAME; the BRG
/// enable in D0 is the half that has behaviour.
void Scc8530Device::doWr14(int index, uint8_t data)
{
    Channel& c = ch_[index];
    bool brgChange = false;

    if (!(c.wr14 & WR14_BRG_ENABLE) && (data & WR14_BRG_ENABLE)) {
        brgChange = true;
    } else if ((c.wr14 & WR14_BRG_ENABLE) && !(data & WR14_BRG_ENABLE)) {
        c.brgTimerRate = 0;     // stop the baud-rate generator
        c.brgAcc = 0;
    }

    c.wr14 = data;
    updateSerial(index);
    // [D] z80scc.cpp:2345-2347 @ `c80d0854`: WR14 carries Local Loopback and
    // Auto Echo, so it can itself unblock a transmitter held by Auto Enables.
    resumeTransmit(index);
    if (brgChange)
        updateBaudTimer(index);
}

/// MAME `z80scc_channel::do_sccreg_wr15` (z80scc.cpp:2266 @ mame0289).
void Scc8530Device::doWr15(int index, uint8_t data)
{
    Channel& c = ch_[index];
    const uint8_t old = c.wr15;
    c.wr15 = data;
    if ((old & WR15_ZEROCOUNT) != (c.wr15 & WR15_ZEROCOUNT))
        updateBaudTimer(index);
}

// ─────────────────────────────────────────────────────────────────────────
//  Data registers
// ─────────────────────────────────────────────────────────────────────────

/// MAME `z80scc_channel::data_read` (z80scc.cpp:2361 @ mame0289).
uint8_t Scc8530Device::dataRead(int channel)
{
    const int index = channel & 1;
    Channel& c = ch_[index];
    uint8_t data = 0;

    if (c.rxFifoWp != c.rxFifoRp) {
        data = c.rxData[c.rxFifoRp];

        // Overrun and Parity Error LATCH once their character is read, until
        // Error Reset (Zilog SCC/ESCC User Manual, RR1 D5/D4: "when that
        // character is read, the Error condition is latched until reset by
        // the Error Reset command"); CRC/Framing (D6) is per character. MAME
        // masks all three here, so the latch lasted one read — rr1View
        // already showed it latched, and the next data read wiped it.
        const uint8_t charError = c.rxError[c.rxFifoRp];
        c.rr1 = static_cast<uint8_t>(
            (c.rr1 & ~RR1_CRC_FRAMING_ERROR) | charError);

        // SDLC (datasheet, not MAME): the frame's last byte carries End Of
        // Frame and its residue code. It rides beside the slot because the
        // mask above — MAME's — would drop it.
        bool eof = false;
        if (c.rxEof[c.rxFifoRp]) {
            eof = true;
            c.rr1 |= RR1_END_OF_FRAME;
            // Whole bytes only at this seam, so the residue is the "no
            // residue, 8-bit character" code.
            c.rr1 &= static_cast<uint8_t>(~RR1_RESIDUE_CODE_MASK);
            c.rr1 |= 0x06;
        }

        // A special condition locks the FIFO to preserve the status; the
        // Error Reset command in WR0 is what unlocks it. End Of Frame is one
        // of them (SDLC, datasheet).
        const uint8_t mode = c.wr1 & WR1_RX_INT_MODE_MASK;
        // From the character's OWN status, not the latch: with the latch in
        // c.rr1 every clean character after an overrun would be special.
        const bool special = eof || (charError & (RR1_CRC_FRAMING_ERROR | RR1_RX_OVERRUN_ERROR |
                     ((c.wr1 & WR1_PARITY_IS_SPEC_COND) ? RR1_PARITY_ERROR : 0)));
        // The Special Receive Condition interrupts when WR1 enables receive
        // interrupts at all (every non-zero mode includes "or Special
        // Condition"; MAME master z80scc.cpp:2424-2428 @ b84b1638)...
        if (special && mode != WR1_RX_INT_DISABLE)
            triggerInterrupt(index, INT_SPECIAL);
        // ...but the FIFO is HELD only in "Rx Int on First Character" and
        // "Special Condition only" (01 / 11): "Data characters with special
        // receive conditions are not held in the Receive FIFO" in mode 10,
        // and mode 00 is polled (Zilog SCC/ESCC User Manual, WR1 D4-D3 and
        // Error Reset; MAME master `rx_holds_special_condition`). Locking in
        // every mode re-read the same byte for ever in a driver that, like
        // Zilog's own LocalTalk note AN0064, never issues Error Reset.
        if (special && (mode == WR1_RX_INT_FIRST || mode == WR1_RX_INT_PARITY)) {
            // held until Error Reset
        } else {
            rxFifoRpStep(index);

            if (c.rxFifoWp == c.rxFifoRp) {
                intState_[INT_RECEIVE_PRIO + (index == CHAN_A ? 0 : 3)] = 0;
                ch_[CHAN_A].rr3 &= static_cast<uint8_t>(
                    ~(1 << (INT_RECEIVE_PRIO + ((index == CHAN_A) ? 3 : 0))));
                checkInterrupts();
            }
        }
        checkDmaRequest(index);
        // SDLC (datasheet, not MAME): the reader just made room, so hand the
        // receiver the next byte of the frame still arriving. A no-op outside
        // SDLC, and a no-op while the special-condition lock above kept the
        // slot.
        pumpRxPending(index);
    }
    // else: MAME logs "Attempt to read out character from empty FIFO"
    return data;
}

/// MAME `z80scc_channel::data_write` (z80scc.cpp:2456 @ mame0289).
void Scc8530Device::dataWrite(int channel, uint8_t data)
{
    const int index = channel & 1;
    Channel& c = ch_[index];

    const bool full = !(c.rr0 & RR0_TX_BUFFER_EMPTY) &&
                      ((c.txFifoWp + 1 == c.txFifoRp) ||
                       ((c.txFifoWp + 1 == Channel::kTxFifoSz) && (c.txFifoRp == 0)));

    if (!full) {
        c.txData[c.txFifoWp++] = data;
        if (c.txFifoWp >= Channel::kTxFifoSz)
            c.txFifoWp = 0;

        // One FIFO slot on the NMOS part, so writing one byte fills it.
        c.rr0 &= static_cast<uint8_t>(~RR0_TX_BUFFER_EMPTY);
        c.txIntDisarm = 1;
        intState_[INT_TRANSMIT_PRIO + (index == CHAN_A ? 0 : 3)] = 0;
        ch_[CHAN_A].rr3 &= static_cast<uint8_t>(
            ~(1 << (INT_TRANSMIT_PRIO + ((index == CHAN_A) ? 3 : 0))));
        checkInterrupts();
    }

    checkDmaRequest(index);

    // A byte has just been loaded, so a preceding "Reset Tx Int Pending"
    // no longer applies.
    c.txIntDisarm = 0;

    // [D] z80scc.cpp:2623 @ `c80d0854`: `transmit_allowed()`, not WR5 D3
    // alone — under Auto Enables an inactive /CTS holds the byte in the
    // buffer until `resumeTransmit` picks it up.
    if (transmitAllowed(index)) {
        if (c.txHalfBits == 0) {    // is_transmit_register_empty()
            c.txShiftData = c.txData[c.txFifoRp];
            c.txHalfBits = frameHalfBits(index);
            txFifoRpStep(index);
            c.rr1 &= static_cast<uint8_t>(~RR1_ALL_SENT);
            c.rr0 |= RR0_TX_BUFFER_EMPTY;   // a slot is free again
        }
    }

    if (c.wr1 & WR1_TX_INT_ENABLE) {
        if (c.rr0 & RR0_TX_BUFFER_EMPTY)
            triggerInterrupt(index, INT_TRANSMIT);
    }
}

/// MAME `z80scc_channel::m_rx_fifo_rp_step` (z80scc.cpp:2422 @ mame0289).
void Scc8530Device::rxFifoRpStep(int index)
{
    Channel& c = ch_[index];
    c.rxFifoRp++;
    if (c.rxFifoRp >= Channel::kRxFifoSz)
        c.rxFifoRp = 0;
    if (c.rxFifoRp == c.rxFifoWp)
        c.rr0 &= static_cast<uint8_t>(~RR0_RX_CHAR_AVAILABLE);
}

/// MAME `z80scc_channel::m_tx_fifo_rp_step` (z80scc.cpp:2439 @ mame0289).
void Scc8530Device::txFifoRpStep(int index)
{
    Channel& c = ch_[index];
    c.txFifoRp++;
    if (c.txFifoRp >= Channel::kTxFifoSz)
        c.txFifoRp = 0;
}

/// MAME `z80scc_channel::receive_data` (z80scc.cpp:2559 @ mame0289).
void Scc8530Device::receiveData(int index, uint8_t data)
{
    Channel& c = ch_[index];

    if (c.rxFifoWp + 1 == c.rxFifoRp ||
        ((c.rxFifoWp + 1 == Channel::kRxFifoSz) && (c.rxFifoRp == 0))) {
        // Overrun: the new character overwrites the NEWEST entry, which then
        // carries the flag ("only the character that has been written over
        // is flagged", RR1 D5; MAME master `(wp ? wp : sz) - 1`). It was
        // written to the unused sentinel slot, which the next write cleared,
        // so an async overrun was never reported at all.
        const int newest = (c.rxFifoWp ? c.rxFifoWp : Channel::kRxFifoSz) - 1;
        c.rxError[newest] =
            static_cast<uint8_t>((c.rxError[newest] & ~RR1_CRC_FRAMING_ERROR) |
                                 RR1_RX_OVERRUN_ERROR);
        c.rxData[newest] = data;
    } else {
        // CRC/framing goes out with OVERRUN, and for the same reason: the
        // slot's error byte describes the character now IN it. MAME rewrites
        // framing/parity for every byte in rcv_complete; POM2's byte-level
        // seam does not, so `receiveFrame`'s `|= RR1_CRC_FRAMING_ERROR` on a
        // bad-FCS SDLC frame was a one-way latch — nothing else in the file
        // ever clears rxError[], Error Reset included. One corrupt LocalTalk
        // frame therefore made every kRxFifoSz'th clean byte after it report
        // a CRC error and re-lock the FIFO, for the rest of the session
        // (bug hunt #8).
        c.rxError[c.rxFifoWp] &= static_cast<uint8_t>(
            ~(RR1_RX_OVERRUN_ERROR | RR1_CRC_FRAMING_ERROR));
        c.rxData[c.rxFifoWp] = data;
        c.rxEof[c.rxFifoWp] = false;
        c.rxFifoWp++;
        if (c.rxFifoWp >= Channel::kRxFifoSz)
            c.rxFifoWp = 0;
    }

    c.rr0 |= RR0_RX_CHAR_AVAILABLE;
    checkDmaRequest(index);
    checkReceiveInterrupt(index);
}

/// MAME `z80scc_channel::rcv_callback` + `rcv_complete`
/// (z80scc.cpp:1285 / 1302 @ mame0289): the receiver only shifts while it is allowed to.
void Scc8530Device::receiveByte(int channel, uint8_t data)
{
    receiveByteFrom(channel & 1, data, /*loopback=*/false);
}

void Scc8530Device::receiveByteFrom(int index, uint8_t data, bool loopback)
{
    const Channel& c = ch_[index];
    // [D] MAME `write_rx`, z80scc.cpp:3013-3017 @ `ee22203c`: "Local loopback
    // selects the transmitter output as the receiver input. Changes on the
    // external RxD pin must not disturb that internal path." Auto Echo is the
    // exception — there the external line IS the source. [B] Zilog 00-2057-03
    // § 7.1.15 p. 7-17 (WR14 D4): TX data "routed back to the receiver, as
    // well as to the TxD pin"; § 6 p. 6-8: both bits set = Auto Echo.
    if (!loopback &&
        (c.wr14 & (WR14_AUTO_ECHO | WR14_LOCAL_LOOPBACK)) == WR14_LOCAL_LOOPBACK)
        return;
    if (!receiveAllowed(index))
        return;     // MAME logs "Received data bit but receiver is disabled"
    receiveData(index, data);
}

/// MAME `z80scc_channel::check_receive_interrupt` (z80scc.cpp:3031 @ mame0289).
void Scc8530Device::checkReceiveInterrupt(int index)
{
    Channel& c = ch_[index];
    if (!(c.rr0 & RR0_RX_CHAR_AVAILABLE))
        return;

    switch (c.wr1 & WR1_RX_INT_MODE_MASK) {
    case WR1_RX_INT_FIRST:
        if (c.rxFirst) {
            triggerInterrupt(index, INT_RECEIVE);
            c.rxFirst = 0;
        }
        break;
    case WR1_RX_INT_ALL:
        triggerInterrupt(index, INT_RECEIVE);
        break;
    default:
        break;
    }
}

/// MAME `z80scc_channel::check_dma_request` (z80scc.cpp:3008 @ mame0289).
void Scc8530Device::checkDmaRequest(int index)
{
    Channel& c = ch_[index];

    if (c.wr14 & WR14_DTR_REQ_FUNC)
        setDtr(index, (c.rr0 & RR0_TX_BUFFER_EMPTY) ? 0 : 1);

    if ((c.wr1 & WR1_WREQ_ENABLE) && (c.wr1 & WR1_WREQ_FUNCTION)) {
        if (!wreqCb_) return;
        if (c.wr1 & WR1_WREQ_ON_RX_TX)
            wreqCb_(index, (c.rr0 & RR0_RX_CHAR_AVAILABLE) ? false : true);
        else
            wreqCb_(index, ((c.rr0 & RR0_TX_BUFFER_EMPTY) && (c.wr5 & WR5_TX_ENABLE))
                               ? false : true);
    }
}

// ─────────────────────────────────────────────────────────────────────────
//  Modem-control pins
// ─────────────────────────────────────────────────────────────────────────

/// [D] MAME `z80scc_channel::receive_allowed`, z80scc.cpp:2710-2714
/// @ `c80d0854`. [B] Zilog 00-2057-03 § 7.1.4 p. 7-6 (WR3 D5, OCR): Auto
/// Enables makes DCD the RX enable, CTS the TX enable; "DCD is ignored in the
/// Local Loopback mode", "CTS ... in both Auto Echo and Local Loopback".
bool Scc8530Device::receiveAllowed(int index) const
{
    const Channel& c = ch_[index];
    return (c.wr3 & WR3_RX_ENABLE) &&
           (!(c.wr3 & WR3_AUTO_ENABLES) || (c.rr0 & RR0_DCD) ||
            (c.wr14 & WR14_LOCAL_LOOPBACK));
}

/// [D] MAME `z80scc_channel::transmit_allowed`, z80scc.cpp:2716-2720
/// @ `c80d0854`. [B] WR3 D5, as above.
bool Scc8530Device::transmitAllowed(int index) const
{
    const Channel& c = ch_[index];
    return (c.wr5 & WR5_TX_ENABLE) &&
           (!(c.wr3 & WR3_AUTO_ENABLES) || (c.rr0 & RR0_CTS) ||
            (c.wr14 & (WR14_LOCAL_LOOPBACK | WR14_AUTO_ECHO)));
}

/// [D] MAME `z80scc_channel::resume_transmit`, z80scc.cpp:2723-2728
/// @ `c80d0854`: start sending queued data once the transmitter is enabled
/// and idle. `txHalfBits == 0` is this port's `is_transmit_register_empty()`.
///
/// **It does NOT call `traComplete`, although upstream's calls
/// `tra_complete()`.** MAME splits the two halves — `tra_callback()` puts the
/// bits on the wire, `tra_complete()` only reloads the shift register — while
/// this byte-granular port folds both into `traComplete`, which *emits*
/// `txShiftData` before reloading. Calling it with an idle shifter would send
/// a stale byte. So the reload is done here directly, the same way
/// `dataWrite` does it.
void Scc8530Device::resumeTransmit(int index)
{
    Channel& c = ch_[index];
    if (!transmitAllowed(index) || (c.wr5 & WR5_SEND_BREAK) || c.txHalfBits != 0)
        return;
    if ((c.rr0 & RR0_TX_BUFFER_EMPTY) && c.txFifoRp == c.txFifoWp)
        return;     // nothing queued
    c.txShiftData = c.txData[c.txFifoRp];
    c.txHalfBits  = frameHalfBits(index);
    txFifoRpStep(index);
    c.rr1 &= static_cast<uint8_t>(~RR1_ALL_SENT);
    c.rr0 |= RR0_TX_BUFFER_EMPTY;   // a slot is free again
    checkDmaRequest(index);
    if ((c.wr1 & WR1_TX_INT_ENABLE) && c.txIntDisarm == 0)
        triggerInterrupt(index, INT_TRANSMIT);
}

/// MAME `z80scc_channel::cts_w` (z80scc.cpp:2597 @ mame0289).
void Scc8530Device::ctsW(int channel, bool state)
{
    const int index = channel & 1;
    Channel& c = ch_[index];

    if ((c.rr0 & RR0_CTS) != (state ? 0 : RR0_CTS)) {   // change detection
        if (state) c.rr0 &= static_cast<uint8_t>(~RR0_CTS);
        else       c.rr0 |= RR0_CTS;

        // [D] z80scc.cpp:2740-2744 @ `c80d0854`: in Auto Enables mode /CTS
        // GATES the transmitter instead of setting WR5 D3. A character
        // already in the shift register finishes; the next one is held back.
        resumeTransmit(index);

        if (c.extIntLatch == 0 && (c.wr1 & WR1_EXT_INT_ENABLE) && (c.wr15 & WR15_CTS)) {
            triggerInterrupt(index, INT_EXTERNAL);
            c.extIntLatch = 1;
            c.extIntStates = c.rr0;
        }
    }
}

/// MAME `z80scc_channel::dcd_w` (z80scc.cpp:2634 @ mame0289).
void Scc8530Device::dcdW(int channel, bool state)
{
    const int index = channel & 1;
    Channel& c = ch_[index];

    if ((c.rr0 & RR0_DCD) != (state ? 0 : RR0_DCD)) {
        // [D] z80scc.cpp:2770-2776 @ `c80d0854`: /DCD GATES the receiver in
        // Auto Enables mode instead of setting WR3 D0. Upstream also drops
        // the character being assembled; POM2 receives whole bytes
        // (`receiveByte` is the seam), so there is no partial character to
        // lose — the FIFO is kept either way, as upstream keeps it.
        if (state) c.rr0 &= static_cast<uint8_t>(~RR0_DCD);
        else       c.rr0 |= RR0_DCD;

        if (c.extIntLatch == 0 && (c.wr1 & WR1_EXT_INT_ENABLE) && (c.wr15 & WR15_DCD)) {
            c.extIntLatch = 1;
            c.extIntStates = c.rr0;
            triggerInterrupt(index, INT_EXTERNAL);
        }
    }
}

/// MAME `z80scc_channel::sync_w` (z80scc.cpp:2673 @ mame0289). With the crystal
/// oscillator selected in WR11 D7 the pin does not exist; MAME calls
/// `fatalerror` there, POM2 ignores the edge.
void Scc8530Device::syncW(int channel, bool state)
{
    const int index = channel & 1;
    Channel& c = ch_[index];

    if (c.wr11 & WR11_RCVCLK_TYPE)
        return;

    if ((c.rr0 & RR0_SYNC_HUNT) != (state ? 0 : RR0_SYNC_HUNT)) {
        if (state) c.rr0 &= static_cast<uint8_t>(~RR0_SYNC_HUNT);
        else       c.rr0 |= RR0_SYNC_HUNT;

        if (c.extIntLatch == 0 && (c.wr1 & WR1_EXT_INT_ENABLE) && (c.wr15 & WR15_SYNC)) {
            c.extIntLatch = 1;
            c.extIntStates = c.rr0;
            triggerInterrupt(index, INT_EXTERNAL);
        }
    }
}

/// MAME `z80scc_channel::set_rts` (z80scc.cpp:1345 @ mame0289).
void Scc8530Device::setRts(int index, int state)
{
    if (rtsCb_) rtsCb_(index, state != 0);
}

/// MAME `z80scc_channel::set_dtr` (z80scc.cpp:2960 @ mame0289).
void Scc8530Device::setDtr(int index, int state)
{
    ch_[index].dtr = state;
    if (dtrCb_) dtrCb_(index, state != 0);
}

/// MAME `z80scc_channel::update_rts` (z80scc.cpp:1351 @ mame0289).
void Scc8530Device::updateRts(int index)
{
    Channel& c = ch_[index];

    if (c.wr5 & WR5_RTS) {
        c.rts = 1;
        setRts(index, !c.rts);
    } else {
        c.rts = 0;
        if (!(c.wr3 & WR3_AUTO_ENABLES) || (c.rr1 & RR1_ALL_SENT))
            setRts(index, !c.rts);
    }

    if (!(c.wr14 & WR14_DTR_REQ_FUNC))
        setDtr(index, (c.wr5 & WR5_DTR) ? 0 : 1);
}

// ─────────────────────────────────────────────────────────────────────────
//  Clocks and framing
// ─────────────────────────────────────────────────────────────────────────

/// MAME `z80scc_channel::get_clock_mode` (z80scc.cpp:1319 @ mame0289).
int Scc8530Device::clockMode(int index) const
{
    switch (ch_[index].wr4 & WR4_CLOCK_RATE_MASK) {
    case WR4_CLOCK_RATE_X1:  return 1;
    case WR4_CLOCK_RATE_X16: return 16;
    case WR4_CLOCK_RATE_X32: return 32;
    case WR4_CLOCK_RATE_X64: return 64;
    default:                 return 1;
    }
}

/// [B] Zilog 00-2057-03 §7.1.4, Table 7-2: WR3 D7:D6 select 5, 7, 6, 8 bits.
int Scc8530Device::rxWordLength(int index) const
{
    static constexpr int kBits[4] = {5, 7, 6, 8};
    return kBits[(ch_[index].wr3 & WR3_RX_WORD_LENGTH_MASK) >> 6];
}

/// [B] Zilog SCC manual 00-2057-03 Tables 5-1 and 7-3. In async
/// five-or-less mode the CPU encodes the length in the byte to be sent.
int Scc8530Device::txWordLength(int index) const
{
    const Channel& c = ch_[index];
    static constexpr int kBits[4] = {5, 7, 6, 8};
    const int bits = kBits[(c.wr5 & WR5_TX_WORD_LENGTH_MASK) >> 5];
    if (bits != 5 || !(c.wr4 & WR4_STOP_BITS_MASK)) return bits;
    const uint8_t data = c.txShiftData;
    if ((data & 0xFE) == 0xF0) return 1;
    if ((data & 0xFC) == 0xE0) return 2;
    if ((data & 0xF8) == 0xC0) return 3;
    if ((data & 0xF0) == 0x80) return 4;
    return 5;  // 000DDDDD, also the fallback for undocumented encodings
}

/// The TRANSMIT frame in half-bit periods (1.5 stop bits is legal), sized
/// from WR5 per the manual — NOT from WR3 as MAME's `update_serial`
/// (z80scc.cpp:2853 @ mame0289) does for both directions (AMONT FAUX, DEV §
/// Z8530). Sync modes (WR4 D3-D2 = 00): no start, no stop bit, parity kept —
/// [B] Zilog 00-2057-03 § 2.3.2 p. 2-5 (OCR): "Start and stop bits are not
/// required in synchronous modes"; [D] MAME (update_serial @ mame0289) sends a
/// start bit in every mode. Pinned scc8530_smoke.
int Scc8530Device::frameHalfBits(int index) const
{
    const Channel& c = ch_[index];

    // SDLC (datasheet, not MAME): a character on an SDLC line is exactly its
    // data bits — no start bit, no stop bit, no parity. MAME's
    // `update_serial` always passes a start bit to diserial, which is
    // harmless there because MAME does not implement SDLC at all; here it
    // would make every byte 9/8 too long and put the transmit timing out by
    // 12 %, which a 230.4 kbit/s LocalTalk driver would notice.
    if (sdlcMode(index))
        return 2 * txWordLength(index);

    int halfBits = 2 * (txWordLength(index) + ((c.wr4 & WR4_PARITY_ENABLE) ? 1 : 0));

    switch (c.wr4 & WR4_STOP_BITS_MASK) {
    case WR4_STOP_BITS_1:   halfBits += 2 + 2; break;   // start + 1 stop
    case WR4_STOP_BITS_1_5: halfBits += 2 + 3; break;
    case WR4_STOP_BITS_2:   halfBits += 2 + 4; break;
    default:                break;  // sync modes: no start bit, no stop bit
    }
    return halfBits;
}

/// MAME `z80scc_channel::get_brg_rate` (z80scc.cpp:2782 @ mame0289).
unsigned Scc8530Device::brgRateOf(int index) const
{
    const Channel& c = ch_[index];
    const unsigned brgConst = 2u + static_cast<unsigned>((c.wr13 << 8) | c.wr12);
    const unsigned src = (c.wr14 & WR14_BRG_SOURCE) ? pclk_ : c.rtxc;
    const unsigned rate = src / (brgConst == 0 ? 1 : brgConst);
    return rate / (2u * static_cast<unsigned>(clockMode(index)));
}

/// MAME `z80scc_channel::get_rtxc_rate` (z80scc.cpp:2806 @ mame0289).
unsigned Scc8530Device::rtxcRateOf(int index) const
{
    return ch_[index].rtxc / static_cast<unsigned>(clockMode(index));
}

/// MAME `z80scc_channel::update_baudtimer` (z80scc.cpp:2815 @ mame0289). The timer
/// only runs when the BRG is enabled AND WR15's Zero Count interrupt is
/// armed; its period is the *undivided* BRG output.
void Scc8530Device::updateBaudTimer(int index)
{
    Channel& c = ch_[index];

    if (!(c.wr14 & WR14_BRG_ENABLE) || !(c.wr15 & WR15_ZEROCOUNT)) {
        c.brgTimerRate = 0;
        c.brgAcc = 0;
        return;
    }

    const unsigned brgConst = 2u + static_cast<unsigned>((c.wr13 << 8) | c.wr12);
    const unsigned src = (c.wr14 & WR14_BRG_SOURCE) ? pclk_ : c.rtxc;
    c.brgTimerRate = src / (brgConst == 0 ? 1 : brgConst);
}

/// MAME `z80scc_channel::update_serial` (z80scc.cpp:2851 @ mame0289).
void Scc8530Device::updateSerial(int index)
{
    Channel& c = ch_[index];

    c.brgRate = (c.wr14 & WR14_BRG_ENABLE) ? brgRateOf(index) : 0;

    switch (c.wr11 & WR11_RCVCLK_SRC_MASK) {
    case WR11_RCVCLK_SRC_RTXC: c.rcvRate = rtxcRateOf(index); break;
    case WR11_RCVCLK_SRC_BR:   c.rcvRate = c.brgRate;         break;
    default:                   c.rcvRate = 0;                 break;  // TRxC / DPLL
    }

    switch (c.wr11 & WR11_TRACLK_SRC_MASK) {
    case WR11_TRACLK_SRC_RTXC:
        c.traRate = rtxcRateOf(index);
        break;
    case WR11_TRACLK_SRC_BR:
        if (c.txHalfBits == 0) {
            c.traRate = c.brgRate;
        } else {
            // Delayed baud-rate change: the SCC applies it at the end of
            // the character in flight (z80scc.cpp:1220 @ mame0289).
            // [F] Applied even if WR11 has left the BRG by then, as in MAME; [B]
            // Zilog SCC User's Manual 1992 § 3.5 p. 3-12 (OCR) wants the clocks
            // final before the transmitter runs. Settled by: a Z8530 on a bench.
            c.delayedTxBrgChange = 1;
        }
        break;
    default:
        c.traRate = 0;
        break;
    }

    updateBaudTimer(index);
}

/// MAME `z80scc_channel::tra_complete` (z80scc.cpp:1217 @ mame0289): the shift
/// register has finished the character on the wire.
void Scc8530Device::traComplete(int index)
{
    Channel& c = ch_[index];

    if (c.delayedTxBrgChange == 1) {
        c.delayedTxBrgChange = 0;
        c.traRate = c.brgRate;
    }

    const bool sdlc = sdlcMode(index);
    // [B] Zilog § 7.1.6: "unused data bits are ignored" — async sends only txWordLength bits.
    const uint8_t sent = sdlc ? c.txShiftData : static_cast<uint8_t>(c.txShiftData & ((1u << txWordLength(index)) - 1u));

    if ((c.wr5 & WR5_TX_ENABLE) && !(c.wr5 & WR5_SEND_BREAK)) {
        // SDLC (datasheet, not MAME): in a framed mode the byte belongs to
        // the frame, not to the host — `frameCb_` delivers it when the frame
        // closes. In async the byte goes out as MAME sends it.
        if (sdlc) {
            if (c.txFrame.size() >= kMaxTxFrameBytes) {
                // SDLC (datasheet, not MAME): past any frame this seam can
                // deliver. Real silicon would keep streaming — it buffers
                // nothing — but POM2 must not grow a vector for as long as a
                // driver keeps feeding it, so the frame is ABORTED exactly the
                // way WR0's Send Abort aborts one: destroyed rather than
                // delivered, with the Tx Underrun/EOM latch set so the next
                // status read shows the transmitter is no longer inside a
                // frame. See kMaxTxFrameBytes for why 1024.
                c.txFrame.clear();
                c.rr0 |= RR0_TX_UNDERRUN;
            } else {
                c.txFrame.push_back(sent);
            }
        }
        else if (txCb_) txCb_(index, sent);

        if (c.wr14 & WR14_LOCAL_LOOPBACK)
            receiveByteFrom(index, sent, /*loopback=*/true);

        if ((c.rr0 & RR0_TX_BUFFER_EMPTY) == 0 || c.txFifoRp != c.txFifoWp) {
            // [D] z80scc.cpp:1244-1252 @ `c80d0854`: in Auto Enables mode
            // /CTS going inactive holds back the NEXT character. The test is
            // NESTED, not folded into the condition above: a held-back
            // transmitter has data pending, so it must not fall through to
            // the All Sent / SDLC-underrun branch below.
            if (transmitAllowed(index)) {
                c.txShiftData = c.txData[c.txFifoRp];
                c.txHalfBits = frameHalfBits(index);
                txFifoRpStep(index);
                c.rr0 |= RR0_TX_BUFFER_EMPTY;
            }
        } else {
            c.rr1 |= RR1_ALL_SENT;
            // SDLC (datasheet, not MAME): the transmitter has underrun. If
            // the Tx Underrun/EOM latch is still clear the driver armed it
            // for exactly this moment — that is End Of Message, so the CRC
            // goes out and the frame closes.
            if (sdlc && !(c.rr0 & RR0_TX_UNDERRUN)) {
                closeTxFrame(index);
                c.rr0 |= RR0_TX_UNDERRUN;
                if (c.extIntLatch == 0 && (c.wr1 & WR1_EXT_INT_ENABLE) &&
                    (c.wr15 & WR15_TX_EOM)) {
                    c.extIntLatch = 1;
                    c.extIntStates = c.rr0;
                    triggerInterrupt(index, INT_EXTERNAL);
                }
            }
            // With the RTS bit reset, /RTS goes high once the transmitter
            // has emptied.
            if (!c.rts)
                setRts(index, 1);
        }

        checkDmaRequest(index);

        if ((c.wr1 & WR1_TX_INT_ENABLE) && c.txIntDisarm == 0) {
            if (c.rr0 & RR0_TX_BUFFER_EMPTY)
                triggerInterrupt(index, INT_TRANSMIT);
        }
        c.txIntDisarm = 0;
    }
}

void Scc8530Device::tick(uint64_t pclkCycles)
{
    if (pclkCycles == 0) return;

    for (int index = 0; index < 2; ++index) {
        Channel& c = ch_[index];

        // Transmit shift register, clocked in half-bit periods so a 1.5
        // stop-bit frame lands on an exact boundary.
        if (c.txHalfBits > 0 && c.traRate > 0) {
            c.txAcc += pclkCycles * static_cast<uint64_t>(c.traRate) * 2u;
            while (c.txAcc >= pclk_ && c.txHalfBits > 0) {
                c.txAcc -= pclk_;
                if (--c.txHalfBits == 0)
                    traComplete(index);
            }
            if (c.txHalfBits == 0)
                c.txAcc = 0;
        }

        // MAME `TIMER_CALLBACK_MEMBER(z80scc_channel::brg_tick)`
        // (z80scc.cpp:1173 @ mame0289): WR15's Zero Count is implied by the timer
        // running at all.
        //
        // The BRG can be programmed faster than the caller's tick
        // granularity — a time constant of 0 makes it PCLK/2 — so the
        // elapsed periods are counted and the interrupt raised ONCE rather
        // than looped. The Zero Count interrupt is a level (an IP bit in
        // RR3), not a counter, so N raises and one raise are
        // indistinguishable to the guest, and the loop cannot run away.
        if (c.brgTimerRate > 0) {
            c.brgAcc += pclkCycles * static_cast<uint64_t>(c.brgTimerRate);
            if (c.brgAcc >= pclk_) {
                c.brgAcc %= pclk_;
                // WR15's Zero Count IE arms the timer; WR1 D0 is the
                // channel's External/Status master enable and gates the IP
                // like every other ext/status source. MAME master
                // `brg_tick` (z80scc.cpp:1183-1188 @ b84b1638).
                if (c.wr1 & WR1_EXT_INT_ENABLE)
                    triggerInterrupt(index, INT_EXTERNAL);
            }
        }
    }
}

// ─────────────────────────────────────────────────────────────────────────
//  SDLC (datasheet, not MAME) — Zilog SCC/ESCC user manual UM010902
// ─────────────────────────────────────────────────────────────────────────

/// WR4 D5-D4 = 10 with the stop-bit field zero: SDLC/HDLC.
bool Scc8530Device::sdlcMode(int channel) const
{
    const Channel& c = ch_[channel & 1];
    return (c.wr4 & WR4_STOP_BITS_MASK) == 0 &&
           (c.wr4 & WR4_SYNC_MODE_MASK) == 0x20;
}

std::size_t Scc8530Device::txFrameSize(int channel) const
{
    return ch_[channel & 1].txFrame.size();
}

/// The transmitter underran with the Tx Underrun/EOM latch clear, which in
/// SDLC is End Of Message: the CRC goes out and the closing flag follows.
/// At a byte seam the CRC is a guarantee rather than two bytes, so what the
/// host receives is the payload.
void Scc8530Device::closeTxFrame(int index)
{
    Channel& c = ch_[index];
    if (c.txFrame.empty()) return;
    if (frameCb_) frameCb_(index, c.txFrame);
    c.txFrame.clear();
}

void Scc8530Device::receiveFrame(int channel, const uint8_t* data,
                                 std::size_t len, bool crcError)
{
    const int index = channel & 1;
    Channel& c = ch_[index];

    if (!(c.wr3 & WR3_RX_ENABLE)) return;   // receiver off: no flag is seen
    if (!sdlcMode(index)) return;           // and no frames outside SDLC
    if (!data || len == 0) return;
    // Still handing the driver the previous frame: the receiver has not kept
    // up, and on the wire this frame would be missed entirely.
    if (!c.rxPending.empty()) return;

    // Address search (WR3 D2): in SDLC the receiver only opens for frames
    // addressed to WR6 or to the $FF broadcast, and stays in hunt otherwise.
    if ((c.wr3 & WR3_ADDRESS_SEARCH_MODE) &&
        data[0] != static_cast<uint8_t>(c.syncPattern & 0xFF) && data[0] != 0xFF)
        return;

    // The opening flag clears Sync/Hunt, and once cleared in SDLC it stays
    // cleared until the receiver is disabled or Enter Hunt is commanded.
    if (c.rr0 & RR0_SYNC_HUNT) {
        c.rr0 &= static_cast<uint8_t>(~RR0_SYNC_HUNT);
        if (c.extIntLatch == 0 && (c.wr1 & WR1_EXT_INT_ENABLE) &&
            (c.wr15 & WR15_SYNC)) {
            c.extIntLatch = 1;
            c.extIntStates = c.rr0;
            triggerInterrupt(index, INT_EXTERNAL);
        }
    }

    // The two FCS bytes go into the FIFO too, End Of Frame and the CRC
    // verdict on the SECOND ("care must be exercised so that the processor
    // does not attempt to use the CRC bytes that are transferred as data",
    // [B] Zilog UM010902-0609 pp. 123-124; Zilog's LocalTalk note AN0064 reads both and
    // backs its pointer up by two). Delivered without them, a driver doing
    // what the manual says lost two real bytes from every frame. CRC-CCITT
    // as the line sends it: reflected 0x8408, preset $FFFF, complemented,
    // low byte first.
    uint16_t crc = 0xFFFF;
    for (std::size_t i = 0; i < len; ++i) {
        crc ^= data[i];
        for (int b = 0; b < 8; ++b)
            crc = static_cast<uint16_t>((crc >> 1) ^ ((crc & 1) ? 0x8408 : 0));
    }
    crc = static_cast<uint16_t>(~crc);
    c.rxPending.assign(data, data + len);
    c.rxPending.push_back(static_cast<uint8_t>(crc & 0xFF));
    c.rxPending.push_back(static_cast<uint8_t>(crc >> 8));
    c.rxPendingCrc = crcError;
    pumpRxPending(index);
}

/// SDLC (datasheet, not MAME). The FIFO holds three characters (a 3 + 1
/// ring, MAME master z80scc.cpp:1060-1062 @ b84b1638, full at `wp + 1 == rp`) — while
/// an LLAP data frame is up to 603 bytes. Feeding the tail as the reader
/// drains is what the wire does; what this replaced shoved the whole frame
/// in at once and lost everything past the FIFO with no bit set anywhere to
/// say so.
void Scc8530Device::pumpRxPending(int index)
{
    Channel& c = ch_[index];
    while (!c.rxPending.empty()) {
        const int next = (c.rxFifoWp + 1 >= Channel::kRxFifoSz) ? 0 : c.rxFifoWp + 1;
        if (next == c.rxFifoRp) return;         // no room: wait for the reader
        const int slot = c.rxFifoWp;
        const uint8_t b = c.rxPending.front();
        c.rxPending.erase(c.rxPending.begin());
        receiveData(index, b);
        if (c.rxPending.empty()) {
            // The last byte carries End Of Frame and the FCS verdict with it.
            c.rxEof[slot] = true;
            if (c.rxPendingCrc)
                c.rxError[slot] |= RR1_CRC_FRAMING_ERROR;
            c.rxPendingCrc = false;
        }
    }
}

// ─────────────────────────────────────────────────────────────────────────
//  Inspection
// ─────────────────────────────────────────────────────────────────────────

uint8_t Scc8530Device::peekWr(int channel, int reg) const
{
    const Channel& c = ch_[channel & 1];
    switch (reg) {
    case 0:  return c.wr0;
    case 1:  return c.wr1;
    case 2:  return ch_[CHAN_A].wr2;
    case 3:  return c.wr3;
    case 4:  return c.wr4;
    case 5:  return c.wr5;
    case 6:  return static_cast<uint8_t>(c.syncPattern & 0xff);
    case 7:  return static_cast<uint8_t>(c.syncPattern >> 8);
    case 9:  return wr9_;
    case 10: return c.wr10;
    case 11: return c.wr11;
    case 12: return c.wr12;
    case 13: return c.wr13;
    case 14: return c.wr14;
    case 15: return c.wr15;
    default: return 0;
    }
}

uint8_t Scc8530Device::rr1View(int index) const
{
    const Channel& c = ch_[index & 1];
    if (c.rxFifoWp == c.rxFifoRp) return c.rr1;     // empty: what the last read left
    // Parity and overrun stay latched once their character has been read;
    // CRC/framing and End Of Frame describe the exit character.
    uint8_t v = static_cast<uint8_t>(c.rr1 &
        ~(RR1_CRC_FRAMING_ERROR | RR1_END_OF_FRAME));
    v |= static_cast<uint8_t>(c.rxError[c.rxFifoRp] &
        (RR1_CRC_FRAMING_ERROR | RR1_RX_OVERRUN_ERROR | RR1_PARITY_ERROR));
    if (c.rxEof[c.rxFifoRp]) {
        v |= RR1_END_OF_FRAME;
        v = static_cast<uint8_t>((v & ~RR1_RESIDUE_CODE_MASK) | 0x06);
    }
    return v;
}

uint8_t Scc8530Device::peekRr(int channel, int reg) const
{
    const Channel& c = ch_[channel & 1];
    switch (reg) {
    case 0:  return doRr0(channel & 1);
    case 1:  return rr1View(channel & 1);
    case 2:  return c.rr2;
    case 3:  return doRr3(channel & 1);
    case 10: return c.rr10;
    case 12: return c.wr12;
    case 13: return c.wr13;
    case 15: return static_cast<uint8_t>(c.wr15 & 0xfa);
    default: return 0;
    }
}

uint32_t Scc8530Device::txRate(int channel) const { return ch_[channel & 1].traRate; }
uint32_t Scc8530Device::rxRate(int channel) const { return ch_[channel & 1].rcvRate; }
bool Scc8530Device::txBusy(int channel) const { return ch_[channel & 1].txHalfBits > 0; }

int Scc8530Device::rxFifoCount(int channel) const
{
    const Channel& c = ch_[channel & 1];
    int n = c.rxFifoWp - c.rxFifoRp;
    if (n < 0) n += Channel::kRxFifoSz;
    return n;
}

// ─────────────────────────────────────────────────────────────────────────
//  Snapshot
// ─────────────────────────────────────────────────────────────────────────

namespace {
constexpr uint32_t kSnapMagic   = 0x53434331u;  // "SCC1"
// +3: the pending SDLC receive frame. +4: the receive ring grew from 3 to
// 4 slots (MAME master's 3 + 1). A v3 blob still restores: its 3-slot ring
// is re-laid into the 4-slot one in read order.
constexpr uint8_t  kSnapVersion = 4;
constexpr uint8_t  kSnapVersionV3 = 3;
} // namespace

void Scc8530Device::appendSnapshot(std::vector<uint8_t>& out) const
{
    byteio::putU32(out, kSnapMagic);
    byteio::putU8 (out, kSnapVersion);

    byteio::putU8 (out, wr9_);
    byteio::putU8 (out, wr0PtrBits_);
    byteio::putU8 (out, outIntState_ ? 1 : 0);
    for (uint8_t v : intState_)  byteio::putU8(out, v);
    for (int v : intSource_)     byteio::putU8(out, static_cast<uint8_t>(v));

    for (const Channel& c : ch_) {
        byteio::putU8(out, c.rr0);  byteio::putU8(out, c.rr1);
        byteio::putU8(out, c.rr2);  byteio::putU8(out, c.rr3);
        byteio::putU8(out, c.rr10);
        byteio::putU8(out, c.wr0);  byteio::putU8(out, c.wr1);
        byteio::putU8(out, c.wr2);  byteio::putU8(out, c.wr3);
        byteio::putU8(out, c.wr4);  byteio::putU8(out, c.wr5);
        byteio::putU8(out, c.wr10); byteio::putU8(out, c.wr11);
        byteio::putU8(out, c.wr12); byteio::putU8(out, c.wr13);
        byteio::putU8(out, c.wr14); byteio::putU8(out, c.wr15);

        for (uint8_t v : c.rxData)  byteio::putU8(out, v);
        for (uint8_t v : c.rxError) byteio::putU8(out, v);
        for (bool e : c.rxEof)      byteio::putU8(out, e ? 1 : 0);
        byteio::putU8(out, static_cast<uint8_t>(c.rxFifoRp));
        byteio::putU8(out, static_cast<uint8_t>(c.rxFifoWp));
        byteio::putU8(out, c.txData[0]);
        byteio::putU8(out, static_cast<uint8_t>(c.txFifoRp));
        byteio::putU8(out, static_cast<uint8_t>(c.txFifoWp));

        byteio::putU8(out, static_cast<uint8_t>(c.rxFirst));
        byteio::putU8(out, static_cast<uint8_t>(c.txIntDisarm));
        byteio::putU8(out, c.extIntLatch);
        byteio::putU8(out, c.extIntStates);
        byteio::putU8(out, static_cast<uint8_t>(c.dtr));
        byteio::putU8(out, static_cast<uint8_t>(c.rts));
        byteio::putU16(out, c.syncPattern);

        byteio::putU32(out, c.brgRate);
        byteio::putU32(out, c.delayedTxBrgChange);
        byteio::putU32(out, c.rcvRate);
        byteio::putU32(out, c.traRate);
        byteio::putU8 (out, c.txShiftData);
        byteio::putU16(out, static_cast<uint16_t>(c.txHalfBits));
        byteio::putU64(out, c.txAcc);
        byteio::putU32(out, c.brgTimerRate);
        byteio::putU64(out, c.brgAcc);
        byteio::putU16(out, static_cast<uint16_t>(c.txFrame.size()));
        for (uint8_t v : c.txFrame) byteio::putU8(out, v);
        // The v3 tail sits AFTER the variable-length transmit frame, so every
        // fixed offset above it stays where it was.
        byteio::putU8 (out, c.rxPendingCrc ? 1 : 0);
        byteio::putU16(out, static_cast<uint16_t>(c.rxPending.size()));
        for (uint8_t v : c.rxPending) byteio::putU8(out, v);
    }
}

bool Scc8530Device::restoreSnapshot(const uint8_t* data, std::size_t len)
{
    if (!data) return false;
    byteio::Reader r(data, len);
    if (!r.has(5)) return false;
    if (r.u32() != kSnapMagic) return false;
    const uint8_t version = r.u8();
    if (version != kSnapVersion && version != kSnapVersionV3) return false;
    // Receive ring slots in this blob: 4 since v4, 3 before.
    const int fifoSlots = (version >= kSnapVersion) ? Channel::kRxFifoSz : 3;

    // 3 device bytes + 6 int states + 6 int sources, then per channel:
    // 17 registers + 3 x fifoSlots rx bytes (data, error, EOF) + 2 rx
    // pointers + 3 tx + 6 flags + 2 sync
    // + 16 rate/accumulator bytes + 1 + 2 + 8 + 4 + 8.
    // The per-channel fixed part; each channel is then followed by a
    // 16-bit SDLC frame length and that many bytes, checked as they come.
    const std::size_t kPerChannel =
        17 + 3 * static_cast<std::size_t>(fifoSlots) +
        2 + 3 + 6 + 2 + 16 + 1 + 2 + 8 + 4 + 8 + 2;
    if (!r.has(3 + 6 + 6)) return false;

    // Decode into LOCALS and commit at the end. This function's contract —
    // and the one `WorkstationCard::loadSnapshotState` relies on — is
    // "false ⇒ nothing changed", but the device-wide header used to be
    // written straight into the members before the per-channel budget below
    // could refuse the blob: a blob whose channel-A SDLC frame ran off the
    // end left wr9_, the WR0 pointer bits and both interrupt vectors from
    // the FILE next to two channels from the LIVE session (bug hunt #13).
    // The channels themselves already decode in order, so they get a
    // scratch pair for the same reason.
    const uint8_t wr9v        = r.u8();
    const uint8_t wr0PtrBitsV = r.u8();
    const bool    intState    = r.u8() != 0;
    uint8_t intStateV[6]  = {0};
    int     intSourceV[6] = {0};
    for (uint8_t& v : intStateV)  v = r.u8();
    for (int& v : intSourceV)     v = r.u8();

    Channel chV[2] = { ch_[0], ch_[1] };
    for (Channel& c : chV) {
        // The budget is per channel and taken HERE, not once up front. Each
        // channel's fixed part is followed by a variable-length SDLC frame
        // that the up-front sum could not account for, so a blob whose
        // channel-A frame ran to the last byte left channel B reading its
        // whole 80-byte fixed part (and its 2 length bytes) off the end of
        // the buffer — byteio::Reader's u8/u16/u32/u64 are unchecked by
        // contract — before the frame-length check could refuse the blob
        // (bug hunt #8, ASan).
        if (!r.has(kPerChannel)) return false;
        c.rr0 = r.u8(); c.rr1 = r.u8(); c.rr2 = r.u8(); c.rr3 = r.u8();
        c.rr10 = r.u8();
        c.wr0 = r.u8(); c.wr1 = r.u8(); c.wr2 = r.u8(); c.wr3 = r.u8();
        c.wr4 = r.u8(); c.wr5 = r.u8(); c.wr10 = r.u8(); c.wr11 = r.u8();
        c.wr12 = r.u8(); c.wr13 = r.u8(); c.wr14 = r.u8(); c.wr15 = r.u8();

        uint8_t rxDataV[Channel::kRxFifoSz] = {};
        uint8_t rxErrorV[Channel::kRxFifoSz] = {};
        bool    rxEofV[Channel::kRxFifoSz] = {};
        for (int i = 0; i < fifoSlots; ++i) rxDataV[i]  = r.u8();
        for (int i = 0; i < fifoSlots; ++i) rxErrorV[i] = r.u8();
        for (int i = 0; i < fifoSlots; ++i) rxEofV[i]   = r.u8() != 0;
        const int rp = r.u8() % fifoSlots;
        const int wp = r.u8() % fifoSlots;
        if (fifoSlots == Channel::kRxFifoSz) {
            std::memcpy(c.rxData, rxDataV, sizeof c.rxData);
            std::memcpy(c.rxError, rxErrorV, sizeof c.rxError);
            for (int i = 0; i < Channel::kRxFifoSz; ++i) c.rxEof[i] = rxEofV[i];
            c.rxFifoRp = rp;
            c.rxFifoWp = wp;
        } else {
            // v3: re-lay the 3-slot ring from its read pointer, including
            // the slot the write pointer is parked on (it carries the
            // pending overrun flag), so the reader sees the same order.
            const int count = (wp - rp + fifoSlots) % fifoSlots;
            for (int i = 0; i <= count; ++i) {
                const int from = (rp + i) % fifoSlots;
                c.rxData[i]  = rxDataV[from];
                c.rxError[i] = rxErrorV[from];
                c.rxEof[i]   = rxEofV[from];
            }
            for (int i = count + 1; i < Channel::kRxFifoSz; ++i) {
                c.rxData[i] = 0; c.rxError[i] = 0; c.rxEof[i] = false;
            }
            c.rxFifoRp = 0;
            c.rxFifoWp = count;
        }
        c.txData[0] = r.u8();
        c.txFifoRp = r.u8() % Channel::kTxFifoSz;
        c.txFifoWp = r.u8() % Channel::kTxFifoSz;

        c.rxFirst      = r.u8();
        c.txIntDisarm  = r.u8();
        c.extIntLatch  = r.u8();
        c.extIntStates = r.u8();
        c.dtr = r.u8();
        c.rts = r.u8();
        c.syncPattern = r.u16();

        c.brgRate            = r.u32();
        c.delayedTxBrgChange = r.u32();
        c.rcvRate            = r.u32();
        c.traRate            = r.u32();
        c.txShiftData        = r.u8();
        c.txHalfBits         = r.u16();
        c.txAcc              = r.u64();
        c.brgTimerRate       = r.u32();
        c.brgAcc             = r.u64();
        const std::size_t frameLen = r.u16();
        if (!r.has(frameLen)) return false;
        // A snapshot is a file: a hand-edited length must not restore a frame
        // past the ceiling the transmit path enforces (kMaxTxFrameBytes).
        c.txFrame.assign(data + r.pos,
                         data + r.pos +
                             (frameLen < kMaxTxFrameBytes ? frameLen
                                                          : kMaxTxFrameBytes));
        r.pos += frameLen;

        if (!r.has(3)) return false;
        c.rxPendingCrc = r.u8() != 0;
        const std::size_t pendLen = r.u16();
        if (!r.has(pendLen)) return false;
        c.rxPending.assign(data + r.pos,
                           data + r.pos +
                               (pendLen < kMaxTxFrameBytes ? pendLen
                                                           : kMaxTxFrameBytes));
        r.pos += pendLen;
    }

    // Everything parsed — commit.
    wr9_        = wr9v;
    wr0PtrBits_ = wr0PtrBitsV;
    for (int i = 0; i < 6; ++i) { intState_[i] = intStateV[i]; intSource_[i] = intSourceV[i]; }
    ch_[0] = chV[0];
    ch_[1] = chV[1];

    // Republish the interrupt line: the owner's /IRQ has to agree with the
    // restored state, and it only ever hears about edges.
    outIntState_ = intState;
    if (intCb_) intCb_(outIntState_);
    return true;
}

} // namespace pom2
