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
// from, each with its own revision: mame0289, or a later commit it names.

#include "Scc8530Device.h"

#include "ByteIO.h"

#include <cstring>



namespace pom2 {

namespace {

// ─── Register bit definitions — [D] MAME z80scc.cpp:144-365 @ mame0289, same values ─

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

enum : uint8_t { WR10_ABORT_ON_UNDERRUN = 0x04 };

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

// [D] MAME z80scc.h:192-207 @ mame0289, indices. Only the names reachable on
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

/// [D] MAME `bitswap<4>(src, 3, 0, 1, 2)` for the Status High vector layout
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
    // [D] MAME `z80scc_channel::z80scc_channel` (z80scc.cpp:995 @ mame0289) zeroes every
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

/// [D] MAME `z80scc_channel::device_reset` (z80scc.cpp:1125 @ mame0289). Channel reset:
/// the values the SCC user manual gives for a Channel Reset command, which
/// is also what a hardware reset applies before the device-level overrides.
void Scc8530Device::channelReset(int index)
{
    Channel& c = ch_[index];

    // "Reset RS232 emulation": receive/transmit shift registers.
    c.txHalfBits = 0;
    c.txAcc = 0;
    // A baud-rate change waiting for the character that this reset drops: left
    // armed, it wrote a rate of 0 at the end of a later character, and the
    // one after that never left.
    c.delayedTxBrgChange = 0;

    // empty fifos
    c.rxFifoWp = c.rxFifoRp = 0;
    c.txFifoWp = c.txFifoRp = 0;
    for (bool& e : c.rxEof) e = false;
    c.txSendingCrc = false;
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
    c.rr1  |= RR1_ALL_SENT;    // [D] MAME z80scc.cpp:1156 @ mame0289: drivers hang without
    // No `rr3 = 0` here: RR3 lives in channel A only, and
    // `resetInterrupts(index)` clears this channel's three bits of it.
    c.rr10 &= 0x40;

    // reset external lines
    setRts(index, c.rts = (c.wr5 & WR5_RTS) ? 0 : 1);
    setDtr(index, c.dtr = (c.wr14 & WR14_DTR_REQ_FUNC) ? 0 : ((c.wr5 & WR5_DTR) ? 0 : 1));

    // Interrupts of THIS channel only. [D] MAME z80scc.cpp:1176 @ b84b1638.
    resetInterrupts(index);

    c.extIntLatch = 0;
    c.extIntStates = c.rr0;
    c.brgTimerRate = 0;   // MAME: m_baudtimer->adjust(attotime::never)
    c.brgAcc = 0;
}

/// [D] MAME `z80scc_device::device_reset_after_children` (z80scc.cpp:502 @ mame0289).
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
    // [D] MAME z80scc.cpp:513-516 @ mame0289 = Zilog; AMD's reading since
    //     `45b6864291`, not taken: POM2 follows the designer's two revisions.
    //     RxD is then ignored until a driver writes WR14. [F] Settled by: a
    //     real Z8530's receiver straight after /RESET.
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

/// [D] MAME `z80scc_device::z80daisy_irq_state` (z80scc.cpp:560-591 @ b84b1638).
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
    // MIE gates the request, not the IP bits: [B] Zilog 1992 p. 2-19 (page
    // image), "This bit, when reset, has the same effect as pulling the IEI
    // pin Low". [D] MAME z80scc.cpp:580-583 @ b84b1638.
    if (!(wr9_ & WR9_BIT_MIE))
        state &= ~kDaisyInt;
    // Last chance to keep the control of the interrupt line
    state |= (wr9_ & WR9_BIT_DLC) ? kDaisyIeo : 0;
    return state;
}

/// [D] MAME `z80scc_device::check_interrupts` (z80scc.cpp:651 @ mame0289).
void Scc8530Device::checkInterrupts()
{
    bool state = (daisyIrqState() & kDaisyInt) != 0;
    if (outIntState_ != state) {
        outIntState_ = state;
        if (intCb_) intCb_(state);
    }
}

/// [D] MAME `z80scc_device::reset_interrupts(int index)`, z80scc.cpp:671-684 @
/// b84b1638. [B] Zilog 1992 p. 5-13 (page image): a channel reset "resets all IPs
/// and IUSs and disables all interrupts in that channel" - that channel's three daisy
/// entries and its three RR3 bits, nothing of the other channel's.
void Scc8530Device::resetInterrupts(int index)
{
    const int base = (index == CHAN_A) ? 0 : 3;
    for (int i = 0; i < 3; i++)
        intState_[base + i] = 0;
    ch_[CHAN_A].rr3 &= static_cast<uint8_t>(~(0x07 << ((index == CHAN_A) ? 3 : 0)));
    checkInterrupts();
}

/// [D] MAME `z80scc_device::modify_vector` (z80scc.cpp:679 @ mame0289).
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

/// [D] MAME `z80scc_device::get_extint_priority` (z80scc.cpp:714 @ mame0289).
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

/// [D] MAME `z80scc_device::trigger_interrupt` (z80scc.cpp:740-797 @ b84b1638).
void Scc8530Device::triggerInterrupt(int index, int type)
{
    uint8_t vector = ch_[CHAN_A].rr2;

    // The Master Interrupt Enable (MIE) bit, WR9 D3, gates the REQUEST, not
    // the IP bit: [B] Zilog 1992 p. 2-22 (page image), "enable one of the
    // interrupt modes and then reset the MIE bit in WR9. The processor may
    // then poll the IP bits in RR3A". The pinned port returned here, so RR3
    // read zero in polled mode for ever. MIE is applied in daisyIrqState()
    // and intAck() instead. [D] MAME z80scc.cpp:750-754 @ b84b1638.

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

/// [D] MAME `z80scc_device::update_extint` (z80scc.cpp:793 @ mame0289).
int Scc8530Device::updateExtInt(int index)
{
    int ret = 1;    // assume there are more external/status interrupts to serve
    const uint8_t rr0  = ch_[index].rr0;
    const uint8_t wr15 = ch_[index].wr15;
    const uint8_t lrr0 = ch_[index].extIntStates;

    if (((lrr0 & wr15 & 0xf8) ^ (rr0 & wr15 & 0xf8)) == 0) {
        // All serviced: reset the IP bit for external interrupts in both the
        // internal structure and RR3 ([D] z80scc.cpp:806-811 @ mame0289).
        intState_[INT_EXTERNAL_PRIO + (index == CHAN_A ? 0 : 3)] = 0;
        ch_[CHAN_A].rr3 &= static_cast<uint8_t>(
            ~(1 << (INT_EXTERNAL_PRIO + ((index == CHAN_A) ? 3 : 0))));
        ret = 0;
    } else {
        // [D] MAME z80scc.cpp:819-826 @ b84b1638, "Update latched value to match
        // current status": the next Reset Ext/Status compares RR0 against it. [C]
        // 341-0358-A's ISR ($EE13) sends that command at $EE32 and $EE40.
        ch_[index].extIntStates = rr0;
    }
    return ret;
}

/// [D] MAME `z80scc_device::z80daisy_irq_ack` (z80scc.cpp:592 @ mame0289), reached
/// through `m1_r` (z80scc.cpp:823 @ mame0289). The vector is the datasheet's,
/// not MAME's (whatever RR2 last held): [B] Zilog 1992 p. 5-14 (WR9 D0): with
/// VIS set its variable field depends "on the highest priority IP that is
/// set"; p. 2-21: a source in service hides the lower ones (page images).
int Scc8530Device::intAck()
{
    int ret = -1;   // "use the CPU's default vector"
    for (int k : kSccPriority) {
        uint8_t& elem = intState_[k];
        if (elem & kDaisyIeo)
            break;      // in service: it and everything below it wait
        // [B] Zilog 1992 p. 5-13 (page image): "No IUS bit is set after the MIE bit
        // is cleared to zero". [D] MAME z80scc.cpp:605-606 @ b84b1638.
        if ((elem & kDaisyInt) && (wr9_ & WR9_BIT_MIE)) {
            elem = kDaisyIeo;   // set IUS
            checkInterrupts();
            if (wr9_ & WR9_BIT_NV)
                break;          // autovector requested
            ret = ch_[CHAN_A].wr2;
            if (wr9_ & WR9_BIT_VIS)
                ret = modifyVector(static_cast<uint8_t>(ret), k < 3 ? CHAN_A : CHAN_B,
                                   static_cast<uint8_t>(pendingSource(k)));
            break;
        }
    }
    return ret;
}

// ─────────────────────────────────────────────────────────────────────────
//  Bus access
// ─────────────────────────────────────────────────────────────────────────

/// [D] MAME `z80scc_device::ab_dc_r` (z80scc.cpp:946 @ mame0289).
uint8_t Scc8530Device::readAbDc(uint8_t offset)
{
    const int ab = (offset >> 1) & 1;
    const int dc = offset & 1;
    return dc ? dataRead(ab ? CHAN_A : CHAN_B) : controlRead(ab ? CHAN_A : CHAN_B);
}

/// [D] MAME `z80scc_device::ab_dc_w` (z80scc.cpp:967 @ mame0289).
void Scc8530Device::writeAbDc(uint8_t offset, uint8_t data)
{
    const int ab = (offset >> 1) & 1;
    const int dc = offset & 1;
    if (dc) dataWrite(ab ? CHAN_A : CHAN_B, data);
    else    controlWrite(ab ? CHAN_A : CHAN_B, data);
}

/// [D] MAME `z80scc_device::dc_ab_r` (z80scc.cpp:903 @ mame0289).
uint8_t Scc8530Device::readDcAb(uint8_t offset)
{
    const int ab = offset & 1;
    const int dc = (offset >> 1) & 1;
    return dc ? dataRead(ab ? CHAN_A : CHAN_B) : controlRead(ab ? CHAN_A : CHAN_B);
}

/// [D] MAME `z80scc_device::dc_ab_w` (z80scc.cpp:923 @ mame0289).
void Scc8530Device::writeDcAb(uint8_t offset, uint8_t data)
{
    const int ab = offset & 1;
    const int dc = (offset >> 1) & 1;
    if (dc) dataWrite(ab ? CHAN_A : CHAN_B, data);
    else    controlWrite(ab ? CHAN_A : CHAN_B, data);
}

/// [D] MAME `z80scc_channel::control_read` (z80scc.cpp:1716 @ mame0289).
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

/// [D] MAME `z80scc_channel::control_write` (z80scc.cpp:2333 @ mame0289).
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

/// [D] MAME `z80scc_channel::scc_register_read` (z80scc.cpp:1656 @ mame0289).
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

/// [D] MAME `z80scc_channel::do_sccreg_rr0` (z80scc.cpp:1433 @ mame0289).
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
    // D1: "not latched", 1 while the count is 0, 0 with its IE clear ([B] AMD 1992
    // § 3.8.3 p. 3-14, text layer): the last of the period's time constant + 2 counts.
    rr0 &= static_cast<uint8_t>(~RR0_ZC);
    if (c.brgTimerRate && (pclk_ - c.brgAcc) * (2u + unsigned((c.wr13 << 8) | c.wr12)) <= pclk_) rr0 |= RR0_ZC;
    return rr0;
}

/// [B] Zilog 1992 p. 5-23, 00-2057-03 p. 7-20
/// (page images), RR1 D5: "a Special Receive Condition vector is returned, caused
/// by the overrun characters and all subsequent characters received until the
/// Error Reset command is issued"; D4 the same when parity is special (WR1 D2).
/// 1992 § 2.4.7.4 p. 2-23 (page image): in mode 10 the vector alone tells the two
/// apart, BEFORE the character is read.
int Scc8530Device::pendingSource(int k) const
{
    const Channel& c = ch_[k < 3 ? CHAN_A : CHAN_B];
    if (k % 3 != INT_RECEIVE_PRIO || c.rxFifoWp == c.rxFifoRp ||
        (c.wr1 & WR1_RX_INT_MODE_MASK) != WR1_RX_INT_ALL)
        return intSource_[k] & 3;
    const uint8_t special = static_cast<uint8_t>(
        RR1_END_OF_FRAME | RR1_CRC_FRAMING_ERROR | RR1_RX_OVERRUN_ERROR |
        ((c.wr1 & WR1_PARITY_IS_SPEC_COND) ? RR1_PARITY_ERROR : 0));
    return (rr1View(k < 3 ? CHAN_A : CHAN_B) & special) ? INT_SPECIAL : INT_RECEIVE;
}

/// [D] MAME `z80scc_channel::do_sccreg_rr2` (z80scc.cpp:1467 @ mame0289).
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
                                              static_cast<uint8_t>(pendingSource(i)));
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

/// [D] MAME `z80scc_channel::scc_register_write` (z80scc.cpp:2287 @ mame0289).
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

/// [D] MAME `z80scc_channel::do_sccreg_wr0` (z80scc.cpp:1739 @ mame0289).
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
        // [B] Zilog 1992 p. 5-4 (page image): "resets the error bits in RR1" — End
        // Of Frame, CRC/framing, overrun and parity (p. 5-23, image) — and frees
        // the data held in the FIFO: unlock == step to the next slot.
        {
            const uint8_t mode = c.wr1 & WR1_RX_INT_MODE_MASK;
            const bool held = (mode == WR1_RX_INT_FIRST || mode == WR1_RX_INT_PARITY) &&
                c.rxFifoWp != c.rxFifoRp &&
                (c.rxEof[c.rxFifoRp] ||
                 (c.rxError[c.rxFifoRp] & (RR1_CRC_FRAMING_ERROR | RR1_RX_OVERRUN_ERROR |
                     ((c.wr1 & WR1_PARITY_IS_SPEC_COND) ? RR1_PARITY_ERROR : 0))));
            c.rr1 &= static_cast<uint8_t>(~(RR1_END_OF_FRAME | RR1_RESIDUE_CODE_MASK |
                RR1_CRC_FRAMING_ERROR | RR1_RX_OVERRUN_ERROR | RR1_PARITY_ERROR));
            c.rr1 |= 0x06;      // reset residue: [B] 1992 p. 5-23 (image), "set to 011"
            // Only the HELD character is released (it was already read).
            // Stepping whenever the FIFO was non-empty threw away a good,
            // unread character in every mode that does not hold.
            if (held) {
                c.rxEof[c.rxFifoRp] = false;
                c.rxError[c.rxFifoRp] = 0;
                rxFifoRpStep(index);
            }
        }
        // Error Reset is what clears the Special Receive Condition's IP: the
        // locked byte's read never stepped the FIFO, so /INT stayed asserted
        // after an SDLC frame with nothing left to read. Cleared when the
        // FIFO is empty; re-raised for what is still waiting.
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
        // SDLC (datasheet, not MAME): the frame in flight is destroyed.
        c.txFrame.clear();
        c.txHalfBits = 0;
        c.txSendingCrc = false;
        // ...and the TRANSMIT BUFFER with it ([B] 1992 p. 5-3, page image:
        // "always empties the transmit buffer").
        c.txFifoRp = c.txFifoWp = 0;
        c.rr0 |= RR0_TX_BUFFER_EMPTY;
        c.rr1 |= RR1_ALL_SENT;
        raiseTxUnderrun(index);
        break;

    case WR0_NULL:
        break;

    case WR0_ENABLE_INT_NEXT_RX:
        c.rxFirst = 1;
        // ...and a character ALREADY WAITING must interrupt now. [B] Zilog
        // 1992 p. 5-3, command 100: "The next character to enter the Receive
        // FIFO causes a Receive interrupt. Alternatively, the first previously
        // stored character in the FIFO causes a Receive interrupt." MAME has
        // the first sentence only. The Workstation Card's ROM ($DF80-$DF82)
        // finds the next frame's first byte in the FIFO already.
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

    // Of the codes in D7/D6 (all "not implemented" in MAME, z80scc.cpp:1841-1856 @
    // mame0289) only "Reset Tx Underrun/EOM Latch" shows at a byte seam: issued after a
    // frame's first byte, it makes the underrun at the END close the frame.
    // [B] Zilog 1992 p. 5-3, 00-2057-03 p. 7-2 (page images): "If the transmitter
    // is disabled, this command does not reset the latch." The interrupt p. 5-3 then
    // promises is not modelled: [B] 1992 p. 2-31 (page image), "this transition does
    // not cause an interrupt"; p. 5-21 (page image), "Only the 0-to-1 transition".
    if ((data & 0xC0) == 0xC0 && (c.wr5 & WR5_TX_ENABLE))
        c.rr0 &= static_cast<uint8_t>(~RR0_TX_UNDERRUN);

    wr0PtrBits_ &= static_cast<uint8_t>(~WR0_REGISTER_MASK);
    wr0PtrBits_ |= static_cast<uint8_t>(c.wr0 & WR0_REGISTER_MASK);
}

/// [D] MAME `z80scc_channel::do_sccreg_wr1` (z80scc.cpp:1877-1934 @ b84b1638).
void Scc8530Device::doWr1(int index, uint8_t data)
{
    Channel& c = ch_[index];
    // Entering "Rx Int on First Character or Special Condition" ARMS that first
    // character; WR0 $20 only RE-arms it. [B] Zilog 00-2057-03 § 4
    // (OCR): "first select the mode and wait for the receive character available
    // interrupt". [D] MAME z80scc.cpp:1899-1900 @ `2071f9aa` the same.
    if ((data & WR1_RX_INT_MODE_MASK) == WR1_RX_INT_FIRST &&
        (c.wr1 & WR1_RX_INT_MODE_MASK) != WR1_RX_INT_FIRST)
        c.rxFirst = 1;
    c.wr1 = data;
    checkDmaRequest(index);

    // A source only has its IP set while its IE is set: [B] Zilog 00-2057-03
    // p. 4-2 (page image), "If the corresponding IE bit is not set, the IP for
    // that source of interrupt will never be set". Turning an enable OFF therefore withdraws a
    // pending request (the pinned port left it, /INT and all); the latched
    // external/status and receive conditions come back with the enable.
    // [D] MAME z80scc.cpp:1913-1932 @ b84b1638.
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

/// [D] MAME `z80scc_channel::do_sccreg_wr3` (z80scc.cpp:1925 @ mame0289).
void Scc8530Device::doWr3(int index, uint8_t data)
{
    Channel& c = ch_[index];
    c.wr3 = data;

    // [B] AMD 1992 § 3.8.1 p. 3-13 (page image): Sync/Hunt interrupts on both edges.
    if (((c.wr3 & WR3_ENTER_HUNT_MODE) || !(c.wr3 & WR3_RX_ENABLE)) && !(c.rr0 & RR0_SYNC_HUNT)) {
        c.rr0 |= RR0_SYNC_HUNT;
        raiseExtStatus(index, WR15_SYNC);
    }

    updateSerial(index);
    // No receive_register_reset() (MAME): a byte-granular receiver has no partial state.
    resumeTransmit(index);  // [B] transmitAllowed; [D] z80scc.cpp:2016 @ `c80d0854`
}

/// [D] MAME `z80scc_channel::do_sccreg_wr4` (z80scc.cpp:1945 @ mame0289), without
/// its safe_transmit_register_reset(): the character in the shifter is sent
/// out (doWr5). Dropping it also stranded the byte waiting behind it.
void Scc8530Device::doWr4(int index, uint8_t data)
{
    Channel& c = ch_[index];
    if (data == c.wr4)
        return;     // MAME suppresses the Tx re-init on an identical write
    const bool wasSdlc = sdlcMode(index);
    c.wr4 = data;
    if (sdlcMode(index) != wasSdlc) c.txFrame.clear();  // no frame crosses a mode change
    updateSerial(index);
}

/// **No WR5 write re-inits the transmitter: the character in the shifter is
/// completed.** [B] Zilog SCC User's Manual 1992 p. 5-10 (page image), Send
/// Break and Tx Enable; p. 4-21 (text). MAME still resets it when Tx Enable or
/// the length changes ([D] z80scc.cpp:2034-2061 @ `17842be9`). The Workstation
/// Card's ROM toggles DTR and RTS in mid-character (`$E200-$E238`, `$DD6D`). Tx
/// Enable falling stops the NEXT load, sets RR0 D6 (p. 5-21) and, in SDLC, ends
/// the frame undelivered, even inside its CRC. Pinned by `scc8530_smoke`.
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
        if ((changed & WR5_TX_ENABLE) && !(data & WR5_TX_ENABLE)) {
            c.txFrame.clear();
            raiseTxUnderrun(index);
        }
    }
    updateRts(index);       // also updates DTR
    resumeTransmit(index);  // [B] transmitAllowed; [D] z80scc.cpp:2067 @ `c80d0854`
    checkDmaRequest(index);
}

/// [D] MAME `z80scc_channel::do_sccreg_wr9` (z80scc.cpp:2014 @ mame0289).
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
        // [B] Zilog 1992 p. 5-13 (page image): "identical to those of a hardware
        // reset, except that the Shift Right/Shift Left bit is not changed and
        // the MIE, Status High/Status Low and DLC bits take the programmed
        // values". The Shift bits are Z80X30-only: only the second clause applies.
        reset();
        wr9_ &= static_cast<uint8_t>(~(WR9_BIT_MIE | WR9_BIT_SHSL | WR9_BIT_DLC));
        wr9_ |= static_cast<uint8_t>(data & (WR9_BIT_MIE | WR9_BIT_SHSL | WR9_BIT_DLC));
        break;
    default:
        break;
    }

    // MIE gates the pending interrupts onto /INT, so a write that clears it
    // must drop the line (and one that sets it raise a pending request).
    // [D] MAME z80scc.cpp:2087-2089 @ b84b1638.
    checkInterrupts();
}

/// [D] MAME `z80scc_channel::do_sccreg_wr14` (z80scc.cpp:2178 @ mame0289). The DPLL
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
    // [B] transmitAllowed, [D] z80scc.cpp:2345-2347 @ `c80d0854`: Local Loopback or
    // Auto Echo can itself unblock a transmitter held by Auto Enables.
    resumeTransmit(index);
    if (brgChange)
        updateBaudTimer(index);
}

/// [D] MAME `z80scc_channel::do_sccreg_wr15` (z80scc.cpp:2266 @ mame0289).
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

/// [D] MAME `z80scc_channel::data_read` (z80scc.cpp:2361 @ mame0289).
uint8_t Scc8530Device::dataRead(int channel)
{
    const int index = channel & 1;
    Channel& c = ch_[index];
    // Empty: "the last character in the buffer", [B] Zilog 1992 p. 8-3 (image; DEV § SCC).
    uint8_t data = c.rxData[(c.rxFifoRp ? c.rxFifoRp : Channel::kRxFifoSz) - 1];
    if (c.rxFifoWp != c.rxFifoRp) {
        data = c.rxData[c.rxFifoRp];

        // Overrun and Parity Error LATCH once their character is read, until
        // Error Reset; CRC/Framing is per character ([B] Zilog 1992 § 5,
        // RR1 D6-D4, text layer). MAME masks all three here.
        const uint8_t charError = c.rxError[c.rxFifoRp];
        c.rr1 = static_cast<uint8_t>(
            (c.rr1 & ~RR1_CRC_FRAMING_ERROR) | charError);

        // SDLC (datasheet, not MAME): the frame's last byte carries End Of Frame and
        // the code of "no residue" at 8 bits, 011: [B] 1992 Table 5-12 p. 5-24 (image).
        bool eof = false;
        if (c.rxEof[c.rxFifoRp]) {
            eof = true;
            c.rr1 |= RR1_END_OF_FRAME;
            c.rr1 &= static_cast<uint8_t>(~RR1_RESIDUE_CODE_MASK);
            c.rr1 |= 0x06;
        }

        const uint8_t mode = c.wr1 & WR1_RX_INT_MODE_MASK;
        // The FIFO lock goes by the character's OWN status. The latched
        // overrun or parity makes the VECTOR special (pendingSource).
        const bool special = eof || (charError & (RR1_CRC_FRAMING_ERROR | RR1_RX_OVERRUN_ERROR |
                     ((c.wr1 & WR1_PARITY_IS_SPEC_COND) ? RR1_PARITY_ERROR : 0)));
        // The Special Receive Condition interrupts when WR1 enables receive
        // interrupts at all: every non-zero mode has it, [B] Zilog 1992 Fig. 2-14
        // p. 2-22 (page image); [D] MAME z80scc.cpp:2424-2428 @ b84b1638...
        if (special && mode != WR1_RX_INT_DISABLE)
            triggerInterrupt(index, INT_SPECIAL);
        // ...but the FIFO is HELD only in modes 01 and 11, until Error Reset:
        // [B] Zilog 1992 §§ 2.4.7.3-2.4.7.5 p. 2-23 (page image), in mode 10
        // "a special receive condition does not lock the receive data FIFO".
        // Zilog's note AN0064 never issues Error Reset. [B] AMD 1992 § 4.7.3 p. 4-26 (image): the same.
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

/// [D] MAME `z80scc_channel::data_write` (z80scc.cpp:2456 @ mame0289).
void Scc8530Device::dataWrite(int channel, uint8_t data)
{
    const int index = channel & 1;
    Channel& c = ch_[index];

    // [B] Zilog 1992 § 2.4.8.3 p. 2-27 (page image): data written during the CRC
    // wins, "the CRC byte(s) are replaced with a Flag or Sync pattern, followed
    // by the data written". That frame, which a receiver rejects, is dropped
    // here; the flag takes no time.
    if (c.txSendingCrc) {
        c.txSendingCrc = false;
        c.txFrame.clear();
        c.txAcc = c.txHalfBits = 0;
        c.rr0 |= RR0_TX_BUFFER_EMPTY;
    }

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

    c.txIntDisarm = 0;      // a byte is loaded: "Reset Tx Int Pending" is over

    // [B] transmitAllowed, [D] z80scc.cpp:2623 @ `c80d0854`: not WR5 D3 alone; an
    // inactive /CTS holds the byte in the buffer until `resumeTransmit`.
    if (transmitAllowed(index)) {
        if (c.txHalfBits == 0) {    // is_transmit_register_empty()
            loadShifter(index);
            c.rr1 &= static_cast<uint8_t>(~RR1_ALL_SENT);
            c.rr0 |= RR0_TX_BUFFER_EMPTY;   // a slot is free again
        }
    }

    if (c.wr1 & WR1_TX_INT_ENABLE) {
        if (c.rr0 & RR0_TX_BUFFER_EMPTY)
            triggerInterrupt(index, INT_TRANSMIT);
    }
}

/// [D] MAME `z80scc_channel::m_rx_fifo_rp_step` (z80scc.cpp:2422 @ mame0289).
void Scc8530Device::rxFifoRpStep(int index)
{
    Channel& c = ch_[index];
    c.rxFifoRp++;
    if (c.rxFifoRp >= Channel::kRxFifoSz)
        c.rxFifoRp = 0;
    if (c.rxFifoRp == c.rxFifoWp)
        c.rr0 &= static_cast<uint8_t>(~RR0_RX_CHAR_AVAILABLE);
}

/// The waiting byte moves to the shifter at the length in force NOW: a WR5
/// length change in mid-character acts on the next one. [B] Zilog § 7.1.6:
/// "unused data bits are ignored" — only txWordLength bits are sent.
void Scc8530Device::loadShifter(int index)
{
    Channel& c = ch_[index];
    c.txShiftData = c.txData[c.txFifoRp];
    c.txHalfBits = frameHalfBits(index);
    c.txShiftData &= static_cast<uint8_t>((1u << txWordLength(index)) - 1u);
    txFifoRpStep(index);
}

/// [D] MAME `z80scc_channel::m_tx_fifo_rp_step` (z80scc.cpp:2439 @ mame0289).
void Scc8530Device::txFifoRpStep(int index)
{
    Channel& c = ch_[index];
    c.txFifoRp++;
    if (c.txFifoRp >= Channel::kTxFifoSz)
        c.txFifoRp = 0;
}

/// [D] MAME `z80scc_channel::receive_data` (z80scc.cpp:2559 @ mame0289).
void Scc8530Device::receiveData(int index, uint8_t data)
{
    Channel& c = ch_[index];

    // [B] Zilog 1992 p. 5-7, 00-2057-03 p. 7-5 (page images): "Unused bits in
    // the Received Data Register (RR8) are set to 1 in asynchronous modes";
    // p. 5-9: under 8 bits the parity bit comes with the character.
    if (c.wr4 & WR4_STOP_BITS_MASK) {
        const int used = rxWordLength(index) + ((c.wr4 & WR4_PARITY_ENABLE) ? 1 : 0);
        data |= static_cast<uint8_t>(0xFFu << used);
    }

    if (c.rxFifoWp + 1 == c.rxFifoRp ||
        ((c.rxFifoWp + 1 == Channel::kRxFifoSz) && (c.rxFifoRp == 0))) {
        // Overrun: the FOURTH unread character ([B] Zilog 00-2057-03 p. 2-2, DEV
        // § SCC) overwrites the NEWEST entry, which then carries the flag ([B] Zilog 1992 p. 5-23, page
        // image, RR1 D5: "Only the character that has been written over is flagged").
        const int newest = (c.rxFifoWp ? c.rxFifoWp : Channel::kRxFifoSz) - 1;
        c.rxError[newest] =
            static_cast<uint8_t>((c.rxError[newest] & ~RR1_CRC_FRAMING_ERROR) |
                                 RR1_RX_OVERRUN_ERROR);
        c.rxData[newest] = data;
    } else {
        // The slot's error byte describes the character now IN it: nothing
        // else clears what a bad-FCS frame left there (`pumpRxPending`), and
        // every kRxFifoSz'th clean byte would report it again.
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

/// [D] MAME `z80scc_channel::rcv_callback` + `rcv_complete`
/// (z80scc.cpp:1285 / 1302 @ mame0289): the receiver only shifts while it is allowed to.
void Scc8530Device::receiveByte(int channel, uint8_t data)
{
    receiveByteFrom(channel & 1, data, /*loopback=*/false);
}

void Scc8530Device::receiveByteFrom(int index, uint8_t data, bool loopback)
{
    const Channel& c = ch_[index];
    // [D] MAME `write_rx`, z80scc.cpp:3013-3017 @ `ee22203c`: in Local Loopback
    // the external RxD pin must not disturb the internal path. In Auto Echo the
    // external line IS the source, and the only one.
    // [B] Zilog 00-2057-03 § 7.1.15 p. 7-17 (WR14 D4): TX data "routed back to
    // the receiver, as well as to the TxD pin"; § 6 p. 6-8, and the 1992
    // manual p. 2-39: both bits set = Auto Echo.
    const bool localLoop =
        (c.wr14 & (WR14_AUTO_ECHO | WR14_LOCAL_LOOPBACK)) == WR14_LOCAL_LOOPBACK;
    if (loopback != localLoop)
        return;
    if (!receiveAllowed(index))
        return;     // MAME logs "Received data bit but receiver is disabled"
    receiveData(index, data);
}

/// [D] MAME `z80scc_channel::check_receive_interrupt` (z80scc.cpp:3031 @ mame0289).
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

/// [D] MAME `z80scc_channel::check_dma_request` (z80scc.cpp:3008 @ mame0289).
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
/// @ `c80d0854`. [B] Zilog 1992 p. 5-7 (page image), WR3 D5: /DCD enables the
/// receiver, except in Local Loopback; /CTS the transmitter, except there and in Auto Echo.
bool Scc8530Device::receiveAllowed(int index) const
{
    const Channel& c = ch_[index];
    return (c.wr3 & WR3_RX_ENABLE) &&
           (!(c.wr3 & WR3_AUTO_ENABLES) || (c.rr0 & RR0_DCD) ||
            (c.wr14 & WR14_LOCAL_LOOPBACK));
}

/// [D] MAME `z80scc_channel::transmit_allowed`, z80scc.cpp:2716-2720
/// @ `c80d0854`. [B] Zilog 1992 pp. 4-5, 4-11 (page images): "if Auto Enables is
/// on and the /CTS pin is High, the transmitter is disabled"; p. 5-7 as above.
bool Scc8530Device::transmitAllowed(int index) const
{
    const Channel& c = ch_[index];
    return (c.wr5 & WR5_TX_ENABLE) &&
           (!(c.wr3 & WR3_AUTO_ENABLES) || (c.rr0 & RR0_CTS) ||
            (c.wr14 & (WR14_LOCAL_LOOPBACK | WR14_AUTO_ECHO)));
}

/// [D] MAME `z80scc_channel::resume_transmit`, z80scc.cpp:2723-2728
/// @ `c80d0854`, [B] transmitAllowed: send queued data once the transmitter is enabled
/// and idle (`txHalfBits == 0`). It does NOT call `traComplete` as upstream
/// does: that also EMITS `txShiftData`, a stale byte from an idle shifter.
void Scc8530Device::resumeTransmit(int index)
{
    Channel& c = ch_[index];
    if (!transmitAllowed(index) || (c.wr5 & WR5_SEND_BREAK) || c.txHalfBits != 0)
        return;
    if ((c.rr0 & RR0_TX_BUFFER_EMPTY) && c.txFifoRp == c.txFifoWp)
        return;     // nothing queued
    loadShifter(index);
    c.rr1 &= static_cast<uint8_t>(~RR1_ALL_SENT);
    c.rr0 |= RR0_TX_BUFFER_EMPTY;   // a slot is free again
    checkDmaRequest(index);
    if ((c.wr1 & WR1_TX_INT_ENABLE) && c.txIntDisarm == 0)
        triggerInterrupt(index, INT_TRANSMIT);
}

/// [D] MAME `z80scc_channel::cts_w` (z80scc.cpp:2597 @ mame0289).
void Scc8530Device::ctsW(int channel, bool state)
{
    const int index = channel & 1;
    Channel& c = ch_[index];

    if ((c.rr0 & RR0_CTS) != (state ? 0 : RR0_CTS)) {   // change detection
        if (state) c.rr0 &= static_cast<uint8_t>(~RR0_CTS);
        else       c.rr0 |= RR0_CTS;

        // [B] Zilog 1992 p. 4-11 (page image), [D] z80scc.cpp:2740-2744 @ `c80d0854`:
        // under Auto Enables /CTS gates the transmitter; the character in it "is sent
        // completely", the next one is held back.
        resumeTransmit(index);

        raiseExtStatus(index, WR15_CTS);
    }
}

/// [D] MAME `z80scc_channel::dcd_w` (z80scc.cpp:2634 @ mame0289).
void Scc8530Device::dcdW(int channel, bool state)
{
    const int index = channel & 1;
    Channel& c = ch_[index];

    if ((c.rr0 & RR0_DCD) != (state ? 0 : RR0_DCD)) {
        // [B] Zilog 1992 p. 4-16 (page image): under Auto Enables, /DCD inactive stops
        // the receiver and "the character being assembled is lost"; [D] z80scc.cpp:
        // 2770-2776 @ `c80d0854`. POM2 receives whole bytes: none to lose, FIFO kept.
        if (state) c.rr0 &= static_cast<uint8_t>(~RR0_DCD);
        else       c.rr0 |= RR0_DCD;

        raiseExtStatus(index, WR15_DCD);
    }
}

/// [D] MAME `z80scc_channel::sync_w` (z80scc.cpp:2673 @ mame0289). With the crystal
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

        raiseExtStatus(index, WR15_SYNC);
    }
}

/// [D] MAME `z80scc_channel::set_rts` (z80scc.cpp:1345 @ mame0289).
void Scc8530Device::setRts(int index, int state)
{
    if (rtsCb_) rtsCb_(index, state != 0);
}

/// [D] MAME `z80scc_channel::set_dtr` (z80scc.cpp:2960 @ mame0289).
void Scc8530Device::setDtr(int index, int state)
{
    ch_[index].dtr = state;
    if (dtrCb_) dtrCb_(index, state != 0);
}

/// [D] MAME `z80scc_channel::update_rts` (z80scc.cpp:1351 @ mame0289).
void Scc8530Device::updateRts(int index)
{
    Channel& c = ch_[index];

    if (c.wr5 & WR5_RTS) {
        c.rts = 1;
        setRts(index, !c.rts);
    } else {
        c.rts = 0;
        if (!(c.wr3 & WR3_AUTO_ENABLES) || (rr1View(index) & RR1_ALL_SENT))
            setRts(index, !c.rts);
    }

    if (!(c.wr14 & WR14_DTR_REQ_FUNC))
        setDtr(index, (c.wr5 & WR5_DTR) ? 0 : 1);
}

// ─────────────────────────────────────────────────────────────────────────
//  Clocks and framing
// ─────────────────────────────────────────────────────────────────────────

/// [D] MAME `z80scc_channel::get_clock_mode` (z80scc.cpp:1319 @ mame0289).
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

    // SDLC (datasheet, not MAME): no start and no stop bit ([B] 00-2057-03
    // above); WR4 D0 adds its parity bit here too, though it is "not normally
    // used in SDLC mode": [B] Zilog 1992 p. 4-20 (page image). [D] MAME's
    // `update_serial` (z80scc.cpp:2873 @ mame0289) always passes a start bit;
    // here it would make every byte 9/8 too long, the transmit timing 12 % out,
    // which a 230.4 kbit/s LocalTalk driver would notice.
    if (sdlcMode(index))
        return 2 * (txWordLength(index) + ((c.wr4 & WR4_PARITY_ENABLE) ? 1 : 0));

    int halfBits = 2 * (txWordLength(index) + ((c.wr4 & WR4_PARITY_ENABLE) ? 1 : 0));

    switch (c.wr4 & WR4_STOP_BITS_MASK) {
    case WR4_STOP_BITS_1:   halfBits += 2 + 2; break;   // start + 1 stop
    case WR4_STOP_BITS_1_5: halfBits += 2 + 3; break;
    case WR4_STOP_BITS_2:   halfBits += 2 + 4; break;
    default:                break;  // sync modes: no start bit, no stop bit
    }
    return halfBits;
}

/// [D] MAME `z80scc_channel::get_brg_rate` (z80scc.cpp:2782 @ mame0289).
unsigned Scc8530Device::brgRateOf(int index) const
{
    const Channel& c = ch_[index];
    const unsigned brgConst = 2u + static_cast<unsigned>((c.wr13 << 8) | c.wr12);
    const unsigned src = (c.wr14 & WR14_BRG_SOURCE) ? pclk_ : c.rtxc;
    const unsigned rate = src / (brgConst == 0 ? 1 : brgConst);
    return rate / (2u * static_cast<unsigned>(clockMode(index)));
}

/// [D] MAME `z80scc_channel::get_rtxc_rate` (z80scc.cpp:2806 @ mame0289).
unsigned Scc8530Device::rtxcRateOf(int index) const
{
    return ch_[index].rtxc / static_cast<unsigned>(clockMode(index));
}

/// [D] MAME `z80scc_channel::update_baudtimer` (z80scc.cpp:2815 @ mame0289). The timer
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

/// [D] MAME `z80scc_channel::update_serial` (z80scc.cpp:2851 @ mame0289).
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
        // A stopped shifter (rate 0: the BRG was off) has no character end to
        // wait for; deferring there held its byte for good. [D] MAME fixed the
        // same stall in `9238ecee96` (2026-11-17).
        if (c.txHalfBits == 0 || c.traRate == 0) {
            c.traRate = c.brgRate;
        } else {
            // The SCC applies the change at the end of the character in
            // flight (z80scc.cpp:1220 @ mame0289). [F] Applied even if WR11 has left the BRG by then, as in MAME; [B]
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

/// [D] MAME `z80scc_channel::tra_complete` (z80scc.cpp:1217 @ mame0289): the shift
/// register has finished the character on the wire.
void Scc8530Device::traComplete(int index)
{
    Channel& c = ch_[index];

    if (c.delayedTxBrgChange == 1) {
        c.delayedTxBrgChange = 0;
        c.traRate = c.brgRate;
    }

    // The CRC has left: the frame is whole, the buffer empty, and Reset Tx Int
    // Pending over ("until CRC has been completely sent", [B] 1992 p. 5-3, image).
    if (c.txSendingCrc) {
        c.txSendingCrc = false;
        closeTxFrame(index);
        c.txIntDisarm = 0;
        c.rr0 |= RR0_TX_BUFFER_EMPTY;
        c.rr1 |= RR1_ALL_SENT;
        checkDmaRequest(index);
        if ((c.wr5 & WR5_TX_ENABLE) && (c.wr1 & WR1_TX_INT_ENABLE))
            triggerInterrupt(index, INT_TRANSMIT);
        return;
    }

    const bool sdlc = sdlcMode(index);
    const bool txEnabled = (c.wr5 & WR5_TX_ENABLE) != 0;
    const uint8_t sent = c.txShiftData;

    // The shifter runs on whatever WR5 says now (doWr5). Under Send Break
    // the line is held at 0, so the character is clocked out unseen: [B]
    // Zilog 1992 p. 5-10. In Auto Echo it reaches nothing, and an SDLC frame
    // cut by it is lost: p. 2-39 (page images).
    if (c.wr14 & WR14_AUTO_ECHO) {
        c.txFrame.clear();
    } else if (!(c.wr5 & WR5_SEND_BREAK)) {
        // SDLC (datasheet, not MAME): the byte belongs to the frame, which
        // `frameCb_` delivers whole. In async it goes out as MAME sends it.
        if (sdlc) {
            if (!txEnabled) {
                // The frame ended when Tx Enable fell (doWr5).
            } else if (c.txFrame.size() >= kMaxTxFrameBytes) {
                // Past any frame this seam can deliver: aborted as by Send
                // Abort, where silicon would keep streaming (kMaxTxFrameBytes).
                c.txFrame.clear();
                raiseTxUnderrun(index);
            } else {
                c.txFrame.push_back(sent);
            }
        }
        else if (txCb_) txCb_(index, sent);

        if (c.wr14 & WR14_LOCAL_LOOPBACK)
            receiveByteFrom(index, sent, /*loopback=*/true);
    }

    if ((c.rr0 & RR0_TX_BUFFER_EMPTY) == 0 || c.txFifoRp != c.txFifoWp) {
        // [B] ctsW, [D] z80scc.cpp:1244-1252 @ `c80d0854`: /CTS holds back the NEXT
        // character. Nested: it must not fall through to the underrun branch below.
        if (transmitAllowed(index)) {
            loadShifter(index);
            c.rr0 |= RR0_TX_BUFFER_EMPTY;
        }
    } else {
        c.rr1 |= RR1_ALL_SENT;
        // SDLC (datasheet, not MAME): the transmitter has underrun. [B] Zilog
        // 1992 p. 4-21 (page image): the Tx Underrun/EOM latch still clear means
        // End Of Message, the CRC goes out, then a flag closes the frame.
        const bool endOfMessage = !(c.rr0 & RR0_TX_UNDERRUN);
        if (sdlc) raiseTxUnderrun(index);
        if (sdlc && endOfMessage && (c.wr5 & WR5_TX_CRC_ENABLE) && !(c.wr10 & WR10_ABORT_ON_UNDERRUN)) {
            // [B] 1992 § 2.4.8.1 p. 2-25 (page image): "When the last bit of
            // the CRC has cleared the Transmit Shift Register", TxIP and TBE
            // are set; 00-2057-03 p. 7-20 (page image), RR0 D2: "reset while
            // CRC is sent". A byte written meanwhile: `dataWrite`.
            c.txSendingCrc = true;
            c.txHalfBits = 2 * 16;
            c.rr0 &= static_cast<uint8_t>(~RR0_TX_BUFFER_EMPTY);
            c.rr1 &= static_cast<uint8_t>(~RR1_ALL_SENT);
            if (!c.rts) setRts(index, 1);
            checkDmaRequest(index);
            return;
        }
        // [B] AMD 1992 §§ 4.8.4, 4.8.6 p. 4-28 (page image): with the latch still
        // set, or WR5 D0 clear, a flag closes the frame with no CRC; with WR10 D2 an
        // abort does. No receiver takes any of the three (their bits: not timed).
        if (sdlc) c.txFrame.clear();
        // RTS bit reset: /RTS goes high once the transmitter has emptied.
        if (!c.rts) setRts(index, 1);
    }
    checkDmaRequest(index);

    if (txEnabled && (c.wr1 & WR1_TX_INT_ENABLE) && c.txIntDisarm == 0) {
        if (c.rr0 & RR0_TX_BUFFER_EMPTY)
            triggerInterrupt(index, INT_TRANSMIT);
    }
    c.txIntDisarm = 0;
}

void Scc8530Device::tick(uint64_t pclkCycles)
{
    if (pclkCycles == 0) return;

    for (int index = 0; index < 2; ++index) {
        Channel& c = ch_[index];

        // The transmit shifter, in half-bit periods for 1.5 stop bits.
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

        // [D] MAME `brg_tick` (z80scc.cpp:1173 @ mame0289): WR15's Zero Count is
        // implied by the timer running at all. The BRG can outrun the caller's
        // tick (time constant 0: PCLK/2): the periods are counted, and the
        // interrupt, a level to the guest, is raised once.
        if (c.brgTimerRate > 0) {
            c.brgAcc += pclkCycles * static_cast<uint64_t>(c.brgTimerRate);
            if (c.brgAcc >= pclk_) {
                c.brgAcc %= pclk_;
                // One interrupt until Reset Ext/Status: [B] AMD 1992 p. 3-14 (text).
                raiseExtStatus(index, WR15_ZEROCOUNT);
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

/// The CRC is out. At a byte seam it is a guarantee rather than two bytes, so
/// what the host receives is the payload.
void Scc8530Device::closeTxFrame(int index)
{
    Channel& c = ch_[index];
    if (c.txFrame.empty()) return;
    if (frameCb_) frameCb_(index, c.txFrame);
    c.txFrame.clear();
}

/// [B] Zilog 1992 p. 5-21 (RR0 D6): set by an underrun, by Send Abort and by
/// disabling the transmitter; "only the 0-to-1 transition of this bit causes
/// an interrupt", with the Tx Underrun/EOM IE bit (WR15 D6) set.
void Scc8530Device::raiseTxUnderrun(int index)
{
    Channel& c = ch_[index];
    if (c.rr0 & RR0_TX_UNDERRUN) return;
    c.rr0 |= RR0_TX_UNDERRUN;
    raiseExtStatus(index, WR15_TX_EOM);
}

void Scc8530Device::raiseExtStatus(int index, uint8_t wr15Bit)
{
    Channel& c = ch_[index];
    if (c.extIntLatch || !(c.wr1 & WR1_EXT_INT_ENABLE) || !(c.wr15 & wr15Bit)) return;
    c.extIntLatch = 1;
    c.extIntStates = c.rr0;
    triggerInterrupt(index, INT_EXTERNAL);
}

void Scc8530Device::receiveFrame(int channel, const uint8_t* data,
                                 std::size_t len, bool crcError)
{
    const int index = channel & 1;
    Channel& c = ch_[index];

    // Receiver off, or closed by /DCD under Auto Enables ([B] Zilog
    // 00-2057-03 § 7.1.4 p. 7-6): no flag is seen.
    if (!receiveAllowed(index)) return;
    if (!sdlcMode(index)) return;           // and no frames outside SDLC
    if (!data || len == 0) return;
    // Still handing the driver the previous frame: the receiver has not kept
    // up, and on the wire this frame would be missed entirely.
    if (!c.rxPending.empty()) return;

    // Address search (WR3 D2): in SDLC the receiver only opens for frames
    // addressed to WR6 or to the $FF broadcast, and stays in hunt otherwise.
    // [B] Zilog 1992 p. 5-8, 00-2057-03 p. 7-6 (page images): with Sync
    // Character Load Inhibit "only the four most significant bits of WR6 must
    // match the receiver address".
    const uint8_t addrMask = (c.wr3 & WR3_SYNC_CHAR_LOAD_INHIBIT) ? 0xF0 : 0xFF;
    if ((c.wr3 & WR3_ADDRESS_SEARCH_MODE) &&
        ((data[0] ^ c.syncPattern) & addrMask) != 0 && data[0] != 0xFF)
        return;

    // The opening flag clears Sync/Hunt; the closing abort sets it (pumpRxPending).
    if (c.rr0 & RR0_SYNC_HUNT) {
        c.rr0 &= static_cast<uint8_t>(~RR0_SYNC_HUNT);
        raiseExtStatus(index, WR15_SYNC);
    }

    // The two FCS bytes go into the FIFO too, End Of Frame and the CRC
    // verdict on the SECOND ("care must be exercised so that the processor
    // does not attempt to use the CRC bytes that are transferred as data",
    // [B] Zilog UM010902-0609 pp. 123-124; Zilog's LocalTalk note AN0064 reads
    // both and backs its pointer up by two; [B] AMD 1992 § 4.7.2.4 p. 4-22, page
    // image: on the NMOS part they are "unavailable for use"). CRC-CCITT as sent:
    // reflected 0x8408, preset $FFFF, complemented, low byte first.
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
/// ring, [D] MAME z80scc.cpp:1060-1062 @ b84b1638, full at `wp + 1 == rp`)
/// and an LLAP data frame is up to 603 bytes: the tail is fed as the reader
/// drains, as the wire does.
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
            // Every LLAP frame ends in an abort ([B] Inside AppleTalk p. 1-9, image),
            // which forces Hunt: [B] Zilog 1992 pp. 2-31, 4-27, 5-7 (images). Against:
            // p. 5-22 (image), "only" Enter Hunt or disabling the receiver sets it, as
            // AMD p. 6-32. [F] The chip: read RR0 after a frame. RR0 D7's pulse: absent.
            if (!(c.rr0 & RR0_SYNC_HUNT)) {
                c.rr0 |= RR0_SYNC_HUNT;
                raiseExtStatus(index, WR15_SYNC);
            }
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
    uint8_t v = c.rr1;
    if (!(c.wr4 & WR4_STOP_BITS_MASK)) v |= RR1_ALL_SENT;  // sync, SDLC: [B] 1992 p. 5-24 (image)
    if (c.rxFifoWp == c.rxFifoRp) return v;     // empty: what the last read left
    // Parity and overrun stay latched once their character has been read;
    // CRC/framing and End Of Frame describe the exit character.
    v &= static_cast<uint8_t>(~(RR1_CRC_FRAMING_ERROR | RR1_END_OF_FRAME));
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
// is re-laid into the 4-slot one in read order. 5: v4 plus a last byte, the
// channels sending a frame's CRC (bit 0 = A), written only while one is.
constexpr uint8_t  kSnapVersion = 4;
constexpr uint8_t  kSnapVersionV3 = 3;
constexpr uint8_t  kSnapVersionCrc = 5;
} // namespace

void Scc8530Device::appendSnapshot(std::vector<uint8_t>& out) const
{
    byteio::putU32(out, kSnapMagic);
    const uint8_t crc = static_cast<uint8_t>((ch_[0].txSendingCrc ? 1 : 0) | (ch_[1].txSendingCrc ? 2 : 0));
    byteio::putU8 (out, crc ? kSnapVersionCrc : kSnapVersion);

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
    if (crc) byteio::putU8(out, crc);
}

bool Scc8530Device::restoreSnapshot(const uint8_t* data, std::size_t len)
{
    if (!data) return false;
    byteio::Reader r(data, len);
    if (!r.has(5)) return false;
    if (r.u32() != kSnapMagic) return false;
    const uint8_t version = r.u8();
    if (version < kSnapVersionV3 || version > kSnapVersionCrc) return false;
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

    // Decode into LOCALS and commit at the end: "false ⇒ nothing changed" is
    // the contract `WorkstationCard::loadSnapshotState` relies on.
    const uint8_t wr9v        = r.u8();
    const uint8_t wr0PtrBitsV = r.u8();
    const bool    intState    = r.u8() != 0;
    uint8_t intStateV[6]  = {0};
    int     intSourceV[6] = {0};
    for (uint8_t& v : intStateV)  v = r.u8();
    for (int& v : intSourceV)     v = r.u8();

    Channel chV[2] = { ch_[0], ch_[1] };
    for (Channel& c : chV) {
        // The budget is per channel: each fixed part is followed by a
        // variable-length SDLC frame, and byteio::Reader's reads are unchecked.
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

    if (version >= kSnapVersionCrc && !r.has(1)) return false;
    const uint8_t crc = version >= kSnapVersionCrc ? r.u8() : 0;
    for (int i = 0; i < 2; ++i) chV[i].txSendingCrc = ((crc >> i) & 1) && chV[i].txHalfBits > 0;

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
