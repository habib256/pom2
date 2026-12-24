// SPDX-License-Identifier: MIT
// Copyright (c) 2024-2026 Robert Elmer. Adapted from Casso c57c591. See LICENSE.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace pom2::scsi {


//
//  ScsiStatus
//

enum class ScsiStatus : uint8_t
{
    Good           = 0x00,
    CheckCondition = 0x02,
    Busy           = 0x08,
};

//
//  ScsiCommandResult
//
//  What a target does with a command: the bytes it returns in the data in
//  phase, or the number it takes in the data out phase, the status it
//  returns when there is no data out, and how long the command takes before
//  its first byte or its status, in CPU cycles.
//

struct ScsiCommandResult
{
    ScsiStatus         status        = ScsiStatus::Good;
    std::vector<uint8_t>  dataIn;
    size_t             dataOutLength = 0;
    uint64_t           delayCycles   = 0;
};

//
//  IScsiTarget
//
//  A SCSI target's interface to the bus. The bus runs the phases and the
//  handshake; the target executes commands.
//

class IScsiTarget
{
public:
    virtual ~IScsiTarget() = default;

    virtual int   GetScsiId    () const = 0;

    //  False for a target that does not answer selection, such as a drive
    //  with no image.
    virtual bool  IsSelectable () const = 0;

    //  `lun` is the logical unit the command is for: IDENTIFY's, or the CDB's.
    virtual void  BeginCommand  (const std::vector<uint8_t>& cdb, int lun, uint64_t now, ScsiCommandResult & outResult) = 0;

    //  The bytes of the data out phase of command `cdb`, once all have
    //  arrived. Returns the status, and the delay before it in
    //  `outDelayCycles`.
    virtual ScsiStatus  FinishDataOut (const std::vector<uint8_t>& cdb, const std::vector<uint8_t>& data, uint64_t now, uint64_t & outDelayCycles) = 0;

    //  An ABORT message for the unit IDENTIFY named: what it was doing, its
    //  data and its sense data are dropped. No status follows.
    virtual void  AbortCommand (int lun) = 0;

    //  The bus's RST line, a BUS DEVICE RESET message, or a power cycle.
    virtual void  ResetTarget () = 0;
};

} // namespace pom2::scsi
