// POM2 — GPL-3.0-or-later
#pragma once

#include "DebugAddress.h"
#include "M6502.h"
#include "Memory.h"
#include "Opcode6502.h"

#include <cstdint>

namespace pom2 {
struct InstructionInput {
    Cpu6502Set isa;
    uint16_t pc;
    uint8_t a, x, y, sp, p;
};

struct InstructionResult {
    int cycles;
    uint16_t pc;
    uint8_t a, x, y, sp, p;
    bool io, store;
    uint8_t value;
};

// memory is a dedicated scratch instance, never the controller's Memory.
// Both views cover all 65536 addresses. destination names the write bank.
inline InstructionResult previewInstruction(Memory& memory, const InstructionInput& s,
                                            const uint8_t* bytes, const DebugBank* banks,
                                            DebugAddress destination)
{
    // Run just the opcode on a private bus. No speculative I/O, IRQ, DMA,
    // debugger hooks or writes to the emulated machine.
    struct Bus final : Memory::ForeignBus {
        const uint8_t* bytes = nullptr;
        const DebugBank* banks = nullptr;
        DebugAddress dest;
        bool io = false, store = false;
        uint8_t value = 0;
        uint8_t read(uint16_t a) override {
            io |= banks[a].kind == DebugBank::Io;
            return bytes[a];
        }
        void write(uint16_t a, uint8_t v) override {
            if (a == dest.addr && dest.bank.kind != DebugBank::Any) {
                store = true;
                value = v;
            }
        }
    } bus;
    bus.bytes = bytes;
    bus.banks = banks;
    bus.dest = destination;
    memory.setForeignBus(&bus);
    M6502 cpu(&memory);
    cpu.setDiagnostics(false);
    cpu.setCpuMode(s.isa == Cpu6502Set::Nmos6502 ? M6502::CpuMode::NMOS : M6502::CpuMode::CMOS);
    cpu.setNcr65C02(s.isa == Cpu6502Set::Ncr65C02);
    cpu.setCmosSubstitute(s.isa == Cpu6502Set::Rockwell65C02);
    cpu.setProgramCounter(s.pc);
    cpu.setAccumulator(s.a);
    cpu.setXRegister(s.x);
    cpu.setYRegister(s.y);
    cpu.setStackPointer(s.sp);
    cpu.setStatusRegister(s.p);
    cpu.stepDebugged();
    memory.setForeignBus(nullptr);
    return {cpu.getCurrentInstructionCycles(), cpu.getProgramCounter(), cpu.getAccumulator(),
            cpu.getXRegister(), cpu.getYRegister(), cpu.getStackPointer(), cpu.getStatusRegister(),
            bus.io, bus.store, bus.value};
}
} // namespace pom2
