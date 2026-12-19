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

#include <ctime>
#include <string>

namespace pom2 {

enum class DisketteFormat { Unformatted, Dos33, ProDOS };

// A supplied name is for --blank-disk only. Otherwise choose a free name
// under root. Return the new file path, or an empty string on failure.
std::string createDiskette(DisketteFormat format, const std::string& requested,
                           const std::string& root, std::time_t now, std::string& error);

} // namespace pom2
