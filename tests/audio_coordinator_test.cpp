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

// AudioCoordinator slot-topology and immutable-snapshot contract.

#include "TestTempPath.h"
#include "AudioCoordinator.h"
#include "DriveSoundPolicy.h"
#include "AudioDevice.h"
#include "CassetteDevice.h"
#include "FloppySoundDevice.h"
#include "SpeakerDevice.h"
#include "EchoPlusCard.h"
#include "EchoPlusTMS5220Card.h"
#include "EmulationController.h"
#include "Mockingboard.h"
#include "AlfMusicCard.h"
#include "MountainMusicSystem.h"
#include "PorteParoleCard.h"
#include "SamCard.h"
#include "PhasorCard.h"
#include "PrinterSoundDevice.h"
#include "Settings.h"
#include "SlotBus.h"

#include <cassert>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <vector>

namespace {

bool near(float lhs, float rhs)
{
    return std::fabs(lhs - rhs) < 0.0001f;
}

} // namespace

int main()
{
    for (bool ready : {false, true}) {
        assert(!pom2::useVirtualIIDriveSounds(false, "auto", ready));
        assert(pom2::useVirtualIIDriveSounds(true, "auto", ready) == ready);
        assert(!pom2::useVirtualIIDriveSounds(true, "mame", ready));
        assert(pom2::useVirtualIIDriveSounds(false, "virtual2", ready) == ready);
    }
    EmulationController controller;
    pom2::AudioCoordinator audio(controller.audio(), controller);
    pom2::Settings settings;
    pom2::PrinterSoundDevice printer;

    // The Audio panel's "Automatic", picked while it is already the choice,
    // teaches the ladder nothing: during the start-up warm-up the device is
    // wide, and that size used to become every later launch's (bug hunt
    // 2026-12-23). After a real pin it still unpins.
    {
        pom2::AudioCoordinator panel(controller.audio(), controller);
        pom2::Settings kept;
        SpeakerDevice speaker;
        CassetteDevice tape;
        FloppySoundDevice fs525, fs35;
        const auto learned = [&] {
            panel.persist(kept, speaker, tape, fs525, fs35, printer);
            return kept.getInt("audio_buffer_learned", -1);
        };
        panel.pinBuffer(0);
        assert(learned() == 0);
        const auto rung = panel.captureBuffer().maxFrames;
        panel.pinBuffer(rung);
        assert(panel.captureBuffer().pinnedFrames == rung);
        panel.pinBuffer(0);
        assert(panel.captureBuffer().pinnedFrames == 0);
        assert(learned() > 0);
    }

    // Building a new slot and publishing a session use the same mixer policy.
    // The session keeps a live adjustment only for the same kind and slot.
    {
        using Kind = pom2::AudioCoordinator::CardKind;
        auto state = controller.lockState();
        auto check = [&](auto card, Kind kind, float initial) {
            pom2::Settings prefs;
            card->setVolume(0.1f);
            card->setMuted(true);
            audio.configureMixerCard(*card, 4, prefs, &state.cpu());
            assert(near(card->getVolume(), initial) && !card->isMuted());
            const Kind other = kind == Kind::Sam ? Kind::Phasor : Kind::Sam;
            std::vector<pom2::AudioCoordinator::MixerCardSnapshot> previous{
                {kind, 2, 0.9f, true}, {other, 4, 0.8f, true}};
            audio.configureMixerCard(*card, 4, prefs, nullptr, previous);
            assert(near(card->getVolume(), initial) && !card->isMuted());
            previous.push_back({kind, 4, 0.21f, true});
            audio.configureMixerCard(*card, 4, prefs, nullptr, previous);
            assert(near(card->getVolume(), 0.21f) && card->isMuted());
        };
        check(std::make_unique<MockingboardCard>(4), Kind::Mockingboard, 0.35f);
        check(std::make_unique<MockingboardCard>(4, MockingboardCard::Variant::MegaAudio),
              Kind::Mockingboard, 0.35f);
        check(std::make_unique<PhasorCard>(4), Kind::Phasor, 0.5f);
        check(std::make_unique<EchoPlusCard>(4), Kind::EchoPlus, 0.7f);
        check(std::make_unique<EchoPlusTMS5220Card>(4), Kind::EchoPlusTms5220, 0.7f);
        check(std::make_unique<pom2::SamCard>(4), Kind::Sam, 0.7f);
        check(std::make_unique<pom2::SamCard>(4, pom2::SamCard::Variant::MegaAudio),
              Kind::Sam, 0.7f);
        check(std::make_unique<pom2::PorteParoleCard>(4), Kind::PorteParole, 0.7f);
        check(std::make_unique<pom2::AlfMusicCard>(4), Kind::Alf, 0.5f);
        check(std::make_unique<pom2::MusicSystemCard1>(), Kind::MusicSystem, 1.0f);
    }

    {
        auto state = controller.lockState();
        auto& bus = state.memory().slotBus();

        auto mb2 = std::make_unique<MockingboardCard>(
            2, MockingboardCard::Variant::AC);
        mb2->setVolume(0.25f);
        mb2->setMuted(true);
        mb2->setMockingboard4c(true);
        mb2->slotRomWrite(0x83, 0x5A); // DDRA through the 4c's upper mirror
        bus.plug(2, std::move(mb2));

        auto echo = std::make_unique<EchoPlusCard>(3);
        echo->setVolume(0.35f);
        bus.plug(3, std::move(echo));

        auto phasor = std::make_unique<PhasorCard>(4);
        phasor->setVolume(0.45f);
        bus.plug(4, std::move(phasor));

        bus.plug(5, std::make_unique<EchoPlusTMS5220Card>(5));

        auto mb6 = std::make_unique<MockingboardCard>(
            6, MockingboardCard::Variant::SoundII);
        mb6->setVolume(0.65f);
        bus.plug(6, std::move(mb6));
    }

    const auto inventory = audio.captureInventory();
    assert(inventory.mockingboardSlots == std::vector<int>({2, 6}));
    assert(inventory.phasorSlots == std::vector<int>({4}));
    assert(inventory.echoPlusSlots == std::vector<int>({3}));
    assert(inventory.echoPlusTmsSlots == std::vector<int>({5}));
    assert(inventory.primaryMockingboardSlot() == 6);

    const auto mixer = audio.captureMixerCards();
    assert(mixer.size() == 5); // Echo+ now contributes speech and PSG audio.
    assert(mixer[0].slot == 2 && near(mixer[0].volume, 0.25f));
    assert(mixer[3].slot == 5 && near(mixer[3].volume, 0.7f));
    assert(mixer[4].slot == 6 && near(mixer[4].volume, 0.65f));

    const auto mb = audio.captureMockingboard();
    assert(mb.plugged && mb.slot == 6 && mb.hasSsi);
    assert(mb.slots == std::vector<int>({2, 6}) && !mb.sharedVia);
    const auto compact = audio.captureMockingboard(2);
    assert(compact.slot == 2 && compact.sharedVia && !compact.hasSsi);
    assert(compact.via[0].registers[3] == 0x5A && compact.via[1].registers[3] == 0x5A);
    assert(compact.via[1].viaWrites == 1 && compact.via[0].viaWrites == 0);
    const auto ph = audio.capturePhasor();
    assert(ph.plugged && ph.slot == 4);
    const auto ep = audio.captureEchoPlus();
    assert(ep.plugged && ep.slot == 3);

    pom2::AudioCoordinator::MixerCardCommand command;
    command.kind = pom2::AudioCoordinator::CardKind::Mockingboard;
    command.slot = 2;
    command.volume = 0.75f;
    command.muted = false;
    auto stale = command;
    stale.slot = 4;  // A Phasor now occupies the target slot.
    assert(!audio.applyMixerCard(stale));
    stale.slot = SlotBus::kSlotCount;
    assert(!audio.applyMixerCard(stale));
    assert(audio.applyMixerCard(command));
    const auto changed = audio.captureMixerCards();
    assert(near(changed[0].volume, 0.75f));
    assert(!changed[0].muted);

    audio.persist(settings,
                  controller.speaker(), controller.cassette(),
                  controller.floppySound525(), controller.floppySound35(),
                  printer);
    assert(near(settings.getFloat("mockingboard_slot2_volume"), 0.75f));
    assert(near(settings.getFloat("mockingboard_slot6_volume"), 0.65f));
    // Compatibility key follows the former last-plugged/highest-slot policy.
    assert(near(settings.getFloat("mockingboard_volume"), 0.65f));

    settings.setFloat("phasor_volume", 0.5f);
    settings.setFloat("phasor_slot4_volume", 0.9f);
    settings.setBool("phasor_slot4_muted", true);
    const auto restored = audio.restoreCardSettings(
        settings, pom2::AudioCoordinator::CardKind::Phasor, 4, 0.1f);
    assert(near(restored.volume, 0.9f));
    assert(restored.muted);

    // Reuse the old primary slot for a different type. Any cached alias would
    // now be stale; the coordinator instead reports the live bus topology.
    {
        auto state = controller.lockState();
        auto& bus = state.memory().slotBus();
        (void)bus.unplug(6);
        bus.plug(6, std::make_unique<EchoPlusCard>(6));
    }
    const auto rebuilt = audio.captureInventory();
    assert(rebuilt.mockingboardSlots == std::vector<int>({2}));
    assert(rebuilt.echoPlusSlots == std::vector<int>({3, 6}));
    assert(audio.captureMockingboard().slot == 2);
    assert(audio.captureMockingboard(6).slot == 2);
    assert(audio.captureEchoPlus().slot == 6);
    assert(audio.applyMixerCard(command)); // slot 2 is still a Mockingboard

    command.slot = 6; // but slot 6 no longer matches the command's kind
    assert(!audio.applyMixerCard(command));

    // ── restore() is THE audio restore path (bug hunt #4) ───────────────
    //
    // MainWindow's constructor used to hand-roll the same restore in two
    // blocks plus a third inside the printer setup, and the copies had
    // drifted: `printer_sound_pan` and the cassette mute were written by
    // persist() and read back by nobody. The constructor now calls this,
    // so the round trip has to be complete — every key persist() writes
    // must come back through restore().
    {
        pom2::Settings cfg;
        auto& speaker = controller.speaker();
        auto& tape = controller.cassette();
        auto& fs525 = controller.floppySound525();
        auto& fs35 = controller.floppySound35();

        speaker.setVolume(0.42f);
        speaker.setMuted(true);
        speaker.pan.store(-0.75f);
        tape.setVolume(0.31f);
        tape.setMuted(true);              // had NO settings key before
        tape.setAutoRewind(true);
        tape.pan.store(0.5f);
        fs525.setVolume(0.22f);
        fs525.setMuted(true);
        fs525.pan.store(-0.25f);
        fs35.setVolume(0.66f);
        fs35.setMuted(false);
        fs35.pan.store(0.9f);
        printer.setVolume(0.77f);
        printer.setMuted(true);
        printer.pan.store(-0.6f);         // written, never restored before
        controller.audio().setMasterVolume(0.8f);
        controller.audio().setMasterMuted(true);
        controller.audio().setMonoDownmix(true);

        audio.persist(cfg, speaker, tape, fs525, fs35, printer);

        // Scramble every one of them, then restore.
        speaker.setVolume(1.0f); speaker.setMuted(false); speaker.pan.store(0.0f);
        tape.setVolume(1.0f); tape.setMuted(false); tape.setAutoRewind(false);
        tape.pan.store(0.0f);
        fs525.setVolume(1.0f); fs525.setMuted(false); fs525.pan.store(0.0f);
        fs35.setVolume(1.0f); fs35.setMuted(true); fs35.pan.store(0.0f);
        printer.setVolume(0.0f); printer.setMuted(false); printer.pan.store(0.0f);
        controller.audio().setMasterVolume(1.0f);
        controller.audio().setMasterMuted(false);
        controller.audio().setMonoDownmix(false);

        audio.restore(cfg, speaker, tape, fs525, fs35, printer);

        assert(near(speaker.getVolume(), 0.42f) && speaker.isMuted());
        assert(near(speaker.pan.load(), -0.75f));
        assert(near(tape.getVolume(), 0.31f));
        assert(tape.isMuted() && "cassette_muted must round-trip");
        assert(tape.isAutoRewindEnabled());
        assert(near(tape.pan.load(), 0.5f));

        // Bug hunt #10: restore() folded the browser attenuation (kDiskGain,
        // 0.25 on WASM) into the value it handed the device and persist()
        // wrote getVolume() straight back, so restore->persist was a 4x
        // divider — the drive sounds faded out over a handful of browser
        // sessions. On a native build kDiskGain is 1, so this passes before
        // and after the fix here; it fails on the Emscripten build without
        // it, and guards any future platform gain.
        cfg.setFloat("floppy_sound_volume", 0.42f);
        for (int round = 0; round < 3; ++round) {
            audio.restore(cfg, speaker, tape, fs525, fs35, printer);
            audio.persist(cfg, speaker, tape, fs525, fs35, printer);
            assert(near(cfg.getFloat("floppy_sound_volume", 0.0f), 0.42f) &&
                   "a restore/persist round trip must not scale the volume");
            assert(near(fs525.getVolume(), 0.42f));
        }
        // Put the drive bank back where the assertions below expect it.
        cfg.setFloat("floppy_sound_volume", 0.22f);
        audio.restore(cfg, speaker, tape, fs525, fs35, printer);
        assert(near(fs525.getVolume(), 0.22f) && fs525.isMuted());
        assert(near(fs525.pan.load(), -0.25f));
        assert(near(fs35.getVolume(), 0.66f) && !fs35.isMuted());
        assert(near(fs35.pan.load(), 0.9f));
        assert(near(printer.volume(), 0.77f) && printer.muted());
        assert(near(printer.pan.load(), -0.6f) &&
               "printer_sound_pan must round-trip");
        assert(near(controller.audio().getMasterVolume(), 0.8f));
        assert(controller.audio().isMasterMuted());
        assert(controller.audio().isMonoDownmix());
    }

    // ── Legacy type-wide keys stay the fallback ─────────────────────────
    // A state.cfg written before the per-slot keys existed has only
    // `mockingboard_volume`. This still takes precedence over the default
    // when configuring a new card.
    {
        pom2::Settings legacyOnly;
        legacyOnly.setFloat("mockingboard_volume", 0.11f);
        legacyOnly.setBool("mockingboard_muted", true);
        const auto mix = audio.restoreCardSettings(
            legacyOnly, pom2::AudioCoordinator::CardKind::Mockingboard, 5, 0.5f);
        assert(near(mix.volume, 0.11f) && mix.muted);
        // No key at all → the caller's default.
        pom2::Settings empty;
        const auto fresh = audio.restoreCardSettings(
            empty, pom2::AudioCoordinator::CardKind::EchoPlus, 3, 0.7f);
        assert(near(fresh.volume, 0.7f) && !fresh.muted);
    }

    // The legacy type-wide table in persist() is sized from the enum, not
    // hard-coded to 3 — the day the TMS scaffold grows an AudioSource it
    // must not fall off the end of the `index < legacy.size()` guard.
    static_assert(static_cast<std::size_t>(
                      pom2::AudioCoordinator::CardKind::MusicSystem) <
                      pom2::AudioCoordinator::kCardKindCount,
                  "legacy key table must cover every CardKind");

    // ── A stopped machine silences the host bus (bug hunt #4) ───────────
    // The audio device keeps calling its sources ~200x/s whatever `mode`
    // says, so a paused machine used to keep the AY generators and the
    // floppy motor loop droning on their last register set. Step counts as
    // NOT running on purpose: the worker leaves Step by storing Stopped
    // itself, so a single-step burst never flips the flag — no click per
    // instruction.
    {
        auto& dev = controller.audio();
        controller.setMode(EmulationController::Mode::Running);
        assert(!dev.isSuspended());
        controller.setMode(EmulationController::Mode::Stopped);
        assert(dev.isSuspended() && "a stopped machine must not drone");
        controller.setMode(EmulationController::Mode::Step);
        assert(dev.isSuspended() && "single-step stays silent");
        controller.setMode(EmulationController::Mode::Running);
        assert(!dev.isSuspended());
        controller.setMode(EmulationController::Mode::Stopped);
    }

    // mechanical_sound_bank. No recordings → the key cannot leave MAME.
    // Once the set decodes, restore selects it and persist writes it back.
    {
        auto& speaker = controller.speaker();
        auto& tape = controller.cassette();
        auto& fs525 = controller.floppySound525();
        auto& fs35 = controller.floppySound35();
        pom2::Settings cfg;
        cfg.setString("mechanical_sound_bank", "virtual2");
        audio.restore(cfg, speaker, tape, fs525, fs35, printer);
        assert(fs525.bank() == FloppySoundDevice::Bank::Mame);
        assert(!printer.sampled());
        // The folder is not on this machine TODAY (a USB copy, a fresh
        // checkout). Quitting must not rewrite the choice to "mame": the
        // next launch with the folder back would forget it.
        audio.persist(cfg, speaker, tape, fs525, fs35, printer);
        assert(cfg.getString("mechanical_sound_bank") == "virtual2");

        const auto root = pom2test::tempDir() / "pom2_vii_coord";
        std::error_code ec;
        std::filesystem::remove_all(root, ec);
        auto put = [](const std::filesystem::path& path) {
            std::filesystem::create_directories(path.parent_path());
            std::vector<int16_t> pcm(64, 1000);
            std::ofstream f(path, std::ios::binary);
            const uint32_t dataBytes = static_cast<uint32_t>(pcm.size() * 2);
            const uint32_t riff = 36 + dataBytes;
            const uint32_t rate = 44100;
            auto w32 = [&](uint32_t v) { f.write(reinterpret_cast<const char*>(&v), 4); };
            auto w16 = [&](uint16_t v) { f.write(reinterpret_cast<const char*>(&v), 2); };
            f.write("RIFF", 4); w32(riff); f.write("WAVE", 4);
            f.write("fmt ", 4); w32(16); w16(1); w16(1);
            w32(rate); w32(rate * 2); w16(2); w16(16);
            f.write("data", 4); w32(dataBytes);
            f.write(reinterpret_cast<const char*>(pcm.data()), dataBytes);
        };
        put(root / "lecteur/Disk Rotation.wav");
        put(root / "lecteur/Move arm.wav");
        put(root / "lecteur/Disk Insertion.wav");
        put(root / "lecteur/Disk Removal.wav");
        put(root / "imprimante/Matrix Printer.wav");
        assert(fs525.loadVirtualII(root.string()));
        assert(fs35.loadVirtualII(root.string()));
        assert(printer.loadSample((root / "imprimante/Matrix Printer.wav").string()));
        // Importing while an old bank is loaded must survive exit-time
        // persistence; after restart normal bank selection works again.
        cfg.setBool("mechanical_sound_import_pending", true);
        fs525.setBank(FloppySoundDevice::Bank::Mame);
        audio.persist(cfg, speaker, tape, fs525, fs35, printer);
        assert(cfg.getString("mechanical_sound_bank") == "virtual2");
        audio.restore(cfg, speaker, tape, fs525, fs35, printer);
        assert(!cfg.getBool("mechanical_sound_import_pending", true));
        assert(fs525.bank() == FloppySoundDevice::Bank::VirtualII);
        assert(fs35.bank() == FloppySoundDevice::Bank::VirtualII);
        assert(printer.sampled());
        audio.persist(cfg, speaker, tape, fs525, fs35, printer);
        assert(cfg.getString("mechanical_sound_bank") == "virtual2");
        fs525.setBank(FloppySoundDevice::Bank::Mame);
        audio.persist(cfg, speaker, tape, fs525, fs35, printer);
        assert(cfg.getString("mechanical_sound_bank") == "mame");
        cfg.setString("mechanical_sound_bank", "auto");
        fs525.setBank(FloppySoundDevice::Bank::VirtualII);
        audio.persist(cfg, speaker, tape, fs525, fs35, printer);
        assert(cfg.getString("mechanical_sound_bank") == "auto");
        std::filesystem::remove_all(root, ec);
    }

    std::cout << "audio coordinator: OK\n";
    return 0;
}
