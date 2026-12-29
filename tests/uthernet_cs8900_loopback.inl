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

// Internal 10BASE-T diagnostics using the smoke test’s slot I/O helpers.

// [B] DS271F2 §4.4.22 p. 67, Table 37 p. 107: ENDECloop keeps the frame inside.
void testCounterReports()
{
    // [B] DS271F2 pp. 57–62, 78, 107. No host traffic in either ENDEC test.
    pom2::UthernetCard card(3);
    programMac(card, kOurMac);
    enableTxRx(card);
    acceptOwnMac(card);
    const auto f = makeFrame(kOurMac, kOurMac, 64, 0x33);
    constexpr uint16_t txCol = 0x0132;
    writePpWord(card, 0x0118, 0x0219);
    writePpWord(card, 0x0106, 0x0807); // AnycolliE alone
    transmitFrame(card, f, 0x02C9);    // Onecoll
    assert(readPpWord(card, kPpSeTxEvent) == 0x0808);
    assert(readPpWord(card, txCol) == 0x0052);
    assert(readPpWord(card, txCol) == 0x0012);
    transmitFrame(card, f);
    assert(readPpWord(card, kPpSeIsq) == 0x8008);
    assert(readPpWord(card, txCol) == 0x0412);

    writePpWord(card, 0x0106, 7);
    writePpWord(card, 0x010A, 0x340B); // both counters plus RxMissiE
    for (int i = 0; i < 31; ++i) transmitFrame(card, f);
    for (int i = 0; i < 15; ++i) transmitFrame(card, f, 0x02C9);
    assert(readPpWord(card, kPpSeIsq) == 0); // 511
    transmitFrame(card, f);                  // 527, crossing within a retry sequence

    writePpWord(card, 0x0118, 0x4219);
    const auto big = makeFrame(kOurMac, kOurMac, 1024, 0x77);
    for (int i = 0; i < 516; ++i) transmitFrame(card, big);
    assert(card.chip().framesMissed() == 512);
    for (int i = 0; i < 4; ++i) assert(readPpWord(card, kPpSeIsq) == 0x0504);
    assert(readPpWord(card, kPpSeIsq) == 0x040C);
    std::vector<uint8_t> saved;
    card.appendSnapshotState(saved);
    pom2::UthernetCard copy(3);
    copy.loadSnapshotState(saved.data(), saved.size());
    assert(readPpWord(copy, kPpSeIsq) == 0x8010);
    assert(readPpWord(copy, kPpSeIsq) == ((527 << 6) | 0x12));
    assert(readPpWord(copy, kPpSeIsq) == 0);
    assert(readPpWord(copy, txCol) == 0x12);
    assert(readPpWord(copy, kPpSeRxMiss) == 0x10);
    assert(copy.chip().framesMissed() == 512);

    // Direct counter reads also consume the queued reports.
    assert(readPpWord(card, txCol) == ((527 << 6) | 0x12));
    assert(readPpWord(card, kPpSeRxMiss) == 0x8010);
    assert(readPpWord(card, kPpSeIsq) == 0);
    writePpWord(card, 0x0118, 0x0219);
    writePpWord(card, 0x010A, 0x000B);
    for (int i = 0; i < 32; ++i) transmitFrame(card, f);
    writePpWord(card, 0x010A, 0x100B);
    assert(readPpWord(card, kPpSeIsq) == 0); // no retroactive edge
    for (int i = 0; i < 32; ++i) transmitFrame(card, f);
    assert(readPpWord(card, txCol) == 0x12); // ten-bit wrap

    // Several enabled crossings before service leave only one report.
    for (int i = 0; i < 96; ++i) transmitFrame(card, f);
    assert(readPpWord(card, kPpSeIsq) == 0x8012);
    assert(readPpWord(card, kPpSeIsq) == 0);
    for (int i = 0; i < 32; ++i) transmitFrame(card, f);
    writePpWord(card, 0x0114, 0x0055); // SelfCTL.Reset
    assert(readPpWord(card, kPpSeIsq) == 0);
    assert(readPpWord(card, txCol) == 0x12);
    std::printf("  Onecoll, counter warnings and ISQ priority OK\n");
}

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
