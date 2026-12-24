// SPDX-License-Identifier: MIT
// Copyright (c) 2024-2026 Robert Elmer. Adapted from Casso c57c591. See LICENSE.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace pom2::scsi {


class IScsiTarget;

//
//  ScsiPhase
//

enum class ScsiPhase : uint8_t
{
    BusFree,
    Selection,
    MessageOut,
    Command,
    DataIn,
    DataOut,
    Status,
    MessageIn,
};

//
//  ScsiInitiatorLines
//
//  The lines the initiator drives. `driveData` puts `data` on the bus.
//

struct ScsiInitiatorLines
{
    uint8_t  data      = 0;
    bool  driveData = false;
    bool  bsy       = false;
    bool  sel       = false;
    bool  atn       = false;
    bool  ack       = false;
    bool  rst       = false;
};

//
//  ScsiBus
//
//  A SCSI-1 bus with one initiator and up to seven targets. The initiator
//  sets its lines; the bus runs the selected target through the phases
//  BusFree, Selection, MessageOut, Command, DataIn or DataOut, Status,
//  MessageIn and back to BusFree, with the REQ/ACK handshake for each byte.
//  ATN is answered with MessageOut after the selection and after any byte of
//  a later phase, which then goes on where it was (AskForMessage).
//  No target asserts BSY for a selection of an ID with no selectable target,
//  and the initiator's code times out.
//
//  REQ is asserted once the clock passes the target's delay, so a target
//  with a spin-up or seek time would show it as a wait for REQ. In POM2 none
//  does: AppleScsiCard sets no clock and its disk targets no delay, so REQ
//  comes at once (docs/lle_vs_hle.md, "no spin-up or seek").
//

class ScsiBus
{
public:
    static constexpr int  kMaxIds = 8;

    void  AttachTarget  (IScsiTarget * target);
    void  DetachTargets ();
    void  SetClock      (const uint64_t * clock) { m_clock = clock; }

    void  SetInitiatorLines (const ScsiInitiatorLines & lines);

    //  The data lines: the initiator's byte when it drives them, ORed with
    //  the target's in an input phase.
    uint8_t       GetData  () const;
    bool       IsBsy    () const { return m_initiator.bsy || m_targetBsy; }
    bool       IsSel    () const { return m_initiator.sel; }
    bool       IsAtn    () const { return m_initiator.atn; }
    bool       IsAck    () const { return m_initiator.ack; }
    bool       IsRst    () const { return m_initiator.rst; }
    bool       IsReq    () const;
    bool       IsMsg    () const { return m_msg; }
    bool       IsCd     () const { return m_cd; }
    bool       IsIo     () const { return m_io; }
    ScsiPhase  GetPhase () const { return m_phase; }

    //  The command bytes of the last command, for a log.
    const std::vector<uint8_t> & GetLastCommand () const { return m_lastCommand; }

private:
    friend class AppleScsiCard; // encode the controller and bus as one session record
    static size_t  GetCommandLength (uint8_t opcode);

    uint64_t  GetNow           () const { return m_clock != nullptr ? *m_clock : 0; }
    void      Release          ();
    void      TrySelect        ();
    void      EnterPhase       (ScsiPhase phase, uint64_t delayCycles);
    void      RunPhase         (ScsiPhase phase, uint64_t delayCycles);
    void      NextByte         ();
    void      AskForMessage    (ScsiPhase resume);
    void      AfterMessage     ();
    void      OnMessageByte    ();
    void      OnAckAsserted    ();
    void      OnAckReleased    ();
    void      RunCommand       ();
    void      FinishDataOut    ();

    std::array<IScsiTarget *, kMaxIds>  m_targets      = {};
    const uint64_t                    * m_clock        = nullptr;
    ScsiInitiatorLines                  m_initiator;
    IScsiTarget                       * m_selected     = nullptr;
    ScsiPhase                           m_phase        = ScsiPhase::BusFree;
    bool                                m_targetBsy    = false;
    bool                                m_req          = false;
    uint64_t                            m_reqAtCycle   = 0;
    bool                                m_msg          = false;
    bool                                m_cd           = false;
    bool                                m_io           = false;
    uint8_t                                m_targetData   = 0;
    std::vector<uint8_t>                   m_buffer;
    size_t                              m_index        = 0;
    size_t                              m_expected     = 0;
    uint8_t                                m_status       = 0;
    std::vector<uint8_t>                   m_lastCommand;
    std::vector<uint8_t>                m_message;                         // MESSAGE OUT: the message so far
    ScsiPhase                           m_resume       = ScsiPhase::Command;  // the phase after the messages
    bool                                m_identified   = false;            // an IDENTIFY named m_lun
    uint8_t                             m_lun          = 0;
};

} // namespace pom2::scsi
