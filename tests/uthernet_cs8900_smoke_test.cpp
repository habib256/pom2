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

// Uthernet I / CS8900A smoke test — pins the chip model against MAME
// `src/devices/machine/cs8900a.cpp` (itself a VICE port) and the card
// wrapper against `src/devices/bus/a2bus/uthernet.cpp`. Every MAME line
// below is @ mame0289; where DS271F5 disagrees, the test pins the sheet.
//
// The card is driven exactly the way a 6502 driver would: through
// deviceSelectRead/Write on the slot's $C0nX window. The host side is a
// LoopbackNetworkBackend, so the test never touches a real network — a
// transmitted frame comes straight back as a received one.
//
// What this gates:
//
//   * Power-on register defaults — `cs8900a.cpp:286-342`. ProductID
//     reads back 0x0900630E (byte-reversed per the datasheet), and Self
//     Status has INITD set (0x0896) or drivers spin forever.
//   * PacketPage pointer semantics — `cs8900a.cpp:1399-1408 @ mame0289`,
//     `:1249-1260`. Bits C-E always read back 011b ([B] DS271F5 §4.10.5
//     p.76); bit 15 enables auto-increment, which advances by ONE, not two.
//   * Register self-address enforcement — `cs8900a.cpp:1152-1175`. The
//     chip forces its own register number into the low 6 bits of every
//     control register write.
//   * Reserved ranges read 0x0300 — `cs8900a.cpp:1018-1103`.
//   * The four-step TX handshake — `cs8900a.cpp:839-904`, `:641-701`.
//     TxCMD → TxLength → observe Rdy4TxNOW in BusST → push bytes. A
//     write that skips a step must NOT emit a frame.
//   * TxLength bounds — the datasheet permits 3 bytes. < 3 is dropped;
//     > 1518 raises TxBidErr.
//   * The RX path — `cs8900a.cpp:938-980`, `:491-618`, `:703-765`.
//     Reading RxEvent stages a frame; RxStatus/RxLength/payload then read
//     out through RXTXDATA in the datasheet's H/L order.
//   * The address filter — `cs8900a.cpp:410-489`. A frame for somebody
//     else's MAC is dropped unless promiscuous mode is on. The I/G bit is
//     bit 0 of the first octet; SerRxON must reject pre-enable traffic.
//   * Snapshot round-trip through the SlotPeripheral hooks.

#include "NetworkBackend.h"
#include "UthernetCard.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>

namespace {

// $C0nX offsets (`cs8900a.cpp:61-70`).
constexpr uint8_t kRxTxDataLo = 0x0;
constexpr uint8_t kRxTxDataHi = 0x1;
constexpr uint8_t kPpPtrLo    = 0xA;
constexpr uint8_t kPpPtrHi    = 0xB;
constexpr uint8_t kPpDataLo   = 0xC;
constexpr uint8_t kPpDataHi   = 0xD;

// PacketPage addresses used below.
constexpr uint16_t kPpProductId = 0x0000;
constexpr uint16_t kPpCcRxCfg   = 0x0102;
constexpr uint16_t kPpCcRxCtl   = 0x0104;
constexpr uint16_t kPpCcLineCtl = 0x0112;
constexpr uint16_t kPpCcSelfCtl = 0x0114;
constexpr uint16_t kPpSeRxEvent = 0x0124;
constexpr uint16_t kPpSeIsq      = 0x0120;
constexpr uint16_t kPpSeTxEvent  = 0x0128;
constexpr uint16_t kPpSeSelfSt  = 0x0136;
constexpr uint16_t kPpSeBusSt   = 0x0138;
constexpr uint16_t kPpMacAddr   = 0x0158;

// Auto-increment off: point the window at `addr` and leave it there.
void setPpPointer(pom2::UthernetCard& card, uint16_t addr)
{
    card.deviceSelectWrite(kPpPtrLo, static_cast<uint8_t>(addr & 0xFF));
    card.deviceSelectWrite(kPpPtrHi, static_cast<uint8_t>((addr >> 8) & 0xFF));
}

uint16_t readPpWord(pom2::UthernetCard& card, uint16_t addr)
{
    setPpPointer(card, addr);
    const uint8_t lo = card.deviceSelectRead(kPpDataLo);
    const uint8_t hi = card.deviceSelectRead(kPpDataHi);
    return static_cast<uint16_t>(lo | (hi << 8));
}

// Low byte first, then high — the order every CS8900A driver uses, and
// the one the odd-address side effects are written against.
void writePpWord(pom2::UthernetCard& card, uint16_t addr, uint16_t value)
{
    setPpPointer(card, addr);
    card.deviceSelectWrite(kPpDataLo, static_cast<uint8_t>(value & 0xFF));
    card.deviceSelectWrite(kPpDataHi, static_cast<uint8_t>((value >> 8) & 0xFF));
}

const std::array<uint8_t, 6> kOurMac = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x55 };

void programMac(pom2::UthernetCard& card, const std::array<uint8_t, 6>& mac)
{
    for (int w = 0; w < 3; ++w) {
        const uint16_t word = static_cast<uint16_t>(
            mac[static_cast<size_t>(w * 2)] |
            (static_cast<uint16_t>(mac[static_cast<size_t>(w * 2 + 1)]) << 8));
        writePpWord(card, static_cast<uint16_t>(kPpMacAddr + w * 2), word);
    }
}

/// Enable the transmitter (bit 7) and receiver (bit 6). The low 6 bits
/// must be LineCtl's own register number 0x13 — the chip forces it
/// anyway (`cs8900a.cpp:1159-1165`), which the next test asserts.
void enableTxRx(pom2::UthernetCard& card)
{
    writePpWord(card, kPpCcLineCtl, 0x00D3);
}

/// RxCtl: accept correct frames (0x0100) addressed to our IA (0x0400).
void acceptOwnMac(pom2::UthernetCard& card)
{
    writePpWord(card, kPpCcRxCtl, 0x0505);
}

/// RxCtl: promiscuous (0x0080) on top of the above.
void acceptEverything(pom2::UthernetCard& card)
{
    writePpWord(card, kPpCcRxCtl, 0x0585);
}

/// Run the documented four-step transmit handshake and push `frame`.
/// Returns without pushing anything if TxLength was rejected.
void transmitFrame(pom2::UthernetCard& card, const std::vector<uint8_t>& frame)
{
    // Step 1: TxCMD. 0x00C9 = "transmit after all bytes are in the
    // buffer" + the register's own number (0x09).
    writePpWord(card, 0x0144, 0x00C9);
    // Step 2: TxLength.
    writePpWord(card, 0x0146, static_cast<uint16_t>(frame.size()));
    // Step 3: observe Rdy4TxNOW. The side effect fires on the ODD
    // (high-byte) read of BusST (`cs8900a.cpp:982-1005`).
    setPpPointer(card, kPpSeBusSt);
    (void)card.deviceSelectRead(kPpDataLo);
    (void)card.deviceSelectRead(kPpDataHi);
    // Step 4: push the payload, low byte then high byte per word.
    for (size_t i = 0; i < frame.size(); ++i) {
        card.deviceSelectWrite((i & 1) ? kRxTxDataHi : kRxTxDataLo, frame[i]);
    }
}

std::vector<uint8_t> makeFrame(const std::array<uint8_t, 6>& dest,
                               const std::array<uint8_t, 6>& source,
                               size_t totalLen, uint8_t payloadSeed)
{
    std::vector<uint8_t> f(totalLen, 0);
    std::memcpy(f.data(), dest.data(), 6);
    std::memcpy(f.data() + 6, source.data(), 6);
    f[12] = 0x08; f[13] = 0x00;          // EtherType IPv4
    for (size_t i = 14; i < totalLen; ++i)
        f[i] = static_cast<uint8_t>(payloadSeed + i);
    return f;
}

// ── Tests ─────────────────────────────────────────────────────────────

void testPowerOnDefaults()
{
    pom2::UthernetCard card(3);

    // ProductID is stored byte-reversed: 0x0900630E → low word 0x630E.
    assert(readPpWord(card, kPpProductId) == 0x630E);
    assert(readPpWord(card, kPpProductId + 2) == 0x0900);

    // INITD (bit 7) must be set or drivers wait forever for the chip; bit B,
    // ELpresent, from the module's open ELCS pin (Cs8900aDevice::reset).
    assert(readPpWord(card, kPpSeSelfSt) == 0x0896);

    // Reserved ranges: [D] MAME's $0300 ([B] DS271F2 p. 42: undefined data).
    assert(readPpWord(card, 0x0010) == 0x0300);
    // Reserved control register (0x11).
    assert(readPpWord(card, 0x0110) == 0x0300);

    // LineST ([B] DS271PP4 § 4.4.17): no cable, the reset value — LinkOK
    // clear. With a backend that moves frames: LinkOK, 10BT, PolarityOK.
    // "none" is a cable out again; AUIonly reports the AUI.
    constexpr uint16_t kPpSeLineSt = 0x0134;
    assert(readPpWord(card, kPpSeLineSt) == 0x0014);
    card.setBackend(std::make_unique<pom2::LoopbackNetworkBackend>());
    assert(readPpWord(card, kPpSeLineSt) == 0x1294);
    writePpWord(card, kPpCcLineCtl, 0x0113);            // AUIonly
    assert(readPpWord(card, kPpSeLineSt) == 0x0114);
    writePpWord(card, kPpCcLineCtl, 0x0013);
    card.setBackend(std::make_unique<pom2::NullNetworkBackend>());
    assert(readPpWord(card, kPpSeLineSt) == 0x0014);

    // Nothing is enabled out of reset.
    assert(!card.chip().receiverEnabled());
    assert(!card.chip().transmitterEnabled());

    std::printf("  power-on defaults OK\n");
}

// [B] DS271F2 Table 12 and §§4.4.16-17. Selecting an interface
// and detecting a link are separate. Check the word through the card.
void testLineSelection()
{
    pom2::UthernetCard card(3);
    constexpr uint16_t lineSt = 0x0134;
    writePpWord(card, kPpCcLineCtl, 0x02D3);  // auto, RX and TX
    assert(readPpWord(card, lineSt) == 0x0114 && "no 10BT partner selects AUI");
    card.setBackend(std::make_unique<pom2::LoopbackNetworkBackend>());
    assert(readPpWord(card, lineSt) == 0x1294);
    writePpWord(card, kPpCcLineCtl, 0x03D3);  // AUIonly has priority
    assert(readPpWord(card, lineSt) == 0x0114);
    writePpWord(card, kPpCcLineCtl, 0x02D3);
    setPpPointer(card, lineSt);
    assert(card.deviceSelectRead(kPpDataLo) == 0x94);
    card.setBackend(std::make_unique<pom2::NullNetworkBackend>());
    assert(card.deviceSelectRead(kPpDataHi) == 0x12 && "finish the word latched before unplug");
    assert(readPpWord(card, lineSt) == 0x0114);
    for (uint16_t ctl : {0x0053, 0x0093, 0x00D3}) {
        writePpWord(card, kPpCcLineCtl, ctl);
        assert(readPpWord(card, lineSt) == 0x0214 && "10BT selected, link failed");
    }
    writePpWord(card, kPpCcSelfCtl, 0x0055);  // RESET
    assert(readPpWord(card, lineSt) == 0x0014);
}

void testPacketPagePointer()
{
    pom2::UthernetCard card(3);

    // Bits 0x3000 always read back set (`cs8900a.cpp:1399-1408 @ mame0289`).
    setPpPointer(card, 0x0000);
    assert(card.chip().packetPagePointer() == 0x3000);
    // [B] DS271F5 §4.10.5 p.76: bits C, D, E are read-only and "will always
    // read as 011b" — a written bit E does not stick (MAME keeps it).
    setPpPointer(card, 0x7000);
    assert(card.chip().packetPagePointer() == 0x3000);
    assert(card.deviceSelectRead(kPpPtrHi) == 0x30);
    setPpPointer(card, 0xC000);
    assert(card.chip().packetPagePointer() == 0xB000);

    // Auto-increment advances by ONE per access, not two.
    card.deviceSelectWrite(kPpPtrLo, 0x00);
    card.deviceSelectWrite(kPpPtrHi, 0x80);   // 0x8000 → | 0x3000 = 0xB000
    assert(card.chip().packetPagePointer() == 0xB000);
    (void)card.deviceSelectRead(kPpDataLo);
    assert(card.chip().packetPagePointer() == 0xB001);
    (void)card.deviceSelectRead(kPpDataHi);
    assert(card.chip().packetPagePointer() == 0xB002);

    std::printf("  PacketPage pointer OK\n");
}

void testPacketPagePointerResets()
{
    pom2::UthernetCard card(3);
    setPpPointer(card, 0x8412);
    assert(card.chip().packetPagePointer() == 0xB412);

    card.onReset();

    // A reset restores the documented signature, including the absence of
    // auto-increment. A stale pointer sends the next data-port access to an
    // arbitrary register left by the previous driver.
    assert(card.chip().packetPagePointer() == 0x3000);
    assert(card.deviceSelectRead(kPpPtrLo) == 0x00);
    assert(card.deviceSelectRead(kPpPtrHi) == 0x30);

    // SelfCtl RESET takes the same reset path after its register write.
    writePpWord(card, kPpCcSelfCtl, 0x0055);
    assert(card.chip().packetPagePointer() == 0x3000);
    std::printf("  PacketPage pointer resets to $3000\n");
}

void testRegisterSelfAddress()
{
    pom2::UthernetCard card(3);

    // Write LineCtl with a deliberately wrong register number in the low
    // 6 bits; the chip must rewrite them to 0x13.
    writePpWord(card, kPpCcLineCtl, 0x00C0);
    assert((readPpWord(card, kPpCcLineCtl) & 0x3F) == 0x13);
    // ...and the enable bits survived the fixup.
    assert(card.chip().transmitterEnabled());
    assert(card.chip().receiverEnabled());

    // Status registers are read-only (`cs8900a.cpp:1177-1182 @ mame0289`).
    const uint16_t before = readPpWord(card, kPpSeSelfSt);
    writePpWord(card, kPpSeSelfSt, 0x0000);
    assert(readPpWord(card, kPpSeSelfSt) == before);

    std::printf("  register self-address + read-only OK\n");
}

void testTransmitHandshake()
{
    pom2::UthernetCard card(3);
    auto backend = std::make_unique<pom2::LoopbackNetworkBackend>();
    auto* raw = backend.get();
    card.setBackend(std::move(backend));

    programMac(card, kOurMac);
    enableTxRx(card);

    const std::vector<uint8_t> frame = makeFrame(kOurMac, kOurMac, 64, 0x10);

    // Skipping the BusST step must NOT emit anything: without
    // Rdy4TxNOW observed, txState never reaches READ_BUSST and every
    // RXTXDATA write is discarded (`cs8900a.cpp:644-651`).
    writePpWord(card, 0x0144, 0x00C9);
    writePpWord(card, 0x0146, static_cast<uint16_t>(frame.size()));
    for (size_t i = 0; i < frame.size(); ++i)
        card.deviceSelectWrite((i & 1) ? kRxTxDataHi : kRxTxDataLo, frame[i]);
    assert(raw->queued() == 0);

    // The full handshake does emit.
    transmitFrame(card, frame);
    assert(raw->queued() == 1);

    // And the bytes on the wire are exactly what was pushed.
    std::vector<uint8_t> out(pom2::kMaxEthFrame);
    const int n = raw->receive(out.data(), static_cast<int>(out.size()));
    assert(n == static_cast<int>(frame.size()));
    assert(std::memcmp(out.data(), frame.data(), frame.size()) == 0);

    std::printf("  TX handshake OK (%d bytes on the wire)\n", n);
}

void testTransmitLengthBounds()
{
    pom2::UthernetCard card(3);
    auto backend = std::make_unique<pom2::LoopbackNetworkBackend>();
    auto* raw = backend.get();
    card.setBackend(std::move(backend));
    enableTxRx(card);

    // < 3 bytes: rejected, and the chip reports "space available, no
    // error" (`cs8900a.cpp:870-878`).
    writePpWord(card, 0x0144, 0x00C9);
    writePpWord(card, 0x0146, 0x0002);
    uint16_t busSt = readPpWord(card, kPpSeBusSt);
    assert((busSt & 0x100) == 0x100);   // Rdy4TxNOW
    assert((busSt & 0x080) == 0);       // no TxBidErr

    // Three bytes are legal. With TxPadDis clear, the chip pads the host
    // bytes to 60 before the CRC; the backend transports bytes without FCS.
    writePpWord(card, 0x0144, 0x00C9);
    writePpWord(card, 0x0146, 0x0003);
    busSt = readPpWord(card, kPpSeBusSt);
    assert((busSt & 0x100) != 0);
    assert(card.chip().txState() == 3);
    card.deviceSelectWrite(kRxTxDataLo, 0xDE);
    card.deviceSelectWrite(kRxTxDataHi, 0xAD);
    card.deviceSelectWrite(kRxTxDataLo, 0xBE);
    std::array<uint8_t, 64> padded{};
    const int paddedLen = raw->receive(padded.data(), static_cast<int>(padded.size()));
    assert(paddedLen == 60);
    assert(padded[0] == 0xDE && padded[1] == 0xAD && padded[2] == 0xBE);
    for (int i = 3; i < paddedLen; ++i) assert(padded[static_cast<size_t>(i)] == 0);
    assert((readPpWord(card, 0x0128) & 0x0100) != 0);  // TxOK

    // TxPadDis leaves a short frame untouched when the guest requests one.
    const auto runt = makeFrame(kOurMac, kOurMac, 20, 0x4A);
    writePpWord(card, 0x0144, 0x20C9);
    writePpWord(card, 0x0146, static_cast<uint16_t>(runt.size()));
    (void)readPpWord(card, kPpSeBusSt);
    for (size_t i = 0; i < runt.size(); ++i)
        card.deviceSelectWrite((i & 1) ? kRxTxDataHi : kRxTxDataLo, runt[i]);
    assert(raw->receive(padded.data(), static_cast<int>(padded.size())) ==
           static_cast<int>(runt.size()));
    assert(std::memcmp(padded.data(), runt.data(), runt.size()) == 0);

    // > 1518: rejected WITH TxBidErr (`cs8900a.cpp:879-888`).
    writePpWord(card, 0x0144, 0x00C9);
    writePpWord(card, 0x0146, 0x0800);   // 2048
    busSt = readPpWord(card, kPpSeBusSt);
    assert((busSt & 0x080) == 0x080);   // TxBidErr
    assert((busSt & 0x100) == 0);       // not ready

    assert(raw->queued() == 0);
    std::printf("  TX length bounds OK\n");
}

// A2osX's uthernet.drv writes TxCMD and TxLength through the I/O ports,
// HIGH byte first. The length sent must be the whole register as it stands
// at the BusST read: committing at the high byte paired it with the previous
// frame's low byte (0x0124 then 0x012A went out as 0x0100 and 0x0124 — a
// truncated DHCP exchange slirp never answered, 2026-10-23). A first byte
// that makes the length invalid must not lose the transmit command either.
void testTransmitLengthHighByteFirst()
{
    pom2::UthernetCard card(3);
    auto backend = std::make_unique<pom2::LoopbackNetworkBackend>();
    auto* raw = backend.get();
    card.setBackend(std::move(backend));
    programMac(card, kOurMac);
    enableTxRx(card);

    // `UTHERNET.DRV.S` WRITE: TxCMD hi/lo, TxLength hi/lo, BusST hi/lo.
    auto sendHighFirst = [&](const std::vector<uint8_t>& frame) {
        card.deviceSelectWrite(0x5, 0x00);
        card.deviceSelectWrite(0x4, 0xC9);
        card.deviceSelectWrite(0x7, static_cast<uint8_t>(frame.size() >> 8));
        card.deviceSelectWrite(0x6, static_cast<uint8_t>(frame.size() & 0xFF));
        setPpPointer(card, kPpSeBusSt);
        (void)card.deviceSelectRead(kPpDataHi);
        (void)card.deviceSelectRead(kPpDataLo);
        for (size_t i = 0; i < frame.size(); ++i)
            card.deviceSelectWrite((i & 1) ? kRxTxDataHi : kRxTxDataLo, frame[i]);
    };
    std::vector<uint8_t> out(pom2::kMaxEthFrame);
    for (const size_t len : {size_t{292}, size_t{298}, size_t{64}, size_t{1514}}) {
        const auto frame = makeFrame(kOurMac, kOurMac, len, static_cast<uint8_t>(len));
        sendHighFirst(frame);
        const int n = raw->receive(out.data(), static_cast<int>(out.size()));
        assert(n == static_cast<int>(len));
        assert(std::memcmp(out.data(), frame.data(), len) == 0);
    }
    // After a 1514-byte frame (low byte 0xEA), a high byte of 0x05 reads as
    // 0x05EA — too long — until the low byte arrives and makes it 0x0500.
    const auto frame = makeFrame(kOurMac, kOurMac, 0x500, 0x33);
    sendHighFirst(frame);
    assert(raw->receive(out.data(), static_cast<int>(out.size())) == 0x500);

    std::printf("  TX length written high byte first OK\n");
}

void testReceivePath()
{
    pom2::UthernetCard card(3);
    auto backend = std::make_unique<pom2::LoopbackNetworkBackend>();
    auto* raw = backend.get();
    card.setBackend(std::move(backend));

    programMac(card, kOurMac);
    enableTxRx(card);
    acceptOwnMac(card);

    const std::vector<uint8_t> frame = makeFrame(kOurMac, kOurMac, 64, 0xA0);
    raw->transmit(frame.data(), static_cast<int>(frame.size()));

    // The card services the backend on its cycle hook.
    card.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
    assert(card.chip().queuedFrames() == 1);

    // Reading RxEvent stages the frame (`cs8900a.cpp:942-980`).
    setPpPointer(card, kPpSeRxEvent);
    const uint8_t evLo = card.deviceSelectRead(kPpDataLo);
    const uint8_t evHi = card.deviceSelectRead(kPpDataHi);
    const uint16_t rxEvent = static_cast<uint16_t>(evLo | (evHi << 8));
    assert((rxEvent & 0x0100) != 0);   // RxOK
    assert((rxEvent & 0x0400) != 0);   // IA match
    assert(card.chip().queuedFrames() == 0);

    // The staged receive location is also visible through PacketPage. The
    // status and length must describe the same frame as RXTXDATA below.
    assert(readPpWord(card, 0x0400) == rxEvent);
    assert(readPpWord(card, 0x0402) == frame.size());
    assert(readPpWord(card, 0x0404) ==
           static_cast<uint16_t>(frame[0] | (frame[1] << 8)));

    // Drain through RXTXDATA in the datasheet's order: RxStatus H then L,
    // RxLength H then L, then payload L/H per word.
    const uint8_t statusHi = card.deviceSelectRead(kRxTxDataHi);
    const uint8_t statusLo = card.deviceSelectRead(kRxTxDataLo);
    const uint8_t lenHi    = card.deviceSelectRead(kRxTxDataHi);
    const uint8_t lenLo    = card.deviceSelectRead(kRxTxDataLo);
    const uint16_t status = static_cast<uint16_t>(statusLo | (statusHi << 8));
    const uint16_t length = static_cast<uint16_t>(lenLo | (lenHi << 8));
    assert(status == rxEvent);
    assert(length == frame.size());

    std::vector<uint8_t> got;
    got.reserve(length);
    for (uint16_t i = 0; i < length; ++i)
        got.push_back(card.deviceSelectRead((i & 1) ? kRxTxDataHi : kRxTxDataLo));
    assert(std::memcmp(got.data(), frame.data(), frame.size()) == 0);

    std::printf("  RX path OK (%u bytes recovered)\n", length);
}

void testEmptyRxEventKeepsCommittedFrameStatus()
{
    pom2::UthernetCard card(3);
    auto backend = std::make_unique<pom2::LoopbackNetworkBackend>();
    auto* raw = backend.get();
    card.setBackend(std::move(backend));
    programMac(card, kOurMac);
    enableTxRx(card);
    acceptOwnMac(card);

    const auto frame = makeFrame(kOurMac, kOurMac, 64, 0xA1);
    raw->transmit(frame.data(), static_cast<int>(frame.size()));
    card.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
    const uint16_t event = readPpWord(card, kPpSeRxEvent);
    assert((event & 0x0500) == 0x0500);
    assert(card.chip().queuedFrames() == 0);

    // RxEvent has no new frame to report. Its empty value must not replace
    // the RxStatus of the frame still committed in the receive buffer.
    assert(readPpWord(card, kPpSeRxEvent) == 0x0004);
    assert(card.chip().rxState() == 1);
    assert(readPpWord(card, 0x0400) == event);
    const uint8_t statusHi = card.deviceSelectRead(kRxTxDataHi);
    const uint8_t statusLo = card.deviceSelectRead(kRxTxDataLo);
    assert(static_cast<uint16_t>(statusLo | (statusHi << 8)) == event);
    assert(readPpWord(card, 0x0402) == frame.size());
    std::printf("  empty RxEvent preserves the committed RxStatus\n");
}

void testAddressFilter()
{
    pom2::UthernetCard card(3);
    auto backend = std::make_unique<pom2::LoopbackNetworkBackend>();
    auto* raw = backend.get();
    card.setBackend(std::move(backend));

    programMac(card, kOurMac);
    enableTxRx(card);
    acceptOwnMac(card);

    // A frame for somebody else must not queue at all — the pre-filter in
    // pumpBackend mirrors MAME's recv_start_cb (`cs8900a.cpp:1496`).
    const std::array<uint8_t, 6> otherMac = { 0x02, 0x99, 0x88, 0x77, 0x66, 0x55 };
    const std::vector<uint8_t> stranger = makeFrame(otherMac, otherMac, 64, 0x30);
    raw->transmit(stranger.data(), static_cast<int>(stranger.size()));
    card.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
    assert(card.chip().queuedFrames() == 0);
    assert(card.chip().framesFiltered() == 1);

    // Broadcast is accepted only with the broadcast bit set — which
    // acceptOwnMac() did not set.
    const std::array<uint8_t, 6> bcast = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
    const std::vector<uint8_t> broadcast = makeFrame(bcast, otherMac, 64, 0x40);
    raw->transmit(broadcast.data(), static_cast<int>(broadcast.size()));
    card.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
    assert(card.chip().queuedFrames() == 0);

    // Promiscuous takes everything.
    acceptEverything(card);
    assert(card.chip().promiscuous());
    raw->transmit(stranger.data(), static_cast<int>(stranger.size()));
    card.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
    assert(card.chip().queuedFrames() == 1);

    std::printf("  address filter OK\n");
}

void testReceiveStatusAcceptanceBits()
{
    pom2::UthernetCard card(3);
    auto backend = std::make_unique<pom2::LoopbackNetworkBackend>();
    auto* raw = backend.get();
    card.setBackend(std::move(backend));
    programMac(card, kOurMac);
    enableTxRx(card);

    const auto good = makeFrame(kOurMac, kOurMac, 64, 0x91);
    const auto runt = makeFrame(kOurMac, kOurMac, 59, 0x92);
    // IndividualA alone passes the address filter, but no acceptance bit
    // authorizes either a valid frame or a runt.
    writePpWord(card, kPpCcRxCtl, 0x0405);
    raw->transmit(good.data(), static_cast<int>(good.size()));
    card.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
    assert(card.chip().queuedFrames() == 0);

    // RxOKA accepts the valid frame, but does not accept a runt.
    writePpWord(card, kPpCcRxCtl, 0x0505);
    raw->transmit(good.data(), static_cast<int>(good.size()));
    card.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
    assert(card.chip().queuedFrames() == 1);
    raw->transmit(runt.data(), static_cast<int>(runt.size()));
    card.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
    assert(card.chip().queuedFrames() == 1);

    const uint16_t goodEvent = readPpWord(card, kPpSeRxEvent);
    assert((goodEvent & 0x0100) != 0);

    // RuntA authorizes a short frame independently of RxOKA.
    writePpWord(card, kPpCcRxCtl, 0x2405);
    raw->transmit(runt.data(), static_cast<int>(runt.size()));
    card.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
    assert(card.chip().queuedFrames() == 1);
    const uint16_t runtEvent = readPpWord(card, kPpSeRxEvent);
    assert((runtEvent & 0x2000) != 0);  // Runt
    assert((runtEvent & 0x0100) == 0);  // invalid length is not RxOK
    std::printf("  RxOKA and RuntA gate accepted frames\n");
}

void testRuntIsVisibleThroughIsq()
{
    pom2::UthernetCard card(3);
    auto backend = std::make_unique<pom2::LoopbackNetworkBackend>();
    auto* raw = backend.get();
    card.setBackend(std::move(backend));
    programMac(card, kOurMac);
    enableTxRx(card);
    writePpWord(card, kPpCcRxCtl, 0x2405);  // IndividualA + RuntA

    const auto runt = makeFrame(kOurMac, kOurMac, 59, 0x93);
    raw->transmit(runt.data(), static_cast<int>(runt.size()));
    card.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
    assert(card.chip().queuedFrames() == 1);

    const uint16_t event = readPpWord(card, 0x0120);  // ISQ
    // [B] DS271F5 §4.4.7 p.55: IndividualAdr "if, and only if, RxOK is set
    // and IndividualA is set" — a runt to the IA reads Runt alone.
    assert(event == 0x2004);
    assert(card.chip().queuedFrames() == 0);
    // RxStatus keeps the word; the ISQ read cleared RxEvent ([B] §5.1 p. 78).
    assert(readPpWord(card, 0x0400) == event);
    assert(readPpWord(card, kPpSeRxEvent) == 0x0004);

    // Promiscuous without IndividualA / BroadcastA: the frames are taken,
    // and neither IndividualAdr nor Broadcast is set (same page).
    writePpWord(card, kPpCcRxCtl, 0x0185);  // RxOKA + PromiscuousA
    const auto own = makeFrame(kOurMac, kOurMac, 64, 0x94);
    raw->transmit(own.data(), static_cast<int>(own.size()));
    card.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
    assert(readPpWord(card, kPpSeRxEvent) == 0x0104);
    const std::array<uint8_t, 6> all = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
    const auto bcast = makeFrame(all, kOurMac, 64, 0x95);
    raw->transmit(bcast.data(), static_cast<int>(bcast.size()));
    card.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
    assert(readPpWord(card, kPpSeRxEvent) == 0x0104);
    // With IndividualA and BroadcastA as well, both bits come back.
    writePpWord(card, kPpCcRxCtl, 0x0D85);
    raw->transmit(own.data(), static_cast<int>(own.size()));
    card.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
    assert(readPpWord(card, kPpSeRxEvent) == 0x0504);
    raw->transmit(bcast.data(), static_cast<int>(bcast.size()));
    card.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
    assert(readPpWord(card, kPpSeRxEvent) == 0x0904);
    std::printf("  ISQ announces accepted runt frames; filter bits need their enables\n");
}

void testReceiveFrameLengthsExcludeFcs()
{
    pom2::UthernetCard card(3);
    auto backend = std::make_unique<pom2::LoopbackNetworkBackend>();
    auto* raw = backend.get();
    card.setBackend(std::move(backend));
    programMac(card, kOurMac);
    enableTxRx(card);
    acceptOwnMac(card);

    // The backend supplies no FCS: 60 data bytes make a valid 64-byte
    // wire frame, while 1515 data bytes exceed the 1518-byte wire limit.
    const auto minimum = makeFrame(kOurMac, kOurMac, 60, 0x94);
    transmitFrame(card, minimum);
    card.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
    assert(card.chip().queuedFrames() == 1);
    assert((readPpWord(card, kPpSeRxEvent) & 0x0100) != 0);
    assert(readPpWord(card, 0x0402) == 60);

    const auto maximum = makeFrame(kOurMac, kOurMac, 1514, 0x95);
    raw->transmit(maximum.data(), static_cast<int>(maximum.size()));
    card.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
    assert(card.chip().queuedFrames() == 1);
    assert((readPpWord(card, kPpSeRxEvent) & 0x0100) != 0);
    assert(readPpWord(card, 0x0402) == 1514);

    writePpWord(card, kPpCcRxCtl, 0x4405);  // IndividualA + ExtradataA
    const auto oversized = makeFrame(kOurMac, kOurMac, 1515, 0x96);
    raw->transmit(oversized.data(), static_cast<int>(oversized.size()));
    card.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
    assert(card.chip().queuedFrames() == 1);
    const uint16_t extraEvent = readPpWord(card, kPpSeRxEvent);
    assert((extraEvent & 0x4000) != 0);
    assert((extraEvent & 0x0100) == 0);
    assert(readPpWord(card, 0x0402) == 1514);

    writePpWord(card, kPpCcRxCtl, 0x2085);  // PromiscuousA + RuntA
    const std::vector<uint8_t> tiny = { 0x02, 0x11, 0x22, 0x33 };
    raw->transmit(tiny.data(), static_cast<int>(tiny.size()));
    card.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
    assert(card.chip().queuedFrames() == 1);
    assert((readPpWord(card, kPpSeRxEvent) & 0x2000) != 0);
    assert(readPpWord(card, 0x0402) == tiny.size());

    std::printf("  receive lengths exclude backend FCS\n");
}

void testReceiveBufferCrc()
{
    pom2::UthernetCard card(3);
    auto backend = std::make_unique<pom2::LoopbackNetworkBackend>();
    auto* raw = backend.get();
    card.setBackend(std::move(backend));
    programMac(card, kOurMac);
    enableTxRx(card);
    acceptOwnMac(card);
    writePpWord(card, kPpCcRxCfg, 0x0803);  // BufferCRC

    const auto frame = makeFrame(kOurMac, kOurMac, 60, 0x97);
    raw->transmit(frame.data(), static_cast<int>(frame.size()));
    card.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
    assert((readPpWord(card, kPpSeRxEvent) & 0x0100) != 0);
    assert(readPpWord(card, 0x0402) == 64);
    // CRC-32/IEEE for this frame is 0x7B35E596, sent low byte first.
    assert(readPpWord(card, 0x0404 + 60) == 0xE596);
    assert(readPpWord(card, 0x0404 + 62) == 0x7B35);

    (void)card.deviceSelectRead(kRxTxDataHi);  // RxStatus high
    (void)card.deviceSelectRead(kRxTxDataLo);  // RxStatus low
    const uint8_t lenHi = card.deviceSelectRead(kRxTxDataHi);
    const uint8_t lenLo = card.deviceSelectRead(kRxTxDataLo);
    assert(static_cast<uint16_t>(lenLo | (lenHi << 8)) == 64);
    for (size_t i = 0; i < frame.size(); ++i)
        assert(card.deviceSelectRead((i & 1) ? kRxTxDataHi : kRxTxDataLo) == frame[i]);
    const uint8_t expectedCrc[] = { 0x96, 0xE5, 0x35, 0x7B };
    for (size_t i = 0; i < 4; ++i)
        assert(card.deviceSelectRead((i & 1) ? kRxTxDataHi : kRxTxDataLo) == expectedCrc[i]);

    const auto maximum = makeFrame(kOurMac, kOurMac, 1514, 0x98);
    raw->transmit(maximum.data(), static_cast<int>(maximum.size()));
    card.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
    // Reception has already finished; a later register write cannot remove
    // the CRC from this queued frame.
    writePpWord(card, kPpCcRxCfg, 0x0003);
    assert((readPpWord(card, kPpSeRxEvent) & 0x0100) != 0);
    assert(readPpWord(card, 0x0402) == 1518);

    raw->transmit(frame.data(), static_cast<int>(frame.size()));
    card.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
    assert((readPpWord(card, kPpSeRxEvent) & 0x0100) != 0);
    assert(readPpWord(card, 0x0402) == 60);
    std::printf("  BufferCRC appends FCS and updates RxLength\n");
}

void testRuntMinimumAddressBytes()
{
    pom2::UthernetCard card(3);
    auto backend = std::make_unique<pom2::LoopbackNetworkBackend>();
    auto* raw = backend.get();
    card.setBackend(std::move(backend));
    programMac(card, kOurMac);
    enableTxRx(card);
    writePpWord(card, kPpCcRxCtl, 0x2405);  // IndividualA + RuntA

    std::vector<uint8_t> tiny(kOurMac.begin(), kOurMac.end());
    tiny.push_back(0x11);  // 7 data bytes, 11 on wire with FCS
    raw->transmit(tiny.data(), static_cast<int>(tiny.size()));
    card.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
    assert(card.chip().queuedFrames() == 1);
    // [B] DS271F5 §4.4.7 p.55: no IndividualAdr without RxOK (was 0x2404).
    assert(readPpWord(card, kPpSeRxEvent) == 0x2004);
    assert(readPpWord(card, 0x0402) == tiny.size());
    std::printf("  seven-byte runt is accepted with its FCS-free length\n");
}

void testQueuedFrameKeepsArrivalFilterDecision()
{
    pom2::UthernetCard card(3);
    auto backend = std::make_unique<pom2::LoopbackNetworkBackend>();
    auto* raw = backend.get();
    card.setBackend(std::move(backend));
    programMac(card, kOurMac);
    enableTxRx(card);
    acceptOwnMac(card);

    const auto frame = makeFrame(kOurMac, kOurMac, 64, 0x94);
    raw->transmit(frame.data(), static_cast<int>(frame.size()));
    card.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
    assert(card.chip().queuedFrames() == 1);

    // The receive decision and IA status belong to the arrival, even if the
    // driver reprograms both the filter and its address before reading.
    writePpWord(card, kPpCcRxCtl, 0x0005);
    programMac(card, { 0x02, 0x66, 0x77, 0x88, 0x99, 0xAA });
    const uint16_t event = readPpWord(card, kPpSeRxEvent);
    assert((event & 0x0500) == 0x0500);  // RxOK + IndividualA
    assert(card.chip().framesReceived() == 1);
    assert(card.chip().framesFiltered() == 0);
    assert(readPpWord(card, 0x0402) == frame.size());
    std::printf("  queued frames keep their arrival filter decision\n");
}

void testRxSkipDiscardsOnlyCommittedReceive()
{
    pom2::UthernetCard card(3);
    auto backend = std::make_unique<pom2::LoopbackNetworkBackend>();
    auto* raw = backend.get();
    card.setBackend(std::move(backend));
    programMac(card, kOurMac);
    enableTxRx(card);
    acceptOwnMac(card);

    const auto first = makeFrame(kOurMac, kOurMac, 64, 0x31);
    const auto second = makeFrame(kOurMac, kOurMac, 64, 0x72);
    raw->transmit(first.data(), static_cast<int>(first.size()));
    raw->transmit(second.data(), static_cast<int>(second.size()));
    card.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
    assert(card.chip().queuedFrames() == 2);
    assert((readPpWord(card, kPpSeRxEvent) & 0x0100) != 0);
    assert(card.chip().rxState() == 1);
    assert(card.chip().queuedFrames() == 1);

    // Skip_1 is RxCFG bit 6: discard this committed receive frame, not
    // the waiting frame or a concurrent transmit handshake.
    writePpWord(card, 0x0144, 0x00C9);
    writePpWord(card, 0x0146, static_cast<uint16_t>(first.size()));
    (void)readPpWord(card, kPpSeBusSt);
    assert(card.chip().txState() == 3);
    writePpWord(card, kPpCcRxCfg, 0x0043);
    assert((readPpWord(card, kPpCcRxCfg) & 0x0040) == 0);
    assert(card.chip().rxState() == 0);
    assert(card.deviceSelectRead(kRxTxDataHi) == 0);
    assert(card.chip().queuedFrames() == 1);
    assert(card.chip().txState() == 3);

    for (size_t i = 0; i < first.size(); ++i)
        card.deviceSelectWrite((i & 1) ? kRxTxDataHi : kRxTxDataLo, first[i]);
    assert(card.chip().framesSent() == 1);
    assert((readPpWord(card, kPpSeRxEvent) & 0x0100) != 0);
    assert(card.chip().queuedFrames() == 0);
    assert(readPpWord(card, 0x0412) ==
           static_cast<uint16_t>(second[14] | (second[15] << 8)));

    // The same skip must invalidate an ISQ-staged frame. Otherwise the next
    // direct RxEvent read repeats its discarded status instead of advancing.
    pom2::UthernetCard isqCard(3);
    auto isqBackend = std::make_unique<pom2::LoopbackNetworkBackend>();
    auto* isqRaw = isqBackend.get();
    isqCard.setBackend(std::move(isqBackend));
    programMac(isqCard, kOurMac);
    enableTxRx(isqCard);
    acceptOwnMac(isqCard);
    isqRaw->transmit(first.data(), static_cast<int>(first.size()));
    isqRaw->transmit(second.data(), static_cast<int>(second.size()));
    isqCard.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
    assert((readPpWord(isqCard, 0x0120) & 0x0100) != 0);
    writePpWord(isqCard, kPpCcRxCfg, 0x0043);
    assert(isqCard.chip().rxState() == 0);
    assert((readPpWord(isqCard, kPpSeRxEvent) & 0x0100) != 0);
    assert(isqCard.chip().queuedFrames() == 0);
    assert(readPpWord(isqCard, 0x0412) ==
           static_cast<uint16_t>(second[14] | (second[15] << 8)));
    std::printf("  RxCFG.Skip_1 discards only the committed receive frame\n");
}

void testMulticastUsesGroupBit()
{
    pom2::UthernetCard card(3);
    auto backend = std::make_unique<pom2::LoopbackNetworkBackend>();
    auto* raw = backend.get();
    card.setBackend(std::move(backend));
    enableTxRx(card);
    // Accept hashed multicast only; neither promiscuous nor hashed unicast.
    writePpWord(card, kPpCcRxCtl, 0x0305);
    for (uint16_t addr = 0x0150; addr < 0x0158; addr += 2)
        writePpWord(card, addr, 0xFFFF);

    const std::array<uint8_t, 6> group = { 0x01, 0x00, 0x5E, 0x00, 0x00, 0x01 };
    const auto multicast = makeFrame(group, kOurMac, 64, 0x71);
    raw->transmit(multicast.data(), static_cast<int>(multicast.size()));
    card.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
    assert(card.chip().queuedFrames() == 1 &&
           "the I/G bit is bit 0 of the first destination octet");

    const std::array<uint8_t, 6> individual = { 0x80, 0x00, 0x5E, 0x00, 0x00, 0x01 };
    const auto unicast = makeFrame(individual, kOurMac, 64, 0x72);
    raw->transmit(unicast.data(), static_cast<int>(unicast.size()));
    card.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
    assert(card.chip().queuedFrames() == 1 &&
           "bit 7 alone does not make an address multicast");

    std::printf("  multicast I/G bit OK\n");
}

void testHashFilteredRxEventFormat()
{
    pom2::UthernetCard card(3);
    auto backend = std::make_unique<pom2::LoopbackNetworkBackend>();
    auto* raw = backend.get();
    card.setBackend(std::move(backend));
    enableTxRx(card);
    for (uint16_t addr = 0x0150; addr < 0x0158; addr += 2)
        writePpWord(card, addr, 0xFFFF);

    // CRC-32 hash indices are 54 for 01:00:5e:00:00:01 and 34 for
    // 04:00:5e:00:00:01. Bits 15..10 carry that six-bit index, bit 9
    // reports Hashed, and bit 6 reports an individual-address hash.
    const std::array<uint8_t, 6> group = { 0x01, 0x00, 0x5E, 0x00, 0x00, 0x01 };
    const std::array<uint8_t, 6> individual = { 0x04, 0x00, 0x5E, 0x00, 0x00, 0x01 };
    writePpWord(card, kPpCcRxCtl, 0x0305);  // RxOKA + MulticastA
    const auto multicast = makeFrame(group, kOurMac, 64, 0x41);
    raw->transmit(multicast.data(), static_cast<int>(multicast.size()));
    card.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
    assert(card.chip().queuedFrames() == 1);
    assert(readPpWord(card, kPpSeRxEvent) ==
           static_cast<uint16_t>(0x0304 | (54 << 10)));

    const auto unicast = makeFrame(individual, kOurMac, 64, 0x42);
    // [B] DS271F2 pp. 55, 85, 88. Use the documented filter-change
    // sequence after reception but before reading the completed frame.
    for (bool enabled : {true, false}) {
        writePpWord(card, kPpCcRxCtl, enabled ? 0x0145 : 0x0185);
        raw->transmit(unicast.data(), static_cast<int>(unicast.size()));
        card.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
        assert(card.chip().queuedFrames() == 1);
        writePpWord(card, kPpCcLineCtl, 0x0093);  // SerRxON off
        writePpWord(card, kPpCcRxCtl, enabled ? 0x0185 : 0x0145);
        enableTxRx(card);
        const uint16_t expected = (34 << 10) | (enabled ? 0x0344 : 0x0304);
        assert(readPpWord(card, kPpSeRxEvent) == expected);
        assert(readPpWord(card, 0x0400) == expected); // RxStatus
    }

    // A runt that passes the same address filter uses the ordinary error
    // status word; the alternate hash-index format requires RxOK.
    writePpWord(card, kPpCcRxCtl, 0x2205);  // RuntA + MulticastA
    const auto runt = makeFrame(group, kOurMac, 59, 0x43);
    raw->transmit(runt.data(), static_cast<int>(runt.size()));
    card.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
    assert(card.chip().queuedFrames() == 1);
    assert(readPpWord(card, kPpSeRxEvent) == 0x2004);
    std::printf("  hash-filtered RxEvent index and flags OK\n");
}

void testDisabledReceiverDropsIncomingFrames()
{
    pom2::UthernetCard card(3);
    auto backend = std::make_unique<pom2::LoopbackNetworkBackend>();
    auto* raw = backend.get();
    card.setBackend(std::move(backend));
    programMac(card, kOurMac);
    acceptEverything(card);
    assert(!card.chip().receiverEnabled());

    const auto early = makeFrame(kOurMac, kOurMac, 64, 0x81);
    raw->transmit(early.data(), static_cast<int>(early.size()));
    card.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
    assert(card.chip().queuedFrames() == 0 &&
           "SerRxON clear must ignore incoming frames");

    enableTxRx(card);
    card.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
    assert(card.chip().queuedFrames() == 0 &&
           "a frame received while disabled must not reappear later");

    const auto late = makeFrame(kOurMac, kOurMac, 64, 0x82);
    raw->transmit(late.data(), static_cast<int>(late.size()));
    card.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
    assert(card.chip().queuedFrames() == 1);
    std::printf("  disabled receiver drops incoming frames\n");
}

// SerRxON stops arrivals, not the frames already in the chip.
// [B] DS271F2 (Jan 2004), page images: § 4.4.16 p. 62 "no subsequent receive
// packets"; § 5.2.5 p. 85 lists how a committed frame is freed, and SerRxON is
// not in the list; p. 88 has a driver clear it to change the DA filter.
void testSerRxOffKeepsBufferedFrames()
{
    pom2::UthernetCard card(3);
    auto backend = std::make_unique<pom2::LoopbackNetworkBackend>();
    auto* raw = backend.get();
    card.setBackend(std::move(backend));
    programMac(card, kOurMac);
    enableTxRx(card);
    acceptOwnMac(card);
    constexpr size_t kLen = 64;
    std::vector<std::vector<uint8_t>> frames;
    for (int i = 0; i < 3; ++i) {
        frames.push_back(makeFrame(kOurMac, kOurMac, kLen, static_cast<uint8_t>(0x10 * (i + 1))));
        raw->transmit(frames.back().data(), static_cast<int>(kLen));
        card.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
    }
    const auto readFrom = [&](const std::vector<uint8_t>& f, size_t from) {
        for (size_t i = from; i < kLen; ++i)
            assert(card.deviceSelectRead((i & 1) ? kRxTxDataHi : kRxTxDataLo) == f[i]);
    };
    const auto skipHeader = [&] {
        for (int k = 0; k < 2; ++k) {
            (void)card.deviceSelectRead(kRxTxDataHi);
            (void)card.deviceSelectRead(kRxTxDataLo);
        }
    };
    assert(readPpWord(card, kPpSeRxEvent) & 0x0100);
    skipHeader();
    for (size_t i = 0; i < 20; ++i)
        assert(card.deviceSelectRead((i & 1) ? kRxTxDataHi : kRxTxDataLo) == frames[0][i]);

    writePpWord(card, kPpCcLineCtl, 0x0093);                 // SerTxON alone
    assert(!card.chip().receiverEnabled() && card.chip().transmitterEnabled());
    readFrom(frames[0], 20);                                 // the rest of it
    assert(readPpWord(card, kPpSeRxEvent) & 0x0100);         // by RxEvent
    skipHeader();
    readFrom(frames[1], 0);
    assert(readPpWord(card, kPpSeIsq) & 0x0100);             // by the ISQ
    skipHeader();
    readFrom(frames[2], 0);
    assert(readPpWord(card, kPpSeRxEvent) == 0x0004 && "nothing left to announce");
    std::printf("  SerRxON clear keeps the buffered frames\n");
}

// SerRxON and SerTxON are independent ([B] DS271F2 § 4.4.16 p. 62): moving the
// receiver between BusST and the data must not cancel the transmit.
void testSerRxChangeKeepsTransmit()
{
    pom2::UthernetCard card(3);
    card.setBackend(std::make_unique<pom2::LoopbackNetworkBackend>());
    programMac(card, kOurMac);
    writePpWord(card, kPpCcLineCtl, 0x0093);                 // SerTxON alone
    const auto f = makeFrame(kOurMac, kOurMac, 64, 0x10);
    writePpWord(card, 0x0144, 0x00C9);
    writePpWord(card, 0x0146, 64);
    assert(readPpWord(card, kPpSeBusSt) & 0x0100);
    enableTxRx(card);
    for (size_t i = 0; i < f.size(); ++i)
        card.deviceSelectWrite((i & 1) ? kRxTxDataHi : kRxTxDataLo, f[i]);
    assert(card.chip().framesSent() == 1);
    assert(readPpWord(card, kPpSeTxEvent) & 0x0100);
    std::printf("  SerRxON change keeps the transmit\n");
}

// InhibitCRC: the driver's last four bytes are the FCS, which a backend never
// carries ([B] DS271F2 Table 36 p. 106, page image).
void testInhibitCrcStripsTheFcs()
{
    const auto sentLength = [](uint16_t txCmd, size_t len) {
        pom2::UthernetCard card(3);
        auto backend = std::make_unique<pom2::LoopbackNetworkBackend>();
        auto* raw = backend.get();
        card.setBackend(std::move(backend));
        programMac(card, kOurMac);
        writePpWord(card, kPpCcLineCtl, 0x0093);
        writePpWord(card, 0x0144, txCmd);
        writePpWord(card, 0x0146, static_cast<uint16_t>(len));
        (void)readPpWord(card, kPpSeBusSt);
        const auto f = makeFrame(kOurMac, kOurMac, len, 0x10);
        for (size_t i = 0; i < len; ++i)
            card.deviceSelectWrite((i & 1) ? kRxTxDataHi : kRxTxDataLo, f[i]);
        assert(card.chip().framesSent() == 1);
        std::array<uint8_t, 1600> got{};
        const int n = raw->receive(got.data(), static_cast<int>(got.size()));
        assert(n > 0 && std::memcmp(got.data(), f.data(), std::min<size_t>(len, 14)) == 0);
        return n;
    };
    assert(sentLength(0x10C9, 1518) == 1514);
    assert(sentLength(0x10C9, 64) == 60);
    assert(sentLength(0x00C9, 1514) == 1514);
    assert(sentLength(0x00C9, 64) == 64);
    std::printf("  InhibitCRC: the FCS stays off the wire format\n");
}

void testSnapshotRoundTrip()
{
    pom2::UthernetCard card(3);
    card.setBackend(std::make_unique<pom2::LoopbackNetworkBackend>());

    programMac(card, kOurMac);
    enableTxRx(card);
    acceptEverything(card);
    setPpPointer(card, 0x0412);

    std::vector<uint8_t> blob;
    card.appendSnapshotState(blob);
    assert(!blob.empty());

    // A fresh card is nothing like the configured one...
    pom2::UthernetCard restored(3);
    assert(!restored.chip().transmitterEnabled());

    restored.loadSnapshotState(blob.data(), blob.size());
    assert(restored.chip().transmitterEnabled());
    assert(restored.chip().receiverEnabled());
    assert(restored.chip().promiscuous());
    assert(restored.chip().packetPagePointer() == card.chip().packetPagePointer());
    assert(restored.chip().macAddress() == card.chip().macAddress());

    // A blob from a different card in that slot must be ignored, not
    // misparsed (SlotPeripheral.h contract).
    std::vector<uint8_t> foreign(blob.size(), 0xAB);
    pom2::UthernetCard untouched(3);
    untouched.loadSnapshotState(foreign.data(), foreign.size());
    assert(!untouched.chip().transmitterEnabled());

    std::printf("  snapshot round-trip OK (%zu bytes)\n", blob.size());
}

// A snapshot is a FILE. A corrupt or hand-edited one must leave the transmit
// handshake COHERENT, because `transmitByte` releases the frame on
// `txCount_ == txLength_` exactly: restore a count ABOVE the length and the
// equality never comes round, so every byte the driver pushes for the frame
// it was in the middle of disappears and it waits for a completion that can
// never arrive. Same for a state byte outside the four-step enum — it is
// compared for equality at each step, so a fifth value simply never advances.
void testSnapshotCorruptTxStateIsClamped()
{
    pom2::UthernetCard card(3);
    card.setBackend(std::make_unique<pom2::LoopbackNetworkBackend>());
    programMac(card, kOurMac);
    enableTxRx(card);

    std::vector<uint8_t> blob;
    card.appendSnapshotState(blob);

    // Field offsets inside the blob. The CARD writes its own magic(4) +
    // version(2) first, then the CHIP writes magic(4), version(2), mac(6),
    // hash(8), I/O regs, PacketPage, ppPtr(2), recvControl(2), flags(1), and
    // then txBuffer/rxBuffer/txCount/rxCount/txLength/rxLength (2 each)
    // followed by txState/rxState (1 each).
    const size_t base = 6 +                       // the card's own header
                        4 + 2 + 6 + 8 +
                        pom2::Cs8900aDevice::kIoRegisterCount +
                        pom2::Cs8900aDevice::kPacketPageSize + 2 + 2 + 1;
    const size_t txCountAt  = base + 4;
    const size_t txLengthAt = base + 8;
    const size_t txStateAt  = base + 12;
    const size_t rxStateAt  = base + 13;
    // Everything after the states: rxEventReadMask(2) + five counters (8
    // each) + the ISQ staged-frame flag (1, v3). Asserted so a layout change
    // fails HERE rather than silently corrupting another field and passing.
    assert(blob.size() == base + 14 + 2 + 40 + 1 &&
           "snapshot layout moved — fix the offsets above");

    auto putU16At = [&blob](size_t at, uint16_t v) {
        blob[at]     = static_cast<uint8_t>(v & 0xFF);
        blob[at + 1] = static_cast<uint8_t>(v >> 8);
    };
    putU16At(txLengthAt, 64);
    putU16At(txCountAt, 1000);        // > txLength: unreachable equality
    blob[txStateAt] = 3;              // READ_BUSST — "pushing payload now"
    blob[rxStateAt] = 0x7F;           // outside the two-value enum

    pom2::UthernetCard restored(3);
    restored.setBackend(std::make_unique<pom2::LoopbackNetworkBackend>());
    restored.loadSnapshotState(blob.data(), blob.size());

    assert(restored.chip().txCount() <= restored.chip().txLength());
    assert(restored.chip().txState() == 0 && "an impossible count restores to idle");
    assert(restored.chip().rxState() <= 1);

    // And the card still transmits: the restore left a startable machine, not
    // a wedged one.
    auto backend = std::make_unique<pom2::LoopbackNetworkBackend>();
    auto* raw = backend.get();
    restored.setBackend(std::move(backend));
    const std::vector<uint8_t> frame = makeFrame(kOurMac, kOurMac, 64, 0x20);
    transmitFrame(restored, frame);
    assert(raw->queued() == 1);

    // A txState outside the enum is refused the same way.
    blob[txStateAt] = 9;
    putU16At(txCountAt, 0);
    pom2::UthernetCard restored2(3);
    restored2.loadSnapshotState(blob.data(), blob.size());
    assert(restored2.chip().txState() == 0);

    std::printf("  corrupt transmit state restores coherent\n");
}

// The chip keeps its programmed IA across a bus reset — an [F] stand-in:
// [B] CS8900A DS271F4 § 4.6.2 makes it undefined after a reset when there
// is no EEPROM. UthernetCard::onReset used to re-stamp kDefaultMac,
// silently reverting the guest's address on every Ctrl-Reset (bug-hunt
// 2026-07-28).
//
// A power cycle is different: [B] IET8900 PB1 p. 2, the module has no
// EEPROM, so nothing on the card can carry a guest's address across a
// power loss. The default onPowerCycle() was onReset(), and a guest IA
// survived a cold boot until 2026-11-29 (docs/audits/reset-wiring-2026-11-29.md § 3).
void testMacSurvivesCardReset()
{
    pom2::UthernetCard card(3);
    programMac(card, kOurMac);
    assert(card.chip().macAddress() == kOurMac);

    card.onReset();
    assert(card.chip().macAddress() == kOurMac);
    assert(readPpWord(card, kPpMacAddr) ==
           static_cast<uint16_t>(kOurMac[0] | (kOurMac[1] << 8)));
    // The rest of the chip DID reset: RxCTL is back to its register number.
    writePpWord(card, kPpCcRxCtl, 0x0D05);
    card.onReset();
    assert(readPpWord(card, kPpCcRxCtl) == 0x0005);
    std::printf("  programmed MAC survives a bus reset\n");

    // Power off and on: the configured address comes back — the default...
    card.onPowerCycle();
    assert(card.chip().macAddress() == pom2::UthernetCard::kDefaultMac);
    assert(readPpWord(card, kPpMacAddr) ==
           static_cast<uint16_t>(pom2::UthernetCard::kDefaultMac[0] |
                                 (pom2::UthernetCard::kDefaultMac[1] << 8)));
    // ...or the one set from the host side, whatever the guest wrote since.
    const std::array<uint8_t, 6> hostMac = { 0x02, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE };
    card.setMacAddress(hostMac);
    assert(card.configuredMacAddress() == hostMac);
    programMac(card, kOurMac);
    card.onPowerCycle();
    assert(card.chip().macAddress() == hostMac);
    std::printf("  a power cycle puts the configured MAC back\n");
}

// ── Bug-hunt pins (2026-09-06) ────────────────────────────────────────

constexpr uint16_t kPpSeBufEvent = 0x012C;
constexpr uint16_t kPpSeRxMiss   = 0x0130;

// The Interrupt Status Queue must actually report events.
//
// $C0n8/9 is the whole interrupt-driven idiom on a card whose INTn the
// Uthernet I never wired: a driver reads the ISQ in a loop until it comes
// back 0 and acts on what it got. It was hard-wired to 0, so the loop exited
// immediately every time and no frame was ever noticed — the driver's own
// RxEvent read is what pops one, and it never got that far.
// [B] DS271F5 §4.4.5 p.53, §5.1 p.78.
void testInterruptStatusQueue()
{
    pom2::UthernetCard card(3);
    auto backend = std::make_unique<pom2::LoopbackNetworkBackend>();
    auto* raw = backend.get();
    card.setBackend(std::move(backend));

    programMac(card, kOurMac);
    enableTxRx(card);
    acceptOwnMac(card);

    // An idle chip's queue is empty — "read until 0" must still terminate.
    assert(readPpWord(card, kPpSeIsq) == 0x0000);

    // A received frame surfaces as RxEvent, with RxOK and the IA match.
    const std::vector<uint8_t> frame = makeFrame(kOurMac, kOurMac, 64, 0xA0);
    raw->transmit(frame.data(), static_cast<int>(frame.size()));
    card.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
    assert(card.chip().queuedFrames() == 1);

    const uint16_t isq = readPpWord(card, kPpSeIsq);
    assert((isq & 0x003F) == 0x04);    // RxEvent's own register number
    assert(isq & 0x0100);              // RxOK
    assert(isq & 0x0400);              // IA match
    assert(card.chip().queuedFrames() == 0);
    // ...and the frame is staged, not skipped: the payload is still there.
    assert(card.chip().rxState() == 1);

    // Nothing else pending once it has been reported.
    assert(readPpWord(card, kPpSeIsq) == 0x0000);

    std::printf("  ISQ reports RxEvent (was hard-wired to 0)\n");
}

// A completed transmit must set TxOK. A driver that waits for it before
// staging the next frame stalled after its first packet, forever.
// [B] DS271F5 §4.4.10 p.57.
void testTxEventReportsTxOk()
{
    pom2::UthernetCard card(3);
    auto backend = std::make_unique<pom2::LoopbackNetworkBackend>();
    card.setBackend(std::move(backend));

    programMac(card, kOurMac);
    enableTxRx(card);
    assert((readPpWord(card, kPpSeTxEvent) & 0xFFC0) == 0);

    transmitFrame(card, makeFrame(kOurMac, kOurMac, 64, 0x10));
    assert(card.chip().framesSent() == 1);
    assert(readPpWord(card, kPpSeTxEvent) & 0x0100);      // TxOK
    // Reading an event register clears it: polled directly, the completion
    // is reported once, and the ISQ does not report it again.
    assert(readPpWord(card, kPpSeTxEvent) == 0x0008);
    assert(readPpWord(card, kPpSeIsq) == 0x0000);

    // Through the ISQ, which clears it too — once TxOKiE (TxCFG bit 8) maps
    // it there ([B] DS271F5 §5.1 p.78, §4.4.9 p.57).
    writePpWord(card, 0x0106, 0x0107);
    transmitFrame(card, makeFrame(kOurMac, kOurMac, 64, 0x11));
    const uint16_t isq = readPpWord(card, kPpSeIsq);
    assert((isq & 0x003F) == 0x08 && (isq & 0x0100));     // TxEvent + TxOK
    assert(readPpWord(card, kPpSeIsq) == 0x0000);
    assert(readPpWord(card, kPpSeTxEvent) == 0x0008);

    std::printf("  TxEvent reports TxOK on release\n");
}

// The inbound queue is bounded in BYTES, drops the frame ARRIVING, and says
// so in RxMISS + BufEvent.
//
// The chip holds its receive frames in 4 KB of on-chip buffer ([B] DS271F5
// §1.1.2 p.8) and counts what it could not take in RxMISS (§4.4.14 p.61). A 4096-ENTRY
// queue that dropped the OLDEST was ~6 MB of host memory and minutes of
// backlog, and it replayed packets whose senders had long given up.
void testRxQueueIsByteBoundedAndCountsMisses()
{
    pom2::UthernetCard card(3);
    auto backend = std::make_unique<pom2::LoopbackNetworkBackend>();
    auto* raw = backend.get();
    card.setBackend(std::move(backend));

    programMac(card, kOurMac);
    enableTxRx(card);
    acceptOwnMac(card);

    // Six MTU-ish frames is well past 4 KB. Each one is distinguishable by
    // its payload seed, so "which ones survived" is checkable.
    constexpr int kFrames = 6;
    constexpr size_t kLen = 1024;
    for (int i = 0; i < kFrames; ++i) {
        const auto f = makeFrame(kOurMac, kOurMac, kLen,
                                 static_cast<uint8_t>(0x10 * (i + 1)));
        raw->transmit(f.data(), static_cast<int>(f.size()));
        card.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
    }

    // Four fit in 4 KB; the rest were missed, not silently substituted.
    assert(card.chip().queuedFrames() == 4);
    assert(card.chip().framesMissed() == static_cast<uint64_t>(kFrames - 4));

    // RxMISS carries the count in bits 6-15 with its own register number in
    // the low 6 (§4.4.14 p.61), and BufEvent flags that it moved (§4.4.13
    // pp.60-61).
    const uint16_t miss = readPpWord(card, kPpSeRxMiss);
    assert((miss & 0x003F) == 0x10);
    assert((miss >> 6) == (kFrames - 4));
    // RX_MISS is BIT 10 ($0400). $0200 is TX_UNDERRUN — see the layout
    // quoted at kBufEventRxMiss in Cs8900aDevice.cpp.
    assert(readPpWord(card, kPpSeBufEvent) & 0x0400);   // RxMiss

    // The FIRST frame is the one still at the head — the oldest survived,
    // the newest were dropped. Reading RxEvent pops it.
    setPpPointer(card, kPpSeRxEvent);
    (void)card.deviceSelectRead(kPpDataLo);
    (void)card.deviceSelectRead(kPpDataHi);
    (void)card.deviceSelectRead(kRxTxDataHi);   // RxStatus H
    (void)card.deviceSelectRead(kRxTxDataLo);   // RxStatus L
    (void)card.deviceSelectRead(kRxTxDataHi);   // RxLength H
    (void)card.deviceSelectRead(kRxTxDataLo);   // RxLength L
    std::vector<uint8_t> got;
    for (size_t i = 0; i < kLen; ++i)
        got.push_back(card.deviceSelectRead((i & 1) ? kRxTxDataHi : kRxTxDataLo));
    assert(got[14] == static_cast<uint8_t>(0x10 + 14));   // seed 0x10 = frame 0

    std::printf("  RX queue byte-bounded, drops newest, counts RxMISS\n");
}

void testRxMissSurvivesSnapshot()
{
    pom2::UthernetCard card(3);
    auto backend = std::make_unique<pom2::LoopbackNetworkBackend>();
    auto* raw = backend.get();
    card.setBackend(std::move(backend));
    programMac(card, kOurMac);
    enableTxRx(card);
    acceptOwnMac(card);

    const auto frame = makeFrame(kOurMac, kOurMac, 1024, 0x51);
    for (int i = 0; i < 6; ++i) {
        raw->transmit(frame.data(), static_cast<int>(frame.size()));
        card.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
    }
    assert(card.chip().framesMissed() == 2);

    std::vector<uint8_t> blob;
    card.appendSnapshotState(blob);
    // The previous chip format had no lifetime/baseline pair. Its pending
    // register still gives a coherent starting point for future misses.
    std::vector<uint8_t> legacy = blob;
    legacy[6 + 4] = 1;  // chip version; card header is six bytes
    legacy.resize(legacy.size() - 17);  // less v2's counters and v3's flag
    pom2::UthernetCard fromLegacy(3);
    fromLegacy.loadSnapshotState(legacy.data(), legacy.size());
    assert(fromLegacy.chip().framesMissed() == 2);
    assert((readPpWord(fromLegacy, kPpSeRxMiss) >> 6) == 2);

    pom2::UthernetCard restored(3);
    auto restoredBackend = std::make_unique<pom2::LoopbackNetworkBackend>();
    auto* restoredRaw = restoredBackend.get();
    restored.setBackend(std::move(restoredBackend));
    restored.loadSnapshotState(blob.data(), blob.size());
    assert(restored.chip().framesMissed() == 2);

    // The queue itself is host state and starts empty after restore. The next
    // missed frame must extend the two unread misses in the saved register.
    for (int i = 0; i < 5; ++i) {
        restoredRaw->transmit(frame.data(), static_cast<int>(frame.size()));
        restored.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
    }
    assert(restored.chip().framesMissed() == 3);
    assert((readPpWord(restored, kPpSeRxMiss) >> 6) == 3);

    // After a read cleared RxMISS, a second snapshot must retain the lifetime
    // total while counting only NEW misses in the register.
    blob.clear();
    restored.appendSnapshotState(blob);
    pom2::UthernetCard again(3);
    auto againBackend = std::make_unique<pom2::LoopbackNetworkBackend>();
    auto* againRaw = againBackend.get();
    again.setBackend(std::move(againBackend));
    again.loadSnapshotState(blob.data(), blob.size());
    assert(again.chip().framesMissed() == 3);
    for (int i = 0; i < 5; ++i) {
        againRaw->transmit(frame.data(), static_cast<int>(frame.size()));
        again.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
    }
    assert((readPpWord(again, kPpSeRxMiss) >> 6) == 1);
    std::printf("  RxMISS lifetime and read baseline survive snapshot\n");
}

// The ISQ read is the RxEvent read.
//
// Reading the ISQ clears RxEvent: [B] DS271F4 §5.1 p. 78 (page image), "Each
// time the host reads the ISQ, the bits in the corresponding register are
// cleared". A direct RxEvent read after it learns of the next frame (§5.2.5
// p. 85, implied skip), or of none and reads $0004.
void testIsqReadClearsRxEvent()
{
    pom2::UthernetCard card(3);
    auto backend = std::make_unique<pom2::LoopbackNetworkBackend>();
    auto* raw = backend.get();
    card.setBackend(std::move(backend));

    programMac(card, kOurMac);
    enableTxRx(card);
    acceptOwnMac(card);

    // Two frames, distinguishable by payload seed.
    constexpr size_t kLen = 64;
    for (int i = 0; i < 2; ++i) {
        const auto f = makeFrame(kOurMac, kOurMac, kLen,
                                 static_cast<uint8_t>(0x10 * (i + 1)));
        raw->transmit(f.data(), static_cast<int>(f.size()));
        card.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
    }
    assert(card.chip().queuedFrames() == 2);

    // The driver polls the queue and is told a frame arrived. ONE frame left
    // in the queue afterwards — the other is staged.
    const uint16_t isq = readPpWord(card, kPpSeIsq);
    assert((isq & 0x003F) == 0x04 && (isq & 0x0100));
    assert(card.chip().queuedFrames() == 1);

    // RxEvent was cleared by that: a direct read learns of the second frame.
    assert((readPpWord(card, kPpSeRxEvent) & 0x0100) != 0);
    assert(card.chip().queuedFrames() == 0);
    (void)card.deviceSelectRead(kRxTxDataHi);    // RxStatus H
    (void)card.deviceSelectRead(kRxTxDataLo);    // RxStatus L
    (void)card.deviceSelectRead(kRxTxDataHi);    // RxLength H
    (void)card.deviceSelectRead(kRxTxDataLo);    // RxLength L
    std::vector<uint8_t> got;
    for (size_t i = 0; i < kLen; ++i)
        got.push_back(card.deviceSelectRead((i & 1) ? kRxTxDataHi : kRxTxDataLo));
    assert(got[14] == static_cast<uint8_t>(0x20 + 14));

    // One frame alone: RxEvent is empty, RxStatus (note 4 p. 55) still shows it.
    const auto f = makeFrame(kOurMac, kOurMac, kLen, 0x30);
    raw->transmit(f.data(), static_cast<int>(f.size()));
    card.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
    assert(readPpWord(card, kPpSeIsq) == 0x0504);
    assert(readPpWord(card, kPpSeRxEvent) == 0x0004);
    assert(readPpWord(card, 0x0400) == 0x0504 && card.chip().rxState() == 1);

    std::printf("  reading the ISQ clears RxEvent\n");
}

// A frame staged by a RxStatus read, across a rewind. It is in the PacketPage with
// rxState GOT_FRAME, all of it in the blob; the flag was not, so a restored
// driver's RxEvent read took the implied-skip branch, read $0004 and lost it.
// Rewind blob v3 carries the flag; a v2 blob still loads, flag clear.
void testIsqStagedFrameSurvivesSnapshot()
{
    pom2::UthernetCard card(3);
    auto backend = std::make_unique<pom2::LoopbackNetworkBackend>();
    auto* raw = backend.get();
    card.setBackend(std::move(backend));
    programMac(card, kOurMac);
    enableTxRx(card);
    acceptOwnMac(card);
    constexpr size_t kLen = 64;
    const auto f = makeFrame(kOurMac, kOurMac, kLen, 0x10);
    raw->transmit(f.data(), static_cast<int>(f.size()));
    card.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
    const uint16_t status = readPpWord(card, 0x0400);
    assert((status & 0x013F) == 0x0104);

    std::vector<uint8_t> blob, cardWitness;
    card.appendSnapshotState(blob);
    card.appendReplayWitness(cardWitness);
    pom2::UthernetCard restored(3);
    restored.loadSnapshotState(blob.data(), blob.size());
    std::vector<uint8_t> restoredWitness;
    restored.appendReplayWitness(restoredWitness);
    assert(restoredWitness == cardWitness);
    assert(readPpWord(restored, kPpSeRxEvent) == status);
    for (int i = 0; i < 4; ++i)                               // RxStatus, RxLength
        (void)restored.deviceSelectRead((i & 1) ? kRxTxDataLo : kRxTxDataHi);
    std::vector<uint8_t> got;
    for (size_t i = 0; i < kLen; ++i)
        got.push_back(restored.deviceSelectRead((i & 1) ? kRxTxDataHi : kRxTxDataLo));
    assert(got == f);

    // A v2 blob: the flag cut off. It loads, the frame is staged, the flag is
    // clear — so the witness differs, and RxEvent reads the empty event.
    std::vector<uint8_t> v2 = blob;
    v2[6 + 4] = 2;
    v2.pop_back();
    pom2::UthernetCard older(3);
    older.loadSnapshotState(v2.data(), v2.size());
    assert(older.chip().rxState() == 1);
    std::vector<uint8_t> olderWitness;
    older.appendReplayWitness(olderWitness);
    assert(olderWitness != cardWitness);
    assert(readPpWord(older, kPpSeRxEvent) == 0x0004);
    std::printf("  staged frame survives a snapshot (blob v3)\n");
}

// [B] DS271F5 §5.1 p.78: an event enters the ISQ only when it "triggers an
// enabled interrupt" — TxEvent through TxCFG (§4.4.9 p.57), BufEvent through
// BufCFG (Table 16 p.52). With the enables clear (their reset values) a
// driver draining the ISQ must not rob one that polls TxEvent / BufEvent.
void testIsqHonoursInterruptEnables()
{
    pom2::UthernetCard card(3);
    auto backend = std::make_unique<pom2::LoopbackNetworkBackend>();
    auto* raw = backend.get();
    card.setBackend(std::move(backend));
    programMac(card, kOurMac);
    enableTxRx(card);
    acceptOwnMac(card);

    // TxCFG $0007: TxOKiE clear. The completion stays for the direct poll.
    // (To a stranger: the loopback's copy is filtered, the buffer stays free.)
    const std::array<uint8_t, 6> stranger = { 0x02, 0x99, 0x88, 0x77, 0x66, 0x55 };
    transmitFrame(card, makeFrame(stranger, kOurMac, 64, 0x12));
    assert(readPpWord(card, kPpSeIsq) == 0x0000);
    assert((readPpWord(card, kPpSeTxEvent) & 0x0100) != 0);

    // BufCFG $000B: RxMissiE clear. Drain the ISQ (RxEvents only), BufEvent
    // still holds RxMiss.
    const auto drainCountingBufEvents = [&card]() {
        int bufEvents = 0;
        for (int n = 0; n < 16; ++n) {
            const uint16_t v = readPpWord(card, kPpSeIsq);
            if (v == 0) break;
            if ((v & 0x3F) == 0x0C) ++bufEvents;
        }
        return bufEvents;
    };
    const auto big = makeFrame(kOurMac, kOurMac, 1024, 0x13);
    for (int i = 0; i < 6; ++i) {
        raw->transmit(big.data(), static_cast<int>(big.size()));
        card.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
    }
    assert(card.chip().framesMissed() == 2);
    assert(drainCountingBufEvents() == 0);
    assert((readPpWord(card, kPpSeBufEvent) & 0x0400) != 0);

    // RxMissiE (BufCFG bit A) set: now the ISQ reports it, once.
    writePpWord(card, 0x010A, 0x040B);
    for (int i = 0; i < 6; ++i) {
        raw->transmit(big.data(), static_cast<int>(big.size()));
        card.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
    }
    assert(drainCountingBufEvents() == 1);
    assert(readPpWord(card, kPpSeBufEvent) == 0x000C);
    std::printf("  ISQ maps TxEvent / BufEvent only through their enables\n");
}

// Datasheet §5.2.5, condition 3: "The host reads part of the frame and then
// reads the RxEvent register, either directly or through the ISQ, and learns
// of another receive frame. This condition is called an 'implied Skip'." An
// ISQ-only driver that drops a frame half-read must be told about the next
// one; the ISQ used to stay silent while a frame was staged, and with frames
// still queued every later ISQ read returned 0 — that driver never received
// again.
void testIsqImpliedSkipAfterPartialRead()
{
    pom2::UthernetCard card(3);
    auto backend = std::make_unique<pom2::LoopbackNetworkBackend>();
    auto* raw = backend.get();
    card.setBackend(std::move(backend));
    programMac(card, kOurMac);
    enableTxRx(card);
    acceptOwnMac(card);
    constexpr size_t kLen = 64;
    for (int i = 0; i < 3; ++i) {
        const auto f = makeFrame(kOurMac, kOurMac, kLen, static_cast<uint8_t>(0x10 * (i + 1)));
        raw->transmit(f.data(), static_cast<int>(f.size()));
        card.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
    }
    assert(card.chip().queuedFrames() == 3);
    assert((readPpWord(card, kPpSeIsq) & 0x003F) == 0x04);
    // Only the status and length: the frame is not for this driver.
    for (int k = 0; k < 2; ++k) {
        (void)card.deviceSelectRead(kRxTxDataHi);
        (void)card.deviceSelectRead(kRxTxDataLo);
    }
    const uint16_t next = readPpWord(card, kPpSeIsq);
    assert((next & 0x003F) == 0x04 && (next & 0x0100) && "the next frame is announced");
    assert(card.chip().queuedFrames() == 1);
    // …and it is frame 1 that is now read out.
    for (int k = 0; k < 2; ++k) {
        (void)card.deviceSelectRead(kRxTxDataHi);
        (void)card.deviceSelectRead(kRxTxDataLo);
    }
    std::vector<uint8_t> got;
    for (size_t i = 0; i < kLen; ++i)
        got.push_back(card.deviceSelectRead((i & 1) ? kRxTxDataHi : kRxTxDataLo));
    assert(got[14] == static_cast<uint8_t>(0x20 + 14));
    // Drained: a direct RxEvent read now pops frame 2 instead of
    // re-announcing the frame the ISQ staged and the driver already read.
    assert((readPpWord(card, kPpSeRxEvent) & 0x0100) != 0);
    assert(card.chip().queuedFrames() == 0);
    std::printf("  ISQ implied skip after a partial read\n");
}

// BufEvent and RxMISS are read-to-clear ([B] DS271F5 §4.4.13 p.61
// / §4.4.14 p.61).
// Without the clear, one missed frame left RxMiss set for the rest of the
// session and a driver reading BufEvent directly re-diagnosed the same lost
// packet on every pass.
void testBufEventAndRxMissClearOnRead()
{
    pom2::UthernetCard card(3);
    auto backend = std::make_unique<pom2::LoopbackNetworkBackend>();
    auto* raw = backend.get();
    card.setBackend(std::move(backend));

    programMac(card, kOurMac);
    enableTxRx(card);
    acceptOwnMac(card);

    // Overflow the 4 KB buffer so RxMISS moves.
    constexpr size_t kLen = 1024;
    for (int i = 0; i < 6; ++i) {
        const auto f = makeFrame(kOurMac, kOurMac, kLen, 0x30);
        raw->transmit(f.data(), static_cast<int>(f.size()));
        card.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
    }
    assert(card.chip().framesMissed() == 2);

    const uint16_t miss = readPpWord(card, kPpSeRxMiss);
    assert((miss >> 6) == 2);
    // Cleared: back to nothing but its own register number.
    assert(readPpWord(card, kPpSeRxMiss) == 0x0010);
    // The LIFETIME count the status panel shows is untouched by the read.
    assert(card.chip().framesMissed() == 2);

    const uint16_t buf = readPpWord(card, kPpSeBufEvent);
    assert(buf & 0x0400);
    assert(readPpWord(card, kPpSeBufEvent) == 0x000C);

    // And the counter starts over rather than resuming from the old total.
    for (int i = 0; i < 2; ++i) {
        const auto f = makeFrame(kOurMac, kOurMac, kLen, 0x40);
        raw->transmit(f.data(), static_cast<int>(f.size()));
        card.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
    }
    assert((readPpWord(card, kPpSeRxMiss) >> 6) == 2);

    // Ten bits: 3FFh, then it "starts over" ([B] DS271F5 §4.4.14 p.61).
    const auto miss1024 = [&](int n) {
        for (int i = 0; i < n; ++i) {
            const auto f = makeFrame(kOurMac, kOurMac, kLen, 0x50);
            raw->transmit(f.data(), static_cast<int>(f.size()));
            card.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
        }
        return readPpWord(card, kPpSeRxMiss) >> 6;
    };
    assert(miss1024(0x3FF) == 0x3FF);
    assert(miss1024(1025) == 1);

    std::printf("  BufEvent / RxMISS clear on read\n");
}

// TxOK follows the CHIP's transmitter, not the presence of a host transport.
// Gated on `backend_`, a card with none — the honest fallback when libslirp is
// absent, and the `ethernet_backend = none` setting — hung every driver that
// polls TxOK before staging its next frame.
void testTxOkWithoutBackend()
{
    pom2::UthernetCard card(3);
    // No setBackend() at all.
    programMac(card, kOurMac);
    enableTxRx(card);

    transmitFrame(card, makeFrame(kOurMac, kOurMac, 64, 0x10));
    assert(card.chip().framesSent() == 0);                // nothing left, right
    assert(readPpWord(card, kPpSeTxEvent) & 0x0100);      // but TxOK is set

    std::printf("  TxOK is raised with no backend attached\n");
}

// A reset must re-decode the receive filter, not just reload the register it
// decodes from. The booleans survived a reset carrying the PREVIOUS
// configuration, and the write path only re-decodes when CC_RXCTL CHANGES —
// so a card left promiscuous by one driver stayed promiscuous for the next.
void testResetClearsTheDecodedFilter()
{
    pom2::UthernetCard card(3);
    auto backend = std::make_unique<pom2::LoopbackNetworkBackend>();
    auto* raw = backend.get();
    card.setBackend(std::move(backend));

    programMac(card, kOurMac);
    enableTxRx(card);
    acceptEverything(card);
    assert(card.chip().promiscuous());

    card.onReset();
    assert(!card.chip().promiscuous());

    // And it behaves that way: a frame for somebody else is filtered out
    // even though CC_RXCTL is back at its power-on value.
    enableTxRx(card);
    const std::array<uint8_t, 6> other = { 0x02, 0x99, 0x99, 0x99, 0x99, 0x99 };
    const auto f = makeFrame(other, kOurMac, 64, 0x77);
    raw->transmit(f.data(), static_cast<int>(f.size()));
    card.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
    assert(card.chip().queuedFrames() == 0);

    std::printf("  reset re-decodes the RX filter\n");
}

// Reset must clear the DECODED MULTICAST HASH MASK too, not just the RX
// filter next door. The Logical Address Filter lives at PacketPage
// $0150-$0157 and `reset()` zeroes the whole PacketPage, so the guest reads
// back "no groups"; but `shouldAccept` tests `hashMask_`, the decoded copy,
// which is only ever rebuilt from a LAF BYTE WRITE. A driver that resets the
// chip and wants no multicast at all never writes the LAF — so the previous
// driver's groups stayed live behind a register reading zero.
//
// Measured on the tree before the fix: LAF $0150 reads $0000 after the reset
// and the frame is still accepted (queuedFrames() == 1).
void testResetClearsTheMulticastHashMask()
{
    pom2::UthernetCard card(3);
    auto backend = std::make_unique<pom2::LoopbackNetworkBackend>();
    auto* raw = backend.get();
    card.setBackend(std::move(backend));
    programMac(card, kOurMac);

    // Every hash bucket open, hash filter armed.
    for (uint16_t a = 0x0150; a < 0x0158; a += 2) writePpWord(card, a, 0xFFFF);
    enableTxRx(card);
    writePpWord(card, kPpCcRxCtl, 0x0545);   // HashA | RxOK | IA | reg #5

    // A stranger's unicast address matches only through the hash filter.
    const std::array<uint8_t, 6> stranger = { 0x02, 0x99, 0x88, 0x77, 0x66, 0x55 };
    const auto before = makeFrame(stranger, kOurMac, 64, 0x11);
    raw->transmit(before.data(), static_cast<int>(before.size()));
    card.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
    assert(readPpWord(card, 0x0150) == 0xFFFF);
    assert(card.chip().queuedFrames() == 1);

    // Reset, then reprogram ONLY the two control registers — the LAF is left
    // at the zero the reset put there, which is what a driver wanting no
    // groups does.
    card.onReset();
    enableTxRx(card);
    writePpWord(card, kPpCcRxCtl, 0x0545);
    assert(readPpWord(card, 0x0150) == 0x0000);

    const auto after = makeFrame(stranger, kOurMac, 64, 0x22);
    raw->transmit(after.data(), static_cast<int>(after.size()));
    card.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
    assert(card.chip().queuedFrames() == 0 &&
           "the decoded hash mask survived reset while the LAF reads 0");

    std::printf("  reset clears the multicast hash mask\n");
}

// [B] DS271F2 Table 26 p. 89: an individual address that passes the hash
// filter reports the hash form, IndividualA or not.
void testOwnAddressThroughTheHashFilter()
{
    for (const bool matches : { true, false }) {
        pom2::UthernetCard card(3);
        auto backend = std::make_unique<pom2::LoopbackNetworkBackend>();
        auto* raw = backend.get();
        card.setBackend(std::move(backend));
        programMac(card, kOurMac);
        enableTxRx(card);
        for (uint16_t a = 0x0150; a < 0x0158; a = static_cast<uint16_t>(a + 2))
            writePpWord(card, a, matches ? 0xFFFF : 0x0000);
        const auto f = makeFrame(kOurMac, kOurMac, 64, 0x11);
        for (const bool enabled : {true, false}) {
            writePpWord(card, kPpCcRxCtl, enabled ? 0x0545 : 0x0505);
            raw->transmit(f.data(), static_cast<int>(f.size()));
            card.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
            const uint16_t ev = readPpWord(card, kPpSeRxEvent);
            if (matches) assert((ev & 0x03FF) == (enabled ? 0x0344 : 0x0304));
            else         assert(ev == 0x0504);  // IndividualAdr, RxOK
        }
    }
    std::printf("  own address through the hash filter OK\n");
}

// [B] DS271F2 §4.4.3.1 p. 50: act-once bits read as clear.
void testActOnceBits()
{
    pom2::UthernetCard card(3);
    auto backend = std::make_unique<pom2::LoopbackNetworkBackend>();
    auto* raw = backend.get();
    card.setBackend(std::move(backend));
    programMac(card, kOurMac);
    enableTxRx(card);
    acceptOwnMac(card);

    // SWint-X: BufEvent.SWint, by itself and through the ISQ.
    writePpWord(card, 0x010A, 0x004B);
    assert(readPpWord(card, 0x010A) == 0x000B);
    assert(readPpWord(card, 0x012C) == 0x004C);
    assert(readPpWord(card, 0x012C) == 0x000C);
    writePpWord(card, 0x010A, 0x004B);
    assert(readPpWord(card, kPpSeIsq) == 0x004C && readPpWord(card, kPpSeIsq) == 0);

    // ResetRxDMA: every receive buffer, the committed frame's included.
    const auto f = makeFrame(kOurMac, kOurMac, 64, 0x11);
    for (int i = 0; i < 3; ++i) raw->transmit(f.data(), static_cast<int>(f.size()));
    card.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
    assert(readPpWord(card, kPpSeRxEvent) == 0x0504 && card.chip().queuedFrames() == 2);
    writePpWord(card, 0x0116, 0x0057);
    assert(readPpWord(card, 0x0116) == 0x0017);
    assert(card.chip().queuedFrames() == 0 && card.chip().rxState() == 0);
    assert(readPpWord(card, kPpSeRxEvent) == 0x0004);
    std::printf("  act-once bits OK\n");
}

// [B] DS271F2 §4.4.22 p. 67, Table 37 p. 107: ENDECloop keeps the frame inside.
void testInternalLoopback()
{
    pom2::UthernetCard card(3);
    auto backend = std::make_unique<pom2::LoopbackNetworkBackend>();
    auto* raw = backend.get();
    card.setBackend(std::move(backend));
    programMac(card, kOurMac);
    enableTxRx(card);
    acceptOwnMac(card);
    const auto f = makeFrame(kOurMac, kOurMac, 64, 0x33);
    uint8_t out[pom2::kMaxEthFrame];

    writePpWord(card, 0x0118, 0x4219);                          // FDX + ENDECloop
    transmitFrame(card, f);
    assert(raw->receive(out, sizeof out) <= 0 && "a test frame reached the network");
    assert(readPpWord(card, kPpSeTxEvent) == 0x0108);
    assert(readPpWord(card, kPpSeRxEvent) == 0x0504);
    assert(std::memcmp(card.chip().packetPage() + 0x404, f.data(), f.size()) == 0);

    writePpWord(card, 0x0118, 0x0219);                          // the collision test
    transmitFrame(card, f);
    assert(raw->receive(out, sizeof out) <= 0);
    assert(readPpWord(card, kPpSeTxEvent) == 0x8008);           // 16coll
    assert(card.chip().queuedFrames() == 0);

    // [B] DS271F4 §4.4.10 p. 58: TxEvent is the LAST packet's, and TxOK needs
    // 16coll clear. An unread collision does not stay under the next frame.
    transmitFrame(card, f);
    writePpWord(card, 0x0118, 0x4219);
    transmitFrame(card, f);
    assert(readPpWord(card, kPpSeTxEvent) == 0x0108);

    writePpWord(card, 0x0118, 0x0019);                          // normal operation
    transmitFrame(card, f);
    assert(raw->receive(out, sizeof out) == 64);
    std::printf("  internal loopback OK\n");
}

// [B] DS271F4 Table 26 note 6 and §5.2.13 p. 89 (page image): one LAF and one
// RxCTL take a broadcast through the hash filter; RxEvent then has Hashed and
// RxOK with bits F-A = 02h.
void testBroadcastHashException()
{
    pom2::UthernetCard card(3);
    auto backend = std::make_unique<pom2::LoopbackNetworkBackend>();
    auto* raw = backend.get();
    card.setBackend(std::move(backend));
    programMac(card, kOurMac);
    enableTxRx(card);
    const auto f = makeFrame({ 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF }, kOurMac, 64, 0x44);
    const auto eventWith = [&](uint16_t rxCtl) {
        writePpWord(card, kPpCcRxCtl, rxCtl);
        raw->transmit(f.data(), static_cast<int>(f.size()));
        card.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
        return readPpWord(card, kPpSeRxEvent);
    };
    writePpWord(card, 0x0154, 0x8000);                          // LAF bit 47
    assert(eventWith(0x0F45) == ((0x02 << 10) | 0x0200 | 0x0100 | 0x0004));
    assert(eventWith(0x0F05) == 0x0904);                        // no IAHashA
    writePpWord(card, 0x0150, 0x0001);                          // another LAF bit
    assert(eventWith(0x0F45) == 0x0904);
    std::printf("  broadcast hashing exception OK\n");
}

// [B] DS271F4 §4.4.11 p. 58: register 9 is read-only; the command goes to $0144.
void testTxCmdStatusIsReadOnly()
{
    pom2::UthernetCard card(3);
    writePpWord(card, 0x0144, 0x00C9);
    writePpWord(card, 0x0108, 0x3009);
    assert(readPpWord(card, 0x0108) == 0x00C9);
    std::printf("  TxCMD status register is read-only\n");
}

// [B] DS271F2 §5.2.6 p. 85: RxStatus is a third way to learn of a frame.
void testRxStatusRevealsAFrame()
{
    pom2::UthernetCard card(3);
    auto backend = std::make_unique<pom2::LoopbackNetworkBackend>();
    auto* raw = backend.get();
    card.setBackend(std::move(backend));
    programMac(card, kOurMac);
    enableTxRx(card);
    acceptOwnMac(card);
    for (uint8_t seed = 1; seed <= 2; ++seed) {
        const auto f = makeFrame(kOurMac, kOurMac, 60u + seed, seed);
        raw->transmit(f.data(), static_cast<int>(f.size()));
    }
    card.advanceCycles(pom2::UthernetCard::kPollIntervalCycles);
    assert(readPpWord(card, 0x0400) == 0x0504 && readPpWord(card, 0x0402) == 61);
    assert(readPpWord(card, 0x0400) == 0x0504 && card.chip().queuedFrames() == 1);
    // RxEvent answers for the same frame, then moves on.
    assert(readPpWord(card, kPpSeRxEvent) == 0x0504 && readPpWord(card, 0x0402) == 61);
    assert(readPpWord(card, kPpSeRxEvent) == 0x0504 && readPpWord(card, 0x0402) == 62);
    std::printf("  RxStatus reveals a waiting frame\n");
}

} // namespace

int main()
{
    std::printf("Uthernet I / CS8900A smoke test\n");
    testPowerOnDefaults();
    testLineSelection();
    testPacketPagePointer();
    testPacketPagePointerResets();
    testRegisterSelfAddress();
    testTransmitHandshake();
    testTransmitLengthBounds();
    testTransmitLengthHighByteFirst();
    testReceivePath();
    testEmptyRxEventKeepsCommittedFrameStatus();
    testAddressFilter();
    testReceiveStatusAcceptanceBits();
    testRuntIsVisibleThroughIsq();
    testReceiveFrameLengthsExcludeFcs();
    testReceiveBufferCrc();
    testRuntMinimumAddressBytes();
    testQueuedFrameKeepsArrivalFilterDecision();
    testRxSkipDiscardsOnlyCommittedReceive();
    testMulticastUsesGroupBit();
    testHashFilteredRxEventFormat();
    testDisabledReceiverDropsIncomingFrames();
    testSerRxOffKeepsBufferedFrames();
    testSerRxChangeKeepsTransmit();
    testInhibitCrcStripsTheFcs();
    testSnapshotRoundTrip();
    testSnapshotCorruptTxStateIsClamped();
    testMacSurvivesCardReset();
    testInterruptStatusQueue();
    testTxEventReportsTxOk();
    testRxQueueIsByteBoundedAndCountsMisses();
    testRxMissSurvivesSnapshot();
    testIsqReadClearsRxEvent();
    testIsqStagedFrameSurvivesSnapshot();
    testIsqHonoursInterruptEnables();
    testIsqImpliedSkipAfterPartialRead();
    testBufEventAndRxMissClearOnRead();
    testTxOkWithoutBackend();
    testResetClearsTheDecodedFilter();
    testResetClearsTheMulticastHashMask();
    testOwnAddressThroughTheHashFilter();
    testActOnceBits();
    testInternalLoopback();
    testRxStatusRevealsAFrame();
    testBroadcastHashException();
    testTxCmdStatusIsReadOnly();
    std::printf("PASS\n");
    return 0;
}
