// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <atomic>
#include <cstdint>
#include <string>

namespace pom2 {
namespace adt {

enum class Mode { Send, Receive, Batch, Capture, CaptureBatch };

bool transfer(const std::string& port, int baud, Mode mode, const std::string& path,
              const std::atomic<bool>& stop, std::string& error);
bool bootstrap(const std::string& port, int baud, const std::string& path, uint16_t address,
               bool run, const std::atomic<bool>& stop, std::string& error);

}
}
