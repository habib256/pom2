// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later
//
// host_file_import — HostFileImport.h: what a host file becomes on its way
// onto an Apple volume. One decision shared by pom2_dos33 and pom2_prodos.

#include "AppleSingle.h"
#include "ApplesoftTokenizer.h"
#include "HostFileImport.h"

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

using namespace pom2;

namespace {
int failures = 0;
#define CHECK(cond)                                                        \
    do {                                                                   \
        if (!(cond)) {                                                     \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);    \
            ++failures;                                                    \
        }                                                                  \
    } while (0)

std::vector<uint8_t> bytesOf(const std::string& s) { return { s.begin(), s.end() }; }
}  // namespace

int main()
{
    const std::string listing = "10 PRINT \"HI\"\n20 GOTO 10\n";
    std::vector<uint8_t> program;
    std::vector<applesoft::TokenizeError> errors;
    CHECK(applesoft::tokenize(listing, program, errors));

    // What is a listing and what is not.
    CHECK(looksLikeBasicListing(bytesOf(listing)));
    CHECK(looksLikeBasicListing(bytesOf("\r\n  10 REM\r\n")));
    CHECK(!looksLikeBasicListing(program));                    // $00 terminators, tokens
    CHECK(!looksLikeBasicListing(bytesOf("PRINT 1\n")));       // no line number
    CHECK(!looksLikeBasicListing({}));
    CHECK(!looksLikeBasicListing(bytesOf("\n\n")));

    // Where a DOS 3.3 program was saved from: its line links say it.
    CHECK(applesoftLoadAddress(program) == 0x0801);
    std::vector<uint8_t> high = program;
    for (std::size_t at = 0; high[at + 1] != 0;) {
        const std::size_t next = static_cast<std::size_t>(high[at] | high[at + 1] << 8) - 0x0801;
        high[at + 1] = static_cast<uint8_t>(high[at + 1] + 0x38);        // $08xx -> $40xx
        at = next;
    }
    CHECK(applesoftLoadAddress(high) == 0x4001);
    high[1] = 0x41;                                                      // links that disagree
    CHECK(applesoftLoadAddress(high) == 0x0801);
    CHECK(applesoftLoadAddress({}) == 0x0801 && applesoftLoadAddress({ 0, 0 }) == 0x0801);

    ImportedFile f;
    std::string error;

    // An editor's BOM does not make a listing "not a listing", and a byte the
    // Apple II cannot store is an ERROR naming it — both used to land as raw
    // text typed BAS, without a word (bug hunt 2026-11-18 round 2).
    CHECK(looksLikeBasicListing(bytesOf("\xEF\xBB\xBF" + listing)));
    CHECK(importHostFile("/tmp/x/BOM.bas", bytesOf("\xEF\xBB\xBF" + listing), f, error));
    CHECK(f.type == 0xFC && f.data == program);
    CHECK(!importHostFile("/tmp/x/ACCENT.bas", bytesOf("10 REM caf\xC3\xA9\n"), f, error));
    CHECK(error.find("no Apple II representation") != std::string::npos);
    f = {}; error.clear();

    // A typed listing under an Applesoft name becomes the program.
    CHECK(importHostFile("/tmp/x/HELLO.bas", bytesOf(listing), f, error));
    CHECK(f.name == "HELLO" && f.type == 0xFC && f.aux == 0x0801 && f.auxStated);
    CHECK(f.data == program);
    CHECK(f.note.find("tokenized") != std::string::npos);

    // The program as the disk stores it is left exactly as it is.
    CHECK(importHostFile("HELLO.bas", program, f, error));
    CHECK(f.data == program && f.type == 0xFC && f.note.empty());
    CHECK(!f.auxStated);                                       // nothing said the aux

    // …and so is a listing, on request.
    CHECK(importHostFile("HELLO.bas", bytesOf(listing), f, error, /*tokenize=*/false));
    CHECK(f.data == bytesOf(listing));

    // A listing under another type's name is not touched: only Applesoft is.
    CHECK(importHostFile("HELLO.txt", bytesOf(listing), f, error));
    CHECK(f.type == 0x04 && f.data == bytesOf(listing) && f.name == "HELLO");

    // The tag carries the pair, and a tagged Applesoft listing is tokenized
    // AT THE ADDRESS THE TAG NAMES.
    CHECK(importHostFile("GAME#062000", { 1, 2, 3 }, f, error));
    CHECK(f.name == "GAME" && f.type == 0x06 && f.aux == 0x2000 && f.auxStated);
    CHECK(importHostFile("HI.BAS#FC4001", bytesOf(listing), f, error));
    std::vector<uint8_t> at4001;
    CHECK(applesoft::tokenize(listing, at4001, errors, 0x4001));
    CHECK(f.name == "HI.BAS" && f.aux == 0x4001 && f.data == at4001 && f.data != program);

    // An untagged .bin states no aux: the tool's default applies, and the
    // tools' default is the one `get` would have written (0), never a guess.
    CHECK(importHostFile("PIC.bin", { 9 }, f, error));
    CHECK(f.name == "PIC" && f.type == 0x06 && f.aux == 0 && !f.auxStated);

    // AppleSingle states the type itself and wins over the name.
    applesingle::File wrapped;
    wrapped.data = { 0xA9, 0xC1, 0x60 };
    wrapped.hasProdosInfo = true;
    wrapped.fileType = 0x06;
    wrapped.auxType  = 0x0300;
    CHECK(importHostFile("prog.as", applesingle::encode(wrapped), f, error));
    CHECK(f.name == "prog" && f.type == 0x06 && f.aux == 0x0300 && f.auxStated);
    CHECK(f.data == wrapped.data);
    CHECK(f.note.find("AppleSingle") != std::string::npos);
    CHECK(importHostFile("thing.txt", applesingle::encode(wrapped), f, error));
    CHECK(f.type == 0x06 && f.name == "thing");                // the wrapper, not ".txt"

    for (const char* path : {"prog.As", "prog.aS"}) {
        CHECK(importHostFile(path, applesingle::encode(wrapped), f, error));
        CHECK(f.name == "prog" && f.data == wrapped.data);
    }

    // These are literal bytes in an Applesoft source file. In particular,
    // Ctrl-D in a PRINT string is how a BASIC program issues DOS commands.
    for (const char* line : {"10 PRINT \"\x04" "CATALOG\"",
                             "10 REM \x07" "BELL", "10 DATA \x0b" "X,Y",
                             "10 PRINT \"\x7f\""}) {
        std::vector<uint8_t> expected;
        CHECK(applesoft::tokenize(line, expected, errors));
        CHECK(importHostFile("CONTROL.bas", bytesOf(line), f, error));
        CHECK(f.data == expected);
    }

    // A wrapper with no ProDOS info: the bytes are unwrapped, the name types them.
    applesingle::File bare;
    bare.data = bytesOf("plain\n");
    CHECK(importHostFile("NOTE.txt", applesingle::encode(bare), f, error));
    CHECK(f.type == 0x04 && f.data == bare.data);

    // A wrapped Applesoft LISTING is unwrapped, then tokenized at its aux.
    applesingle::File wrappedListing;
    wrappedListing.data = bytesOf(listing);
    wrappedListing.hasProdosInfo = true;
    wrappedListing.fileType = 0xFC;
    wrappedListing.auxType  = 0x0801;
    CHECK(importHostFile("HELLO.as", applesingle::encode(wrappedListing), f, error));
    CHECK(f.type == 0xFC && f.data == program);

    // A resource fork is half of a GS/OS extended file: dropping it is the
    // user's call, never a silent one (bug hunt 2026-11-07).
    applesingle::File forked;
    forked.data = { 1, 2, 3 };
    forked.resource = { 9, 9, 9, 9 };
    forked.hasProdosInfo = true;
    forked.fileType = 0xB3;
    forked.auxType  = 0xDB07;
    {
        ImportedFile keep;
        keep.name = "KEEP";
        CHECK(!importHostFile("APP.as", applesingle::encode(forked), keep, error));
        CHECK(error.find("resource fork") != std::string::npos && keep.name == "KEEP");
    }
    CHECK(importHostFile("APP.as", applesingle::encode(forked), f, error, true,
                         /*dropResourceFork=*/true));
    CHECK(f.data == forked.data && f.type == 0xB3 && f.note.find("DROPPED") != std::string::npos);

    // The leading-dot escape, as the ProDOS host folder and `pom2_prodos get`
    // write it, comes back as the guest's `.PROFILE` — on a TAGGED name only
    // (HostFileTag.h); an untagged `%2e` name keeps the name it always had.
    CHECK(importHostFile("%2ePROFILE#040000", bytesOf("X\n"), f, error));
    CHECK(f.name == ".PROFILE" && f.type == 0x04);
    CHECK(importHostFile("%2EPROFILE#040000", bytesOf("X\n"), f, error));
    CHECK(f.name == ".PROFILE");
    CHECK(importHostFile("%2eNOTES.txt", bytesOf("X\n"), f, error));
    CHECK(f.name == "%2eNOTES" && f.type == 0x04);

    // An untagged Applesoft file nothing gave an aux is at $0801 — the aux
    // `.bas` carries out (HostFileTag.cpp) and the host folder assigns. A
    // `pom2_prodos get` + `put` of a BAS file turned $0801 into $0000. A tag
    // still says what it says.
    CHECK(importHostFile("HELLO.bas", program, f, error));
    CHECK(f.aux == 0x0801 && !f.auxStated);
    CHECK(importHostFile("HELLO#FC0000", program, f, error));
    CHECK(f.aux == 0x0000 && f.auxStated);
    CHECK(importHostFile("PIC.bin", { 9 }, f, error) && f.aux == 0);   // only Applesoft

    // The EFFECTIVE type decides the tokenizing, -t included: `-t T` on a
    // `.bas` listing stored the tokenized program as text, `-t A` on a `.txt`
    // listing stored ASCII as an A program, and `pom2_prodos -t BAS` left the
    // ASCII and aux $0000.
    {
        ImportOptions asText;
        asText.type = 0x04;
        CHECK(importHostFile("HELLO.bas", bytesOf(listing), f, error, asText));
        CHECK(f.type == 0x04 && f.data == bytesOf(listing) && f.note.empty());
        ImportOptions asBasic;
        asBasic.type = 0xFC;
        CHECK(importHostFile("prog.txt", bytesOf(listing), f, error, asBasic));
        CHECK(f.type == 0xFC && f.data == program && f.aux == 0x0801);
        CHECK(f.note.find("tokenized") != std::string::npos);
        asBasic.aux = 0x4001;                                    // -a: tokenized there
        CHECK(importHostFile("prog.txt", bytesOf(listing), f, error, asBasic));
        CHECK(f.data == at4001 && f.aux == 0x4001 && f.auxStated);
        asBasic.tokenizeListings = false;                        // --no-tokenize still wins
        CHECK(importHostFile("prog.txt", bytesOf(listing), f, error, asBasic));
        CHECK(f.data == bytesOf(listing));
    }

    // A guest file whose own bytes ARE an AppleSingle leaves tagged and must
    // come back as those bytes: a tag, or the caller (`--no-unwrap`, and
    // `pom2_prodos --raw`), turns the unwrap off. Untagged, it still unwraps.
    {
        const std::vector<uint8_t> asBytes = applesingle::encode(wrapped);
        CHECK(importHostFile("CC65.OUT#060803", asBytes, f, error));
        CHECK(f.data == asBytes && f.type == 0x06 && f.aux == 0x0803 && f.note.empty());
        ImportOptions keep;
        keep.unwrapAppleSingle = false;
        CHECK(importHostFile("prog.as", asBytes, f, error, keep));
        CHECK(f.data == asBytes && f.note.empty() && f.name == "prog.as");
        CHECK(importHostFile("prog.as", asBytes, f, error));
        CHECK(f.data == wrapped.data);
    }

    // Refusals name the cause, and leave the output alone.
    ImportedFile untouched;
    untouched.name = "KEEP";
    std::vector<uint8_t> broken = applesingle::encode(wrapped);
    broken.resize(30);
    CHECK(!importHostFile("prog.as", broken, untouched, error));
    CHECK(error.find("AppleSingle") != std::string::npos && untouched.name == "KEEP");
    CHECK(!importHostFile("BAD.bas", bytesOf("10 PRINT 1\n99999 PRINT 2\n"), untouched, error));
    CHECK(error.find("line 2") != std::string::npos && untouched.name == "KEEP");
    CHECK(!importHostFile("EMPTY#FCFFFF", bytesOf("10 END\n10\n"), untouched, error));
    CHECK(error.find("end marker runs past $FFFF") != std::string::npos &&
          error.find("line 0") == std::string::npos && untouched.name == "KEEP");

    if (failures) { std::printf("host_file_import: %d check(s) failed\n", failures); return 1; }
    std::printf("host_file_import: OK\n");
    return 0;
}
