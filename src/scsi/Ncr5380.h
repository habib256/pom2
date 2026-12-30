// SPDX-License-Identifier: MIT
// Copyright (c) 2024-2026 Robert Elmer. Adapted from Casso c57c591. See LICENSE.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace pom2::scsi {


class ScsiBus;

//
//  Ncr5380
//
//  NCR's 5380 as an initiator. [B] NCR 5380 Design Manual, May 1985, § 6.0 p. 10 (page image):
//
//      reg  read                          write
//      0    current SCSI data             output data
//      1    initiator command             initiator command
//      2    mode                          mode
//      3    target command                target command
//      4    current SCSI bus status       select enable
//      5    bus and status                start DMA send
//      6    input data                    start DMA target receive
//      7    reset parity/interrupts       start DMA initiator receive
//
//  Arbitration completes as soon as the bus is free, since the chip is the
//  bus's only initiator. In DMA mode the chip asserts DRQ while the target
//  requests a byte in the phase the target command register specifies, and
//  a DACK access moves one byte. ACK is up while DRQ asks for that access: in
//  a receive since REQ, in a send since the byte before. A request that rises
//  in another phase raises the interrupt and is not recognised ([B] § 8.5 p. 22, OCR).
//
//  What Apple's card leaves out, so END OF DMA always reads 0. [B] Jerzy
//  Sobola's schematic and GG Labs' A2SCSI-A01 (images read): EOP (pin 27) is
//  tied to +5 V, IRQ (23) and READY (25) go nowhere: no interrupt reaches the
//  slot, and block mode DMA has no handshake. The parity line (10) is wired;
//  POM2's targets never send bad parity, so PARITY ERROR reads 0. Not
//  modelled: the select-enable interrupt (341-0437-A never writes register 4,
//  and no other initiator is on the bus), block mode, and, [B] SP-1051
//  pp. 12-15: the parity bit in register 4 (DBP reads 0), TEST MODE, and
//  TARGETMODE holding ACK and ATN off.
//

class Ncr5380
{
public:
    //  Initiator command register.
    static constexpr uint8_t  kIcrAssertRst   = 0x80;
    static constexpr uint8_t  kIcrAip         = 0x40;
    static constexpr uint8_t  kIcrLa          = 0x20;
    static constexpr uint8_t  kIcrAssertAck   = 0x10;
    static constexpr uint8_t  kIcrAssertBsy   = 0x08;
    static constexpr uint8_t  kIcrAssertSel   = 0x04;
    static constexpr uint8_t  kIcrAssertAtn   = 0x02;
    static constexpr uint8_t  kIcrAssertData  = 0x01;

    //  Mode register.
    static constexpr uint8_t  kModeBlockDma   = 0x80;
    static constexpr uint8_t  kModeTarget     = 0x40;
    static constexpr uint8_t  kModeMonitorBsy = 0x04;
    static constexpr uint8_t  kModeDma        = 0x02;
    static constexpr uint8_t  kModeArbitrate  = 0x01;

    //  Current SCSI bus status.
    static constexpr uint8_t  kBusRst         = 0x80;
    static constexpr uint8_t  kBusBsy         = 0x40;
    static constexpr uint8_t  kBusReq         = 0x20;
    static constexpr uint8_t  kBusMsg         = 0x10;
    static constexpr uint8_t  kBusCd          = 0x08;
    static constexpr uint8_t  kBusIo          = 0x04;
    static constexpr uint8_t  kBusSel         = 0x02;

    //  Bus and status.
    static constexpr uint8_t  kBsrEndOfDma    = 0x80;
    static constexpr uint8_t  kBsrDrq         = 0x40;
    static constexpr uint8_t  kBsrIrq         = 0x10;
    static constexpr uint8_t  kBsrPhaseMatch  = 0x08;
    static constexpr uint8_t  kBsrBusyError   = 0x04;
    static constexpr uint8_t  kBsrAtn         = 0x02;
    static constexpr uint8_t  kBsrAck         = 0x01;

    static constexpr uint8_t  kRegisterMask   = 0x07;

    explicit Ncr5380 (ScsiBus & bus) : m_bus (bus) {}

    uint8_t  ReadRegister  (int reg);
    void  WriteRegister (int reg, uint8_t value);

    //  The pseudo-DMA port: a DACK read or write of one byte.
    uint8_t  ReadDma  ();
    void  WriteDma (uint8_t value);

    bool  IsDrq  ();
    bool  IsIrq  () const { return m_irq; }

    //  The chip's reset input.
    void  Reset ();

private:
    friend class AppleScsiCard; // encode the controller and bus as one session record
    enum class DmaMode : uint8_t
    {
        None,
        Send,
        InitiatorReceive,
    };

    void  Drive              ();
    void  UpdateArbitration  ();
    bool  IsPhaseMatch       () const;
    uint8_t  GetBusStatus       () const;
    uint8_t  GetBusAndStatus    ();
    void  WatchReq           ();
    void  CheckBusy          ();
    void  SendByte           ();
    void  StartDma           (DmaMode mode);

    ScsiBus  & m_bus;
    uint8_t       m_odr         = 0;
    uint8_t       m_icr         = 0;
    uint8_t       m_mode        = 0;
    uint8_t       m_tcr         = 0;
    uint8_t       m_ser         = 0;
    uint8_t       m_idr         = 0;
    bool       m_arbitrating = false;
    bool       m_irq         = false;
    bool       m_busyError   = false;
    bool       m_lastReq     = false;   // REQ as WatchReq last saw it
    bool       m_dmaAck      = false;   // ACK the DMA logic holds (SendByte, WatchReq)
    DmaMode    m_dma         = DmaMode::None;
};

} // namespace pom2::scsi
