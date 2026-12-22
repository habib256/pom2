// Headless ImGui frames across real slot changes. The UI must render a copied
// device snapshot after the card that supplied it has been unplugged, while
// coordinator captures and slot changes contend for the same machine lock.

#include "DevicePanelCoordinator.h"
#include "LeChatMauveCard.h"
#include "SystemProfile.h"
#include "EmulationController.h"
#include "Memory.h"
#include "Settings.h"
#include "SlotBus.h"
#include "UthernetCard.h"
#include "UthernetIICard.h"
#include "Uthernet_ImGui.h"

#include "imgui.h"

#include <atomic>
#include <cassert>
#include <cstdio>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <thread>

int main()
{
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(1440, 900);
    io.DeltaTime = 1.0f / 60.0f;
    io.IniFilename = nullptr;
    io.Fonts->AddFontDefault();
    unsigned char* pixels = nullptr;
    int width = 0, height = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    assert(pixels && width > 0 && height > 0);

    EmulationController controller;
    pom2::Settings settings;
    pom2::DevicePanelCoordinator coordinator(controller, settings);
    pom2::Uthernet_ImGui panel;

    // The worker changes slot 3 once for each frame. The UI captures before
    // asking for a change and renders that snapshot after the old card is
    // destroyed; every frame therefore exercises stale-snapshot rendering.
    std::atomic<int> requested{0};
    std::atomic<int> completed{0};
    std::atomic<bool> raceStart{false};
    std::atomic<bool> raceStop{false};
    std::atomic<int> raceSwaps{0};
    std::thread replugger([&] {
        for (int generation = 1; generation <= 80; ++generation) {
            while (requested.load(std::memory_order_acquire) < generation)
                std::this_thread::yield();
            {
                auto state = controller.lockState();
                auto& bus = state.memory().slotBus();
                bus.unplug(3);
                if (generation & 1)
                    bus.plug(3, std::make_unique<pom2::UthernetCard>(3));
                else
                    bus.plug(3, std::make_unique<pom2::UthernetIICard>(3));
            }
            completed.store(generation, std::memory_order_release);
        }
        while (!raceStart.load(std::memory_order_acquire))
            std::this_thread::yield();
        while (!raceStop.load(std::memory_order_acquire)) {
            const int next = raceSwaps.load(std::memory_order_relaxed) + 1;
            {
                auto state = controller.lockState();
                auto& bus = state.memory().slotBus();
                bus.unplug(3);
                if (next & 1)
                    bus.plug(3, std::make_unique<pom2::UthernetCard>(3));
                else
                    bus.plug(3, std::make_unique<pom2::UthernetIICard>(3));
            }
            raceSwaps.store(next, std::memory_order_release);
            std::this_thread::yield();
        }
    });

    bool open = true;
    int u1Frames = 0;
    int u2Frames = 0;
    for (int generation = 1; generation <= 80; ++generation) {
        const auto inventory = coordinator.captureInventory();
        const auto snapshot = coordinator.captureEthernet();
        assert(inventory.ethernetPlugged() ==
               (snapshot.u1Plugged || snapshot.u2Plugged));
        u1Frames += snapshot.u1Plugged;
        u2Frames += snapshot.u2Plugged;

        requested.store(generation, std::memory_order_release);
        while (completed.load(std::memory_order_acquire) < generation)
            std::this_thread::yield();

        ImGui::NewFrame();
        const auto action = panel.render("Ethernet", open, snapshot);
        ImGui::Render();
        coordinator.applyEthernet(action);
        assert(open);
    }
    // Now capture and render while the worker keeps changing the topology.
    // This exercises actual lock contention in addition to the deterministic
    // stale-snapshot case above.
    raceStart.store(true, std::memory_order_release);
    while (raceSwaps.load(std::memory_order_acquire) == 0)
        std::this_thread::yield();
    for (int frame = 0; frame < 40; ++frame) {
        const auto snapshot = coordinator.captureEthernet();
        ImGui::NewFrame();
        const auto action = panel.render("Ethernet", open, snapshot);
        ImGui::Render();
        coordinator.applyEthernet(action);
    }
    raceStop.store(true, std::memory_order_release);
    replugger.join();
    assert(raceSwaps.load(std::memory_order_acquire) > 0);
    assert(u1Frames > 0 && u2Frames > 0);
    ImGui::DestroyContext();
    std::printf("frontend device panel concurrency: 120 frames, U1=%d U2=%d swaps=%d\n",
                u1Frames, u2Frames, raceSwaps.load());

    // ── `chatmauve_variant` follows the LIVE machine, not a persisted key ──
    // On a //c-class machine the Chat Mauve model is hardware (the rear DB-15
    // is the Adaptateur IIc), so the key must not be written there. The guard
    // used to re-parse the PERSISTED `system_profile`, which the restore
    // paths deliberately never write — and `profileFromKey("")` answers a
    // ][+, i.e. "has slots". So on exactly the launches that take a restore
    // (a package carrying only the //c firmware; a saved profile reapplied)
    // the //c guard inverted, the key was written, and a later //e session
    // inherited the //c experiment (hunt #21).
    {
        pom2::Settings s;
        pom2::DevicePanelCoordinator c(controller, s);
        // The coordinator resolves the card from the bus and returns early
        // without one, so the adapter has to be live for the write to be
        // reachable at all.
        {
            auto state = controller.lockState();
            state.memory().slotBus().unplug(3);
            state.memory().slotBus().plug(
                7, std::make_unique<LeChatMauveCard>(7));
        }
        pom2::LeChatMauve_ImGui::FrameResult variant{};
        variant.requestVariant = true;
        variant.variantTo      = LeChatMauveCard::Variant::Feline;

        // No `system_profile` key — the restore-path state — on a live //c.
        assert(!s.has("system_profile"));
        c.setProfileProvider([] { return pom2::SystemProfile::AppleIIcPAL; });
        c.applyChatMauve(variant);
        assert(!s.has("chatmauve_variant"));

        // The same call on a live //e does persist it.
        c.setProfileProvider([] { return pom2::SystemProfile::AppleIIePAL; });
        c.applyChatMauve(variant);
        assert(s.getString("chatmauve_variant", "") ==
               LeChatMauveCard::variantKey(LeChatMauveCard::Variant::Feline));

        // And a persisted key naming a //e cannot talk a live //c into it.
        pom2::Settings mismatched;
        mismatched.setString("system_profile", "iie-pal");
        pom2::DevicePanelCoordinator c2(controller, mismatched);
        c2.setProfileProvider([] { return pom2::SystemProfile::AppleIIc; });
        c2.applyChatMauve(variant);
        assert(!mismatched.has("chatmauve_variant"));
    }
    std::printf("  ok: chatmauve_variant follows the live profile\n");

    // ── The RVB Graph is a slot-7 card (2026-11-29) ──
    // Its registers are $C0F0 / $C70F-$C73F and SYNC + COLOR REF reach slot 7
    // only ([B] its manual, ch. I / V). A panel request for it on a card in
    // another slot is refused and NOT persisted: before, the card switched
    // and `chatmauve_variant=rvb` was saved, to come back on every plug.
    {
        pom2::Settings s;
        pom2::DevicePanelCoordinator c(controller, s);
        c.setProfileProvider([] { return pom2::SystemProfile::AppleIIPlus; });
        LeChatMauveCard* rgb = nullptr;
        {
            auto state = controller.lockState();
            state.memory().slotBus().unplug(7);
            auto card = std::make_unique<LeChatMauveCard>(3);
            rgb = card.get();
            state.memory().slotBus().plug(3, std::move(card));
        }
        pom2::LeChatMauve_ImGui::FrameResult rvb{};
        rvb.requestVariant = true;
        rvb.variantTo      = LeChatMauveCard::Variant::RvbGraph;
        c.applyChatMauve(rvb);
        assert(rgb->variant() == LeChatMauveCard::Variant::Feline &&
               "an RVB Graph is refused on a card in slot 3");
        assert(!s.has("chatmauve_variant") && "and the refusal is not saved");
        // In slot 7 the same request is taken and saved.
        {
            auto state = controller.lockState();
            state.memory().slotBus().unplug(3);
            auto card = std::make_unique<LeChatMauveCard>(7);
            rgb = card.get();
            state.memory().slotBus().plug(7, std::move(card));
        }
        c.applyChatMauve(rvb);
        assert(rgb->variant() == LeChatMauveCard::Variant::RvbGraph);
        assert(s.getString("chatmauve_variant", "") == "rvb");
    }
    std::printf("  ok: the RVB Graph is refused outside slot 7\n");

    // ── A panel change to the card's state is a change by hand ──
    // The latch, the model and the Eve switches are in the CM record and the
    // replay witness: a recording cannot reproduce them, so it ends there
    // (bug hunt 2026-12-17). A setting (invert bit 7) leaves it running.
    {
        pom2::Settings s;
        pom2::DevicePanelCoordinator c(controller, s);
        c.setProfileProvider([] { return pom2::SystemProfile::AppleIIePAL; });
        std::string error, why;
        {
            auto st = controller.lockState();
            const bool began = controller.beginInputRecordingLocked(error);
            assert(began && "a recording starts on the bare controller");
            (void)began;
        }
        pom2::LeChatMauve_ImGui::FrameResult setting{};
        setting.requestInvertBit7 = true;
        setting.invertBit7To      = true;
        c.applyChatMauve(setting);
        assert(controller.inputJournalMode() == EmulationController::InputJournalMode::Recording &&
               "a setting does not end the recording");

        pom2::LeChatMauve_ImGui::FrameResult eve{};
        eve.requestEveSwitch = true;
        eve.eveSwitch        = LeChatMauveCard::ENHRCPREG;
        eve.eveSwitchTo      = true;
        c.applyChatMauve(eve);
        assert(controller.inputJournalMode() == EmulationController::InputJournalMode::Off &&
               controller.inputRecordingEndedWaiting() &&
               "an Eve switch from the panel ends the recording");
        (void)controller.takeInputRecording(why);
        assert(why.find("changed by hand") != std::string::npos);

        {
            auto st = controller.lockState();
            const bool began = controller.beginInputRecordingLocked(error);
            assert(began);
            (void)began;
        }
        pom2::LeChatMauve_ImGui::FrameResult latch{};
        latch.requestOverride = true;
        c.applyChatMauve(latch);
        assert(controller.inputJournalMode() == EmulationController::InputJournalMode::Off &&
               "a latch override from the panel ends the recording");
        why.clear();
        (void)controller.takeInputRecording(why);
        assert(why.find("changed by hand") != std::string::npos);
    }
    std::printf("  ok: a panel change to the card ends a recording\n");

    // ── The //c's "Mockingboard 4c: YM-style readback" menu tick ──
    // It switches the AY part the guest reads (R1/R3/R5: a whole byte or the
    // low nibble), and a session carries it: like the panel changes above it
    // must be a change by hand, or a recording replays the other part (bug
    // hunt 2026-12-22). The tick lives in an ImGui menu no headless frame
    // reaches, so its source is read: every setAyChip there is followed by
    // the barrier before its block closes.
    {
        std::string here = __FILE__;
        const auto cut = here.rfind("tests/");
        assert(cut != std::string::npos && "__FILE__ names the tests directory");
        std::ifstream f(here.substr(0, cut) + "src/MainWindow_CardShortcuts.cpp");
        assert(f && "MainWindow_CardShortcuts.cpp readable");
        std::stringstream buf;
        buf << f.rdbuf();
        const std::string src = buf.str();
        int calls = 0;
        for (auto at = src.find("->setAyChip("); at != std::string::npos;
             at = src.find("->setAyChip(", at + 1)) {
            ++calls;
            const auto close = src.find('}', at);
            const auto barrier = src.find("controller->noteChangedByHand();", at);
            assert(barrier != std::string::npos && barrier < close &&
                   "a menu setAyChip without the replay barrier");
            (void)close; (void)barrier;
        }
        assert(calls >= 1 && "the 4c readback tick was found");
        (void)calls;
    }
    std::printf("  ok: the 4c readback tick is a change by hand\n");
}
