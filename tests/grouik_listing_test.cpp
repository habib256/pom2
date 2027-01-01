// SPDX-License-Identifier: GPL-3.0-or-later
#include "Assembler6502.h"
#include "DisasmOperand.h"
#include "debugger/DebuggerStopInput.h"
#include <array>
#include <cstdio>

int main()
{
    using namespace pom2;
    int cases = 0, failed = 0;
    const auto check = [&](bool ok, const std::string& title) {
        std::printf("%03d %s %s\n", ++cases, ok ? "PASS" : "FAIL", title.c_str());
        failed += !ok;
    };
    std::array<uint8_t, 65536> ram{};
    ListingFrame f;
    f.memory = ram.data();
    f.debugger = true;
    // Cross $FFFF in both directions. Check the listing's destination even
    // when the CPU would fall through, and suppress predictions off the PC.
    const auto branch = [&](const std::string& mnemonic, int length, int delta, bool taken) {
        const uint16_t pc = delta < 0 ? 1 : 0xfffe;
        const uint16_t destination = uint16_t(pc + length + delta);
        const auto line = mnemonic + (length == 3 ? " $80," : " ") + std::to_string(destination);
        std::vector<uint8_t> bytes;
        std::string error;
        if (!assemble6502(line, pc, f.isa, bytes, error) || bytes.size() != size_t(length)) {
            check(false, line + " " + error);
            return;
        }
        for (int i = 0; i < length; ++i) ram[uint16_t(pc + i)] = bytes[i];
        f.pc = pc;
        uint16_t target = 0;
        const auto note = operandInfo(f, pc);
        f.pc = uint16_t(pc + length);
        check(disasmFollowTarget(ram.data(), pc, f.isa, target) && target == destination &&
              note == (!taken ? "not taken" : delta < 0 ? "taken back" : "taken fwd") &&
              operandInfo(f, pc).empty(), line + " P=" + std::to_string(f.p) +
              " zp=" + std::to_string(ram[0x80]));
    };
    struct Flag { const char* clear; const char* set; uint8_t mask; };
    for (Flag flag : {Flag{"BPL","BMI",128}, Flag{"BVC","BVS",64},
                      Flag{"BCC","BCS",1}, Flag{"BNE","BEQ",2}}) {
        for (bool set : {false, true}) {
            f.p = set ? flag.mask : uint8_t(~flag.mask);
            branch(flag.clear, 2, -128, !set);
            branch(flag.set, 2, 127, set);
        }
    }
    for (int bit = 0; bit < 8; ++bit)
    for (bool set : {false, true}) {
        f.isa = set ? Cpu6502Set::Rockwell65C02 : Cpu6502Set::Superset65C02;
        ram[0x80] = set ? uint8_t(1 << bit) : uint8_t(~(1 << bit));
        branch("BBR" + std::to_string(bit), 3, 127, !set);
        branch("BBS" + std::to_string(bit), 3, -128, set);
    }
    f.isa = Cpu6502Set::Ncr65C02;
    for (int delta : {-128, -1, 0, 127}) branch("BRA", 2, delta, true);

    DebuggerSymbols symbols;
    std::string error;
    if (!symbols.load("3100 $200F\n3200 0x200F\n3300 0X200F\n200F END\n"
                      "MAINEND = main:$200F\nAUXEND = aux0:$200F\n", error)) return 1;
    for (std::string prefix : {"", "main:", "aux0:", "aux1:"})
    for (std::string literal : {"$200F", "0x200F", "0X200F"}) {
        const auto single = parseStopInput(symbols, prefix + literal, false);
        check(single.resolved && single.location.addr == 0x200f && single.typedLabel.empty(),
              "numeric PC " + prefix + literal);
        const auto range = parseStopInput(symbols, prefix + "2000.." + literal, true);
        check(range.resolved && range.last == 0x200f, "numeric end " + prefix + literal);
    }
    for (std::string prefix : {"main:", "aux0:"})
    for (std::string first : {"2000", "$2001", "0x2002", "0X2003"}) {
        const auto start = prefix + first + "..";
        const bool main = prefix == "main:";
        const auto other = start + (main ? "AUXEND" : "MAINEND");
        check(!parseStopInput(symbols, other, true).resolved, "different banks " + other);
        const auto same = start + (main ? "MAINEND" : "AUXEND");
        const auto result = parseStopInput(symbols, same, true);
        check(result.resolved && result.last == 0x200f &&
              result.location.bank.kind == (main ? DebugBank::Main : DebugBank::Aux), "same bank " + same);
        check(!parseStopInput(symbols, start + "END", false).resolved, "PC range " + start + "END");
    }
    return failed || cases != 100;
}
