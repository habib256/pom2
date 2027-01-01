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

// Audio-source teardown inventory smoke test.
//
// Guards against a use-after-free: "mockingboard" (Variant::AC) and
// "mockingboard_c" (Variant::SoundII) are DISTINCT catalog keys, so the Slot
// Config uniqueness rule (which compares exact key strings) plugs both —
// slot 4 = A/C, slot 5 = Sound II. A teardown that removes one remembered
// source before `slotBus().clear()` destroys BOTH cards leaves the audio
// callback thread dereferencing the other every ~5 ms.
//
// So an inventory of every registered AudioSource is kept
// (`AudioCoordinator::sources_`, behind MainWindow::registerAudioSource) and
// all of them are unregistered. MainWindow needs GLFW/GL and can't be
// instantiated headlessly, so this test pins the two facts the inventory
// rests on, against the real cards and the real AudioDevice:
//
//   1. The two variants really are two coexisting cards on one bus, with two
//      DISTINCT AudioSource pointers — no aliasing saves the alias-based
//      teardown.
//   2. Removing one source leaves the other REGISTERED (i.e. still called by
//      mixSources), and only an inventory-shaped teardown empties the device.
//
// Registration oracle: AudioDevice::mixSources writes `lastBufferPeak` on
// every source it visits (`pom2::mixSourcesInto`, AudioMix.h), and never on
// one it does not. Parking a sentinel there and checking whether mixSources
// disturbed it answers "is this source still registered?" without any accessor.

#include "AudioDevice.h"
#include "Mockingboard.h"
#include "SlotBus.h"

#include <cassert>
#include <cstdio>
#include <memory>
#include <vector>

namespace {

constexpr float kSentinel = 4.0f;   // out of any real peak's range

// True when `mixSources` touched this source, i.e. it is still registered.
bool stillRegistered(AudioDevice& dev, AudioSource* src)
{
    src->lastBufferPeak.store(kSentinel, std::memory_order_relaxed);
    std::vector<float> out(256 * AudioDevice::kChannels, 0.0f);
    dev.mixSources(out.data(), 256);
    return src->lastBufferPeak.load(std::memory_order_relaxed) != kSentinel;
}

}  // namespace

int main()
{
    AudioDevice dev;
    SlotBus     bus;

    // Exactly what Slot Config → slot 4 "Mockingboard A/C" + slot 5
    // "Mockingboard C (Sound II)" → Apply builds.
    auto ac  = std::make_unique<MockingboardCard>(4, MockingboardCard::Variant::AC);
    auto s2  = std::make_unique<MockingboardCard>(5, MockingboardCard::Variant::SoundII);
    MockingboardCard* acRaw = ac.get();
    MockingboardCard* s2Raw = s2.get();

    AudioSource* acSrc = acRaw->audioSource();
    AudioSource* s2Src = s2Raw->audioSource();
    assert(acSrc && s2Src);
    // (1) Two cards, two sources: a single alias cannot name both.
    assert(acSrc != s2Src);

    bus.plug(4, std::move(ac));
    bus.plug(5, std::move(s2));
    assert(bus.peripheral(4) == acRaw);
    assert(bus.peripheral(5) == s2Raw);

    // The inventory AudioCoordinator::registerSource() maintains.
    std::vector<AudioSource*> registered;
    for (AudioSource* s : { acSrc, s2Src }) {
        dev.addSource(s);
        registered.push_back(s);
    }
    assert(stillRegistered(dev, acSrc));
    assert(stillRegistered(dev, s2Src));

    // (2) One removeSource, as an alias to the LAST card plugged would do:
    //     the other card's source stays live in the device, a dangling
    //     pointer once slotBus().clear() has run.
    dev.removeSource(s2Src);
    assert(!stillRegistered(dev, s2Src));
    assert(stillRegistered(dev, acSrc));

    // The inventory teardown drains everything, whatever the aliases say.
    for (AudioSource* s : registered) dev.removeSource(s);
    registered.clear();
    assert(!stillRegistered(dev, acSrc));
    assert(!stillRegistered(dev, s2Src));

    // Only now may the bus destroy the cards. A mix after the clear must not
    // reach either source (under ASan a regression here is a hard failure;
    // without it, at least the sentinel oracle above has already proven the
    // device list is empty).
    bus.clear();
    std::vector<float> out(256 * AudioDevice::kChannels, 1.0f);
    dev.mixSources(out.data(), 256);
    for (float v : out) assert(v == 0.0f);

    std::printf("audio_source_teardown_test: OK\n");
    return 0;
}
