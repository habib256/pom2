// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "diskinspector/DiskInspectorHost.h"
class EmulationController;
namespace pom2 {
inspector::Host diskInspectorHost(EmulationController& controller);
}
