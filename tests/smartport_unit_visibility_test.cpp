// A SmartPort bay past `unitCount()` is invisible to the guest.
//
// The card has had eight bays since 2026-09-08, but how many it ANSWERS FOR
// is the separate, user-set `unitCount()` (2, 4, 6 or 8; default 2). Bays
// past it "keep their media but are invisible to the guest"
// (SmartPortCard.h), and the SmartPort call engine enforces that: unit 3 with
// a count of 2 is $28 "no device connected".
//
// The legacy streaming registers did not. `$C0n0` unit-select folded the
// written value with `% kMaxUnits` — modulo EIGHT since the bay count grew,
// modulo TWO before — so `LDA #3 / STA $C0n0` reached bay 3 and `$C0n3` then
// read AND COMMITTED 512-byte blocks on a disk the card is hiding: past
// `unitCount()`, past `bayCount()`, so not even the Slot Manager could show
// it. The two paths must agree.

#include "TestTempPath.h"
#include "Cffa3000Card.h"
#include "Disk35Image.h"
#include "SmartPort35Unit.h"
#include "SmartPortCard.h"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

int g_failures = 0;
void check(bool ok, const std::string& what)
{
    std::printf("%s: %s\n", ok ? "ok" : "FAIL", what.c_str());
    if (!ok) ++g_failures;
}

/// A bare 800K ProDOS-shaped image whose every block starts with `tag`.
std::string makeImage(const fs::path& dir, const char* tag)
{
    std::vector<uint8_t> img(819200, 0x00);
    // Keep the "looks like ProDOS at block 2" sniff quiet.
    img[2 * 512 + 0] = 0x00; img[2 * 512 + 1] = 0x00; img[2 * 512 + 4] = 0xF0;
    for (std::size_t b = 0; b < img.size() / 512; ++b)
        if (b != 2) std::memcpy(img.data() + b * 512, tag, 8);
    const fs::path p = dir / (std::string(tag) + ".po");
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f.write(reinterpret_cast<const char*>(img.data()),
            static_cast<std::streamsize>(img.size()));
    return p.string();
}

}  // namespace

int main()
{
    const fs::path dir = pom2test::tempDir() / "pom2_sp_unit_visibility";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    const std::string hidden = makeImage(dir, "HIDDEN00");

    int rc = 0;
    {
        pom2::SmartPortCard card(5);
        card.setUnitCount(2);                       // a two-unit card
        card.setBayType(3, std::string(pom2::SmartPort35Unit::kKindKey));
        std::string err;
        if (!card.mountBay(3, hidden, err)) {
            std::printf("FAIL: could not mount bay 3: %s\n", err.c_str());
            ++g_failures;
        }
        card.setBayWriteBack(3, true);

        check(card.unitCount() == 2 && card.bayCount() == 2,
              "the card answers for two units");

        // 1. Unit-select must not land on a bay outside the count.
        card.deviceSelectWrite(0x0, 3);
        check(card.activeUnit() < static_cast<std::size_t>(card.unitCount()),
              "STA #3,$C0n0 selects a bay inside unitCount() (got " +
              std::to_string(card.activeUnit()) + ")");

        // 2. Nothing of the hidden image comes out of the data register.
        card.deviceSelectWrite(0x1, 0x00);          // block 0 lo
        card.deviceSelectWrite(0x2, 0x00);          // block 0 hi
        char tag[9] = {};
        for (int i = 0; i < 8; ++i)
            tag[i] = static_cast<char>(card.deviceSelectRead(0x3));
        check(std::string(tag) != "HIDDEN00",
              "no byte of the hidden bay is readable through $C0n3");

        // 3. …and nothing goes INTO it.
        card.deviceSelectWrite(0x0, 3);
        card.deviceSelectWrite(0x1, 0x05);          // block 5
        card.deviceSelectWrite(0x2, 0x00);
        for (int i = 0; i < 512; ++i) card.deviceSelectWrite(0x3, 0x5A);
        uint8_t back[512] = {};
        const bool read5 = card.unit(3)->readBlock(5, back);
        check(read5 && back[0] != 0x5A,
              "a 512-byte stream does not commit into the hidden bay "
              "(byte[0] = $" + std::to_string(int(back[0])) + ")");

        // 4. The call engine's answer, unchanged — the two must agree.
        card.deviceSelectWrite(0xE, 0);             // BEGIN
        const uint8_t call[] = { 0x00, 0x03, 0x03, 0x00, 0x00, 0x00 };
        for (uint8_t b : call) card.deviceSelectWrite(0x7, b);
        check(card.deviceSelectRead(0xE) == 0x28,
              "SmartPort STATUS unit 3 is $28 no device connected");

        // 5. Raise the count and the same bay becomes reachable — the gate
        //    is the count, not the bay index. Bays 0-2 hold no drive, so on
        //    the cable the drive in bay 3 is the FIRST one: chain position 0
        //    (SmartPortCard::chainLength, 2026-11-07).
        card.setUnitCount(4);
        check(card.chainLength() == 1 && card.bayForChainNumber(1) == 3,
              "one drive on the chain, the one in bay 3");
        card.deviceSelectWrite(0x0, 0);
        check(card.activeUnit() == 3, "with unitCount() = 4, bay 3 selects");
        card.deviceSelectWrite(0x1, 0x00);
        card.deviceSelectWrite(0x2, 0x00);
        char tag2[9] = {};
        for (int i = 0; i < 8; ++i)
            tag2[i] = static_cast<char>(card.deviceSelectRead(0x3));
        check(std::string(tag2) == "HIDDEN00",
              "…and its block 0 reads back");

        // Do not write the scratch image back on teardown.
        card.setBayWriteBack(3, false);
    }

    // ── The chain, as the silicon has it (2026-11-07) ────────────────────
    // [B] Apple IIc Technical Reference, SmartPort; [C] the Liron INIT scan
    // ($CE00): only the drives on the cable are numbered, 1, 2, 3… in cable
    // order, and the numbers hold until the next bus reset. A bay with no
    // drive is not on the cable: the drive behind it takes the next number.
    {
        const std::string a = makeImage(dir, "DRIVE-A0");
        const std::string c = makeImage(dir, "DRIVE-C0");
        pom2::SmartPortCard card(5);
        card.setUnitCount(4);
        const std::string k35(pom2::SmartPort35Unit::kKindKey);
        std::string err;
        card.setBayType(0, k35); check(card.mountBay(0, a, err), "mount bay 0");
        card.setBayType(2, k35); check(card.mountBay(2, c, err), "mount bay 2");
        card.setBayWriteBack(0, false); card.setBayWriteBack(2, false);
        auto status = [&](uint8_t unit) {
            card.deviceSelectWrite(0xE, 0);                 // BEGIN
            const uint8_t call[] = { 0x00, 0x03, unit, 0x00, 0x00, 0x00 };
            for (uint8_t b : call) card.deviceSelectWrite(0x7, b);
            return card.deviceSelectRead(0xE);
        };
        // Bay 1 is a hole: two drives, numbered 1 and 2, no $28 in between.
        check(card.chainLength() == 2, "two drives on the cable, not three");
        check(card.bayForChainNumber(1) == 0 && card.bayForChainNumber(2) == 2,
              "the drive in bay 2 is unit 2 — the hole takes no number");
        check(status(2) == 0x00, "STATUS unit 2 answers for the drive in bay 2");
        check(status(3) == 0x28, "there is no unit 3");
        // Unplug the first drive mid-session: nothing renumbers before the
        // next bus reset — its number goes quiet ($28), the others stay.
        card.setBayType(0, std::string());
        check(status(1) == 0x28, "an unplugged drive no longer answers");
        check(card.bayForChainNumber(2) == 2, "unit 2 is still bay 2 until the reset");
        // The Apple's RESET line does not renumber the cable (2026-11-29: a
        // resident ProDOS kept its unit numbers and wrote to another disk)…
        card.onReset();
        check(card.bayForChainNumber(2) == 2, "Ctrl-Reset keeps unit 2 on bay 2");
        // …a restart does: the firmware's bus reset and INIT.
        card.onPowerCycle();
        check(card.chainLength() == 1 && card.bayForChainNumber(1) == 2,
              "after a reset the remaining drive is unit 1");
        check(status(1) == 0x00, "…and answers as unit 1");
    }

    // ── The chain travels with a snapshot (v5, bug hunt 2026-12-03) ───────
    // Numbered on bays 0 and 2, captured; a drive added in bay 1 afterwards;
    // the capture restored. The rolled-back guest numbered "unit 2" on bay
    // 2, and unit 2 must still be bay 2 — before v5 the restore renumbered
    // from the bays as they stood, and unit 2 became the NEW drive in bay 1.
    // A chain not numbered yet at the capture stays not numbered: the next
    // guest access numbers the bays as they are then, the drive added
    // included (the first v5 froze it at the capture's bays).
    {
        const std::string a = makeImage(dir, "SNAP-A00");
        const std::string b = makeImage(dir, "SNAP-B00");
        const std::string c = makeImage(dir, "SNAP-C00");
        const std::string k35(pom2::SmartPort35Unit::kKindKey);
        auto build = [&](pom2::SmartPortCard& card) {
            std::string err;
            card.setUnitCount(4);
            card.setBayType(0, k35); check(card.mountBay(0, a, err), "mount bay 0");
            card.setBayType(2, k35); check(card.mountBay(2, c, err), "mount bay 2");
            card.setBayWriteBack(0, false); card.setBayWriteBack(2, false);
        };
        auto status = [](pom2::SmartPortCard& card, uint8_t unit) {
            card.deviceSelectWrite(0xE, 0);                 // BEGIN
            const uint8_t call[] = { 0x00, 0x03, unit, 0x00, 0x00, 0x00 };
            for (uint8_t v : call) card.deviceSelectWrite(0x7, v);
            return card.deviceSelectRead(0xE);
        };
        auto addBay1 = [&](pom2::SmartPortCard& card) {
            std::string err;
            card.setBayType(1, k35); check(card.mountBay(1, b, err), "mount bay 1");
            card.setBayWriteBack(1, false);
        };
        // The bus side, as IIcExternalSmartPort::bind reads it: cable
        // position 1 (unit 2) reads block 0 of the disk the chain names.
        auto tagAtUnit2 = [](pom2::SmartPortCard& card) {
            pom2::SmartPortBusUnit* u = card.smartPortBusUnit(1);
            uint8_t blk[512] = {};
            if (!u || !u->readBlock(0, blk)) return std::string();
            return std::string(reinterpret_cast<const char*>(blk), 8);
        };

        pom2::SmartPortCard card(5);
        build(card);
        // A host's questions number nothing: the blob is the same before and
        // after them (a session saved after a panel looked at the chain used
        // to differ from its twin's).
        std::vector<uint8_t> quiet, asked;
        card.appendSnapshotState(quiet);
        check(card.chainLength() == 2 && card.bayForChainNumber(2) == 2,
              "a host's look at the chain sees the would-be numbering");
        card.appendSnapshotState(asked);
        check(quiet == asked, "…and changes nothing a snapshot carries");
        check(quiet[quiet.size() - pom2::SmartPortCard::kMaxUnits * 8 -
                    pom2::SmartPortCard::kChainTail] == pom2::SmartPortCard::kChainNotNumbered,
              "a chain no guest has touched is recorded as not numbered");

        check(status(card, 2) == 0x00, "the guest numbers the chain: unit 2 answers");
        std::vector<uint8_t> numbered;
        card.appendSnapshotState(numbered);
        addBay1(card);
        card.loadSnapshotState(numbered.data(), numbered.size());
        check(card.chainLength() == 2 && card.bayForChainNumber(2) == 2,
              "restored: unit 2 is still bay 2, the drive added in bay 1 unnumbered");
        check(status(card, 2) == 0x00 && status(card, 3) == 0x28,
              "…the guest's unit 2 answers and there is no unit 3");
        check(tagAtUnit2(card) == "SNAP-C00", "…and the rear port's unit 2 is bay 2's disk");

        // The same capture taken BEFORE any guest access.
        pom2::SmartPortCard fresh(5);
        build(fresh);
        std::vector<uint8_t> early;
        fresh.appendSnapshotState(early);
        addBay1(fresh);
        fresh.loadSnapshotState(early.data(), early.size());
        check(status(fresh, 3) == 0x00 && fresh.bayForChainNumber(2) == 1,
              "not numbered at the capture: the guest numbers the drive added since");
        check(tagAtUnit2(fresh) == "SNAP-B00", "…on the rear port's bus too");
    }

    // ── A unit whose drive left: $06 on a cable chain only (2026-12-22) ──
    // [C] Liron $CA76 / $CDED / $CD5C (run in smartport_liron_parity): with
    // NO drive left on the cable, a number inside the count is $06 BUSERR and
    // the count drops to 0. A CFFA3000 is not a cable: its eight SmartPort
    // devices are fixed slots, numbered with or without a medium, so an empty
    // one is $28 on every call and STATUS unit 0 keeps saying 8. (What the
    // real board's AVR firmware answers is [F]: settled by its firmware or a
    // capture.)
    {
        auto call = [](pom2::SmartPortCard& card, uint8_t cmd, uint8_t unit) {
            card.deviceSelectWrite(0xE, 0);                 // BEGIN
            const uint8_t c[] = { cmd, 0x03, unit, 0x00, 0x00, 0x00 };
            for (uint8_t v : c) card.deviceSelectWrite(0x7, v);
            return card.deviceSelectRead(0xE);
        };
        auto count = [&](pom2::SmartPortCard& card) {
            if (call(card, 0x00, 0) != 0x00) return -1;
            return int(card.deviceSelectRead(0x9));         // first result byte
        };
        pom2::Cffa3000Card cffa(5);
        check(count(cffa) == 8, "an empty CFFA3000: STATUS unit 0 counts 8");
        check(call(cffa, 0x00, 1) == 0x28, "…STATUS unit 1 (an empty slot) is $28");
        check(call(cffa, 0x01, 1) == 0x28, "…READ unit 1 is $28");
        check(call(cffa, 0x00, 1) == 0x28, "…and stays $28 on the next call");
        check(count(cffa) == 8 && cffa.chainLength() == 8,
              "…the count is still 8: nothing was renumbered");

        // The cable chain, for contrast: its one drive leaves.
        const std::string a = makeImage(dir, "LEFT-A00");
        pom2::SmartPortCard card(5);
        card.setUnitCount(2);
        std::string err;
        card.setBayType(0, std::string(pom2::SmartPort35Unit::kKindKey));
        check(card.mountBay(0, a, err), "mount bay 0");
        card.setBayWriteBack(0, false);
        check(call(card, 0x00, 1) == 0x00, "the cable's unit 1 answers");
        card.setBayType(0, std::string());
        check(call(card, 0x00, 1) == 0x06, "…its drive gone, the last one: $06 BUSERR");
        check(count(card) == 0, "…and the chain counts 0");
    }

    rc = g_failures ? 1 : 0;
    fs::remove_all(dir, ec);
    std::printf(g_failures ? "\nFAILED (%d)\n" : "\nPASS\n", g_failures);
    return rc;
}
