// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "memoryviewer/MemoryViewer_ImGui.h"
class Memory;
/// Fill `out` from the machine: the CPU's view, the page banks, each of
/// `sources` (physical), and the machine facts above that Memory knows.
/// The caller holds the state lock, and fills the CPU registers, the run
/// state and the breakpoints itself (they are the controller's). Reads
/// nothing with a side effect (Memory::peekCpuView's rules; a slot ROM
/// through the card's own peek, else "unknown").
void captureMemoryViewerFrame(const Memory& mem, const std::vector<pom2::DebugBank>& sources,
                              bool wantBanks, MemoryViewerFrame& out);

