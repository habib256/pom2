// SPDX-License-Identifier: MIT
// Copyright (c) 2024-2026 Robert Elmer. Adapted from Casso c57c591. See LICENSE.
#include "IScsiTarget.h"
#include "ScsiBus.h"
#include <utility>

namespace pom2::scsi {

namespace {

// [B] X3.131-1986 Table 5-2, p. 44 (page image).
constexpr uint8_t  kCommandComplete = 0x00;
constexpr uint8_t  kExtendedMessage = 0x01;
constexpr uint8_t  kAbort           = 0x06;
constexpr uint8_t  kMessageReject   = 0x07;
constexpr uint8_t  kNoOperation     = 0x08;
constexpr uint8_t  kBusDeviceReset  = 0x0C;
constexpr uint8_t  kIdentify        = 0x80;

} // namespace


//
//  AttachTarget
//

void ScsiBus::AttachTarget (IScsiTarget * target)
{
    int  id = 0;

    if (target == nullptr)
    {
        return;
    }

    id = target->GetScsiId();

    if (id >= 0 && id < kMaxIds)
    {
        m_targets[(size_t) id] = target;
    }
}

//
//  DetachTargets
//

void ScsiBus::DetachTargets()
{
    Release();
    m_targets.fill (nullptr);
}

//
//  SetInitiatorLines
//
//  The initiator's lines changed. RST resets every target and frees the bus;
//  otherwise the change is a selection, the end of one, or an edge of ACK.
//

void ScsiBus::SetInitiatorLines (const ScsiInitiatorLines & lines)
{
    bool  wasAck = m_initiator.ack;

    m_initiator = lines;

    if (lines.rst)
    {
        for (IScsiTarget * target : m_targets)
        {
            if (target != nullptr)
            {
                target->ResetTarget();
            }
        }

        Release();
        return;
    }

    switch (m_phase)
    {
        case ScsiPhase::BusFree:
            if (lines.sel && !lines.bsy)
            {
                TrySelect();
            }

            break;

        case ScsiPhase::Selection:
            if (!lines.sel && lines.atn)
            {
                AskForMessage (ScsiPhase::Command);
            }
            else if (!lines.sel)
            {
                EnterPhase (ScsiPhase::Command, 0);
            }

            break;

        default:
            if (!wasAck && lines.ack)
            {
                OnAckAsserted();
            }
            else if (wasAck && !lines.ack)
            {
                OnAckReleased();
            }

            break;
    }
}

//
//  GetData
//

uint8_t ScsiBus::GetData() const
{
    // The chip's outputs are off while I/O is asserted ([B] NCR SP-1051
    // p. 12). Its driveData is from its last register access: the bus may
    // have moved to Status since, and the last data byte read back ORed in.
    const bool  input     = m_targetBsy && m_io;
    uint8_t     initiator = (m_initiator.driveData && !input) ? m_initiator.data : (uint8_t) 0;
    uint8_t     target    = input ? m_targetData : (uint8_t) 0;

    return (uint8_t) (initiator | target);
}

//
//  IsReq
//

bool ScsiBus::IsReq() const
{
    return m_req && GetNow() >= m_reqAtCycle;
}

//
//  GetCommandLength
//
//  The length of a command from its group code, the opcode's top three bits.
//

size_t ScsiBus::GetCommandLength (uint8_t opcode)
{
    constexpr int     kGroupShift = 5;
    constexpr size_t  kGroup0     = 6;
    constexpr size_t  kGroup1     = 10;
    constexpr size_t  kGroup5     = 12;
    int               group       = opcode >> kGroupShift;

    switch (group)
    {
        case 1:
        case 2:
            return kGroup1;

        case 5:
            return kGroup5;

        default:
            return kGroup0;
    }
}

//
//  Release
//
//  The target lets go of the bus.
//

void ScsiBus::Release()
{
    m_selected   = nullptr;
    m_phase      = ScsiPhase::BusFree;
    m_targetBsy  = false;
    m_req        = false;
    m_msg        = false;
    m_cd         = false;
    m_io         = false;
    m_targetData = 0;
    m_index      = 0;
    m_expected   = 0;
    m_resume     = ScsiPhase::Command;
    m_identified = false;
    m_lun        = 0;
    m_buffer.clear();
    m_message.clear();
}

//
//  TrySelect
//
//  SEL with BSY released: a selectable target whose ID bit is on the data
//  lines asserts BSY. [B] X3.131-1986 § 5.1.3.3, p. 33: "if more than two SCSI
//  ID bits are on the DATA BUS, the target shall not respond to selection". One
//  alone is allowed (§ 5.1.3.4, the single initiator option).
//

void ScsiBus::TrySelect()
{
    uint8_t  data = GetData();
    int      ids  = 0;

    for (int bits = data; bits != 0; bits &= bits - 1)
    {
        ids++;
    }

    if (ids > 2)
    {
        return;
    }

    for (int id = 0; id < kMaxIds; id++)
    {
        IScsiTarget  * target   = m_targets[(size_t) id];
        bool           isCalled = (data & (1 << id)) != 0;

        if (target == nullptr || !isCalled || !target->IsSelectable())
        {
            continue;
        }

        m_selected  = target;
        m_targetBsy = true;
        m_phase     = ScsiPhase::Selection;
        return;
    }
}

//
//  EnterPhase
//
//  The start of a phase, at its first byte.
//

void ScsiBus::EnterPhase (ScsiPhase phase, uint64_t delayCycles)
{
    m_index = 0;

    if (phase == ScsiPhase::Command || phase == ScsiPhase::DataOut)
    {
        m_buffer.clear();
    }

    if (phase == ScsiPhase::Command)
    {
        m_expected = 0;
    }

    RunPhase (phase, delayCycles);
}

//
//  RunPhase
//
//  Sets MSG, C/D and I/O for the phase, puts its next byte on the bus in an
//  input phase, and asserts REQ after the delay.
//

void ScsiBus::RunPhase (ScsiPhase phase, uint64_t delayCycles)
{
    m_phase      = phase;
    m_msg        = phase == ScsiPhase::MessageOut || phase == ScsiPhase::MessageIn;
    m_cd         = phase == ScsiPhase::MessageOut || phase == ScsiPhase::Command || phase == ScsiPhase::Status || phase == ScsiPhase::MessageIn;
    m_io         = phase == ScsiPhase::DataIn     || phase == ScsiPhase::Status  || phase == ScsiPhase::MessageIn;
    m_req        = true;
    m_reqAtCycle = GetNow() + delayCycles;

    switch (phase)
    {
        case ScsiPhase::DataIn:
            m_targetData = m_index < m_buffer.size() ? m_buffer[m_index] : (uint8_t) 0;
            break;

        case ScsiPhase::Status:
            m_targetData = m_status;
            break;

        case ScsiPhase::MessageIn:
            m_targetData = kCommandComplete;
            break;

        default:
            break;
    }
}

//
//  NextByte
//
//  The phase goes on, after the messages if the initiator has some.
//

void ScsiBus::NextByte()
{
    if (m_initiator.atn)
    {
        AskForMessage (m_phase);
    }
    else
    {
        RunPhase (m_phase, 0);
    }
}

//
//  AskForMessage
//
//  ATN is up: MESSAGE OUT now, then back to `resume`, where it was.
//  [B] X3.131-1986 § 5.2.1, p. 39: "The target may get this message at its
//  convenience"; X3.131-1994 § 6.2.1, p. 48, says when: after the selection,
//  after part of the CDB, at the earliest convenience in a data phase, after
//  the status byte (text layer of both scans).
//

void ScsiBus::AskForMessage (ScsiPhase resume)
{
    m_resume = resume;
    m_message.clear();
    RunPhase (ScsiPhase::MessageOut, 0);
}

//
//  AfterMessage
//
//  Another message while ATN stays up, else the phase the first one cut.
//

void ScsiBus::AfterMessage()
{
    const ScsiPhase  resume = m_resume;

    if (m_initiator.atn)
    {
        AskForMessage (resume);
        return;
    }

    m_message.clear();
    m_resume = ScsiPhase::Command;
    RunPhase (resume, 0);
}

//
//  OnMessageByte
//
//  One byte of MESSAGE OUT is in. A whole message is acted on, or answered
//  with MESSAGE REJECT. [B] X3.131-1986 pp. 44-47 (p. 46 page image) and
//  X3.131-1994 pp. 57, 59 (text layer).
//

void ScsiBus::OnMessageByte()
{
    constexpr size_t   kExtendedHeader = 2;
    constexpr size_t   kLengthZero     = 256;      // S1 p. 47: a length of 0
    constexpr uint8_t  kReservedBits   = 0x38;     // S1 p. 47: IDENTIFY bits 5-3
    constexpr uint8_t  kLunBits        = 0x07;
    size_t             length          = 1;
    uint8_t            code            = 0;

    if (m_message.empty())      // a record of before 2026-12-24, ACK held
    {
        AfterMessage();
        return;
    }

    code = m_message[0];

    if (code == kExtendedMessage)
    {
        length = kExtendedHeader;

        if (m_message.size() >= kExtendedHeader)
        {
            length += m_message[1] != 0 ? m_message[1] : kLengthZero;
        }
    }

    if (m_message.size() < length && m_initiator.atn)
    {
        RunPhase (ScsiPhase::MessageOut, 0);
        return;
    }

    if (code == kAbort)
    {
        // S1 pp. 45-46: BUS FREE, "no status or ending message". Only a unit
        // that was identified loses its data.
        if (m_identified)
        {
            m_selected->AbortCommand (m_lun);
        }

        Release();
        return;
    }

    if (code == kBusDeviceReset)
    {
        m_selected->ResetTarget();
        Release();
        return;
    }

    if ((code & kIdentify) != 0 && (code & kReservedBits) == 0)
    {
        const uint8_t  lun = code & kLunBits;

        // S2 p. 57: a second IDENTIFY for another unit frees the bus. The
        // disconnect privilege, bit 6, is granted and never used.
        if (m_identified && lun != m_lun)
        {
            Release();
            return;
        }

        m_identified = true;
        m_lun        = lun;
        AfterMessage();
        return;
    }

    if (code == kNoOperation || code == kMessageReject)
    {
        AfterMessage();
        return;
    }

    // S1 p. 46: MESSAGE REJECT "shall be implemented if any other optional
    // messages are implemented", and is sent before another message byte is
    // asked for. An extended message is taken whole first, or up to the byte
    // where ATN fell.
    m_message.clear();
    RunPhase (ScsiPhase::MessageIn, 0);
    m_targetData = kMessageReject;
}

//
//  OnAckAsserted
//
//  The initiator took the byte the target offered, or offers one: the target
//  latches an output byte and releases REQ.
//

void ScsiBus::OnAckAsserted()
{
    bool  isOutput = m_phase == ScsiPhase::MessageOut || m_phase == ScsiPhase::Command || m_phase == ScsiPhase::DataOut;
    bool  isReq    = IsReq();

    if (!isReq)
    {
        return;
    }

    if (isOutput)
    {
        // A message is 258 bytes at most (OnMessageByte), so a guest that
        // holds ATN cannot grow it without bound into every rewind frame.
        (m_phase == ScsiPhase::MessageOut ? m_message : m_buffer).push_back (GetData());
    }

    m_req = false;
}

//
//  OnAckReleased
//
//  The end of one byte's handshake: the target offers the next byte, or
//  moves to the next phase.
//

void ScsiBus::OnAckReleased()
{
    if (m_req)
    {
        return;
    }

    switch (m_phase)
    {
        case ScsiPhase::MessageOut:
            OnMessageByte();
            break;

        case ScsiPhase::Command:
            if (m_buffer.size() == 1)
            {
                m_expected = GetCommandLength (m_buffer[0]);
            }

            if (m_buffer.size() < m_expected)
            {
                NextByte();
            }
            else
            {
                RunCommand();
            }

            break;

        case ScsiPhase::DataOut:
            if (m_buffer.size() < m_expected)
            {
                NextByte();
            }
            else
            {
                FinishDataOut();
            }

            break;

        case ScsiPhase::DataIn:
            m_index++;

            if (m_index < m_buffer.size())
            {
                NextByte();
            }
            else
            {
                EnterPhase (ScsiPhase::Status, 0);
            }

            break;

        case ScsiPhase::Status:
            if (m_initiator.atn)
            {
                AskForMessage (ScsiPhase::MessageIn);
            }
            else
            {
                EnterPhase (ScsiPhase::MessageIn, 0);
            }

            break;

        case ScsiPhase::MessageIn:
            if (m_targetData == kMessageReject)
            {
                AfterMessage();
            }
            else
            {
                Release();
            }

            break;

        default:
            break;
    }
}

//
//  RunCommand
//
//  All the command's bytes are in: the target executes it, and the bus moves
//  to data out, data in, or status. [B] X3.131-1986 § 6.2.2, p. 56 (page
//  image): a target that takes IDENTIFY uses its unit number and ignores the
//  one in the CDB, byte 1 bits 7-5, which serves when there was no IDENTIFY.
//

void ScsiBus::RunCommand()
{
    constexpr int      kLunShift = 5;
    const int          lun       = m_identified ? m_lun : m_buffer[1] >> kLunShift;
    ScsiCommandResult  result;

    m_lastCommand = m_buffer;
    m_selected->BeginCommand (m_buffer, lun, GetNow(), result);
    m_status = (uint8_t) result.status;

    if (result.dataOutLength > 0)
    {
        m_expected = result.dataOutLength;
        EnterPhase (ScsiPhase::DataOut, result.delayCycles);
    }
    else if (!result.dataIn.empty())
    {
        m_buffer = std::move (result.dataIn);
        EnterPhase (ScsiPhase::DataIn, result.delayCycles);
    }
    else
    {
        EnterPhase (ScsiPhase::Status, result.delayCycles);
    }
}

//
//  FinishDataOut
//

void ScsiBus::FinishDataOut()
{
    uint64_t  delay = 0;

    m_status = (uint8_t) m_selected->FinishDataOut (m_lastCommand, m_buffer, GetNow(), delay);
    EnterPhase (ScsiPhase::Status, delay);
}

} // namespace pom2::scsi
