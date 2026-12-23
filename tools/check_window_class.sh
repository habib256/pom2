#!/usr/bin/env bash
# check_window_class.sh — the class main.cpp gives the window (X11 class and
# instance, Wayland app id) is the desktop entry's StartupWMClass: a dock ties
# the running window to its launcher by that string alone.
#
# Usage: tools/check_window_class.sh
set -euo pipefail
export LC_ALL=C
cd "$(dirname "$0")/.."

entry=$(sed -n 's/^StartupWMClass=//p' packaging/POM2.desktop)
[ -n "$entry" ] || { echo "packaging/POM2.desktop names no StartupWMClass" >&2; exit 1; }
status=0
for hint in GLFW_X11_CLASS_NAME GLFW_X11_INSTANCE_NAME GLFW_WAYLAND_APP_ID; do
    value=$(sed -n "s/^ *glfwWindowHintString($hint, \"\\([^\"]*\\)\");.*/\\1/p" src/main.cpp)
    if [ "$value" != "$entry" ]; then
        echo "src/main.cpp: $hint is \"$value\", packaging/POM2.desktop says \"$entry\"" >&2
        status=1
    fi
done
exit $status
