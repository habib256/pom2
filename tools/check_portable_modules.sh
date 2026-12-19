#!/usr/bin/env bash
# Build the embedded tools in isolation, without the emulator or test media.
set -euo pipefail
cd "$(dirname "$0")/.."
root=$PWD
build_root=${1:-"$root/build/portable-modules"}
jobs=${POM2_JOBS:-2}

check_module() {
    local module=$1 source=$2
    shift 2
    local build="$build_root/$module"
    cmake -S "$source" -B "$build" -DCMAKE_BUILD_TYPE=Release "$@"
    cmake --build "$build" --config Release --parallel "$jobs"
    ctest --test-dir "$build" -C Release --output-on-failure --no-tests=error
}

check_module kiosk src/kiosk/portable -DKIOSK_IMGUI_DIR=
check_module kiosk-imgui src/kiosk/portable -DKIOSK_IMGUI_DIR="$root/imgui"
check_module diskcommander src/diskcommander/portable -DDISKCOMMANDER_IMGUI_DIR="$root/imgui"
