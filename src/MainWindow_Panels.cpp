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

// MainWindow_Panels — the panel registry's one binding table, and the four
// views derived from it.
//
// Before this file, a panel existed in six places at once: 32 lines to load
// its visibility, 32 to save it, 38 to offer it in the command palette, 38
// more to dispatch that command, 37 menu rows, and a 28-assignment block that
// hid "every" panel on the browser build. Nothing checked any of them against
// the others, and they had already drifted — seven panels the palette could
// open had no settings key at all, so they never came back after a restart.
//
// Now there is `PanelCatalog.h` (what a panel is), `registerPanels()` below
// (which `bool` it lives in, and what makes it available), and four short
// functions that DERIVE the menus, the palette, the palette's dispatch and the
// settings round-trip from those. Adding a panel is a catalog row plus a bind
// line; forgetting the bind is caught at startup by `undrawn()`.
//
// It lives outside MainWindow.cpp for the reason the file-size ratchet exists:
// the god-object does not get to grow by 250 lines of table.

#include "Pom2DiskInspector.h"
#include "AudioCoordinator.h"
#include "IconsFontAwesome6.h"
#include "DevicePanelCoordinator.h"
#include "MainWindow.h"
#include "PrinterCoordinator.h"
#include "hgrpaint/HgrPaintEditor.h"   // noteWindowHidden while closed
#include "textpaint/TextEditor.h"

#include "EchoPlusCard.h"
#include "FujiNetCard.h"
#include "Logger.h"
#include "romstatus/RomStatus_ImGui.h"
#include "SystemProfile.h"
#include "PhasorCard.h"
#include "PrinterCard.h"
#include "ProDOSHardDiskCard.h"
#include "Settings.h"
#include "debugger/Debugger_ImGui.h"
#include "diskcommander/DiskCommander_ImGui.h"
#include "screeninspector/ScreenInspector_ImGui.h"
#include "Pom2ScreenInspector.h"
#include "memoryheatmap/MemoryHeatmap_ImGui.h"
#include "DebugCoordinator.h"
#include "memoryviewer/MemoryViewer_ImGui.h"
#include "SmartPortCard.h"
#include "SuperSerialCard.h"
#include "UthernetCard.h"
#include "UthernetIICard.h"
#include "imgui.h"

#include <cstring>
#include <string>

namespace {

/// "(slot N)" for a plugged card, "(no card plugged)" for an empty bay. The
/// menus used to spell this out per panel, five times over, each slightly
/// differently.
template <typename Card>
std::string slotSuffix(Card* card)
{
    return card ? " (slot " + std::to_string(card->getSlot()) + ")"
                : std::string(" (no card plugged)");
}

}  // namespace

// ── The binding table ────────────────────────────────────────────────────

void MainWindow::registerPanels()
{
    using P  = pom2::PanelId;
    using RT = pom2::PanelRegistry::Runtime;

    // Most panels need nothing here at all: their title is fixed, they are
    // always available, and their draw call is attached below. Only the ones
    // sitting behind a card have anything to say, and what they say is the
    // same two things — "is it plugged" and "which slot does the label name".
    // The 3.5" panel is the //c Plus's Sony drives and nothing else, so its
    // catalog title says so and nothing is bound for it. The HDV row names the
    // slot of the card it shows (the window keeps its own title).
    panels_.bind(P::Hdv, RT{ [this] { return "HDV" + slotSuffix(primaryHdvCard()); } });
    // Le Chat Mauve: whichever slot the card is in (the //c's adapter sits
    // on slot 7), or none.
    panels_.bind(P::ChatMauve, RT{ [this] {
        const int slot = devicePanelCoordinator_->captureInventory().chatMauveSlot;
        return slot >= 0 ? "Le Chat Mauve (slot " + std::to_string(slot) + ")"
                         : std::string("Le Chat Mauve (no card plugged)");
    } });
    panels_.bind(P::SmartPort, RT{
        [this] { return "SmartPort Configuration" + slotSuffix(primarySmartPortCard()); },
        [this] { return primarySmartPortCard() != nullptr; } });
    panels_.bind(P::FujiNet, RT{
        [this] {
            const auto inv = devicePanelCoordinator_->captureInventory();
            return inv.fujiNetPlugged()
                       ? "FujiNet (slot " + std::to_string(inv.fujiNetSlot) + ")"
                       : std::string("FujiNet");
        },
        [this] {
            return devicePanelCoordinator_->captureInventory().fujiNetPlugged();
        } });
    panels_.bind(P::Phasor, RT{
        [this] {
            const auto slots = audioCoordinator_->captureInventory().phasorSlots;
            return slots.empty()
                ? std::string("Phasor")
                : "Phasor (slot " + std::to_string(slots.back()) + ")";
        },
        [this] {
            return !audioCoordinator_->captureInventory().phasorSlots.empty();
        } });
    panels_.bind(P::EchoPlus, RT{
        [this] {
            const auto slots = audioCoordinator_->captureInventory().echoPlusSlots;
            return slots.empty()
                ? std::string("Echo+")
                : "Echo+ (slot " + std::to_string(slots.back()) + ")";
        },
        [this] {
            return !audioCoordinator_->captureInventory().echoPlusSlots.empty();
        } });
    // Availability and label both come from the coordinator's snapshot: there
    // is no PrinterCard alias to test the address of any more.
    panels_.bind(P::Printer, RT{
        [this] {
            const int slot =
                printerCoordinator_->captureHost(*controller).printerCardSlot;
            return slot >= 0 ? "Parallel printer (slot " + std::to_string(slot) + ")"
                             : std::string("Parallel printer");
        },
        [this] {
            return printerCoordinator_->captureHost(*controller)
                       .printerCardSlot >= 0;
        } });

    // Super Serial is the one card a profile can carry TWICE (the //c's
    // printer and modem ports), so its label lists every slot it occupies.
    panels_.bind(P::Ssc, RT{
        [this] {
            // Hoisted: each call walks the bus.
            const auto ports = serialCards();
            if (ports.empty()) return std::string("Super Serial (no card plugged)");
            if (ports.size() == 1)
                return "Super Serial (slot " +
                       std::to_string(ports[0]->getSlot()) + ")";
            std::string lbl = "Super Serial (slots";
            for (size_t i = 0; i < ports.size(); ++i) {
                lbl += (i == 0) ? " " : ", ";
                lbl += std::to_string(ports[i]->getSlot());
            }
            return lbl + ")";
        },
        [this] { return !serialCards().empty(); } });

    // The VidHD's Control Panel: only while a VidHD is plugged (it has no
    // slot of its own to name — any slot 1-7 of a //e).
    panels_.bind(P::VidHD, RT{
        [this] { return std::string("VidHD Control Panel") + (vidhdPlugged() ? "" : " (no VidHD plugged)"); },
        [this] { return vidhdPlugged(); } });

    // One entry covers both NICs; the panel tabs between whichever are in.
    panels_.bind(P::Ethernet, RT{
        [this] {
            const auto inv = devicePanelCoordinator_->captureInventory();
            const bool u1 = inv.uthernetSlot >= 0;
            const bool u2 = inv.uthernetIISlot >= 0;
            if (u1 && u2)
                return "Ethernet (I slot " +
                       std::to_string(inv.uthernetSlot) + ", II slot " +
                       std::to_string(inv.uthernetIISlot) + ")";
            if (u2)
                return "Ethernet (Uthernet II slot " +
                       std::to_string(inv.uthernetIISlot) + ")";
            if (u1)
                return "Ethernet (Uthernet I slot " +
                       std::to_string(inv.uthernetSlot) + ")";
            return std::string("Ethernet");
        },
        [this] {
            return devicePanelCoordinator_->captureInventory().ethernetPlugged();
        } });

    // Memory Viewers 2-8 are the same window, more of them: offered by
    // Tools > New Memory Viewer (DebugCoordinator), not as eight menu rows.
    // Their catalog rows still persist, dock and travel with a layout.
    for (int i = 1; i < pom2::memview::kViewerCount; ++i)
        panels_.hideFromUi(pom2::memoryViewerPanel(i));
    debugCoordinator_->bindViewerFlags(
        [this](int i) -> bool& { return show(pom2::memoryViewerPanel(i)); });

#ifdef __EMSCRIPTEN__
    // AiControlServer::start() cannot open a listening socket in the browser
    // sandbox, so the panel is absent rather than greyed: a greyed row says
    // "plug something in", and there is nothing to plug in.
    panels_.hideFromUi(P::AiControl);
    // No host serial port in a browser, and no worker threads: neither the
    // real Apple II's server nor the emulated machine's can run there.
    panels_.hideFromUi(P::AdtProServer);
#endif

    registerPanelDraws();

    // A catalog row nobody draws is a menu entry that opens nothing — silent
    // in every other way, so it is worth a line in the log at startup.
    for (const std::string& id : panels_.undrawn())
        pom2::log().error("UI", "panel declared but nothing draws it: " + id);
}

// ── What each panel draws ────────────────────────────────────────────────
//
// The registry calls these only while the panel is visible, which is why the
// bodies below can be bare calls: the `if (!showXxx) return;` that used to
// open each render function is now the loop's business, in one place.

void MainWindow::registerPanelDraws()
{
    using P = pom2::PanelId;
    auto draw = [this](P id, std::function<void()> fn, bool always = false) {
        panels_.setDraw(id, std::move(fn), always);
    };

    draw(P::DiskLibrary,  [this] { renderDiskLibraryWindow(); });
    draw(P::SlotConfig,   [this] { renderSlotConfigPanel(); });
    draw(P::Media,        [this] { renderMediaPanel(); });
    draw(P::Drives,       [this] { renderDriveRackWindow(); });
    draw(P::FloppyEmu,    [this] { renderFloppyEmuWindow(); });
    draw(P::Cassette,     [this] { renderCassetteDeckWindow(panelDelta_); });
    draw(P::DiskII,       [this] { renderDiskPanelWindow(); });
    draw(P::Disk35,       [this] { renderDisk35PanelWindow(); });
    draw(P::Hdv,          [this] { renderHdvPanelWindow(); });
    draw(P::SmartPort,    [this] { renderSmartPortPanelWindow(); });
    draw(P::FujiNet,      [this] { renderFujiNetPanelWindow(); });
    draw(P::Mockingboard, [this] { renderMockingboardPanelWindow(); });
    draw(P::Phasor,       [this] { renderPhasorPanelWindow(); });
    draw(P::EchoPlus,     [this] { renderEchoPlusPanelWindow(); });
    draw(P::Mixer,        [this] { renderAudioMixerWindow(); });
    draw(P::Ssc,          [this] { renderSscPanelWindow(); });
    draw(P::Ethernet,     [this] { renderEthernetPanelWindow(); });
    draw(P::Printer,      [this] { renderPrinterPanelWindow(); });
    draw(P::ImageWriter,  [this] { renderImageWriterWindow(); });
    draw(P::ChatMauve,    [this] { renderChatMauvePanelWindow(); });
    draw(P::VidHD,        [this] { renderVidHdPanel(); });
    draw(P::Joystick,     [this] { renderJoystickPanelWindow(); });
    // The first panel drawn even while closed (ten more below): it has to release the
    // Open-Apple / Solid-Apple latches on the frame it is shut, or the guest
    // sees a key held forever. It keeps its own guard and acts on that edge.
    draw(P::Keyboard, [this] { renderKeyboardPanel(); }, /*always=*/true);
    draw(P::Rewind,       [this] { renderRewindWindow(panelDelta_); });
    draw(P::Mouse,        [this] { renderMouseInspectorWindow(); });
    draw(P::NoSlotClock,  [this] { renderNoSlotClockPanelWindow(); });
    draw(P::Crt,          [this] { renderNtscSettingsWindow(); });
    // Always drawn: it opens itself when a card with a monitor is plugged.
    draw(P::CardMonitor,  [this] { renderCardMonitorPanel(); }, /*always=*/true);
    draw(P::Voxel,        [] { /* drawn inside renderScreenWindow */ });
    draw(P::VoxelSettings,[this] { renderVoxelSettingsWindow(); });
    // Always drawn: it draws all eight Memory Viewers, open ones only, with
    // one lock between them (DebugCoordinator); the other seven rows draw
    // nothing of their own.
    draw(P::MemViewer,    [this] { renderMemoryViewerWindow(); }, /*always=*/true);
    for (int i = 1; i < pom2::memview::kViewerCount; ++i)
        draw(pom2::memoryViewerPanel(i), [] { /* drawn with Memory viewer 1 */ });
    // Always drawn: "Show $xxxx in the listing" from another window opens it.
    draw(P::Debugger,     [this] { debuggerPanel->render(*controller,
                                                         &show(P::Debugger));
                                   // Its "Save state here" (QuickSlots.h).
                                   if (debuggerPanel->takeSaveStateRequest())
                                       runQuickSlot(pom2::QuickSlots::Action::SaveNew, 0);
                                   // "Show $xxxx in the Memory Viewer" from its menus.
                                   uint16_t at = 0;
                                   if (debuggerPanel->takeMemoryViewerRequest(at))
                                       debugCoordinator_->showInMemoryViewer(at); }, /*always=*/true);
    draw(P::ScreenInspector, [this] {
        pom2::Pom2ScreenInspector frame(*controller, *display);
        screenInspector_->render(frame, &show(P::ScreenInspector),
                                 [this] { saveScreenshot(); },
                                 [this] { syncCrtMonitor(); uploadScreenTexture(); },
                                 [this](uint16_t addr) {
                                     debuggerPanel->applyAddressAction(
                                         *controller, pom2::DebugAddressAction::ShowInListing, addr); }); });
    // Always drawn: "Watch $xxxx" in a right-click menu opens it.
    draw(P::Watch, [this] { debuggerPanel->renderWatch(*controller, &show(P::Watch)); },
         /*always=*/true);
    draw(P::MemBar,       [this] { renderMemoryBarWindow(); });
    // Always drawn: the frame it is closed detaches the recording, so a
    // closed heatmap costs the emulator nothing.
    draw(P::MemHeatmap, [this] {
        memHeatmap_->render(
            *controller, &show(P::MemHeatmap),
            [this](uint16_t addr, pom2::DebugBank bank) { return debuggerPanel->symbolLabel(addr, bank); },
            [this](std::string_view text, pom2::DebugAddress& out) {
                return debuggerPanel->resolveLocation(text, out); });
        // What the map asks of other windows, with its lock released.
        using R = pom2::MemoryHeatmap_ImGui::Request;
        R request;
        if (!memHeatmap_->takeRequest(request)) return;
        switch (request.kind) {
            case R::Kind::Listing:
                debuggerPanel->showAddressInListing(request.at.addr, request.at.bank);
                break;
            case R::Kind::MemoryViewer:
                debugCoordinator_->showInMemoryViewer(request.at.addr, request.at.bank);
                break;
            case R::Kind::Watch:
                debuggerPanel->applyAddressAction(*controller, pom2::DebugAddressAction::Watch,
                                                  request.at.addr, "Memory Heatmap", request.at.bank);
                break;
            case R::Kind::WatchWord:
                debuggerPanel->applyAddressAction(*controller, pom2::DebugAddressAction::WatchWord,
                                                  request.at.addr, "Memory Heatmap", request.at.bank);
                break;
            case R::Kind::None:
                break;
        }
    }, /*always=*/true);
    draw(P::MemBarH,      [this] { renderMemoryBarHorizontalWindow(); });
    draw(P::MemGrid,      [this] { renderMemoryGridWindow(); });
    // Always drawn, the two editors: closed from a menu or the palette, their
    // "Keep this page on screen" lets go on that frame (noteWindowHidden,
    // idempotent: one test of `hold.armed` a frame while closed), and the
    // Text editor sees its open flag fall (noteWindowOpen(false), inside
    // renderTextEditorWindow). Not drawn while closed, they let go only when
    // they opened again (bug hunt 2026-12-22, round 3).
    draw(P::HgrPaint,     [this] {
        if (!show(P::HgrPaint)) { hgrPaintEditor->noteWindowHidden(); return; }
        renderHgrPaintWindow();
    }, /*always=*/true);
    draw(P::TextEditor,   [this] {
        if (!show(P::TextEditor) && textEditor_) textEditor_->noteWindowHidden();
        renderTextEditorWindow();   // returns at once when closed
    }, /*always=*/true);
    // Always drawn: the frame it is closed stops the block maps it observes
    // (DiskInspector_ImGui.cpp, DiskInspectorWindow::render).
    draw(P::DiskInspector, [this] {
        diskInspector_.render(pom2::diskInspectorHost(*controller), show(P::DiskInspector),
            [this](const std::string& path) { diskCommander_->open(path); });
    },
         /*always=*/true);
    draw(P::PageMonitor,  [this] { renderPageMonitorWindow(); });
    draw(P::HgrSprite,    [this] { renderHgrSpriteWindow(); });
    // Always drawn: the frame it is closed drops the keyboard grab and pauses
    // the tune (MainWindow_AyKeys.cpp).
    draw(P::AyKeys,       [this] { renderAyKeysWindow(); }, /*always=*/true);
    draw(P::AdtProServer, [this] { renderAdtProServerWindow(); }, /*always=*/true);
    draw(P::AiControl,    [this] { renderAiControlPanelWindow(); });
    draw(P::Welcome,      [this] { renderWelcomePanelWindow(); });
    // ROM Status builds its panel object on first use — it holds a scan of
    // every ROM path, which a session that never opens it should not pay for.
    draw(P::RomStatus, [this] {
        ensureRomStatusPanel().render(
            &show(P::RomStatus),
            std::string(pom2::profileConfig(activeProfile).displayName),
            settings->getString("mechanical_sound_path", ""));
    });
    draw(P::Abstraction,  [this] { renderAbstractionPanel(); });
}

// ── View 1: menu rows ────────────────────────────────────────────────────

namespace {

/// The menu glyph of each panel (Font Awesome 6, merged into the UI font in
/// main.cpp). Menus only — the palette searches titles and stays plain text.
/// Kept beside panelMenuItem rather than in PanelCatalog.h, which is data
/// every test links and has no business pulling the icon font's macros.
const char* panelIcon(pom2::PanelId id)
{
    using P = pom2::PanelId;
    switch (id) {
    case P::DiskLibrary:   return ICON_FA_BOOK_OPEN;
    case P::SlotConfig:    return ICON_FA_MICROCHIP;
    case P::Rewind:        return ICON_FA_CLOCK_ROTATE_LEFT;
    case P::Drives:        return ICON_FA_FLOPPY_DISK;
    case P::Media:         return ICON_FA_LAYER_GROUP;
    case P::DiskInspector:
    case P::DiskII:        return ICON_FA_FLOPPY_DISK;
    case P::Disk35:        return ICON_FA_FLOPPY_DISK;
    case P::Hdv:           return ICON_FA_HARD_DRIVE;
    case P::SmartPort:     return ICON_FA_SITEMAP;
    case P::FloppyEmu:     return ICON_FA_SD_CARD;
    case P::Cassette:      return ICON_FA_TAPE;
    case P::Mixer:         return ICON_FA_SLIDERS;
    case P::Mockingboard:  return ICON_FA_MUSIC;
    case P::Phasor:        return ICON_FA_MUSIC;
    case P::EchoPlus:      return ICON_FA_MICROPHONE;
    case P::Keyboard:      return ICON_FA_KEYBOARD;
    case P::Joystick:      return ICON_FA_GAMEPAD;
    case P::Mouse:         return ICON_FA_COMPUTER_MOUSE;
    case P::Printer:       return ICON_FA_PRINT;
    case P::CardMonitor:   return ICON_FA_TV;
    case P::ImageWriter:   return ICON_FA_IMAGES;
    case P::Ssc:           return ICON_FA_PLUG;
    case P::Ethernet:      return ICON_FA_ETHERNET;
    case P::FujiNet:       return ICON_FA_WIFI;
    case P::ChatMauve:     return ICON_FA_PALETTE;
    case P::VidHD:         return ICON_FA_TV;
    case P::NoSlotClock:   return ICON_FA_CLOCK;
    case P::Crt:           return ICON_FA_TV;
    case P::Voxel:         return ICON_FA_CUBES;
    case P::VoxelSettings: return ICON_FA_CUBE;
    case P::MemViewer:     return ICON_FA_MEMORY;
    case P::MemViewer2: case P::MemViewer3: case P::MemViewer4: case P::MemViewer5:
    case P::MemViewer6: case P::MemViewer7: case P::MemViewer8:
                           return ICON_FA_MEMORY;
    case P::Debugger:      return ICON_FA_BUG;
    case P::ScreenInspector: return ICON_FA_CROSSHAIRS;
    case P::Watch:         return ICON_FA_EYE;
    case P::MemBar:        return ICON_FA_CHART_SIMPLE;
    case P::MemBarH:       return ICON_FA_CHART_BAR;
    case P::MemGrid:       return ICON_FA_TABLE_CELLS;
    case P::MemHeatmap:    return ICON_FA_FIRE;
    case P::HgrPaint:      return ICON_FA_PAINTBRUSH;
    case P::TextEditor:    return ICON_FA_FONT;
    case P::PageMonitor:   return ICON_FA_CLONE;
    case P::HgrSprite:     return ICON_FA_PEN_RULER;
    case P::AyKeys:        return ICON_FA_MUSIC;
    case P::AdtProServer:  return ICON_FA_PLUG;
    case P::AiControl:     return ICON_FA_ROBOT;
    case P::Welcome:       return ICON_FA_CIRCLE_QUESTION;
    case P::RomStatus:     return ICON_FA_MICROCHIP;
    case P::Abstraction:   return ICON_FA_DIAGRAM_PROJECT;
    case P::Count:         break;
    }
    return "";
}

}  // namespace

void MainWindow::panelMenuItem(pom2::PanelId id, const char* menuLabel)
{
    if (panels_.hidden(id)) return;
    const pom2::PanelInfo& info = pom2::panelInfo(id);
    const bool enabled = panels_.available(id);
    // The icon prefix leaves the ImGui ID stable per panel (it is part of a
    // label that was already unique), and a missing glyph font shows '?'.
    const std::string label = std::string(panelIcon(id)) + "  " + (menuLabel ? menuLabel : panels_.title(id));

    if (!enabled) ImGui::BeginDisabled();
    ImGui::MenuItem(label.c_str(), info.shortcut, &panels_.visible(id));
    if (!enabled) ImGui::EndDisabled();
    // AllowWhenDisabled so an unplugged card still explains what it would do
    // — the tooltip is how the user learns the panel exists before owning it.
    if (info.tip && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", info.tip);
}

void MainWindow::panelMenuGroup(pom2::PanelGroup group)
{
    for (const pom2::PanelInfo& p : pom2::kPanelCatalog)
        if (p.group == group) panelMenuItem(p.id);
}

// ── The command palette and its dispatch ─────────────────────────────────

void MainWindow::forEachPanelCommand(
    const std::function<void(const char*, const std::string&, const char*, bool,
                             bool)>& add) const
{
    for (const pom2::PanelInfo& p : pom2::kPanelCatalog) {
        if (panels_.hidden(p.id)) continue;
        add(p.command, panels_.title(p.id), p.shortcut ? p.shortcut : "",
            panels_.available(p.id), panels_.visible(p.id));
    }
}

bool MainWindow::runPanelCommand(const std::string& id)
{
    for (const pom2::PanelInfo& p : pom2::kPanelCatalog) {
        if (id != p.command) continue;
        bool& v = panels_.visible(p.id);
        v = !v;
        return true;
    }
    return false;
}

// ── The settings round-trip ──────────────────────────────────────────────

void MainWindow::loadPanelVisibility()
{
    if (!settings) return;
    // Migrate once, before saving visibility creates show_debugger even
    // on a fresh install. Otherwise compact menus last only one launch.
    if (!settings->has("advanced_tools"))
        settings->setBool("advanced_tools", settings->has("show_debugger"));
    panels_.forEachPersisted([this](const char* key, bool& flag) {
        flag = settings->getBool(key, flag);
    });
    // What two debugging panels keep besides being open: the Watch list and
    // the colour of the Screen Inspector's beam marker.
    debuggerPanel->setWatchListText(settings->getString("debugger_watch_list", ""));
    debuggerPanel->setColourProfile(settings->getInt("debugger_colour_profile", 0));
    debuggerPanel->setHeaderDetailed(settings->getBool("debugger_header_detailed", false));
    // Break on BRK lives in the Debugger itself (the CPU hook decides it), so
    // it is set there, under the lock, with the hook re-synced.
    debuggerPanel->setBreakOnBrk(*controller, settings->getBool("debugger_break_on_brk", false));
    // The Memory Heatmap's choices (mode, fade, banks, orientation...).
    memHeatmap_->setOptionsText(settings->getString("memory_heatmap_options", ""));
    // Each Memory Viewer's place, bank, view and width (MemoryViewerPolicy.h).
    debugCoordinator_->setSettingsText(settings->getString("memory_viewer_state", ""));
    screenInspector_->setBeamColour(static_cast<uint32_t>(
        settings->getInt("screen_inspector_beam_colour",
                         static_cast<int>(screenInspector_->beamColour()))));
    screenInspector_->setBurstStrip(settings->getBool("screen_inspector_burst_strip", false));
}

void MainWindow::savePanelVisibility()
{
    if (!settings) return;
    panels_.forEachPersisted([this](const char* key, bool& flag) {
        // Hidden only because this machine has no slots: still the user's
        // open panel. Saved closed, a quit on a //c kept Slot Configuration
        // shut on the next //e (applyProfile hides it again on a //c).
        const bool hiddenByProfile = slotConfigHiddenByProfile_ &&
            std::strcmp(key, "show_slot_config") == 0;
        settings->setBool(key, flag || hiddenByProfile);
    });
    settings->setString("debugger_watch_list", debuggerPanel->watchListText());
    settings->setInt("debugger_colour_profile", debuggerPanel->colourProfile());
    settings->setBool("debugger_header_detailed", debuggerPanel->headerDetailed());
    settings->setBool("debugger_break_on_brk", debuggerPanel->breakOnBrk(*controller));
    settings->setString("memory_heatmap_options", memHeatmap_->optionsText());
    settings->setString("memory_viewer_state", debugCoordinator_->settingsText());
    settings->setInt("screen_inspector_beam_colour",
                     static_cast<int>(screenInspector_->beamColour()));
    settings->setBool("screen_inspector_burst_strip", screenInspector_->burstStrip());
}

void MainWindow::hideAllPanels()
{
    panels_.hideAll();
}

// ── The render loop ──────────────────────────────────────────────────────

void MainWindow::renderPanels(float deltaSeconds)
{
    // Two panels want the frame delta and the registry's draw signature does
    // not carry one — a member is cheaper than threading a parameter through
    // 38 closures that ignore it.
    panelDelta_ = deltaSeconds;
    panels_.drawAll();
}
