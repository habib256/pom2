// POM2 — GPL-3.0-or-later
// SessionDebugger — see the header.
#include "SessionDebugger.h"

#include "DebuggerWatchList.h"
#include "Logger.h"
#include "SessionMedia.h"

#include <algorithm>
#include <cstddef>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace pom2 {
namespace {

// Layout (v1), little-endian:
//   u8  version (1)
//   u16 breakpoints; each: u16 addr, u8 bank kind, u8 index, u8 segment,
//       u8 flags (bit 0 condition, bit 1 gate), [condition: u8 register,
//       u8 compare, u16 value, u16 mask], [gate]
//   u16 watchpoints; each: u16 addr, u8 bank kind, u8 index, u8 segment,
//       u8 access (1 read, 2 write, 3 both), u8 flags (bit 1 gate), [gate]
//   u32 watch-list text length + text (the Watch window's own form)
//   u8  has mark, u64 cycle mark
//   u16 symbol-file path length + UTF-8, u16 source-map path length + UTF-8
// gate: u8 beam, u16 vMin, u16 vMax, u8 hMin, u8 hMax, u8 value on,
//       u8 compare, u8 value, u32 passes to let go by
// Version 2 of DEBUGGER and its "disabled" flags were written by development
// builds of 2026-12-13 and 14 only, and are still read.
constexpr uint8_t     kVersion        = 2;
// What v1.3.2 does not know, in a section it skips (2026-12-14):
//   u8 version (1); u16 count + u16 index of each breakpoint switched off, the
//   same for the watchpoints; u8 first symbol file on; u8 count, then per extra
//   file u8 on, u16 length + UTF-8 path
constexpr char        kExtraSection[] = "DEBUGEXT";
constexpr std::size_t kMaxWatchText   = 64 * 1024;
constexpr std::size_t kMaxSectionBytes =
    1 + 2 + 65535u * (7 + 6 + 14) + 2 + 65535u * (7 + 14) + 4 + kMaxWatchText + 9 +
    2 + (1 + SessionDebuggerUi::maxFiles) * (3 + kMaxSessionHostPathBytes);

void put16(std::vector<uint8_t>& o, uint16_t v) { o.push_back(uint8_t(v)); o.push_back(uint8_t(v >> 8)); }
void put32(std::vector<uint8_t>& o, uint32_t v) { for (int i = 0; i < 4; ++i) o.push_back(uint8_t(v >> (8 * i))); }
void put64(std::vector<uint8_t>& o, uint64_t v) { for (int i = 0; i < 8; ++i) o.push_back(uint8_t(v >> (8 * i))); }

void putBank(std::vector<uint8_t>& o, const DebugAddress& at)
{
    put16(o, at.addr);
    o.push_back(uint8_t(at.bank.kind));
    o.push_back(at.bank.index);
    o.push_back(at.bank.segment);
}

void putGate(std::vector<uint8_t>& o, const Debugger::Gate& g)
{
    o.push_back(g.beam ? 1 : 0);
    put16(o, g.vMin); put16(o, g.vMax);
    o.push_back(g.hMin); o.push_back(g.hMax);
    o.push_back(g.valueOn ? 1 : 0);
    o.push_back(uint8_t(g.valueCompare));
    o.push_back(g.value);
    put32(o, g.ignore);
}

void putText(std::vector<uint8_t>& o, const std::string& text)
{
    put16(o, uint16_t(text.size()));
    o.insert(o.end(), text.begin(), text.end());
}

struct In {
    const std::vector<uint8_t>& b;
    std::size_t pos = 0;
    bool ok = true;
    bool need(std::size_t n) { if (!ok || b.size() - pos < n) ok = false; return ok; }
    uint8_t  u8()  { return need(1) ? b[pos++] : 0; }
    uint16_t u16() { if (!need(2)) return 0; const uint16_t v = uint16_t(b[pos] | (b[pos + 1] << 8)); pos += 2; return v; }
    uint32_t u32() { uint32_t v = 0; if (!need(4)) return 0; for (int i = 0; i < 4; ++i) v |= uint32_t(b[pos++]) << (8 * i); return v; }
    uint64_t u64() { uint64_t v = 0; if (!need(8)) return 0; for (int i = 0; i < 8; ++i) v |= uint64_t(b[pos++]) << (8 * i); return v; }
    std::string text(std::size_t n) {
        if (!need(n)) return {};
        std::string s(reinterpret_cast<const char*>(b.data() + pos), n); pos += n; return s;
    }
};

bool readBank(In& in, DebugAddress& at)
{
    at.addr = in.u16();
    const uint8_t kind = in.u8();
    at.bank.index   = in.u8();
    at.bank.segment = in.u8();
    // The Debugger keeps every breakpoint under its physical cell
    // (physicalCell) and this writer puts down nothing else, so an older
    // POM2 reading a file written now meets only kinds it knows. The first
    // build that knew the A15 flip (2026-12-02) kept an `aux0a15` key naming
    // no cell as it was typed and wrote it as kind AuxA15: that kind is read
    // here (the caller files a reachable one under its cell and skips the
    // rest), so those sessions still load. Anything beyond is not a record
    // any POM2 wrote.
    if (!in.ok || kind > uint8_t(DebugBank::AuxA15)) return false;
    at.bank.kind = DebugBank::Kind(kind);
    // The qualifier must be one the debugger itself writes and reads back:
    // its text form round-trips (docs/debugger-banks.md).
    DebugBank check;
    return DebugBank::parse(at.bank.text(), check) && check == at.bank;
}

bool readGate(In& in, Debugger::Gate& g)
{
    const uint8_t beam = in.u8();
    g.vMin = in.u16(); g.vMax = in.u16();
    g.hMin = in.u8();  g.hMax = in.u8();
    const uint8_t valueOn = in.u8(), compare = in.u8();
    g.value  = in.u8();
    g.ignore = in.u32();
    if (!in.ok || beam > 1 || valueOn > 1 || compare > uint8_t(Debugger::Compare::GreaterEqual)) return false;
    g.beam = beam != 0; g.valueOn = valueOn != 0;
    g.valueCompare = Debugger::Compare(compare);
    return true;
}

bool readPath(In& in, std::string& out)
{
    const uint16_t n = in.u16();
    out = in.text(n);
    return in.ok && (out.empty() || validSessionHostPathText(out));
}

}  // namespace

bool debuggerHoldsBreakpoints(const Debugger& debugger)
{
    return debugger.breakpointCount() != 0 || debugger.watchpointCount() != 0;
}

void captureSessionDebugger(const Debugger& debugger, SessionDebuggerRecord& out)
{
    out.breakpoints.clear();
    out.watchpoints.clear();
    for (const DebugAddress& at : debugger.bankBreakpoints()) {
        SessionDebuggerRecord::Breakpoint bp;
        bp.at = at;
        if (at.bank.kind == DebugBank::Any) {
            const auto c = debugger.conditions().find(at.addr);
            if (c != debugger.conditions().end()) { bp.hasCondition = true; bp.condition = c->second; }
        } else {
            const auto c = debugger.bankConditions().find(at);
            if (c != debugger.bankConditions().end()) { bp.hasCondition = true; bp.condition = c->second; }
        }
        const auto g = debugger.breakpointGates().find(at);
        if (g != debugger.breakpointGates().end()) { bp.hasGate = true; bp.gate = g->second.gate; }
        out.breakpoints.push_back(bp);
    }
    for (const Debugger::Watch& w : debugger.watchpoints()) {
        SessionDebuggerRecord::Watchpoint wp;
        wp.at = DebugAddress{w.addr, w.bank};
        wp.access = w.access;
        const auto g = debugger.watchGates().find(wp.at);
        if (g != debugger.watchGates().end()) { wp.hasGate = true; wp.gate = g->second.gate; }
        out.watchpoints.push_back(wp);
    }
}

void appendSessionDebugger(std::vector<uint8_t>& core, const SessionDebuggerRecord& record)
{
    if (record.empty()) return;
    // Only physical cells are written (readBank): a key spelt through the
    // A15 flip goes down as the cell it reaches, one that reaches none is
    // left out, so no reader ever meets kind AuxA15 from this writer.
    std::vector<SessionDebuggerRecord::Breakpoint> breakpoints;
    std::vector<SessionDebuggerRecord::Watchpoint> watchpoints;
    for (auto bp : record.breakpoints)
        if (namesCell(bp.at)) { bp.at = physicalCell(bp.at); breakpoints.push_back(bp); }
    for (auto wp : record.watchpoints)
        if (namesCell(wp.at)) { wp.at = physicalCell(wp.at); watchpoints.push_back(wp); }
    // Each address in a range costs one entry. Two 32 KiB ranges on
    // separate banks can fill the 16-bit count before any plain watches.
    // Prioritize plain watches only on overflow, keeping the original
    // DEBUGEXT indices when every watch fits.
    if (watchpoints.size() > 65535)
        std::stable_partition(watchpoints.begin(), watchpoints.end(),
                              [](const auto& wp) { return wp.at.bank.kind == DebugBank::Any; });
    const std::size_t bps = std::min<std::size_t>(breakpoints.size(), 65535);
    const std::size_t wps = std::min<std::size_t>(watchpoints.size(), 65535);
    if (bps < breakpoints.size() || wps < watchpoints.size())
        pom2::log().warn("Session", "the session keeps 65535 breakpoints and 65535 watchpoints: " +
            std::to_string(breakpoints.size() - bps + watchpoints.size() - wps) + " left out");
    // Version 1, always: v1.3.2 refuses a whole session over anything else in
    // this record, a flag it does not know included. What came after it goes in
    // DEBUGEXT, which it skips (the switched-off breakpoints are then on).
    std::vector<uint8_t> o{uint8_t(1)};
    std::vector<uint16_t> offBreakpoints, offWatchpoints;
    put16(o, uint16_t(bps));
    for (std::size_t i = 0; i < bps; ++i) {
        const auto& bp = breakpoints[i];
        putBank(o, bp.at);
        o.push_back(uint8_t((bp.hasCondition ? 1 : 0) | (bp.hasGate ? 2 : 0)));
        if (bp.hasGate && bp.gate.disabled) offBreakpoints.push_back(uint16_t(i));
        if (bp.hasCondition) {
            o.push_back(uint8_t(bp.condition.reg));
            o.push_back(uint8_t(bp.condition.compare));
            put16(o, bp.condition.value);
            put16(o, bp.condition.mask);
        }
        if (bp.hasGate) putGate(o, bp.gate);
    }
    put16(o, uint16_t(wps));
    for (std::size_t i = 0; i < wps; ++i) {
        const auto& wp = watchpoints[i];
        putBank(o, wp.at);
        o.push_back(uint8_t(wp.access));
        o.push_back(uint8_t(wp.hasGate ? 2 : 0));
        if (wp.hasGate && wp.gate.disabled) offWatchpoints.push_back(uint16_t(i));
        if (wp.hasGate) putGate(o, wp.gate);
    }
    std::string watch = record.ui.watchList.size() <= kMaxWatchText ? record.ui.watchList : std::string();
    if (watch.find('\0') != std::string::npos) {
        // Keep readable Watch rows without writing a record the session
        // reader would refuse because of a damaged text field.
        DebuggerWatchList parsed;
        parsed.parse(watch);
        watch = parsed.text();
    }
    put32(o, uint32_t(watch.size()));
    o.insert(o.end(), watch.begin(), watch.end());
    o.push_back(record.ui.hasMark ? 1 : 0);
    put64(o, record.ui.cycleMark);
    // A path that is not plain text is not written (the HOSTPATH rule).
    putText(o, validSessionHostPathText(record.ui.symbolsPath) ? record.ui.symbolsPath : std::string());
    putText(o, validSessionHostPathText(record.ui.sourceMapPath) ? record.ui.sourceMapPath : std::string());
    appendSessionCoreSection(core, kSessionDebuggerSection, o);

    // Keep the original record readable by older versions. A separate
    // section binds resolved symbol values to the original breakpoint rows.
    std::vector<uint8_t> expressions{1};
    for (size_t i=0;i<bps;++i) {
        const auto& bp=breakpoints[i];
        if (!bp.hasCondition || !bp.condition.expression) continue;
        put16(expressions,uint16_t(i));
        putText(expressions,bp.condition.expression->resolved());
    }
    if (expressions.size()>1) appendSessionCoreSection(core,"DEBUGEXP",expressions);

    if (offBreakpoints.empty() && offWatchpoints.empty() && record.ui.symbolsEnabled &&
        record.ui.extraSymbols.empty()) return;
    std::vector<uint8_t> more{uint8_t(1)};
    for (const auto* off : {&offBreakpoints, &offWatchpoints}) {
        put16(more, uint16_t(off->size()));
        for (const uint16_t index : *off) put16(more, index);
    }
    more.push_back(record.ui.symbolsEnabled ? 1 : 0);
    const auto count = std::min<size_t>(record.ui.extraSymbols.size(), SessionDebuggerUi::maxFiles - 1);
    more.push_back(uint8_t(count));
    for (size_t i = 0; i < count; ++i) {
        const auto& file = record.ui.extraSymbols[i];
        more.push_back(file.enabled ? 1 : 0);
        putText(more, validSessionHostPathText(file.path) ? file.path : std::string());
    }
    appendSessionCoreSection(core, kExtraSection, more);
}

bool readSessionDebugger(const std::vector<uint8_t>& core, bool& present,
                         SessionDebuggerRecord& out, std::string& error)
{
    present = false;
    out = SessionDebuggerRecord{};
    std::vector<uint8_t> bytes;
    if (!findSessionCoreSection(core, kSessionDebuggerSection, kMaxSectionBytes, bytes, present, error)) {
        error = "invalid session debugger record"; return false;
    }
    if (!present) return true;
    const auto bad = [&] { error = "invalid session debugger record"; present = false; out = {}; return false; };
    In in{bytes};
    const auto version = in.u8();
    if (version != 1 && version != kVersion) return bad();
    SessionDebuggerRecord staged;
    // The place in `staged` of each entry of the file, -1 for one left out.
    std::vector<int> breakpointAt, watchpointAt;
    std::set<DebugAddress> seenBreakpoints;
    std::map<DebugAddress, std::size_t> seenWatchpoints;   // cell -> index in staged
    const uint16_t bps = in.u16();
    for (unsigned i = 0; in.ok && i < bps; ++i) {
        SessionDebuggerRecord::Breakpoint bp;
        if (!readBank(in, bp.at)) return bad();
        const uint8_t flags = in.u8();
        if ((flags & ~7u) || (flags & 6) == 4) return bad();
        if (flags & 1) {
            const uint8_t reg = in.u8(), compare = in.u8();
            bp.condition.value = in.u16(); bp.condition.mask = in.u16();
            if (reg > uint8_t(Debugger::Register::PC) || compare > uint8_t(Debugger::Compare::GreaterEqual))
                return bad();
            bp.hasCondition = true;
            bp.condition.reg = Debugger::Register(reg);
            bp.condition.compare = Debugger::Compare(compare);
        }
        if (flags & 2) { if (!readGate(in, bp.gate)) return bad(); bp.hasGate = true; }
        // Read whole, so the next entry starts where it should; kept only
        // when it names a cell, and then under that cell (readBank).
        bp.gate.disabled = (flags & 4) != 0;
        bp.at = physicalCell(bp.at);
        // A session written before the $E000 fold (2026-12-16) may name one
        // cell twice (lc1:$E000 and lc2:$E000, now lc0): the first entry is
        // kept whole and the later one dropped, extensions included — merged
        // in record order, an unconditional second entry erased the first
        // one's condition (bug hunt 2026-12-16, pass 4).
        const bool keep = namesCell(bp.at) && seenBreakpoints.insert(bp.at).second;
        breakpointAt.push_back(keep ? int(staged.breakpoints.size()) : -1);
        if (keep) staged.breakpoints.push_back(bp);
    }
    const uint16_t wps = in.u16();
    for (unsigned i = 0; in.ok && i < wps; ++i) {
        SessionDebuggerRecord::Watchpoint wp;
        if (!readBank(in, wp.at)) return bad();
        const uint8_t access = in.u8(), flags = in.u8();
        if (access < 1 || access > 3 || (flags & ~6u) || flags == 4) return bad();
        wp.access = Debugger::Access(access);
        if (flags & 2) { if (!readGate(in, wp.gate)) return bad(); wp.hasGate = true; }
        wp.gate.disabled = (flags & 4) != 0;
        wp.at = physicalCell(wp.at);
        // The same rule, but the access modes are merged: the watch is one
        // per cell and its access a mask, so "lc1:$E000 Read" and
        // "lc2:$E000 Write" are a Read+Write watch on lc0:$E000, under the
        // first entry's gate. Dropping the second lost its mode (bug hunt
        // 2026-12-17, pass 9).
        const bool names = namesCell(wp.at);
        const auto [seen, fresh] = names ? seenWatchpoints.emplace(wp.at, staged.watchpoints.size())
                                         : std::pair{seenWatchpoints.end(), false};
        if (names && !fresh) {
            auto& kept = staged.watchpoints[seen->second];
            kept.access = Debugger::Access(kept.access | wp.access);
        }
        const bool keep = names && fresh;
        watchpointAt.push_back(keep ? int(staged.watchpoints.size()) : -1);
        if (keep) staged.watchpoints.push_back(wp);
    }
    const uint32_t watchBytes = in.u32();
    if (!in.ok || watchBytes > kMaxWatchText) return bad();
    staged.ui.watchList = in.text(watchBytes);
    if (staged.ui.watchList.find('\0') != std::string::npos) return bad();
    const uint8_t hasMark = in.u8();
    staged.ui.cycleMark = in.u64();
    if (hasMark > 1) return bad();
    staged.ui.hasMark = hasMark != 0;
    if (!readPath(in, staged.ui.symbolsPath) || !readPath(in, staged.ui.sourceMapPath)) return bad();
    if (version == 2) {
        const auto first = in.u8(), count = in.u8();
        if (first > 1 || count >= SessionDebuggerUi::maxFiles) return bad();
        staged.ui.symbolsEnabled = first != 0;
        staged.ui.extraSymbols.resize(count);
        for (auto& file : staged.ui.extraSymbols) {
            const auto enabled = in.u8();
            if (enabled > 1 || !readPath(in, file.path)) return bad();
            file.enabled = enabled != 0;
        }
    }
    if (!in.ok || in.pos != bytes.size()) return bad();

    std::vector<uint8_t> moreBytes;
    bool more = false;
    if (!findSessionCoreSection(core, kExtraSection, kMaxSectionBytes, moreBytes, more, error) ||
        (more && moreBytes.empty())) return bad();
    if (more && moreBytes[0] == 1) {           // version 1 only; a later version is not guessed
        In e{moreBytes};
        (void)e.u8();
        const auto switchOff = [&](const std::vector<int>& places, auto& entries) {
            const unsigned n = e.u16();
            int previous = -1;
            for (unsigned i = 0; e.ok && i < n; ++i) {
                const int index = e.u16();
                if (!e.ok || index <= previous || std::size_t(index) >= places.size()) return false;
                previous = index;
                if (places[std::size_t(index)] < 0) continue;
                auto& entry = entries[std::size_t(places[std::size_t(index)])];
                entry.hasGate = entry.gate.disabled = true;
            }
            return e.ok;
        };
        if (!switchOff(breakpointAt, staged.breakpoints) || !switchOff(watchpointAt, staged.watchpoints))
            return bad();
        const auto first = e.u8(), count = e.u8();
        if (!e.ok || first > 1 || count >= SessionDebuggerUi::maxFiles) return bad();
        staged.ui.symbolsEnabled = first != 0;
        staged.ui.extraSymbols.assign(count, {});
        for (auto& file : staged.ui.extraSymbols) {
            const auto enabled = e.u8();
            if (enabled > 1 || !readPath(e, file.path)) return bad();
            file.enabled = enabled != 0;
        }
        if (!e.ok || e.pos != moreBytes.size()) return bad();
    }
    std::vector<uint8_t> predicates;
    bool hasExpressions=false;
    if (!findSessionCoreSection(core,"DEBUGEXP",1+65535u*516u,predicates,hasExpressions,error))
        return bad();
    if (hasExpressions) {
        In expr{predicates};
        // Version 1 only; a later version is not guessed and not refused, as
        // DEBUGEXT and RUNSTATE: the breakpoints then keep their simple
        // register condition, which is what an older reader gives them.
        // (v1.3.3 refuses the whole session there — the trap DEBUGEXT was
        // made to avoid for DEBUGGER; this build stops extending it.)
        const uint8_t expressionsVersion=expr.u8();
        if (!expr.ok) return bad();
        int previous=-1;
        while (expressionsVersion==1 && expr.pos<predicates.size()) {
            const int index=expr.u16();
            const auto text=expr.text(expr.u16());
            if (!expr.ok || index<=previous || index>=bps || text.size()>512) return bad();
            previous=index;
            const int slot=breakpointAt[size_t(index)];
            if (slot<0) continue;
            auto& bp=staged.breakpoints[size_t(slot)];
            if (!bp.hasCondition || !bp.condition.compile(text,error)) return bad();
        }
    }
    out = std::move(staged);
    return true;
}

void appendSessionRunState(std::vector<uint8_t>& core, bool stopped)
{
    const std::vector<uint8_t> payload{1, uint8_t(stopped ? 1 : 0)};
    appendSessionCoreSection(core, kSessionRunStateSection, payload);
}

bool readSessionRunState(const std::vector<uint8_t>& core, SessionRunState& out, std::string& error)
{
    out = SessionRunState::NotRecorded;
    std::vector<uint8_t> bytes;
    bool present = false;
    // A later version may be longer: read up to 4 KiB, refuse only a
    // version-1 record of the wrong shape (docs/session-format.md).
    if (!findSessionCoreSection(core, kSessionRunStateSection, 4096, bytes, present, error) ||
        (present && bytes.empty())) {
        error = "invalid session run state"; return false;
    }
    if (!present || bytes[0] != 1) return true;     // absent, or a later version: not guessed
    if (bytes.size() != 2 || bytes[1] > 1) { error = "invalid session run state"; return false; }
    out = bytes[1] ? SessionRunState::Stopped : SessionRunState::Running;
    return true;
}

void applySessionDebuggerBreakpoints(Debugger& debugger, const M6502& cpu,
                                     const SessionDebuggerRecord& record)
{
    debugger.clearBreakpoints();
    debugger.clearWatchpoints();
    for (const auto& bp : record.breakpoints) {
        if (bp.hasCondition) debugger.addConditionalBreakpoint(bp.at.addr, bp.condition, cpu, bp.at.bank);
        else                 debugger.addBreakpoint(bp.at.addr, bp.at.bank);
        // A gate starts its pass count at zero: see the header.
        if (bp.hasGate) debugger.setBreakpointGate(bp.at, bp.gate);
    }
    for (const auto& wp : record.watchpoints) {
        debugger.setWatchpoint(wp.at.addr, wp.access, wp.at.bank);
        if (wp.hasGate) debugger.setWatchGate(wp.at, wp.gate);
    }
}

}
