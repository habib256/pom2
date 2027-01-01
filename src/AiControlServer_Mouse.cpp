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

// AI control server — POST /mouse: host pointer movement and buttons for
// the mouse card of a slot.

#include "AiControlJson.h"
#include "AiControlServer.h"
#include "Pom2Build.h"

#if POM2_HAS_SOCKETS

#include "EmulationController.h"
#include "IIcMouse.h"
#include "Memory.h"
#include "MouseCard.h"
#include "MouseCardAppleWin.h"
#include "SlotBus.h"

#include <algorithm>
#include <sstream>
#include <string>

namespace pom2 {

using namespace aijson;

void AiControlServer::handleMouse(socket_t fd, const Request& req)
{
    if (req.method != "POST") { sendJsonError(fd, 405, "POST only", "POST"); return; }
    if (!ctrl_)               { sendJsonError(fd, 503, "no controller"); return; }

    // All keys optional. Absolute "x"/"y" win over relative "dx"/"dy".
    long dx = 0, dy = 0, ax = 0, ay = 0, btn = 0, rst = 0;
    // Present-but-malformed is a 400, not a silently ignored key.
    for (const char* key : {"dx", "dy", "x", "y", "btn", "reset"}) {
        long ignored = 0;
        if (!jsonOptionalIntOk(req.body, key, ignored)) {
            sendJsonError(fd, 400, std::string(key) + " must be an integer");
            return;
        }
    }
    const bool haveDx  = jsonGetInt(req.body, "dx",    dx);
    const bool haveDy  = jsonGetInt(req.body, "dy",    dy);
    const bool haveAx  = jsonGetInt(req.body, "x",     ax);
    const bool haveAy  = jsonGetInt(req.body, "y",     ay);
    const bool haveBtn = jsonGetInt(req.body, "btn",   btn);
    // `reset` is still accepted; there is no private counter left to clear.
    (void)jsonOptionalIntOk(req.body, "reset", rst);
    (void)rst;

    // ±127 per call: the MCU's 8-bit signed wrap window, as
    // MainWindow::onMouseMove. Larger deltas must be split across requests,
    // so the live CPU drains the quadrature between calls.
    auto clamp127 = [](long v) -> int {
        if (v >  127) return  127;
        if (v < -127) return -127;
        return static_cast<int>(v);
    };

    int slot = -1;
    uint8_t outX = 0, outY = 0;
    bool outBtn = false;
    bool noCard = false;
    {
        auto st = ctrl_->lockState();
        SlotBus& bus = st.memory().slotBus();
        // Native //c IOU plus the two expansion-card implementations.
        // The IOU uses slot 4 only as its scheduler owner; the //c+ ROM
        // exposes its API and screen holes as firmware port 7.
        IIcMouse* mouseIic = dynamic_cast<IIcMouse*>(bus.peripheral(4));
        MouseCard*         mouseLle = nullptr;
        MouseCardAppleWin* mouseHle = nullptr;
        for (int s = 1; s <= 7 && !mouseLle && !mouseHle && !mouseIic; ++s) {
            SlotPeripheral* p = bus.peripheral(s);
            if (!p) continue;
            mouseLle = dynamic_cast<MouseCard*>(p);
            if (!mouseLle && p->name() == MouseCardAppleWin::kCardName)
                mouseHle = static_cast<MouseCardAppleWin*>(p);
        }
        // Noted here, answered once the lock is gone: the reply is a socket
        // write with a 4 s send timeout, and the CPU worker and the UI
        // thread's next frame would both wait behind it.
        noCard = (!mouseLle && !mouseHle && !mouseIic);
        if (!noCard) {
            slot = mouseIic ? mouseIic->getSlot() : mouseLle ? mouseLle->getSlot() : mouseHle->getSlot();

            // The GUI and API share the controller's live position. During
            // recording the card can still be waiting for the previous move.
            const auto pointer = ctrl_->lastHostMouseLocked();
            uint8_t x = pointer.x;
            uint8_t y = pointer.y;
            if (haveAx)      x = static_cast<uint8_t>(ax & 0xFF);
            else if (haveDx) x = static_cast<uint8_t>(x + clamp127(dx));
            if (haveAy)      y = static_cast<uint8_t>(ay & 0xFF);
            else if (haveDy) y = static_cast<uint8_t>(y + clamp127(dy));
            // The button from the LIVE state too: a private copy would release
            // a button held in the GUI, or press a stale one.
            bool button = pointer.button;
            if (haveBtn)     button = (btn != 0);

            if (haveAx || haveDx || haveAy || haveDy || haveBtn) {
                // Through the controller: a recording of host input keeps it.
                (void)ctrl_->routeHostMouseLocked(x, y, button);
            }
            outX = x; outY = y; outBtn = button;
        }
    }

    if (noCard) { sendJsonError(fd, 503, "no Mouse Card plugged"); return; }

    std::ostringstream oss;
    oss << "{\"x\":"   << +outX
        << ",\"y\":"   << +outY
        << ",\"btn\":" << (outBtn ? 1 : 0)
        << ",\"slot\":" << slot << "}";
    sendJsonOk(fd, oss.str());
}

}  // namespace pom2

#endif // POM2_HAS_SOCKETS
