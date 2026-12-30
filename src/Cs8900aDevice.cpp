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

// Cs8900aDevice — port of [D] MAME `src/devices/machine/cs8900a.cpp` @ mame0289
// (GPL-2.0+; Rhett Aultman, from Spiro Trikaliotis' VICE model). See the
// header for the chip overview; every function below carries the MAME
// line range it mirrors.

#include "Cs8900aDevice.h"
#include "HostIoEpoch.h"
#include "SlotPeripheral.h"   // pom2::putReplayWitnessHash

#include <algorithm>
#include <cstring>

namespace pom2 {
namespace {

// ── PacketPage register addresses ([D] MAME `cs8900a.cpp:146-201 @ mame0289`) ────
// [B] Cirrus Logic DS271F2 Table 13 pp. 42-43 (text layer). TxCMD/TxLength
// at $0144/$0146, LAF/IA at $0150/$0158, RX status/length/data at
// $0400/$0402/$0404 and TX data at $0A00.
// Only the subset the model actually decodes is named here; the reserved
// ranges are handled by address arithmetic in read/writeRegister.
enum PpAddr : uint16_t {
    kPpProductId     = 0x0000,
    kPpIoBase        = 0x0020,
    kPpIntNo         = 0x0022,
    kPpDmaChan       = 0x0024,
    kPpConfCtrl      = 0x0100,
    kPpCcRxCfg       = 0x0102,
    kPpCcRxCtl       = 0x0104,
    kPpCcTxCfg       = 0x0106,
    kPpCcTxCmd       = 0x0108,
    kPpCcBufCfg      = 0x010A,
    kPpCcLineCtl     = 0x0112,
    kPpCcSelfCtl     = 0x0114,
    kPpCcBusCtl      = 0x0116,
    kPpCcTestCtl     = 0x0118,
    kPpSeIsq         = 0x0120,
    kPpSeRxEvent     = 0x0124,
    kPpSeTxEvent     = 0x0128,
    kPpSeBufEvent    = 0x012C,
    kPpSeRxMiss      = 0x0130,
    kPpSeTxCol       = 0x0132,
    kPpSeLineSt      = 0x0134,
    kPpSeSelfSt      = 0x0136,
    kPpSeBusSt       = 0x0138,
    kPpSeTdr         = 0x013C,
    kPpTxCmd         = 0x0144,
    kPpTxLength      = 0x0146,
    kPpLogAddrFilter = 0x0150,
    kPpMacAddr       = 0x0158,
    kPpRxStatus      = 0x0400,
    kPpRxLength      = 0x0402,
    kPpRxFrameLoc    = 0x0404,
    kPpTxFrameLoc    = 0x0A00,
};

// I/O-space register bases ([D] MAME `cs8900a.cpp:61-70 @ mame0289`).
// [B] DS271F2 Table 18 p. 75 (text layer) gives all eight word offsets.
enum IoAddr : uint8_t {
    kIoRxTxData   = 0x00,
    kIoRxTxData2  = 0x02,
    kIoTxCmd      = 0x04,
    kIoTxLength   = 0x06,
    kIoIntStQueue = 0x08,
    kIoPpPtr      = 0x0A,
    kIoPpData     = 0x0C,
    kIoPpData2    = 0x0E,
};

/// Event-register bits. The low 6 bits of every status register are its own
/// register number (the chip forces them), so the EVENTS start at bit 6.
/// [B] DS271F5 §4.4.10 p.57 (page image): TxEvent bit 8 = TxOK.
constexpr uint16_t kTxEventTxOk    = 0x0100;
/// [B] DS271F5 §4.4.13 p.60: BufEvent bit A ($0400) RxMiss, bit 9 ($0200)
/// TxUnderrun. The $1000/$2000 overflow flags are Linux cs89x0.h's;
/// DS271F5's BufEvent leaves bits C-D blank. Raising $0200 for a missed
/// frame told the driver the transmitter had starved.
constexpr uint16_t kBufEventRxMiss = 0x0400;
/// [B] DS271F2 §4.4.12-13 pp. 59-60 (page images): SWint-X, bit 6 of BufCFG,
/// and SWint, bit 6 of BufEvent.
constexpr uint16_t kBufEventSwInt  = 0x0040;
/// [B] DS271F2 §4.4.3.1 p. 50 (page image): Skip_1, RESET, ResetRxDMA and
/// SWint-X are bit 6 of their registers; "Act-Once bits are always read as
/// clear".
constexpr uint16_t kActOnceBit     = 0x0040;
/// [B] DS271F2 p. 107 (page image): TxEvent bit F, 16coll.
constexpr uint16_t kTxEvent16Coll  = 0x8000;
/// [B] DS271F2 §4.4.22 p. 67 (page image): TestCTL bits 9 and E.
constexpr uint16_t kTestCtlEndecLoop = 0x0200;
constexpr uint16_t kTestCtlFdx       = 0x4000;
/// [B] DS271F2 §4.4 Fig. 16 p. 49 (page image). Bits 0-5 identify the
/// register. Only bits 6-15 can represent pending events.
constexpr uint16_t kEventBitsMask  = 0xFFC0;

// [D] MAME `cs8900a.cpp:210-220 @ mame0289`
enum TxState : uint8_t { kTxIdle = 0, kTxGotCmd = 1, kTxGotLen = 2, kTxReadBusSt = 3 };
enum RxState : uint8_t { kRxIdle = 0, kRxGotFrame = 1 };

// [D] MAME `cs8900a.cpp:222-226 @ mame0289`
// [B] DS271F2 Fig. 18 p. 76 (page image). Bits 0-11 hold the address,
// bit F enables auto-increment to the next word. See autoIncrementPpPtr for
// the separate question of a single byte access.
constexpr uint16_t kPpPtrAutoIncrFlag = 0x8000;
constexpr uint16_t kPpPtrFlagMask     = 0xF000;
constexpr uint16_t kPpPtrAddrMask     = 0x0FFF;

// [B] DS271F2 Table 36 p. 106, § 4.4.6 p. 54 (Runt < 64, Extradata > 1518, < 8 discarded):
// transmit limits count the frame as the guest supplies it; receive ones count the FCS, not here.
constexpr int kMaxTxLength = 1518;
// [B] DS271F5 §4.5.1 p.69, Table 34 p.101 and Table 36 note 9 p.106: TxLength
// < 3 is not sent; but §4.5.2 p.70 says "must be >3" and Table 36's column reads
// "3 < TxLength". [F] TxLength == 3 on silicon. [D] MAME cs8900a.cpp:205
// @ mame0289 uses 4.
constexpr int kMinTxLength = 3;
constexpr int kMaxRxLength = 1514;
constexpr int kMinRxLength = 60;
constexpr int kAbsoluteMinRxLength = 4;

constexpr uint8_t  loByte(uint16_t x) { return static_cast<uint8_t>(x & 0xFF); }
constexpr uint8_t  hiByte(uint16_t x) { return static_cast<uint8_t>((x >> 8) & 0xFF); }
constexpr uint16_t loHiWord(uint8_t lo, uint8_t hi)
{
    return static_cast<uint16_t>(lo | (static_cast<uint16_t>(hi) << 8));
}

/// IEEE 802.3 CRC-32, the stand-in for MAME's
/// `util::crc32_creator::simple` used by the multicast hash filter
/// ([D] `cs8900a.cpp:465 @ mame0289`). Reflected, poly 0xEDB88320, init/final 0xFFFFFFFF.
uint32_t crc32Ieee(const uint8_t* data, size_t len)
{
    static const auto table = [] {   // built once, whichever thread asks first
        std::array<uint32_t, 256> t{};
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            t[i] = c;
        }
        return t;
    }();
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i)
        crc = table[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
    return crc ^ 0xFFFFFFFFu;
}

// Only internal loopback with InhibitCRC supplies the four wire
// octets. Callers have checked the eight-byte lower bound.
bool badFcs(const uint8_t* wire, size_t size)
{
    const uint32_t expected = crc32Ieee(wire, size - 4);
    for (unsigned i = 0; i < 4; ++i)
        if (wire[size - 4 + i] != static_cast<uint8_t>(expected >> (8 * i))) return true;
    return false;
}

// Snapshot blob framing — see SlotPeripheral::appendSnapshotState for why
// every card must tag its own magic + version.
constexpr uint32_t kSnapMagic   = 0x38393041;  // stored A 0 9 8 (putU32 is little-endian)
constexpr uint16_t kSnapVersion = 4;   // 4 adds counter reports to the ISQ flags

void putU16(std::vector<uint8_t>& out, uint16_t v)
{
    out.push_back(static_cast<uint8_t>(v & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
}
void putU32(std::vector<uint8_t>& out, uint32_t v)
{
    for (int i = 0; i < 4; ++i) out.push_back(static_cast<uint8_t>((v >> (8 * i)) & 0xFF));
}
void putU64(std::vector<uint8_t>& out, uint64_t v)
{
    for (int i = 0; i < 8; ++i) out.push_back(static_cast<uint8_t>((v >> (8 * i)) & 0xFF));
}
uint16_t getU16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
uint32_t getU32(const uint8_t* p)
{
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}
uint64_t getU64(const uint8_t* p)
{
    uint64_t v = 0;
    for (int i = 7; i >= 0; --i) v = (v << 8) | p[i];
    return v;
}

} // namespace

Cs8900aDevice::Cs8900aDevice()
    : packetPage_(kPacketPageSize, 0)
{
    // [D] MAME `cs8900a.cpp:377-400 @ mame0289` constructor initial values, then a reset.
    txBuffer_ = kPpTxFrameLoc;
    rxBuffer_ = kPpRxStatus;
    reset();
}

// ── PacketPage accessors ([D] MAME `cs8900a.cpp:99-144 @ mame0289`, de-macro'd + clamped) ───

uint8_t Cs8900aDevice::ppRead8(uint16_t addr) const
{
    return (addr < kPacketPageSize) ? packetPage_[addr] : 0;
}

uint16_t Cs8900aDevice::ppRead16(uint16_t addr) const
{
    if (addr + 1 >= kPacketPageSize) return 0;
    return static_cast<uint16_t>(packetPage_[addr] |
                                 (static_cast<uint16_t>(packetPage_[addr + 1]) << 8));
}

void Cs8900aDevice::ppWrite8(uint16_t addr, uint8_t v)
{
    if (addr < kPacketPageSize) packetPage_[addr] = v;
}

void Cs8900aDevice::ppWrite16(uint16_t addr, uint16_t v)
{
    if (addr + 1 >= kPacketPageSize) return;
    packetPage_[addr]     = loByte(v);
    packetPage_[addr + 1] = hiByte(v);
}

// ── Transceiver state ([D] MAME `cs8900a.cpp:249-284 @ mame0289`) ────────────────

void Cs8900aDevice::setTxStatus(bool ready, bool error)
{
    const uint16_t oldStatus = ppRead16(kPpSeBusSt);
    // Mask out TxBidErr and Rdy4TxNOW, then re-apply.
    uint16_t newStatus = static_cast<uint16_t>(oldStatus & ~0x180);
    if (ready) newStatus |= 0x100;    // Rdy4TxNOW
    if (error) newStatus |= 0x080;    // TxBidErr
    if (newStatus != oldStatus) ppWrite16(kPpSeBusSt, newStatus);
}

void Cs8900aDevice::setReceiver(bool enabled)
{
    rxEnabled_ = enabled;
    rxState_   = kRxIdle;
    rxEventReadMask_ = 3;
    isqStagedFrame_  = false;
}

void Cs8900aDevice::setTransmitter(bool enabled)
{
    txEnabled_ = enabled;
    txState_   = kTxIdle;
    setTxStatus(false, false);
}

// ── Reset ([D] MAME `cs8900a.cpp:286-342 @ mame0289`) ────────────────────────────

void Cs8900aDevice::reset()
{
    frameQueue_.clear();
    queueBytes_ = 0;
    // The RxMISS register goes back to zero below, so the delta it reports
    // has to start over with it; the lifetime total does not move.
    rxMissReported_ = framesMissed_;
    rxMissPending_ = txColPending_ = false;
    isqStagedFrame_ = false;

    ioRegs_.fill(0);
    std::fill(packetPage_.begin(), packetPage_.end(), 0);
    // The PacketPage Pointer is an I/O port, outside packetPage_. A bus or
    // software reset restores its signature value ([B] DS271F2 §3.3.3 p. 20: 3000h).
    packetPagePtr_ = 0x3000;
    ioRegs_[kIoPpPtr] = loByte(packetPagePtr_);
    ioRegs_[kIoPpPtr + 1] = hiByte(packetPagePtr_);

    // [B] DS271F5 §4.3.1 p.44: $0000-$0001 = 0E 63 (EISA $630E), $0002 = 00,
    // $0003 = revision (Rev D $09, Rev F $0A). [B] Cirrus AN205 REV2 (Aug
    // 2002) Q12: "Rev D is the current shipping version"; [D] MAME
    // cs8900a.cpp:297 @ mame0289 has Rev D too. [F] which revision the
    // Uthernet's IET8900 carries.
    ppWrite16(kPpProductId,     0x630E);
    ppWrite16(kPpProductId + 2, 0x0900);
    ppWrite16(kPpIoBase,   0x0300);
    ppWrite16(kPpIntNo,    0x0004);
    ppWrite16(kPpDmaChan,  0x0003);

    // Each control/status register carries its own register number in the
    // low 6 bits — the chip enforces it, and readRegister asserts on it.
    ppWrite16(kPpCcRxCfg,   0x0003);
    ppWrite16(kPpCcRxCtl,   0x0005);
    ppWrite16(kPpCcTxCfg,   0x0007);
    ppWrite16(kPpCcTxCmd,   0x0009);
    ppWrite16(kPpCcBufCfg,  0x000B);
    ppWrite16(kPpCcLineCtl, 0x0013);
    ppWrite16(kPpCcSelfCtl, 0x0015);
    ppWrite16(kPpCcBusCtl,  0x0017);
    ppWrite16(kPpCcTestCtl, 0x0019);

    ppWrite16(kPpSeIsq,      0x0000);
    ppWrite16(kPpSeRxEvent,  0x0004);
    ppWrite16(kPpSeTxEvent,  0x0008);
    ppWrite16(kPpSeBufEvent, 0x000C);
    ppWrite16(kPpSeRxMiss,   0x0010);
    ppWrite16(kPpSeTxCol,    0x0012);
    ppWrite16(kPpSeLineSt,   0x0014);
    ppWrite16(kPpSeSelfSt,   0x0016);
    ppWrite16(kPpSeBusSt,    0x0018);
    ppWrite16(kPpSeTdr,      0x001C);

    ppWrite16(kPpTxCmd,      0x0009);

    // [B] DS271F2 §4.4.19 p. 65: reset $0016, INITD (bit 7) set when
    // initialisation is done. Bit B, ELpresent, is set too, by inference
    // from three page images: IET8900 PB1 p. 2 leaves ELCS (pin 2)
    // unconnected; DS271F2 p. 15 gives that pin a weak pull-up; AN83REV3
    // p. 32: the chip samples ELCS at reset and, if it is not low, takes
    // external address decode logic to be present. EEDI is tied to GND, so
    // EEPROMpresent stays clear. Same value as [D] MAME cs8900a.cpp:328-330
    // @ mame0289. Not read on a real Uthernet.
    ppWrite16(kPpSeSelfSt,   0x0896);

    // The DECODED filter must follow the register, not just be remembered
    // alongside it. `recvControl_` was reloaded here and the six booleans it
    // decodes into were not, so every one of them survived a reset carrying
    // the previous configuration — and the write path only re-decodes when
    // CC_RXCTL CHANGES, so a driver that reset the chip and then wrote back
    // the same RxCTL value it had before never re-decoded at all. A card left
    // promiscuous by one driver stayed promiscuous for the next one.
    decodeReceiveControl(ppRead16(kPpCcRxCtl));

    // ...and the multicast hash mask is the SAME defect one member over. The
    // Logical Address Filter lives at PacketPage $0150-$0157, which the
    // `std::fill` above has just zeroed, but `hashMask_` is the DECODED copy
    // `shouldAccept` actually tests and it is only ever rebuilt from a LAF
    // BYTE WRITE (see kPpLogAddrFilter in writeRegister). So a reset left the
    // guest reading "no multicast groups" from $0150 while the chip went on
    // accepting every group the previous driver had programmed — and a driver
    // that wants none never writes the LAF at all, so nothing ever cleared it.
    hashMask_.fill(0);

    // The Individual Address is put back as it was.
    // [B] CS8900A data sheet DS271F4 § 4.6.2 p. 71: with no EEPROM to load
    //     it from, "after a reset this register is undefined, and the
    //     driver must write an address to this register"; [B] IET8900 PB1
    //     p. 2: the Uthernet's module ties EEDI to GND — no EEPROM.
    // [F] Keeping it is POM2's stand-in for "undefined". [E] The claim
    //     behind it — "real HW: keeps the last set address", MAME
    //     cs8900a.cpp:334-337 @ mame0289, inherited from VICE — names no
    //     measurement and no card. Settled by: write an IA, set SelfCTL
    //     ($0114) bit 6 (RESET), read $0158-$015D back on a real card, then
    //     the same across a Ctrl-Reset
    //     (docs/measurement_disk_plan.md § 1). A power cycle re-stamps the
    //     card's configured address instead (UthernetCard::onPowerCycle).
    for (int i = 0; i < 6; ++i)
        ppWrite8(static_cast<uint16_t>(kPpMacAddr + i), mac_[static_cast<size_t>(i)]);

    setTransmitter(false);
    setReceiver(false);
}

void Cs8900aDevice::setMacAddress(const std::array<uint8_t, 6>& mac)
{
    mac_ = mac;
    for (int i = 0; i < 6; ++i)
        ppWrite8(static_cast<uint16_t>(kPpMacAddr + i), mac_[static_cast<size_t>(i)]);
}

// `cs8900a.cpp:802-814 @ mame0289` — CC_RXCTL decode, [B] DS271F5 §4.4.8 p.56.
void Cs8900aDevice::decodeReceiveControl(uint16_t content)
{
    recvBroadcast_   = (content & 0x0800) != 0;
    recvMac_         = (content & 0x0400) != 0;
    recvMulticast_   = (content & 0x0200) != 0;
    recvCorrect_     = (content & 0x0100) != 0;
    recvPromiscuous_ = (content & 0x0080) != 0;
    recvHashFilter_  = (content & 0x0040) != 0;
    recvControl_     = content;
}

// ── Address filter ([D] MAME `cs8900a.cpp:410-489 @ mame0289`) ───────────────────

bool Cs8900aDevice::shouldAccept(const uint8_t* buffer, int length, bool crcError,
                                 bool* hashed, int* hashIndex, bool* correctMac,
                                 bool* broadcast, bool* multicast) const
{
    *hashed = false; *hashIndex = 0; *correctMac = false;
    *broadcast = false; *multicast = false;

    // RxCTL has a second, independent acceptance filter for frame status.
    // [B] DS271F2 §4.4.8. CRCerrorA and RuntA gate their own
    // errors. A bad CRC cannot pass merely because RxOKA is set.
    if (crcError && !(recvControl_ & 0x1000)) return false;
    if (length < kMinRxLength) {
        if ((recvControl_ & 0x2000) == 0) return false;
    } else if (length > kMaxRxLength) {
        if ((recvControl_ & 0x4000) == 0) return false;
    } else if (!crcError && !recvCorrect_) {
        return false;
    }

    // A truncated destination address can only pass in promiscuous mode.
    if (length < 6) return recvPromiscuous_;

    if (std::memcmp(buffer, mac_.data(), 6) == 0) {
        *correctMac = true;
        // [B] DS271F2 §5.2.12.1 p. 88 sets Hashed on a LAF match.
        // §4.4.7 p. 55 gates IAHash separately with IAHashA. Table 26
        // p. 89 shows both set for an individual hash hit. Apply the
        // specific bit rule even when IndividualA alone admits the DA.
        if ((recvMac_ || recvPromiscuous_) && (buffer[0] & 0x01)) return true;
    }

    static const uint8_t kBroadcast[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
    if (std::memcmp(buffer, kBroadcast, 6) == 0) {
        *broadcast = true;
        // [B] DS271F4 Table 26 note 6 p. 89 (page image): a broadcast is taken
        // through the hash filter only with this exact LAF (bit 47 alone) and
        // RxCTL (IAHashA, RxOKA, MulticastA, IndividualA, BroadcastA).
        *hashed = hashMask_[0] == 0 && hashMask_[1] == 0x00008000u &&
                  recvControl_ == 0x0F45;
        return recvBroadcast_ || recvPromiscuous_;
    }

    // [B] DS271F5 §5.2.12.1 p.88 + Fig. 23 p.89 (page image): the six MSBs
    // of the DA's CRC index the LAF. This form puts FF..FF and 03-00-00-00-
    // 00-01 at LAF bit 47, as Table 26 note 6 p.89 says.
    const int hashReg = static_cast<int>((~crc32Ieee(buffer, 6) >> 26) & 0x3F);
    *hashed = (hashMask_[(hashReg >= 32) ? 1 : 0] & (1u << (hashReg & 0x1F))) != 0;

    if (*hashed) {
        *hashIndex = hashReg;
        // [B] DS271F5 Table 25 p.88 (DA[0]=1 multicast) and §5.2.12.1 p.88
        // (index in bits A-F). [D] MAME cs8900a.cpp:473/:566 @ mame0289 test
        // bit 7 and shift by 9; both contradict the sheet: do not align.
        if (buffer[0] & 0x01) {
            *multicast = true;
            return recvMulticast_ || recvPromiscuous_;
        }
        return recvHashFilter_ || recvPromiscuous_ || (*correctMac && recvMac_);
    }

    return recvPromiscuous_ || (*correctMac && recvMac_);
}

// ── Frame reception ([D] MAME `cs8900a.cpp:491-618 @ mame0289`) ──────────────────

uint16_t Cs8900aDevice::receiveFrame()
{
    uint16_t retVal = 0x0004;   // RxEvent's own register number
    uint8_t buffer[kMaxRxLength + 4];

    if (!frameQueue_.empty()) {
        QueuedFrame frame = std::move(frameQueue_.front());
        frameQueue_.pop_front();
        pom2::noteHostExchange();             // a received frame is taken (HostIoEpoch.h)
        queueBytes_ -= std::min(queueBytes_, frame.bytes.size());
        // Keep the true length for the status word: MAME computes the
        // Extradata bit (0x4000) from the pre-clamp length and discards
        // the octets beyond MAX_RXLEN afterwards. Clamping first made the
        // bit dead code.
        const int rawLen = static_cast<int>(frame.bytes.size()) - (frame.withFcs ? 4 : 0);
        int len = rawLen;
        if (len > kMaxRxLength) len = kMaxRxLength;
        std::memcpy(buffer, frame.bytes.data(), static_cast<size_t>(len));

        const bool crcError = frame.withFcs && badFcs(frame.bytes.data(), frame.bytes.size());

        const bool rxOk = !crcError && len >= kMinRxLength &&
                          rawLen <= kMaxRxLength;
        if (rxOk) retVal |= 0x0100;

        // [B] DS271F5 §4.4.7 p.55 (page image): IAHash iff IAHashA (RxCTL
        // bit 6) and Hashed; IndividualAdr iff RxOK and IndividualA (bit A);
        // Broadcast iff RxOK and BroadcastA (bit B). Table 26 p.89: a
        // multicast hash match has IAHash 0. So promiscuous mode alone sets
        // none of them, and a runt to the IA reads Runt without IndividualAdr.
        // [B] DS271F2 §§5.2.5–7, 5.2.12.1 pp. 85, 88. The status goes
        // with the received frame. Reprogramming the filter while it
        // waits for the host cannot reclassify it.
        // A hashed broadcast keeps the normal form with Hashed set: [B] DS271F4
        // §5.2.13 p. 89, bits F-A = 02h, which is the Broadcast bit.
        if (frame.broadcast && frame.hashed && rxOk) {
            retVal |= 0x0A00;
        } else if (frame.hashed && rxOk) {
            // Hashed is bit 9, the six-bit table index bits A-F.
            retVal |= 0x0200;
            if (frame.iaHash) retVal |= 0x0040;
            retVal |= static_cast<uint16_t>((frame.hashIndex & 0x3F) << 10);
        } else {
            retVal |= (rxOk && frame.correctMac) ? 0x0400 : 0;
            retVal |= (rxOk && frame.broadcast)  ? 0x0800 : 0;
            retVal |= crcError   ? 0x1000 : 0;
            retVal |= (len    < kMinRxLength) ? 0x2000 : 0;
            retVal |= (rawLen > kMaxRxLength) ? 0x4000 : 0;
        }

        // The backend strips the FCS. BufferCRC asks the chip to expose it
        // in the receive buffer and count it in RxLength, so reconstruct the
        // IEEE CRC from the complete host frame before staging the payload.
        if (frame.bufferCrc && frame.withFcs) {
            std::memcpy(buffer + len, frame.bytes.data() + rawLen, 4);
            len += 4;
        } else if (frame.bufferCrc) {
            const uint32_t crc = crc32Ieee(frame.bytes.data(), frame.bytes.size());
            for (int i = 0; i < 4; ++i)
                buffer[len++] = static_cast<uint8_t>(crc >> (i * 8));
        }

        ppWrite16(kPpRxLength, static_cast<uint16_t>(len));
        for (int i = 0; i < len; ++i)
            ppWrite8(static_cast<uint16_t>(kPpRxFrameLoc + i), buffer[i]);

        // Reads start at RxStatus, then RxLength, then the payload
        // ([B] DS271F2 §4.10.9 p. 77, page image).
        rxBuffer_ = kPpRxStatus;
        rxLength_ = static_cast<uint16_t>(len);
        rxCount_  = 0;
        rxState_  = kRxGotFrame;
        ++framesReceived_;
    }

    return retVal;
}

void Cs8900aDevice::pumpBackend()
{
    if (!backend_) return;

    uint8_t buf[kMaxEthFrame];
    // Bounded per call so a busy link can't stall the CPU thread inside
    // one advanceCycles(); leftovers are picked up on the next tick.
    for (int i = 0; i < 32; ++i) {
        const int len = backend_->receive(buf, sizeof(buf));
        if (len <= 0) break;

        // LineCTL.SerRxON gates the physical receiver. Consume and discard
        // packets seen while it is clear; leaving them in the host backend
        // would replay pre-enable traffic when the guest turns reception on.
        // ENDECloop disconnects the receiver from the wire as well.
        if ((ppRead16(kPpCcTestCtl) & kTestCtlEndecLoop) != 0) continue;
        acceptArrival(buf, len);
    }
}

// One frame at the decoder: from the wire, or the chip's own (ENDECloop).
void Cs8900aDevice::acceptArrival(const uint8_t* buf, int len, bool withFcs)
{
    if (!rxEnabled_) return;

    // Pre-filter exactly as MAME's recv_start_cb does
    // ([D] `cs8900a.cpp:1483-1512 @ mame0289`) so rejected traffic never queues.
    bool hashed = false, correctMac = false, broadcast = false, multicast = false;
    int  hashIndex = 0;
    // The absolute eight-byte wire minimum includes four FCS bytes.
    const int payload = len - (withFcs ? 4 : 0);
    if (payload < kAbsoluteMinRxLength ||
        !shouldAccept(buf, payload, withFcs && badFcs(buf, len), &hashed, &hashIndex,
                      &correctMac, &broadcast, &multicast)) {
        ++framesFiltered_;
        return;
    }

    // Out of buffer memory: the chip drops the frame ARRIVING and counts
    // it. It cannot do anything else — the frames already queued are in
    // the buffer it has no more of. Dropping the OLDEST (what the entry
    // cap did) replays packets whose senders timed out minutes ago and
    // reorders every stream on the link.
    if (queueBytes_ + static_cast<size_t>(len) > kMaxFrameQueueBytes ||
        frameQueue_.size() >= kMaxFrameQueue) {
        noteMissedFrame();
        return;
    }
    queueBytes_ += static_cast<size_t>(len);
    // The status bits follow the filter as it stood at arrival
    // ([B] DS271F5 §4.4.7 p.55: IndividualA, BroadcastA).
    frameQueue_.push_back({ std::vector<uint8_t>(buf, buf + len),
                            hashed, hashIndex, correctMac && recvMac_,
                            broadcast && recvBroadcast_,
                            multicast,
                            (ppRead16(kPpCcRxCfg) & 0x0800) != 0,
                            hashed && !multicast && !broadcast && recvHashFilter_, withFcs });
}

// [B] DS271F5 §4.4.14 p.61 "RxMISS": a 10-bit counter of frames the receiver
// had no buffer for, in bits 6-15 with the register's own number in the low
// 6, and §4.4.13 p.60 "BufEvent": the RxMiss bit says the counter moved. Without either, a guest losing traffic to a full ring saw a
// perfectly healthy card and no explanation.
void Cs8900aDevice::noteMissedFrame()
{
    ++framesMissed_;
    // SINCE THE LAST READ, not since power-on: RxMISS clears when the guest
    // reads it (§4.4.14 p.61), so the register counts the delta while
    // `framesMissed_` keeps the lifetime total the status panel shows. Ten
    // bits: after 3FFh it "starts over" ([B] DS271F5 §4.4.14 p.61).
    const auto count = static_cast<uint16_t>((framesMissed_ - rxMissReported_) & 0x3FF);
    ppWrite16(kPpSeRxMiss, static_cast<uint16_t>((count << 6) | 0x0010));
    if (count == 0x200 && (ppRead16(kPpCcBufCfg) & 0x2000)) rxMissPending_ = true;
    ppWrite16(kPpSeBufEvent,
              static_cast<uint16_t>(ppRead16(kPpSeBufEvent) | kBufEventRxMiss));
}

// ── TX / RX data windows ([D] MAME `cs8900a.cpp:641-765 @ mame0289`) ─────────────

void Cs8900aDevice::writeTxBuffer(uint8_t value, bool oddAddress)
{
    if (txState_ != kTxReadBusSt) {
        // Write without a completed TxCMD/TxLength/BusST handshake.
        // Re-assert the "not ready" status (matters when a < 3 byte
        // transmit was started).
        setTxStatus(false, false);
        return;
    }

    // Bytes always land low-then-high into the transmit staging area.
    uint16_t addr = txBuffer_;
    if (oddAddress) {
        ++addr;
        txBuffer_ = static_cast<uint16_t>(txBuffer_ + 2);
    }
    ++txCount_;
    ppWrite8(addr, value);

    if (txCount_ != txLength_) return;

    // The register path bounds TxLength to 3..1518, but a restored
    // snapshot is untrusted input: re-check against the staging area so
    // no backend is ever handed a length past the PacketPage buffer.
    const bool lengthUsable =
        txLength_ >= kMinTxLength && txLength_ <= kMaxEthFrame &&
        static_cast<size_t>(kPpTxFrameLoc) + txLength_ <= packetPage_.size();

    if (txEnabled_ && lengthUsable) {
        // [B] DS271F5 §4.4.10 p.57: TxEvent bit 8 TxOK. [D] Neither MAME
        // cs8900a.cpp @ mame0289 (:641-701) nor AppleWin Uthernet1.cpp
        // @ 0aee064a ever raises TxOK; POM2 does, gated on the transmitter
        // (SerTxON), not on a host transport.
        // [F] TxOK with no backend is POM2's own choice: it keeps a driver
        // that waits for TxOK from hanging on a machine with no network.
        // [B] DS271F2 § 4.4.22 p. 67 (page image): LinkOK = 0 with DisableLT
        // = 0 is "No packet transmission or reception allowed" (also
        // § 5.6.2.1 p. 100). The sheet does not say what TxEvent then shows.
        // Settled by: a transmit with the cable out on a real Uthernet.
        uint16_t event = kTxEventTxOk;
        const uint16_t testCtl = ppRead16(kPpCcTestCtl);
        if ((testCtl & kTestCtlEndecLoop) != 0) {
            // [B] DS271F2 §4.4.22 p. 67 and Table 37 p. 107 (page images):
            // the encoder feeds the decoder and the transmitters are off, so
            // nothing reaches the network. With FDX the frame is received;
            // without it every try collides. On the AUI
            // (Table 38) the frame is received. [F] AUIonly with AUIloop
            // clear is in neither table.
            const bool aui = (ppRead16(kPpCcLineCtl) & 0x0100) != 0;
            if ((testCtl & kTestCtlFdx) != 0 || aui) {
                const auto frame = outgoingFrame(true);
                acceptArrival(frame.data(), static_cast<int>(frame.size()),
                              (ppRead16(kPpCcTxCmd) & 0x1000) != 0);
            } else {
                // [B] DS271F2 §3.9.5.5, §§4.4.10–11, Table 37. Onecoll
                // cancels retransmission. Otherwise the 16th collision
                // sets bit F, beyond the four-bit count in bits B–E.
                const bool once = (ppRead16(kPpCcTxCmd) & 0x0200) != 0;
                event = once ? 0x0800 : kTxEvent16Coll;
                const unsigned before = ppRead16(kPpSeTxCol) >> 6;
                const unsigned after = before + (once ? 1 : 16);
                if (before < 512 && after >= 512 && (ppRead16(kPpCcBufCfg) & 0x1000))
                    txColPending_ = true;
                ppWrite16(kPpSeTxCol, static_cast<uint16_t>(((after & 0x3FF) << 6) | 0x12));
            }
        } else if (backend_) {
            pom2::noteHostIo();         // a frame leaves for the network (HostIoEpoch.h)
            // A Step Back replay sends nothing: counted above, the frame
            // gives the replay up; an exact one never gets here (HostIoEpoch.h).
            if (!pom2::HostReplayMute::active()) {
                const std::vector<uint8_t> frame = outgoingFrame();
                backend_->transmit(frame.data(), static_cast<int>(frame.size()));
            }
            ++framesSent_;
        }
        // [B] DS271F4 §4.4.10 pp. 57-58 (page images): "the event status of the
        // last packet transmitted", and TxOK needs 16coll clear: replaced, not ORed.
        ppWrite16(kPpSeTxEvent, static_cast<uint16_t>(0x0008 | event));
    }
    // Whether or not it went out, the transmitter returns to idle.
    txState_ = kTxIdle;
    setTxStatus(false, false);
}

// Pad the staged transmit frame. txLength_ was checked by the caller.
std::vector<uint8_t> Cs8900aDevice::outgoingFrame(bool internal) const
{
    const uint16_t txCmd = ppRead16(kPpCcTxCmd);
    // [B] DS271F2 § 5.6.11 Table 36 p. 106 (page image): with InhibitCRC
    // (bit C) the chip appends no CRC, so the host's last four bytes
    // are the FCS. Keep them for ENDEC, including on runts. [F] Host
    // backends still receive a short malformed frame as written.
    const int fcs = !internal && (txCmd & 0x1000) != 0 && txLength_ >= 64 ? 4 : 0;
    const uint8_t* start = &packetPage_[kPpTxFrameLoc];
    std::vector<uint8_t> frame(start, start + (txLength_ - fcs));
    // Unless TxPadDis is set, the chip pads short host frames to 60 bytes
    // before appending the CRC ([B] DS271F2 §4.4.11 p. 59, page image).
    if ((txCmd & 0x2000) == 0 && txLength_ < 60) frame.resize(60, 0);
    return frame;
}

uint8_t Cs8900aDevice::readRxBuffer(bool oddAddress)
{
    // [D] MAME cs8900a.cpp:703-711 @ mame0289 returns zero with no frame
    // staged; its "always reads zero on HW" names no measurement. [F] silicon.
    // Against it: an eCos user's card (16-bit bus, ecos-discuss 2004-05,
    // msg00066 / msg00072) sometimes gave RxStatus $0004, RxLength 0 here. Why
    // it had no frame was not found. Settled by: read $C0n1/0 twice, no frame.
    if (rxState_ != kRxGotFrame) return 0;

    // [B] Cirrus AN181 REV1 (Jan 2000) p.2, 8-bit mode: RxStatus and RxLength
    // high byte ($C0n1) first, then low; frame data low then high. [D] MAME
    // cs8900a.cpp:715-726 @ mame0289 (VICE's order). [C] IP65
    // drivers/cs8900a.s:380-386 @ 25a9c5aa reads them H then L.
    // The pointer advances on the even (low) half for the two status words
    // and on the *following* even half inside the payload.
    uint16_t addr = oddAddress ? 1 : 0;
    uint8_t  value;

    if (rxCount_ < 4) {
        addr = static_cast<uint16_t>(addr + rxBuffer_);
        value = ppRead8(addr);
        ++rxCount_;
        if (!oddAddress) rxBuffer_ = static_cast<uint16_t>(rxBuffer_ + 2);
    } else {
        // Advance before the read, but not for the first payload word.
        if ((rxCount_ >= 6) && !oddAddress)
            rxBuffer_ = static_cast<uint16_t>(rxBuffer_ + 2);
        addr = static_cast<uint16_t>(addr + rxBuffer_);
        value = ppRead8(addr);
        ++rxCount_;
    }

    // +4 = the RxStatus and RxLength words that precede the payload. A frame
    // read out is no longer the ISQ's to re-announce at the next RxEvent read.
    if (rxCount_ >= rxLength_ + 4) { rxState_ = kRxIdle; isqStagedFrame_ = false; }

    return value;
}

// ── Register side effects ([D] MAME `cs8900a.cpp:773-1007 @ mame0289`) ───────────

void Cs8900aDevice::freeCommittedFrame()
{
    if (rxState_ != kRxGotFrame) return;
    rxState_  = kRxIdle;
    rxBuffer_ = kPpRxStatus;
    rxCount_  = 0;
    rxLength_ = 0;
    isqStagedFrame_ = false;
}

void Cs8900aDevice::sideEffectsWritePp(uint16_t ppAddress, bool oddAddress)
{
    const uint16_t content = ppRead16(ppAddress);

    switch (ppAddress) {
    case kPpCcRxCfg:
        // Skip_1 frees the committed receive frame ([B] DS271F2 §4.4.6 p. 54,
        // §5.2.5 p. 85). A frame still waiting in the queue is not committed.
        if (content & kActOnceBit) {
            freeCommittedFrame();
            ppWrite16(ppAddress, static_cast<uint16_t>(content & ~kActOnceBit));
        }
        break;

    case kPpCcBufCfg:
        // SWint-X: the host asks for an interrupt. [B] DS271F2 §4.4.12 p. 59
        // (page image): the chip "sets the SWint (Register C, BufEvent, Bit
        // 6) bit" at once. Like ResetRxDMA below it acts on the byte that
        // holds it: a high-byte write carries the cached low byte along.
        if (content & kActOnceBit) {
            if (!oddAddress)
                ppWrite16(kPpSeBufEvent,
                          static_cast<uint16_t>(ppRead16(kPpSeBufEvent) | kBufEventSwInt));
            ppWrite16(ppAddress, static_cast<uint16_t>(content & ~kActOnceBit));
        }
        break;

    case kPpCcBusCtl:
        // ResetRxDMA. [B] DS271F2 §4.4.20 p. 66 (page image): "Clears all
        // internal receive buffers". The DMA it also stops is not on this card.
        if (content & kActOnceBit) {
            if (!oddAddress) {
                freeCommittedFrame();
                frameQueue_.clear();
                queueBytes_ = 0;
            }
            ppWrite16(ppAddress, static_cast<uint16_t>(content & ~kActOnceBit));
        }
        break;

    case kPpCcRxCtl:
        if (recvControl_ != content) decodeReceiveControl(content);
        break;

    case kPpCcLineCtl: {
        const bool enableTx = (content & 0x0080) == 0x0080;
        const bool enableRx = (content & 0x0040) == 0x0040;
        // Each bit gates its own half only.
        // [B] CS8900A data sheet DS271F2 (Jan 2004), page images: § 4.4.16
        // p. 62, SerRxON clear means "no subsequent receive packets"; p. 100
        // § 5.6.3 lets it change at any time; p. 85 § 5.2.5 lists the only
        // three ways a committed frame is freed (read whole, Skip_1, implied
        // skip). So the frame being read and those in the buffer stay.
        if (enableTx != txEnabled_) setTransmitter(enableTx);
        rxEnabled_ = enableRx;
        break;
    }

    case kPpCcSelfCtl:
        // RESET bit — full chip reset.
        if ((content & 0x40) == 0x40) reset();
        break;

    case kPpTxCmd:
        if (oddAddress) {
            const uint16_t txCommand = ppRead16(kPpTxCmd);
            // TxCmd status mirrors the last transmit command issued.
            ppWrite16(kPpCcTxCmd, txCommand);
            txState_ = kTxGotCmd;
            setTxStatus(false, false);
        }
        break;

    case kPpTxLength:
        // Either byte, until BusST is read. The length the chip sends is the
        // register as it stands when the host goes on to BusST, not a snapshot
        // taken at the high byte: A2osX's uthernet.drv writes the HIGH byte
        // first, then the low, and VICE's commit-on-odd (which this was
        // ported from) paired the new high byte with the previous frame's
        // low one — a 298-byte DHCP REQUEST left as 292, a 292-byte DISCOVER
        // as 256, so slirp never answered (2026-10-23). [D] AppleWin
        // Uthernet1.cpp:391-410 @ 0aee064a re-validates on every
        // byte and reads TxLength live when the frame fills; so does this.
        // A rejected value keeps the transmit command pending, so the second
        // byte can still make the length valid.
        if (txState_ == kTxGotCmd || txState_ == kTxGotLen) {
            const uint16_t txLength  = ppRead16(kPpTxLength);
            const uint16_t txCommand = ppRead16(kPpCcTxCmd);

            if (txLength < kMinTxLength) {
                // Too short: commit nothing. [B] DS271F2 § 4.4.21 p. 67 (page
                // image): TxBidErr "is not set when transmit frames are too
                // short".
                txState_ = kTxGotCmd;
                setTxStatus(true, false);
            } else if (txLength > kMaxTxLength ||
                       (txLength > kMaxTxLength - 4 && !(txCommand & 0x1000))) {
                // Too long (the -4 slack is the CRC the chip appends
                // unless the driver asked to supply its own).
                txState_ = kTxGotCmd;
                setTxStatus(false, true);
            } else {
                txBuffer_ = kPpTxFrameLoc;
                txCount_  = 0;
                txLength_ = txLength;
                txState_  = kTxGotLen;
                setTxStatus(true, false);
            }
        }
        break;

    case kPpLogAddrFilter:
    case kPpLogAddrFilter + 2:
    case kPpLogAddrFilter + 4:
    case kPpLogAddrFilter + 6: {
        const unsigned pos = 8u * static_cast<unsigned>(
            ppAddress - kPpLogAddrFilter + (oddAddress ? 1 : 0));
        uint32_t& word = hashMask_[(pos < 32) ? 0 : 1];
        const unsigned shift = pos & 31u;
        word &= ~(0xFFu << shift);
        word |= static_cast<uint32_t>(
            ppRead8(static_cast<uint16_t>(ppAddress + (oddAddress ? 1 : 0)))) << shift;
        break;
    }

    case kPpMacAddr:
    case kPpMacAddr + 2:
    case kPpMacAddr + 4: {
        const size_t idx = static_cast<size_t>(
            ppAddress - kPpMacAddr + (oddAddress ? 1 : 0));
        if (idx < mac_.size())
            mac_[idx] = ppRead8(static_cast<uint16_t>(ppAddress + (oddAddress ? 1 : 0)));
        break;
    }

    default:
        break;
    }
}

// [B] DS271F5 §4.4.5 p.53, §5.1 p.78 (page images) "Interrupt Status Queue":
// a WINDOW on the next pending event register; reading it has the same
// effect as reading that register. A driver reads $C0n8/9 until it gets 0.
// [B] AN181 REV1 p.2: in 8-bit mode the host polls RxEvent and interrupts
// are unsupported. [B] AN205 REV2 (Aug 2002) Q1: in 8-bit mode they "might
// appear to work for a while but will eventually fail". [F] when the ISQ
// stops; POM2's never does, for the drivers that read it.
//
// [B] DS271F5 §5.1 p.78: ISQ priority RxEvent, TxEvent, BufEvent, RxMISS,
// TxCOL; the last two only on a counter overflow (1FFh→200h, MissOvfloiE /
// TxColOvfiE, §4.4.12 p.60). One report per counter, cleared by its
// direct read or its ISQ read. The counter keeps counting in the meantime.
//
// [B] DS271F5 §5.1 p.78: an event is mapped into the ISQ only when it
// "triggers an enabled interrupt" — TxEvent's bits by TxCFG (§4.4.9 p.57,
// TxOKiE = bit 8), BufEvent's by BufCFG (Table 16 p.52, RxMissiE = bit A),
// except AnycolliE, which covers every collision count (§4.4.10).
// Ungated, the ISQ's read-to-clear robbed a driver that polls
// TxEvent or BufEvent directly. RxEvent stays ungated (an ISQ-only driver
// that never sets RxOKiE still receives): [F] POM2's own choice, and the
// 8-bit caveat above applies to all five reports.
void Cs8900aDevice::latchInterruptStatusQueue()
{
    uint16_t value = 0x0000;

    // RxEvent first, whenever a frame is waiting. With one still staged
    // and half read, this is an "implied Skip" ([B] DS271F2 §5.2.5 p. 85: "The
    // host reads part of the frame and then reads the RxEvent register (Register 5),
    // either directly or through the ISQ, and learns of another receive
    // frame"): the committed frame is freed and the next one reported.
    // Holding the ISQ back instead hid every queued frame behind one a
    // driver had dropped half-read, and an ISQ-only driver never received
    // again.
    // SerRxON is not asked: it stops arrivals, not frames already buffered.
    if (!frameQueue_.empty()) {
        const uint64_t receivedBefore = framesReceived_;
        const uint16_t rx = receiveFrame();
        ppWrite16(kPpRxStatus,  rx);
        ppWrite16(kPpSeRxEvent, rx);
        // An accepted runt or CRC/length-error frame is still a receive
        // event. Inspect whether a frame was staged, rather than RxOK or
        // status bits whose positions overlap the hash-index format.
        if (framesReceived_ != receivedBefore) {
            value = rx;
            // The ISQ read IS the RxEvent read. [B] DS271F4 §5.1 p. 78 (page
            // image): "Each time the host reads the ISQ, the bits in the
            // corresponding register are cleared". So a direct RxEvent read
            // after it learns of the NEXT frame, an implied skip, or reads
            // $0004. Until 2026-12-25 POM2 answered again for this frame. [B]
            // AN83REV3 p. 5: after such an ISQ read, read the frame or skip it. The
            // drivers written for the chip (Linux, NetBSD, eCos) go straight
            // to the frame. RxStatus still shows it.
            ppWrite16(kPpSeRxEvent, 0x0004);
            isqStagedFrame_  = false;
            rxEventReadMask_ = 3;
        }
    }

    // Then TxEvent, then BufEvent, each only through its enables (see
    // above). Reading either through the queue clears it, so the driver's
    // loop makes progress and terminates.
    if (value == 0) {
        const uint16_t tx = ppRead16(kPpSeTxEvent);
        const uint16_t cfg = ppRead16(kPpCcTxCfg);
        // TxCFG bits C–E are reserved. AnycolliE also covers 16coll.
        if ((tx & cfg & 0x87C0) || ((tx & 0xF800) && (cfg & 0x0800))) {
            value = tx;
            ppWrite16(kPpSeTxEvent, 0x0008);   // back to its register number
        }
    }
    if (value == 0) {
        const uint16_t buf = ppRead16(kPpSeBufEvent);
        // SWint needs no enable: writing SWint-X is the request ([B] DS271F2
        // §4.4.12 p. 59), and that bit reads back clear.
        if (buf & (ppRead16(kPpCcBufCfg) | kBufEventSwInt) & kEventBitsMask) {
            value = buf;
            ppWrite16(kPpSeBufEvent, 0x000C);
        }
    }

    if (value == 0 && (rxMissPending_ || txColPending_)) {
        const uint16_t counter = rxMissPending_ ? kPpSeRxMiss : kPpSeTxCol;
        value = ppRead16(counter);
        sideEffectsAfterReadPp(counter, true);
    }
    ppWrite16(kPpSeIsq, value);
}

// ── LineST: the state of the physical link ───────────────────────────────
// [B] CS8900A data sheet DS271PP4 (Cirrus Logic, 2001) § 4.4.17 "Register
//     14: Line Status" p. 63: bit 7 LinkOK "If set, the 10BASE-T link has
//     not failed. When clear, the link has failed, either because the
//     CS8900A has just come out of reset, or because the receiver has not
//     detected any activity (link pulses or received packets) for at least
//     50 ms"; bit 8 AUI, bit 9 10BT (the interface in use); bit C
//     PolarityOK; bit E CRS; reset value $0014.
// [B] same, § 4.4.16 "Register 13: Line Control" p. 62: AUIonly (bit 8) set
//     selects the AUI, clear the 10BASE-T port (alone or by auto-select).
// The cable is the backend: one that moves frames is a link partner sending
// link pulses, the "none" backend (or no backend) is a cable out. Until
// 2026-11-29 the register read its reset value whatever the backend, so a
// program that tests LinkOK before sending saw a dead link for ever.
// [B] CS8900A data sheet DS271F2 (Cirrus Logic, Jan 2004) § 3.11.4 p. 38
//     + § 7.4 "10BASE-T Link Integrity" p. 118 — LinkOK comes up on one
//     packet or two link pulses 2-7 ms … 25-150 ms apart (tLN4/tLN5; a
//     partner pulses every 8-24 ms, tLN2, so ~16-48 ms after the cable goes
//     in — § 5.8 p. 105 quotes the original 802.3 rule of FOUR pulses), and
//     drops 50-150 ms after the last receive activity (tLN6). The sheet
//     disagrees with itself: § 3.11.4 says the Link-Loss timer ends "between
//     25 and 150 ms" (tLN5's range); the table and § 4.4.17's "at least
//     50 ms" agree on 50-150 ms. [F] Here both edges are immediate.
// [B] DS271F2 § 3.10.2 p. 35 / § 4.4.17 p. 63 — CRS is high for the whole
//     frame and 1.3-2.3 bit times past its EOF: ≈58 µs for a minimum frame,
//     ≈1.2 ms for a 1518-byte one at 10 Mb/s, so a polling guest can catch
//     it on a real card. [F] POM2 delivers frames whole: CRS reads 0.
// [B] DS271F2 § 3.10.4.2 p. 36 + Fig. 13 — "When configured for AUI-only
//     operation … the 10BASE-T transceiver is powered down", and the link
//     pulse detector behind LinkOK sits inside that transceiver, so LinkOK
//     reads 0 with AUIonly set, as here (inferred: the sheet does not state
//     the bit). Not so in Auto-Select, where the 10BASE-T receiver "remains
//     active" (§ 3.10.4.3).
// [B] DS271F2 Table 12 and §§3.10.4.1-3, 4.4.16-17 (page images,
// pp. 36, 62-63). AUIonly wins over AutoAUI/10BT. In auto mode the
// absence of 10BASE-T activity selects AUI. Forced 10BASE-T remains
// selected even when its transmitter cannot send. LinkOK is separate.
// [B] AN205 rev. 2 Q5, Q24: link detection can work with just power,
// but auto mode sends no link pulses. A valid backend represents an
// already active partner. POM2 does not negotiate with a physical hub.
// [F] When does 10BT become visible with no link? LineST resets to
// $0014 despite LineCTL selecting 10BASE-T. Use the first enabled half
// as the boundary. Read $0134 with no cable before and after writing
// $0053, $0093 and $00D3 to LineCTL on a card to check that boundary.
uint16_t Cs8900aDevice::lineStatus() const
{
    constexpr uint16_t kRegisterId = 0x0014, kLinkOk = 0x0080, kAui = 0x0100,
                       kTenBaseT = 0x0200, kPolarityOk = 0x1000;
    const uint16_t ctl = ppRead16(kPpCcLineCtl);
    const bool cableIn = backend_ && backend_->isValid();
    if ((ctl & 0x0100) || ((ctl & 0x0200) && !cableIn)) return kRegisterId | kAui;
    if (cableIn) return kRegisterId | kLinkOk | kTenBaseT | kPolarityOk;
    return (txEnabled_ || rxEnabled_) ? kRegisterId | kTenBaseT : kRegisterId;
}

void Cs8900aDevice::sideEffectsReadPp(uint16_t ppAddress, bool oddAddress)
{
    switch (ppAddress) {
    case kPpSeLineSt:
        // Refreshed on the low half, so the two byte reads of one word see
        // one coherent status.
        if (!oddAddress) ppWrite16(kPpSeLineSt, lineStatus());
        break;
    case kPpSeIsq:
        // The word is fetched on the low half and latched for the high one,
        // so the two byte reads of one $C0n8/9 access see one coherent event.
        if (!oddAddress) latchInterruptStatusQueue();
        break;

    case kPpRxStatus:
        // [B] DS271F2 §5.2.6 p. 85 (page image): the third way to learn of a
        // frame is to "Read the RxStatus register (PacketPage base + 0400h)".
        // It shows the next one when none is committed, and the RxEvent read
        // after it answers for the same frame (note 4 p. 55: RxStatus is not
        // RxEvent's clear). [F] that this read commits the frame: §5.2.5 names
        // RxEvent and the ISQ only.
        if (rxState_ != kRxGotFrame && !frameQueue_.empty()) {
            const uint16_t status = receiveFrame();
            ppWrite16(kPpRxStatus,  status);
            ppWrite16(kPpSeRxEvent, status);
            isqStagedFrame_ = true;
        }
        break;

    case kPpSeRxEvent: {
        // Reading RxEvent before the staged frame is fully drained can be
        // an "implied skip" when another frame is available.
        // [C] IP65 drivers/cs8900a.s:369-373 @ 25a9c5aa polls RxEvent's HIGH
        // byte alone, so a single-half read has to count as a whole read;
        // [D] MAME cs8900a.cpp:942-979 @ mame0289 does the same. [B] AN181
        // p.1 asks drivers to read both bytes. That the HIGH byte alone is
        // enough on a card is what IP65 and Contiki need of theirs. The LOW
        // byte alone leaves the high one: [C] TI SLAA137A p. 13 and its
        // cs8900.c, a real board in 8-bit mode, read low then high and find
        // RxOK in the high byte. [F] whether low alone moves the queue.
        // Settled by: read $0124 twice, then RxStatus at $C0n1/0.
        // With no next frame the committed one stays: [B] DS271F4 §5.2.5 p. 85
        // ("and learns of another receive frame"). §4.7.1 p. 72 reads the other
        // way: after this read it "will no longer be accessible". [F] which.
        const int accessMask = oddAddress ? 1 : 2;

        // The frame a RxStatus read staged is THIS read's answer, not a
        // reason to pop another one. Consumed here, so the read after it
        // behaves exactly as MAME's does.
        if (isqStagedFrame_) {
            isqStagedFrame_ = false;
            rxEventReadMask_ = accessMask;
            break;
        }

        if ((accessMask & rxEventReadMask_) != 0) {
            // Whatever SerRxON says: it stops arrivals (kPpCcLineCtl).
            const bool hasNextFrame = !frameQueue_.empty();
            const uint16_t retVal = receiveFrame();
            // RxStatus belongs to the committed frame. An empty event
            // must not overwrite its status while the guest reads it.
            if (hasNextFrame) ppWrite16(kPpRxStatus, retVal);
            ppWrite16(kPpSeRxEvent,  retVal);
            rxEventReadMask_ = accessMask;
        } else {
            rxEventReadMask_ |= accessMask;
        }
        break;
    }

    case kPpSeBusSt:
        if (oddAddress && txState_ == kTxGotLen) {
            // Observing Rdy4TxNow is the third leg of the TX handshake.
            if ((ppRead16(kPpSeBusSt) & 0x100) == 0x100) txState_ = kTxReadBusSt;
        }
        break;

    default:
        break;
    }
}

// Read-to-clear, on the way OUT of the access — see the header for why it
// cannot live in sideEffectsReadPp with the rest.
//
// BufEvent and RxMISS had no clear at all. That is not a cosmetic gap: both
// are latches a driver reads to find out what happened and then expects to be
// empty, so a single missed frame left RxMiss set in BufEvent for the rest of
// the session. A driver polling the ISQ was told "buffer event" for ever (the
// queue drains it, so that path terminated), and one reading BufEvent directly
// re-diagnosed the same lost packet on every pass and never saw the next one.
void Cs8900aDevice::sideEffectsAfterReadPp(uint16_t ppAddress, bool oddAddress)
{
    if (!oddAddress) return;   // the low half is only half the word

    switch (ppAddress) {
    case kPpSeBufEvent:
        // Back to its own register number, exactly as the ISQ path leaves it.
        ppWrite16(kPpSeBufEvent, 0x000C);
        break;

    case kPpSeTxEvent:
        // An event register is cleared by reading it, directly or through
        // the ISQ. Only the ISQ path did: once TxOK was modelled, a driver
        // polling TxEvent at $0128 saw every completion again on its next
        // poll, and the ISQ reported it a second time.
        ppWrite16(kPpSeTxEvent, 0x0008);
        break;

    case kPpSeRxMiss:
        // [B] DS271F5 §4.4.14 p.61: the counter is cleared when read.
        rxMissReported_ = framesMissed_;
        rxMissPending_ = false;
        ppWrite16(kPpSeRxMiss, 0x0010);
        break;
    case kPpSeTxCol:
        txColPending_ = false;
        ppWrite16(kPpSeTxCol, 0x0012);
        break;

    default:
        break;
    }
}

// ── PacketPage register decode ([D] MAME `cs8900a.cpp:1013-1247 @ mame0289`) ─────

uint16_t Cs8900aDevice::readRegister(uint16_t ppAddress) const
{
    const uint16_t value = ppRead16(ppAddress);

    if (ppAddress < 0x100) {
        // Reserved ranges read $0300 here and below: [D] MAME
        // cs8900a.cpp:1018-1103 @ mame0289, whose "real HW" names no
        // measurement. [B] DS271F2 p. 42 note 2 (page image): a read there
        // "provides undefined data".
        if (ppAddress >= 0x0004 && ppAddress < 0x0020) return 0x0300;
    } else if (ppAddress < 0x120) {
        uint16_t regNum = static_cast<uint16_t>(ppAddress - 0x100);
        regNum = static_cast<uint16_t>((regNum & ~1) + 1);
        if (regNum == 0x01 || regNum == 0x11 || regNum > 0x19) return 0x0300;
    } else if (ppAddress < 0x140) {
        uint16_t regNum = static_cast<uint16_t>((ppAddress - 0x120) & ~1);
        if (regNum == 0x02 || regNum == 0x06 || regNum == 0x0A ||
            regNum == 0x0E || regNum == 0x1A || regNum == 0x1E) return 0x0300;
    } else if (ppAddress < 0x150) {
        if (ppAddress != kPpTxCmd && ppAddress != kPpTxLength) return 0x0300;
    } else if (ppAddress < 0x160) {
        if (ppAddress >= 0x15E) return 0x0300;
    } else if (ppAddress < 0x400) {
        return 0x0300;
    } else if (ppAddress >= kPpRxStatus && ppAddress < kPpTxFrameLoc) {
        // The receive location begins with RxStatus and RxLength, followed
        // by the staged frame. The PacketPage data window exposes those
        // values as well as the sequential RXTXDATA port.
        return value;
    } else {
        // The transmit frame location is write-only.
        return 0x0000;
    }

    return value;
}

void Cs8900aDevice::writeRegister(uint16_t ppAddress, uint16_t value)
{
    if (ppAddress < 0x100) {
        // Read-only / reserved bus-interface registers.
        const bool ignore = (ppAddress < 0x20) ||
                            (ppAddress >= 0x26 && ppAddress < 0x2C) ||
                            (ppAddress == 0x38) ||
                            (ppAddress >= 0x44);
        if (ignore) return;
    } else if (ppAddress < 0x120) {
        uint16_t regNum = static_cast<uint16_t>(ppAddress - 0x100);
        regNum = static_cast<uint16_t>((regNum & ~1) + 1);
        // The chip forces its own register number into the low 6 bits.
        if ((value & 0x3F) != regNum) {
            value = static_cast<uint16_t>((value & ~0x3F) | regNum);
        }
        if (regNum == 0x01 || regNum == 0x11 || regNum > 0x19) return;
        // Register 9 is the read-only copy of $0144: [B] DS271F4 §4.4.11 p. 58
        // (page image).
        if (regNum == 0x09) return;
    } else if (ppAddress < 0x140) {
        return;   // status registers are read-only
    } else if (ppAddress < 0x150) {
        if (ppAddress == kPpTxCmd) {
            if ((value & 0x3F) != 0x09) value = static_cast<uint16_t>((value & ~0x3F) | 0x09);
            value &= 0x33FF;   // reserved bits
        } else if (ppAddress == kPpTxLength) {
            value &= 0x0FFF;   // hardware always masks
        } else if (ppAddress < kPpTxCmd || ppAddress > 0x147) {
            return;
        }
    } else if (ppAddress < 0x160) {
        if (ppAddress >= 0x15E) return;
    } else {
        // Everything from 0x160 up — reserved, RX buffer, TX buffer.
        return;
    }

    ppWrite16(ppAddress, value);
}

void Cs8900aDevice::autoIncrementPpPtr()
{
    if ((packetPagePtr_ & kPpPtrAutoIncrFlag) != kPpPtrAutoIncrFlag) return;
    // [B] DS271F5 Fig. 18 p.76: auto-increment to the next WORD. [D] MAME
    // cs8900a.cpp:1249-1260 @ mame0289 (from VICE): +1 per byte access,
    // which a low-high pair turns into +2. [B] AN181 REV1 p. 2: the
    // auto-increment "cannot be used in 8 bit mode", so no 8-bit driver may
    // rely on it. [F] what a lone byte access does on silicon.
    const uint16_t ptr   = static_cast<uint16_t>((packetPagePtr_ & kPpPtrAddrMask) + 1);
    const uint16_t flags = static_cast<uint16_t>(packetPagePtr_ & kPpPtrFlagMask);
    packetPagePtr_ = static_cast<uint16_t>((ptr & kPpPtrAddrMask) | flags);
}

// ── I/O space ([D] MAME `cs8900a.cpp:1262-1481 @ mame0289`) ──────────────────────

uint8_t Cs8900aDevice::read(uint8_t ioAddress)
{
    ioAddress = static_cast<uint8_t>(ioAddress & 0x0F);
    const uint8_t regBase = static_cast<uint8_t>(ioAddress & ~1);

    // The RX window reads straight out of the staged frame.
    if (regBase == kIoRxTxData || regBase == kIoRxTxData2) {
        const uint8_t v = readRxBuffer((ioAddress & 1) != 0);
        // Keep peek() honest: the data window bypasses the register-bank
        // cache below, and an un-updated cache made the debug panel show
        // a permanent $00 at $C0n0-$C0n3.
        ioRegs_[ioAddress] = v;
        return v;
    }

    uint16_t wordValue;

    if (regBase == kIoPpPtr) {
        wordValue = packetPagePtr_;
    } else {
        uint16_t ppAddress = kPpProductId;
        switch (regBase) {
        case kIoPpData:
        case kIoPpData2:
            // [D] MAME cs8900a.cpp:1296 @ mame0289: PP_DATA2 shows the same
            // word. [B] DS271F5 §4.10.6 p.76: Port 1 is the upper word of a
            // 32-bit access. [F] what an 8-bit host reads at $C0nE/F.
            ppAddress = static_cast<uint16_t>(packetPagePtr_ & kPpPtrAddrMask & ~1);
            autoIncrementPpPtr();
            break;
        case kIoIntStQueue: ppAddress = kPpSeIsq;    break;
        case kIoTxCmd:      ppAddress = kPpTxCmd;    break;
        case kIoTxLength:   ppAddress = kPpTxLength; break;
        default: break;
        }

        sideEffectsReadPp(ppAddress, (ioAddress & 1) != 0);
        wordValue = readRegister(ppAddress);
        sideEffectsAfterReadPp(ppAddress, (ioAddress & 1) != 0);
    }

    const uint8_t lo = loByte(wordValue);
    const uint8_t hi = hiByte(wordValue);

    // The visible register bank always caches the whole word.
    ioRegs_[regBase]     = lo;
    ioRegs_[regBase + 1] = hi;

    return (ioAddress & 1) ? hi : lo;
}

void Cs8900aDevice::write(uint8_t ioAddress, uint8_t value)
{
    ioAddress = static_cast<uint8_t>(ioAddress & 0x0F);
    const uint8_t regBase = static_cast<uint8_t>(ioAddress & ~1);

    // The TX window writes straight into the transmit staging area.
    if (regBase == kIoRxTxData || regBase == kIoRxTxData2) {
        ioRegs_[ioAddress] = value;    // for peek() only — see read()
        writeTxBuffer(value, (ioAddress & 1) != 0);
        return;
    }

    // Merge the byte into the word last seen through this port ([D] MAME's order).
    // [F] A lone byte write to a register: DS271F2 § 4.8 p. 72 allows byte
    // transfers and does not say. Settled by: write RxCTL's low byte, read it back.
    uint16_t wordValue = (ioAddress & 1)
        ? loHiWord(ioRegs_[regBase], value)
        : loHiWord(value, ioRegs_[regBase + 1]);

    if (regBase == kIoPpPtr) {
        // [B] DS271F5 §4.10.5 p.76 + Fig. 18 (page image): bits C, D, E
        // "are read-only and will always read as 011b"; bit F auto-increment.
        // [D] MAME cs8900a.cpp:1401-1406 @ mame0289 ORs $3000 in and keeps
        // a written bit E. Odd values are legal; register access is
        // word-aligned.
        packetPagePtr_ = static_cast<uint16_t>((wordValue & 0x8FFF) | 0x3000);
        wordValue = packetPagePtr_;
    } else {
        uint16_t ppAddress = kPpProductId;
        switch (regBase) {
        case kIoPpData:
        case kIoPpData2:
            ppAddress = static_cast<uint16_t>(packetPagePtr_ & (kPacketPageSize - 1) & ~1);
            autoIncrementPpPtr();
            break;
        case kIoTxCmd:      ppAddress = kPpTxCmd;    break;
        case kIoTxLength:   ppAddress = kPpTxLength; break;
        case kIoIntStQueue: ppAddress = kPpSeIsq;    break;
        default: break;
        }

        writeRegister(ppAddress, wordValue);
        sideEffectsWritePp(ppAddress, (ioAddress & 1) != 0);
        // The write or its side effect may have altered the register.
        wordValue = ppRead16(ppAddress);
    }

    ioRegs_[regBase]     = loByte(wordValue);
    ioRegs_[regBase + 1] = hiByte(wordValue);
}

uint8_t Cs8900aDevice::peek(uint8_t ioAddress) const
{
    ioAddress = static_cast<uint8_t>(ioAddress & 0x0F);
    const uint8_t regBase = static_cast<uint8_t>(ioAddress & ~1);

    // No frame pop, no pointer advance, no TX arming — just what the
    // cached bank or the pointed-at register currently holds.
    if (regBase == kIoRxTxData || regBase == kIoRxTxData2)
        return ioRegs_[ioAddress];

    uint16_t wordValue;
    if (regBase == kIoPpPtr) {
        wordValue = packetPagePtr_;
    } else {
        uint16_t ppAddress = kPpProductId;
        switch (regBase) {
        case kIoPpData:
        case kIoPpData2:
            ppAddress = static_cast<uint16_t>(packetPagePtr_ & kPpPtrAddrMask & ~1);
            break;
        case kIoIntStQueue: ppAddress = kPpSeIsq;    break;
        case kIoTxCmd:      ppAddress = kPpTxCmd;    break;
        case kIoTxLength:   ppAddress = kPpTxLength; break;
        default: break;
        }
        wordValue = readRegister(ppAddress);
    }
    return (ioAddress & 1) ? hiByte(wordValue) : loByte(wordValue);
}

// ── Snapshot / rewind ─────────────────────────────────────────────────

void Cs8900aDevice::appendSnapshotState(std::vector<uint8_t>& out) const
{
    putU32(out, kSnapMagic);
    // Keep an ordinary snapshot readable by v3 builds.
    putU16(out, (rxMissPending_ || txColPending_) ? kSnapVersion : 3);

    out.insert(out.end(), mac_.begin(), mac_.end());
    putU32(out, hashMask_[0]);
    putU32(out, hashMask_[1]);
    out.insert(out.end(), ioRegs_.begin(), ioRegs_.end());
    // 4 KB, but the rewind ring XOR-deltas it (RewindBuffer.cpp's XOR delta codec, encodeXorDelta / applyXorDelta),
    // so a mostly-idle NIC costs a handful of bytes per frame.
    out.insert(out.end(), packetPage_.begin(), packetPage_.end());

    putU16(out, packetPagePtr_);
    putU16(out, recvControl_);
    const uint8_t flags = static_cast<uint8_t>(
        (recvBroadcast_   ? 0x01 : 0) | (recvMac_        ? 0x02 : 0) |
        (recvMulticast_   ? 0x04 : 0) | (recvCorrect_    ? 0x08 : 0) |
        (recvPromiscuous_ ? 0x10 : 0) | (recvHashFilter_ ? 0x20 : 0) |
        (txEnabled_       ? 0x40 : 0) | (rxEnabled_      ? 0x80 : 0));
    out.push_back(flags);

    putU16(out, txBuffer_);
    putU16(out, rxBuffer_);
    putU16(out, txCount_);
    putU16(out, rxCount_);
    putU16(out, txLength_);
    putU16(out, rxLength_);
    out.push_back(txState_);
    out.push_back(rxState_);
    putU16(out, static_cast<uint16_t>(rxEventReadMask_));

    // Counters ride along so the status panel doesn't jump on rewind.
    putU64(out, framesSent_);
    putU64(out, framesReceived_);
    putU64(out, framesFiltered_);
    // RxMISS is read-to-clear. Save both the lifetime count shown by the UI
    // and the baseline of the guest-visible register's pending delta.
    putU64(out, framesMissed_);
    putU64(out, rxMissReported_);
    // Version 3: the staged-frame flag (RxStatus read, RxEvent not yet). The
    // staged frame itself is in
    // the PacketPage (RxStatus, RxEvent, the payload) with rxState_, so a
    // restore without the flag made the driver's RxEvent read pop a frame
    // instead of answering for this one, and the frame was lost.
    out.push_back(static_cast<uint8_t>((isqStagedFrame_ ? 1 : 0) |
                                       (rxMissPending_ ? 2 : 0) | (txColPending_ ? 4 : 0)));
    // The inbound frame queue is deliberately NOT saved: it mirrors host
    // network state that has moved on by the time a rewind replays, and
    // a stale queue would re-deliver packets the guest already consumed.
}

// What a replay of a rewind frame must arrive on. Everything here moves only
// on the guest's own accesses: the registers it writes, the PacketPage (4 KB,
// so as a digest), the transmit and receive handshakes. The host reaches the
// chip in two ways. A frame TAKEN (receiveFrame) is an exchange — no replay
// crosses one (HostIoEpoch.h) — and a frame QUEUED but not taken sits in
// frameQueue_, which is not in the blob and not here (a queue that is not
// empty already closes the way back: UthernetCard::holdsHostConnection). The
// other is a frame DROPPED when the chip has no room (noteMissedFrame): it
// writes RxMISS and BufEvent's RxMiss bit with no guest access and no
// exchange, so those two are masked here, as are the frame counters
// (framesFiltered_ moves with every frame the filter turns away).
void Cs8900aDevice::appendReplayWitness(std::vector<uint8_t>& out) const
{
    out.insert(out.end(), mac_.begin(), mac_.end());
    putU32(out, hashMask_[0]);
    putU32(out, hashMask_[1]);
    out.insert(out.end(), ioRegs_.begin(), ioRegs_.end());
    std::vector<uint8_t> page(packetPage_);
    const auto put16 = [&page](uint16_t at, uint16_t v) {
        page[at] = loByte(v);
        page[at + 1] = hiByte(v);
    };
    put16(kPpSeRxMiss, 0x0010);
    put16(kPpSeBufEvent, static_cast<uint16_t>(ppRead16(kPpSeBufEvent) & ~kBufEventRxMiss));
    pom2::putReplayWitnessHash(out, page.data(), page.size());
    putU16(out, packetPagePtr_);
    putU16(out, recvControl_);
    out.push_back(static_cast<uint8_t>(
        (recvBroadcast_   ? 0x01 : 0) | (recvMac_        ? 0x02 : 0) |
        (recvMulticast_   ? 0x04 : 0) | (recvCorrect_    ? 0x08 : 0) |
        (recvPromiscuous_ ? 0x10 : 0) | (recvHashFilter_ ? 0x20 : 0) |
        (txEnabled_       ? 0x40 : 0) | (rxEnabled_      ? 0x80 : 0)));
    for (const uint16_t v : { txBuffer_, rxBuffer_, txCount_, rxCount_, txLength_, rxLength_ })
        putU16(out, v);
    out.push_back(txState_);
    out.push_back(rxState_);
    putU16(out, static_cast<uint16_t>(rxEventReadMask_));
    // Mask the host-driven RxMISS report along with its counter.
    out.push_back(static_cast<uint8_t>((isqStagedFrame_ ? 1 : 0) | (txColPending_ ? 4 : 0)));
}

void Cs8900aDevice::loadSnapshotState(const uint8_t* data, std::size_t len)
{
    // Fixed part: magic(4) + version(2) + mac(6) + hash(8) + ioregs(16)
    //           + packetpage(4096) + 2+2+1 + 6*2 + 1+1+2 + 3*8
    // Version 2 appends two RxMISS counters, version 3 the ISQ staged-frame
    // flag. Version 4 uses two more bits there for counter reports. A version 1
    // blob recovers old misses only from its unread RxMISS register.
    constexpr std::size_t kExpectedV1 =
        4 + 2 + 6 + 8 + kIoRegisterCount + kPacketPageSize +
        2 + 2 + 1 + 12 + 1 + 1 + 2 + 24;

    if (len < kExpectedV1) return;
    if (getU32(data) != kSnapMagic) return;
    const uint16_t version = getU16(data + 4);
    if (version < 1 || version > kSnapVersion) return;
    if (version >= 2 && len < kExpectedV1 + 16) return;
    if (version >= 3 && len < kExpectedV1 + 17) return;

    std::size_t p = 6;
    std::memcpy(mac_.data(), data + p, 6);                    p += 6;
    hashMask_[0] = getU32(data + p);                          p += 4;
    hashMask_[1] = getU32(data + p);                          p += 4;
    std::memcpy(ioRegs_.data(), data + p, kIoRegisterCount);  p += kIoRegisterCount;
    std::memcpy(packetPage_.data(), data + p, kPacketPageSize);
    p += kPacketPageSize;

    // Bits C-E read 011b whatever was saved (an older blob kept bit E).
    packetPagePtr_ = static_cast<uint16_t>((getU16(data + p) & 0x8FFF) | 0x3000); p += 2;
    recvControl_   = getU16(data + p); p += 2;
    const uint8_t flags = data[p++];
    recvBroadcast_   = (flags & 0x01) != 0;
    recvMac_         = (flags & 0x02) != 0;
    recvMulticast_   = (flags & 0x04) != 0;
    recvCorrect_     = (flags & 0x08) != 0;
    recvPromiscuous_ = (flags & 0x10) != 0;
    recvHashFilter_  = (flags & 0x20) != 0;
    txEnabled_       = (flags & 0x40) != 0;
    rxEnabled_       = (flags & 0x80) != 0;

    txBuffer_ = getU16(data + p); p += 2;
    rxBuffer_ = getU16(data + p); p += 2;
    txCount_  = getU16(data + p); p += 2;
    rxCount_  = getU16(data + p); p += 2;
    txLength_ = getU16(data + p); p += 2;
    rxLength_ = getU16(data + p); p += 2;
    txState_  = data[p++];
    rxState_  = data[p++];
    rxEventReadMask_ = static_cast<int>(getU16(data + p)); p += 2;

    framesSent_     = getU64(data + p); p += 8;
    framesReceived_ = getU64(data + p); p += 8;
    framesFiltered_ = getU64(data + p); p += 8;
    if (version >= 2) {
        framesMissed_ = getU64(data + p); p += 8;
        rxMissReported_ = getU64(data + p); p += 8;
        // A hand-edited snapshot must not underflow noteMissedFrame's delta.
        if (rxMissReported_ > framesMissed_)
            rxMissReported_ = framesMissed_;
    } else {
        framesMissed_ = ppRead16(kPpSeRxMiss) >> 6;
        rxMissReported_ = 0;
    }
    const bool isqStaged = version >= 3 && (data[p] & 1);
    rxMissPending_ = version >= 4 && (data[p] & 2);
    txColPending_ = version >= 4 && (data[p] & 4);

    // The inbound queue is not saved (see appendSnapshotState), so its byte
    // accounting starts empty with it.
    queueBytes_ = 0;

    // A snapshot is a FILE, and a corrupt or hand-edited one must not be able
    // to wedge the NIC. The transmit handshake is the state machine that can:
    // `writeTxBuffer` releases the frame when `txCount_ == txLength_` exactly,
    // so a restored txCount_ ABOVE txLength_ never matches — every further
    // byte the guest pushes increments past it, the frame is never sent, and
    // the card looks alive while transmitting nothing, for the rest of the
    // session. The same for a txState_ outside the four-step enum: it is
    // compared for equality at each step, so a fifth value simply never
    // advances. Restore both to a coherent point rather than trusting them.
    if (txState_ > kTxReadBusSt) { txState_ = kTxIdle; txCount_ = 0; }
    if (txLength_ > kMaxEthFrame) { txLength_ = 0; txState_ = kTxIdle; }
    if (txCount_ > txLength_)     { txState_ = kTxIdle; txCount_ = 0; }
    // The receive side cannot wedge the same way (its end test is `>=`), but a
    // state byte outside the enum still leaves the model reading a frame that
    // is not there.
    if (rxState_ > kRxGotFrame) { rxState_ = kRxIdle; rxCount_ = 0; }
    // The flag answers for the staged frame, so it needs one.
    isqStagedFrame_ = isqStaged && rxState_ == kRxGotFrame;

    frameQueue_.clear();
}

} // namespace pom2
