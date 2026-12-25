// SPDX-License-Identifier: MIT
// Copyright (c) 2024-2026 Robert Elmer. Adapted from Casso c57c591. See LICENSE.
#include "Ncr5380.h"
#include "ScsiBus.h"
#include <utility>

namespace pom2::scsi {


//
//  ReadRegister
//

uint8_t Ncr5380::ReadRegister (int reg)
{
    constexpr uint8_t  kIcrWritable = 0x9F;
    constexpr uint8_t  kTcrMask     = 0x0F;
    uint8_t            value        = 0;

    CheckBusy();
    WatchReq();
    UpdateArbitration();

    switch (reg & kRegisterMask)
    {
        case 0:
            value = m_bus.GetData();
            break;

        case 1:
            value = (uint8_t) ((m_icr & kIcrWritable) | (m_arbitrating ? kIcrAip : 0));
            break;

        case 2:
            value = m_mode;
            break;

        case 3:
            value = (uint8_t) (m_tcr & kTcrMask);
            break;

        case 4:
            value = GetBusStatus();
            break;

        case 5:
            value = GetBusAndStatus();
            break;

        case 6:
            value = m_idr;
            break;

        default:
            m_irq       = false;
            m_busyError = false;
            break;
    }

    return value;
}

//
//  WriteRegister
//

void Ncr5380::WriteRegister (int reg, uint8_t value)
{
    constexpr uint8_t  kIcrWritable = 0x9F;
    constexpr uint8_t  kTcrMask     = 0x0F;

    CheckBusy();
    WatchReq();   // an edge before this write is judged by the old registers

    switch (reg & kRegisterMask)
    {
        case 0:
            m_odr = value;
            break;

        case 1:
            m_icr = (uint8_t) (value & kIcrWritable);

            // [B] NCR SP-1051 (March 1986) p. 12, ICR bit 7 (page image
            // read), and § 9.3, p. 23: with ASSERT RST set, "IRQ goes active
            // and all internal logic and control registers are reset (except
            // for the interrupt latch and the ASSERT RST bit)". RST stays on
            // the bus until the bit is written 0 or the chip's RESET.
            // [D] Casso c57c591 raised the IRQ and kept the other registers.
            if ((m_icr & kIcrAssertRst) != 0)
            {
                Reset();
                m_icr = kIcrAssertRst;
                m_irq = true;
            }

            break;

        case 2:
            // [B] NCR SP-1051 p. 14 (page image): "BSY must be active in order
            // to set the DMA Mode bit". One already set stays.
            // [C] 341-0437-A sets it only with a target selected.
            if (!m_bus.IsBsy() && (m_mode & kModeDma) == 0)
            {
                value &= (uint8_t) ~kModeDma;
            }

            m_mode = value;

            if ((m_mode & kModeArbitrate) == 0)
            {
                m_arbitrating = false;
            }

            if ((m_mode & kModeDma) == 0)
            {
                m_dma = DmaMode::None;
            }

            break;

        case 3:
            m_tcr = (uint8_t) (value & kTcrMask);
            break;

        case 4:
            m_ser = value;
            break;

        case 5:
            StartDma (DmaMode::Send);
            break;

        case 6:
            break;

        default:
            StartDma (DmaMode::InitiatorReceive);
            break;
    }

    Drive();
    UpdateArbitration();
}

//
//  ReadDma
//
//  A DACK read: the byte WatchReq latched. It ends that byte's handshake, so
//  the target may offer the next one, latched in its turn. With no request
//  pending, the last byte is read again.
//

uint8_t Ncr5380::ReadDma()
{
    bool     isDrq = IsDrq();
    uint8_t  value = m_idr;

    if (isDrq && m_dma == DmaMode::InitiatorReceive)
    {
        m_dmaAck = false;
        Drive();
    }

    return value;
}

//
//  StartDma
//
//  A start register, taken with DMA MODE set. Another kind of transfer drops
//  the ACK of the one before.
//

void Ncr5380::StartDma (DmaMode mode)
{
    if ((m_mode & kModeDma) == 0)
        mode = DmaMode::None;

    if (mode != m_dma)
        m_dmaAck = false;

    m_dma = mode;
}

//
//  WriteDma
//
//  A DACK write. It ends the handshake of the byte before, then puts this one
//  on the bus if the target asks for it (SendByte).
//

void Ncr5380::WriteDma (uint8_t value)
{
    bool  isDrq = IsDrq();

    m_odr = value;

    if (isDrq && m_dma == DmaMode::Send)
    {
        SendByte();
    }
    else
    {
        Drive();
    }
}

//
//  SendByte
//
//  [B] NCR SP-1051 § 10.5.2, p. 25, and § 11.4, p. 28, T10 (page images): in an
//  initiator send the chip "requires DACK to cycle before ACK goes inactive".
//  "Since phase changes cannot occur if ACK is active, either DACK must be
//  cycled after the last byte is sent or the DMA MODE bit must be reset in
//  order to receive the phase mismatch interrupt."
//

void Ncr5380::SendByte()
{
    m_dmaAck = false;
    Drive();                    // ACK falls: the target asks again, or moves on

    if (m_dma == DmaMode::Send && m_bus.IsReq() && IsPhaseMatch())
    {
        m_dmaAck = true;
        Drive();
    }
}

//
//  IsDrq
//

bool Ncr5380::IsDrq()
{
    bool  isDmaMode = (m_mode & kModeDma) != 0;

    WatchReq();

    // [B] NCR SP-1051 § 11.4, p. 28 (page image), T9: in an initiator send DRQ
    // rises when REQ falls, with ACK still up, and asks for the next byte.
    // § 11.6, p. 30 (page image), T7 and T9: in a receive DRQ and ACK both
    // follow REQ.
    if (m_dmaAck)
        return isDmaMode;

    return m_dma == DmaMode::Send && isDmaMode && m_bus.IsReq() && IsPhaseMatch();
}

//
//  Reset
//

void Ncr5380::Reset()
{
    m_odr         = 0;
    m_icr         = 0;
    m_mode        = 0;
    m_tcr         = 0;
    m_ser         = 0;
    m_idr         = 0;
    m_arbitrating = false;
    m_irq         = false;
    m_busyError   = false;
    m_dmaAck      = false;
    m_dma         = DmaMode::None;

    Drive();
}

//
//  Drive
//
//  Puts the chip's lines on the bus from its registers. Arbitration drives
//  BSY and the chip's ID on the data lines.
//

void Ncr5380::Drive()
{
    ScsiInitiatorLines  lines;

    if (m_dma == DmaMode::None)     // DMA MODE reset
        m_dmaAck = false;

    lines.data      = m_odr;
    // [B] NCR SP-1051 (March 1986), p. 12, ICR bit 0. Release DB0..7
    // when the target changes to Status, even with ASSERT DATA still set.
    // P. 14: it "must be true (1) for all DMA send operations" too.
    lines.driveData = m_arbitrating || ((m_icr & kIcrAssertData) &&
                      !(m_mode & 0x40) && !m_bus.IsIo() && IsPhaseMatch());
    lines.bsy       = (m_icr & kIcrAssertBsy)  != 0 || m_arbitrating;
    lines.sel       = (m_icr & kIcrAssertSel)  != 0;
    lines.atn       = (m_icr & kIcrAssertAtn)  != 0;
    lines.ack       = (m_icr & kIcrAssertAck)  != 0 || m_dmaAck;
    lines.rst       = (m_icr & kIcrAssertRst)  != 0;

    m_bus.SetInitiatorLines (lines);
    WatchReq();
}

//
//  UpdateArbitration
//
//  With ARBITRATE set, the chip takes the bus as soon as it is free.
//

void Ncr5380::UpdateArbitration()
{
    bool  wantsBus = (m_mode & kModeArbitrate) != 0 && !m_arbitrating;
    bool  isFree   = !m_bus.IsBsy() && !m_bus.IsSel();

    if (wantsBus && isFree)
    {
        m_arbitrating = true;
        Drive();
    }
}

//
//  IsPhaseMatch
//
//  The bus's MSG, C/D and I/O lines against the target command register's.
//

bool Ncr5380::IsPhaseMatch() const
{
    constexpr uint8_t  kPhaseBits  = 0x07;
    constexpr int   kPhaseShift = 2;
    uint8_t            busPhase    = (uint8_t) ((GetBusStatus() >> kPhaseShift) & kPhaseBits);

    return busPhase == (m_tcr & kPhaseBits);
}

//
//  GetBusStatus
//

uint8_t Ncr5380::GetBusStatus() const
{
    uint8_t  value = 0;

    value |= m_bus.IsRst() ? kBusRst : 0;
    value |= m_bus.IsBsy() ? kBusBsy : 0;
    value |= m_bus.IsReq() ? kBusReq : 0;
    value |= m_bus.IsMsg() ? kBusMsg : 0;
    value |= m_bus.IsCd()  ? kBusCd  : 0;
    value |= m_bus.IsIo()  ? kBusIo  : 0;
    value |= m_bus.IsSel() ? kBusSel : 0;

    return value;
}

//
//  GetBusAndStatus
//

uint8_t Ncr5380::GetBusAndStatus()
{
    uint8_t  value = 0;

    value |= IsDrq()          ? kBsrDrq        : 0;
    value |= m_irq            ? kBsrIrq        : 0;
    value |= IsPhaseMatch()   ? kBsrPhaseMatch : 0;
    value |= m_busyError      ? kBsrBusyError  : 0;
    value |= m_bus.IsAtn()    ? kBsrAtn        : 0;
    value |= m_bus.IsAck()    ? kBsrAck        : 0;

    return value;
}

//
//  WatchReq
//
//  Every access and every change of the lines passes here, so each rise of
//  REQ is seen once.
//  [B] NCR SP-1051 § 8.5, p. 22 (page image): "If the DMA MODE bit (port 2,
//  bit 1) is active and a phase mismatch occurs when REQ (pin 20) transitions
//  from false to true, an interrupt (IRQ) is generated." No start register is
//  needed, and a request already up when the bit is set is not an edge.
//  DRQ reads 0 with that interrupt, as in § 8.5's register table (page
//  image). P. 15 (page image) says a mismatch "does not reset" DRQ: a DACK
//  or a cleared DMA MODE does, and a send needs one of them before the phase
//  can change (SendByte).
//  [B] NCR SP-1051 § 11.6, p. 30 (page image), T9 and T8: in an initiator
//  receive "REQ true to ACK true", 160 ns at most, without waiting for DACK,
//  whose end lets ACK fall. So the byte is already taken, in the Input Data
//  Register, when DRQ rises: a transfer stopped there has cost the target
//  that byte.
//

void Ncr5380::WatchReq()
{
    const bool  isReq  = m_bus.IsReq();
    const bool  isEdge = isReq && !m_lastReq;

    m_lastReq = isReq;

    if (isEdge && (m_mode & kModeDma) != 0 && !IsPhaseMatch())
    {
        m_irq = true;
        m_dma = DmaMode::None;
    }

    if (m_dma == DmaMode::InitiatorReceive && isReq && !m_bus.IsAck() && IsPhaseMatch())
    {
        m_idr    = m_bus.GetData();
        m_dmaAck = true;
        Drive();
    }
}

//
//  CheckBusy
//
//  With MONITOR BUSY set, a target that lets go of BSY is a busy error.
//  [B] NCR SP-1051 pp. 13 and 16 (page images): that loss of BSY also resets
//  the lower six bits of the Initiator Command Register and the DMA MODE bit,
//  and takes the chip's signals off the bus. Seen at the next register access.
//  [C] 341-0437-A never sets MONITOR BUSY.
//

void Ncr5380::CheckBusy()
{
    bool  isMonitoring = (m_mode & kModeMonitorBsy) != 0;

    if (isMonitoring && !m_bus.IsBsy() && !m_busyError)
    {
        m_busyError = true;
        m_irq       = true;
        m_icr      &= 0xC0;
        m_mode     &= (uint8_t) ~kModeDma;
        m_dma       = DmaMode::None;
        Drive();
    }
}

} // namespace pom2::scsi
