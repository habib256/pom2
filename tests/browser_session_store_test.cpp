// POM2 — GPL-3.0-or-later
#include "BrowserSessionStore.h"
#include "EmulationController.h"
#include "SessionArchive.h"
#include "SessionDebugger.h"
#include "SessionLoadQueue.h"
#include "SessionMachine.h"
#include "SystemProfile.h"
#include "TestTempPath.h"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>

namespace {
struct Unsupported final : SlotPeripheral {
    std::string_view name() const override { return "unsupported session card"; }
};
std::string read(const std::string& path)
{
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), {}};
}
pom2::SessionRunState savedMode(const std::string& path)
{
    const auto text = read(path);
    pom2::SessionArchive archive;
    pom2::SessionRunState mode = pom2::SessionRunState::NotRecorded;
    std::string error;
    assert(pom2::decodeSessionArchive({text.begin(), text.end()}, archive, error));
    assert(pom2::readSessionRunState(archive.core, mode, error));
    return mode;
}
}
int main()
{
    const auto root = pom2test::tempPath("pom2-browser-session-store");
    std::filesystem::create_directories(root);
    auto ctrl = std::make_unique<EmulationController>(AudioDevice::OutputMode::Offline);
    ctrl->setMachineId(pom2::snapshotMachineId(pom2::SystemProfile::AppleIIPlus));
    ctrl->setMode(EmulationController::Mode::Stopped);
    auto change = [&](uint16_t pc, uint8_t value) {
        auto state = ctrl->lockState();
        state.cpu().setProgramCounter(pc);
        state.memory().writeRamUnchecked(0x300, value);
    };
    auto verify = [&](uint16_t pc, uint8_t value) {
        auto state = ctrl->lockState();
        assert(state.cpu().getProgramCounter() == pc);
        assert(state.memory().peekCpuView(0x300) == value);
    };
    pom2::BrowserSessionStore store(root);
    store.initialize(*ctrl);
    assert(!store.enabled());
    change(0x2345, 0xAB);
    assert(store.setEnabled(*ctrl, true));
    const auto path = root + "/browser-resume.pom2session";
    const auto first = read(path);
    assert(!first.empty());
    change(0x4567, 0xCD);
    pom2::BrowserSessionStore restored(root);
    restored.initialize(*ctrl);
    assert(restored.enabled() && !restored.suspended());
    verify(0x2345, 0xAB);
    assert(ctrl->getMode() == EmulationController::Mode::Stopped);
    // A refused capture skips this checkpoint and keeps the previous durable
    // one; it does not suspend, and the next checkpoint after the cause is
    // gone writes by itself — no Retry (bug hunt 2026-12-19, sessions F1).
    { auto state = ctrl->lockState(); state.memory().slotBus().plug(3, std::make_unique<Unsupported>()); }
    restored.checkpoint(*ctrl, false);
    assert(!restored.suspended() && !restored.error().empty());
    assert(read(path) == first);
    { auto state = ctrl->lockState(); state.memory().slotBus().unplug(3); }
    restored.checkpoint(*ctrl, false);
    assert(!restored.suspended() && restored.error().empty());
    change(0x3456, 0xEF);
    restored.checkpoint(*ctrl, true);
    assert(savedMode(path) == pom2::SessionRunState::Running &&
           "page hide may park a running machine before saving");
    change(0x4567, 0xCD);
    pom2::BrowserSessionStore running(root);
    running.initialize(*ctrl);
    verify(0x3456, 0xEF);
    assert(ctrl->getMode() == EmulationController::Mode::Running);
    ctrl->setMode(EmulationController::Mode::Stopped);
    const auto committed = read(path);
    const auto marker = root + "/browser-resume.enabled";
    const auto published = read(marker);
    const auto inactive = root + "/browser-resume-next.pom2session";
    std::filesystem::remove(inactive);
    std::filesystem::create_directory(inactive);
    { std::ofstream blocker(inactive + "/blocker"); blocker << "do not replace this directory"; }
    running.checkpoint(*ctrl, false);
    assert(running.suspended());
    assert(read(path) == committed && read(marker) == published);
    std::filesystem::remove_all(inactive);
    // Corruption refuses to mutate the live machine and suspends heartbeat
    // writes so the broken checkpoint remains available for diagnosis.
    { std::ofstream file(path, std::ios::binary | std::ios::trunc); file << "broken"; }
    change(0x5678, 0x12);
    pom2::BrowserSessionStore broken(root);
    broken.initialize(*ctrl);
    assert(broken.suspended() && !broken.error().empty());
    verify(0x5678, 0x12);
    broken.checkpoint(*ctrl, false);
    assert(read(path) == "broken");
    assert(broken.setEnabled(*ctrl, false));
    assert(!std::filesystem::exists(root + "/browser-resume.enabled"));
    // Turning resume off drops both saved machines, not just the marker.
    assert(!std::filesystem::exists(path) && !std::filesystem::exists(inactive));
    pom2::BrowserSessionStore disabled(root);
    disabled.initialize(*ctrl);
    assert(!disabled.enabled());
    verify(0x5678, 0x12);
    { std::ofstream file(marker, std::ios::binary); file << std::string(1024, 'x'); }
    pom2::BrowserSessionStore malformed(root);
    malformed.initialize(*ctrl);
    assert(malformed.suspended());
    verify(0x5678, 0x12);
    std::filesystem::remove_all(root);

    // A damaged marked generation falls back to the other one — the previous
    // good checkpoint — and the next checkpoint overwrites the damaged file,
    // never the one that restored.
    const auto root2 = pom2test::tempPath("pom2-browser-session-fallback");
    std::filesystem::create_directories(root2);
    const auto gen0 = root2 + "/browser-resume.pom2session";
    const auto gen1 = root2 + "/browser-resume-next.pom2session";
    {
        pom2::BrowserSessionStore s(root2);
        s.initialize(*ctrl);
        change(0x1111, 0x11);
        assert(s.setEnabled(*ctrl, true));      // gen0 = 1111/11
        change(0x2222, 0x22);
        s.checkpoint(*ctrl, true);              // gen1 = 2222/22, marked running
        assert(!s.suspended());
    }
    const auto good = read(gen0);
    { std::ofstream file(gen1, std::ios::binary | std::ios::trunc); file << "broken"; }
    change(0x3333, 0x33);
    pom2::BrowserSessionStore fallback(root2);
    fallback.initialize(*ctrl);
    assert(!fallback.suspended() && "the older generation restores");
    verify(0x1111, 0x11);
    assert(ctrl->getMode() == EmulationController::Mode::Stopped);
    assert(read(root2 + "/browser-resume.enabled") == "stopped\n0\n");
    change(0x4444, 0x44);
    fallback.checkpoint(*ctrl, false);
    assert(!fallback.suspended());
    assert(read(gen0) == good && "the generation that restored is kept");
    assert(read(gen1) != "broken" && "the damaged generation is rewritten");
    std::filesystem::remove_all(root2);

    // A linked visit reads the marker without applying the saved machine.
    // Retry from that visit still writes the inactive slot first.
    const auto root3 = pom2test::tempPath("pom2-browser-session-link");
    std::filesystem::create_directories(root3);
    pom2::BrowserSessionStore normal(root3);
    normal.initialize(*ctrl);
    change(0x5555, 0x55);
    assert(normal.setEnabled(*ctrl, true));
    const auto linkGen0 = root3 + "/browser-resume.pom2session";
    const auto linkPrevious = read(linkGen0);
    change(0x6666, 0x66);
    pom2::BrowserSessionStore linked(root3);
    linked.initializeWithoutRestore();
    assert(linked.enabled() && linked.suspended());
    verify(0x6666, 0x66);
    assert(linked.setEnabled(*ctrl, true));
    assert(read(linkGen0) == linkPrevious);
    assert(read(root3 + "/browser-resume.enabled") == "stopped\n1\n");
    std::filesystem::remove_all(root3);

    // Fail the marker repair after restoring the older archive. A retry
    // must not write into the slot still selected by the previous marker.
    const auto root4 = pom2test::tempPath("pom2-browser-session-marker-repair");
    std::filesystem::create_directories(root4);
    const auto repairMarker = root4 + "/browser-resume.enabled";
    const auto repairGen0 = root4 + "/browser-resume.pom2session";
    const auto repairGen1 = root4 + "/browser-resume-next.pom2session";
    pom2::BrowserSessionStore beforeRepair(root4);
    beforeRepair.initialize(*ctrl);
    change(0x7777, 0x77);
    assert(beforeRepair.setEnabled(*ctrl, true));
    const auto repairPrevious = read(repairGen0);
    beforeRepair.checkpoint(*ctrl, true);
    { std::ofstream file(repairGen1, std::ios::binary | std::ios::trunc); file << "broken"; }
    ctrl->setSessionLoadQueue(std::make_shared<pom2::SessionLoadQueue>(
        [&](const pom2::SessionArchive& session, std::string& error) {
            if (!pom2::reconstructSession(*ctrl, session, error)) return false;
            std::filesystem::rename(repairMarker, repairMarker + ".saved");
            std::filesystem::create_directory(repairMarker);
            return true;
        }));
    pom2::BrowserSessionStore repair(root4);
    repair.initialize(*ctrl);
    ctrl->setSessionLoadQueue(nullptr);
    assert(repair.suspended() && !repair.error().empty());
    verify(0x7777, 0x77);
    assert(ctrl->getMode() == EmulationController::Mode::Stopped);
    change(0x8888, 0x88);
    assert(!repair.setEnabled(*ctrl, true));
    assert(read(repairGen1) == "broken" && read(repairGen0) == repairPrevious);
    std::filesystem::remove(repairMarker);
    std::filesystem::rename(repairMarker + ".saved", repairMarker);
    assert(repair.setEnabled(*ctrl, true));
    assert(read(repairGen1) != "broken" && read(repairGen0) == repairPrevious);
    assert(read(repairMarker) == "stopped\n1\n");
    std::filesystem::remove_all(root4);
}
