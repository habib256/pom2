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

#pragma once

#include "StorageCoordinator.h"

namespace pom2 {
class Disk35Image;

// Shared only by the coordinator implementation. Collect settings while
// inspecting a card, then save them after releasing the machine lock.
namespace storage_detail {

struct SettingUpdate {
    std::string key;
    std::string stringValue;
    bool boolValue = false;
    bool isBool = false;
};

void appendStringSetting(std::vector<SettingUpdate>& updates,
                         std::string key, std::string value);
void appendBoolSetting(std::vector<SettingUpdate>& updates,
                       std::string key, bool value);
void saveSettingUpdates(Settings& settings,
                         const std::vector<SettingUpdate>& updates);
void appendDiskIIDriveSettingUpdates(
    std::vector<SettingUpdate>& updates, const SlotBus& bus,
    const DiskIICard& card, int drive);
bool appendMediaBaySettingUpdates(
    std::vector<SettingUpdate>& updates, SlotPeripheral& peripheral,
    int slot, int bay, int autoHdvSlot, int autoSmartPortSlot);
void appendOnboardDisk35SettingUpdates(std::vector<SettingUpdate>& updates,
                                       const Disk35Image& image, int drive);

// These operations must start outside the machine lock.
void invalidateRewindForMediaChange(EmulationController& controller);
void sweepMountDirDebris(const std::string& imagePath);
bool flushOutgoingBay(EmulationController& controller, int slot, int bay,
                      std::string& error, std::string* notice = nullptr,
                      MediaBayInfo* capturedMount = nullptr);

StorageCoordinator::MediaCommandResult commandError(std::string error);

} // namespace storage_detail
} // namespace pom2
