# Relative paths work in both the POM2 layer checker and the portable build.
file(RELATIVE_PATH _kiosk_dir "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_LIST_DIR}")
set(KIOSK_CORE_SOURCES ${_kiosk_dir}/Kiosk.cpp ${_kiosk_dir}/KioskDisks.cpp)
set(KIOSK_IMGUI_SOURCES ${_kiosk_dir}/Kiosk_ImGui.cpp)
unset(_kiosk_dir)
