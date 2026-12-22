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

// AI control server — the printer-detection endpoints (docs/printer-detection.md):
//
//   GET  /printer-port[?slot=N]      the printer side of one slot, or of every
//                                    slot holding a Super Serial Card or a
//                                    Grappler+, a 1981 Grappler or a Parallel Interface (PrinterPortControl)
//   POST /printer-port               {"slot":N,"set":"k=v,k=v"} — same option
//                                    language as --printer-port
//   GET  /slot-log?slot=N[&max=M]    drain slot N's bus-access log, M entries
//                                    at most (default 65536, up to 262144);
//                                    "remaining"/"more" say what the next
//                                    call returns before draining the bus
//                                    again
//   POST /slot-log                   {"slot":N,"enable":1[,"capacity":C]} or
//                                    {"slot":N,"enable":0}
//   GET  /printer/spool?slot=N[&from=K]
//                                    the bytes the card in slot N has sent to
//                                    its printer since byte K (hex), and the
//                                    cursor for the next call

#include "AiControlJson.h"
#include "AiControlServer.h"
#include "CentronicsPrinter.h"

#include "EmulationController.h"
#include "GrapplerCard.h"
#include "Memory.h"
#include "PrinterCard.h"
#include "PrinterPortControl.h"
#include "SlotBus.h"
#include "SuperSerialCard.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

namespace pom2 {

using namespace aijson;

namespace {

bool slotInRange(long slot) { return slot >= 1 && slot <= 7; }

// GET /slot-log pages: a log may hold up to 4 194 304 entries (POST's
// capacity bound), ~70 bytes of JSON each — one reply of hundreds of MB,
// built in a stream and copied twice more on its way out. A page of the
// default is ~4.5 MB.
constexpr long kSlotLogPageDefault = 65536;
constexpr long kSlotLogPageMax     = 262144;

}  // namespace

/// What a GET /slot-log drained from the bus and has not handed out yet, per
/// slot. Touched only by the server's single worker thread.
///
/// It is the head of the bus's own log, and keeps going across a machine
/// change the way that log does: SlotBus::clear() leaves the ring and its
/// enable alone, so entries from before a re-plug or a profile switch are
/// served after it anyway, each with its cycle stamp. Throwing away only this
/// half (it used to follow attach/detach, which the panel's Start also calls)
/// lost up to a whole log with no count in "dropped", after a reply had just
/// promised it as "remaining". POST enable is the clean break: it clears both.
struct AiControlServer::SlotLogBacklog {
    struct Pending {
        std::vector<SlotBus::SlotAccess> entries;
        std::size_t next = 0;           ///< first entry not yet sent
    };
    std::array<Pending, 8> slots{};
};

void AiControlServer::handlePrinterPort(socket_t fd, const Request& req)
{
    if (!ctrl_) { sendJsonError(fd, 503, "no controller"); return; }

    if (req.method == "GET") {
        const std::string q = queryParam(req.query, "slot");
        const long only = q.empty() ? 0 : parseQueryNumber(q);
        if (!q.empty() && !slotInRange(only)) {
            sendJsonError(fd, 400, "slot must be 1-7");
            return;
        }
        std::ostringstream o;
        {
            auto st = ctrl_->lockState();
            SlotBus& bus = st.memory().slotBus();
            if (only) {
                o << "{\"port\":" << printerPortJson(describePrinterPort(bus, static_cast<int>(only))) << "}";
            } else {
                o << "{\"ports\":[";
                bool first = true;
                for (int s = 1; s <= 7; ++s) {
                    const auto state = describePrinterPort(bus, s);
                    if (state.card != "ssc" && state.card != "grappler" &&
                        state.card != "grappler1" && state.card != "pic")
                        continue;
                    if (!first) o << ",";
                    first = false;
                    o << printerPortJson(state);
                }
                o << "]}";
            }
        }
        sendJsonOk(fd, o.str());
        return;
    }
    if (req.method != "POST") { sendJsonError(fd, 405, "GET or POST", "GET, POST"); return; }

    long slot = 0;
    if (!jsonGetInt(req.body, "slot", slot) || !slotInRange(slot)) {
        sendJsonError(fd, 400, "slot must be 1-7");
        return;
    }
    const std::string set = jsonGetString(req.body, "set");
    std::string error;
    std::string json;
    {
        auto st = ctrl_->lockState();
        SlotBus& bus = st.memory().slotBus();
        if (!applyPrinterPortOptions(bus, static_cast<int>(slot), set, error)) {
            // fall through to the error reply below, outside the lock
        } else {
            ctrl_->noteChangedByHand();   // guest-readable switches and lines
            json = printerPortJson(describePrinterPort(bus, static_cast<int>(slot)));
        }
    }
    if (json.empty()) { sendJsonError(fd, 400, error); return; }
    sendJsonOk(fd, "{\"port\":" + json + "}");
}

void AiControlServer::handleSlotLog(socket_t fd, const Request& req)
{
    if (!ctrl_) { sendJsonError(fd, 503, "no controller"); return; }

    if (req.method == "POST") {
        long slot = 0, enable = 0, capacity = 65536;
        if (!jsonGetInt(req.body, "slot", slot) || !slotInRange(slot)) {
            sendJsonError(fd, 400, "slot must be 1-7");
            return;
        }
        if (!jsonGetInt(req.body, "enable", enable) ||
            !jsonOptionalIntOk(req.body, "capacity", capacity) ||
            capacity < 1 || capacity > (1L << 22)) {
            sendJsonError(fd, 400, "enable must be 0/1, capacity 1-4194304");
            return;
        }
        {
            auto st = ctrl_->lockState();
            SlotBus& bus = st.memory().slotBus();
            if (enable)
                bus.enableAccessLog(static_cast<int>(slot),
                                    static_cast<std::size_t>(capacity));
            else
                bus.disableAccessLog(static_cast<int>(slot));
        }
        // A restarted log starts empty (enableAccessLog clears it): so does
        // what an earlier drain had not handed out yet. Stopping it keeps
        // both, so the tail can still be read — and the backlog's memory goes
        // with its last page (below).
        if (enable && slotLog_) slotLog_->slots[static_cast<std::size_t>(slot)] = {};
        sendJsonOk(fd, std::string("{\"slot\":") + std::to_string(slot) +
                       ",\"enabled\":" + (enable ? "true" : "false") + "}");
        return;
    }
    if (req.method != "GET") { sendJsonError(fd, 405, "GET or POST", "GET, POST"); return; }

    const long slot = parseQueryNumber(queryParam(req.query, "slot"));
    if (!slotInRange(slot)) { sendJsonError(fd, 400, "slot must be 1-7"); return; }
    const std::string maxText = queryParam(req.query, "max");
    const long max = maxText.empty() ? kSlotLogPageDefault : parseQueryNumber(maxText);
    if (max < 1 || max > kSlotLogPageMax) {
        sendJsonError(fd, 400, "max must be 1-" + std::to_string(kSlotLogPageMax));
        return;
    }
    if (!slotLog_) slotLog_ = std::make_shared<SlotLogBacklog>();
    SlotLogBacklog::Pending& pending = slotLog_->slots[static_cast<std::size_t>(slot)];
    bool enabled = false;
    std::uint64_t dropped = 0;
    {
        auto st = ctrl_->lockState();
        SlotBus& bus = st.memory().slotBus();
        enabled = bus.accessLogEnabled(static_cast<int>(slot));
        // The bus is drained only once the previous drain has been handed
        // out whole: the backlog never exceeds one log's capacity, entries
        // keep their order, and what accrues meanwhile waits in the bus's
        // own ring (whose overflow `dropped` counts, as before).
        if (pending.next >= pending.entries.size()) {
            pending.entries = bus.takeAccessLog(static_cast<int>(slot));
            pending.next = 0;
        }
        dropped = bus.accessLogDropped(static_cast<int>(slot));
    }
    const std::size_t first = pending.next;
    const std::size_t count = std::min(pending.entries.size() - first, static_cast<std::size_t>(max));
    pending.next += count;
    const std::size_t remaining = pending.entries.size() - pending.next;
    std::size_t writes = 0;
    for (std::size_t i = first; i < first + count; ++i) writes += pending.entries[i].write ? 1 : 0;
    // Built once, in the reply's final shape — sendJsonOk would copy it again
    // to add "ok", and an ostringstream once more on str().
    std::string out;
    out.reserve(160 + count * 72);
    out += "{\"ok\":true,\"slot\":" + std::to_string(slot) +
           ",\"enabled\":" + (enabled ? "true" : "false") +
           ",\"dropped\":" + std::to_string(dropped) +
           ",\"writes\":" + std::to_string(writes) +
           ",\"returned\":" + std::to_string(count) +
           ",\"remaining\":" + std::to_string(remaining) +
           ",\"more\":" + (remaining ? "true" : "false") + ",\"entries\":[";
    char buf[96];
    for (std::size_t i = first; i < first + count; ++i) {
        const auto& e = pending.entries[i];
        const int n = std::snprintf(buf, sizeof(buf),
                      "%s{\"cycle\":%llu,\"addr\":\"$%04X\",\"value\":\"$%02X\",\"op\":\"%c\"}",
                      i != first ? "," : "", static_cast<unsigned long long>(e.cycle),
                      e.addr, e.value, e.write ? 'w' : 'r');
        if (n > 0) out.append(buf, static_cast<std::size_t>(n));
    }
    out += "]}";
    if (!remaining) { pending.entries.clear(); pending.entries.shrink_to_fit(); pending.next = 0; }
    sendResponse(fd, 200, "application/json", out);
}

void AiControlServer::handlePrinterSpool(socket_t fd, const Request& req)
{
    if (!ctrl_) { sendJsonError(fd, 503, "no controller"); return; }
    if (req.method != "GET") { sendJsonError(fd, 405, "GET only", "GET"); return; }
    const long slot = parseQueryNumber(queryParam(req.query, "slot"));
    if (!slotInRange(slot)) { sendJsonError(fd, 400, "slot must be 1-7"); return; }
    const std::string fromText = queryParam(req.query, "from");
    const long from = fromText.empty() ? 0 : parseQueryNumber(fromText);
    if (from < 0) { sendJsonError(fd, 400, "from must be a byte offset"); return; }

    std::vector<uint8_t> bytes;
    std::size_t next = 0;
    std::string card;
    {
        auto st = ctrl_->lockState();
        SlotPeripheral* p = st.memory().slotBus().peripheral(static_cast<int>(slot));
        const auto f = static_cast<std::size_t>(from);
        if (auto* ssc = dynamic_cast<SuperSerialCard*>(p)) {
            card = "ssc";
            next = ssc->drainPrinterSpoolFrom(f, bytes);
        } else if (auto* g = dynamic_cast<GrapplerCard*>(p)) {
            card = "grappler";
            next = g->drainSpoolFrom(f, bytes);
        } else if (auto* pc = dynamic_cast<PrinterCard*>(p)) {
            card = "printer";
            next = pc->drainSpoolFrom(f, bytes);
        } else if (auto* cp = p ? p->centronicsPrinter() : nullptr) {
            card = "parallel";
            next = cp->drainSpoolFrom(f, bytes);
        } else if (p && p->drainPrinterSpool(f, bytes, next)) {
            // The FujiNet printer unit (it used to be a 404) or the CCS 7710,
            // which this answered "fujinet" for until 2026-12-08.
            card = p->printerSpoolCard();
        }
    }
    if (card.empty()) {
        sendJsonError(fd, 404, "slot holds no printer-capable card");
        return;
    }
    sendJsonOk(fd, "{\"slot\":" + std::to_string(slot) + ",\"card\":\"" + card +
                   "\",\"next\":" + std::to_string(next) +
                   ",\"bytes\":\"" + bytesToHex(bytes.data(), bytes.size()) + "\"}");
}

}  // namespace pom2
