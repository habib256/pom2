# Smoke tests for POM2.
#
# Native suite — browser checks run separately through the Chrome smoke tool.
# Most tests drive the core headlessly; GL/UI tests additionally link the
# relevant rendering/frontend dependencies. Portable-only mode selects the
# bounded core subset before configuring the full suite below.

# ─── Probe binaries (build-only, no add_test) ─────────────────────────────
# Besides the ctest suite this file declares manual PROBE executables: eyeball
# tools that dump a screen, a raster trace, an audio A/B or a PPM for a human
# to look at. They assert nothing reproducible, several need media that is not
# in the tree, and a few take minutes. The aggregate `probes` target builds
# those currently available; they are not registered with add_test().
# From the repository root, build and run one explicitly:
#     cmake --build build --target dix_menu_raster_probe
#     ./build/tests/dix_menu_raster_probe
# POM2_PROBE_TARGETS below owns the list; dependency guards can reduce it.
#
# CRITICAL: tests use assert() heavily, but the parent CMakeLists builds in
# Release by default which adds -DNDEBUG (silently stripping every assert).
# We re-enable asserts for *test* compilation only via -UNDEBUG, applied
# after the Release flags so the last definition wins. Without this every
# test would print "OK" regardless of whether its checks actually held.
add_compile_options($<$<COMPILE_LANGUAGE:CXX>:-UNDEBUG>)

# Native Virtual II AIFF decoding uses CoreFoundation file URLs.
if(APPLE)
    link_libraries("-framework CoreFoundation")
endif()

# Check test and probe sources at the same warning level as the core. Apply
# per source so vendored implementations compiled by UI tests keep their own
# warning baseline. This also covers the portable subset's early return.
file(GLOB _pom2_test_sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")
separate_arguments(_pom2_test_warn_flags NATIVE_COMMAND "${POM2_WARN_FLAGS}")
set_property(SOURCE ${_pom2_test_sources} APPEND PROPERTY
             COMPILE_OPTIONS ${_pom2_test_warn_flags})

# Exercise the actual loadable module through the same ABI a frontend uses.
if(TARGET pom2_libretro)
    add_executable(test_pom2_libretro libretro_module_test.cpp)
    target_compile_definitions(test_pom2_libretro PRIVATE RETRO_IMPORT_SYMBOLS)
    target_include_directories(test_pom2_libretro SYSTEM PRIVATE
        "${CMAKE_SOURCE_DIR}/src/third_party/libretro")
    target_link_libraries(test_pom2_libretro PRIVATE ${CMAKE_DL_LIBS})
    add_dependencies(test_pom2_libretro pom2_libretro)
    add_test(NAME pom2_libretro_abi COMMAND test_pom2_libretro
        "$<TARGET_FILE:pom2_libretro>" "${CMAKE_CURRENT_BINARY_DIR}/libretro-abi")
    add_test(NAME pom2_libretro_media COMMAND test_pom2_libretro
        "$<TARGET_FILE:pom2_libretro>" "${CMAKE_CURRENT_BINARY_DIR}/libretro-media"
        "${CMAKE_SOURCE_DIR}/roms" "${CMAKE_SOURCE_DIR}/packaging/disks/DIRTBIKE.dsk")
    add_test(NAME pom2_libretro_disk_persistence COMMAND test_pom2_libretro
        "$<TARGET_FILE:pom2_libretro>" "${CMAKE_CURRENT_BINARY_DIR}/libretro-disk-persistence"
        --disk-persistence "${CMAKE_SOURCE_DIR}/roms" "${CMAKE_SOURCE_DIR}/disks_5.4/dsk/dos33_master.dsk")
    set_tests_properties(pom2_libretro_abi pom2_libretro_media pom2_libretro_disk_persistence PROPERTIES
        TIMEOUT 30 SKIP_RETURN_CODE 77)
    # 16 s alone, 30 s with the rest of the suite beside it.
    set_tests_properties(pom2_libretro_disk_persistence PROPERTIES TIMEOUT 120)
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    foreach(scenario IN ITEMS keyboard dix desktop formats utf8)
        set(media)
        # utf8: the system, save and content folders named in four scripts
        # (src/Utf8Path.h) — on the Windows job, under python.exe's ANSI page.
        if(scenario STREQUAL "formats" OR scenario STREQUAL "utf8")
            set(media "${CMAKE_SOURCE_DIR}/packaging/disks/DIRTBIKE.dsk")
        elseif(scenario STREQUAL "dix")
            set(media "${CMAKE_SOURCE_DIR}/packaging/disks/DIX-fix.po")
        elseif(scenario STREQUAL "desktop")
            set(media "${CMAKE_SOURCE_DIR}/disks_3.5/A2DeskTop-1.5-en_800k.2mg")
        endif()
        add_test(NAME pom2_libretro_${scenario} COMMAND "${Python3_EXECUTABLE}" -B
            "${CMAKE_CURRENT_SOURCE_DIR}/libretro_profiles.py" "$<TARGET_FILE:pom2_libretro>"
            "${CMAKE_SOURCE_DIR}/roms" "${scenario}" ${media})
        set_tests_properties(pom2_libretro_${scenario} PROPERTIES TIMEOUT 60 SKIP_RETURN_CODE 77)
    endforeach()
    # The Batocera boot script (bash and GNU sed, as on Batocera).
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        add_test(NAME libretro_batocera_install COMMAND "${Python3_EXECUTABLE}" -B
            "${CMAKE_CURRENT_SOURCE_DIR}/libretro_batocera_test.py")
    endif()
    # The per-game RetroPad profiles: the line, titles, the table's rules.
    add_executable(test_libretro_pad_profiles libretro_pad_profiles_test.cpp
        "${CMAKE_SOURCE_DIR}/libretro/pad_profiles.cpp")
    target_include_directories(test_libretro_pad_profiles PRIVATE "${CMAKE_SOURCE_DIR}/libretro")
    target_include_directories(test_libretro_pad_profiles SYSTEM PRIVATE "${CMAKE_SOURCE_DIR}/src/third_party/libretro")
    add_test(NAME libretro_pad_profiles COMMAND test_libretro_pad_profiles)
    # Every core option value through the parser the core reads it with.
    add_executable(test_libretro_core_options libretro_core_options_test.cpp
        "${CMAKE_SOURCE_DIR}/libretro/core_options.cpp")
    target_include_directories(test_libretro_core_options PRIVATE "${CMAKE_SOURCE_DIR}/libretro" "${CMAKE_SOURCE_DIR}/src")
    target_include_directories(test_libretro_core_options SYSTEM PRIVATE "${CMAKE_SOURCE_DIR}/src/third_party/libretro")
    add_test(NAME libretro_core_options COMMAND test_libretro_core_options)
    # The machine its Processor option builds: the machine's own CPU keeps the
    # named machine; another makes a Custom, a ][ keeping its burst gate.
    add_executable(test_libretro_machine_profile libretro_machine_profile_test.cpp
        "${CMAKE_SOURCE_DIR}/libretro/machine_profile.cpp" "${CMAKE_SOURCE_DIR}/libretro/host_path.cpp")
    target_include_directories(test_libretro_machine_profile PRIVATE "${CMAKE_SOURCE_DIR}/libretro" "${CMAKE_SOURCE_DIR}/src")
    target_link_libraries(test_libretro_machine_profile PRIVATE POM2::core)
    add_test(NAME libretro_machine_profile COMMAND test_libretro_machine_profile)
    # The private disk copies' names: game/disk, a clash, a legacy copy.
    add_executable(test_libretro_disk_storage libretro_disk_storage_test.cpp
        "${CMAKE_SOURCE_DIR}/libretro/disk_storage.cpp" "${CMAKE_SOURCE_DIR}/libretro/portable_name.cpp")
    target_include_directories(test_libretro_disk_storage PRIVATE "${CMAKE_SOURCE_DIR}/libretro" "${CMAKE_SOURCE_DIR}/src")
    target_link_libraries(test_libretro_disk_storage PRIVATE POM2::core)
    add_test(NAME libretro_disk_storage COMMAND test_libretro_disk_storage)
    # The archive cache, loaded again: names and the player's writes kept.
    # The sources beside pom2_core are the core's own (libretro/CMakeLists.txt).
    add_executable(test_libretro_archive_content libretro_archive_content_test.cpp
        "${CMAKE_SOURCE_DIR}/libretro/archive_content.cpp" "${CMAKE_SOURCE_DIR}/libretro/portable_name.cpp")
    foreach(_pom2_src hgrpaint/HgrFont ZipMember SevenZipArchive ApplesoftTokenizer ApplesoftListing HostFileTag
                      AppleSingle ExchangeMedia A2rFlux TrackstarImage NuFxArchive Squeeze DiskCopy42 ProDOSDiskFs
                      DiskBuilder)
        target_sources(test_libretro_archive_content PRIVATE "${CMAKE_SOURCE_DIR}/src/${_pom2_src}.cpp")
    endforeach()
    target_include_directories(test_libretro_archive_content PRIVATE "${CMAKE_SOURCE_DIR}/libretro" "${CMAKE_SOURCE_DIR}/src")
    target_link_libraries(test_libretro_archive_content PRIVATE POM2::core pom2_lzma)
    add_test(NAME libretro_archive_content COMMAND test_libretro_archive_content)
    # Netplay: two processes, rollback and a joining client must keep the same
    # state byte for byte (tools/libretro_netplay.py).
    add_test(NAME pom2_libretro_netplay COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_SOURCE_DIR}/tools/libretro_netplay.py" "$<TARGET_FILE:pom2_libretro>"
        "${CMAKE_SOURCE_DIR}/roms" --suite)
    set_tests_properties(pom2_libretro_netplay PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77)
endif()

# Select a self-contained native core subset without configuring/downloading
# the POSIX-only harnesses. CI exercises this exact entry point under MSVC.
option(POM2_PORTABLE_TESTS_ONLY "Configure only portable core regressions" OFF)
if(POM2_PORTABLE_TESTS_ONLY)
    include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/Pom2Test.cmake)
    include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/Pom2PortableTests.cmake)
    # Every test program of this mode, the libretro ones included: CI builds
    # this target, so a new test cannot be registered and left unbuilt.
    get_property(_pom2_targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
    set(_pom2_portable_programs)
    foreach(_pom2_t IN LISTS _pom2_targets)
        get_target_property(_pom2_type ${_pom2_t} TYPE)
        if(_pom2_type STREQUAL "EXECUTABLE")
            list(APPEND _pom2_portable_programs ${_pom2_t})
        endif()
    endforeach()
    add_custom_target(pom2_portable_tests DEPENDS ${_pom2_portable_programs})
    return()
endif()

# Download through a temporary file and verify the digest only after a
# successful transfer. CMake's file(DOWNLOAD EXPECTED_HASH ...) reports a
# failed transfer as a fatal configure error before STATUS can be inspected,
# which made a fresh offline build impossible despite the warnings below
# promising a graceful fallback.
function(pom2_download_pinned url output sha256 label status_var)
    set(_timeout 30)
    if(ARGC GREATER 5)
        set(_timeout "${ARGV5}")
    endif()
    set(_tmp "${output}.download")
    # A transient HTTP failure used to silently omit an exerciser until
    # the CI registration check, after the entire build. Avoid delaying
    # offline developer builds. Never retry a digest mismatch.
    set(_attempts 1)
    if("$ENV{GITHUB_ACTIONS}" STREQUAL "true")
        set(_attempts 3)
    endif()
    foreach(_attempt RANGE 1 ${_attempts})
        file(REMOVE "${_tmp}")
        file(DOWNLOAD "${url}" "${_tmp}" TIMEOUT "${_timeout}" STATUS _status)
        list(GET _status 0 _code)
        if(_code EQUAL 0 OR _attempt EQUAL _attempts)
            break()
        endif()
        message(STATUS "${label} transfer failed (${_status}), retrying in ${_attempt}s")
        execute_process(COMMAND "${CMAKE_COMMAND}" -E sleep "${_attempt}")
    endforeach()
    if(_code EQUAL 0)
        file(SHA256 "${_tmp}" _actual_sha256)
        if("${_actual_sha256}" STREQUAL "${sha256}")
            file(RENAME "${_tmp}" "${output}")
        else()
            set(_code 1)
            set(_status 1 "SHA-256 mismatch for ${label}")
            file(REMOVE "${_tmp}")
        endif()
    else()
        file(REMOVE "${_tmp}")
    endif()
    set(${status_var} "${_status}" PARENT_SCOPE)
endfunction()

# ─── Klaus Dormann 6502 functional test ───────────────────────────────────
# Downloads the pre-assembled 64 KB image once at configure time (SHA-256
# pinned) and registers a ctest target that runs the emulator core against
# it. Gate for any change to M6502 or Memory's flat-RAM access path.

set(KLAUS_BIN "${CMAKE_CURRENT_BINARY_DIR}/klaus_6502_functional_test.bin")
set(KLAUS_URL "https://raw.githubusercontent.com/Klaus2m5/6502_65C02_functional_tests/master/bin_files/6502_functional_test.bin")
set(KLAUS_SHA256 "fa12bfc761e6f9057e4cc01a665a7b800ff01ae91f598af1e39a1201d01953fd")

if(NOT EXISTS "${KLAUS_BIN}")
    message(STATUS "Downloading Klaus 6502 functional test binary (~64 KB)...")
    pom2_download_pinned("${KLAUS_URL}" "${KLAUS_BIN}" "${KLAUS_SHA256}"
                         "Klaus 6502" DOWNLOAD_STATUS)
    list(GET DOWNLOAD_STATUS 0 DOWNLOAD_CODE)
    if(NOT DOWNLOAD_CODE EQUAL 0)
        list(GET DOWNLOAD_STATUS 1 DOWNLOAD_MSG)
        message(WARNING "Klaus test binary download failed: ${DOWNLOAD_MSG} — "
                        "klaus_6502_functional will not be registered until "
                        "the file is available at ${KLAUS_BIN}")
        file(REMOVE "${KLAUS_BIN}")
    endif()
endif()

# Minimal core needed for the test. Memory's destructor invokes the slot
# bus + cassette destructors, so they have to link too.
set(POM2_TEST_CORE_SOURCES
    ${CMAKE_SOURCE_DIR}/src/M6502.cpp
    ${CMAKE_SOURCE_DIR}/src/M6502_Undoc.cpp
    ${CMAKE_SOURCE_DIR}/src/Memory.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryGamePort.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryCpuView.cpp
    ${CMAKE_SOURCE_DIR}/src/MemorySnapshotEnvironment.cpp
    ${CMAKE_SOURCE_DIR}/src/MemorySnapshotValidation.cpp
    ${CMAKE_SOURCE_DIR}/src/MemorySnapshot.cpp
    ${CMAKE_SOURCE_DIR}/src/CharRomDump.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryWatch.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryLanguageCard.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryPaste.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryVideoLog.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryBeamView.cpp
    ${CMAKE_SOURCE_DIR}/src/Keyboard.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryProfile_IIcClass.cpp
    ${CMAKE_SOURCE_DIR}/src/NoSlotClock.cpp
    ${CMAKE_SOURCE_DIR}/src/SlotBus.cpp
    ${CMAKE_SOURCE_DIR}/src/CassetteDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/AudioDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/ResourcePaths.cpp
    ${CMAKE_SOURCE_DIR}/src/SnapshotIO.cpp
    ${CMAKE_SOURCE_DIR}/src/SpeakerDevice.cpp
)

add_executable(test_klaus_6502
    klaus_6502_functional_test.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_klaus_6502 PRIVATE ${CMAKE_SOURCE_DIR}/src)

if(UNIX AND NOT APPLE)
    find_package(Threads REQUIRED)
    target_link_libraries(test_klaus_6502 PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_klaus_6502 PRIVATE
        "-framework CoreAudio"
        "-framework AudioToolbox"
        "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_klaus_6502 PRIVATE winmm)
endif()

if(EXISTS "${KLAUS_BIN}")
    add_test(NAME klaus_6502_functional
             COMMAND test_klaus_6502 "${KLAUS_BIN}")
    set_tests_properties(klaus_6502_functional PROPERTIES TIMEOUT 30)
endif()


# ─── Klaus Dormann 65C02 extended opcodes test ────────────────────────────
# Same harness as the 6502 functional test, but driving the 65C02 (CMOS)
# extension binary. Covers every 65C02-only opcode: STZ, BRA, INA/DEA,
# PHX/PHY/PLX/PLY, BIT in additional modes, TSB/TRB, JMP (abs,X), the
# (zp)-indirect mode for ORA/AND/EOR/ADC/STA/LDA/CMP/SBC, the Rockwell
# RMB0..7/SMB0..7/BBR0..7/BBS0..7 set, and the WDC WAI/STP halts. Also
# pins the 65C02 decimal-mode N/V/Z behaviour (computed AFTER the BCD
# correction — see `om65c02.lst:11-14`).
#
# Gate for any change to M6502.cpp opcodes or the CMOS dispatch table.

set(KLAUS65_BIN "${CMAKE_CURRENT_BINARY_DIR}/65C02_extended_opcodes_test.bin")
set(KLAUS65_URL "https://raw.githubusercontent.com/Klaus2m5/6502_65C02_functional_tests/master/bin_files/65C02_extended_opcodes_test.bin")
set(KLAUS65_SHA256 "10a2a07fa240666fa610c46accebe8d42b1000feef3aae619da15a8d152869b2")

if(NOT EXISTS "${KLAUS65_BIN}")
    message(STATUS "Downloading Klaus 65C02 extended-opcodes test binary (~64 KB)...")
    pom2_download_pinned("${KLAUS65_URL}" "${KLAUS65_BIN}" "${KLAUS65_SHA256}"
                         "Klaus 65C02" DOWNLOAD65_STATUS)
    list(GET DOWNLOAD65_STATUS 0 DOWNLOAD65_CODE)
    if(NOT DOWNLOAD65_CODE EQUAL 0)
        list(GET DOWNLOAD65_STATUS 1 DOWNLOAD65_MSG)
        message(WARNING "Klaus 65C02 test binary download failed: ${DOWNLOAD65_MSG} — "
                        "klaus_65c02_extended will not be registered until "
                        "the file is available at ${KLAUS65_BIN}")
        file(REMOVE "${KLAUS65_BIN}")
    endif()
endif()

add_executable(test_klaus_65c02
    klaus_65c02_extended_test.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_klaus_65c02 PRIVATE ${CMAKE_SOURCE_DIR}/src)

if(UNIX AND NOT APPLE)
    target_link_libraries(test_klaus_65c02 PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_klaus_65c02 PRIVATE
        "-framework CoreAudio"
        "-framework AudioToolbox"
        "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_klaus_65c02 PRIVATE winmm)
endif()

if(EXISTS "${KLAUS65_BIN}")
    add_test(NAME klaus_65c02_extended
             COMMAND test_klaus_65c02 "${KLAUS65_BIN}")
    set_tests_properties(klaus_65c02_extended PROPERTIES TIMEOUT 60)
endif()


# ─── Tom Harte 65x02 ProcessorTests (cycle-exact CPU validation) ──────────
# Validates M6502 against Tom Harte's "SingleStepTests/65x02": 10 000 randomised
# single-instruction vectors per opcode, each pinning the full register+memory
# state AND the architectural cycle count. Two ctests:
#   tomharte_6502   → NMOS 6502 (6502/v1)     — 100% across the gated subset
#   tomharte_65c02  → WDC 65C02 (wdc65c02/v1)  — 100% across the gated subset
# (DEV.md § Tom Harte ProcessorTests documents the decimal-mode caveats and the
# 4 decimal bugs this suite surfaced + fixed.)
#
# The full corpus is ~1.4 GB per CPU, so the gate ships only a curated,
# SHA-256-pinned subset (tests/tomharte_*.manifest). The configure-time
# download is ON by default since 2026-08-29 (see below;
# -DPOM2_FETCH_TOMHARTE=OFF for an offline build). Without it the harness still builds
# and the two ctests soft-skip. tests/fetch_tomharte.sh pulls a full variant for
# exhaustive local runs (build/test_tomharte_cpu <nmos|cmos> <dir>).

# Default ON since 2026-08-29. It used to be OFF "to keep normal builds
# light", and the price of that was a gate that ran ZERO vectors on every
# developer machine and every per-push CI job while printing a green line.
# The corpus is ~140 MB fetched once and skipped on every later configure
# (the `if(NOT EXISTS)` below), so the cost is one download, not one per
# build. Turn it off with -DPOM2_FETCH_TOMHARTE=OFF for an offline or
# bandwidth-constrained checkout — the ctests then report Skipped, never
# Passed.
option(POM2_FETCH_TOMHARTE "Download the curated Tom Harte ProcessorTests subset at configure time" ON)

set(TH_DIR_6502  "${CMAKE_CURRENT_BINARY_DIR}/tomharte/6502")
set(TH_DIR_65C02 "${CMAKE_CURRENT_BINARY_DIR}/tomharte/wdc65c02")

if(POM2_FETCH_TOMHARTE)
    function(pom2_fetch_tomharte manifest baseurl destdir)
        file(MAKE_DIRECTORY "${destdir}")
        file(STRINGS "${manifest}" _lines)
        foreach(_line IN LISTS _lines)
            if(_line MATCHES "^[ \t]*#" OR _line STREQUAL "")
                continue()
            endif()
            string(REGEX MATCH "^([0-9a-fA-F][0-9a-fA-F])[ \t]+([0-9a-fA-F]+)" _m "${_line}")
            if(NOT _m)
                continue()
            endif()
            set(_dst "${destdir}/${CMAKE_MATCH_1}.json")
            if(NOT EXISTS "${_dst}")
                pom2_download_pinned("${baseurl}/${CMAKE_MATCH_1}.json" "${_dst}"
                                     "${CMAKE_MATCH_2}" "Tom Harte ${CMAKE_MATCH_1}.json"
                                     _st 120)
                list(GET _st 0 _code)
                if(NOT _code EQUAL 0)
                    list(GET _st 1 _msg)
                    message(WARNING "Tom Harte ${CMAKE_MATCH_1}.json download failed: ${_msg}")
                    file(REMOVE "${_dst}")
                endif()
            endif()
        endforeach()
    endfunction()

    message(STATUS "Fetching curated Tom Harte ProcessorTests subset (~140 MB; -DPOM2_FETCH_TOMHARTE=OFF to skip)...")
    pom2_fetch_tomharte("${CMAKE_CURRENT_SOURCE_DIR}/tomharte_6502.manifest"
        "https://raw.githubusercontent.com/SingleStepTests/65x02/main/6502/v1" "${TH_DIR_6502}")
    pom2_fetch_tomharte("${CMAKE_CURRENT_SOURCE_DIR}/tomharte_wdc65c02.manifest"
        "https://raw.githubusercontent.com/SingleStepTests/65x02/main/wdc65c02/v1" "${TH_DIR_65C02}")
endif()

add_executable(test_tomharte_cpu
    tomharte_cpu_test.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_tomharte_cpu PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_tomharte_cpu PRIVATE ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_tomharte_cpu PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_tomharte_cpu PRIVATE winmm)
endif()

add_test(NAME tomharte_6502  COMMAND test_tomharte_cpu nmos "${TH_DIR_6502}")
add_test(NAME tomharte_65c02 COMMAND test_tomharte_cpu cmos "${TH_DIR_65C02}")
# SKIP_RETURN_CODE, not a bare exit 0: without the corpus these verify NOTHING,
# and a "Passed 0.00 sec" line for a suite that ran zero vectors is precisely
# the "reports success while doing nothing" failure TODO.md warns about. The
# harness returns 77 on every zero-vector path; ctest then prints "Skipped".
set_tests_properties(tomharte_6502 tomharte_65c02 PROPERTIES
                     TIMEOUT 120
                     SKIP_RETURN_CODE 77)


# ─── System profile smoke test ─────────────────────────────────────────────
# Pins the 5 SystemProfile entries (II / II+ / IIe / IIc / IIc+) and their
# CPU/iieMode defaults. Walks a canonical profile-switch cycle (II+ →
# IIe → IIc → IIc+ → II → II+) and verifies Memory+CPU state stays
# consistent. Doesn't exercise the GUI applyProfile path (needs
# ImGui+GLFW) but locks the core invariants.
# ─── //c 32 KB ROM slicing follows the profile (bug hunt #10) ────────────
add_executable(test_iic_rom_bank_slice
    iic_rom_bank_slice_test.cpp
    ${CMAKE_SOURCE_DIR}/src/SystemProfile.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_iic_rom_bank_slice PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_iic_rom_bank_slice PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_iic_rom_bank_slice PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_iic_rom_bank_slice PRIVATE winmm)
endif()
add_test(NAME iic_rom_bank_slice COMMAND test_iic_rom_bank_slice)

add_executable(test_system_profile
    system_profile_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/SystemProfile.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_system_profile PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_system_profile PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_system_profile PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_system_profile PRIVATE winmm)
endif()

add_test(NAME system_profile_smoke COMMAND test_system_profile)
set_tests_properties(system_profile_smoke PROPERTIES TIMEOUT 5)


# ─── Joystick square-gate (Apple II corner reachability) ──────────────────
add_executable(test_keyboard_joystick keyboard_joystick_test.cpp)
target_include_directories(test_keyboard_joystick PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME keyboard_joystick COMMAND test_keyboard_joystick)
set_tests_properties(keyboard_joystick PROPERTIES TIMEOUT 5)

# Pins JoystickInput::applySquareGate + axisToPaddle01: a full diagonal must
# expand to the true corner (255/255) so games like Wings of Fury can take
# off. Compiling JoystickInput.cpp pulls its GLFW poll() path, so link GLFW
# (the pure math under test never calls into it).
add_executable(test_joystick_square_gate
    joystick_square_gate_test.cpp
    ${CMAKE_SOURCE_DIR}/src/JoystickInput.cpp
)
target_include_directories(test_joystick_square_gate PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(test_joystick_square_gate PRIVATE ${GLFW_TARGET})
if(UNIX AND NOT APPLE)
    target_link_libraries(test_joystick_square_gate PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
add_test(NAME joystick_square_gate COMMAND test_joystick_square_gate)
set_tests_properties(joystick_square_gate PROPERTIES TIMEOUT 5)

add_executable(test_joystick_navigation
    joystick_navigation_test.cpp
    ${CMAKE_SOURCE_DIR}/src/JoystickInput.cpp
)
target_include_directories(test_joystick_navigation PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(test_joystick_navigation PRIVATE ${GLFW_TARGET})
add_test(NAME joystick_navigation COMMAND test_joystick_navigation)
set_tests_properties(joystick_navigation PROPERTIES TIMEOUT 5)

add_executable(test_joystick_two_players
    joystick_two_players_test.cpp
    ${CMAKE_SOURCE_DIR}/src/JoystickInput.cpp
)
target_include_directories(test_joystick_two_players PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(test_joystick_two_players PRIVATE ${GLFW_TARGET})
add_test(NAME joystick_two_players COMMAND test_joystick_two_players)
set_tests_properties(joystick_two_players PROPERTIES TIMEOUT 5)

add_executable(test_joystick_paddle_modes
    joystick_paddle_modes_test.cpp
    ${CMAKE_SOURCE_DIR}/src/JoystickInput.cpp
)
target_include_directories(test_joystick_paddle_modes PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(test_joystick_paddle_modes PRIVATE ${GLFW_TARGET})
add_test(NAME joystick_paddle_modes COMMAND test_joystick_paddle_modes)
set_tests_properties(joystick_paddle_modes PROPERTIES TIMEOUT 5)


# ─── //c+ boot trace (diagnostic, no asserts) ─────────────────────────────
# Boots the user's apple2cp.rom under the IIcPlus profile-equivalent
# memory state, runs ~6M cycles and prints PC + text page fingerprint.
# Run manually to investigate why a 5.25" library-click fails to boot.

add_executable(test_iwm_device
    iwm_device_smoke_test.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_iwm_device PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_iwm_device PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
add_test(NAME iwm_device_smoke COMMAND test_iwm_device)
set_tests_properties(iwm_device_smoke PROPERTIES TIMEOUT 5)


# ─── Zilog Z8530 SCC smoke ────────────────────────────────────────────────
# Pins the MAME port at src/Scc8530Device.{h,cpp}: reset values, the
# two-step register pointer, the Workstation Card firmware's own RR3 poll,
# the BRG arithmetic, byte-time-accurate loopback, the receive FIFO and the
# interrupt block. Device-only — no Memory, no slot bus.

add_executable(test_scc8530
    scc8530_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Scc8530Device.cpp
)
target_include_directories(test_scc8530 PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME scc8530_smoke COMMAND test_scc8530)
set_tests_properties(scc8530_smoke PROPERTIES TIMEOUT 5)


# ─── 4play joystick card ──────────────────────────────────────────────────
# Four bytes, so the test is the bit layout (MAME 4play.cpp:41-48 — active
# HIGH except bit 5) and what an unmapped offset answers, then the same
# through a real slot bus.

add_executable(test_fourplay
    fourplay_card_test.cpp
    ${CMAKE_SOURCE_DIR}/src/FourPlayCard.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_fourplay PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_fourplay PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
add_test(NAME fourplay_card COMMAND test_fourplay)
set_tests_properties(fourplay_card PROPERTIES TIMEOUT 10)


# ─── Paravirtual test port (ARCH-017) ─────────────────────────────────────
# Its three write registers, the line rules, a spent port after EXIT, and
# reads that are the floating bus an empty slot answers.

add_executable(test_testport
    testport_card_test.cpp
    ${CMAKE_SOURCE_DIR}/src/TestPortCard.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_testport PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_testport PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
add_test(NAME testport_card COMMAND test_testport)
set_tests_properties(testport_card PROPERTIES TIMEOUT 10)


# ─── Applied Engineering TransWarp accelerator ────────────────────────────
# Drives the card through a real Memory + SlotBus, because the snoop hooks
# live in those two files: the $C074 write the card takes OFF the bus, the
# $C072 write it only watches, the per-slot 20 us windows on both $C0nX and
# $CnXX, the $F000-$FFFF ROM swap, and the bus-level aggregation that
# EmulationController reads once per frame.

add_executable(test_transwarp
    transwarp_card_test.cpp
    ${CMAKE_SOURCE_DIR}/src/TranswarpCard.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_transwarp PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_transwarp PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
add_test(NAME transwarp_card COMMAND test_transwarp)
set_tests_properties(transwarp_card PROPERTIES TIMEOUT 10)


# ─── Videx LOWER CASE CHIP vs the stock generator ─────────────────────────
# Two 2 KB character ROMs that must NOT be treated the same. Pins the dump
# convention (the Videx dump never sets bit 7, so its inverse range is split
# by offset, not by that marker) and the lowercase test taken from the Videx
# manual: a stock generator repeats $80-$BF at $C0-$FF, a lowercase chip
# does not. ROM-gated — SKIPs without both dumps.

add_executable(test_videx_lowercase_char_rom
    videx_lowercase_char_rom_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_ChatMauve.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Beam.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_LoRes7M.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Burst.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_OeDemod.cpp
    ${CMAKE_SOURCE_DIR}/src/ColourBurst.cpp
    ${CMAKE_SOURCE_DIR}/src/PalColourEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/BurstMonitor.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleWinNtsc.cpp
    ${CMAKE_SOURCE_DIR}/src/LeChatMauveCard.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_videx_lowercase_char_rom
    PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_videx_lowercase_char_rom PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
add_test(NAME videx_lowercase_char_rom
         COMMAND test_videx_lowercase_char_rom
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(videx_lowercase_char_rom PROPERTIES TIMEOUT 10)


# ─── Z8530 against the Workstation Card's own firmware ────────────────────
# Runs Apple's 341-0358-A ROM until it finishes its power-on self-test and
# programs the chip for LocalTalk. The POST includes a 255-byte loopback
# ping-pong on both channels with a fixed poll budget, so it fails unless the
# transmit timing and the status bits are right. ROM-gated: SKIPs cleanly.
# Needs M6502 + Memory (flat test mode), hence the full core sources.

add_executable(test_scc8530_workstation_firmware
    scc8530_workstation_firmware_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Scc8530Device.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_scc8530_workstation_firmware
    PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_scc8530_workstation_firmware PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
add_test(NAME scc8530_workstation_firmware
         COMMAND test_scc8530_workstation_firmware
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(scc8530_workstation_firmware PROPERTIES TIMEOUT 30)


# ─── Apple II Workstation Card ────────────────────────────────────────────
# The same firmware, but over the card's REAL bus this time: its own RAM,
# $7x00 I/O, interval timer and $7C00 ROM banking, behind Memory::ForeignBus
# and paced through advanceCycles the way the slot bus paces it. Asserts the
# card's 65C02 completes the power-on self-test and configures the SCC for
# LocalTalk. ROM-gated: SKIPs cleanly.

add_executable(test_workstation_card
    workstation_card_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/WorkstationCard.cpp
    ${CMAKE_SOURCE_DIR}/src/Scc8530Device.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_workstation_card PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_workstation_card PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
add_test(NAME workstation_card_smoke
         COMMAND test_workstation_card
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(workstation_card_smoke PROPERTIES TIMEOUT 30)


# ─── The card, identified by real guest software ──────────────────────────
# Boots Henry Lowe's CardCat off disks_3.5 on an enhanced //e and reads the
# slot table off the text screen — with a negative control, so the card's
# name has to come off POM2's bus rather than out of CardCat's text. Two
# full 40 M-instruction boots, hence `slow`. Gated on the //e ROM, the card
# ROM and the disk; SKIPs without any of them.

add_executable(test_workstation_card_cardcat
    workstation_card_cardcat_test.cpp
    ${CMAKE_SOURCE_DIR}/src/WorkstationCard.cpp
    ${CMAKE_SOURCE_DIR}/src/Scc8530Device.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortCard.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortUnit.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPort35Unit.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHdvUnit.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_workstation_card_cardcat
    PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_workstation_card_cardcat PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
add_test(NAME workstation_card_cardcat
         COMMAND test_workstation_card_cardcat
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(workstation_card_cardcat PROPERTIES TIMEOUT 120 LABELS slow)


# ─── SmartPort 3.5" Phase 1 smoke ─────────────────────────────────────────
# Exercises Disk35Image (load + size guard), Sony35Drive (sense / motor),
# and SmartPortHub (recalc_active_device port from MAME
# `apple2e.cpp:638-679`). Bit-cell / GCR decoding is Phase 2 — this is
# the protocol-level wiring gate.

add_executable(test_smartport_35
    smartport_35_smoke_test.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_smartport_35 PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_smartport_35 PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_smartport_35 PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_smartport_35 PRIVATE winmm)
endif()
add_test(NAME smartport_35_smoke COMMAND test_smartport_35)
set_tests_properties(smartport_35_smoke PROPERTIES TIMEOUT 5)


# smartport_bus_handshake's 120 s is not padding. It drives real firmware to
# completion, and the coverage leg builds Debug + instrumented: measured at
# 3.0 s in this Release tree and 16.6 s in that configuration, against the
# 30 s it used to carry — and that leg then runs the suite at -j(nproc) on a
# shared runner. The two boot tests below have 5x headroom at their 60 s in
# the same measurement, so they keep it.
# ─── The SmartPort BUS protocol, as far as POM2 speaks it ────────────────
# `liron_boot35` below pins the card with its bus responder OFF (a Liron with
# an empty port, which is what ships). This one pins it ON: the firmware sees
# a device, sends its command packet, and reads back a decoded, checksummed
# reply. Every step of the frame was read out of `roms/liron.rom` with POM2's
# own disassembler, and every one of them is easy to break silently — a
# mis-framed decoder still hands back a reply and still looks fine until
# block numbers matter, so the decoded command is asserted too.

add_executable(test_smartport_bus_handshake
    smartport_bus_handshake_test.cpp
    ${CMAKE_SOURCE_DIR}/src/LironCard.cpp
    ${CMAKE_SOURCE_DIR}/src/UniDiskProcessor.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortBusDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_smartport_bus_handshake
    PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_smartport_bus_handshake PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_smartport_bus_handshake PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_smartport_bus_handshake PRIVATE winmm)
endif()
add_test(NAME smartport_bus_handshake
         COMMAND test_smartport_bus_handshake
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(smartport_bus_handshake PROPERTIES TIMEOUT 120)


# ─── The Liron card, and the wall it hits ─────────────────────────────────
# The real 4 KB EPROM on a real 6502 over a real IWM. It does NOT boot, and
# the test pins exactly what IS real — ROM identity, the per-slot page, the
# probe reaching the drive — because the missing piece is a SmartPort BUS
# responder, not the card. `POM2_LIRON_BOOT_STRICT=1` is the acceptance test
# waiting for it. ROM-gated: SKIPs cleanly without roms/liron.rom.

add_executable(test_liron_boot35
    liron_boot35_test.cpp
    ${CMAKE_SOURCE_DIR}/src/LironCard.cpp
    ${CMAKE_SOURCE_DIR}/src/UniDiskProcessor.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortBusDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_liron_boot35 PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_liron_boot35 PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_liron_boot35 PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_liron_boot35 PRIVATE winmm)
endif()
add_test(NAME liron_boot35
         COMMAND test_liron_boot35
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(liron_boot35 PROPERTIES TIMEOUT 60 LABELS slow)


# ─── The //c+ boots an 800K disk with its OWN firmware ────────────────────
# Not the host-served SmartPort substitute at slot 5 (`iic_onboard_smartport_
# smoke` pins that): the ROM drives the MIG, the MIG selects the drive, the
# IWM walks the bit cells. Mutation-checked — restoring either half of the
# 2026-09-01 controller fix turns this red with the firmware's own "UNABLE TO
# FIND A BOOTABLE DISK ONLINE." Note the slot-6 DiskIICard: a //c+ has an
# on-board 5.25" drive, and without it the fall-through reads the floating
# bus and $FF looks like "drive enabled". ROM/disk-gated: SKIPs cleanly.

add_executable(test_iicplus_boot35
    iicplus_boot35_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/FloppySoundDevice.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_iicplus_boot35 PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_iicplus_boot35 PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_iicplus_boot35 PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_iicplus_boot35 PRIVATE winmm)
endif()
add_test(NAME iicplus_boot35
         COMMAND test_iicplus_boot35
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
# 240, not 60: the test boots TWICE since 2026-09-08 (a write-protected and a
# writable copy), and one instrumented boot already took 51 s on the coverage
# runner — the nightly coverage leg timed it out at 60.
set_tests_properties(iicplus_boot35 PROPERTIES TIMEOUT 240 LABELS slow)


# ─── The 3.5" GCR read path, end to end, no firmware ──────────────────────
# blocks → Sony35Drive's zoned encoder → flux → IWMDevice's window walker →
# $C0EC → decodeSectors → blocks. TODO § Storage asked for this harness
# BEFORE any card, and it is what found the two 2026-09-01 faults: the IWM
# running on the CPU clock instead of its own 7.16 MHz one, and a flux query
# one tick late. Covers all five speed zones on both heads.
# `POM2_GCR_CONTROL_ONLY=1` runs only the encoder→decoder control, which
# says in one run whether the format or the controller broke.

add_executable(test_sony35_iwm_read_path
    sony35_iwm_read_path_test.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_sony35_iwm_read_path
    PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_sony35_iwm_read_path PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_sony35_iwm_read_path PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_sony35_iwm_read_path PRIVATE winmm)
endif()
add_test(NAME sony35_iwm_read_path COMMAND test_sony35_iwm_read_path)
set_tests_properties(sony35_iwm_read_path PROPERTIES TIMEOUT 120)

# ─── The SmartPort bus responder on the bench ────────────────────────────
# Frames built by hand, no firmware: host-assigned chain numbers (a //c+
# starts at 2), a bad checksum gets no reply, the two-packet WRITE, STATUS.
add_executable(test_smartport_bus_device
    smartport_bus_device_test.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortBusDevice.cpp
)
target_include_directories(test_smartport_bus_device PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME smartport_bus_device COMMAND test_smartport_bus_device)
set_tests_properties(smartport_bus_device PROPERTIES TIMEOUT 10)


# ─── The //c's external 3.5", by the //c's own firmware ───────────────────
# A 32 KB //c talks to its rear-port drive as an intelligent SmartPort device
# over the IWM. IIcExternalSmartPort answers that bus for the slot-5 card's
# units, and Memory leaves the real $C500 page alone while it does. Pins:
# a 5.25" boot lists slot 5 next to slot 6; booting slot 5 brings up ProDOS
# off the 3.5"; an empty port is silence and changes nothing. Three full
# boots, hence `slow`. ROM/disk-gated: SKIPs cleanly.

add_executable(test_iic_external_smartport
    iic_external_smartport_test.cpp
    ${CMAKE_SOURCE_DIR}/src/IIcExternalSmartPort.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortBusDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/FloppySoundDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortCard.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortUnit.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPort35Unit.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHdvUnit.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_iic_external_smartport
    PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_iic_external_smartport PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_iic_external_smartport PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_iic_external_smartport PRIVATE winmm)
endif()
add_test(NAME iic_external_smartport
         COMMAND test_iic_external_smartport
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(iic_external_smartport PROPERTIES TIMEOUT 240 LABELS slow)

# ─── //c: a Disk II read after a SmartPort write ─────────────────────────
# a2filecmd (2026-09-16): on the `iic` preset a BASIC copy from the internal
# 5.25" to an HDV on the SmartPort stopped after 496 bytes with NO DEVICE
# CONNECTED. The //c's SmartPort firmware leaves drive 2 (the rear port)
# selected, ProDOS turns the motor on before re-selecting drive 1, and
# DiskIICard skipped its sequencer reset whenever the motor came on over an
# EMPTY drive (MAME resets whenever the drive exists). Real //c firmware,
# ProDOS 2.4.3 + BASIC.SYSTEM, the copied file checked byte for byte.
# Two full boots' worth of work, hence `slow`. ROM/disk-gated: SKIPs cleanly.

add_executable(test_iic_diskii_after_smartport
    iic_diskii_after_smartport_test.cpp
    ${CMAKE_SOURCE_DIR}/src/IIcExternalSmartPort.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortBusDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/FloppySoundDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortCard.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortUnit.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPort35Unit.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHdvUnit.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_iic_diskii_after_smartport
    PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_iic_diskii_after_smartport PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_iic_diskii_after_smartport PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_iic_diskii_after_smartport PRIVATE winmm)
endif()
add_test(NAME iic_diskii_after_smartport
         COMMAND test_iic_diskii_after_smartport
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(iic_diskii_after_smartport PROPERTIES
    TIMEOUT 900 LABELS slow SKIP_RETURN_CODE 77)



add_executable(test_iicplus_boot_trace EXCLUDE_FROM_ALL
    iicplus_boot_trace.cpp
    ${CMAKE_SOURCE_DIR}/src/SystemProfile.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/FloppySoundDevice.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_iicplus_boot_trace PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_iicplus_boot_trace PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_iicplus_boot_trace PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_iicplus_boot_trace PRIVATE winmm)
endif()

add_executable(test_iic_boot_trace
    iic_boot_trace.cpp
    ${CMAKE_SOURCE_DIR}/src/SystemProfile.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/FloppySoundDevice.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_iic_boot_trace PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_iic_boot_trace PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_iic_boot_trace PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_iic_boot_trace PRIVATE winmm)
endif()
add_test(NAME iic_boot_trace_smoke COMMAND test_iic_boot_trace)
set_tests_properties(iic_boot_trace_smoke PROPERTIES TIMEOUT 30)

add_executable(test_iic_nodisk_boot_trace
    iic_nodisk_boot_trace.cpp
    ${CMAKE_SOURCE_DIR}/src/SystemProfile.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/FloppySoundDevice.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_iic_nodisk_boot_trace PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_iic_nodisk_boot_trace PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_iic_nodisk_boot_trace PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_iic_nodisk_boot_trace PRIVATE winmm)
endif()
add_test(NAME iic_nodisk_boot_trace_smoke COMMAND test_iic_nodisk_boot_trace)
set_tests_properties(iic_nodisk_boot_trace_smoke PROPERTIES TIMEOUT 30)

add_executable(test_choplifter_iie_trace EXCLUDE_FROM_ALL
    choplifter_iie_trace.cpp
    ${CMAKE_SOURCE_DIR}/src/SystemProfile.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/FloppySoundDevice.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_choplifter_iie_trace PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_choplifter_iie_trace PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_choplifter_iie_trace PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_choplifter_iie_trace PRIVATE winmm)
endif()


# ─── Snapshot round-trip smoke test ───────────────────────────────────────
# Validates SnapshotIO end-to-end: writes a synthetic header + 2 sections,
# reads them back, asserts payloads match. Pure unit test — no Memory or
# M6502 needed.

add_executable(test_snapshot_io
    snapshot_io_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/SnapshotIO.cpp
)
target_include_directories(test_snapshot_io PRIVATE ${CMAKE_SOURCE_DIR}/src)

add_test(NAME snapshot_io_smoke COMMAND test_snapshot_io)
set_tests_properties(snapshot_io_smoke PROPERTIES TIMEOUT 5)


# ─── Snapshot in-memory backend round-trip (rewind Phase 0) ───────────────
# Pins SnapshotIO's std::vector backend: byte-for-byte parity with the file
# writer and faithful read-back. Pure unit test — SnapshotIO only. This is
# the storage primitive the rewind ring buffer is built on.
add_executable(test_snapshot_memory
    snapshot_memory_roundtrip_test.cpp
    ${CMAKE_SOURCE_DIR}/src/SnapshotIO.cpp
)
target_include_directories(test_snapshot_memory PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME snapshot_memory_roundtrip COMMAND test_snapshot_memory)
set_tests_properties(snapshot_memory_roundtrip PROPERTIES TIMEOUT 5)


# ─── Rewind ring buffer round-trip (rewind Phase 1) ───────────────────────
# Drives Memory + M6502 directly: capture→restore bit-for-bit, oldest-first
# eviction, and restoreToCycle() seek. Gate for RewindBuffer and the shared
# MachineSnapshot capture/restore sequence it rides on. (SnapshotIO.cpp,
# M6502.cpp, Memory.cpp come in via POM2_TEST_CORE_SOURCES — don't re-add.)
add_executable(test_rewind
    rewind_roundtrip_test.cpp
    ${CMAKE_SOURCE_DIR}/src/RewindBuffer.cpp
    ${CMAKE_SOURCE_DIR}/src/MachineSnapshot.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_rewind PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_rewind PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_rewind PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_rewind PRIVATE winmm)
endif()
add_test(NAME rewind_roundtrip COMMAND test_rewind)
set_tests_properties(rewind_roundtrip PROPERTIES TIMEOUT 5)


# ─── Snapshot identity guards (hunt #4: #13, #14, #29) ────────────────────
# The three defects a matching `snapshotMachineId` cannot catch, because it
# hashes the profile key alone: a RamWorks bank-count mismatch silently
# dropping up to 8 MB of aux, a 65C02 blob restored onto an NMOS core, and
# SnapshotIO's memory writer leaving the tail of a longer previous snapshot
# in a reused sink.
add_executable(test_snapshot_identity_guard
    snapshot_identity_guard_test.cpp
    ${CMAKE_SOURCE_DIR}/src/MachineSnapshot.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_snapshot_identity_guard PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_snapshot_identity_guard PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_snapshot_identity_guard PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_snapshot_identity_guard PRIVATE winmm)
endif()
add_test(NAME snapshot_identity_guard COMMAND test_snapshot_identity_guard)
set_tests_properties(snapshot_identity_guard PROPERTIES TIMEOUT 20)

# Durable snapshots must reject firmware/configuration mismatches before
# even reversible live-state validation, preserving DMA and video events.
add_executable(test_snapshot_environment
    snapshot_environment_test.cpp
    ${CMAKE_SOURCE_DIR}/src/MachineSnapshot.cpp
    ${CMAKE_SOURCE_DIR}/src/TranswarpCard.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_snapshot_environment PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_snapshot_environment PRIVATE ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_snapshot_environment PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_snapshot_environment PRIVATE winmm)
endif()
add_test(NAME snapshot_environment COMMAND test_snapshot_environment)
set_tests_properties(snapshot_environment PROPERTIES TIMEOUT 20)

add_executable(test_session_snapshot session_snapshot_test.cpp)
target_link_libraries(test_session_snapshot PRIVATE pom2_core_test)
add_test(NAME session_snapshot COMMAND test_session_snapshot)
set_tests_properties(session_snapshot PROPERTIES TIMEOUT 30)

add_executable(test_snapshot_preflight snapshot_preflight_test.cpp)
target_link_libraries(test_snapshot_preflight PRIVATE pom2_core_test)
add_test(NAME snapshot_preflight COMMAND test_snapshot_preflight)
set_tests_properties(snapshot_preflight PROPERTIES TIMEOUT 30)


# ─── Rewind delta codec + keyframes (rewind Phase 2) ──────────────────────
# Forces a small keyframe interval so reconstruction crosses keyframe
# boundaries; pins bit-exact restore of every frame, memory shrink vs
# all-keyframes, eviction-with-rebase, and truncateAfter().
add_executable(test_rewind_delta
    rewind_delta_test.cpp
    ${CMAKE_SOURCE_DIR}/src/RewindBuffer.cpp
    ${CMAKE_SOURCE_DIR}/src/MachineSnapshot.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_rewind_delta PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_rewind_delta PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_rewind_delta PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_rewind_delta PRIVATE winmm)
endif()
add_test(NAME rewind_delta COMMAND test_rewind_delta)
set_tests_properties(rewind_delta PROPERTIES TIMEOUT 5)


# ─── Rewind transport (rewind Phase 3, controller integration) ────────────
# Drives EmulationController's rewind transport against a real worker thread:
# begin-scrub parks the worker, parked = no new captures, seek restores exact
# state, seekToCycle lands right, resume truncates the future and runs on.
add_executable(test_rewind_transport
    rewind_transport_test.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryHeatmap.cpp
    ${CMAKE_SOURCE_DIR}/src/Disassembler6502.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController_Socket.cpp
    ${CMAKE_SOURCE_DIR}/src/ZipChip.cpp
    ${CMAKE_SOURCE_DIR}/src/FastChip.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController_Storage.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController_Clock.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController_TimeTravel.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController_Input.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController_Reset.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
    ${CMAKE_SOURCE_DIR}/src/BlockWriteBackExecutor.cpp
    ${CMAKE_SOURCE_DIR}/src/IIcExternalSmartPort.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortBusDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Debugger.cpp
    ${CMAKE_SOURCE_DIR}/src/OsCallTrace.cpp
    ${CMAKE_SOURCE_DIR}/src/OsCallTrace_Guest.cpp
    ${CMAKE_SOURCE_DIR}/src/RewindBuffer.cpp
    ${CMAKE_SOURCE_DIR}/src/MachineSnapshot.cpp
    ${CMAKE_SOURCE_DIR}/src/FloppySoundDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/PassportMidiCard.cpp
    ${CMAKE_SOURCE_DIR}/src/Mc6840Ptm.cpp
    ${CMAKE_SOURCE_DIR}/src/Mc6850Acia.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_rewind_transport PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${IMGUI_DIR})     # miniaudio.h location for FloppySoundDevice
if(UNIX AND NOT APPLE)
    target_link_libraries(test_rewind_transport PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_rewind_transport PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_rewind_transport PRIVATE winmm)
endif()
add_test(NAME rewind_transport COMMAND test_rewind_transport)
set_tests_properties(rewind_transport PROPERTIES TIMEOUT 90)

# ─── UI-thread ↔ CPU-worker contention (targeted TSan pass) ───────────────
# Drives the real worker while hammering it with MainWindow's exact input
# access disciplines (paddles under lockState, keyboard via kbMutex, Apple
# keys via atomics). Under -fsanitize=thread it flags any access that escapes
# those disciplines; otherwise it is a deadlock/liveness smoke test. Added to
# the nightly TSan matrix (ci.yml).
add_executable(test_ui_worker_contention
    ui_worker_contention_test.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController_Socket.cpp
    ${CMAKE_SOURCE_DIR}/src/ZipChip.cpp
    ${CMAKE_SOURCE_DIR}/src/FastChip.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController_Storage.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController_Clock.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController_TimeTravel.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController_Input.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController_Reset.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
    ${CMAKE_SOURCE_DIR}/src/BlockWriteBackExecutor.cpp
    ${CMAKE_SOURCE_DIR}/src/IIcExternalSmartPort.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortBusDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Debugger.cpp
    ${CMAKE_SOURCE_DIR}/src/OsCallTrace.cpp
    ${CMAKE_SOURCE_DIR}/src/OsCallTrace_Guest.cpp
    ${CMAKE_SOURCE_DIR}/src/RewindBuffer.cpp
    ${CMAKE_SOURCE_DIR}/src/MachineSnapshot.cpp
    ${CMAKE_SOURCE_DIR}/src/FloppySoundDevice.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_ui_worker_contention PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${IMGUI_DIR})     # miniaudio.h location for FloppySoundDevice
if(UNIX AND NOT APPLE)
    target_link_libraries(test_ui_worker_contention PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_ui_worker_contention PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_ui_worker_contention PRIVATE winmm)
endif()
add_test(NAME ui_worker_contention COMMAND test_ui_worker_contention)
set_tests_properties(ui_worker_contention PROPERTIES TIMEOUT 30 RUN_SERIAL TRUE)


# ─── Rewind slot-card state (rewind Phase 4) ──────────────────────────────
# Pins DiskIICard snapshot serialization + the MachineSnapshot SLOTn wiring:
# a driven Disk II's head/LSS state round-trips through a full-machine
# snapshot bit-exact, and foreign/short blobs are ignored.
add_executable(test_rewind_slot_state
    rewind_slot_state_test.cpp
    ${CMAKE_SOURCE_DIR}/src/MachineSnapshot.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/FloppySoundDevice.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_rewind_slot_state PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${IMGUI_DIR})     # miniaudio.h location for FloppySoundDevice
if(UNIX AND NOT APPLE)
    target_link_libraries(test_rewind_slot_state PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_rewind_slot_state PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_rewind_slot_state PRIVATE winmm)
endif()
add_test(NAME rewind_slot_state COMMAND test_rewind_slot_state)
set_tests_properties(rewind_slot_state PROPERTIES TIMEOUT 10)


# ─── Rewind audio-chip state (rewind Phase 4, audio) ──────────────────────
# Pins Mockingboard (6522 VIA + AY-3-8910) snapshot serialization through the
# SlotPeripheral hook: a driven card's chip state round-trips through a full
# machine snapshot bit-exact (so music survives a rewind), foreign blobs are
# ignored. Via6522/Ay3_8910 serialize is shared with PhasorCard.
add_executable(test_rewind_audio_state
    rewind_audio_state_test.cpp
    ${CMAKE_SOURCE_DIR}/src/MachineSnapshot.cpp
    ${CMAKE_SOURCE_DIR}/src/Mockingboard.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Formant.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Native.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263PhonemeData.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_rewind_audio_state PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${IMGUI_DIR})     # miniaudio.h location for the audio core
if(UNIX AND NOT APPLE)
    target_link_libraries(test_rewind_audio_state PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_rewind_audio_state PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_rewind_audio_state PRIVATE winmm)
endif()
add_test(NAME rewind_audio_state COMMAND test_rewind_audio_state)
set_tests_properties(rewind_audio_state PROPERTIES TIMEOUT 10)


# ─── Rewind disk-write undo (rewind Phase 6) ──────────────────────────────
# Pins that a disk write is reverted on a rewind: DiskImage media COW, and
# end-to-end through DiskIICard v2 + MachineSnapshot (write via the card, then
# restoring an earlier snapshot undoes it).
add_executable(test_rewind_disk_write
    rewind_disk_write_test.cpp
    ${CMAKE_SOURCE_DIR}/src/MachineSnapshot.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/FloppySoundDevice.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_rewind_disk_write PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${IMGUI_DIR})     # miniaudio.h location for FloppySoundDevice
if(UNIX AND NOT APPLE)
    target_link_libraries(test_rewind_disk_write PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_rewind_disk_write PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_rewind_disk_write PRIVATE winmm)
endif()
add_test(NAME rewind_disk_write COMMAND test_rewind_disk_write)
set_tests_properties(rewind_disk_write PROPERTIES TIMEOUT 10)


# ─── 3D voxel view — camera math (Phase 0) ────────────────────────────────
# Pins the column-major Mat4 (perspective/lookAt/multiply) + OrbitCamera that
# back the 3D voxel render. Pure CPU — the GL renderer itself is verified by
# running the app.
add_executable(test_voxel3d_math voxel3d_math_test.cpp)
target_include_directories(test_voxel3d_math PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME voxel3d_math COMMAND test_voxel3d_math)
set_tests_properties(voxel3d_math PROPERTIES TIMEOUT 5)


# ─── Slot bus dispatch smoke test ─────────────────────────────────────────
# Self-contained: SlotBus + a fake SlotPeripheral. Asserts the active-
# expansion-slot latching, $CFFF disable, and empty-slot open-bus reads.

add_executable(test_slot_bus
    slot_bus_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/SlotBus.cpp
)
target_include_directories(test_slot_bus PRIVATE ${CMAKE_SOURCE_DIR}/src)

add_test(NAME slot_bus_smoke COMMAND test_slot_bus)
set_tests_properties(slot_bus_smoke PROPERTIES TIMEOUT 5)


# ─── SlotPeripheral IRQ-line smoke test ───────────────────────────────────
# Pins the assertIrq() contract: plug-time slot wiring, idempotent edges,
# auto-release on unplug / re-plug / clear. Standalone (SlotBus only).

add_executable(test_slot_peripheral_irq
    slot_peripheral_irq_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/SlotBus.cpp
)
target_include_directories(test_slot_peripheral_irq PRIVATE ${CMAKE_SOURCE_DIR}/src)

add_test(NAME slot_peripheral_irq_smoke COMMAND test_slot_peripheral_irq)
set_tests_properties(slot_peripheral_irq_smoke PROPERTIES TIMEOUT 5)


# ─── Paste pipeline smoke test ────────────────────────────────────────────
# Pins line-ending normalisation, control-byte filtering, 7-bit strip,
# the strobe-driven queue drain, and the kPasteMaxChars cap.
add_executable(test_paste
    paste_smoke_test.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_paste PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_paste PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_paste PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_paste PRIVATE winmm)
endif()

add_test(NAME paste_smoke COMMAND test_paste)
set_tests_properties(paste_smoke PROPERTIES TIMEOUT 5)


# ─── Language Card bank-switching smoke test ──────────────────────────────
# Pins the 16 KB Apple II/II+ Language Card overlay at $D000-$FFFF. This is
# required by ProDOS and hard-disk titles such as Total Replay.
add_executable(test_language_card
    language_card_smoke_test.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_language_card PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_language_card PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_language_card PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_language_card PRIVATE winmm)
endif()

add_test(NAME language_card_smoke COMMAND test_language_card)
set_tests_properties(language_card_smoke PROPERTIES TIMEOUT 5)


# ─── ATA/IDE taskfile core (AtaBlockDevice) unit test ─────────────────────
# Pure-logic pin (no ROM): IDENTIFY capacity, single/multi-sector READ/WRITE,
# sector-count==0 ⇒ 256, DRQ flow. Foundation for the MAME-faithful CffaCard.
add_executable(test_ata_block_device
    ata_block_device_test.cpp
    ${CMAKE_SOURCE_DIR}/src/AtaBlockDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
)
target_include_directories(test_ata_block_device PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_ata_block_device PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
add_test(NAME ata_block_device COMMAND test_ata_block_device)
set_tests_properties(ata_block_device PROPERTIES TIMEOUT 5)


# ─── CFFA 2.0 (MAME-faithful IDE) card smoke test ─────────────────────────
# Drives the real firmware ROM's card view through Memory: slot-ROM signature
# + $C0nX→ATA decode (READ/WRITE round-trip). ROM-gated (SKIPs without the
# firmware dump). Full boot parity = MAME oracle `apple2ee -sl7 cffa2`.
add_executable(test_cffa_card
    cffa_card_smoke_test.cpp
    ${POM2_TEST_CORE_SOURCES}
    ${CMAKE_SOURCE_DIR}/src/CffaCard.cpp
    ${CMAKE_SOURCE_DIR}/src/AtaBlockDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
)
target_include_directories(test_cffa_card PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_cffa_card PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_cffa_card PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_cffa_card PRIVATE winmm)
endif()
add_test(NAME cffa_card_smoke COMMAND test_cffa_card)
set_tests_properties(cffa_card_smoke PROPERTIES TIMEOUT 5)


# ─── ProDOS HDV block-device card smoke test ──────────────────────────────
# Pins the slot-5 block-device ROM signature and the $C0D0-$C0D2 block read
# protocol used by the embedded ProDOS driver.
# ─── StorageCoordinator: the settings round-trip across a slot rebuild ───
# Its first tests. 1640 lines of pure logic deciding which disk goes where and
# what gets written to state.cfg, reachable only through a UI panel — so the
# one place a mistake shows up is a user's lost mount or lost write-back.
add_executable(test_storage_rebuild_persist
    storage_rebuild_persist_test.cpp
    ${POM2_TEST_CORE_SOURCES}
    # The pure half of the coordinator (TODO G5-4): capture + persist, and
    # the cards they inspect. No StorageCoordinator.cpp, no
    # EmulationController — it used to drag both, for a settings round-trip.
    ${CMAKE_SOURCE_DIR}/src/StorageCoordinator_Persist.cpp
    ${CMAKE_SOURCE_DIR}/src/Settings.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/FloppySoundDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHardDiskCard.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
    ${CMAKE_SOURCE_DIR}/src/CffaCard.cpp
    ${CMAKE_SOURCE_DIR}/src/AtaBlockDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortCard.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortUnit.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPort35Unit.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHdvUnit.cpp
)
target_include_directories(test_storage_rebuild_persist PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${IMGUI_DIR})     # miniaudio.h location for FloppySoundDevice
if(UNIX AND NOT APPLE)
    target_link_libraries(test_storage_rebuild_persist PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_storage_rebuild_persist PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_storage_rebuild_persist PRIVATE winmm)
endif()
add_test(NAME storage_rebuild_persist COMMAND test_storage_rebuild_persist)
set_tests_properties(storage_rebuild_persist PROPERTIES TIMEOUT 10)

# ─── HDV register-level contract (DEV.md § Register-level contract) ───────
# The card is POM2's own invention, so the written contract is the reference.
# This pins its clauses, the negative ones above all.
add_executable(test_hdv_register_contract
    hdv_register_contract_test.cpp
    ${POM2_TEST_CORE_SOURCES}
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHardDiskCard.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
)
target_include_directories(test_hdv_register_contract PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_hdv_register_contract PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_hdv_register_contract PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_hdv_register_contract PRIVATE winmm)
endif()
add_test(NAME hdv_register_contract COMMAND test_hdv_register_contract)
set_tests_properties(hdv_register_contract PROPERTIES TIMEOUT 20)

add_executable(test_hdv_card
    hdv_card_smoke_test.cpp
    ${POM2_TEST_CORE_SOURCES}
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHardDiskCard.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
)
target_include_directories(test_hdv_card PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_hdv_card PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_hdv_card PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_hdv_card PRIVATE winmm)
endif()

add_test(NAME hdv_card_smoke COMMAND test_hdv_card)
set_tests_properties(hdv_card_smoke PROPERTIES TIMEOUT 5)


# ─── HDV mass-storage smoke test ──────────────────────────────────────────
# Pins the 32 MB ProDOS gaps: capacity boundary (65536 ok / 65537 reject /
# ragged reject), 16-bit block addressing (high block selector $C0D1), and
# .2mg with a data offset != 64. (Header/trailer/WP write-back coverage
# lives in test_hdv_writeback.)
add_executable(test_hdv_mass_storage
    hdv_mass_storage_smoke_test.cpp
    ${POM2_TEST_CORE_SOURCES}
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHardDiskCard.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
)
target_include_directories(test_hdv_mass_storage PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_hdv_mass_storage PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_hdv_mass_storage PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_hdv_mass_storage PRIVATE winmm)
endif()

add_test(NAME hdv_mass_storage_smoke COMMAND test_hdv_mass_storage)
set_tests_properties(hdv_mass_storage_smoke PROPERTIES TIMEOUT 10)


# ─── HDV write-back smoke test ────────────────────────────────────────────
# Pins .hdv plain round-trip, .2mg header preservation (incl. trailing
# comment chunk), 2MG WP flag honoured even with user opt-in, and opt-in
# default off (writes to a non-write-back card silently dropped, file
# untouched on eject).
# ─── Media write by default (policy, 2026-09-08) ────────────────────────
# A peripheral writes unless the user protects it, and the protection is a
# visible, editable toggle in every media panel. Pins the default at every
# storage leaf the panels reach.
add_executable(test_media_write_default
    media_write_default_test.cpp
    ${POM2_TEST_CORE_SOURCES}
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHardDiskCard.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
)
target_include_directories(test_media_write_default PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_media_write_default PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_media_write_default PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_media_write_default PRIVATE winmm)
endif()
add_test(NAME media_write_default COMMAND test_media_write_default)

add_executable(test_hdv_writeback
    hdv_writeback_smoke_test.cpp
    ${POM2_TEST_CORE_SOURCES}
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHardDiskCard.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
)
target_include_directories(test_hdv_writeback PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_hdv_writeback PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_hdv_writeback PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_hdv_writeback PRIVATE winmm)
endif()

add_test(NAME hdv_writeback_smoke COMMAND test_hdv_writeback)
set_tests_properties(hdv_writeback_smoke PROPERTIES TIMEOUT 5)


# ─── HDV RAM-writable smoke test ──────────────────────────────────────────
# Pins the Nox-Archaist crash fix: a hard disk with no medium WP flag is a
# read/write volume to ProDOS (status $Cn03 bit6 clear) even with write-back
# off; RAM writes round-trip; host file untouched. A 2MG header WP flag is
# still honoured (status bit6 set, writes dropped).
add_executable(test_hdv_ram_writable
    hdv_ram_writable_smoke_test.cpp
    ${POM2_TEST_CORE_SOURCES}
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHardDiskCard.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
)
target_include_directories(test_hdv_ram_writable PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_hdv_ram_writable PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_hdv_ram_writable PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_hdv_ram_writable PRIVATE winmm)
endif()

add_test(NAME hdv_ram_writable_smoke COMMAND test_hdv_ram_writable)
set_tests_properties(hdv_ram_writable_smoke PROPERTIES TIMEOUT 5)


# ─── //e auxiliary-memory paging conformance ──────────────────────────────
# Pins POM2's //e MMU bank selection (RAMRD/RAMWRT/80STORE/PAGE2/HIRES/ALTZP
# across all address ranges + write-only paging switches) against documented
# Apple //e behaviour. Motivated by the Nox Archaist city-entry freeze.
add_executable(test_iie_aux_paging
    iie_aux_paging_conformance_test.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_iie_aux_paging PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_iie_aux_paging PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_iie_aux_paging PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_iie_aux_paging PRIVATE winmm)
endif()

add_test(NAME iie_aux_paging_conformance COMMAND test_iie_aux_paging)
set_tests_properties(iie_aux_paging_conformance PROPERTIES TIMEOUT 5)


# ─── //e Language-Card write-enable conformance (MAME lc_update parity) ────
# Pins the $C08x prewrite/write-enable state machine to MAME apple2e.cpp
# lc_update. Regression guard for the Nox Archaist crash (dropped LC RAM
# writes from a non-sticky write-enable).
add_executable(test_iie_langcard_we
    iie_langcard_writeenable_smoke_test.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_iie_langcard_we PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_iie_langcard_we PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_iie_langcard_we PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_iie_langcard_we PRIVATE winmm)
endif()

add_test(NAME iie_langcard_writeenable COMMAND test_iie_langcard_we)
set_tests_properties(iie_langcard_writeenable PROPERTIES TIMEOUT 5)


# ─── ProDOS host-folder volume synthesizer smoke test ─────────────────────
# Builds a synthetic ProDOS volume from a temp folder of host files.
# Pins: volume header bytes (storage_type, name, file_count, total_blocks),
# file entry bytes for both seedling and sapling files, sapling index
# block layout, and round-trip data integrity (first block of a sapling
# file matches the first 512 bytes of the host file).
add_executable(test_prodos_volume
    prodos_volume_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
)
target_include_directories(test_prodos_volume PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(test_prodos_volume PRIVATE Threads::Threads)

add_test(NAME prodos_volume_smoke COMMAND test_prodos_volume)
set_tests_properties(prodos_volume_smoke PROPERTIES TIMEOUT 5)

# A guest name that starts with a period (A2osX's /ROOT/.PROFILE) leaves the
# host folder under the CiderPress %xx escape and comes back intact; nothing
# that starts with a dot is created on the host.
add_executable(test_prodos_dot_names
    prodos_dot_names_test.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
)
target_include_directories(test_prodos_dot_names PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(test_prodos_dot_names PRIVATE Threads::Threads)

add_test(NAME prodos_dot_names COMMAND test_prodos_dot_names)
set_tests_properties(prodos_dot_names PROPERTIES TIMEOUT 5)

# ─── ProDOS, in place (ProDOSDiskFs.h — pom2_prodos's library) ────────────
# format / write / read / remove / mkdir on a volume image, every structure as
# the Technical Reference defines it (its § B.3.1 worked example is reproduced
# block for block). The second opinion is POM2's OTHER ProDOS code: every
# volume built here is decoded by decodeVolumeToFolder and compared, and a
# volume built by buildVolumeFromFolder is opened, changed in place and decoded
# again. Hostile images (1800 of them) must be refused or bounded, and a
# refused change must leave the image byte-identical.
add_executable(test_prodos_disk_fs
    prodos_disk_fs_test.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSDiskFs.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
)
target_include_directories(test_prodos_disk_fs PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(test_prodos_disk_fs PRIVATE Threads::Threads)
add_test(NAME prodos_disk_fs COMMAND test_prodos_disk_fs)
set_tests_properties(prodos_disk_fs PROPERTIES TIMEOUT 60)

# ─── pom2_prodos on a .2mg (ProDOSImageFile.h) ────────────────────────────
# A file written inside a 2IMG lands in its payload while the header and the
# comment chunk come back byte for byte; DOS-order 2IMG both ways; nibble,
# damaged and cut ones refused; the lock bit; Sweet-16's zero length.
add_executable(test_prodos_image_file
    prodos_image_file_test.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSImageFile.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSDiskFs.cpp
)
target_include_directories(test_prodos_image_file PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME prodos_image_file COMMAND test_prodos_image_file)
set_tests_properties(prodos_image_file PROPERTIES TIMEOUT 30)

# ─── A failed host-folder write-back must not freeze what it wrote ────────
# decodeVolumeToFolder stops at the first I/O error, so a failed pass leaves
# part of the tree rewritten — and if the volume's mount stamp does not cover
# those files, preserveNewerThan reads POM2's own output as a host edit on the
# retry and discards every later guest save. Pins both halves: the stamp is
# published on the failure path, and every file the decode writes carries it
# exactly, so the test does not depend on how the host's clock and its
# filesystem's timestamps happen to line up (bug hunt 4 #4 — the first attempt
# passed on macOS and failed on Linux for precisely that reason).
add_executable(test_prodos_synth_failed_flush
    prodos_synth_failed_flush_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
)
target_include_directories(test_prodos_synth_failed_flush
    PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME prodos_synth_failed_flush COMMAND test_prodos_synth_failed_flush)
set_tests_properties(prodos_synth_failed_flush PROPERTIES TIMEOUT 20)

# ─── Settings key=value round-trip (#-in-value, newline, backslash) ───────
add_executable(test_settings_roundtrip
    settings_roundtrip_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Settings.cpp
    ${CMAKE_SOURCE_DIR}/src/ResourcePaths.cpp
)
target_include_directories(test_settings_roundtrip PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(test_settings_roundtrip PRIVATE Threads::Threads)
add_test(NAME settings_roundtrip COMMAND test_settings_roundtrip)
set_tests_properties(settings_roundtrip PROPERTIES TIMEOUT 5)

# ─── Configuration profiles: replace a saved one, the built-in ones ──────────
add_executable(test_config_profile_store
    config_profile_store_test.cpp
    ${CMAKE_SOURCE_DIR}/src/ConfigProfileStore.cpp
    ${CMAKE_SOURCE_DIR}/src/Settings.cpp
    ${CMAKE_SOURCE_DIR}/src/SystemProfile.cpp
    ${CMAKE_SOURCE_DIR}/src/ResourcePaths.cpp
)
target_include_directories(test_config_profile_store PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME config_profile_store COMMAND test_config_profile_store)
set_tests_properties(config_profile_store PROPERTIES TIMEOUT 10)

# ─── ProDOS synth write-back path-traversal guard ─────────────────────────
add_executable(test_prodos_decode_safety
    prodos_decode_safety_test.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
)
target_include_directories(test_prodos_decode_safety PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME prodos_decode_safety COMMAND test_prodos_decode_safety)
set_tests_properties(prodos_decode_safety PROPERTIES TIMEOUT 60)

# ─── SpeakerDevice overflow parity (drop toggles in pairs) ────────────────
add_executable(test_speaker_overflow
    speaker_overflow_test.cpp
    ${CMAKE_SOURCE_DIR}/src/SpeakerDevice.cpp
)
target_include_directories(test_speaker_overflow PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_speaker_overflow PRIVATE ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_speaker_overflow PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_speaker_overflow PRIVATE winmm)
endif()
add_test(NAME speaker_overflow COMMAND test_speaker_overflow)
# 20 s, not 5: the reset()-vs-render generation check races a real audio
# thread against 20 000 reset bursts.
set_tests_properties(speaker_overflow PROPERTIES TIMEOUT 20)


# ─── VBL ($C019) scanline-accurate smoke test ─────────────────────────────
# Pins the 262-scanline × 65-cycle frame model, the bit-7 polarity (HIGH
# during active video 0..191, LOW during VBL 192..261), and the IIe VBL
# IRQ mask plumbing via $C05A/$C05B + clear-on-$C019-read.
add_executable(test_vbl
    vbl_smoke_test.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_vbl PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_vbl PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_vbl PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_vbl PRIVATE winmm)
endif()

add_test(NAME vbl_smoke COMMAND test_vbl)
set_tests_properties(vbl_smoke PROPERTIES TIMEOUT 5)


# ─── IRQ aggregator smoke test ────────────────────────────────────────────
# Pins the wire-OR semantics of `M6502::setIrqLine(sourceId, asserted)`:
# multiple sources can assert in parallel; releasing one does NOT drop
# the line while another is still asserting; legacy `setIRQ(int)` lives
# on its own back-compat source bit and coexists.
add_executable(test_irq_aggregator
    irq_aggregator_smoke_test.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_irq_aggregator PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_irq_aggregator PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_irq_aggregator PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_irq_aggregator PRIVATE winmm)
endif()

add_test(NAME irq_aggregator_smoke COMMAND test_irq_aggregator)
set_tests_properties(irq_aggregator_smoke PROPERTIES TIMEOUT 5)


# ─── Speaker 1-bit synthesis smoke test ───────────────────────────────────
# Self-contained: SpeakerDevice only. Pins silence-default, square-wave
# reconstruction at 1 kHz toggle rate, reset, and mute behaviour.
add_executable(test_speaker
    speaker_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/SpeakerDevice.cpp
)
target_include_directories(test_speaker PRIVATE ${CMAKE_SOURCE_DIR}/src)

add_test(NAME speaker_smoke COMMAND test_speaker)
set_tests_properties(speaker_smoke PROPERTIES TIMEOUT 5)

add_executable(test_sfx_asm_export
    sfx_asm_export_test.cpp
    ${CMAKE_SOURCE_DIR}/src/sfxbeep/SfxAsmExport.cpp)
target_include_directories(test_sfx_asm_export PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME sfx_asm_export COMMAND test_sfx_asm_export)

add_executable(test_speaker_audio_quality
    speaker_audio_quality_test.cpp
    ${CMAKE_SOURCE_DIR}/src/SpeakerDevice.cpp
)
target_include_directories(test_speaker_audio_quality PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME speaker_audio_quality COMMAND test_speaker_audio_quality)
set_tests_properties(speaker_audio_quality PROPERTIES TIMEOUT 5)


# ─── FloppySoundDevice (MAME-port head-step/motor sounds) ─────────────────
# Self-contained — links FloppySoundDevice + AudioDevice (for the
# MINIAUDIO_IMPLEMENTATION translation unit, since FloppySoundDevice's
# WAV decoder reuses miniaudio's ma_decoder). Runs from build/ so the
# probed sample dir (roms/floppy_samples) resolves to ../roms/...
add_executable(test_floppy_sound
    floppy_sound_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/FloppySoundDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/AudioDevice.cpp
)
target_include_directories(test_floppy_sound PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${IMGUI_DIR}     # miniaudio.h sits next to stb_vorbis.c in third_party/
)
# The samples are TRACKED: found from the source tree, whatever the cwd.
target_compile_definitions(test_floppy_sound PRIVATE
    POM2_TEST_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
if(UNIX AND NOT APPLE)
    target_link_libraries(test_floppy_sound PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_floppy_sound PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_floppy_sound PRIVATE winmm)
endif()
add_test(NAME floppy_sound_smoke
    COMMAND test_floppy_sound
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(floppy_sound_smoke PROPERTIES TIMEOUT 10)

# Virtual ][ mechanical bank. Synthesised stand-ins — the commercial
# recordings are not in the tree. Links AudioDevice for miniaudio's decoder.
add_executable(test_virtual_ii_sound
    virtual_ii_sound_test.cpp
    ${CMAKE_SOURCE_DIR}/src/FloppySoundDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/PrinterSoundDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/AudioDevice.cpp
)
target_include_directories(test_virtual_ii_sound PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${IMGUI_DIR}
)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_virtual_ii_sound PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_virtual_ii_sound PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_virtual_ii_sound PRIVATE winmm)
endif()
add_test(NAME virtual_ii_sound
    COMMAND test_virtual_ii_sound
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(virtual_ii_sound PROPERTIES TIMEOUT 20)

# ─── Printer grain scheduler: a burst must THIN, not STACK ───────────────
# Bug hunt #13. `schedule()` clamped its cursor onto the kMaxAheadSeconds cap
# while the drop gate was strictly greater, so once a burst reached the cap
# every later grain was placed on the identical frame and their attacks
# summed. One carriageReturn(8.0) parked the cursor there (its spacing is the
# 0.53 s sweep) and the line that followed it inside one ImageWriter tick
# produced a 0.26 full-scale single-frame step at the default volume — 2.6x
# AudioSource::kClickThreshold, the bar the Audio panel's own crackle
# detector uses.
add_executable(test_printer_grain_pileup
    printer_grain_pileup_test.cpp
    ${CMAKE_SOURCE_DIR}/src/PrinterSoundDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/AudioDevice.cpp
)
target_include_directories(test_printer_grain_pileup PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_printer_grain_pileup PRIVATE Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_printer_grain_pileup PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
add_test(NAME printer_grain_pileup COMMAND test_printer_grain_pileup
    WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
set_tests_properties(printer_grain_pileup PROPERTIES TIMEOUT 30)

# ─── Paper tray ownership (bug hunt #15) ─────────────────────────────────
# Who may put a sheet in the tray. "Clear all" must empty it (it used to eject
# the platen's sheet back into the stack it had just cleared, and the odometer
# bump then archived that sheet to the durable print history); and a form feed
# in the BYTE STREAM ejects on every head, while the front-panel button keeps a
# blank sheet on the platen — the ESC/P and Diablo parsers used to route the
# guest's $0C through the panel's rule.
add_executable(test_printer_paper_tray
    printer_paper_tray_test.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_CustomChars.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_EscP.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_Paper.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_LineBuffer.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_Panel.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_CItoh.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_Diablo.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrFont.cpp
)
target_include_directories(test_printer_paper_tray PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_printer_paper_tray PRIVATE Threads::Threads m)
endif()
add_test(NAME printer_paper_tray COMMAND test_printer_paper_tray
    WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
set_tests_properties(printer_paper_tray PROPERTIES TIMEOUT 20)

# The printer sound must not crackle (A2 File Cmd report, 2026-09-09).
add_executable(test_printer_sound_crackle
    printer_sound_crackle_test.cpp
    ${CMAKE_SOURCE_DIR}/src/PrinterSoundDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/AudioDevice.cpp
)
target_include_directories(test_printer_sound_crackle PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(APPLE)
    target_link_libraries(test_printer_sound_crackle PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
add_test(NAME printer_sound_crackle COMMAND test_printer_sound_crackle)
set_tests_properties(printer_sound_crackle PROPERTIES TIMEOUT 60)

# The floppy sounds must not crackle (A2 File Cmd report, 2026-09-08): loop
# wraps, retriggered clicks and seek-sample switches, measured as output
# discontinuities against the samples' own largest internal step.
add_executable(test_floppy_sound_crackle
    floppy_sound_crackle_test.cpp
    ${CMAKE_SOURCE_DIR}/src/FloppySoundDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/AudioDevice.cpp
)
target_include_directories(test_floppy_sound_crackle PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${IMGUI_DIR}
)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_floppy_sound_crackle PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_floppy_sound_crackle PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_floppy_sound_crackle PRIVATE winmm)
endif()
add_test(NAME floppy_sound_crackle COMMAND test_floppy_sound_crackle
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(floppy_sound_crackle PROPERTIES TIMEOUT 60 SKIP_RETURN_CODE 77)


# ─── AudioDevice + dual FloppySoundDevice mixer smoke test ───────────────
# Pins (a) two FloppySoundDevice instances coexisting with different
# form factors (regression for the single-bank limitation that left the
# 3.5" SmartPort silent before the split), and (b) the AudioDevice
# master volume / master mute applying post-mix.
add_executable(test_audio_mixer
    audio_mixer_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/FloppySoundDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/AudioDevice.cpp
)
target_include_directories(test_audio_mixer PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${IMGUI_DIR}
)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_audio_mixer PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_audio_mixer PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_audio_mixer PRIVATE winmm)
endif()
add_test(NAME audio_mixer_smoke
    COMMAND test_audio_mixer
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(audio_mixer_smoke PROPERTIES TIMEOUT 10)

add_executable(test_media_panel_paths media_panel_paths_test.cpp)
target_include_directories(test_media_panel_paths PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME media_panel_paths COMMAND test_media_panel_paths)

add_executable(test_toolbar_clock toolbar_clock_test.cpp)
target_include_directories(test_toolbar_clock PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME toolbar_clock COMMAND test_toolbar_clock)

# ─── CrtPresets: the glass settings per monitor (preset + sparse overrides) ──
# Pure policy: presets are POM2's defaults (plus a glow on monochrome), one
# override moves one field of one monitor, keys are distinct, ranges clamp.
add_executable(test_crt_presets crt_presets_test.cpp)
target_include_directories(test_crt_presets PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME crt_presets COMMAND test_crt_presets)
set_tests_properties(crt_presets PROPERTIES TIMEOUT 10)

# ─── CrtPanelPolicy: which CRT Settings control acts on which display mode ──
# Pure policy (the window's layout per display mode, machine and glass
# state). `crt_panel_wiring` measures the renderer against the same table.
add_executable(test_crt_panel_policy crt_panel_policy_test.cpp)
target_include_directories(test_crt_panel_policy PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME crt_panel_policy COMMAND test_crt_panel_policy)
set_tests_properties(crt_panel_policy PROPERTIES TIMEOUT 10)

# ─── AudioDeviceWatch: when a lost or changed output device is re-opened ─────
# Pure policy (rerouted / stopped / stalled, the back-off, what must not
# trigger) — no audio device, no source file.
add_executable(test_audio_device_watch audio_device_watch_test.cpp)
target_include_directories(test_audio_device_watch PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME audio_device_watch COMMAND test_audio_device_watch)
set_tests_properties(audio_device_watch PROPERTIES TIMEOUT 10)

# Wide at start-up, then adjusted (AudioWarmup.h), and the speaker lead's
# upkeep a real-time host turns on.
add_executable(test_audio_warmup audio_warmup_test.cpp ${CMAKE_SOURCE_DIR}/src/SpeakerDevice.cpp)
target_include_directories(test_audio_warmup PRIVATE ${CMAKE_SOURCE_DIR}/src)
find_package(Threads REQUIRED)
target_link_libraries(test_audio_warmup PRIVATE Threads::Threads)
add_test(NAME audio_warmup COMMAND test_audio_warmup)
set_tests_properties(audio_warmup PROPERTIES TIMEOUT 20)

# ─── The buffer ladder's state (AudioBufferLadder.h) ──────────────────────
# The climb, the learned rung, the pin and the browser's one climb per load,
# driven by a fake clock and counter. Before this file the state lived in
# AudioCoordinator behind the real device, and no test reached it (2026-11-01
# mutation audit).
add_executable(test_audio_buffer_ladder audio_buffer_ladder_test.cpp)
target_include_directories(test_audio_buffer_ladder PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME audio_buffer_ladder COMMAND test_audio_buffer_ladder)
set_tests_properties(audio_buffer_ladder PROPERTIES TIMEOUT 10)


# ─── Host audio device buffer ladder ──────────────────────────────────────
# AudioBufferPolicy.h (the rungs, the late-callback rule, the climb) and
# AudioDevice::reconfigurePeriod (a hot re-open that keeps the sources and
# re-tells them the rate). The Raspberry Pi and the phone-browser crackle of
# 2026-11-01: a 16 ms device buffer the host could not keep fed.
add_executable(test_audio_buffer_policy
    audio_buffer_policy_test.cpp
    ${CMAKE_SOURCE_DIR}/src/AudioDevice.cpp
)
target_include_directories(test_audio_buffer_policy PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${IMGUI_DIR}
)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_audio_buffer_policy PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_audio_buffer_policy PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_audio_buffer_policy PRIVATE winmm)
endif()
add_test(NAME audio_buffer_policy
    COMMAND test_audio_buffer_policy
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(audio_buffer_policy PROPERTIES TIMEOUT 20)


# ─── HGR NTSC artifact rendering smoke test ───────────────────────────────
# Pins the LUT corners (black byte, all-on byte, isolated bit per palette
# pair × parity), the inter-byte white-bleed seam fix-up, and the glow
# pass-through invariant.
add_executable(test_hgr_render
    hgr_render_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_ChatMauve.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Beam.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_LoRes7M.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Burst.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_OeDemod.cpp
    ${CMAKE_SOURCE_DIR}/src/ColourBurst.cpp
    ${CMAKE_SOURCE_DIR}/src/PalColourEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/BurstMonitor.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleWinNtsc.cpp
    ${CMAKE_SOURCE_DIR}/src/LeChatMauveCard.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_hgr_render PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_hgr_render PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_hgr_render PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_hgr_render PRIVATE winmm)
endif()

add_test(NAME hgr_render_smoke COMMAND test_hgr_render)
set_tests_properties(hgr_render_smoke PROPERTIES TIMEOUT 5)

# AppleWinNtsc CPU NTSC smoke test. No Apple II ROM or Memory needed —
# the test feeds synthetic bitstreams straight into AppleWinNtsc.
add_executable(test_applewin_ntsc
    applewin_ntsc_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleWinNtsc.cpp
)
target_include_directories(test_applewin_ntsc PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME applewin_ntsc_smoke COMMAND test_applewin_ntsc)
set_tests_properties(applewin_ntsc_smoke PROPERTIES TIMEOUT 5)

# The AppleWin port's tables, byte for byte against AppleWin's own (FNV-1a of
# each table at the pin), and where its decoded picture lands against the
# dot stream (AppleWinNtsc::kLead). No ROM, no Memory.
add_executable(test_applewin_ntsc_tables
    applewin_ntsc_tables_test.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleWinNtsc.cpp
)
target_include_directories(test_applewin_ntsc_tables PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME applewin_ntsc_tables COMMAND test_applewin_ntsc_tables)
set_tests_properties(applewin_ntsc_tables PROPERTIES TIMEOUT 10)


# ─── Le Chat Mauve RGB card smoke test ────────────────────────────────────
# Pins the FIFO clocking (Arlequin AN3+80COL sequence), the direct-from-
# byte ChatMauveRGB HGR decode (no MAME bit-doubler / half-dot delay /
# 7-bit LUT), the BW560 strict-monochrome path, the 16-colour lo-res
# palette with two distinct grays, and the silent NTSC fallback when the
# card is absent. Gate for any change to LeChatMauveCard.cpp or the
# ChatMauveRGB branches in Apple2Display.cpp.

add_executable(test_le_chat_mauve
    le_chat_mauve_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_ChatMauve.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Beam.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_LoRes7M.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Burst.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_OeDemod.cpp
    ${CMAKE_SOURCE_DIR}/src/ColourBurst.cpp
    ${CMAKE_SOURCE_DIR}/src/PalColourEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/BurstMonitor.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleWinNtsc.cpp
    ${CMAKE_SOURCE_DIR}/src/LeChatMauveCard.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_le_chat_mauve PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_le_chat_mauve PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_le_chat_mauve PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_le_chat_mauve PRIVATE winmm)
endif()

add_test(NAME le_chat_mauve_smoke COMMAND test_le_chat_mauve)
set_tests_properties(le_chat_mauve_smoke PROPERTIES TIMEOUT 5)

# Chat Mauve mode-latch beam split (plan P6, first rung): a mid-frame
# $C05E/$C05F reclock renders each band with the latch of its own moment —
# COL140 top / BW560 bottom in one frame, both directions, plus the
# no-clock regression guard.
add_executable(test_chatmauve_latch_split
    chatmauve_latch_split_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_ChatMauve.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Beam.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_LoRes7M.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Burst.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_OeDemod.cpp
    ${CMAKE_SOURCE_DIR}/src/ColourBurst.cpp
    ${CMAKE_SOURCE_DIR}/src/PalColourEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/BurstMonitor.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleWinNtsc.cpp
    ${CMAKE_SOURCE_DIR}/src/LeChatMauveCard.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_chatmauve_latch_split PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_chatmauve_latch_split PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_chatmauve_latch_split PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_chatmauve_latch_split PRIVATE winmm)
endif()
add_test(NAME chatmauve_latch_split COMMAND test_chatmauve_latch_split)
set_tests_properties(chatmauve_latch_split PROPERTIES TIMEOUT 10)

# Le Chat Mauve dot rules (docs/chatmauve_plan.md P1): the LCM HGR rule and
# the mixed-DHGR boundary rules against ports of AppleWin RGBMonitor.cpp
# `UpdateHiResRGBCell` / `UpdateDHiResCellRGB` (validated on a real //c
# adapter), the three named boundary cases dot by dot, COL140 unchanged vs
# the MAME window it replaced, and the per-variant latch fallbacks.
add_executable(test_chatmauve_dot_rules
    chatmauve_dot_rules_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_ChatMauve.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Beam.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_LoRes7M.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Burst.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_OeDemod.cpp
    ${CMAKE_SOURCE_DIR}/src/ColourBurst.cpp
    ${CMAKE_SOURCE_DIR}/src/PalColourEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/BurstMonitor.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleWinNtsc.cpp
    ${CMAKE_SOURCE_DIR}/src/LeChatMauveCard.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_chatmauve_dot_rules PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_chatmauve_dot_rules PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_chatmauve_dot_rules PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_chatmauve_dot_rules PRIVATE winmm)
endif()
add_test(NAME chatmauve_dot_rules COMMAND test_chatmauve_dot_rules)
set_tests_properties(chatmauve_dot_rules PROPERTIES TIMEOUT 30)


# ─── DiskImage GCR round-trip smoke test ──────────────────────────────────
# Builds a synthetic .dsk, nibblizes it via DiskImage, then walks the
# track-0 buffer with the same GCR decode logic the Disk II controller's
# RWTS uses on read-back. Pins both 4-and-4 address-field encoding and
# 6-and-2 data-field encoding (incl. low2-reverse + bit-pair-swap). This
# is the gate for any change to DiskImage.cpp's encoder.

add_executable(test_disk_image
    disk_image_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
)
target_include_directories(test_disk_image PRIVATE ${CMAKE_SOURCE_DIR}/src)

add_test(NAME disk_image_smoke COMMAND test_disk_image)
set_tests_properties(disk_image_smoke PROPERTIES TIMEOUT 5)

# ─── Disk II physical write-protect (WP medium never mutated) ──────────────
add_executable(test_disk_wp
    disk_wp_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
)
target_include_directories(test_disk_wp PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME disk_wp COMMAND test_disk_wp)
set_tests_properties(disk_wp PROPERTIES TIMEOUT 5)

# ─── Disk / floppy MANAGEMENT state (around the LSS, not inside it) ───────
# Pins five defects in the media-management layer: the 13-sector boot-PROM
# latch surviving an eject, a host-read-only image mounting as writable,
# write-back dropped on card teardown, saveDirty resetting the image's file
# permissions, and reset silencing the motor without telling the sound sink.
add_executable(test_disk_media_state
    disk_media_state_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/SlotBus.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
)
target_include_directories(test_disk_media_state PRIVATE ${CMAKE_SOURCE_DIR}/src)

# ─── Two-phase mount ────────────────────────────────────────────────────
# Pins DiskIICard::prepareDisk / installDisk. Case 3 is the one that matters:
# phase 1 reads before phase 2 flushes, so re-inserting a file the guest has
# written to must NOT roll those writes back. See the file header.
add_executable(test_two_phase_mount
    two_phase_mount_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/SlotBus.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
)
target_include_directories(test_two_phase_mount PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME two_phase_mount COMMAND test_two_phase_mount)
set_tests_properties(two_phase_mount PROPERTIES TIMEOUT 30)

# ─── Two-phase BLOCK mount (HDV / 2IMG) ─────────────────────────────────
# Pins Block512Backing::readImageFile / adoptImage. This is the storage
# write-back path; case 2 is the one that guards the documented trap —
# loadImageFromBytes looks like a ready-made phase 2 and would silently drop
# the 2IMG parse, write-protect and write-back. See the file header.
add_executable(test_two_phase_block_mount
    two_phase_block_mount_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
)
target_include_directories(test_two_phase_block_mount PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME two_phase_block_mount COMMAND test_two_phase_block_mount)
set_tests_properties(two_phase_block_mount PROPERTIES TIMEOUT 30)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_disk_media_state PRIVATE Threads::Threads)
endif()
# The 13-sector case needs roms/disk2_13.rom (it self-skips without it), so
# run from the source tree rather than the build dir.
add_test(NAME disk_media_state COMMAND test_disk_media_state
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(disk_media_state PROPERTIES TIMEOUT 10)

# ─── 13-sector (DOS 3.x, 5-and-3 GCR) round-trip ──────────────────────────
# Pins nibblizeTrack13 ↔ decodeNibbles13 (port of MAME a2_13sect_format) and
# 116480-byte format detection. Synthesized image, no network/PROM.
add_executable(test_d13_roundtrip
    d13_roundtrip_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
)
target_include_directories(test_d13_roundtrip PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME d13_roundtrip_smoke COMMAND test_d13_roundtrip)
set_tests_properties(d13_roundtrip_smoke PROPERTIES TIMEOUT 5)

# ─── Disk image skew-sniff smoke test ───────────────────────────────────
# Pins the content-driven DOS/ProDOS detection in DiskImage::loadFile.
# Verifies the cc65-Chess.po skew-override case (commit 50a8bf9) and that
# the strengthened name-char validation kills random $Fx false positives.
add_executable(test_disk_skew_sniff
    disk_skew_sniff_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
)
target_include_directories(test_disk_skew_sniff PRIVATE ${CMAKE_SOURCE_DIR}/src)

add_test(NAME disk_skew_sniff_smoke COMMAND test_disk_skew_sniff)
set_tests_properties(disk_skew_sniff_smoke PROPERTIES TIMEOUT 5)

# ─── Disk image MacBinary 128-byte wrapper smoke test ───────────────────
# Pins the MacBinary header stripping in DiskImage::detectFormat — legacy
# Mac downloads sometimes carried a 128-byte prefix that, if not removed,
# would offset every nibble lookup and silently corrupt the boot.
add_executable(test_disk_macbinary
    disk_macbinary_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
)
target_include_directories(test_disk_macbinary PRIVATE ${CMAKE_SOURCE_DIR}/src)

add_test(NAME disk_macbinary_smoke COMMAND test_disk_macbinary)
set_tests_properties(disk_macbinary_smoke PROPERTIES TIMEOUT 5)

# ─── Disk image CNib2 (6384/track NIB variant) smoke test ───────────────
# Pins the recognition of the rarer 35 × 6384 NIB layout. Loader pads
# each track up to the runtime 6656 width with $FF; saveDirty truncates
# back. Synthetic pattern verifies both the source bytes and the pad.
add_executable(test_disk_cnib2
    disk_cnib2_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
)
target_include_directories(test_disk_cnib2 PRIVATE ${CMAKE_SOURCE_DIR}/src)

add_test(NAME disk_cnib2_smoke COMMAND test_disk_cnib2)
set_tests_properties(disk_cnib2_smoke PROPERTIES TIMEOUT 5)

# ─── Disk image 2IMG / .2mg envelope smoke test ─────────────────────────
# Pins the 2IMG header parser in DiskImage::detectFormat. Wraps a known
# DOS image, a known ProDOS image, and a synthetic NIB payload in 2IMG
# envelopes and verifies each loads with the expected sector order and
# write-protect flag. Also pins refusal of an unsupported format byte.
add_executable(test_disk_2mg
    disk_2mg_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
)
target_include_directories(test_disk_2mg PRIVATE ${CMAKE_SOURCE_DIR}/src)

add_test(NAME disk_2mg_smoke COMMAND test_disk_2mg)
set_tests_properties(disk_2mg_smoke PROPERTIES TIMEOUT 5)

# ─── 2IMG / .2mg write-back round-trip smoke test ───────────────────────
# Pins saveDirty()'s ability to re-emit the 64-byte 2IMG header AND any
# trailing comment/creator chunk verbatim, while reflecting the new
# payload bytes. Mutates a nibble on track 17 then verifies the header
# and trailer are byte-identical post-save and the payload region has
# moved.
add_executable(test_disk_2mg_writeback
    disk_2mg_writeback_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
)
target_include_directories(test_disk_2mg_writeback PRIVATE ${CMAKE_SOURCE_DIR}/src)

add_test(NAME disk_2mg_writeback_smoke COMMAND test_disk_2mg_writeback)
set_tests_properties(disk_2mg_writeback_smoke PROPERTIES TIMEOUT 5)

# ─── Disk image refuse-strict error-path smoke test ─────────────────────
# Pins the "loadFile refuses with a specific lastError" behaviour for the
# main classes of malformed inputs (wrong size, 2IMG with bad offset,
# 2IMG with wrong payload size, empty file, truncated WOZ). Pre-refactor
# these were silent failures that fell through to the DOS 3.3 path; the
# UI now has a single string to surface to the user via getLastError().
add_executable(test_disk_refuse
    disk_refuse_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
)
target_include_directories(test_disk_refuse PRIVATE ${CMAKE_SOURCE_DIR}/src)

add_test(NAME disk_refuse_smoke COMMAND test_disk_refuse)
set_tests_properties(disk_refuse_smoke PROPERTIES TIMEOUT 5)

# ─── Disk II LSS bit-level state-machine smoke test ───────────────────────
# Drives the bit-level Logic State Sequencer (port of MAME wozfdc.cpp /
# apple2js WozDiskDriver) against a synthetic single-prologue track and
# asserts the controller surfaces D5 AA 96 at $C0EC. Also pins the
# legacy 32-cycle gate fallback so removing roms/diskii_p6.rom does not
# regress stock DOS/ProDOS reads.

add_executable(test_diskii_lss
    diskii_lss_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/M6502.cpp
    ${CMAKE_SOURCE_DIR}/src/M6502_Undoc.cpp
    ${CMAKE_SOURCE_DIR}/src/Memory.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryGamePort.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryCpuView.cpp
    ${CMAKE_SOURCE_DIR}/src/MemorySnapshotEnvironment.cpp
    ${CMAKE_SOURCE_DIR}/src/MemorySnapshotValidation.cpp
    ${CMAKE_SOURCE_DIR}/src/MemorySnapshot.cpp
    ${CMAKE_SOURCE_DIR}/src/CharRomDump.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryWatch.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryLanguageCard.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryPaste.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryVideoLog.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryBeamView.cpp
    ${CMAKE_SOURCE_DIR}/src/Keyboard.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryProfile_IIcClass.cpp
    ${CMAKE_SOURCE_DIR}/src/NoSlotClock.cpp
    ${CMAKE_SOURCE_DIR}/src/CassetteDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/AudioDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/SpeakerDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/ResourcePaths.cpp
    ${CMAKE_SOURCE_DIR}/src/SlotBus.cpp
)
target_include_directories(test_diskii_lss PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_diskii_lss PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_diskii_lss PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_diskii_lss PRIVATE winmm)
endif()

add_test(NAME diskii_lss_smoke COMMAND test_diskii_lss
    WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
set_tests_properties(diskii_lss_smoke PROPERTIES TIMEOUT 10)


# ─── MAME wozfdc / floppy_image flux-model parity smoke test ──────────────
# Pins the verbatim port of MAME's Disk II LSS algorithm against MAME's
# source-of-truth invariants: flux event placement at cell centres,
# get_next_transition wrap semantics, end-to-end LSS read recovery, and
# writeFlux splice round-trip. Runs without the P6 ROM file (uses the
# embedded default) but the LSS read parity test skips silently if the
# bundled roms/diskii_p6.rom is missing.
add_executable(test_mame_lss_parity
    mame_lss_parity_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/SlotBus.cpp
)
target_include_directories(test_mame_lss_parity PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_mame_lss_parity PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_mame_lss_parity PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_mame_lss_parity PRIVATE winmm)
endif()

add_test(NAME mame_lss_parity_smoke COMMAND test_mame_lss_parity
    WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
set_tests_properties(mame_lss_parity_smoke PROPERTIES TIMEOUT 10)


# ─── Disk II write-back + .nib loader smoke test ──────────────────────────
# Pins .nib raw load+save (verbatim), .dsk write-back round-trip via the
# inverse GCR decoder, and the opt-in write-protect semantics.
add_executable(test_disk_writeback
    disk_writeback_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
)
target_include_directories(test_disk_writeback PRIVATE ${CMAKE_SOURCE_DIR}/src)

add_test(NAME disk_writeback_smoke COMMAND test_disk_writeback)
set_tests_properties(disk_writeback_smoke PROPERTIES TIMEOUT 5)

# ─── Mounted image vs the world: external change, damaged WOZ, partial track ─
# A file another program rewrote while mounted is left alone and the guest's
# disk goes to a sibling; a damaged WOZ mounts read-only instead of being
# refused or mounted writable; a dirty track of which some sectors no longer
# decode is refused whole, with the surface saved as a WOZ beside the image.
add_executable(test_media_external_change
    media_external_change_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
)
target_include_directories(test_media_external_change PRIVATE ${CMAKE_SOURCE_DIR}/src)

add_test(NAME media_external_change COMMAND test_media_external_change)
set_tests_properties(media_external_change PROPERTIES TIMEOUT 20)


# ─── Applesoft text -> program (ApplesoftTokenizer.h) ─────────────────────
# The inverse of ApplesoftListing, derived from the ROM's own PARSE ($D559):
# blanks dropped except in strings / REM / DATA, the AT / ATN / "A TO" case,
# "?" as PRINT, the //e's case fold, the 238-byte body limit. Every keyword
# round-trips through the lister (one table, so the two cannot drift), and
# tokenize -> list -> tokenize is byte-identical at two load addresses.
add_executable(test_applesoft_tokenizer
    applesoft_tokenizer_test.cpp
    ${CMAKE_SOURCE_DIR}/src/ApplesoftTokenizer.cpp
    ${CMAKE_SOURCE_DIR}/src/ApplesoftListing.cpp
)
target_include_directories(test_applesoft_tokenizer PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME applesoft_tokenizer COMMAND test_applesoft_tokenizer)
set_tests_properties(applesoft_tokenizer PROPERTIES TIMEOUT 20)

# ─── AppleSingle decode / encode (AppleSingle.h) ──────────────────────────
# How cc65, CiderPress and Cadius carry a ProDOS file's type and aux type.
# The input is a file the user dropped: every offset and length is checked in
# 64-bit arithmetic before anything is allocated, and the hostile cases are
# the bulk of the test (a 4 GiB length, overlapping entries, 65535 entries).
add_executable(test_apple_single
    apple_single_test.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleSingle.cpp
)
target_include_directories(test_apple_single PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME apple_single COMMAND test_apple_single)
set_tests_properties(apple_single PROPERTIES TIMEOUT 20)

# ─── A program tape's records, read as the Monitor's READ reads them ─────
add_executable(test_cassette_records
    cassette_records_test.cpp
    ${CMAKE_SOURCE_DIR}/src/CassetteRecords.cpp
)
target_include_directories(test_cassette_records PRIVATE
    ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/include)
add_test(NAME cassette_records COMMAND test_cassette_records)
set_tests_properties(cassette_records PROPERTIES TIMEOUT 20)

# ─── ShrinkIt archives and DiskCopy 4.2 images as disks (ExchangeMedia.h) ──
# Fixtures written by NuLib2 from POM2's own content (fixtures/nufx/
# make_fixtures.sh); the decode is checked against the bytes that went in.
add_executable(test_exchange_media
    exchange_media_test.cpp
    ${CMAKE_SOURCE_DIR}/src/ExchangeMedia.cpp ${CMAKE_SOURCE_DIR}/src/A2rFlux.cpp ${CMAKE_SOURCE_DIR}/src/TrackstarImage.cpp
    ${CMAKE_SOURCE_DIR}/src/NuFxArchive.cpp
    ${CMAKE_SOURCE_DIR}/src/Squeeze.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskCopy42.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSDiskFs.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskBuilder.cpp
)
target_include_directories(test_exchange_media PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME exchange_media COMMAND test_exchange_media
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(exchange_media PROPERTIES TIMEOUT 20)

add_executable(test_disk_file_import
    disk_file_import_test.cpp
    ${CMAKE_SOURCE_DIR}/src/diskcommander/DiskFileImport.cpp
    ${CMAKE_SOURCE_DIR}/src/diskcommander/FlatVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/diskcommander/DosDiskTools.cpp
    ${CMAKE_SOURCE_DIR}/src/diskcommander/LegacyCatalog.cpp
    ${CMAKE_SOURCE_DIR}/src/CpmDiskFs.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleSingle.cpp
    ${CMAKE_SOURCE_DIR}/src/ApplesoftListing.cpp
    ${CMAKE_SOURCE_DIR}/src/ApplesoftTokenizer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskBuilder.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskCopy42.cpp
    ${CMAKE_SOURCE_DIR}/src/Dos33DiskFs.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileImport.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSDiskFs.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSImageFile.cpp
)
target_include_directories(test_disk_file_import PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME disk_file_import COMMAND test_disk_file_import)
set_tests_properties(disk_file_import PROPERTIES TIMEOUT 20)

# The Disk Library's hover thumbnail (LibretroPreview.h): a download still
# running when the window goes away stops at once instead of holding the quit
# for curl's own time-out. The slow network is a loopback proxy that never
# answers; skipped (77) where curl is missing. POSIX only (sockets, setenv).
if(UNIX)
add_executable(test_libretro_preview
    libretro_preview_test.cpp
    ${CMAKE_SOURCE_DIR}/src/ChildProcess.cpp
    ${CMAKE_SOURCE_DIR}/src/ResourcePaths.cpp
)
target_include_directories(test_libretro_preview PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_libretro_preview PRIVATE Threads::Threads)
endif()
add_test(NAME libretro_preview COMMAND test_libretro_preview)
add_test(NAME disk_library_capture COMMAND test_libretro_preview --offline)
set_tests_properties(libretro_preview PROPERTIES TIMEOUT 90 SKIP_RETURN_CODE 77)
endif()

add_executable(test_disk_file_preview
    disk_file_preview_test.cpp
    disk_preview_media.cpp
    disk_preview_formats.cpp
    ${CMAKE_SOURCE_DIR}/src/Dos33DiskFs.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSDiskFs.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSImageFile.cpp
    ${CMAKE_SOURCE_DIR}/src/diskcommander/DiskFilePreview.cpp
    ${CMAKE_SOURCE_DIR}/src/diskcommander/LegacyDocuments.cpp
    ${CMAKE_SOURCE_DIR}/src/diskcommander/GraphicPreview.cpp
    ${CMAKE_SOURCE_DIR}/src/ZlibStream.cpp
    ${CMAKE_SOURCE_DIR}/src/diskcommander/WordProcessorPreview.cpp
    ${CMAKE_SOURCE_DIR}/src/diskcommander/VisiCalcPreview.cpp
    ${CMAKE_SOURCE_DIR}/src/diskcommander/TextPreview.cpp
    ${CMAKE_SOURCE_DIR}/src/diskcommander/GuestGraphics.cpp
    ${CMAKE_SOURCE_DIR}/src/diskcommander/AuthoredGraphics.cpp
    ${CMAKE_SOURCE_DIR}/src/diskcommander/GlyphPreview.cpp
    ${CMAKE_SOURCE_DIR}/src/diskcommander/ClassicDocuments.cpp
    ${CMAKE_SOURCE_DIR}/src/diskcommander/AppleScreenPreview.cpp
    ${CMAKE_SOURCE_DIR}/src/diskcommander/PreviewExport.cpp
    ${CMAKE_SOURCE_DIR}/src/ApplesoftListing.cpp
    ${CMAKE_SOURCE_DIR}/src/IntegerBasicListing.cpp
)
target_link_libraries(test_disk_file_preview PRIVATE POM2::imageconv POM2::core)
add_test(NAME disk_file_preview COMMAND test_disk_file_preview)
add_test(NAME disk_preview_formats COMMAND test_disk_file_preview --formats
    ${CMAKE_SOURCE_DIR}/tests/fixtures/disk-preview)
add_test(NAME disk_preview_media COMMAND test_disk_file_preview
    ${CMAKE_SOURCE_DIR}/hdv/A2FILECMD-PRODOS-XL-65C02-enhanced-1.0.2mg)

# ─── Disk Commander: archives, nested catalogs, Save as, AY tunes ──────────
# Squeeze (Squeeze.h) from streams the test encodes itself, Binary II
# (BinaryII.h) laid out from its File Type Note, ShrinkIt's squeeze threads,
# archives walked as catalogs (ArchiveCatalog.h, DiskCatalog.h), a disk or
# archive opened from inside a volume, the CSV and PNG shapes Save as writes
# (PreviewExport.h) and the AY tune summary (CatalogTune.h).
add_executable(test_disk_archive
    disk_archive_test.cpp
    ${CMAKE_SOURCE_DIR}/src/diskcommander/CatalogOpenJob.cpp
    ${CMAKE_SOURCE_DIR}/src/Squeeze.cpp
    ${CMAKE_SOURCE_DIR}/src/BinaryII.cpp
    ${CMAKE_SOURCE_DIR}/src/BinSCII.cpp
    ${CMAKE_SOURCE_DIR}/src/NuFxArchive.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleSingle.cpp
    ${CMAKE_SOURCE_DIR}/src/diskcommander/ArchiveCatalog.cpp
    ${CMAKE_SOURCE_DIR}/src/diskcommander/PartitionTable.cpp
    ${CMAKE_SOURCE_DIR}/src/SevenZipArchive.cpp
    ${CMAKE_SOURCE_DIR}/src/diskcommander/DiskCatalog.cpp
    ${CMAKE_SOURCE_DIR}/src/diskcommander/LegacyCatalog.cpp
    ${CMAKE_SOURCE_DIR}/src/diskcommander/PreviewExport.cpp
    ${CMAKE_SOURCE_DIR}/src/diskcommander/CatalogTune.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskCopy42.cpp
    ${CMAKE_SOURCE_DIR}/src/CpmDiskFs.cpp
    ${CMAKE_SOURCE_DIR}/src/Dos33DiskFs.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSImageFile.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSDiskFs.cpp
    ${CMAKE_SOURCE_DIR}/src/TrackstarImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskBuilder.cpp
    ${CMAKE_SOURCE_DIR}/src/WozRecover.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/ZipMember.cpp
    ${CMAKE_SOURCE_DIR}/src/aykeys/AyRegisterStream.cpp
    ${CMAKE_SOURCE_DIR}/src/aykeys/AyTuneLoader.cpp
    ${CMAKE_SOURCE_DIR}/src/aykeys/LhaArchive.cpp
    ${CMAKE_SOURCE_DIR}/src/aykeys/ElectricDuet.cpp
    ${CMAKE_SOURCE_DIR}/src/aykeys/Mb1Player.cpp
    ${CMAKE_SOURCE_DIR}/src/aykeys/Pt3Player.cpp
    ${CMAKE_SOURCE_DIR}/src/aykeys/Pt3Tables.cpp
    ${CMAKE_SOURCE_DIR}/src/diskcommander/CaptureBlocks.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/A2rFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
)
target_include_directories(test_disk_archive PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(test_disk_archive PRIVATE pom2_lzma)
find_package(Threads REQUIRED)   # CatalogOpenJob reads on a thread
target_link_libraries(test_disk_archive PRIVATE Threads::Threads)
add_test(NAME disk_archive COMMAND test_disk_archive WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(disk_archive PROPERTIES TIMEOUT 30)

# ─── Disk Commander: nibble and WOZ images a stock DOS would not read whole ─
# Tracks that start inside a sector, altered marks, a disk's own nibble table,
# a missing track, and the 10-sector 4-and-4 disks (SectorFields.h).
add_executable(test_disk_catalog_formats
    disk_catalog_formats_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Squeeze.cpp
    ${CMAKE_SOURCE_DIR}/src/BinaryII.cpp
    ${CMAKE_SOURCE_DIR}/src/BinSCII.cpp
    ${CMAKE_SOURCE_DIR}/src/NuFxArchive.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleSingle.cpp
    ${CMAKE_SOURCE_DIR}/src/diskcommander/ArchiveCatalog.cpp
    ${CMAKE_SOURCE_DIR}/src/diskcommander/PartitionTable.cpp
    ${CMAKE_SOURCE_DIR}/src/SevenZipArchive.cpp
    ${CMAKE_SOURCE_DIR}/src/diskcommander/DiskCatalog.cpp
    ${CMAKE_SOURCE_DIR}/src/diskcommander/LegacyCatalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskCopy42.cpp
    ${CMAKE_SOURCE_DIR}/src/CpmDiskFs.cpp
    ${CMAKE_SOURCE_DIR}/src/Dos33DiskFs.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSImageFile.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSDiskFs.cpp
    ${CMAKE_SOURCE_DIR}/src/TrackstarImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskBuilder.cpp
    ${CMAKE_SOURCE_DIR}/src/WozRecover.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/ZipMember.cpp
    ${CMAKE_SOURCE_DIR}/src/diskcommander/CaptureBlocks.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/A2rFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
)
target_include_directories(test_disk_catalog_formats PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(test_disk_catalog_formats PRIVATE pom2_lzma)
add_test(NAME disk_catalog_formats COMMAND test_disk_catalog_formats)
set_tests_properties(disk_catalog_formats PROPERTIES TIMEOUT 60)

# The same for every other medium: 3.5" captures, hard disks, track dumps, and
# disks with no filesystem.
add_executable(test_disk_catalog_media
    disk_catalog_media_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Squeeze.cpp
    ${CMAKE_SOURCE_DIR}/src/BinaryII.cpp
    ${CMAKE_SOURCE_DIR}/src/BinSCII.cpp
    ${CMAKE_SOURCE_DIR}/src/NuFxArchive.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleSingle.cpp
    ${CMAKE_SOURCE_DIR}/src/diskcommander/ArchiveCatalog.cpp
    ${CMAKE_SOURCE_DIR}/src/diskcommander/PartitionTable.cpp
    ${CMAKE_SOURCE_DIR}/src/SevenZipArchive.cpp
    ${CMAKE_SOURCE_DIR}/src/diskcommander/DiskCatalog.cpp
    ${CMAKE_SOURCE_DIR}/src/diskcommander/LegacyCatalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskCopy42.cpp
    ${CMAKE_SOURCE_DIR}/src/CpmDiskFs.cpp
    ${CMAKE_SOURCE_DIR}/src/Dos33DiskFs.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSImageFile.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSDiskFs.cpp
    ${CMAKE_SOURCE_DIR}/src/TrackstarImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskBuilder.cpp
    ${CMAKE_SOURCE_DIR}/src/WozRecover.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/ZipMember.cpp
    ${CMAKE_SOURCE_DIR}/src/diskcommander/CaptureBlocks.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/A2rFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
)
target_include_directories(test_disk_catalog_media PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(test_disk_catalog_media PRIVATE pom2_lzma)
add_test(NAME disk_catalog_media COMMAND test_disk_catalog_media)
set_tests_properties(disk_catalog_media PROPERTIES TIMEOUT 240)

# ─── What a host file becomes on an Apple volume (HostFileImport.h) ───────
# One decision for pom2_dos33 and pom2_prodos: an AppleSingle wrapper states
# the type itself, else the host name does, and an Applesoft file that is a
# typed LISTING is tokenized (at the address its tag names) — the stored
# program is left byte for byte.
add_executable(test_host_file_import
    host_file_import_test.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileImport.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleSingle.cpp
    ${CMAKE_SOURCE_DIR}/src/ApplesoftTokenizer.cpp
    ${CMAKE_SOURCE_DIR}/src/ApplesoftListing.cpp
)
target_include_directories(test_host_file_import PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME host_file_import COMMAND test_host_file_import)
set_tests_properties(host_file_import PROPERTIES TIMEOUT 20)

# ─── The disk tools, as a user types them (disk_tools_smoke.cmake) ───
# Arguments, exit codes, output safety and host-file round trips across the
# disk builders and filesystem tools.
if(TARGET pom2_disk AND TARGET pom2_dos33 AND TARGET pom2_prodos AND TARGET pom2_cpm)
    add_test(NAME disk_tools_smoke
             COMMAND ${CMAKE_COMMAND}
                     -DTOOLS=$<TARGET_FILE_DIR:pom2_disk>
                     -DWORK=${CMAKE_BINARY_DIR}/disk_tools_smoke
                     -P ${CMAKE_CURRENT_SOURCE_DIR}/disk_tools_smoke.cmake)
    set_tests_properties(disk_tools_smoke PROPERTIES TIMEOUT 120)
endif()

# ─── A damaged WOZ made healthy, and what it lost (WozRecover.h) ──────────
# The sound image comes from POM2's OWN writer (DiskImage + buildWozFromSurface),
# an encoder that shares no table with the module, and every recovered file is
# loaded back by DiskImage, which must find nothing to warn about. Bit rot
# (reported, never "fixed"), a file cut short (padded, lost tracks unmapped,
# the rest bit-identical), a record pointing outside the file, a broken chunk
# chain (the reference's fixed positions), hostile bytes, 13 sectors.
add_executable(test_woz_recover
    woz_recover_test.cpp
    ${CMAKE_SOURCE_DIR}/src/WozRecover.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
)
target_include_directories(test_woz_recover PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME woz_recover COMMAND test_woz_recover)
set_tests_properties(woz_recover PROPERTIES TIMEOUT 60)

# ─── What a WOZ says about its machine (WozCompat.h) ──────────────────────
# The reference's "Compatible Hardware" and "Required RAM" fields: the list,
# the one-line warning (silent when the image names no machine or this one),
# the bit of every profile, and the two fields as DiskImage reads them.
add_executable(test_woz_compat
    woz_compat_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
)
target_include_directories(test_woz_compat PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME woz_compat COMMAND test_woz_compat)
set_tests_properties(woz_compat PROPERTIES TIMEOUT 20)

# ─── Disk II controller write-side smoke test ────────────────────────────
# Drives the controller as a CPU would (write-mode + cycle-paced Q6H stores)
# and reads back the track to confirm the LSS pacing actually lands distinct
# bytes on disk. Pins the SAVE/LOAD I/O ERROR regression: before the fix
# every store collapsed to one value because writeLatch was overwritten
# without per-store cycle stamping.

add_executable(test_disk_write_controller
    disk_write_controller_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/SlotBus.cpp
)
target_include_directories(test_disk_write_controller PRIVATE ${CMAKE_SOURCE_DIR}/src)

add_test(NAME disk_write_controller_smoke COMMAND test_disk_write_controller)
set_tests_properties(disk_write_controller_smoke PROPERTIES TIMEOUT 5)


# ─── WOZ1 / WOZ2 loader smoke test ───────────────────────────────────────
# Pins the verbatim port of MAME `src/lib/formats/woz_dsk.cpp`: minimal
# in-memory WOZ1 + WOZ2 files, chunk walk, MSB-first bit unpack, the
# always-WP override, plus an end-to-end LSS read that recovers the
# prologue from a synthetic .woz disk; the P6 table comes from
# roms/diskii_p6.rom without selecting the bit-level LSS (tests/DiskIIRoms.h).
add_executable(test_woz_load
    woz_load_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/SlotBus.cpp
)
target_include_directories(test_woz_load PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_woz_load PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_woz_load PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_woz_load PRIVATE winmm)
endif()

add_test(NAME woz_load_smoke COMMAND test_woz_load
    WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
set_tests_properties(woz_load_smoke PROPERTIES TIMEOUT 10)


# ─── WOZ2 optimal_bit_timing smoke test ──────────────────────────────────
# Pins INFO+39 (optimal_bit_timing in 125ns units) → flux event spacing
# (LSS cycles per cell). DiskImage-only; no DiskIICard / IWMDevice
# linkage needed because we only inspect trackPeriod() / fluxEvents().
add_executable(test_woz_bit_timing
    woz_bit_timing_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
)
target_include_directories(test_woz_bit_timing PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_woz_bit_timing PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()

add_test(NAME woz_bit_timing_smoke COMMAND test_woz_bit_timing
    WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
set_tests_properties(woz_bit_timing_smoke PROPERTIES TIMEOUT 10)


# ─── SmartPort card (//e Liron-class) protocol smoke test ────────────────
# Pins drive-select, streaming reads, status byte, and write-back round-
# trip on the new SmartPortCard. Disk35Image only — no DiskIICard / IWM
# dependency since this card path bypasses the bit-level IWM.
add_executable(test_smartport_card
    smartport_card_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPort35Unit.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortCard.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHdvUnit.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortUnit.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
    ${CMAKE_SOURCE_DIR}/src/SlotBus.cpp
)
target_include_directories(test_smartport_card PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_smartport_card PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()

add_test(NAME smartport_card_smoke COMMAND test_smartport_card
    WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
set_tests_properties(smartport_card_smoke PROPERTIES TIMEOUT 10)


# ─── //c-class on-board SmartPort ($C500 ROM hole + block I/O via Memory) ──
# Pins that //c/+/c+ punch the slot-5 SmartPort firmware through the forced
# INTCXROM mask only when the card holds media, and stream blocks through the
# (never-masked) $C0D0-$C0DF device-select. See project_iic_smartport_boot.
add_executable(test_iic_onboard_smartport
    iic_onboard_smartport_test.cpp
    ${CMAKE_SOURCE_DIR}/src/IIcExternalSmartPort.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortBusDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/FloppySoundDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortCard.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPort35Unit.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHdvUnit.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortUnit.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_iic_onboard_smartport PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_iic_onboard_smartport PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_iic_onboard_smartport PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_iic_onboard_smartport PRIVATE winmm)
endif()
add_test(NAME iic_onboard_smartport_smoke COMMAND test_iic_onboard_smartport
    WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
set_tests_properties(iic_onboard_smartport_smoke PROPERTIES TIMEOUT 60)

# Diagnostic only (not a CTest): //c autostart with Disk II + on-board SmartPort.
add_executable(test_iic_dual_boot_trace EXCLUDE_FROM_ALL
    iic_dual_boot_trace.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortCard.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPort35Unit.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHdvUnit.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortUnit.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_iic_dual_boot_trace PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_iic_dual_boot_trace PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()


# ─── SmartPort mixed-unit smoke (3.5" + HDV in one card) ────────────────
# Pins the new SmartPortUnit abstraction: unit 0 = 3.5" Sony, unit 1 =
# ProDOS HDV, drive-select routes each to its own backing store.
add_executable(test_smartport_mixed_units
    smartport_mixed_units_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPort35Unit.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortCard.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHdvUnit.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortUnit.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
    ${CMAKE_SOURCE_DIR}/src/SlotBus.cpp
)
target_include_directories(test_smartport_mixed_units PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_smartport_mixed_units PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
add_test(NAME smartport_mixed_units_smoke COMMAND test_smartport_mixed_units)
set_tests_properties(smartport_mixed_units_smoke PROPERTIES TIMEOUT 10)


# ─── Multi-card smoke (bus enumeration + MountableMediaCard isolation) ──
# Regression guard for the single-instance GUI bugs: several block / SmartPort
# cards coexist on one SlotBus and are enumerated + driven independently via
# the MountableMediaCard capability (same dynamic_cast walk MainWindow uses).
add_executable(test_slot_multi_card
    slot_multi_card_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHardDiskCard.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPort35Unit.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortCard.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHdvUnit.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortUnit.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
    ${CMAKE_SOURCE_DIR}/src/SlotBus.cpp
)
target_include_directories(test_slot_multi_card PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_slot_multi_card PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
add_test(NAME slot_multi_card_smoke COMMAND test_slot_multi_card
    WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
set_tests_properties(slot_multi_card_smoke PROPERTIES TIMEOUT 10)


# ─── Floppy Emu (BMOW) device-model smoke ──────────────────────────────
# Pins the pure FloppyEmuDevice logic: mode label/key round-trip, per-mode
# format filtering, SD-card navigation bounded to root, favdisks.txt parse.
add_executable(test_floppy_emu
    floppy_emu_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/FloppyEmuDevice.cpp
)
target_include_directories(test_floppy_emu PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_floppy_emu PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
add_test(NAME floppy_emu_smoke COMMAND test_floppy_emu)
set_tests_properties(floppy_emu_smoke PROPERTIES TIMEOUT 10)

add_executable(test_media_directory_cache
    media_directory_cache_test.cpp
    ${CMAKE_SOURCE_DIR}/src/MediaDirectoryCache.cpp)
target_include_directories(test_media_directory_cache PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME media_directory_cache COMMAND test_media_directory_cache)


# ─── Total Replay boot diagnostic (//e + SmartPort + HDV) ──────────────
# Diagnostic, not a CI test: depends on a user-provided HDV image in
# hdv/. Useful for confirming the SmartPort + HDV unit path on //e
# actually reaches ProDOS code after a hard reset.
add_executable(test_total_replay_boot_trace EXCLUDE_FROM_ALL
    total_replay_boot_trace.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPort35Unit.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortCard.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHdvUnit.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortUnit.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
    ${CMAKE_SOURCE_DIR}/src/SystemProfile.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_total_replay_boot_trace PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_total_replay_boot_trace PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()

# Headless renderer: boots Total Replay then dumps a PPM per HiResMode.
# EXCLUDE_FROM_ALL — one-off tool, build with `make render_total_replay_modes`.
add_executable(render_total_replay_modes EXCLUDE_FROM_ALL
    render_total_replay_modes.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_ChatMauve.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Beam.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_LoRes7M.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Burst.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_OeDemod.cpp
    ${CMAKE_SOURCE_DIR}/src/ColourBurst.cpp
    ${CMAKE_SOURCE_DIR}/src/PalColourEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/BurstMonitor.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleWinNtsc.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleWinNtsc.cpp
    ${CMAKE_SOURCE_DIR}/src/LeChatMauveCard.cpp
    ${CMAKE_SOURCE_DIR}/src/CharRomCatalog.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPort35Unit.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortCard.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHdvUnit.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortUnit.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
    ${CMAKE_SOURCE_DIR}/src/SystemProfile.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(render_total_replay_modes PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(render_total_replay_modes PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()


# ─── Disk II two-drive routing smoke test ────────────────────────────────
# Pins drive_select ($C0EA / $C0EB) routing the LSS and the legacy 32-cycle
# gate to the correct image, plus per-drive head-position independence.
# Self-contained: synthetic .nib images, no Apple II ROM dependency.
add_executable(test_disk_drive2
    disk_drive2_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/SlotBus.cpp
)
target_include_directories(test_disk_drive2 PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_disk_drive2 PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_disk_drive2 PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_disk_drive2 PRIVATE winmm)
endif()

add_test(NAME disk_drive2_smoke COMMAND test_disk_drive2
    WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
set_tests_properties(disk_drive2_smoke PROPERTIES TIMEOUT 10)


# ─── Disk II end-to-end boot smoke test ───────────────────────────────────
# Runs the full boot pipeline: Apple II ROM + Disk II PROM + .dsk image,
# CPU jumps to $C600, runs until the PROM exits, then compares the loaded
# $0800-$08FF page against the disk image. Skips silently when the user
# hasn't placed the required ROM/disk files (it's not a CI gate, just a
# debug aid for the boot pipeline).

add_executable(test_disk_boot
    disk_boot_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_disk_boot PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_disk_boot PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_disk_boot PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_disk_boot PRIVATE winmm)
endif()

add_test(NAME disk_boot_smoke COMMAND test_disk_boot)
set_tests_properties(disk_boot_smoke PROPERTIES TIMEOUT 30)

# POM2's own Disk II boot PROM (DiskIIBootRom.h): the page for every slot, the
# decode table it builds, and whole DOS 3.3 / ProDOS boots against Apple's.
add_executable(test_diskii_pom2_boot_prom
    diskii_pom2_boot_prom_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_diskii_pom2_boot_prom PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_diskii_pom2_boot_prom PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_diskii_pom2_boot_prom PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_diskii_pom2_boot_prom PRIVATE winmm)
endif()

add_test(NAME diskii_pom2_boot_prom COMMAND test_diskii_pom2_boot_prom)
set_tests_properties(diskii_pom2_boot_prom PROPERTIES TIMEOUT 60)

# The disks DiskBuilder.h makes, BOOTED: POM2's 6502, Memory and Disk II card
# reading the image through the drive model. A disk that loads a binary with no
# operating system (three tracks of it, so the loader's own head stepping runs
# on a real drive model; and a load that is not page-aligned, entered three
# bytes in), and the two blank disks, which must say "NOT A STARTUP DISK"
# instead of running zeros. Under POM2's boot PROM and under Apple's when
# roms/disk2.rom is there; as .dsk, .po and .woz; from slots 6 and 5.
add_executable(test_disk_builder_boot
    disk_builder_boot_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskBuilder.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSDiskFs.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_disk_builder_boot PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_disk_builder_boot PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_disk_builder_boot PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_disk_builder_boot PRIVATE winmm)
endif()
add_test(NAME disk_builder_boot COMMAND test_disk_builder_boot
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(disk_builder_boot PROPERTIES TIMEOUT 120)

# The same builder, on paper: layout, every VTOC field, a 6502 walker over both
# boot sectors, and an interpreter with a fake PROM (disk_builder_test.cpp).
add_executable(test_disk_builder
    disk_builder_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskBuilder.cpp
    ${CMAKE_SOURCE_DIR}/src/Dos33DiskFs.cpp
)
target_include_directories(test_disk_builder PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME disk_builder COMMAND test_disk_builder)
set_tests_properties(disk_builder PROPERTIES TIMEOUT 60)

add_executable(test_new_diskette
    new_diskette_test.cpp
    ${CMAKE_SOURCE_DIR}/src/NewDiskette.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskBuilder.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSDiskFs.cpp
)
target_include_directories(test_new_diskette PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME new_diskette COMMAND test_new_diskette)


# The calibration disk (docs/calibration_disk.md), booted from the committed
# payload tools/calibration/calib_payload.bin on //e PAL (NMOS and 65C02) and
# //e NTSC: every pattern walked, every soft-switch access on the line and
# hpos its descriptor declares in every frame, the burst each line gets from
# POM2's own gate as the doc states, the hooks and the free bench's keys, and
# no write to the disk. calibration_payload_current (only where ca65 exists:
# the Linux CI leg installs cc65 for it, and tools/ctest_registered.txt
# requires it there) checks the committed payloads are the build of the
# sources.
add_executable(test_calibration_disk
    calibration_disk_test.cpp
    ${CMAKE_SOURCE_DIR}/src/ColourBurst.cpp
    ${CMAKE_SOURCE_DIR}/src/BurstMonitor.cpp
    ${CMAKE_SOURCE_DIR}/src/BurstPredict.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskBuilder.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_calibration_disk PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_calibration_disk PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_calibration_disk PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_calibration_disk PRIVATE winmm)
endif()
add_test(NAME calibration_disk COMMAND test_calibration_disk
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(calibration_disk PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77)
find_program(POM2_CA65 ca65)
find_program(POM2_LD65 ld65)
if(UNIX AND POM2_CA65 AND POM2_LD65)
    add_test(NAME calibration_payload_current
             COMMAND ${CMAKE_SOURCE_DIR}/tools/calibration/build.sh --check
                     ${CMAKE_BINARY_DIR}/calibration_check)
    set_tests_properties(calibration_payload_current PROPERTIES TIMEOUT 60)
endif()
# The quick test's host side (src/BurstPredict.h, pom2_burst_predict,
# tools/calibration/decode_burst.py): each model's own answers decode with no
# disagreement, an altered answer and a bad check symbol are named, a planted
# constant is found by --fit; and the disk itself, driven by keys with the
# model's answers (test_calibration_disk --quick-code), prints a code that
# decodes with no disagreement (skipped without the //e ROM).
# POM2_CALIB_CODE_JVC / _PHILIPS decode a given code as well.
find_package(Python3 QUIET COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND AND TARGET pom2_burst_predict)
    add_test(NAME calibration_burst_decode COMMAND "${Python3_EXECUTABLE}" -B
             "${CMAKE_CURRENT_SOURCE_DIR}/calibration_burst_decode.py"
             $<TARGET_FILE:pom2_burst_predict> $<TARGET_FILE:test_calibration_disk>
             WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    set_tests_properties(calibration_burst_decode PROPERTIES TIMEOUT 300)
endif()

# The //c calibration disk (docs/calibration_disk_iic.md), booted from the
# committed payload tools/calibration/calib_iic_payload.bin through the SDK
# facade on //c PAL with the Chat Mauve adapter, //c PAL, //c NTSC (ROM 255)
# and //c Plus: M1 first with no AN3/80COL access before it, every access of
# every screen on its declared line and hpos, the adapter's latch per screen
# and per reel case, the results page (check digits, lock calibration, ROM
# CRCs against the dumps), the hazards (forbidden I/O, $C02x count, serial
# opt-in restored, VBL disarmed, adapter left in COL140, //c Plus speed
# restored by Q) and no write to the disk. `--shots DIR` writes PPMs.
add_executable(test_calibration_disk_iic
    calibration_disk_iic_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskBuilder.cpp
)
target_include_directories(test_calibration_disk_iic PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(test_calibration_disk_iic PRIVATE POM2::core)
add_test(NAME calibration_disk_iic COMMAND test_calibration_disk_iic
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(calibration_disk_iic PROPERTIES TIMEOUT 600 SKIP_RETURN_CODE 77)

# POM2's own read sequencer (no P6): the same nibble stream and hold windows
# as Apple's 341-0028-A on a real WOZ, the same boot, and no writing.
add_executable(test_diskii_own_sequencer
    diskii_own_sequencer_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_diskii_own_sequencer PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_diskii_own_sequencer PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_diskii_own_sequencer PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_diskii_own_sequencer PRIVATE winmm)
endif()

add_test(NAME diskii_own_sequencer COMMAND test_diskii_own_sequencer)
set_tests_properties(diskii_own_sequencer PROPERTIES TIMEOUT 120)

# ─── DOS 3.2 (13-sector) end-to-end boot trace ────────────────────────────
# Boots a real DOS 3.2 .d13 master through the 341-0009 boot PROM + the
# 5-and-3 nibblizer + the bit-level LSS read, via the ][+ Autostart ROM,
# and asserts DOS loaded (the "LANGUAGE NOT AVAILABLE" greeting + multi-
# track head seek). Skip-if-absent (needs apple2p.rom + disk2_13.rom +
# diskii_p6_13.rom + DOS32STD.d13, all bundled).
add_executable(test_dos32_boot_trace
    dos32_boot_trace.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_dos32_boot_trace PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_dos32_boot_trace PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_dos32_boot_trace PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_dos32_boot_trace PRIVATE winmm)
endif()
add_test(NAME dos32_boot_trace COMMAND test_dos32_boot_trace)
set_tests_properties(dos32_boot_trace PROPERTIES TIMEOUT 60)

# POM2's own 13-sector boot PROM (DiskIIBootRom13.h): a synthesized boot
# sector with no ROM file at all, then DOS 3.2's master from the test media.
add_executable(test_diskii_boot13
    diskii_boot13_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_diskii_boot13 PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_diskii_boot13 PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_diskii_boot13 PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_diskii_boot13 PRIVATE winmm)
endif()
add_test(NAME diskii_boot13 COMMAND test_diskii_boot13
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(diskii_boot13 PROPERTIES TIMEOUT 180)


# ─── DOS 3.3 SAVE / LOAD round-trip smoke test ────────────────────────────
# End-to-end: boot DOS 3.3 into a writable .dsk copy, paste a small BASIC
# program, SAVE it, scan the text page for "I/O ERROR". Skips silently if
# the user hasn't placed apple2.rom + disk2.rom + dos33_master.dsk in the
# usual locations. Pin for the Disk II write pipeline.

add_executable(test_dos33_save
    dos33_save_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_dos33_save PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_dos33_save PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_dos33_save PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_dos33_save PRIVATE winmm)
endif()

add_test(NAME dos33_save_smoke COMMAND test_dos33_save)
set_tests_properties(dos33_save_smoke PROPERTIES TIMEOUT 60)

# ─── DOS 3.3 INIT smoke test ────────────────────────────────────────────
# Can POM2 format a disk? Nothing but INIT writes a whole track, and with the
# shipped P6 ROM it could not (bug hunt #7: the revolution anchor a burst is
# reduced against drifted by revolutions x the period change every sync run
# made). Boots the master, INITs a blank image in drive 2, CATALOGs it and
# round-trips a SAVE / LOAD through it.
add_executable(test_diskii_format
    diskii_format_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_diskii_format PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_diskii_format PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_diskii_format PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_diskii_format PRIVATE winmm)
endif()

add_test(NAME diskii_format_smoke COMMAND test_diskii_format)
set_tests_properties(diskii_format_smoke PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77)
add_test(NAME diskii_format_woz_unmapped COMMAND test_diskii_format woz)
set_tests_properties(diskii_format_woz_unmapped PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77)

# CARDS-012: DOS 3.3 + PR#2 + CATALOG on the SSC's hand-assembled page.
add_executable(test_ssc_fallback_dos
    ssc_fallback_dos_test.cpp
    ${CMAKE_SOURCE_DIR}/src/SuperSerialCard.cpp
    ${CMAKE_SOURCE_DIR}/src/SuperSerialCard_Lines.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_ssc_fallback_dos PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_ssc_fallback_dos PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_ssc_fallback_dos PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_ssc_fallback_dos PRIVATE winmm)
endif()
add_test(NAME ssc_fallback_dos COMMAND test_ssc_fallback_dos)
set_tests_properties(ssc_fallback_dos PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77)

# CARDS-005: the ThunderClock+ EPROM driver run from Applesoft under DOS 3.3.
add_executable(test_clock_card_dos_driver
    clock_card_dos_driver_test.cpp
    ${CMAKE_SOURCE_DIR}/src/ClockCard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_clock_card_dos_driver PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_clock_card_dos_driver PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_clock_card_dos_driver PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_clock_card_dos_driver PRIVATE winmm)
endif()
add_test(NAME clock_card_dos_driver COMMAND test_clock_card_dos_driver)
set_tests_properties(clock_card_dos_driver PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77)


# ─── An UNFORMATTED diskette: the address fields a format has to CREATE ──
# diskii_format_smoke above INITs a zero-filled .dsk, which every loader
# nibblizes on insert — a perfectly formatted disk whose sectors hold
# zeros. This one mounts a surface with NO address fields at all
# (DiskIICard::insertBlankDisk / DiskImage::eraseSurface): unreadable
# first, then INIT writes the fields onto virgin surface and the result is
# a real DOS 3.3 disk that CATALOGs and SAVEs.

add_executable(test_diskii_unformatted
    diskii_unformatted_disk_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_diskii_unformatted PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_diskii_unformatted PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_diskii_unformatted PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_diskii_unformatted PRIVATE winmm)
endif()
add_test(NAME diskii_unformatted_disk COMMAND test_diskii_unformatted)
# Two full DOS 3.3 boots and two INITs of 35 tracks, hence `slow`. The 300 s
# it first carried was enough uninstrumented (14 s) and not under llvm-cov in
# the coverage job, where it timed out and then passed in 166 s on the re-run.
set_tests_properties(diskii_unformatted_disk PROPERTIES
    TIMEOUT 900 LABELS slow SKIP_RETURN_CODE 77)

# ─── A SAVE survives whatever the host does while it writes ──────────────
# Bug hunt 2026-09-16: a flush, or a drive-2 insert / eject, in the middle of
# a DOS 3.3 SAVE on drive 1 corrupted the sector being written (the write
# line level and the controller-wide sequencer state were reset), and the
# legacy gate answered "not protected" to a notched disk so SAVE silently
# wrote nothing. Every disturbance on both read gates; VERIFY is the check.

add_executable(test_diskii_write_integrity
    diskii_write_integrity_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_diskii_write_integrity PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_diskii_write_integrity PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_diskii_write_integrity PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_diskii_write_integrity PRIVATE winmm)
endif()
add_test(NAME diskii_write_integrity COMMAND test_diskii_write_integrity)
set_tests_properties(diskii_write_integrity PROPERTIES
    TIMEOUT 900 LABELS slow SKIP_RETURN_CODE 77)


# ─── ProDOS 2.4.3 SAVE / LOAD round-trip smoke test ──────────────────────
# Same regression gate as dos33_save but driving a ProDOS .po image
# through BITSY BYE → BASIC → SAVE/LOAD. Skips silently when ProDOS_2_4_3.po
# isn't in disks_5.4/.

add_executable(test_prodos_save
    prodos_save_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_prodos_save PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_prodos_save PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_prodos_save PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_prodos_save PRIVATE winmm)
endif()

add_test(NAME prodos_save_smoke COMMAND test_prodos_save)
set_tests_properties(prodos_save_smoke PROPERTIES TIMEOUT 90)

# ─── Every 5.25" sector order, the real operating systems as the oracle ──
# ProDOS: the .po, its DOS-order twin, and each under the other extension
# must boot, SAVE, write back and de-skew to one identical volume (pins the
# DOS↔ProDOS skew on the WRITE side and the vol-dir sniff). DOS 3.3: the
# master and its ProDOS-order twin must boot under both extensions (pins the
# VTOC + catalog-chain sniff).
add_executable(test_sector_order
    sector_order_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_sector_order PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_sector_order PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_sector_order PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_sector_order PRIVATE winmm)
endif()

add_test(NAME sector_order_smoke COMMAND test_sector_order)
set_tests_properties(sector_order_smoke PROPERTIES
    TIMEOUT 300 LABELS slow SKIP_RETURN_CODE 77)

# ─── No-Slot Clock against a real ProDOS clock driver ───────────────────
# ProDOS 2.4.3 in D1, the a2stuff drivers disk in D2, `-/DRIVERS/NS.CLOCK.SYSTEM`
# typed at the BASIC prompt. Pins the //e $C300 window end-to-end and STATES
# the II+ limitation (the driver never probes the Monitor ROM). SKIPs without
# the drivers disk — see the test header for where it comes from.
add_executable(test_no_slot_clock_prodos_driver
    no_slot_clock_prodos_driver_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_no_slot_clock_prodos_driver PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_no_slot_clock_prodos_driver PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_no_slot_clock_prodos_driver PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_no_slot_clock_prodos_driver PRIVATE winmm)
endif()

add_test(NAME no_slot_clock_prodos_driver COMMAND test_no_slot_clock_prodos_driver)
set_tests_properties(no_slot_clock_prodos_driver PROPERTIES
    TIMEOUT 300 LABELS slow SKIP_RETURN_CODE 77)


# ─── Copy II Plus boot probe (diagnostic, not a CTest target) ────────────
add_executable(c2plus_boot_probe EXCLUDE_FROM_ALL
    c2plus_boot_probe.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Disassembler6502.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(c2plus_boot_probe PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(c2plus_boot_probe PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(c2plus_boot_probe PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(c2plus_boot_probe PRIVATE winmm)
endif()


# ─── Copy II Plus boot dump (diagnostic, not a CTest target) ─────────────
add_executable(copy2plus_boot_dump EXCLUDE_FROM_ALL
    copy2plus_boot_dump.cpp
    ${CMAKE_SOURCE_DIR}/src/ClockCard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Disassembler6502.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHardDiskCard.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(copy2plus_boot_dump PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(copy2plus_boot_dump PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(copy2plus_boot_dump PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(copy2plus_boot_dump PRIVATE winmm)
endif()


# ─── //e $C800-$CFFF auto-INTCXROM smoke test ─────────────────────────
add_executable(test_iie_c8xx
    iie_c8xx_smoke_test.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_iie_c8xx PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_iie_c8xx PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_iie_c8xx PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_iie_c8xx PRIVATE winmm)
endif()
add_test(NAME iie_c8xx_smoke COMMAND test_iie_c8xx)


# ─── HDV boot dump (diagnostic, not a CTest target) ─────────────────────
# Probe: does A2 File Cmd's VDrive driver spam the //c's printer port (the
# "crackling from the printer sound" report)? Counts each SSC's TX bytes.
add_executable(iic_a2fc_printer_port_probe EXCLUDE_FROM_ALL
    iic_a2fc_printer_port_probe.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/SuperSerialCard.cpp
    ${CMAKE_SOURCE_DIR}/src/SuperSerialCard_Lines.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(iic_a2fc_printer_port_probe PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(iic_a2fc_printer_port_probe PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()

add_executable(hdv_boot_dump EXCLUDE_FROM_ALL
    hdv_boot_dump.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Disassembler6502.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_ChatMauve.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Beam.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_LoRes7M.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Burst.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_OeDemod.cpp
    ${CMAKE_SOURCE_DIR}/src/ColourBurst.cpp
    ${CMAKE_SOURCE_DIR}/src/PalColourEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/BurstMonitor.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleWinNtsc.cpp
    ${CMAKE_SOURCE_DIR}/src/LeChatMauveCard.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHardDiskCard.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(hdv_boot_dump PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(hdv_boot_dump PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()

# CFFA boot dump — same idea via the MAME-faithful CffaCard (debug aid).
add_executable(cffa_boot_dump EXCLUDE_FROM_ALL
    cffa_boot_dump.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_ChatMauve.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Beam.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_LoRes7M.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Burst.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_OeDemod.cpp
    ${CMAKE_SOURCE_DIR}/src/ColourBurst.cpp
    ${CMAKE_SOURCE_DIR}/src/PalColourEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/BurstMonitor.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleWinNtsc.cpp
    ${CMAKE_SOURCE_DIR}/src/LeChatMauveCard.cpp
    ${CMAKE_SOURCE_DIR}/src/CffaCard.cpp
    ${CMAKE_SOURCE_DIR}/src/AtaBlockDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(cffa_boot_dump PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(cffa_boot_dump PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(hdv_boot_dump PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(hdv_boot_dump PRIVATE winmm)
endif()


# ─── Apple IIe memory smoke test ──────────────────────────────────────────
# Pins the auxiliary 64 KB bank, the IIe paging soft switches (80STORE,
# RAMRD, RAMWRT, INTCXROM, ALTZP, SLOTC3ROM, 80COL, ALTCHAR), the status
# reads at $C013-$C018, $C01E, $C01F, and the internal I/O ROM dispatch
# at $C100-$CFFF (with the SLOTC3ROM exception for $C300-$C3FF). Includes
# an Apple II+ regression assertion (IIe paths must be gated behind
# setIIEMode(true)).
add_executable(test_iie_memory
    iie_memory_smoke_test.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_iie_memory PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_iie_memory PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_iie_memory PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_iie_memory PRIVATE winmm)
endif()

add_test(NAME iie_memory_smoke COMMAND test_iie_memory)
set_tests_properties(iie_memory_smoke PROPERTIES TIMEOUT 5)

# ─── Paging latches the snapshot / the CPU view used to get wrong ─────────
# Bug hunt #13 (2026-09-09). Two pins:
#   * the $C800-$CFFE expansion-window OWNER now travels in Memory's MEX blob
#     (tenth byte of the paging/IOU section, 0 = unclaimed) — `intC8Rom` was
#     already there, its slot-side partner was in no section at all, so a
#     rewind whose PC sat in a card's expansion ROM came back on the floating
#     bus;
#   * `peekCpuWriteTarget` resolves the LANGUAGE CARD's write target, which is
#     RAM whenever write-enable is set even while reads see ROM — the power-on
#     latch pair. The Memory Viewer's undo record used to hold the ROM byte and
#     pushed it into LC RAM.
add_executable(test_mem_paging_latch_snapshot
    mem_paging_latch_snapshot_test.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_mem_paging_latch_snapshot PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_mem_paging_latch_snapshot PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_mem_paging_latch_snapshot PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_mem_paging_latch_snapshot PRIVATE winmm)
endif()

add_test(NAME mem_paging_latch_snapshot COMMAND test_mem_paging_latch_snapshot)
set_tests_properties(mem_paging_latch_snapshot PROPERTIES TIMEOUT 5)

# ─── Input I/O (keyboard / paddles / buttons) ────────────────────────────
# The behaviour-preserving safety net for the Memory god-object split
# (extract Keyboard + PaddleInputs): pins the $C000/$C010 latch, the
# $C061-$C063 buttons + Open/Solid-Apple, and the $C064-$C067 paddle RC
# timing with the $C070 re-arm, all through memRead/memWrite. Written before
# the split so the extraction has something to be checked against.
add_executable(test_input_io
    input_io_smoke_test.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_input_io PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_input_io PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_input_io PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_input_io PRIVATE winmm)
endif()

add_test(NAME input_io_smoke COMMAND test_input_io)
set_tests_properties(input_io_smoke PROPERTIES TIMEOUT 5)


# ─── RamWorks III smoke test ─────────────────────────────────────────────
# Pins the Applied Engineering aux-slot RAM expansion port — verbatim
# against MAME src/devices/bus/a2bus/a2eramworks3.cpp. Covers the
# $C071/3/5/7 bank-select predicate, the `data & 0x7F` mask, bank
# isolation across the 80-KB stride memcpy swap, the IIe-only gating,
# and the cold-reset bank-0 snap.
add_executable(test_ramworks
    ramworks_smoke_test.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_ramworks PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_ramworks PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_ramworks PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_ramworks PRIVATE winmm)
endif()

add_test(NAME ramworks_smoke COMMAND test_ramworks)
set_tests_properties(ramworks_smoke PROPERTIES TIMEOUT 5)


# ─── IIe Language Card + ALTZP + RAMRD/WRT smoke test ────────────────────
# Pins the ProDOS-style LC paging sequences that the existing iie_memory
# test only partially covers: the prewrite latch under all four mode bits,
# ALTZP swapping the entire LC view to aux banks (incl. the shared $E000+
# 8 KB), and the write-enable surviving an ALTZP toggle.

add_executable(test_iie_lc_paging
    iie_lc_paging_smoke_test.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_iie_lc_paging PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_iie_lc_paging PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_iie_lc_paging PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_iie_lc_paging PRIVATE winmm)
endif()

add_test(NAME iie_lc_paging_smoke COMMAND test_iie_lc_paging)
set_tests_properties(iie_lc_paging_smoke PROPERTIES TIMEOUT 5)


# ─── IIe Double Hi-Res rendering smoke test ───────────────────────────────
# Pins the DHGR soft switches ($C05E/$C05F gated by iieMode), the 4-dot
# color-cell decode through the lo-res palette, the aux-then-main byte
# interleave, and the dispatcher's fall-back to 280-wide HGR when DHGR
# is disabled. Also exercises the mono phosphor tint path.
add_executable(test_dhgr_render
    dhgr_render_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_ChatMauve.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Beam.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_LoRes7M.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Burst.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_OeDemod.cpp
    ${CMAKE_SOURCE_DIR}/src/ColourBurst.cpp
    ${CMAKE_SOURCE_DIR}/src/PalColourEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/BurstMonitor.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleWinNtsc.cpp
    ${CMAKE_SOURCE_DIR}/src/LeChatMauveCard.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_dhgr_render PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_dhgr_render PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_dhgr_render PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_dhgr_render PRIVATE winmm)
endif()

add_test(NAME dhgr_render_smoke COMMAND test_dhgr_render)
set_tests_properties(dhgr_render_smoke PROPERTIES TIMEOUT 5)

# DHGR NTSC phase offset — OE CPU demod vs MAME LUT anchor.
add_executable(test_dhgr_phase_signal
    dhgr_phase_signal_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_ChatMauve.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Beam.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_LoRes7M.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Burst.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_OeDemod.cpp
    ${CMAKE_SOURCE_DIR}/src/ColourBurst.cpp
    ${CMAKE_SOURCE_DIR}/src/PalColourEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/BurstMonitor.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleWinNtsc.cpp
    ${CMAKE_SOURCE_DIR}/src/LeChatMauveCard.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_dhgr_phase_signal PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_dhgr_phase_signal PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_dhgr_phase_signal PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_dhgr_phase_signal PRIVATE winmm)
endif()

add_test(NAME dhgr_phase_signal COMMAND test_dhgr_phase_signal)
set_tests_properties(dhgr_phase_signal PROPERTIES TIMEOUT 5)

add_executable(test_beam_race_composite
    beam_race_composite_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_ChatMauve.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Beam.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_LoRes7M.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Burst.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_OeDemod.cpp
    ${CMAKE_SOURCE_DIR}/src/ColourBurst.cpp
    ${CMAKE_SOURCE_DIR}/src/PalColourEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/BurstMonitor.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleWinNtsc.cpp
    ${CMAKE_SOURCE_DIR}/src/LeChatMauveCard.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_beam_race_composite PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_beam_race_composite PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_beam_race_composite PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_beam_race_composite PRIVATE winmm)
endif()

add_test(NAME beam_race_composite COMMAND test_beam_race_composite)
set_tests_properties(beam_race_composite PROPERTIES TIMEOUT 5)

# Horizontal (mid-scanline, per-byte-column) beam-racing split — left window
# HGR, right window TEXT on the same line.
add_executable(test_horizontal_split
    horizontal_split_smoke.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_ChatMauve.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Beam.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_LoRes7M.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Burst.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_OeDemod.cpp
    ${CMAKE_SOURCE_DIR}/src/ColourBurst.cpp
    ${CMAKE_SOURCE_DIR}/src/PalColourEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/BurstMonitor.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleWinNtsc.cpp
    ${CMAKE_SOURCE_DIR}/src/LeChatMauveCard.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_horizontal_split PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_horizontal_split PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_horizontal_split PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_horizontal_split PRIVATE winmm)
endif()

add_test(NAME horizontal_split COMMAND test_horizontal_split)
set_tests_properties(horizontal_split PROPERTIES TIMEOUT 5)

add_executable(test_raster_switch_kind_offset
    raster_switch_kind_offset_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_ChatMauve.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Beam.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_LoRes7M.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Burst.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_OeDemod.cpp
    ${CMAKE_SOURCE_DIR}/src/ColourBurst.cpp
    ${CMAKE_SOURCE_DIR}/src/PalColourEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/BurstMonitor.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleWinNtsc.cpp
    ${CMAKE_SOURCE_DIR}/src/LeChatMauveCard.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_raster_switch_kind_offset PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_raster_switch_kind_offset PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_raster_switch_kind_offset PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_raster_switch_kind_offset PRIVATE winmm)
endif()

add_test(NAME raster_switch_kind_offset COMMAND test_raster_switch_kind_offset)
set_tests_properties(raster_switch_kind_offset PROPERTIES TIMEOUT 5)

# Same horizontal split, but pinned in the composite signal (fillCompositeSignal)
# — left window HGR waveform, right window TEXT waveform on the same line.
add_executable(test_horizontal_split_composite
    horizontal_split_composite_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_ChatMauve.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Beam.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_LoRes7M.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Burst.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_OeDemod.cpp
    ${CMAKE_SOURCE_DIR}/src/ColourBurst.cpp
    ${CMAKE_SOURCE_DIR}/src/PalColourEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/BurstMonitor.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleWinNtsc.cpp
    ${CMAKE_SOURCE_DIR}/src/LeChatMauveCard.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_horizontal_split_composite PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_horizontal_split_composite PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_horizontal_split_composite PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_horizontal_split_composite PRIVATE winmm)
endif()

add_test(NAME horizontal_split_composite COMMAND test_horizontal_split_composite)
set_tests_properties(horizontal_split_composite PROPERTIES TIMEOUT 5)

# Horizontal split across the 560-wide IIe path (frame80): DHGR left, 80-col
# text right on the same line, via renderInternalSegment's save/restore window.
add_executable(test_horizontal_split_560
    horizontal_split_560_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_ChatMauve.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Beam.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_LoRes7M.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Burst.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_OeDemod.cpp
    ${CMAKE_SOURCE_DIR}/src/ColourBurst.cpp
    ${CMAKE_SOURCE_DIR}/src/PalColourEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/BurstMonitor.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleWinNtsc.cpp
    ${CMAKE_SOURCE_DIR}/src/LeChatMauveCard.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_horizontal_split_560 PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_horizontal_split_560 PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_horizontal_split_560 PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_horizontal_split_560 PRIVATE winmm)
endif()

add_test(NAME horizontal_split_560 COMMAND test_horizontal_split_560)
set_tests_properties(horizontal_split_560 PROPERTIES TIMEOUT 5)

# $C050-$C057 timings measured on real hardware (audit apple2video
# 2026-11-01, Rapport 2): a mid-line TEXT/MIXED flip lands one column right
# of a PAGE2 flip (AppleWin GH#656, MAME PR #15247 photos), and the read
# that flips a mode returns the floating bus of the mode BEFORE it
# (TomHarte/CLK#1204, real //e). See video_switch_latency_test.cpp.
add_executable(test_video_switch_latency
    video_switch_latency_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_ChatMauve.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Beam.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_LoRes7M.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Burst.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_OeDemod.cpp
    ${CMAKE_SOURCE_DIR}/src/ColourBurst.cpp
    ${CMAKE_SOURCE_DIR}/src/PalColourEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/BurstMonitor.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleWinNtsc.cpp
    ${CMAKE_SOURCE_DIR}/src/LeChatMauveCard.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_video_switch_latency PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_video_switch_latency PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_video_switch_latency PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_video_switch_latency PRIVATE winmm)
endif()

add_test(NAME video_switch_latency COMMAND test_video_switch_latency)
set_tests_properties(video_switch_latency PROPERTIES TIMEOUT 5)

# DIX "MODPAGE" technique probe: per-scanline mid-line $C054/$C055 page flip →
# HGR page 1 left, HGR page 2 right on the same line (the French Touch DIX
# beam-raced effect). Validates the *rendering* half of DIX validation.
add_executable(test_dix_modpage_split
    dix_modpage_split_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_ChatMauve.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Beam.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_LoRes7M.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Burst.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_OeDemod.cpp
    ${CMAKE_SOURCE_DIR}/src/ColourBurst.cpp
    ${CMAKE_SOURCE_DIR}/src/PalColourEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/BurstMonitor.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleWinNtsc.cpp
    ${CMAKE_SOURCE_DIR}/src/LeChatMauveCard.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_dix_modpage_split PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_dix_modpage_split PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_dix_modpage_split PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_dix_modpage_split PRIVATE winmm)
endif()

add_test(NAME dix_modpage_split COMMAND test_dix_modpage_split)
set_tests_properties(dix_modpage_split PROPERTIES TIMEOUT 5)

# $C019 intra-line phase: the VBL'/DISPLAY edge sits 13 cycles BEFORE the
# 65-cycle line boundary (hpos 52), per French Touch MAD EFFECT's own
# cycle-annotated source. Pins the *timing* half of the DIX/French Touch
# validation the way dix_modpage_split pins the rendering half.
add_executable(test_vbl_edge_phase
    vbl_edge_phase_test.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_vbl_edge_phase PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_vbl_edge_phase PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_vbl_edge_phase PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_vbl_edge_phase PRIVATE winmm)
endif()

add_test(NAME vbl_edge_phase COMMAND test_vbl_edge_phase)
set_tests_properties(vbl_edge_phase PROPERTIES TIMEOUT 10)

# 6522 T1 continuous period == latch + 2. Header-only VIA, so no extra
# sources. Guards the frame clock every beam-raced Mockingboard demo uses.
add_executable(test_via_t1_period via_t1_period_test.cpp)
target_include_directories(test_via_t1_period PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME via_t1_continuous_period COMMAND test_via_t1_period)
set_tests_properties(via_t1_continuous_period PROPERTIES TIMEOUT 10)

add_executable(test_via_t1_rearm_chain via_t1_rearm_chain_test.cpp)
target_include_directories(test_via_t1_rearm_chain PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME via_t1_rearm_chain COMMAND test_via_t1_rearm_chain)
set_tests_properties(via_t1_rearm_chain PROPERTIES TIMEOUT 10)

# MAD EFFECT beam-phase probe — diagnostic only (needs the demo disk), so it
# is built but NOT registered with ctest.
add_executable(madef_phase_probe EXCLUDE_FROM_ALL
    madef_phase_probe.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_ChatMauve.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Beam.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_LoRes7M.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Burst.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_OeDemod.cpp
    ${CMAKE_SOURCE_DIR}/src/ColourBurst.cpp
    ${CMAKE_SOURCE_DIR}/src/PalColourEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/BurstMonitor.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleWinNtsc.cpp
    ${CMAKE_SOURCE_DIR}/src/LeChatMauveCard.cpp
    ${CMAKE_SOURCE_DIR}/src/Mockingboard.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Formant.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Native.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263PhonemeData.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/FloppySoundDevice.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(madef_phase_probe PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(madef_phase_probe PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(madef_phase_probe PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(madef_phase_probe PRIVATE winmm)
endif()

# Ultima V WOZ "Save Music Configuration" probe — diagnostic only (needs the
# game disk), so it is built but NOT registered with ctest.
add_executable(u5_woz_save_probe EXCLUDE_FROM_ALL
    u5_woz_save_probe.cpp
    ${CMAKE_SOURCE_DIR}/src/Mockingboard.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Formant.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Native.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263PhonemeData.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/FloppySoundDevice.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(u5_woz_save_probe PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(u5_woz_save_probe PRIVATE ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(u5_woz_save_probe PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(u5_woz_save_probe PRIVATE winmm)
endif()

# DIGIDREAM 2 AY register trace — diagnostic only (needs the demo disk +
# roms/), so it is built but NOT registered with ctest.
add_executable(dd2_ay_trace EXCLUDE_FROM_ALL
    dd2_ay_trace.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_ChatMauve.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Beam.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_LoRes7M.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Burst.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_OeDemod.cpp
    ${CMAKE_SOURCE_DIR}/src/ColourBurst.cpp
    ${CMAKE_SOURCE_DIR}/src/PalColourEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/BurstMonitor.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleWinNtsc.cpp
    ${CMAKE_SOURCE_DIR}/src/LeChatMauveCard.cpp
    ${CMAKE_SOURCE_DIR}/src/Mockingboard.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Formant.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Native.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263PhonemeData.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/FloppySoundDevice.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(dd2_ay_trace PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(dd2_ay_trace PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(dd2_ay_trace PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(dd2_ay_trace PRIVATE winmm)
endif()

# PAL 50 Hz machine timing: VideoTiming table + frameCycleToPos 262↔312 geometry
# + Memory scanline stamping under the active standard.
add_executable(test_pal_timing
    pal_timing_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_ChatMauve.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Beam.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_LoRes7M.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Burst.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_OeDemod.cpp
    ${CMAKE_SOURCE_DIR}/src/ColourBurst.cpp
    ${CMAKE_SOURCE_DIR}/src/PalColourEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/BurstMonitor.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleWinNtsc.cpp
    ${CMAKE_SOURCE_DIR}/src/LeChatMauveCard.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_pal_timing PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_pal_timing PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_pal_timing PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_pal_timing PRIVATE winmm)
endif()

add_test(NAME pal_timing COMMAND test_pal_timing)
set_tests_properties(pal_timing PROPERTIES TIMEOUT 5)

# Per-video-frame publication of the beam-racing event log (the 50 Hz worker /
# 60 Hz UI handoff): events surface only at video-frame boundaries, published
# frames are re-consumable copies, resets purge the logs, legacy bracket kept.
add_executable(test_video_event_publish
    video_event_publish_test.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_video_event_publish PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_video_event_publish PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_video_event_publish PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_video_event_publish PRIVATE winmm)
endif()

add_test(NAME video_event_publish COMMAND test_video_event_publish)
set_tests_properties(video_event_publish PROPERTIES TIMEOUT 5)

# Double-buffer page-flip heuristic: a lone-direction PAGE2 flip applies
# frame-wide (no tear against mid-redraw RAM); two-direction frames keep the
# exact beam-raced replay.
# ─── Mixed-mode text band across a beam split ─────────────────────────────
# fillCompositeSignal blanks scanlines [160,192) for every band that is
# mixed GRAPHICS and lets patchMixedTextBand composite crisp text over the
# demodulated picture. The gate for that patch used to be the frame's FINAL
# soft-switch state, so a frame that left mixed mode inside the band ($C052
# at scanline 170 — the French Touch raster shape) showed ten black
# scanlines in the three composite pipelines while the LUT/mono ones painted
# text rows 20-21. (Bug hunt #12, 2026-09-09.)
add_executable(test_mixed_band_beam_split
    mixed_band_beam_split_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_ChatMauve.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Beam.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_LoRes7M.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Burst.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_OeDemod.cpp
    ${CMAKE_SOURCE_DIR}/src/ColourBurst.cpp
    ${CMAKE_SOURCE_DIR}/src/PalColourEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/BurstMonitor.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleWinNtsc.cpp
    ${CMAKE_SOURCE_DIR}/src/LeChatMauveCard.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_mixed_band_beam_split PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_mixed_band_beam_split PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_mixed_band_beam_split PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_mixed_band_beam_split PRIVATE winmm)
endif()

add_test(NAME mixed_band_beam_split COMMAND test_mixed_band_beam_split)
set_tests_properties(mixed_band_beam_split PROPERTIES TIMEOUT 10)

add_executable(test_drol_pageflip_render
    drol_pageflip_render_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_ChatMauve.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Beam.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_LoRes7M.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Burst.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_OeDemod.cpp
    ${CMAKE_SOURCE_DIR}/src/ColourBurst.cpp
    ${CMAKE_SOURCE_DIR}/src/PalColourEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/BurstMonitor.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleWinNtsc.cpp
    ${CMAKE_SOURCE_DIR}/src/LeChatMauveCard.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_drol_pageflip_render PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_drol_pageflip_render PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_drol_pageflip_render PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_drol_pageflip_render PRIVATE winmm)
endif()

add_test(NAME drol_pageflip_render COMMAND test_drol_pageflip_render)
set_tests_properties(drol_pageflip_render PROPERTIES TIMEOUT 5)

# ─── Beam view: the tube at THIS cycle (French Touch, 2026-11-25) ────────────
add_executable(test_beam_view
    beam_view_test.cpp
    ${CMAKE_SOURCE_DIR}/src/ScreenProbe.cpp
    ${CMAKE_SOURCE_DIR}/src/FetchedPagesFile.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_ChatMauve.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Beam.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_LoRes7M.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Burst.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_OeDemod.cpp
    ${CMAKE_SOURCE_DIR}/src/ColourBurst.cpp
    ${CMAKE_SOURCE_DIR}/src/PalColourEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/BurstMonitor.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleWinNtsc.cpp
    ${CMAKE_SOURCE_DIR}/src/LeChatMauveCard.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_beam_view PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_beam_view PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_beam_view PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_beam_view PRIVATE winmm)
endif()
add_test(NAME beam_view COMMAND test_beam_view)
set_tests_properties(beam_view PROPERTIES TIMEOUT 5)

# DROL page-flip probe (diagnostic executable, no add_test): boots the real
# Drol.dsk and reports where its $C054/$C055 flips land in the video frame.
add_executable(test_drol_probe
    drol_probe.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_drol_probe PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_drol_probe PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_drol_probe PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_drol_probe PRIVATE winmm)
endif()

# Disk II motor coast (556 one-shot) on the legacy nibble gate: $C0E8 keeps
# the spindle driven ~1 s (RWTS's pre-$C0E9 spin check depends on it), $C0E9
# cancels, then the drive really stops. The instant stop this replaces made
# every headless RWTS call pay the one-second motor-on wait.
add_executable(test_diskii_motor_coast
    diskii_motor_coast_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_diskii_motor_coast PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_diskii_motor_coast PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_diskii_motor_coast PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_diskii_motor_coast PRIVATE winmm)
endif()
add_test(NAME diskii_motor_coast COMMAND test_diskii_motor_coast)

# A pending head step does not survive a rewind (bug hunt 2026-10-27).
add_executable(test_diskii_step_rewind
    diskii_step_rewind_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_diskii_step_rewind PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_diskii_step_rewind PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_diskii_step_rewind PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_diskii_step_rewind PRIVATE winmm)
endif()
add_test(NAME diskii_step_rewind COMMAND test_diskii_step_rewind)
set_tests_properties(diskii_motor_coast PROPERTIES TIMEOUT 10)

# Purplesoft demo screens on an Eve, frozen (docs/chatmauve_plan.md P2 pin):
# boots the maker's demos disk, runs DEMO GR16K (table IX-1's five AN3-off
# modes) and DEMO TEXTE (the six text screens), hashes every stable screen.
# Regenerate with POM2_GOLDEN_RECORD=1 after an intentional timing or
# decode change. SKIPs when roms/ or the demos disk is absent.
add_executable(test_purplesoft_eve_screens
    purplesoft_eve_screens_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_ChatMauve.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Beam.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_LoRes7M.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Burst.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_OeDemod.cpp
    ${CMAKE_SOURCE_DIR}/src/ColourBurst.cpp
    ${CMAKE_SOURCE_DIR}/src/PalColourEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/BurstMonitor.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleWinNtsc.cpp
    ${CMAKE_SOURCE_DIR}/src/LeChatMauveCard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_purplesoft_eve_screens PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_purplesoft_eve_screens PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_purplesoft_eve_screens PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_purplesoft_eve_screens PRIVATE winmm)
endif()
add_test(NAME purplesoft_eve_screens COMMAND test_purplesoft_eve_screens
         WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
set_tests_properties(purplesoft_eve_screens PROPERTIES TIMEOUT 120)

# DISPLAY-011: Le Chat Mauve Féline — Arlequin and Extasie stable screens.
add_executable(test_chatmauve_feline_screens
    chatmauve_feline_screens_test.cpp
    ${CMAKE_SOURCE_DIR}/src/MC6821.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_ChatMauve.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Beam.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_LoRes7M.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Burst.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_OeDemod.cpp
    ${CMAKE_SOURCE_DIR}/src/ColourBurst.cpp
    ${CMAKE_SOURCE_DIR}/src/PalColourEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/BurstMonitor.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleWinNtsc.cpp
    ${CMAKE_SOURCE_DIR}/src/LeChatMauveCard.cpp
    ${CMAKE_SOURCE_DIR}/src/MouseCardAppleWin.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_chatmauve_feline_screens PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_chatmauve_feline_screens PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_chatmauve_feline_screens PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_chatmauve_feline_screens PRIVATE winmm)
endif()
add_test(NAME chatmauve_feline_screens COMMAND test_chatmauve_feline_screens
         WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
set_tests_properties(chatmauve_feline_screens PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77)

# Extasie mouse probe (diagnostic executable, no add_test): boots the Chat
# Mauve mixed-mode program with a Féline + AppleWin-HLE mouse, dumps what it
# shows, logs every device-select write, injects host-mouse motion.
add_executable(test_extasie_mouse_probe
    extasie_mouse_probe.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_ChatMauve.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Beam.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_LoRes7M.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Burst.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_OeDemod.cpp
    ${CMAKE_SOURCE_DIR}/src/ColourBurst.cpp
    ${CMAKE_SOURCE_DIR}/src/PalColourEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/BurstMonitor.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleWinNtsc.cpp
    ${CMAKE_SOURCE_DIR}/src/LeChatMauveCard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/MouseCardAppleWin.cpp
    ${CMAKE_SOURCE_DIR}/src/IIcMouse.cpp
    ${CMAKE_SOURCE_DIR}/src/MouseCard.cpp
    ${CMAKE_SOURCE_DIR}/src/M68705P3.cpp
    ${CMAKE_SOURCE_DIR}/src/MC6821.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_extasie_mouse_probe PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_extasie_mouse_probe PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_extasie_mouse_probe PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_extasie_mouse_probe PRIVATE winmm)
endif()

# Purplesoft-on-an-Eve probe (diagnostic executable, no add_test): boots the
# card maker's demo disk with a Le Chat Mauve Eve, types a RUN, logs the Eve
# switch changes against what the card decodes, writes PPM frames.
add_executable(test_purplesoft_eve_probe
    purplesoft_eve_probe.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_ChatMauve.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Beam.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_LoRes7M.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Burst.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_OeDemod.cpp
    ${CMAKE_SOURCE_DIR}/src/ColourBurst.cpp
    ${CMAKE_SOURCE_DIR}/src/PalColourEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/BurstMonitor.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleWinNtsc.cpp
    ${CMAKE_SOURCE_DIR}/src/LeChatMauveCard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_purplesoft_eve_probe PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_purplesoft_eve_probe PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_purplesoft_eve_probe PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_purplesoft_eve_probe PRIVATE winmm)
endif()

# Vapor lock: floating-bus scanner tracks the beam, a real 6502 poll loop locks,
# and the geometry follows the PAL/NTSC video standard (312 vs 262 lines).
add_executable(test_vapor_lock
    vapor_lock_test.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_vapor_lock PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_vapor_lock PRIVATE ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_vapor_lock PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_vapor_lock PRIVATE winmm)
endif()
add_test(NAME vapor_lock COMMAND test_vapor_lock)
set_tests_properties(vapor_lock PROPERTIES TIMEOUT 10)

# 6522 Timer-2 one-shot underflow timing (MAME TIMER2_VALUE + IFR_DELAY = N+3):
# the Mockingboard-T2 frame sync French Touch / DIX use for beam-raced effects.
add_executable(test_via_t2_timing via_t2_timing_test.cpp)
target_include_directories(test_via_t2_timing PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME via_t2_timing COMMAND test_via_t2_timing)
set_tests_properties(via_t2_timing PROPERTIES TIMEOUT 5)

# OE demod parity — GPU shader formula must match renderCompositeOeCpu().
add_executable(test_oe_demod_gpu_cpu_parity
    oe_demod_gpu_cpu_parity_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_ChatMauve.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Beam.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_LoRes7M.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Burst.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_OeDemod.cpp
    ${CMAKE_SOURCE_DIR}/src/ColourBurst.cpp
    ${CMAKE_SOURCE_DIR}/src/PalColourEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/BurstMonitor.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleWinNtsc.cpp
    ${CMAKE_SOURCE_DIR}/src/LeChatMauveCard.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_oe_demod_gpu_cpu_parity PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_oe_demod_gpu_cpu_parity PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_oe_demod_gpu_cpu_parity PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_oe_demod_gpu_cpu_parity PRIVATE winmm)
endif()

add_test(NAME oe_demod_gpu_cpu_parity COMMAND test_oe_demod_gpu_cpu_parity)
set_tests_properties(oe_demod_gpu_cpu_parity PROPERTIES TIMEOUT 5)

add_executable(test_text_oecpu_crisp
    text_oecpu_crisp_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_ChatMauve.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Beam.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_LoRes7M.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Burst.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_OeDemod.cpp
    ${CMAKE_SOURCE_DIR}/src/ColourBurst.cpp
    ${CMAKE_SOURCE_DIR}/src/PalColourEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/BurstMonitor.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleWinNtsc.cpp
    ${CMAKE_SOURCE_DIR}/src/LeChatMauveCard.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_text_oecpu_crisp PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_text_oecpu_crisp PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_text_oecpu_crisp PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_text_oecpu_crisp PRIVATE winmm)
endif()

add_test(NAME text_oecpu_crisp COMMAND test_text_oecpu_crisp)
set_tests_properties(text_oecpu_crisp PROPERTIES TIMEOUT 5)

# ─── Double lo-res dot phase vs MAME lores_update<Double> ─────────────────
# Pins the DLGR bit stream (composite signal + MonoWhite framebuffer) against
# MAME's own word builder, and the is_80_column demod phase term that goes
# with it. Fails on the pre-fix tree at (y=0,x=7).
# (Bug hunt #15, 2026-09-09.)
add_executable(test_dlgr_mame_phase
    dlgr_mame_phase_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_ChatMauve.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Beam.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_LoRes7M.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Burst.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_OeDemod.cpp
    ${CMAKE_SOURCE_DIR}/src/ColourBurst.cpp
    ${CMAKE_SOURCE_DIR}/src/PalColourEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/BurstMonitor.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleWinNtsc.cpp
    ${CMAKE_SOURCE_DIR}/src/LeChatMauveCard.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_dlgr_mame_phase PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_dlgr_mame_phase PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_dlgr_mame_phase PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_dlgr_mame_phase PRIVATE winmm)
endif()

add_test(NAME dlgr_mame_phase COMMAND test_dlgr_mame_phase)
set_tests_properties(dlgr_mame_phase PROPERTIES TIMEOUT 10)

# Double Lo-Res (DLGR) — 80-col lo-res, aux+main with rotl4 on the aux nibble.
add_executable(test_dlgr_render
    dlgr_render_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_ChatMauve.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Beam.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_LoRes7M.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Burst.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_OeDemod.cpp
    ${CMAKE_SOURCE_DIR}/src/ColourBurst.cpp
    ${CMAKE_SOURCE_DIR}/src/PalColourEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/BurstMonitor.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleWinNtsc.cpp
    ${CMAKE_SOURCE_DIR}/src/LeChatMauveCard.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_dlgr_render PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_dlgr_render PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_dlgr_render PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_dlgr_render PRIVATE winmm)
endif()

add_test(NAME dlgr_render_smoke COMMAND test_dlgr_render)
set_tests_properties(dlgr_render_smoke PROPERTIES TIMEOUT 5)

# ─── Display golden-hash oracle (Phase 0 refactor net) ────────────────────
# Freezes the byte-for-byte output of every CPU decode path (scene × colour
# pipeline) + the composite signal generator, so the display layering
# refactor can prove behaviour-preservation. Regenerate goldens with
# POM2_GOLDEN_RECORD=1. See display_golden_hash_test.cpp header.
add_executable(test_display_golden
    display_golden_hash_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_ChatMauve.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Beam.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_LoRes7M.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Burst.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_OeDemod.cpp
    ${CMAKE_SOURCE_DIR}/src/ColourBurst.cpp
    ${CMAKE_SOURCE_DIR}/src/PalColourEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/BurstMonitor.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleWinNtsc.cpp
    ${CMAKE_SOURCE_DIR}/src/LeChatMauveCard.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_display_golden PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_definitions(test_display_golden PRIVATE
    POM2_TEST_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
if(UNIX AND NOT APPLE)
    target_link_libraries(test_display_golden PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_display_golden PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_display_golden PRIVATE winmm)
endif()

add_test(NAME display_golden_hash COMMAND test_display_golden)
set_tests_properties(display_golden_hash PROPERTIES TIMEOUT 10)

# ─── 8K international //e video ROM: bank selection ──────────────────────
# Pins that collapsing an 8K two-bank dump (342-0274-a.e9, FR-CA + US) to the
# selected bank yields byte-identical normalized glyphs to POM2's standalone
# 4K dumps of the same sets. Soft-skips without the user-provided ROMs.
add_executable(test_char_rom_8k_bank
    char_rom_8k_bank_test.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_char_rom_8k_bank PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_char_rom_8k_bank PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_char_rom_8k_bank PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_char_rom_8k_bank PRIVATE winmm)
endif()

add_test(NAME char_rom_8k_bank COMMAND test_char_rom_8k_bank
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(char_rom_8k_bank PROPERTIES TIMEOUT 15)

# ─── Static-text frame-skip equivalence (dirty-region tracking) ───────────
# Runs two machines in lockstep — one display allowed to take the static-text
# fast path, one forced to repaint every frame — and requires bit-identical
# framebuffers over a script that covers FLASH phase flips, page/80col/ALTCHAR
# toggles, TEXT<->graphics<->MIXED and beam-raced mid-frame splits, under BOTH
# NTSC and PAL. See display_dirty_skip_test.cpp header.
add_executable(test_display_dirty_skip
    display_dirty_skip_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_ChatMauve.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Beam.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_LoRes7M.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Burst.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_OeDemod.cpp
    ${CMAKE_SOURCE_DIR}/src/ColourBurst.cpp
    ${CMAKE_SOURCE_DIR}/src/PalColourEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/BurstMonitor.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleWinNtsc.cpp
    ${CMAKE_SOURCE_DIR}/src/LeChatMauveCard.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_display_dirty_skip PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_display_dirty_skip PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_display_dirty_skip PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_display_dirty_skip PRIVATE winmm)
endif()

add_test(NAME display_dirty_skip COMMAND test_display_dirty_skip)
set_tests_properties(display_dirty_skip PROPERTIES TIMEOUT 30)

# An empty drive must not hang the guest: the bit-level LSS used to freeze
# its data register for an unloaded drive, so the universal
# `LDA $C08C,X / BPL` nibble wait never exited (Ultima V $D407, drive 2).
# See diskii_empty_drive_test.cpp header.
add_executable(test_diskii_empty_drive
    diskii_empty_drive_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/FloppySoundDevice.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_diskii_empty_drive PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_diskii_empty_drive PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_diskii_empty_drive PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_diskii_empty_drive PRIVATE winmm)
endif()

add_test(NAME diskii_empty_drive COMMAND test_diskii_empty_drive
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(diskii_empty_drive PROPERTIES TIMEOUT 60)

# TNFS client against an in-process stub server (no network needed): session
# id adopted from the MOUNT response header, multi-chunk reads, a READ reply
# split across TCP segments, and the UDP fallback when TCP is refused.
#
# Plus the WIRING on top of it (TnfsMedia): the URL parser, which is where a
# command line or a text field reaches this, and fetch-to-cache including the
# second call that must NOT go back to the server.
add_executable(test_tnfs_client
    tnfs_client_test.cpp
    ${CMAKE_SOURCE_DIR}/src/TnfsClient.cpp
    ${CMAKE_SOURCE_DIR}/src/TnfsMedia.cpp
)
target_include_directories(test_tnfs_client PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_tnfs_client PRIVATE Threads::Threads)
endif()
if(APPLE)
    target_link_libraries(test_tnfs_client PRIVATE Threads::Threads)
endif()
if(WIN32)
    target_link_libraries(test_tnfs_client PRIVATE ws2_32)
endif()

add_test(NAME tnfs_client COMMAND test_tnfs_client)
set_tests_properties(tnfs_client PROPERTIES TIMEOUT 90)

# The same client against a server that LIES: a READ declaring more bytes
# than were asked for, a directory that never ends, replies answering another
# command. Every case below was a live defect — TnfsClient talks to public
# servers POM2 neither owns nor audits, so its bounds are load-bearing.
add_executable(test_tnfs_client_hostile
    tnfs_client_hostile_test.cpp
    ${CMAKE_SOURCE_DIR}/src/TnfsClient.cpp
)
target_include_directories(test_tnfs_client_hostile PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(NOT WIN32)
    target_link_libraries(test_tnfs_client_hostile PRIVATE Threads::Threads)
else()
    target_link_libraries(test_tnfs_client_hostile PRIVATE ws2_32)
endif()

add_test(NAME tnfs_client_hostile COMMAND test_tnfs_client_hostile)
set_tests_properties(tnfs_client_hostile PROPERTIES TIMEOUT 90)

# POM2's built-in N: against an in-process HTTP stub (no network in CI):
# devicespec parsing, body-only delivery, the 512-byte status cap and the
# connected flag guest read loops end on. See the test header.
add_executable(test_fujinet_net_device
    fujinet_net_device_test.cpp
    ${CMAKE_SOURCE_DIR}/src/FujiNetNetDevice.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_fujinet_net_device PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(NOT WIN32)
    target_link_libraries(test_fujinet_net_device PRIVATE Threads::Threads)
else()
    target_link_libraries(test_fujinet_net_device PRIVATE ws2_32)
endif()

add_test(NAME fujinet_net_device COMMAND test_fujinet_net_device)
set_tests_properties(fujinet_net_device PROPERTIES TIMEOUT 90)

# Differential pin of the inline Memory::memRead()/memWrite() fast paths
# against memReadSlow()/memWriteSlow(): every address × every paging state
# that feeds the fast-path conditions (INTCXROM/SLOTC3ROM/INTC8ROM, LC RAM,
# RAMRD/RAMWRT/ALTZP/80STORE/PAGE2/HIRES). See bus_fastpath_test.cpp header.
add_executable(test_bus_fastpath
    bus_fastpath_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/FloppySoundDevice.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_bus_fastpath PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_bus_fastpath PRIVATE ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_bus_fastpath PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_bus_fastpath PRIVATE winmm)
endif()
add_test(NAME bus_fastpath COMMAND test_bus_fastpath WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(bus_fastpath PROPERTIES TIMEOUT 120)

# Memory::peekCpuView / snapshotCpuView / peekCpuWriteTarget — the
# side-effect-free PAGED view the Debugger and Memory Viewer read instead of
# Memory::data(). Same paging matrix as bus_fastpath; also asserts that
# sweeping all 64 KiB leaves the machine bit-identical.
add_executable(test_memory_cpu_view
    memory_cpu_view_test.cpp
    ${CMAKE_SOURCE_DIR}/src/MouseCardAppleWin.cpp
    ${CMAKE_SOURCE_DIR}/src/MC6821.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/FloppySoundDevice.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_memory_cpu_view PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_memory_cpu_view PRIVATE ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_memory_cpu_view PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_memory_cpu_view PRIVATE winmm)
endif()
add_test(NAME memory_cpu_view COMMAND test_memory_cpu_view WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(memory_cpu_view PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77)

# Video-7 / Le Chat Mauve RGB parity (4 rgbmodes + fg/bg colored text)
# against a self-contained MAME apple2video.cpp dhgr_update() oracle.
add_executable(test_video7_parity
    video7_parity_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_ChatMauve.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Beam.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_LoRes7M.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Burst.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_OeDemod.cpp
    ${CMAKE_SOURCE_DIR}/src/ColourBurst.cpp
    ${CMAKE_SOURCE_DIR}/src/PalColourEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/BurstMonitor.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleWinNtsc.cpp
    ${CMAKE_SOURCE_DIR}/src/LeChatMauveCard.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_video7_parity PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_video7_parity PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_video7_parity PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_video7_parity PRIVATE winmm)
endif()

add_test(NAME video7_parity_smoke COMMAND test_video7_parity)
set_tests_properties(video7_parity_smoke PROPERTIES TIMEOUT 5)


# ─── Display persistence + Chat Mauve 560 smoke test ──────────────────────
# Pins (1) the DHGR mono persistence buffer (persistenceL80, 560×192) so
# MonoAmber DHGR retains afterglow across frames, and (2) the HGR + Chat
# Mauve native-560 rendering path so the framebuffer is 560-wide whenever
# Chat Mauve mode is active (the card's whole reason to exist).
add_executable(test_display_persistence
    display_persistence_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_ChatMauve.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Beam.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_LoRes7M.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Burst.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_OeDemod.cpp
    ${CMAKE_SOURCE_DIR}/src/ColourBurst.cpp
    ${CMAKE_SOURCE_DIR}/src/PalColourEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/BurstMonitor.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleWinNtsc.cpp
    ${CMAKE_SOURCE_DIR}/src/LeChatMauveCard.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_display_persistence PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_display_persistence PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_display_persistence PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_display_persistence PRIVATE winmm)
endif()

add_test(NAME display_persistence_smoke COMMAND test_display_persistence)
set_tests_properties(display_persistence_smoke PROPERTIES TIMEOUT 5)

# ─── Bug hunt #5 beam-raced display regressions ─────────────────────────
add_executable(test_display_beam_regressions
    display_beam_regressions_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_ChatMauve.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Beam.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_LoRes7M.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Burst.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_OeDemod.cpp
    ${CMAKE_SOURCE_DIR}/src/ColourBurst.cpp
    ${CMAKE_SOURCE_DIR}/src/PalColourEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/BurstMonitor.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleWinNtsc.cpp
    ${CMAKE_SOURCE_DIR}/src/LeChatMauveCard.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_display_beam_regressions PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_display_beam_regressions PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_display_beam_regressions PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_display_beam_regressions PRIVATE winmm)
endif()

add_test(NAME display_beam_regressions COMMAND test_display_beam_regressions)
set_tests_properties(display_beam_regressions PROPERTIES TIMEOUT 5)


# ─── 65C02 instruction smoke test ─────────────────────────────────────────
# Pins the 65C02 additions on top of the 6502 base set: STZ, BRA, INA/DEA,
# PHX/PHY/PLX/PLY, BIT #imm, the (zp) addressing mode for ORA/AND/EOR/ADC/
# STA/LDA/CMP/SBC, TSB/TRB, JMP (abs,X). The Klaus 6502 functional test
# continues to gate the original 6502 semantics; this file gates the
# additions. Runs in flat-RAM Memory::setTestMode().
add_executable(test_cmos_6502
    cmos_6502_smoke_test.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_cmos_6502 PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_cmos_6502 PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_cmos_6502 PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_cmos_6502 PRIVATE winmm)
endif()

add_test(NAME cmos_6502_smoke COMMAND test_cmos_6502)
set_tests_properties(cmos_6502_smoke PROPERTIES TIMEOUT 5)

# ─── Decimal-mode SBC: NMOS vs WDC 65C02 split ────────────────────────────
# Pins the "interdigit carry from decimal adjustment" rule the CMOS part uses
# (MAME w65c02.cpp do_sbc_cd) against the nibble-isolated NMOS rule. Vectors
# are lifted from Tom Harte wdc65c02/v1/e9, so this gates the behaviour without
# the 1.4 GB download that tomharte_65c02 is gated behind.
add_executable(test_decimal_sbc_cmos
    decimal_sbc_cmos_test.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_decimal_sbc_cmos PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_decimal_sbc_cmos PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_decimal_sbc_cmos PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_decimal_sbc_cmos PRIVATE winmm)
endif()

add_test(NAME decimal_sbc_cmos COMMAND test_decimal_sbc_cmos)
set_tests_properties(decimal_sbc_cmos PROPERTIES TIMEOUT 5)

# ─── 6502 cycle-count test ────────────────────────────────────────────────
# Pins per-instruction CYCLE counts (Klaus/cmos pin results, not timing).
# Guards the RMW dummy-cycle accounting (INC/DEC abs were 5, must be 6).
# ─── NMOS indexed dummy read (bug hunt #8) ───────────────────────────────
# `STA $C030,X` clicks the speaker twice on an NMOS 6502: the un-fixed
# address is read before the high byte is corrected. Cycle-neutral, so the
# speaker toggle counter is the bus witness.
add_executable(test_cpu_nmos_index_dummy_read
    cpu_nmos_index_dummy_read_test.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_cpu_nmos_index_dummy_read PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_cpu_nmos_index_dummy_read PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_cpu_nmos_index_dummy_read PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_cpu_nmos_index_dummy_read PRIVATE winmm)
endif()
add_test(NAME cpu_nmos_index_dummy_read COMMAND test_cpu_nmos_index_dummy_read)

# ─── Undocumented READ opcodes touch the bus (bug hunt #14) ──────────────
# `NOP $C030` ($0C), `LAX $C0EC` ($AF), `NOP $C083,X` ($1C/$3C/$5C/$7C/$DC/
# $FC), LAS/LAX abs,Y and LAX (zp),Y|(zp,X) all perform a real read at their
# effective address on silicon. POM2 modelled them as NOPs that never touched
# the bus, so the soft switch never fired. Cycle-neutral, so the speaker
# toggle counter is the bus witness — same shape as cpu_nmos_index_dummy_read
# above, and every case asserts its cycle count so the pin guards the timing
# the fix must not move. The store/RMW forms stay silent on purpose and that
# boundary is asserted too.
add_executable(test_cpu_undoc_bus_access
    cpu_undoc_bus_access_test.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_cpu_undoc_bus_access PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_cpu_undoc_bus_access PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_cpu_undoc_bus_access PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_cpu_undoc_bus_access PRIVATE winmm)
endif()
add_test(NAME cpu_undoc_bus_access COMMAND test_cpu_undoc_bus_access)
set_tests_properties(cpu_undoc_bus_access PROPERTIES TIMEOUT 10)
add_executable(test_cpu_cycle_count
    cpu_cycle_count_test.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_cpu_cycle_count PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_cpu_cycle_count PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_cpu_cycle_count PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_cpu_cycle_count PRIVATE winmm)
endif()
add_test(NAME cpu_cycle_count COMMAND test_cpu_cycle_count)
set_tests_properties(cpu_cycle_count PROPERTIES TIMEOUT 5)

# ─── WOZ2 writeFlux cell-width regression ─────────────────────────────────
# Pins DiskImage::writeFlux to lssCyclesPerCell() (not a hard-coded 8) so
# write-back to a WOZ2 with optimal_bit_timing != 32 lands transitions in
# the correct cells. See woz_writeflux_smoke_test.cpp.
add_executable(test_woz_writeflux
    woz_writeflux_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/A2rFlux.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_woz_writeflux PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_woz_writeflux PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_woz_writeflux PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_woz_writeflux PRIVATE winmm)
endif()
add_test(NAME woz_writeflux_smoke COMMAND test_woz_writeflux)
set_tests_properties(woz_writeflux_smoke PROPERTIES TIMEOUT 10)

# ─── A sector written to a WOZ reads back at every cell width ─────────────
# Bug hunt 2026-12-30: cells counted on the write's clock, and the cell a
# flush cuts in two. See woz_write_cells_test.cpp.
add_executable(test_woz_write_cells
    woz_write_cells_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_woz_write_cells PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_woz_write_cells PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_woz_write_cells PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_woz_write_cells PRIVATE winmm)
endif()
add_test(NAME woz_write_cells COMMAND test_woz_write_cells)
set_tests_properties(woz_write_cells PROPERTIES TIMEOUT 120)

# ─── STORAGE-012: a WOZ write to a track TMAP leaves out ─────────────────
# writeFlux adds a TRKS slot instead of dropping the write; WOZ2 + WOZ1,
# save + reload, and a write-protected image never mutated.
add_executable(test_woz_unmapped_track_write
    woz_unmapped_track_write_test.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_woz_unmapped_track_write PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_woz_unmapped_track_write PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_woz_unmapped_track_write PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_woz_unmapped_track_write PRIVATE winmm)
endif()
add_test(NAME woz_unmapped_track_write COMMAND test_woz_unmapped_track_write)
set_tests_properties(woz_unmapped_track_write PROPERTIES TIMEOUT 10)

# ─── STORAGE-013: the whole track a .dsk serves at a quarter-track ───────
add_executable(test_disk_quarter_track_alias
    disk_quarter_track_alias_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskFormatMap.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_disk_quarter_track_alias PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_disk_quarter_track_alias PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_disk_quarter_track_alias PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_disk_quarter_track_alias PRIVATE winmm)
endif()
add_test(NAME disk_quarter_track_alias COMMAND test_disk_quarter_track_alias)
set_tests_properties(disk_quarter_track_alias PROPERTIES TIMEOUT 10)

# ─── Floating-bus PAGE2 / 80STORE gating regression ───────────────────────
# Pins Memory::floatingBus to MAME's use_page_2() = page2 && !80store.
# See floatingbus_page2_smoke_test.cpp.
add_executable(test_floatingbus_page2
    floatingbus_page2_smoke_test.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_floatingbus_page2 PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_floatingbus_page2 PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_floatingbus_page2 PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_floatingbus_page2 PRIVATE winmm)
endif()
add_test(NAME floatingbus_page2_smoke COMMAND test_floatingbus_page2)
set_tests_properties(floatingbus_page2_smoke PROPERTIES TIMEOUT 5)

# ─── Video scanner vs Sather's printed scanning map ───────────────────────
# Pins Memory::floatingBus to Understanding the Apple II, Fig. 5.6 (p. 5-11):
# all 32 character rows x (HBL base, display base) plus the page's five
# stated rules. See video_scanner_sather_test.cpp — including the erratum in
# the book's own Applesoft sequence, which its table settles against it.
# UI-022: the memory heatmap's recording, the diversion that feeds it and
# the view that paints it — HGR page 1 cleared lights $2000-$3FFF in the bank
# RAMWRT selects, the two $D000 banks and RamWorks banks apart, the ROM / I/O
# plane, DMA, the debugger's own pokes left out, nothing left when detached,
# shared with the watchpoints; FT's colours, rails and layout. See
# memory_heatmap_test.cpp.
add_executable(test_memory_heatmap
    memory_heatmap_test.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryHeatmap.cpp
    ${CMAKE_SOURCE_DIR}/src/memoryheatmap/MemoryHeatmapView.cpp
    ${CMAKE_SOURCE_DIR}/src/Disassembler6502.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_memory_heatmap PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_memory_heatmap PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_memory_heatmap PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_memory_heatmap PRIVATE winmm)
endif()
add_test(NAME memory_heatmap COMMAND test_memory_heatmap)
set_tests_properties(memory_heatmap PROPERTIES TIMEOUT 60)

add_executable(test_video_scanner_sather
    video_scanner_sather_test.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_video_scanner_sather PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_video_scanner_sather PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_video_scanner_sather PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_video_scanner_sather PRIVATE winmm)
endif()
add_test(NAME video_scanner_sather COMMAND test_video_scanner_sather)
set_tests_properties(video_scanner_sather PROPERTIES TIMEOUT 15)

# ─── Floating bus vs bytes read on a real PAL //e (Accurapple vidscan) ────
add_executable(test_floating_bus_measured
    floating_bus_measured_test.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_floating_bus_measured PRIVATE ${CMAKE_SOURCE_DIR}/src ${IMGUI_DIR})
if(UNIX AND NOT APPLE)
    target_link_libraries(test_floating_bus_measured PRIVATE ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_floating_bus_measured PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_floating_bus_measured PRIVATE winmm ws2_32)
endif()
add_test(NAME floating_bus_measured COMMAND test_floating_bus_measured)
set_tests_properties(floating_bus_measured PROPERTIES TIMEOUT 30)

# ─── arekkusu42's self-checking disks (FLOATBUS, BEAMPOS) on six machines ──
# The disks are OPTIONAL local references (disks_5.4/arekkusu/, not in git,
# not in the test-media archive): without them the test skips, an allowed skip
# (tools/check_ctest_skips.sh). It runs them on scratch copies.
add_executable(test_arekkusu_disks arekkusu_disks_test.cpp)
target_link_libraries(test_arekkusu_disks PRIVATE POM2::core)
add_test(NAME arekkusu_disks COMMAND test_arekkusu_disks WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(arekkusu_disks PROPERTIES TIMEOUT 300 LABELS slow)

# ─── STORAGE-015: the speed menu's x2/x4 fast-forwards the whole machine ──
# Under x4 the crystal handed to the Disk II stayed at 1 MHz while the CPU was
# told 4 MHz, so the platter turned at a quarter of the program's pace and DOS
# 3.3's RWTS never read a sector: Dirtbike (the author's own game, tracked)
# sat on the boot screen. $65C4 is in its attract loop (the build of
# pom2games e6ea537, which boots through RWTS sectors), reached after ~30 M
# cycles at x1; exit 4 means the budget ran out before it.
foreach(_pom2_speed 2 4)
    add_test(NAME diskii_speed_x${_pom2_speed}
             COMMAND pom2_headless --iie --pal --no-setup
                     --disk ${CMAKE_SOURCE_DIR}/disks_5.4/DIRTBIKE.dsk
                     --speed ${_pom2_speed} --until $65C4 --frames 3000
             WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    set_tests_properties(diskii_speed_x${_pom2_speed} PROPERTIES TIMEOUT 120 LABELS slow)
endforeach()

# ─── Sony 3.5" head step-direction regression ─────────────────────────────
add_executable(test_sony_seek_direction
    sony_seek_direction_test.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_sony_seek_direction PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_sony_seek_direction PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_sony_seek_direction PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_sony_seek_direction PRIVATE winmm)
endif()
add_test(NAME sony_seek_direction COMMAND test_sony_seek_direction)
set_tests_properties(sony_seek_direction PROPERTIES TIMEOUT 5)

# ─── Snapshot full-state round-trip regression ────────────────────────────
add_executable(test_snapshot_state_roundtrip
    snapshot_state_roundtrip_test.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_snapshot_state_roundtrip PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_snapshot_state_roundtrip PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_snapshot_state_roundtrip PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_snapshot_state_roundtrip PRIVATE winmm)
endif()
add_test(NAME snapshot_state_roundtrip COMMAND test_snapshot_state_roundtrip)
set_tests_properties(snapshot_state_roundtrip PROPERTIES TIMEOUT 5)

# ─── SmartPort slot-ROM WRITE-dispatch regression (CPU-driven) ────────────
add_executable(test_smartport_write_dispatch
    smartport_write_dispatch_test.cpp
    ${POM2_TEST_CORE_SOURCES}
    ${CMAKE_SOURCE_DIR}/src/SmartPort35Unit.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortCard.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHdvUnit.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortUnit.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
)
target_include_directories(test_smartport_write_dispatch PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_smartport_write_dispatch PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_smartport_write_dispatch PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_smartport_write_dispatch PRIVATE winmm)
endif()
add_test(NAME smartport_write_dispatch COMMAND test_smartport_write_dispatch)
set_tests_properties(smartport_write_dispatch PROPERTIES TIMEOUT 10)

# ─── SmartPort $Cn0A Unidisk/Liron real-hardware driver entry ──────────────
# Software (French Touch DIX) hardcodes JSR $Cn0A; verify it reaches the block
# dispatch and reads (the entry used to be $00 = BRK → DIX froze after boot).
add_executable(test_smartport_unidisk_entry
    smartport_unidisk_entry_test.cpp
    ${POM2_TEST_CORE_SOURCES}
    ${CMAKE_SOURCE_DIR}/src/SmartPort35Unit.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortCard.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHdvUnit.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortUnit.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
)
target_include_directories(test_smartport_unidisk_entry PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_smartport_unidisk_entry PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_smartport_unidisk_entry PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_smartport_unidisk_entry PRIVATE winmm)
endif()
add_test(NAME smartport_unidisk_entry COMMAND test_smartport_unidisk_entry)
set_tests_properties(smartport_unidisk_entry PROPERTIES TIMEOUT 10)

# ─── SmartPort I/O-error reporting (out-of-range read/write → carry-set) ───
add_executable(test_smartport_io_error
    smartport_io_error_test.cpp
    ${POM2_TEST_CORE_SOURCES}
    ${CMAKE_SOURCE_DIR}/src/SmartPort35Unit.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortCard.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHdvUnit.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortUnit.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
)
target_include_directories(test_smartport_io_error PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_smartport_io_error PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_smartport_io_error PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_smartport_io_error PRIVATE winmm)
endif()
add_test(NAME smartport_io_error COMMAND test_smartport_io_error)
set_tests_properties(smartport_io_error PROPERTIES TIMEOUT 10)

# ─── Slot-ROM layout: the 256 bytes must not overrun each other ──────────
add_executable(test_smartport_rom_layout
    smartport_rom_layout_test.cpp
    ${POM2_TEST_CORE_SOURCES}
    ${CMAKE_SOURCE_DIR}/src/SmartPort35Unit.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortCard.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHdvUnit.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortUnit.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
    ${CMAKE_SOURCE_DIR}/src/ResourcePaths.cpp
)
target_include_directories(test_smartport_rom_layout PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_smartport_rom_layout PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_smartport_rom_layout PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_smartport_rom_layout PRIVATE winmm)
endif()
add_test(NAME smartport_rom_layout COMMAND test_smartport_rom_layout)
set_tests_properties(smartport_rom_layout PROPERTIES TIMEOUT 10)

# ─── SmartPort-protocol dispatch ($Cn0D) + real-Liron identity ────────────
add_executable(test_liron_smartport_dispatch
    liron_smartport_dispatch_test.cpp
    ${POM2_TEST_CORE_SOURCES}
    ${CMAKE_SOURCE_DIR}/src/SmartPort35Unit.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortCard.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHdvUnit.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortUnit.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
    ${CMAKE_SOURCE_DIR}/src/ResourcePaths.cpp
)
target_include_directories(test_liron_smartport_dispatch PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_liron_smartport_dispatch PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_liron_smartport_dispatch PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_liron_smartport_dispatch PRIVATE winmm)
endif()
add_test(NAME liron_smartport_dispatch COMMAND test_liron_smartport_dispatch)
set_tests_properties(liron_smartport_dispatch PROPERTIES TIMEOUT 10)

# ─── CassetteDevice WAV tail-flush regression ─────────────────────────────
add_executable(test_cassette_wav_tail
    cassette_wav_tail_smoke_test.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_cassette_wav_tail PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_cassette_wav_tail PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_cassette_wav_tail PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_cassette_wav_tail PRIVATE winmm)
endif()
add_test(NAME cassette_wav_tail COMMAND test_cassette_wav_tail)
set_tests_properties(cassette_wav_tail PROPERTIES TIMEOUT 5)

# ─── Cassette stream decoder follows the host sample rate ─────────────────
add_executable(test_cassette_stream_rate
    cassette_stream_rate_test.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_cassette_stream_rate PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_cassette_stream_rate PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_cassette_stream_rate PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_cassette_stream_rate PRIVATE winmm)
endif()
add_test(NAME cassette_stream_rate COMMAND test_cassette_stream_rate)
set_tests_properties(cassette_stream_rate PROPERTIES TIMEOUT 10)

# ─── 65C02 disassembler regression ────────────────────────────────────────
add_executable(test_disasm_cmos
    disasm_cmos_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Disassembler6502.cpp
)
target_include_directories(test_disasm_cmos PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME disasm_cmos COMMAND test_disasm_cmos)
set_tests_properties(disasm_cmos PROPERTIES TIMEOUT 5)

# ─── Debugger listing walk + beam H/V readout (French Touch, 2026-11-25) ─────
add_executable(test_disasm_navigation
    disasm_navigation_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DisasmNavigation.cpp
    ${CMAKE_SOURCE_DIR}/src/Disassembler6502.cpp
)
target_include_directories(test_disasm_navigation PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME disasm_navigation COMMAND test_disasm_navigation
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(disasm_navigation PROPERTIES TIMEOUT 60)

# ─── Character-ROM loader hardening (size gate) ───────────────────────────
add_executable(test_char_rom
    char_rom_test.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_char_rom PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_char_rom PRIVATE ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_char_rom PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_char_rom PRIVATE winmm)
endif()
add_test(NAME char_rom COMMAND test_char_rom)
set_tests_properties(char_rom PROPERTIES TIMEOUT 5)


# ─── M68705P3 CPU decode smoke test ──────────────────────────────────────
# Pins the verbatim port of MAME's HMOS 6805 instruction set
# (src/devices/cpu/m6805/m6805.cpp) used by the Apple II Mouse Card. Drives
# synthetic 2 KB EPROM images and checks decode, addressing modes, stack
# semantics, IRQ vectoring + push order, and per-opcode cycle counts
# against MAME's documented invariants.
add_executable(test_m68705_decode
    m68705_decode_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/M68705P3.cpp
)
target_include_directories(test_m68705_decode PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_m68705_decode PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_m68705_decode PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_m68705_decode PRIVATE winmm)
endif()

add_test(NAME m68705_decode_smoke COMMAND test_m68705_decode)
set_tests_properties(m68705_decode_smoke PROPERTIES TIMEOUT 5)


# ─── MC6821 PIA smoke test ───────────────────────────────────────────────
# Pins the verbatim port of MAME's `src/devices/machine/6821pia.cpp`
# against MAME-equivalent invariants: DDR / data-port toggling via CRA
# bit 2, port composite read formula, CA1 edge-triggered IRQ flag, and
# the read-only nature of CRA/CRB bits 6/7.
add_executable(test_mc6821
    mc6821_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/MC6821.cpp
)
target_include_directories(test_mc6821 PRIVATE ${CMAKE_SOURCE_DIR}/src)

add_test(NAME mc6821_smoke COMMAND test_mc6821)
set_tests_properties(mc6821_smoke PROPERTIES TIMEOUT 5)


# ─── Apple II Mouse Card wiring smoke test ───────────────────────────────
# Pins the verbatim port of MAME `bus/a2bus/mouse.cpp`: slot ROM bank
# select via PIA Port B bits 1..3 (8 banks of 256 bytes), the canonical
# detection signature passes through to the slot ROM window, and the
# card refuses to load without the two Apple-copyright ROMs.
add_executable(test_mouse_card
    mouse_card_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/M68705P3.cpp
    ${CMAKE_SOURCE_DIR}/src/MC6821.cpp
    ${CMAKE_SOURCE_DIR}/src/MouseCard.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_mouse_card PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_mouse_card PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_mouse_card PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_mouse_card PRIVATE winmm)
endif()

add_test(NAME mouse_card_smoke COMMAND test_mouse_card)
set_tests_properties(mouse_card_smoke PROPERTIES TIMEOUT 30)


# ─── Apple II Mouse Card (AppleWin HLE variant) smoke test ──────────────
# Pins the AppleWin port of CMouseInterface: slot-ROM bank-select via PIA
# Port B bits 1..3 (= `(by6821B << 7) & 0x0700`), the BIT5 write-strobe
# handshake reaching OnCommand, and the MOUSE_INIT canned reply $FF
# landing back on PRA. Independent of the 341-0269 MCU mask ROM.
add_executable(test_mouse_card_applewin
    mouse_card_applewin_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/MC6821.cpp
    ${CMAKE_SOURCE_DIR}/src/MouseCardAppleWin.cpp
    ${CMAKE_SOURCE_DIR}/src/IIcMouse.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_mouse_card_applewin PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_mouse_card_applewin PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_mouse_card_applewin PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_mouse_card_applewin PRIVATE winmm)
endif()

add_test(NAME mouse_card_applewin_smoke COMMAND test_mouse_card_applewin)
set_tests_properties(mouse_card_applewin_smoke PROPERTIES TIMEOUT 5)


# ─── Mouse Card pointer-capture ("mouse grab") policy test ──────────────
# Pins src/MouseGrab.h: the two gestures that toggle a capture (Ctrl+Alt+G
# and a middle click) and the rule that RELEASING is never refused by any
# state, that a LEFT click never captures (it always routes to the card),
# release-always-passes-through, capture bypassing the widget-rect gate on
# motion, and absolute sync being off while captured. Header-only and
# GLFW-free, so it links nothing but itself.
add_executable(test_mouse_sync_policy mouse_sync_policy_test.cpp)
target_include_directories(test_mouse_sync_policy PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME mouse_sync_policy COMMAND test_mouse_sync_policy)

add_executable(test_mouse_grab_policy mouse_grab_policy_test.cpp)
target_include_directories(test_mouse_grab_policy PRIVATE ${CMAKE_SOURCE_DIR}/src)

add_test(NAME mouse_grab_policy COMMAND test_mouse_grab_policy)
set_tests_properties(mouse_grab_policy PROPERTIES TIMEOUT 5)

# Where the main window may open (WindowFit.h): the one rule main()'s first
# window, the saved geometry and both ways out of kiosk follow — the work area
# that holds it, the frame inside, a gone monitor recentred on the primary,
# negative-origin monitors kept. Header-only and GLFW-free.
add_executable(test_window_fit window_fit_test.cpp)
target_include_directories(test_window_fit PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME window_fit COMMAND test_window_fit)
set_tests_properties(window_fit PROPERTIES TIMEOUT 5)

# Two-finger pinch zoom policy (PinchZoom.h): units, sign + inversion, clamps,
# per-frame accumulation and the one-view targeting. Header-only, no GLFW.
add_executable(test_pinch_zoom_policy pinch_zoom_policy_test.cpp)
target_include_directories(test_pinch_zoom_policy PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME pinch_zoom_policy COMMAND test_pinch_zoom_policy)
set_tests_properties(pinch_zoom_policy PROPERTIES TIMEOUT 5)

add_executable(test_fujinet_config_host_click fujinet_config_host_click_test.cpp)
target_include_directories(test_fujinet_config_host_click PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME fujinet_config_host_click COMMAND test_fujinet_config_host_click)
set_tests_properties(fujinet_config_host_click PROPERTIES TIMEOUT 5)


# ─── MouseCard quadrature edge smoke test ───────────────────────────────
# Pins MouseCard::updateAxis against MAME mouse.cpp's update_axis<>: each
# call emits at most one quadrature edge (CLK toggle + conditional DIR
# update) per axis when motion is pending; 8-bit wrap correction handles
# the unsigned-8-bit host coordinate input.
add_executable(test_mouse_card_quadrature
    mouse_card_quadrature_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/M68705P3.cpp
    ${CMAKE_SOURCE_DIR}/src/MC6821.cpp
    ${CMAKE_SOURCE_DIR}/src/MouseCard.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_mouse_card_quadrature PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_mouse_card_quadrature PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_mouse_card_quadrature PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_mouse_card_quadrature PRIVATE winmm)
endif()

add_test(NAME mouse_card_quadrature_smoke COMMAND test_mouse_card_quadrature)
set_tests_properties(mouse_card_quadrature_smoke PROPERTIES TIMEOUT 5)


# ─── MouseCard X/Y axis-parity integration test ─────────────────────────
# Boots the REAL mouse firmware (MCU 341-0269 + slot ROM 341-0270-c) on a
# full M6502+Memory+SlotBus, drives ProDOS InitMouse/SetMouse/ReadMouse,
# feeds an identical host ramp (>256 px, exercises the 8-bit wrap) into X
# and Y, and asserts X tracks the host to the same extent as Y. Pins the
# "[MouseCard] X stuck at ~8 px while Y covers full range" symptom against
# regression. Skips if the user-provided ROMs are absent.
add_executable(test_mouse_card_axis_parity
    mouse_card_axis_parity_test.cpp
    ${CMAKE_SOURCE_DIR}/src/M68705P3.cpp
    ${CMAKE_SOURCE_DIR}/src/MC6821.cpp
    ${CMAKE_SOURCE_DIR}/src/MouseCard.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_mouse_card_axis_parity PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_mouse_card_axis_parity PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_mouse_card_axis_parity PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_mouse_card_axis_parity PRIVATE winmm)
endif()

add_test(NAME mouse_card_axis_parity COMMAND test_mouse_card_axis_parity)
set_tests_properties(mouse_card_axis_parity PROPERTIES TIMEOUT 30)

# Absolute closed-loop cursor sync. Boots the real firmware and pins the
# property that the host-side feedback loop in MainWindow::onMouseMove
# converges the guest cursor to an absolute target (pixel-exact) and
# recovers after a clamp-edge excursion — the open-loop drift it fixes.
# Skips if the user-provided ROMs are absent.
add_executable(test_mouse_card_absolute_sync
    mouse_card_absolute_sync_test.cpp
    ${CMAKE_SOURCE_DIR}/src/M68705P3.cpp
    ${CMAKE_SOURCE_DIR}/src/MC6821.cpp
    ${CMAKE_SOURCE_DIR}/src/MouseCard.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_mouse_card_absolute_sync PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_mouse_card_absolute_sync PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_mouse_card_absolute_sync PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_mouse_card_absolute_sync PRIVATE winmm)
endif()

add_test(NAME mouse_card_absolute_sync COMMAND test_mouse_card_absolute_sync)
set_tests_properties(mouse_card_absolute_sync PROPERTIES TIMEOUT 60)


# ─── Slot configuration smoke test ───────────────────────────────────────
# Pins the slot constructor refactor (Phase 1 of the Mouse Card / Slot
# Configuration UI work): SuperSerialCard / ProDOSHardDiskCard rebuild
# their slot ROM signatures and trampolines around the constructor-
# supplied slot, and DiskIICard / LeChatMauveCard expose their slot via
# `getSlot()` for the slot-panel UI even when the ROM itself doesn't bake
# the slot in.
add_executable(test_slot_config
    slot_config_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/LeChatMauveCard.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHardDiskCard.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
    ${CMAKE_SOURCE_DIR}/src/SuperSerialCard.cpp
    ${CMAKE_SOURCE_DIR}/src/SuperSerialCard_Lines.cpp
    ${CMAKE_SOURCE_DIR}/src/SuperSerialTcpTransport.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_slot_config PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_slot_config PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_slot_config PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_slot_config PRIVATE winmm ws2_32)
endif()

add_test(NAME slot_config_smoke COMMAND test_slot_config)
set_tests_properties(slot_config_smoke PROPERTIES TIMEOUT 5)


# ─── ProDOS clock card smoke test ────────────────────────────────────────
# Pins the ProDOS clock-detection signature ($08/$28/$58/$70 at offsets
# 0/2/4/6), the date/time wire format under a fixed timestamp, and an
# end-to-end CPU walk through the slot ROM's $Cn08 / $Cn0B entries.
add_executable(test_clock_card
    clock_card_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/ClockCard.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_clock_card PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_clock_card PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_clock_card PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_clock_card PRIVATE winmm)
endif()

add_test(NAME clock_card_smoke COMMAND test_clock_card)
set_tests_properties(clock_card_smoke PROPERTIES TIMEOUT 5)


# ─── No-Slot Clock (Dallas DS1216E) smoke test ───────────────────────────
# Pins the magic-key pattern matcher + 64-bit clock readout state machine.
# No Memory plumbing — drives NoSlotClock::interceptRead directly so the
# test stays focused on the protocol.
add_executable(test_no_slot_clock
    no_slot_clock_test.cpp
    ${CMAKE_SOURCE_DIR}/src/NoSlotClock.cpp
)
target_include_directories(test_no_slot_clock PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_no_slot_clock PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(WIN32)
    target_link_libraries(test_no_slot_clock PRIVATE winmm)
endif()

add_test(NAME no_slot_clock_smoke COMMAND test_no_slot_clock)
set_tests_properties(no_slot_clock_smoke PROPERTIES TIMEOUT 5)


# ─── Printer card smoke test ─────────────────────────────────────────────
# Pins the PrinterCard slot ROM fingerprint (PR#n trampoline + Pascal
# autodetect bytes + output handler at $Cn31), the data-port spool, and
# the CPU-driven PR#1 + 3× COUT-style writes flow.
add_executable(test_printer_card
    printer_card_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/PrinterCard.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_printer_card PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_printer_card PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_printer_card PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_printer_card PRIVATE winmm)
endif()

add_test(NAME printer_card_smoke COMMAND test_printer_card)
set_tests_properties(printer_card_smoke PROPERTIES TIMEOUT 5)


# ─── ImageWriter II printer smoke test ───────────────────────────────────
# Pins the host-side ImageWriter (page geometry, text + bit-7 strip, CR/LF,
# ESC K colour-ribbon overprint, ESC G/C bit images, ESC R framing, form
# feed + page cap, RGBA export) and the PrinterCard::drainSpoolFrom seam
# MainWindow::pumpImageWriter() streams through. No GL/ImGui dependency —
# ImageWriter.cpp is deliberately portable.
add_executable(test_imagewriter
    imagewriter_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_CustomChars.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_EscP.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_Paper.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_LineBuffer.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_Panel.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_CItoh.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_Diablo.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrFont.cpp
    ${CMAKE_SOURCE_DIR}/src/PrinterCard.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_imagewriter PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_imagewriter PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_imagewriter PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_imagewriter PRIVATE winmm)
endif()

add_test(NAME imagewriter_smoke COMMAND test_imagewriter)

# Escape-sequence defects from the 2026-10-27 bug hunt (imagewriter_smoke is
# at its size budget).
add_executable(test_imagewriter_escape
    imagewriter_escape_test.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_CustomChars.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_EscP.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_Paper.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_LineBuffer.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_Panel.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_CItoh.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_Diablo.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrFont.cpp
    ${CMAKE_SOURCE_DIR}/src/PrinterCard.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_imagewriter_escape PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_imagewriter_escape PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_imagewriter_escape PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_imagewriter_escape PRIVATE winmm)
endif()
add_test(NAME imagewriter_escape COMMAND test_imagewriter_escape)
# 2.5 s optimised on an M-class Mac; about 20 s alone in the coverage job's
# instrumented build since round dots (2026-12-09), and past the 30 s floor
# (POM2_TEST_TIMEOUT_FLOOR) under its parallel load: timed out on 2026-12-10,
# passed alone on the rerun. imagewriter_escape runs the same code.
set_tests_properties(imagewriter_smoke imagewriter_escape PROPERTIES TIMEOUT 120)

# The ImageWriter II against Apple's Technical Reference / Owner's Manual
# (audit of 2026-12-09): 8-bit ESC D/Z, ESC c without paper motion, the face
# substitutions, the 144-dpi half-height cell, wide/bold bit images, A-7.
add_executable(test_imagewriter_techref
    imagewriter_techref_test.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_CustomChars.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_EscP.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_Paper.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_LineBuffer.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_Panel.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_CItoh.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_Diablo.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrFont.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_imagewriter_techref PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_imagewriter_techref PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_imagewriter_techref PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_imagewriter_techref PRIVATE winmm)
endif()
add_test(NAME imagewriter_techref COMMAND test_imagewriter_techref)
set_tests_properties(imagewriter_techref PROPERTIES TIMEOUT 10)

# The paper apart from the form (ImageWriter_Paper.cpp, 2026-12-09): ESC H as
# a form length, ESC v, the TOF at power-on, reverse feeds onto the sheet
# above, cut sheets, the paper-out sensor and SELECT's one line, the panel's
# FORM FEED, ESC > (imagewriter_paper_test.cpp).
add_executable(test_imagewriter_paper
    imagewriter_paper_test.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_CustomChars.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_EscP.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_Paper.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_LineBuffer.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_Panel.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_CItoh.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_Diablo.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrFont.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_imagewriter_paper PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_imagewriter_paper PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_imagewriter_paper PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_imagewriter_paper PRIVATE winmm)
endif()
add_test(NAME imagewriter_paper COMMAND test_imagewriter_paper)
set_tests_properties(imagewriter_paper PROPERTIES TIMEOUT 10)

# CARDS-011: the ImageWriter residue (imagewriter_residue_test.cpp).
add_executable(test_imagewriter_residue
    imagewriter_residue_test.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_CustomChars.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_EscP.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_Paper.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_LineBuffer.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_Panel.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_CItoh.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_Diablo.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrFont.cpp
    ${CMAKE_SOURCE_DIR}/src/PrinterCard.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_imagewriter_residue PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_imagewriter_residue PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_imagewriter_residue PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_imagewriter_residue PRIVATE winmm)
endif()

add_test(NAME imagewriter_residue COMMAND test_imagewriter_residue)
set_tests_properties(imagewriter_residue PROPERTIES TIMEOUT 10)

# ─── ImageWriter PDF export test ─────────────────────────────────────────
# Pins the multi-page PDF serialiser (ImageWriterPdf.cpp): xref byte
# accounting, per-sheet /MediaBox from Page::dpi, FlateDecode round-trip
# (inflated back via stb_image's zlib decoder), and the error contract.
# The test TU provides the stb implementations (the GUI's single
# implementation lives in Pom2HgrPaintHost.cpp, not linked here).
add_executable(test_imagewriter_pdf
    imagewriter_pdf_test.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_CustomChars.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_EscP.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_Paper.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_LineBuffer.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_Panel.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_CItoh.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_Diablo.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriterPdf.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrFont.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_imagewriter_pdf PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_imagewriter_pdf PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_imagewriter_pdf PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_imagewriter_pdf PRIVATE winmm)
endif()

add_test(NAME imagewriter_pdf COMMAND test_imagewriter_pdf)
set_tests_properties(imagewriter_pdf PROPERTIES TIMEOUT 10)

# ─── Grappler+ card smoke test ───────────────────────────────────────────
# Pins the stub-ROM fingerprint (used when no roms/grappler_plus.bin dump
# is present), the data-port spool semantics, and the 4 KB ROM-load gate
# (wrong-size dumps are rejected so the stub stays in place).
add_executable(test_grappler_card
    grappler_card_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/GrapplerCard.cpp
    ${CMAKE_SOURCE_DIR}/src/SlotBus.cpp     # SlotPeripheral::assertIrq (IRQ decode)
)
target_include_directories(test_grappler_card PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_grappler_card PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(WIN32)
    target_link_libraries(test_grappler_card PRIVATE winmm)
endif()

add_test(NAME grappler_card_smoke COMMAND test_grappler_card)
set_tests_properties(grappler_card_smoke PROPERTIES TIMEOUT 5)


# ─── Phasor card smoke test ──────────────────────────────────────────────
# Pins the dual-mode Phasor: VIA register layout (dual-VIA + mirrors),
# mode soft-switch ($C0(8+s)X bit-decode), MB-compat routing (PB3/4
# ignored), and Phasor-native chip-select decode (PB3/PB4 active-low).
add_executable(test_phasor_card
    phasor_card_smoke_test.cpp
    phasor_speech_cases.cpp
    ${CMAKE_SOURCE_DIR}/src/PhasorCard.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Formant.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Native.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263PhonemeData.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_phasor_card PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_phasor_card PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_phasor_card PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_phasor_card PRIVATE winmm)
endif()

add_test(NAME phasor_card_smoke COMMAND test_phasor_card)

# The Phasor replays its AY writes at their cycle stamp (MAME parity: Partial -> Verbatim).
add_executable(test_phasor_timeline
    phasor_timeline_test.cpp
    ${CMAKE_SOURCE_DIR}/src/PhasorCard.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Formant.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Native.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263PhonemeData.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_phasor_timeline PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_phasor_timeline PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_phasor_timeline PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_phasor_timeline PRIVATE winmm)
endif()

add_test(NAME phasor_timeline COMMAND test_phasor_timeline)
set_tests_properties(phasor_timeline PROPERTIES TIMEOUT 60)

set_tests_properties(phasor_card_smoke PROPERTIES TIMEOUT 5)


# ─── Host socket compatibility layer ────────────────────────────────────
# Pins src/SocketCompat.h, the one place that answers POSIX-vs-Winsock.
# Header-only, so this target needs no POM2 sources at all. Its point is
# that the same source compiles for Windows (verified by cross-compiling
# with x86_64-w64-mingw32-g++), so each helper's contract is asserted
# once and holds on both families — including the refused non-blocking
# connect that W5100Device::poll() depends on.
add_executable(test_socket_compat socket_compat_test.cpp)
target_include_directories(test_socket_compat PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_socket_compat PRIVATE Threads::Threads)
endif()
if(WIN32)
    target_link_libraries(test_socket_compat PRIVATE ws2_32)
endif()

add_test(NAME socket_compat COMMAND test_socket_compat)
set_tests_properties(socket_compat PROPERTIES TIMEOUT 90)


# ─── Stereo audio bus ───────────────────────────────────────────────────
# Pins the 2026-08-01 mono → stereo conversion: the centre pan law that
# keeps every existing mono source at its old level, native-stereo
# sources bypassing that law, the mono-downmix switch, and the per-chip
# placement on Mockingboard (AY1 left / AY2 right) and Phasor (VIA pair
# per side) with the mono fold-down proving the level is unchanged.
add_executable(test_audio_stereo
    audio_stereo_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Mockingboard.cpp
    ${CMAKE_SOURCE_DIR}/src/PhasorCard.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Formant.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Native.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263PhonemeData.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_audio_stereo PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_audio_stereo PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_audio_stereo PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_audio_stereo PRIVATE winmm)
endif()

add_test(NAME audio_stereo COMMAND test_audio_stereo)
set_tests_properties(audio_stereo PROPERTIES TIMEOUT 10)


# ─── SSI263 chip-model smoke test ────────────────────────────────────────
# Pins the register state machine + IRQ timing + audio render of the
# Ssi263 chip standalone (independent of any host card).
add_executable(test_ssi263
    ssi263_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Formant.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Native.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263PhonemeData.cpp
)
target_include_directories(test_ssi263 PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME ssi263_smoke COMMAND test_ssi263)
set_tests_properties(ssi263_smoke PROPERTIES TIMEOUT 5)

# ─── SSI 263 formant voice ───────────────────────────────────────────────
# The second voice (Ssi263Formant.h): the data-sheet formulas, pitch follows
# the inflection register (the recorded voice ignores it), vowel vs sibilant,
# host-rate independence, silence, determinism. Not whether it sounds like
# the chip — nothing in the tree can measure that.
add_executable(test_ssi263_formant
    ssi263_formant_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Formant.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Native.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263PhonemeData.cpp
)
target_include_directories(test_ssi263_formant PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME ssi263_formant COMMAND test_ssi263_formant)
set_tests_properties(ssi263_formant PROPERTIES TIMEOUT 20)

# ─── SSI 263 native voice ────────────────────────────────────────────────
# The third voice (Ssi263Native.h, ported from AppleWin 3f2fe6612d): the
# data-sheet pitch on a made-up table, the ROM gate, the fallback to the
# recordings without it — and, when roms/ssi263a.bin is present, the real
# parameter ROM speaking. That half SKIPs without the dump.
add_executable(test_ssi263_native
    ssi263_native_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Formant.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Native.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263PhonemeData.cpp
)
target_include_directories(test_ssi263_native PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME ssi263_native COMMAND test_ssi263_native
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(ssi263_native PROPERTIES TIMEOUT 60)

# The parameter ROM arriving after start-up (an import, a drop, a Rescan):
# installed live and `ssi263_voice=auto` re-resolved, a chip already speaking
# re-primed from its registers. Its own process — the table is process-wide
# and one-shot. No dump needed: a made-up image with its own SHA-256.
add_executable(test_ssi263_rom_refresh
    ssi263_rom_refresh_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Formant.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Native.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263PhonemeData.cpp
)
target_include_directories(test_ssi263_rom_refresh PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME ssi263_rom_refresh COMMAND test_ssi263_rom_refresh)
set_tests_properties(ssi263_rom_refresh PROPERTIES TIMEOUT 30)

# The snapshot is the same bytes whichever voice speaks (recorded, formant,
# native on a made-up table): every voice walks the recorded cursor the
# snapshot carries for run-ahead and rollback (LIBRETRO-SSI263-STATE).
add_executable(test_ssi263_voice_state
    ssi263_voice_state_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Formant.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Native.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263PhonemeData.cpp
)
target_include_directories(test_ssi263_voice_state PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME ssi263_voice_state COMMAND test_ssi263_voice_state)
set_tests_properties(ssi263_voice_state PROPERTIES TIMEOUT 30)


# ─── Echo+ card smoke test ───────────────────────────────────────────────
# Pins the SlotPeripheral glue around the Ssi263 chip: register decode
# at $Cs00-$Cs04 (rest = open bus), IRQ assert on phoneme completion,
# IRQ release on host ack via $00..$02 write.
add_executable(test_echoplus_card
    echoplus_card_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/EchoPlusCard.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Formant.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Native.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263PhonemeData.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_echoplus_card PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_echoplus_card PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_echoplus_card PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_echoplus_card PRIVATE winmm)
endif()

add_test(NAME echoplus_card_smoke COMMAND test_echoplus_card)
set_tests_properties(echoplus_card_smoke PROPERTIES TIMEOUT 5)


# ─── CLI kiosk / positional-disk smoke test ──────────────────────────────
# Pins parseCli's positional disk + --kiosk handling and the
# classifyDiskForSlot extension/size → slot routing the insert+boot path
# (Disk Library UI and the --kiosk launcher) keys off. Links just the
# parser TU + DiskImage (the Phase-C runner lives in CliRunner.cpp, so the
# parser carries no EmulationController dependency).
add_executable(test_cli_kiosk
    cli_kiosk_test.cpp
    ${CMAKE_SOURCE_DIR}/src/CliDispatcher.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
)
# CliDispatcher.cpp includes the generated Version.h (`--version`).
target_include_directories(test_cli_kiosk PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_BINARY_DIR}/generated)
# The usage/parser symmetry check reads the two CLI sources.
target_compile_definitions(test_cli_kiosk PRIVATE
    POM2_TEST_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
if(UNIX AND NOT APPLE)
    target_link_libraries(test_cli_kiosk PRIVATE Threads::Threads)
endif()
add_test(NAME cli_kiosk COMMAND test_cli_kiosk)
set_tests_properties(cli_kiosk PROPERTIES TIMEOUT 5)

include(${CMAKE_SOURCE_DIR}/src/kiosk/Sources.cmake)
add_executable(test_kiosk_navigation kiosk_navigation_test.cpp ${KIOSK_CORE_SOURCES})
target_include_directories(test_kiosk_navigation PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME kiosk_navigation COMMAND test_kiosk_navigation)
set_tests_properties(kiosk_navigation PROPERTIES TIMEOUT 5)


# ─── CLI Phase-C runner against a live machine ───────────────────────────
# The other half of the CLI: what a parsed plan DOES. Pins that --load
# stores bytes rather than executing soft switches on its way across
# $C000-$CFFF (it went through memWrite, the CPU bus), that it lands in MAIN
# RAM regardless of the guest's RAMWRT, that the first failed action stops
# the ones after it (CliDispatcher.h promised that and nothing did it — a
# failed --load then let --run jump the CPU into zero RAM), and the
# --save-tape path resolver that had no callers at all.
add_executable(test_cli_runner
    cli_runner_test.cpp
    ${CMAKE_SOURCE_DIR}/src/CliDispatcher.cpp
    ${CMAKE_SOURCE_DIR}/src/CliRunner.cpp
    ${CMAKE_SOURCE_DIR}/src/ProgramLoad.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleSingle.cpp
    ${CMAKE_SOURCE_DIR}/src/Debugger.cpp
    ${CMAKE_SOURCE_DIR}/src/OsCallTrace.cpp
    ${CMAKE_SOURCE_DIR}/src/OsCallTrace_Guest.cpp
    ${CMAKE_SOURCE_DIR}/src/SystemProfile.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController_Socket.cpp
    ${CMAKE_SOURCE_DIR}/src/ZipChip.cpp
    ${CMAKE_SOURCE_DIR}/src/FastChip.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController_Storage.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController_Clock.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController_TimeTravel.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController_Input.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController_Reset.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
    ${CMAKE_SOURCE_DIR}/src/BlockWriteBackExecutor.cpp
    ${CMAKE_SOURCE_DIR}/src/IIcExternalSmartPort.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortBusDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/RewindBuffer.cpp
    ${CMAKE_SOURCE_DIR}/src/MachineSnapshot.cpp
    ${CMAKE_SOURCE_DIR}/src/FloppySoundDevice.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_link_libraries(test_cli_runner PRIVATE pom2_core_test)
target_include_directories(test_cli_runner PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_BINARY_DIR}/generated   # Version.h, for CliDispatcher's --version
    ${IMGUI_DIR})     # miniaudio.h location for FloppySoundDevice
if(UNIX AND NOT APPLE)
    target_link_libraries(test_cli_runner PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_cli_runner PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_cli_runner PRIVATE winmm)
endif()
add_test(NAME cli_runner COMMAND test_cli_runner)
set_tests_properties(cli_runner PROPERTIES TIMEOUT 180)


# ─── Keyboard chord policy + the Emscripten abort()-stub scan ────────────
# KeyChord.h is GLFW-free on purpose (same shape as MouseGrab.h), so the
# layouts that broke the input path — AZERTY, QWERTZ under AltGr, macOS
# French Option — can be driven here instead of on a borrowed laptop. The
# second half is a source scan: Emscripten's GLFW port implements
# glfwGetKeyName and friends as abort(), which tears the WASM module down,
# and none of them is a compile error, so only a scan catches the class.
add_executable(test_quick_slot_commands quick_slot_commands_test.cpp)
target_include_directories(test_quick_slot_commands PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME quick_slot_commands COMMAND test_quick_slot_commands)

add_executable(test_key_chord_policy key_chord_policy_test.cpp)
target_include_directories(test_key_chord_policy PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_definitions(test_key_chord_policy PRIVATE
    POM2_SOURCE_DIR=${CMAKE_SOURCE_DIR})
add_test(NAME key_chord_policy COMMAND test_key_chord_policy)
set_tests_properties(key_chord_policy PROPERTIES TIMEOUT 15)


# ─── Mockingboard smoke test ─────────────────────────────────────────────
# Pins the four behaviours music drivers depend on: $Cn0X / $Cn8X address
# decode (VIA1 / VIA2 selection from the slot ROM window), VIA → AY
# register addressing via the canonical LATCH → WRITE control sequence,
# 6522 timer 1 IRQ generation in both continuous and one-shot modes
# (incl. T1CL-read clearing IFR.T1 and dropping the slot IRQ line), and
# end-to-end AY tone synthesis producing a non-silent waveform.
# ─── Mockingboard music out: VGM / YM5 / WAV (AUDIO-013) ──────────────────
# A real card driven through its 6522s, captured, encoded, and read back by a
# VGM reader written in the test from the specification: the same writes at
# the same 44.1 kHz samples. Then YM5's frame view, the WAV writer and the
# lock-free capture ring the audio thread pushes into.

add_executable(test_ay_music_export
    ay_music_export_test.cpp
    ${CMAKE_SOURCE_DIR}/src/AyTraceReplay.cpp
    ${CMAKE_SOURCE_DIR}/src/AyMusicExport.cpp
    ${CMAKE_SOURCE_DIR}/src/WavRecorder.cpp
    ${CMAKE_SOURCE_DIR}/src/Mockingboard.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Formant.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Native.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263PhonemeData.cpp
    ${CMAKE_SOURCE_DIR}/src/M6502.cpp
    ${CMAKE_SOURCE_DIR}/src/M6502_Undoc.cpp
    ${CMAKE_SOURCE_DIR}/src/Memory.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryGamePort.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryCpuView.cpp
    ${CMAKE_SOURCE_DIR}/src/MemorySnapshotEnvironment.cpp
    ${CMAKE_SOURCE_DIR}/src/MemorySnapshotValidation.cpp
    ${CMAKE_SOURCE_DIR}/src/MemorySnapshot.cpp
    ${CMAKE_SOURCE_DIR}/src/CharRomDump.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryWatch.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryLanguageCard.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryPaste.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryVideoLog.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryBeamView.cpp
    ${CMAKE_SOURCE_DIR}/src/Keyboard.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryProfile_IIcClass.cpp
    ${CMAKE_SOURCE_DIR}/src/NoSlotClock.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/SlotBus.cpp
    ${CMAKE_SOURCE_DIR}/src/CassetteDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/AudioDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/SpeakerDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/ResourcePaths.cpp
)
target_include_directories(test_ay_music_export PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_ay_music_export PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_ay_music_export PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_ay_music_export PRIVATE winmm)
endif()
add_test(NAME ay_music_export COMMAND test_ay_music_export)
set_tests_properties(ay_music_export PROPERTIES TIMEOUT 30)

# ─── AY Keyboard (src/aykeys/): PT3, VGM, YM, the engine's clock ──────────
# Every PT3 is built byte by byte in the test (nothing copyrighted); every VGM
# and YM comes from POM2's own writer (AyMusicExport) and must read back to
# the same writes. Truncated and corrupted files of each kind are refused
# without a read past the end; the engine's frames land on audio-sample
# boundaries with no drift. Each format's SOURCE clock (YM5 / VGM header,
# YM3 / PT3 convention) and the rescale to each of the three target clocks
# (Spectrum, Atari ST, Mockingboard): identity bit-exact, clamps held.
# The window (AyKeysEditor) is not linked: no ImGui.
add_executable(test_ay_keys
    ay_keys_test.cpp
    ${CMAKE_SOURCE_DIR}/src/AyMusicExport.cpp
    ${CMAKE_SOURCE_DIR}/src/aykeys/AyKeysEngine.cpp
    ${CMAKE_SOURCE_DIR}/src/aykeys/AyRegisterStream.cpp
    ${CMAKE_SOURCE_DIR}/src/aykeys/AyTuneLoader.cpp
    ${CMAKE_SOURCE_DIR}/src/aykeys/LhaArchive.cpp
    ${CMAKE_SOURCE_DIR}/src/aykeys/ElectricDuet.cpp
    ${CMAKE_SOURCE_DIR}/src/aykeys/Mb1Player.cpp
    ${CMAKE_SOURCE_DIR}/src/aykeys/Pt3Player.cpp
    ${CMAKE_SOURCE_DIR}/src/aykeys/Pt3Tables.cpp
)
target_include_directories(test_ay_keys PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME ay_keys COMMAND test_ay_keys)
set_tests_properties(ay_keys PROPERTIES TIMEOUT 60)

# The beeper editor's preview: in tune, and heard with the CPU stopped.
add_executable(test_sfx_preview sfx_preview_test.cpp)
target_include_directories(test_sfx_preview PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME sfx_preview COMMAND test_sfx_preview)
set_tests_properties(sfx_preview PROPERTIES TIMEOUT 15)


add_executable(test_mockingboard
    mockingboard_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Mockingboard.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Formant.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Native.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263PhonemeData.cpp
    ${CMAKE_SOURCE_DIR}/src/M6502.cpp
    ${CMAKE_SOURCE_DIR}/src/M6502_Undoc.cpp
    ${CMAKE_SOURCE_DIR}/src/Memory.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryGamePort.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryCpuView.cpp
    ${CMAKE_SOURCE_DIR}/src/MemorySnapshotEnvironment.cpp
    ${CMAKE_SOURCE_DIR}/src/MemorySnapshotValidation.cpp
    ${CMAKE_SOURCE_DIR}/src/MemorySnapshot.cpp
    ${CMAKE_SOURCE_DIR}/src/CharRomDump.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryWatch.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryLanguageCard.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryPaste.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryVideoLog.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryBeamView.cpp
    ${CMAKE_SOURCE_DIR}/src/Keyboard.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryProfile_IIcClass.cpp
    ${CMAKE_SOURCE_DIR}/src/NoSlotClock.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/SlotBus.cpp
    ${CMAKE_SOURCE_DIR}/src/CassetteDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/AudioDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/SpeakerDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/ResourcePaths.cpp
)
target_include_directories(test_mockingboard PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_mockingboard PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_mockingboard PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_mockingboard PRIVATE winmm)
endif()

add_test(NAME mockingboard_smoke COMMAND test_mockingboard)
set_tests_properties(mockingboard_smoke PROPERTIES TIMEOUT 5)

# ─── Mockingboard AUDIO QUALITY ─────────────────────────────────────────
# Spectral purity, DC offset, sub-buffer write placement under a bursty
# producer, and the 16 MAME envelope shape sequences. Separate from
# `mockingboard_smoke` (register/IRQ plumbing + "is it silent") because
# these assert on the rendered signal itself. Same source list.
add_executable(test_mockingboard_audio_quality
    mockingboard_audio_quality_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Mockingboard.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Formant.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Native.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263PhonemeData.cpp
    ${CMAKE_SOURCE_DIR}/src/M6502.cpp
    ${CMAKE_SOURCE_DIR}/src/M6502_Undoc.cpp
    ${CMAKE_SOURCE_DIR}/src/Memory.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryGamePort.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryCpuView.cpp
    ${CMAKE_SOURCE_DIR}/src/MemorySnapshotEnvironment.cpp
    ${CMAKE_SOURCE_DIR}/src/MemorySnapshotValidation.cpp
    ${CMAKE_SOURCE_DIR}/src/MemorySnapshot.cpp
    ${CMAKE_SOURCE_DIR}/src/CharRomDump.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryWatch.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryLanguageCard.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryPaste.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryVideoLog.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryBeamView.cpp
    ${CMAKE_SOURCE_DIR}/src/Keyboard.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryProfile_IIcClass.cpp
    ${CMAKE_SOURCE_DIR}/src/NoSlotClock.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/SlotBus.cpp
    ${CMAKE_SOURCE_DIR}/src/CassetteDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/AudioDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/SpeakerDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/ResourcePaths.cpp
)
target_include_directories(test_mockingboard_audio_quality PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_mockingboard_audio_quality PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_mockingboard_audio_quality PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_mockingboard_audio_quality PRIVATE winmm)
endif()

add_test(NAME mockingboard_audio_quality COMMAND test_mockingboard_audio_quality)
set_tests_properties(mockingboard_audio_quality PROPERTIES TIMEOUT 30)


# ─── Mockingboard lazy timer-sync smoke test ───────────────────────────
# Pins the cycle-accurate VIA timer catch-up on every MMIO access. Without
# it, tight detection routines (Nox Archaist, Skyfox, Broadside) that
# write T1 then read IFR a handful of cycles later would always see
# IFR.T1=0 because POM2 advances slot peripherals in batched slices.
# Also exercises the `cpu_ == nullptr` fallback path so the legacy
# `mockingboard_smoke` semantics still hold for harnesses that drive
# the card without a CPU back-pointer.
add_executable(test_mockingboard_sync
    mockingboard_sync_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Mockingboard.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Formant.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Native.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263PhonemeData.cpp
    ${CMAKE_SOURCE_DIR}/src/M6502.cpp
    ${CMAKE_SOURCE_DIR}/src/M6502_Undoc.cpp
    ${CMAKE_SOURCE_DIR}/src/Memory.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryGamePort.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryCpuView.cpp
    ${CMAKE_SOURCE_DIR}/src/MemorySnapshotEnvironment.cpp
    ${CMAKE_SOURCE_DIR}/src/MemorySnapshotValidation.cpp
    ${CMAKE_SOURCE_DIR}/src/MemorySnapshot.cpp
    ${CMAKE_SOURCE_DIR}/src/CharRomDump.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryWatch.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryLanguageCard.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryPaste.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryVideoLog.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryBeamView.cpp
    ${CMAKE_SOURCE_DIR}/src/Keyboard.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryProfile_IIcClass.cpp
    ${CMAKE_SOURCE_DIR}/src/NoSlotClock.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/SlotBus.cpp
    ${CMAKE_SOURCE_DIR}/src/CassetteDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/AudioDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/SpeakerDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/ResourcePaths.cpp
)
target_include_directories(test_mockingboard_sync PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_mockingboard_sync PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_mockingboard_sync PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_mockingboard_sync PRIVATE winmm)
endif()

add_test(NAME mockingboard_sync_smoke COMMAND test_mockingboard_sync)
set_tests_properties(mockingboard_sync_smoke PROPERTIES TIMEOUT 5)


# ─── Mockingboard 4am-style detection smoke test ───────────────────────
# Stages the EXACT 6502 instruction sequence used by Total Replay / 4am /
# French Touch / Nox Archaist to detect a Mockingboard: two LDA ($10),Y
# reads of T1CL with a STA in between, then SBC. After the lazy sync
# patch the accumulator must hold $F8 (= -8) — the difference between
# two T1CL reads exactly 8 CPU cycles apart. Pre-fix this would be $00.
add_executable(test_mockingboard_4am_detect
    mockingboard_4am_detect_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Mockingboard.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Formant.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Native.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263PhonemeData.cpp
    ${CMAKE_SOURCE_DIR}/src/M6502.cpp
    ${CMAKE_SOURCE_DIR}/src/M6502_Undoc.cpp
    ${CMAKE_SOURCE_DIR}/src/Memory.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryGamePort.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryCpuView.cpp
    ${CMAKE_SOURCE_DIR}/src/MemorySnapshotEnvironment.cpp
    ${CMAKE_SOURCE_DIR}/src/MemorySnapshotValidation.cpp
    ${CMAKE_SOURCE_DIR}/src/MemorySnapshot.cpp
    ${CMAKE_SOURCE_DIR}/src/CharRomDump.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryWatch.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryLanguageCard.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryPaste.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryVideoLog.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryBeamView.cpp
    ${CMAKE_SOURCE_DIR}/src/Keyboard.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryProfile_IIcClass.cpp
    ${CMAKE_SOURCE_DIR}/src/NoSlotClock.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/SlotBus.cpp
    ${CMAKE_SOURCE_DIR}/src/CassetteDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/AudioDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/SpeakerDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/ResourcePaths.cpp
)
target_include_directories(test_mockingboard_4am_detect PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_mockingboard_4am_detect PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_mockingboard_4am_detect PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_mockingboard_4am_detect PRIVATE winmm)
endif()

add_test(NAME mockingboard_4am_detect_smoke
         COMMAND test_mockingboard_4am_detect)
set_tests_properties(mockingboard_4am_detect_smoke PROPERTIES TIMEOUT 5)


# ─── Mockingboard IRQ delivery end-to-end smoke test ───────────────────
# Stages a tight IRQ handler driven by T1 underflow and asserts the
# handler is actually invoked through the CPU IRQ path while user code
# spins. Gate for any change that affects IRQ aggregation, Mockingboard
# sync, or M6502::step's IRQ check. Failure here = silent IRQ-driven
# music (Ultima IV, Nox Archaist, PT3 players, every modern player).
add_executable(test_mockingboard_irq_delivery
    mockingboard_irq_delivery_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Mockingboard.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Formant.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Native.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263PhonemeData.cpp
    ${CMAKE_SOURCE_DIR}/src/M6502.cpp
    ${CMAKE_SOURCE_DIR}/src/M6502_Undoc.cpp
    ${CMAKE_SOURCE_DIR}/src/Memory.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryGamePort.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryCpuView.cpp
    ${CMAKE_SOURCE_DIR}/src/MemorySnapshotEnvironment.cpp
    ${CMAKE_SOURCE_DIR}/src/MemorySnapshotValidation.cpp
    ${CMAKE_SOURCE_DIR}/src/MemorySnapshot.cpp
    ${CMAKE_SOURCE_DIR}/src/CharRomDump.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryWatch.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryLanguageCard.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryPaste.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryVideoLog.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryBeamView.cpp
    ${CMAKE_SOURCE_DIR}/src/Keyboard.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryProfile_IIcClass.cpp
    ${CMAKE_SOURCE_DIR}/src/NoSlotClock.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/SlotBus.cpp
    ${CMAKE_SOURCE_DIR}/src/CassetteDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/AudioDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/SpeakerDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/ResourcePaths.cpp
)
target_include_directories(test_mockingboard_irq_delivery PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_mockingboard_irq_delivery PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_mockingboard_irq_delivery PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_mockingboard_irq_delivery PRIVATE winmm)
endif()

add_test(NAME mockingboard_irq_delivery_smoke
         COMMAND test_mockingboard_irq_delivery)
set_tests_properties(mockingboard_irq_delivery_smoke PROPERTIES TIMEOUT 5)


# ─── Mockingboard IRQ through the //e Enhanced Monitor ROM ──────────────
# Reproduces the exact path Ultima IV / Nox Archaist / Total Replay use:
# IRQ vector $FFFE → //e Monitor IRQ entry at $C3FA → save state →
# JMP through $03FE/$03FF to a user handler. The user handler acks T1
# by writing $7F to $C40D (Nox Archaist's pattern, found at HDV file
# offset 0x00B6F0). Skips silently if apple2e.rom is missing.
add_executable(test_mockingboard_iie_irq
    mockingboard_iie_irq_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Mockingboard.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Formant.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Native.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263PhonemeData.cpp
    ${CMAKE_SOURCE_DIR}/src/M6502.cpp
    ${CMAKE_SOURCE_DIR}/src/M6502_Undoc.cpp
    ${CMAKE_SOURCE_DIR}/src/Memory.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryGamePort.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryCpuView.cpp
    ${CMAKE_SOURCE_DIR}/src/MemorySnapshotEnvironment.cpp
    ${CMAKE_SOURCE_DIR}/src/MemorySnapshotValidation.cpp
    ${CMAKE_SOURCE_DIR}/src/MemorySnapshot.cpp
    ${CMAKE_SOURCE_DIR}/src/CharRomDump.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryWatch.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryLanguageCard.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryPaste.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryVideoLog.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryBeamView.cpp
    ${CMAKE_SOURCE_DIR}/src/Keyboard.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryProfile_IIcClass.cpp
    ${CMAKE_SOURCE_DIR}/src/NoSlotClock.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/SlotBus.cpp
    ${CMAKE_SOURCE_DIR}/src/CassetteDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/AudioDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/SpeakerDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/ResourcePaths.cpp
)
target_include_directories(test_mockingboard_iie_irq PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_mockingboard_iie_irq PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_mockingboard_iie_irq PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_mockingboard_iie_irq PRIVATE winmm)
endif()

add_test(NAME mockingboard_iie_irq_smoke
         COMMAND test_mockingboard_iie_irq)
set_tests_properties(mockingboard_iie_irq_smoke PROPERTIES TIMEOUT 10)


# ─── Super Serial Card ACIA smoke test ───────────────────────────────────
# Pins the 6551-shaped register behaviour against MAME `mos6551.cpp` as
# source of truth: echo mode (REM), read_rdr clearing OVERRUN/FRAMING/
# PARITY/RDRF, DTR side-effects (cmd bit 0 = 0 disables RX/TX IRQ + drops
# pending TX), DCD/DSR transition state tracking, overrun latching on
# ring overflow, control-register baud-rate decode (1.8432 MHz xtal), and
# programmed-reset preserving parity bits 5-7 in the command register.
# Pure ACIA unit test — the TCP bridge / worker thread is not exercised.
add_executable(test_ssc_acia
    ssc_acia_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/SuperSerialCard.cpp
    ${CMAKE_SOURCE_DIR}/src/SuperSerialCard_Lines.cpp
    ${CMAKE_SOURCE_DIR}/src/SuperSerialTcpTransport.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_ssc_acia PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_ssc_acia PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_ssc_acia PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_ssc_acia PRIVATE winmm ws2_32)
endif()

add_test(NAME ssc_acia_smoke COMMAND test_ssc_acia)
set_tests_properties(ssc_acia_smoke PROPERTIES TIMEOUT 5)

# ADTPro VSDrive packet framing and block persistence, as spoken by
# a2filecmd's vsdrive.s driver.
add_executable(test_vsdrive_protocol
    vsdrive_protocol_test.cpp
    ${CMAKE_SOURCE_DIR}/src/adtpro/VsDriveProtocol.cpp)
target_include_directories(test_vsdrive_protocol PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME vsdrive_protocol COMMAND test_vsdrive_protocol)
set_tests_properties(vsdrive_protocol PROPERTIES TIMEOUT 5)

add_executable(test_vsdrive_serial vsdrive_serial_test.cpp)
target_include_directories(test_vsdrive_serial PRIVATE ${CMAKE_SOURCE_DIR}/src)
# The SSC, the ADTPro transport, its engine and the VSDrive protocol come
# with the core.
target_link_libraries(test_vsdrive_serial PRIVATE pom2_core_test)
add_test(NAME vsdrive_serial COMMAND test_vsdrive_serial)
set_tests_properties(vsdrive_serial PROPERTIES TIMEOUT 10)

# POM2's ADTPro server behind the EMULATED serial card: Speediboot typed at
# the guest's line rate with its pauses in MACHINE time, what the guest
# echoes meanwhile dropped, and a request answered by the engine's worker
# (a file's size) reaching the guest through the card.
add_executable(test_adt_machine_transport adt_machine_transport_test.cpp)
target_include_directories(test_adt_machine_transport PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(test_adt_machine_transport PRIVATE pom2_core_test)
add_test(NAME adt_machine_transport COMMAND test_adt_machine_transport)
set_tests_properties(adt_machine_transport PROPERTIES TIMEOUT 90)

# ─── The telnet keyboard bridge is a terminal, not a clipboard (hunt #14) ─
# Control bytes reach $C000 (Ctrl-C, $08, ESC), ENTER is one CR even under
# negotiated BINARY and across a split CR LF, a new client does not inherit
# the previous one's unread RX, and the ACIA's RDR is a latch. The sixth
# case is the negative control: the clipboard paste keeps its filter.
add_executable(test_ssc_keyboard_bridge
    ssc_keyboard_bridge_test.cpp
    ${CMAKE_SOURCE_DIR}/src/SuperSerialCard.cpp
    ${CMAKE_SOURCE_DIR}/src/SuperSerialCard_Lines.cpp
    ${CMAKE_SOURCE_DIR}/src/SuperSerialTcpTransport.cpp
    ${POM2_TEST_CORE_SOURCES})
target_include_directories(test_ssc_keyboard_bridge PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_ssc_keyboard_bridge PRIVATE ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_ssc_keyboard_bridge PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_ssc_keyboard_bridge PRIVATE winmm ws2_32)
endif()
add_test(NAME ssc_keyboard_bridge COMMAND test_ssc_keyboard_bridge)
set_tests_properties(ssc_keyboard_bridge PROPERTIES TIMEOUT 90)

# ─── AI Control HTTP server smoke test ────────────────────────────────────
# Pins the HTTP/1.1 contract the AiControlServer offers to external AI
# agents: GET /status returns a well-formed JSON envelope, auth gating
# via X-POM2-Token returns 401 vs 200, /mem round-trips a byte through
# Memory::memWrite, /reset accepts hard/soft/cold, /speed adjusts
# cycles/frame, and unknown paths return 404 / wrong methods return 405.
# Stands up a real EmulationController + the server on an EPHEMERAL
# 127.0.0.1 port (the test asks the kernel for one and hands it to
# AiControlServer — a fixed 36502 collided with a parallel ctest run) so the
# test exercises the full path including the worker thread.
add_executable(test_ai_control_json ai_control_json_test.cpp)
target_include_directories(test_ai_control_json PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME ai_control_json COMMAND test_ai_control_json)

add_executable(test_ai_control_server
    ai_control_server_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHardDiskCard.cpp
    ${CMAKE_SOURCE_DIR}/src/AiControlServer.cpp
    ${CMAKE_SOURCE_DIR}/src/AiControlServer_Program.cpp
    ${CMAKE_SOURCE_DIR}/src/AiControlServer_Mouse.cpp
    ${CMAKE_SOURCE_DIR}/src/ProgramLoad.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleSingle.cpp
    ${CMAKE_SOURCE_DIR}/src/TextScreenCapture.cpp
    ${CMAKE_SOURCE_DIR}/src/AiControlServer_Printer.cpp
    ${CMAKE_SOURCE_DIR}/src/PrinterPortControl.cpp
    ${CMAKE_SOURCE_DIR}/src/CentronicsPrinter.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleParallelCard.cpp
    ${CMAKE_SOURCE_DIR}/src/GrapplerClassicCard.cpp
    ${CMAKE_SOURCE_DIR}/src/GrapplerCard.cpp
    ${CMAKE_SOURCE_DIR}/src/PrinterCard.cpp
    ${CMAKE_SOURCE_DIR}/src/SuperSerialCard.cpp
    ${CMAKE_SOURCE_DIR}/src/SuperSerialCard_Lines.cpp
    ${CMAKE_SOURCE_DIR}/src/MediaMount.cpp
    ${CMAKE_SOURCE_DIR}/src/SystemProfile.cpp
    ${CMAKE_SOURCE_DIR}/src/MachineSnapshot.cpp
    ${CMAKE_SOURCE_DIR}/src/RewindBuffer.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_ChatMauve.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Beam.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_LoRes7M.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Burst.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_OeDemod.cpp
    ${CMAKE_SOURCE_DIR}/src/ColourBurst.cpp
    ${CMAKE_SOURCE_DIR}/src/PalColourEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/BurstMonitor.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleWinNtsc.cpp
    ${CMAKE_SOURCE_DIR}/src/LeChatMauveCard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController_Socket.cpp
    ${CMAKE_SOURCE_DIR}/src/ZipChip.cpp
    ${CMAKE_SOURCE_DIR}/src/FastChip.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController_Storage.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController_Clock.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController_TimeTravel.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController_Input.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController_Reset.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
    ${CMAKE_SOURCE_DIR}/src/BlockWriteBackExecutor.cpp
    ${CMAKE_SOURCE_DIR}/src/IIcExternalSmartPort.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortBusDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Debugger.cpp
    ${CMAKE_SOURCE_DIR}/src/OsCallTrace.cpp
    ${CMAKE_SOURCE_DIR}/src/OsCallTrace_Guest.cpp
    ${CMAKE_SOURCE_DIR}/src/FloppySoundDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/MouseCard.cpp
    ${CMAKE_SOURCE_DIR}/src/MouseCardAppleWin.cpp
    ${CMAKE_SOURCE_DIR}/src/IIcMouse.cpp
    ${CMAKE_SOURCE_DIR}/src/M68705P3.cpp
    ${CMAKE_SOURCE_DIR}/src/MC6821.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_link_libraries(test_ai_control_server PRIVATE pom2_core_test)
target_include_directories(test_ai_control_server PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${IMGUI_DIR}     # miniaudio.h location for FloppySoundDevice
)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_ai_control_server PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_ai_control_server PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_ai_control_server PRIVATE winmm ws2_32)
endif()

add_test(NAME ai_control_server_smoke COMMAND test_ai_control_server)
set_tests_properties(ai_control_server_smoke PROPERTIES TIMEOUT 90)


# ─── WOZ write-back smoke test ────────────────────────────────────────────
# Pins the WOZ write-back path: writeFlux splices into bitStream[qt],
# saveDirty() repacks dirty quarter-tracks back into the original file
# bytes (CRC32 zeroed per Applesauce WOZ 2.1 spec), and INFO.write_protected
# survives setWriteBackEnabled(true). Exercises both WOZ1 (fixed slot)
# and WOZ2 (block-indexed) variants. Pure DiskImage unit test — no
# DiskIICard / LSS plumbing involved.
add_executable(test_woz_writeback
    woz_writeback_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
)
target_include_directories(test_woz_writeback PRIVATE ${CMAKE_SOURCE_DIR}/src)

add_test(NAME woz_writeback_smoke COMMAND test_woz_writeback)
set_tests_properties(woz_writeback_smoke PROPERTIES TIMEOUT 5)


# ─── H.E.R.O. read-hang probe (diagnostic, not a CTest target) ────────────
# Loads a .dsk image and walks the nibble buffer, the bit stream, and
# the actual LSS read path to spot where the prologue D5 AA 96 disappears.
# Used to investigate the long-standing "$96 repeated, no D5/AA seen"
# stall during the H.E.R.O. title screen load.
add_executable(hero_probe EXCLUDE_FROM_ALL
    hero_probe.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/SlotBus.cpp
)
target_include_directories(hero_probe PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(hero_probe PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(hero_probe PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(hero_probe PRIVATE winmm)
endif()

# ─── Phase-4-final OE A/B verification tool (GL, EXCLUDE_FROM_ALL) ─────────
# Proves the demod-only + CrtEffectStack split is equivalent to the current
# single-pass OE shader. Needs a real GL context — NOT a ctest. Build with
#   make ntsc_oe_ab
# then: POM2_BASELINE=1 ./tests/ntsc_oe_ab   (capture), refactor, ./tests/ntsc_oe_ab
add_executable(ntsc_oe_ab EXCLUDE_FROM_ALL
    ntsc_oe_ab_tool.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_ChatMauve.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Beam.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_LoRes7M.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Burst.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_OeDemod.cpp
    ${CMAKE_SOURCE_DIR}/src/ColourBurst.cpp
    ${CMAKE_SOURCE_DIR}/src/PalColourEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/BurstMonitor.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleWinNtsc.cpp
    ${CMAKE_SOURCE_DIR}/src/LeChatMauveCard.cpp
    ${CMAKE_SOURCE_DIR}/src/NtscPostProcessor.cpp
    ${CMAKE_SOURCE_DIR}/src/CrtEffectStack.cpp
    ${CMAKE_SOURCE_DIR}/src/OpenGLShader.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(ntsc_oe_ab PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_definitions(ntsc_oe_ab PRIVATE GLFW_INCLUDE_NONE)
if(APPLE)
    target_compile_definitions(ntsc_oe_ab PRIVATE GL_SILENCE_DEPRECATION)
endif()
target_link_libraries(ntsc_oe_ab PRIVATE ${GLFW_TARGET} ${OPENGL_LIBRARIES})
if(UNIX AND NOT APPLE)
    target_link_libraries(ntsc_oe_ab PRIVATE ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(ntsc_oe_ab PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(ntsc_oe_ab PRIVATE winmm)
endif()

# ─── Artifact-colour phase probe (diagnostic, EXCLUDE_FROM_ALL, no GL) ─────
add_executable(artifact_probe EXCLUDE_FROM_ALL
    artifact_phase_probe.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_ChatMauve.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Beam.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_LoRes7M.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Burst.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_OeDemod.cpp
    ${CMAKE_SOURCE_DIR}/src/ColourBurst.cpp
    ${CMAKE_SOURCE_DIR}/src/PalColourEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/BurstMonitor.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleWinNtsc.cpp
    ${CMAKE_SOURCE_DIR}/src/LeChatMauveCard.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(artifact_probe PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(artifact_probe PRIVATE ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(artifact_probe PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(artifact_probe PRIVATE winmm)
endif()

# ─── Real-GLSL OE signal viewer (diagnostic, EXCLUDE_FROM_ALL, GL) ─────────
add_executable(oe_signal_view EXCLUDE_FROM_ALL
    oe_signal_view.cpp
    ${CMAKE_SOURCE_DIR}/src/NtscPostProcessor.cpp
    ${CMAKE_SOURCE_DIR}/src/OpenGLShader.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(oe_signal_view PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_definitions(oe_signal_view PRIVATE GLFW_INCLUDE_NONE)
if(APPLE)
    target_compile_definitions(oe_signal_view PRIVATE GL_SILENCE_DEPRECATION)
endif()
target_link_libraries(oe_signal_view PRIVATE ${GLFW_TARGET} ${OPENGL_LIBRARIES})
if(UNIX AND NOT APPLE)
    target_link_libraries(oe_signal_view PRIVATE ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(oe_signal_view PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(oe_signal_view PRIVATE winmm)
endif()

# ─── CRT barrel/scanline moiré viewer (diagnostic, EXCLUDE_FROM_ALL, GL) ───
# Compiles the CrtEffectStack shader offscreen and renders a barrel + scanline
# + shadow-mask test (optional PPM source via argv[1]) → /tmp/crt_barrel_*.ppm.
# Used to confirm the analytic-AA fix kills barrel moiré. No CI hash (the GL
# path is FP/driver-dependent); inspect the PPMs by eye.
# ── CRT glass pass: resampling + first-frame persistence (GL) ─────────────
# The first ctest that links CrtEffectStack.cpp (only the two EXCLUDE_FROM_ALL
# diagnostics did before), so tools/coverage_linked_sources.txt gains a source
# — it may grow, and this grows it.
#
# Needs a real GL 3.2 context. Exits 77 (ctest SKIP) where none can be made,
# which is what CI gets; run it locally / on any machine with a GPU.
# Same link shape as oe_signal_view / crt_barrel_view below. (Bug hunt #13, 2026-09-09.)
add_executable(test_crt_glass_resample
    crt_glass_resample_test.cpp
    ${CMAKE_SOURCE_DIR}/src/CrtEffectStack.cpp
    ${CMAKE_SOURCE_DIR}/src/OpenGLShader.cpp
)
target_include_directories(test_crt_glass_resample PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(APPLE)
    target_compile_definitions(test_crt_glass_resample PRIVATE GL_SILENCE_DEPRECATION)
endif()
target_link_libraries(test_crt_glass_resample PRIVATE ${GLFW_TARGET} ${OPENGL_LIBRARIES})
if(UNIX AND NOT APPLE)
    target_link_libraries(test_crt_glass_resample PRIVATE ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(WIN32)
    target_link_libraries(test_crt_glass_resample PRIVATE winmm)
endif()

add_test(NAME crt_glass_resample COMMAND test_crt_glass_resample)
# 120: the software-GL job (Mesa llvmpipe) is the one that runs it, at 6.4-7.1 s
# before the cases added on 2026-12-05 (about 2.4 times the pixels through a
# heavier shader); 0.6 s on a GPU. 20 would have been within reach.
set_tests_properties(crt_glass_resample PROPERTIES
    TIMEOUT 120
    SKIP_RETURN_CODE 77)

# ── 3D voxel view: a render-target size the driver refuses (GL) ────────────
# A size past GL_MAX_TEXTURE_SIZE left the old storage attached and was taken
# as accepted. SKIPs (77) without a GL context, as crt_glass_resample.
add_executable(test_voxel3d_targets
    voxel3d_targets_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Voxel3DRenderer.cpp
    ${CMAKE_SOURCE_DIR}/src/OpenGLShader.cpp
)
target_include_directories(test_voxel3d_targets PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(APPLE)
    target_compile_definitions(test_voxel3d_targets PRIVATE GL_SILENCE_DEPRECATION)
endif()
target_link_libraries(test_voxel3d_targets PRIVATE ${GLFW_TARGET} ${OPENGL_LIBRARIES})
if(UNIX AND NOT APPLE)
    target_link_libraries(test_voxel3d_targets PRIVATE ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(WIN32)
    target_link_libraries(test_voxel3d_targets PRIVATE winmm)
endif()
add_test(NAME voxel3d_targets COMMAND test_voxel3d_targets)
set_tests_properties(voxel3d_targets PROPERTIES
    TIMEOUT 60
    SKIP_RETURN_CODE 77)

# ── Every Picture / Glass control of CRT Settings moves the glass pass (GL) ──
# The list is CrtPanelPolicy.h's: a control it shows as acting must have a
# case here and must change the picture. SKIPs (77) without a GL context.
add_executable(test_crt_glass_knobs
    crt_glass_knobs_test.cpp
    ${CMAKE_SOURCE_DIR}/src/CrtEffectStack.cpp
    ${CMAKE_SOURCE_DIR}/src/OpenGLShader.cpp
)
target_include_directories(test_crt_glass_knobs PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(APPLE)
    target_compile_definitions(test_crt_glass_knobs PRIVATE GL_SILENCE_DEPRECATION)
endif()
target_link_libraries(test_crt_glass_knobs PRIVATE ${GLFW_TARGET} ${OPENGL_LIBRARIES})
if(UNIX AND NOT APPLE)
    target_link_libraries(test_crt_glass_knobs PRIVATE ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(WIN32)
    target_link_libraries(test_crt_glass_knobs PRIVATE winmm)
endif()
add_test(NAME crt_glass_knobs COMMAND test_crt_glass_knobs)
set_tests_properties(crt_glass_knobs PROPERTIES
    TIMEOUT 120
    SKIP_RETURN_CODE 77)

# Built and run by ctest since 2026-09-17 (TODO G5-10): it CHECKS the mask
# pitch (exit 3) and the RGB bandwidth pre-pass (exit 4), which had no pin at
# all. SKIPs (77) without a GL context; the CI `gl-software` job gives it one.
add_executable(crt_barrel_view
    crt_barrel_view.cpp
    ${CMAKE_SOURCE_DIR}/src/CrtEffectStack.cpp
    ${CMAKE_SOURCE_DIR}/src/OpenGLShader.cpp
)
target_include_directories(crt_barrel_view PRIVATE ${CMAKE_SOURCE_DIR}/src
                                                   ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(crt_barrel_view PRIVATE GLFW_INCLUDE_NONE)
if(APPLE)
    target_compile_definitions(crt_barrel_view PRIVATE GL_SILENCE_DEPRECATION)
endif()
target_link_libraries(crt_barrel_view PRIVATE ${GLFW_TARGET} ${OPENGL_LIBRARIES})
if(UNIX AND NOT APPLE)
    target_link_libraries(crt_barrel_view PRIVATE ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(WIN32)
    target_link_libraries(crt_barrel_view PRIVATE winmm)
endif()
add_test(NAME crt_barrel_view COMMAND crt_barrel_view)
set_tests_properties(crt_barrel_view PROPERTIES TIMEOUT 60 SKIP_RETURN_CODE 77)

# ─── writeFlux revolution-anchor + padded re-pack regression ──────────────
# Pins the MAME write_flux semantics (anchored find_position) and the
# padded cell-timeline re-pack. See disk_writeflux_anchor_test.cpp.
add_executable(test_disk_writeflux_anchor
    disk_writeflux_anchor_test.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_disk_writeflux_anchor PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_disk_writeflux_anchor PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_disk_writeflux_anchor PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_disk_writeflux_anchor PRIVATE winmm)
endif()
add_test(NAME disk_writeflux_anchor COMMAND test_disk_writeflux_anchor)
set_tests_properties(disk_writeflux_anchor PROPERTIES TIMEOUT 10)

# ─── Write-back framing: a written data field must land exactly ───────────
# Writes a DOS 3.3 data field over a stock 16-sector track through
# writeFlux, chunked the way DiskIICard flushes, and asserts the payload
# reads back byte-for-byte with no collateral damage to its neighbours.
# Pins both halves of the 2026-07 fix: frame the incoming cells with the
# read sequencer's self-sync rule instead of the old track's nibble grid,
# and take the cell grid from the write clock, not the revolution anchor.
# See disk_writeflux_framing_test.cpp.
add_executable(test_disk_writeflux_framing
    disk_writeflux_framing_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
)
target_include_directories(test_disk_writeflux_framing PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME disk_writeflux_framing COMMAND test_disk_writeflux_framing)
# 60, not 10. The test is the suite's most instrumentation-sensitive one:
# 0.6 s native, 10.3 s under ASan+UBSan — just over the old budget, so the
# project's own sanitizer sweeps reported it as a failure while it was
# passing. The timeout is there to catch a HANG in the write-back framing,
# and 60 s still does that with two orders of magnitude of margin over the
# native cost (bug hunt 8).
set_tests_properties(disk_writeflux_framing PROPERTIES TIMEOUT 60)

# ─── ProDOSHardDiskCard slot-ROM STATUS X/Y + no-media read ───────────────
# Executes the real slot ROM on a 6502: STATUS returns block count in X/Y
# (clamped to $FFFF), READ with no media returns C=1/A=$28.
# See hdv_status_driver_test.cpp.
add_executable(test_hdv_status_driver
    hdv_status_driver_test.cpp
    ${POM2_TEST_CORE_SOURCES}
    ${CMAKE_SOURCE_DIR}/src/ProDOSHardDiskCard.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
)
target_include_directories(test_hdv_status_driver PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_hdv_status_driver PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_hdv_status_driver PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_hdv_status_driver PRIVATE winmm ws2_32)
endif()
add_test(NAME hdv_status_driver COMMAND test_hdv_status_driver)
set_tests_properties(hdv_status_driver PROPERTIES TIMEOUT 10)

# ─── AI /mouse endpoint vs the AppleWin-HLE mouse card ────────────────────
# Split from ai_control_server_smoke: needs MouseCardAppleWin (+ MC6821).
# See ai_mouse_hle_probe_test.cpp.
add_executable(test_ai_mouse_hle_probe
    ai_mouse_hle_probe_test.cpp
    ${CMAKE_SOURCE_DIR}/src/AiControlServer.cpp
    ${CMAKE_SOURCE_DIR}/src/TextScreenCapture.cpp
    ${CMAKE_SOURCE_DIR}/src/AiControlServer_Printer.cpp
    ${CMAKE_SOURCE_DIR}/src/PrinterPortControl.cpp
    ${CMAKE_SOURCE_DIR}/src/CentronicsPrinter.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleParallelCard.cpp
    ${CMAKE_SOURCE_DIR}/src/GrapplerClassicCard.cpp
    ${CMAKE_SOURCE_DIR}/src/GrapplerCard.cpp
    ${CMAKE_SOURCE_DIR}/src/PrinterCard.cpp
    ${CMAKE_SOURCE_DIR}/src/SuperSerialCard.cpp
    ${CMAKE_SOURCE_DIR}/src/SuperSerialCard_Lines.cpp
    ${CMAKE_SOURCE_DIR}/src/MediaMount.cpp
    ${CMAKE_SOURCE_DIR}/src/SystemProfile.cpp
    ${CMAKE_SOURCE_DIR}/src/MachineSnapshot.cpp
    ${CMAKE_SOURCE_DIR}/src/RewindBuffer.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_ChatMauve.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Beam.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_LoRes7M.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Burst.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_OeDemod.cpp
    ${CMAKE_SOURCE_DIR}/src/ColourBurst.cpp
    ${CMAKE_SOURCE_DIR}/src/PalColourEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/BurstMonitor.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleWinNtsc.cpp
    ${CMAKE_SOURCE_DIR}/src/LeChatMauveCard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController_Socket.cpp
    ${CMAKE_SOURCE_DIR}/src/ZipChip.cpp
    ${CMAKE_SOURCE_DIR}/src/FastChip.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController_Storage.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController_Clock.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController_TimeTravel.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController_Input.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController_Reset.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
    ${CMAKE_SOURCE_DIR}/src/BlockWriteBackExecutor.cpp
    ${CMAKE_SOURCE_DIR}/src/IIcExternalSmartPort.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortBusDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Debugger.cpp
    ${CMAKE_SOURCE_DIR}/src/OsCallTrace.cpp
    ${CMAKE_SOURCE_DIR}/src/OsCallTrace_Guest.cpp
    ${CMAKE_SOURCE_DIR}/src/FloppySoundDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/MouseCard.cpp
    ${CMAKE_SOURCE_DIR}/src/MouseCardAppleWin.cpp
    ${CMAKE_SOURCE_DIR}/src/IIcMouse.cpp
    ${CMAKE_SOURCE_DIR}/src/M68705P3.cpp
    ${CMAKE_SOURCE_DIR}/src/MC6821.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_link_libraries(test_ai_mouse_hle_probe PRIVATE pom2_core_test)
target_include_directories(test_ai_mouse_hle_probe PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${IMGUI_DIR}     # miniaudio.h location for FloppySoundDevice
)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_ai_mouse_hle_probe PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_ai_mouse_hle_probe PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_ai_mouse_hle_probe PRIVATE winmm ws2_32)
endif()
add_test(NAME ai_mouse_hle_probe COMMAND test_ai_mouse_hle_probe)
set_tests_properties(ai_mouse_hle_probe PROPERTIES TIMEOUT 60)

# ─── Keyboard strobe $C01x mirror decode + IIe status sentinel ────────────
# II/II+ $C010 .mirror(0xf) per MAME apple2.cpp; IIe write-clears + the
# out-of-band iieReadStatus flag. See kbd_strobe_mirror_test.cpp.
add_executable(test_kbd_strobe_mirror
    kbd_strobe_mirror_test.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_kbd_strobe_mirror PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_kbd_strobe_mirror PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_kbd_strobe_mirror PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_kbd_strobe_mirror PRIVATE winmm)
endif()
add_test(NAME kbd_strobe_mirror COMMAND test_kbd_strobe_mirror)
set_tests_properties(kbd_strobe_mirror PROPERTIES TIMEOUT 10)

# ─── HGR Paint DHGR block model vs real renderDhgr ────────────────────────
# Pins the hgrpaint/ DHGR plane interleave, plot/colorAt round-trip, and the
# nibble↔colour mapping (rotl4-by-1, from MAME's square-filter decode)
# against Apple2Display::renderDhgr in ColorComp4Bit AND ColorNTSC, plus a
# cross-pin to the shared lo-res palette. Gate for HgrPaintModel + the
# Pom2HgrPaintHost offscreen staging assumptions.
add_executable(test_dhgr_paint_model
    dhgr_paint_model_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_ChatMauve.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Beam.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_LoRes7M.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Burst.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_OeDemod.cpp
    ${CMAKE_SOURCE_DIR}/src/ColourBurst.cpp
    ${CMAKE_SOURCE_DIR}/src/PalColourEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/BurstMonitor.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleWinNtsc.cpp
    ${CMAKE_SOURCE_DIR}/src/LeChatMauveCard.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrPaintModel.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_dhgr_paint_model PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_dhgr_paint_model PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_dhgr_paint_model PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_dhgr_paint_model PRIVATE winmm)
endif()
add_test(NAME dhgr_paint_model COMMAND test_dhgr_paint_model)
set_tests_properties(dhgr_paint_model PROPERTIES TIMEOUT 15)

# ─── WOZ 3.5" flux → blocks ───────────────────────────────────────────────
# POM2 has no GCR encoder, so a `.woz` (bit cells) has nothing to be mounted
# as unless it is decoded at load. Pins that decode with an INDEPENDENT
# encoder written straight from MAME's build_mac_track_gcr — sharing POM2's
# tables would make a bad table invisible.
add_executable(test_woz35_load
    woz35_load_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/ResourcePaths.cpp
)
target_include_directories(test_woz35_load PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME woz35_load COMMAND test_woz35_load)
set_tests_properties(woz35_load PROPERTIES TIMEOUT 30)

add_executable(test_moof35_load
    moof35_load_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/ResourcePaths.cpp
)
target_include_directories(test_moof35_load PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(test_moof35_load PRIVATE pom2_core_test)
add_test(NAME moof35_load COMMAND test_moof35_load)
set_tests_properties(moof35_load PROPERTIES TIMEOUT 30)

find_package(Python3 QUIET COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND AND TARGET pom2_disk)
    add_test(NAME disk_catalog_navigation COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/disk_catalog_navigation.py" $<TARGET_FILE:pom2_disk>)
    add_test(NAME disk_catalog_reference COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/disk_catalog_reference.py" $<TARGET_FILE:pom2_disk>)
    set_tests_properties(disk_catalog_reference PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60)
endif()
if(Python3_Interpreter_FOUND AND TARGET pom2_headless AND TARGET pom2_prodos)
    foreach(card IN ITEMS scsi superdrive profile5 profile10)
        add_test(NAME ${card}_prodos_roundtrip COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/firmware_prodos_roundtrip.py"
            $<TARGET_FILE:pom2_prodos> $<TARGET_FILE:pom2_headless> ${card})
        set_tests_properties(${card}_prodos_roundtrip PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)
    endforeach()
    add_test(NAME merlin_prodos_roundtrip COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/merlin_prodos_roundtrip.py"
        $<TARGET_FILE:pom2_prodos> $<TARGET_FILE:pom2_headless>)
    set_tests_properties(merlin_prodos_roundtrip PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)
endif()

add_executable(test_unidisk_control unidisk_control_test.cpp)
target_link_libraries(test_unidisk_control PRIVATE pom2_core_test)
add_test(NAME unidisk_control COMMAND test_unidisk_control)

add_executable(test_iicplus_format35 iicplus_format35_test.cpp)
target_link_libraries(test_iicplus_format35 PRIVATE pom2_core_test)
add_test(NAME iicplus_format35 COMMAND test_iicplus_format35)
# Seven boots and FORMATs of the genuine ROM.
set_tests_properties(iicplus_format35 PROPERTIES TIMEOUT 300 LABELS slow)

add_executable(test_superdrive_gcr_write superdrive_gcr_write_test.cpp)
target_link_libraries(test_superdrive_gcr_write PRIVATE pom2_core_test)
add_test(NAME superdrive_gcr_write COMMAND test_superdrive_gcr_write)

add_executable(test_superdrive_gcr_firmware superdrive_gcr_firmware_test.cpp)
target_link_libraries(test_superdrive_gcr_firmware PRIVATE pom2_core_test)
add_test(NAME superdrive_gcr_firmware COMMAND test_superdrive_gcr_firmware)

add_executable(test_profile_handshake profile_handshake_test.cpp)
target_link_libraries(test_profile_handshake PRIVATE pom2_core_test)
add_test(NAME profile_handshake COMMAND test_profile_handshake)

add_executable(test_apple_scsi_firmware apple_scsi_firmware_test.cpp)
target_compile_definitions(test_apple_scsi_firmware PRIVATE
    SCSI_WINDOW_BINARY="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/scsi-window/window.bin")
target_link_libraries(test_apple_scsi_firmware PRIVATE pom2_core_test)
add_test(NAME apple_scsi_firmware COMMAND test_apple_scsi_firmware)
set_tests_properties(apple_scsi_firmware PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)

add_executable(test_printshop_capture printshop_capture_test.cpp)
target_link_libraries(test_printshop_capture PRIVATE pom2_core_test)
add_test(NAME printshop_capture COMMAND test_printshop_capture)
set_tests_properties(printshop_capture PROPERTIES SKIP_RETURN_CODE 77)

set_tests_properties(unidisk_control superdrive_gcr_write superdrive_gcr_firmware
    PROPERTIES SKIP_RETURN_CODE 77)

add_executable(card_scenario_machine card_scenario_machine.cpp)
target_link_libraries(card_scenario_machine PRIVATE pom2_core_test)
if(Python3_Interpreter_FOUND AND TARGET pom2_dos33 AND TARGET pom2_prodos)
    if(TARGET pom2_headless)
        add_test(NAME wizardry_track_layout COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/wizardry_layout.py" $<TARGET_FILE:pom2_headless>)
        set_tests_properties(wizardry_track_layout PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)
        add_test(NAME disk_capture_review COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/capture_review.py" $<TARGET_FILE:pom2_headless>)
        set_tests_properties(disk_capture_review PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)
    endif()
    set(POM2_SSI263_RECORDINGS "" CACHE PATH "Directory containing the SSI-263 hardware recordings and guest disk")
    if(POM2_SSI263_RECORDINGS)
        add_test(NAME ssi263_recorded_phrase_rates COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/ssi263_recordings.py" $<TARGET_FILE:card_scenario_machine>
            "${POM2_SSI263_RECORDINGS}")
        set_tests_properties(ssi263_recorded_phrase_rates PROPERTIES TIMEOUT 90)
        set(POM2_SSI263_PARAMETER_ROM "" CACHE FILEPATH "SSI-263 parameter ROM for the native pitch comparison")
        if(POM2_SSI263_PARAMETER_ROM)
            add_test(NAME ssi263_native_recording_pitch COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/ssi263_recordings.py" $<TARGET_FILE:card_scenario_machine>
                "${POM2_SSI263_RECORDINGS}" "${POM2_SSI263_PARAMETER_ROM}")
            set_tests_properties(ssi263_native_recording_pitch PROPERTIES TIMEOUT 90)
        endif()
    endif()
    if(TARGET pom2_adt AND UNIX)
        add_test(NAME guest_vedrive COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/vedrive_guest.py" $<TARGET_FILE:card_scenario_machine>
            $<TARGET_FILE:pom2_prodos> $<TARGET_FILE:pom2_adt>)
        set_tests_properties(guest_vedrive PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77 RESOURCE_LOCK adt_udp_6502)
    endif()
    foreach(scenario IN ITEMS flux shared_disk printshop contiki wget kermit telnet joyport)
        if(scenario STREQUAL flux OR scenario STREQUAL shared_disk)
            set(utility pom2_dos33)
        elseif(scenario STREQUAL printshop)
            set(utility test_printshop_capture)
        else()
            set(utility pom2_prodos)
        endif()
        add_test(NAME guest_${scenario} COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/card_scenarios.py" ${scenario}
            $<TARGET_FILE:card_scenario_machine> $<TARGET_FILE:${utility}>)
        # wget and telnet run at the Apple's pace, 25 s at best: 240 s is the hang bound.
        set_tests_properties(guest_${scenario} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 240)
    endforeach()
endif()

add_executable(test_troll_sports_math troll_sports_math_test.cpp)
target_link_libraries(test_troll_sports_math PRIVATE pom2_core_test)
foreach(machine iicplus liron)
    add_test(NAME troll_sports_math_${machine} COMMAND test_troll_sports_math ${machine})
    set_tests_properties(troll_sports_math_${machine} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)
endforeach()

add_executable(test_casso_mockingboard casso_mockingboard_test.cpp)
target_link_libraries(test_casso_mockingboard PRIVATE pom2_core_test)
foreach(disk mockingboard-test mockingboard-irq-test mockingboard-speech-test pulse-probe phoneme-probe)
    add_test(NAME guest_${disk} COMMAND test_casso_mockingboard ${disk}
        "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/casso-mockingboard/${disk}.dsk")
    set_tests_properties(guest_${disk} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)
endforeach()

add_executable(test_prodos_hello_swap prodos_hello_swap_test.cpp ${CMAKE_SOURCE_DIR}/src/ProDOSDiskFs.cpp)
target_link_libraries(test_prodos_hello_swap PRIVATE pom2_core_test)
foreach(model superdrive liron iicplus)
    add_test(NAME prodos_hello_swap_${model} COMMAND test_prodos_hello_swap ${model})
    set_tests_properties(prodos_hello_swap_${model} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)
endforeach()

add_executable(test_superdrive_prodos_boot superdrive_prodos_boot_test.cpp)
target_include_directories(test_superdrive_prodos_boot PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(test_superdrive_prodos_boot PRIVATE pom2_core_test)
add_test(NAME superdrive_prodos_boot COMMAND test_superdrive_prodos_boot)
set_tests_properties(superdrive_prodos_boot PROPERTIES TIMEOUT 90)

# ─── HGR sprite blit (the byte layer under the sprite editor) ─────────────
# `HgrSpriteBlit.h` has always documented itself as "unit-tests standalone
# (hgr_sprite_blit_smoke)"; POM2 never had that test, and hgrsprite/ was the
# one module in the tree with no coverage at all. Pins extract/stamp against
# the row interleave, their edge clipping, magnifyColor2x's colour clock, and
# the DHGR-target ca65 export helpers — the last of which is where bug hunt 8
# found a heap over-read (the export sized its rows from the un-clipped shape
# width while the rasteriser clips at the 140-pixel DHGR line).
# Pure: no ImGui, no GL, no emulator.
# ─── Paint editor model: fill pattern, block-aware clip rotation (bug hunt #11)
add_executable(test_hgr_paint_fill_pattern
    hgr_paint_fill_pattern_test.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrPaintModel.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrConvert.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/Cam16.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/DhgrNtsc8Palette.cpp
)
target_include_directories(test_hgr_paint_fill_pattern PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/src/hgrpaint)
add_test(NAME hgr_paint_fill_pattern COMMAND test_hgr_paint_fill_pattern)
# 2 s in Release, 18 s alone under coverage instrumentation, over 30 s there on
# a loaded runner (2026-12-16).
set_tests_properties(hgr_paint_fill_pattern PROPERTIES TIMEOUT 120)

# ─── Paint editor fonts: built-in, sheet, BDF, TrueType (issue #28) ───────
add_executable(test_paint_font
    paint_font_test.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/FontLibrary.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrFont.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrPaintModel.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/PaintFont.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/TrueTypeFace.cpp
)
target_include_directories(test_paint_font PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/src/hgrpaint)
target_compile_definitions(test_paint_font PRIVATE
    POM2_TEST_FONT="${CMAKE_SOURCE_DIR}/fonts/DejaVuSans.ttf")
add_test(NAME paint_font COMMAND test_paint_font)
set_tests_properties(paint_font PROPERTIES TIMEOUT 60)

add_executable(test_hgr_sprite_blit
    hgr_sprite_blit_test.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrsprite/HgrSpriteBlit.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrPaintModel.cpp
)
target_include_directories(test_hgr_sprite_blit PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/src/hgrpaint    # HgrSpriteBlit.h includes it unqualified
    ${CMAKE_SOURCE_DIR}/src/hgrsprite)
add_test(NAME hgr_sprite_blit COMMAND test_hgr_sprite_blit)
set_tests_properties(hgr_sprite_blit PROPERTIES TIMEOUT 10)

# The HGR Paint editor's strokes and canvas, headless (ImGui with no
# renderer, no GL): the white pen whitens a lone coloured dot (and only that),
# a floating paste held at the edge of a zoomed view scrolls it.
add_executable(test_hgr_paint_editor
    hgr_paint_editor_test.cpp
    sprite_image_decoder.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrPaintEditor.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrPaintEditor_Dialogs.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrPaintEditor_Layout.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrPaintEditor_Text.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrPaintEditor_Magnifier.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrPaintEditor_Pattern.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrPaintEditor_Font.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrPaintModel.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrConvert.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrImageDecode.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrFont.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/Cam16.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/DhgrNtsc8Palette.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/FontLibrary.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/PaintFont.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/TrueTypeFace.cpp
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp
)
target_include_directories(test_hgr_paint_editor PRIVATE
    ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/hgrpaint ${IMGUI_DIR})
add_test(NAME hgr_paint_editor COMMAND test_hgr_paint_editor)
set_tests_properties(hgr_paint_editor PROPERTIES TIMEOUT 30)

# Drive the real editor's stroke history without opening a GUI or GL context.
add_executable(test_hgr_sprite_undo
    hgr_sprite_undo_test.cpp
    sprite_image_decoder.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrImageDecode.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrsprite/HgrSpriteEditor.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrsprite/HgrSpriteStudio.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrsprite/HgrSpriteSheet.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrsprite/HgrSpriteBlit.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrsprite/HgrSpriteAsmExport.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrPaintModel.cpp
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp
)
target_include_directories(test_hgr_sprite_undo PRIVATE
    ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/hgrpaint ${IMGUI_DIR})
add_test(NAME hgr_sprite_undo COMMAND test_hgr_sprite_undo)
set_tests_properties(hgr_sprite_undo PROPERTIES TIMEOUT 10)

# ─── DHGR 560-dot converter vs real renderDhgr ────────────────────────────
# Pins (1) the converter's internal ColorNTSC DHGR decode byte-identical to
# Apple2Display::renderDhgr (the optimisation target IS the canvas), (2)
# solid-field conversions land the trivial optimum, (3) ICM refinement is
# monotone on the frozen-target cost. Gate for imageToDhgrPage560 and any
# Apple2VideoDecode LUT change.
# ─── Phosphor on text, zero-persistence erase (bug hunt #10) ─────────────
add_executable(test_mono_text_phosphor
    mono_text_phosphor_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_ChatMauve.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Beam.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_LoRes7M.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Burst.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_OeDemod.cpp
    ${CMAKE_SOURCE_DIR}/src/ColourBurst.cpp
    ${CMAKE_SOURCE_DIR}/src/PalColourEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/BurstMonitor.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleWinNtsc.cpp
    ${CMAKE_SOURCE_DIR}/src/LeChatMauveCard.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_mono_text_phosphor PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_mono_text_phosphor PRIVATE ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_mono_text_phosphor PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_mono_text_phosphor PRIVATE winmm)
endif()
add_test(NAME mono_text_phosphor COMMAND test_mono_text_phosphor)

add_executable(test_phosphor_decay_zero
    phosphor_decay_zero_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_ChatMauve.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Beam.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_LoRes7M.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Burst.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_OeDemod.cpp
    ${CMAKE_SOURCE_DIR}/src/ColourBurst.cpp
    ${CMAKE_SOURCE_DIR}/src/PalColourEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/BurstMonitor.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleWinNtsc.cpp
    ${CMAKE_SOURCE_DIR}/src/LeChatMauveCard.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_phosphor_decay_zero PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_phosphor_decay_zero PRIVATE ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_phosphor_decay_zero PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_phosphor_decay_zero PRIVATE winmm)
endif()
add_test(NAME phosphor_decay_zero COMMAND test_phosphor_decay_zero)

add_executable(test_dhgr_convert
    dhgr_convert_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_ChatMauve.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Beam.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_LoRes7M.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Burst.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_OeDemod.cpp
    ${CMAKE_SOURCE_DIR}/src/ColourBurst.cpp
    ${CMAKE_SOURCE_DIR}/src/PalColourEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/BurstMonitor.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleWinNtsc.cpp
    ${CMAKE_SOURCE_DIR}/src/LeChatMauveCard.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/Cam16.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/DhgrNtsc8Palette.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrConvert.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrPaintModel.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_dhgr_convert PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_dhgr_convert PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_dhgr_convert PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_dhgr_convert PRIVATE winmm)
endif()
add_test(NAME dhgr_convert COMMAND test_dhgr_convert)
set_tests_properties(dhgr_convert PROPERTIES TIMEOUT 60)

# ─── Z80 core (Phase 1 of the SoftCard / CP/M plan) ───────────────────────
# The Z80 core is bus-abstracted and fully standalone: these targets link
# ONLY src/Z80.cpp — no Apple II core sources.

# Committed smoke test: hand-checked spot assertions over every opcode
# page (flags incl. undocumented X/Y CP rule, DD/FD index forms, DD CB
# write-back, ED block ops, IM1/IM2/NMI, EI shadow, T-state totals).
# Fast always-on gate for src/Z80.cpp.
add_executable(test_z80_core
    z80_core_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Z80.cpp
)
target_include_directories(test_z80_core PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME z80_core COMMAND test_z80_core)
set_tests_properties(z80_core PROPERTIES TIMEOUT 15)

# Block-I/O repeat flags (INIR/OTIR/INDR/OTDR). zexdoc/zexall run under CP/M
# and never execute an I/O block instruction, so they are blind to the
# interrupted-iteration flag rule (MAME z80.cpp block_io_interrupted_flags).
# Vectors from Tom Harte z80/v1, embedded inline — no download needed.
add_executable(test_z80_block_io_flags
    z80_block_io_flags_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Z80.cpp
)
target_include_directories(test_z80_block_io_flags PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME z80_block_io_flags COMMAND test_z80_block_io_flags)
set_tests_properties(z80_block_io_flags PROPERTIES TIMEOUT 10)

# SCF / CCF and the Q register: vectors and CRCs of raxoft/z80test (a real
# 48K Spectrum), walked natively — no download.
add_executable(test_z80_q_flags
    z80_q_flags_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Z80.cpp
)
target_include_directories(test_z80_q_flags PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME z80_q_flags COMMAND test_z80_q_flags)
set_tests_properties(z80_q_flags PROPERTIES TIMEOUT 15)

# Frank Cringle's zexdoc/zexall exercisers — the exhaustive flag oracle
# (CRCs captured on real Zilog silicon; zexall covers the undocumented
# X/Y flags, but not MEMPTR itself: WZ is always $0112 in its harness, so
# BIT n,(HL) only has to leave X/Y at 0 — WZ is pinned by the SingleStepTests
# sweep, DEV.md § Z80 core). Binaries are freely redistributable (GPL,
# shipped with anotherlin/z80emu); downloaded once at configure time,
# SHA-256 pinned, same pattern as the Klaus 6502 tests. Each run retires
# ~46 G T-states → a couple of minutes per exerciser.
set(ZEXDOC_BIN "${CMAKE_CURRENT_BINARY_DIR}/zexdoc.com")
set(ZEXALL_BIN "${CMAKE_CURRENT_BINARY_DIR}/zexall.com")
set(ZEXDOC_URL "https://raw.githubusercontent.com/anotherlin/z80emu/master/testfiles/zexdoc.com")
set(ZEXALL_URL "https://raw.githubusercontent.com/anotherlin/z80emu/master/testfiles/zexall.com")
set(ZEXDOC_SHA256 "34923a7ed82285d3038b2d54bd64899e12173eebb61f9d07b4fc72e78af2ae8f")
set(ZEXALL_SHA256 "6e2da55147a04f28d303d5da6a1e6b771557ac244653590a0f24a2d39c8537e8")

foreach(zex IN ITEMS ZEXDOC ZEXALL)
    if(NOT EXISTS "${${zex}_BIN}")
        message(STATUS "Downloading ${zex} exerciser (~8.5 KB)...")
        pom2_download_pinned("${${zex}_URL}" "${${zex}_BIN}"
                             "${${zex}_SHA256}" "${zex}" ZEX_DL_STATUS)
        list(GET ZEX_DL_STATUS 0 ZEX_DL_CODE)
        if(NOT ZEX_DL_CODE EQUAL 0)
            list(GET ZEX_DL_STATUS 1 ZEX_DL_MSG)
            message(WARNING "${zex} download failed: ${ZEX_DL_MSG} — the "
                            "matching ctest will not be registered until the "
                            "file is available at ${${zex}_BIN}")
            file(REMOVE "${${zex}_BIN}")
        endif()
    endif()
endforeach()

add_executable(test_z80_zex
    z80_zex_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Z80.cpp
)
target_include_directories(test_z80_zex PRIVATE ${CMAKE_SOURCE_DIR}/src)

if(EXISTS "${ZEXDOC_BIN}")
    add_test(NAME z80_zexdoc COMMAND test_z80_zex "${ZEXDOC_BIN}")
    set_tests_properties(z80_zexdoc PROPERTIES TIMEOUT 1800 LABELS "slow")
endif()
if(EXISTS "${ZEXALL_BIN}")
    add_test(NAME z80_zexall COMMAND test_z80_zex "${ZEXALL_BIN}")
    set_tests_properties(z80_zexall PROPERTIES TIMEOUT 1800 LABELS "slow")
endif()

# ─── Microsoft SoftCard Z80 (CP/M Phase 2) ────────────────────────────────
# Pins the MAME a2softcard.cpp port: dma_r/dma_w window math, the
# write_cnxx bus-ownership toggle (grant resets the Z80 only on the first
# grant after reset; later grants resume — WAIT semantics), Z80 execution
# out of translated Apple RAM, snapshot round-trip, and the
# EmulationController runCpuSlice DMA arbitration (6502 → Z80 → 6502
# inside one tickFrame). Gate for SoftCardZ80.cpp + SlotPeripheral's DMA
# hook.
add_executable(test_softcard_toggle
    softcard_toggle_test.cpp
    ${CMAKE_SOURCE_DIR}/src/SoftCardZ80.cpp
    ${CMAKE_SOURCE_DIR}/src/Z80.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController_Socket.cpp
    ${CMAKE_SOURCE_DIR}/src/ZipChip.cpp
    ${CMAKE_SOURCE_DIR}/src/FastChip.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController_Storage.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController_Clock.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController_TimeTravel.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController_Input.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController_Reset.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
    ${CMAKE_SOURCE_DIR}/src/BlockWriteBackExecutor.cpp
    ${CMAKE_SOURCE_DIR}/src/IIcExternalSmartPort.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortBusDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Debugger.cpp
    ${CMAKE_SOURCE_DIR}/src/OsCallTrace.cpp
    ${CMAKE_SOURCE_DIR}/src/OsCallTrace_Guest.cpp
    ${CMAKE_SOURCE_DIR}/src/RewindBuffer.cpp
    ${CMAKE_SOURCE_DIR}/src/MachineSnapshot.cpp
    ${CMAKE_SOURCE_DIR}/src/FloppySoundDevice.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_softcard_toggle PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${IMGUI_DIR})     # miniaudio.h location for FloppySoundDevice
if(UNIX AND NOT APPLE)
    target_link_libraries(test_softcard_toggle PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_softcard_toggle PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_softcard_toggle PRIVATE winmm)
endif()
add_test(NAME softcard_toggle COMMAND test_softcard_toggle)
set_tests_properties(softcard_toggle PROPERTIES TIMEOUT 15)

# ─── Microsoft CP/M 2.2 boot (SoftCard Phase 3 acceptance) ────────────────
# Full-stack headless boot: II+ ROM + Disk II (CP/M boot disk) + SoftCard
# Z80, $C600 → banner → A> prompt on the text page. Skips silently unless
# roms/apple2p.rom + roms/disk2.rom + disks_5.4/cpm22.dsk are present
# (media is user-provided, ROM-test pattern).
add_executable(test_softcard_cpm_boot
    softcard_cpm_boot_test.cpp
    ${CMAKE_SOURCE_DIR}/src/SoftCardZ80.cpp
    ${CMAKE_SOURCE_DIR}/src/Z80.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/FloppySoundDevice.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_softcard_cpm_boot PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${IMGUI_DIR})     # miniaudio.h location for FloppySoundDevice
if(UNIX AND NOT APPLE)
    target_link_libraries(test_softcard_cpm_boot PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_softcard_cpm_boot PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_softcard_cpm_boot PRIVATE winmm)
endif()
add_test(NAME softcard_cpm_boot COMMAND test_softcard_cpm_boot)
set_tests_properties(softcard_cpm_boot PROPERTIES TIMEOUT 120)
# //e + 80-col console variant (60K CP/M v2.23) — same binary, IIe mode.
add_test(NAME softcard_cpm_boot_iie COMMAND test_softcard_cpm_boot "" iie)
set_tests_properties(softcard_cpm_boot_iie PROPERTIES TIMEOUT 120)

# ─── CP/M file system on a 140 KB image (pom2_cpm's library) ─────────────
# Blank synthesised disk + the two tracked SoftCard masters, in memory only.
add_executable(test_cpm_disk_fs
    cpm_disk_fs_test.cpp
    ${CMAKE_SOURCE_DIR}/src/CpmDiskFs.cpp
)
target_include_directories(test_cpm_disk_fs PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME cpm_disk_fs COMMAND test_cpm_disk_fs
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(cpm_disk_fs PROPERTIES TIMEOUT 15)

# ─── Disks from a .gz, a .zip, a .7z or a URL (MediaSource.h) ──────────────
add_executable(test_media_source
    media_source_test.cpp
    ${CMAKE_SOURCE_DIR}/src/MediaRequest.cpp
    ${CMAKE_SOURCE_DIR}/src/MediaSource.cpp
    ${CMAKE_SOURCE_DIR}/src/ExchangeMedia.cpp ${CMAKE_SOURCE_DIR}/src/A2rFlux.cpp ${CMAKE_SOURCE_DIR}/src/TrackstarImage.cpp
    ${CMAKE_SOURCE_DIR}/src/NuFxArchive.cpp
    ${CMAKE_SOURCE_DIR}/src/Squeeze.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskCopy42.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSDiskFs.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskBuilder.cpp
    ${CMAKE_SOURCE_DIR}/src/ZipMember.cpp
    ${CMAKE_SOURCE_DIR}/src/SevenZipArchive.cpp
    ${CMAKE_SOURCE_DIR}/src/ChildProcess.cpp
    ${CMAKE_SOURCE_DIR}/src/ResourcePaths.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_media_source PRIVATE ${CMAKE_SOURCE_DIR}/src ${IMGUI_DIR})
target_link_libraries(test_media_source PRIVATE pom2_lzma)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_media_source PRIVATE ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_media_source PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_media_source PRIVATE winmm ws2_32)
endif()
add_test(NAME media_source COMMAND test_media_source
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(media_source PROPERTIES TIMEOUT 90)

# ─── The .7z reader (SevenZipArchive.h, the LZMA SDK) ─────────────────────
add_executable(test_seven_zip_archive
    seven_zip_archive_test.cpp
    ${CMAKE_SOURCE_DIR}/src/SevenZipArchive.cpp
)
target_include_directories(test_seven_zip_archive PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(test_seven_zip_archive PRIVATE pom2_lzma)
add_test(NAME seven_zip_archive COMMAND test_seven_zip_archive
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(seven_zip_archive PROPERTIES TIMEOUT 60)

# ─── Integer BASIC listing (the ][ Original's BASIC) ──────────────────────
# Synthetic programs built from token values read off real Integer BASIC
# files, plus those files themselves when the tracked disk is present.
add_executable(test_integer_basic_listing
    integer_basic_listing_test.cpp
    ${CMAKE_SOURCE_DIR}/src/IntegerBasicListing.cpp
    ${CMAKE_SOURCE_DIR}/src/Dos33DiskFs.cpp
)
target_include_directories(test_integer_basic_listing PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME integer_basic_listing COMMAND test_integer_basic_listing
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(integer_basic_listing PROPERTIES TIMEOUT 15)

# ─── Host file exchange convention (HostFileTag.h) ────────────────────────
# One spelling of an Apple file type for the ProDOS host folder, pom2_dos33
# and anything else handing a file to the host.
add_executable(test_host_file_tag
    host_file_tag_test.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
)
target_include_directories(test_host_file_tag PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME host_file_tag COMMAND test_host_file_tag)
set_tests_properties(host_file_tag PROPERTIES TIMEOUT 15)

# ─── LLE/HLE catalog vs the slot-card picker (CARDS-001) ──────────────────
# Every card the picker offers has a level; each group is one contiguous run.
add_executable(test_abstraction_catalog
    abstraction_catalog_test.cpp
    ${CMAKE_SOURCE_DIR}/src/AbstractionCatalog.cpp
)
target_include_directories(test_abstraction_catalog PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_definitions(test_abstraction_catalog PRIVATE POM2_SOURCE_ROOT="${CMAKE_SOURCE_DIR}")
add_test(NAME abstraction_catalog COMMAND test_abstraction_catalog)
set_tests_properties(abstraction_catalog PROPERTIES TIMEOUT 15)

# ─── DOS 3.3 file system + Applesoft listing (pom2_dos33's library) ────────
# A blank volume built in memory; the System Master too when present.
add_executable(test_dos33_disk_fs
    dos33_disk_fs_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Dos33DiskFs.cpp
    ${CMAKE_SOURCE_DIR}/src/ApplesoftListing.cpp
    ${CMAKE_SOURCE_DIR}/src/IntegerBasicListing.cpp
)
target_include_directories(test_dos33_disk_fs PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME dos33_disk_fs COMMAND test_dos33_disk_fs
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(dos33_disk_fs PROPERTIES TIMEOUT 15)

# ─── CP/M + SSC through the BIOS IOBYTE (BTERM) ───────────────────────────
# SoftCard CP/M 2.2 + Super Serial in slot 2 + tests/data/BTERM.COM, a
# terminal that polls the serial line by pointing the IOBYTE's CON: field
# at it around each CONST/CONIN. Pins the BIOS's IOBYTE routing.
add_executable(test_softcard_ssc_bterm
    softcard_ssc_bterm_test.cpp
    ${CMAKE_SOURCE_DIR}/src/CpmDiskFs.cpp
    ${CMAKE_SOURCE_DIR}/src/SoftCardZ80.cpp
    ${CMAKE_SOURCE_DIR}/src/Z80.cpp
    ${CMAKE_SOURCE_DIR}/src/SuperSerialCard.cpp
    ${CMAKE_SOURCE_DIR}/src/SuperSerialCard_Lines.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/FloppySoundDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_softcard_ssc_bterm PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${IMGUI_DIR})
if(UNIX AND NOT APPLE)
    target_link_libraries(test_softcard_ssc_bterm PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_softcard_ssc_bterm PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_softcard_ssc_bterm PRIVATE winmm ws2_32)
endif()
add_test(NAME softcard_ssc_bterm COMMAND test_softcard_ssc_bterm
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(softcard_ssc_bterm PROPERTIES TIMEOUT 120)


# ─── ALS CP/M Card: CP/M Plus boot + BTERM through the BIOS IOBYTE ─────────
add_executable(test_als_cpm_card
    als_cpm_card_test.cpp
    ${CMAKE_SOURCE_DIR}/src/AlsCpmCard.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHardDiskCard.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
    ${CMAKE_SOURCE_DIR}/src/CpmDiskFs.cpp
    ${CMAKE_SOURCE_DIR}/src/SoftCardZ80.cpp
    ${CMAKE_SOURCE_DIR}/src/Z80.cpp
    ${CMAKE_SOURCE_DIR}/src/SuperSerialCard.cpp
    ${CMAKE_SOURCE_DIR}/src/SuperSerialCard_Lines.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/FloppySoundDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_als_cpm_card PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${IMGUI_DIR})
if(UNIX AND NOT APPLE)
    target_link_libraries(test_als_cpm_card PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_als_cpm_card PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_als_cpm_card PRIVATE winmm ws2_32)
endif()
add_test(NAME als_cpm_card COMMAND test_als_cpm_card
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(als_cpm_card PROPERTIES TIMEOUT 120)

# ─── Microsoft SoftCard II: Am2950 latches, boot mode, CP/M 2.28B boot ────
add_executable(test_softcard2_card
    softcard2_card_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Ccs7710Card.cpp
    ${CMAKE_SOURCE_DIR}/src/OsCallTrace.cpp
    ${CMAKE_SOURCE_DIR}/src/OsCallTrace_Guest.cpp
    ${CMAKE_SOURCE_DIR}/src/SuperSerialCard.cpp
    ${CMAKE_SOURCE_DIR}/src/SuperSerialCard_Lines.cpp
    ${CMAKE_SOURCE_DIR}/src/SoftCardIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/SoftCard2Protocol.cpp
    ${CMAKE_SOURCE_DIR}/src/VidexVideotermCard.cpp
    ${CMAKE_SOURCE_DIR}/src/Hd6845Crtc.cpp
    ${CMAKE_SOURCE_DIR}/src/Z80.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/FloppySoundDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_softcard2_card PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${IMGUI_DIR})
if(UNIX AND NOT APPLE)
    target_link_libraries(test_softcard2_card PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_softcard2_card PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_softcard2_card PRIVATE winmm ws2_32)
endif()
add_test(NAME softcard2_card COMMAND test_softcard2_card
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(softcard2_card PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77)

# ─── a2audit (zellyn): LC, aux memory, soft switches on ][+ / //e / //e enh ─
add_executable(test_a2audit
    a2audit_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/FloppySoundDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_a2audit PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${IMGUI_DIR})
if(UNIX AND NOT APPLE)
    target_link_libraries(test_a2audit PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_a2audit PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_a2audit PRIVATE winmm ws2_32)
endif()
add_test(NAME a2audit COMMAND test_a2audit
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(a2audit PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77)

# ─── mb-audit (tomcw): Mockingboard / Sound II / Phasor / two cards ──────────
add_executable(test_mb_audit
    mb_audit_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Mockingboard.cpp
    ${CMAKE_SOURCE_DIR}/src/PhasorCard.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Formant.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Native.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263PhonemeData.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/FloppySoundDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_mb_audit PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${IMGUI_DIR})
if(UNIX AND NOT APPLE)
    target_link_libraries(test_mb_audit PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_mb_audit PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_mb_audit PRIVATE winmm ws2_32)
endif()
add_test(NAME mb_audit COMMAND test_mb_audit
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(mb_audit PROPERTIES TIMEOUT 600 SKIP_RETURN_CODE 77)

# ─── PCPI Applicard: latches, ROM overlay, NMI, PCPI CP/M 2.2 boot ─────────────
add_executable(test_applicard_card
    applicard_card_test.cpp
    ${CMAKE_SOURCE_DIR}/src/ApplicardCard.cpp
    ${CMAKE_SOURCE_DIR}/src/Z80.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/FloppySoundDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_applicard_card PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${IMGUI_DIR})
if(UNIX AND NOT APPLE)
    target_link_libraries(test_applicard_card PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_applicard_card PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_applicard_card PRIVATE winmm ws2_32)
endif()
add_test(NAME applicard_card COMMAND test_applicard_card
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(applicard_card PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77)

# ─── OS-call trace: ProDOS MLI (6502) + CP/M BDOS (card Z80) ─────────────────
# Stub MLI / BDOS answer like the real ones; pins the decoded lines, the
# no-return cases, and that the trace is off the CPU and the Z80s when off.
add_executable(test_os_call_trace
    os_call_trace_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Debugger.cpp
    ${CMAKE_SOURCE_DIR}/src/OsCallTrace.cpp
    ${CMAKE_SOURCE_DIR}/src/OsCallTrace_Guest.cpp
    ${CMAKE_SOURCE_DIR}/src/ApplicardCard.cpp
    ${CMAKE_SOURCE_DIR}/src/Z80.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/FloppySoundDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_os_call_trace PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${IMGUI_DIR})
if(UNIX AND NOT APPLE)
    target_link_libraries(test_os_call_trace PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_os_call_trace PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_os_call_trace PRIVATE winmm ws2_32)
endif()
add_test(NAME os_call_trace COMMAND test_os_call_trace
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(os_call_trace PROPERTIES TIMEOUT 30)

# ─── Premium SoftCard //e: aux-slot Z80, $C07E, CP/M 2.25 boot ──────────────
add_executable(test_premium_softcard
    premium_softcard_test.cpp
    ${CMAKE_SOURCE_DIR}/src/PremiumSoftCard.cpp
    ${CMAKE_SOURCE_DIR}/src/MachineSnapshot.cpp
    ${CMAKE_SOURCE_DIR}/src/Z80.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/FloppySoundDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_premium_softcard PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${IMGUI_DIR})
if(UNIX AND NOT APPLE)
    target_link_libraries(test_premium_softcard PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_premium_softcard PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_premium_softcard PRIVATE winmm ws2_32)
endif()
add_test(NAME premium_softcard COMMAND test_premium_softcard
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(premium_softcard PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77)

# ─── Saturn 128K: INH over $D000-$FFFF, LC switches, eight blocks ─────────
add_executable(test_saturn_card
    saturn_card_test.cpp
    ${CMAKE_SOURCE_DIR}/src/SaturnCard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/FloppySoundDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_saturn_card PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${IMGUI_DIR})
if(UNIX AND NOT APPLE)
    target_link_libraries(test_saturn_card PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_saturn_card PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_saturn_card PRIVATE winmm ws2_32)
endif()
add_test(NAME saturn_card COMMAND test_saturn_card
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(saturn_card PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77)

# ─── E-Z Color Graphics Interface (TMS9918A, POM1's VDP) ───────────────────
add_executable(test_ezcolor_card
    ezcolor_card_test.cpp
    ${CMAKE_SOURCE_DIR}/src/EzColorCard.cpp
    ${CMAKE_SOURCE_DIR}/src/TMS9918.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_ezcolor_card PRIVATE ${CMAKE_SOURCE_DIR}/src ${IMGUI_DIR})
if(UNIX AND NOT APPLE)
    target_link_libraries(test_ezcolor_card PRIVATE ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_ezcolor_card PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_ezcolor_card PRIVATE winmm ws2_32)
endif()
add_test(NAME ezcolor_card COMMAND test_ezcolor_card WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(ezcolor_card PROPERTIES TIMEOUT 30)

# ─── DAN ][ Controller: the 8255 protocol, ProDOS on EPROM and POM2's page ─
add_executable(test_dan2_card
    dan2_card_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Dan2Card.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHardDiskCard.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_dan2_card PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${IMGUI_DIR})
if(UNIX AND NOT APPLE)
    target_link_libraries(test_dan2_card PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_dan2_card PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_dan2_card PRIVATE winmm ws2_32)
endif()
add_test(NAME dan2_card COMMAND test_dan2_card
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(dan2_card PROPERTIES TIMEOUT 60 SKIP_RETURN_CODE 77)

# ─── CCS 7710 (6850 serial) + the SoftCard II mailbox decoder ─────────────
add_executable(test_ccs7710_card
    ccs7710_card_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Ccs7710Card.cpp
    ${CMAKE_SOURCE_DIR}/src/SoftCard2Protocol.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/FloppySoundDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_ccs7710_card PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${IMGUI_DIR})
if(UNIX AND NOT APPLE)
    target_link_libraries(test_ccs7710_card PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_ccs7710_card PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_ccs7710_card PRIVATE winmm ws2_32)
endif()
add_test(NAME ccs7710_card COMMAND test_ccs7710_card
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(ccs7710_card PROPERTIES TIMEOUT 30)

# ─── Videx UltraTerm: bus map, picture, real firmware PR#3 ─────────────────
add_executable(test_videx_ultraterm
    videx_ultraterm_test.cpp
    ${CMAKE_SOURCE_DIR}/src/VidexUltratermCard.cpp
    ${CMAKE_SOURCE_DIR}/src/Hd6845Crtc.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_videx_ultraterm PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${IMGUI_DIR})
if(UNIX AND NOT APPLE)
    target_link_libraries(test_videx_ultraterm PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_videx_ultraterm PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_videx_ultraterm PRIVATE winmm ws2_32)
endif()
add_test(NAME videx_ultraterm COMMAND test_videx_ultraterm
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(videx_ultraterm PROPERTIES TIMEOUT 60 SKIP_RETURN_CODE 77)

# ─── ALS CP/M Card boot probe (manual, EXCLUDE_FROM_ALL) ──────────────────
# Boots an ALS disk against a logging stub card: how the card's register map
# is read off the software. Needs untracked media; asserts nothing.
add_executable(als_boot_probe EXCLUDE_FROM_ALL
    als_boot_probe.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/FloppySoundDevice.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(als_boot_probe PRIVATE ${CMAKE_SOURCE_DIR}/src ${IMGUI_DIR})
if(UNIX AND NOT APPLE)
    target_link_libraries(als_boot_probe PRIVATE ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(als_boot_probe PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(als_boot_probe PRIVATE winmm)
endif()


# ─── Premium SoftCard //e boot probe (manual, EXCLUDE_FROM_ALL) ─────────
# Boots a Premium SoftCard disk on a //e and logs the 6502's $C0xx-$CFFF
# accesses: how the aux-slot card's registers are read off the software.
add_executable(premium_softcard_probe EXCLUDE_FROM_ALL
    premium_softcard_probe.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/FloppySoundDevice.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(premium_softcard_probe PRIVATE ${CMAKE_SOURCE_DIR}/src ${IMGUI_DIR})
if(UNIX AND NOT APPLE)
    target_link_libraries(premium_softcard_probe PRIVATE ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(premium_softcard_probe PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(premium_softcard_probe PRIVATE winmm)
endif()

# ─── IWM + //c+ MIG snapshot round-trip ───────────────────────────────────
# Pins the emuCycles stamps and MIG RAM that used to fall out of the
# snapshot, freezing the IWM after a rewind on //c-class profiles.
add_executable(test_iwm_mig_snapshot
    iwm_mig_snapshot_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/FloppySoundDevice.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_iwm_mig_snapshot PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_iwm_mig_snapshot PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_iwm_mig_snapshot PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_iwm_mig_snapshot PRIVATE winmm)
endif()
add_test(NAME iwm_mig_snapshot COMMAND test_iwm_mig_snapshot)
set_tests_properties(iwm_mig_snapshot PROPERTIES TIMEOUT 10)


# ─── PostScript delegation (LaserWriter palier 2) ─────────────────────────
# The LaserWriter's PostScript mode runs an external interpreter rather than
# parsing (PostScriptRender.h says why). Most of that path is testable with
# no interpreter installed — the PGM interchange, the job sniffer, the
# spooler's threading contract and the adopt seam — and this pins those; the
# interpreter branch runs for real only where one is present.
add_executable(test_postscript_render
    postscript_render_test.cpp
    ${CMAKE_SOURCE_DIR}/src/PostScriptRender.cpp
    ${CMAKE_SOURCE_DIR}/src/ChildProcess.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_CustomChars.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_EscP.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_Paper.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_LineBuffer.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_Panel.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_CItoh.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_Diablo.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrFont.cpp
)
target_include_directories(test_postscript_render PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_postscript_render PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_postscript_render PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_postscript_render PRIVATE winmm)
endif()
add_test(NAME postscript_render COMMAND test_postscript_render)
set_tests_properties(postscript_render PROPERTIES TIMEOUT 60)

# ─── Uthernet I / CS8900A smoke test ──────────────────────────────────────
# Pins the CS8900A chip model against MAME `machine/cs8900a.cpp` and the
# card against `bus/a2bus/uthernet.cpp`: power-on register defaults
# (ProductID, INITD in Self Status), PacketPage pointer semantics (0x3000
# always set, auto-increment by one), register self-address enforcement,
# reserved ranges reading 0x0300, the four-step TX handshake (a skipped
# step must emit nothing), TxLength bounds, the RX path in the datasheet's
# H/L order, the MAC address filter, and a snapshot round-trip.
# Host side is a LoopbackNetworkBackend — no real network is touched.
add_executable(test_uthernet_cs8900
    uthernet_cs8900_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/UthernetCard.cpp
    ${CMAKE_SOURCE_DIR}/src/Cs8900aDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/SlotBus.cpp
)
target_include_directories(test_uthernet_cs8900 PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_uthernet_cs8900 PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(WIN32)
    # ws2_32: the networking TUs in this target are host-socket
    # code on Windows too since 2026-08-01 (src/SocketCompat.h).
    target_link_libraries(test_uthernet_cs8900 PRIVATE ws2_32)
endif()
add_test(NAME uthernet_cs8900_smoke COMMAND test_uthernet_cs8900)
set_tests_properties(uthernet_cs8900_smoke PROPERTIES TIMEOUT 10)


# ─── Uthernet II / W5100 smoke test ───────────────────────────────────────
# Pins the W5100 hardware-TCP model against AppleWin `source/Uthernet2.cpp`
# (MAME has no W5100 device) + the WIZnet datasheet: the four-register
# indirect window and its aliasing/auto-increment/wrap rules, power-on
# register values, MR RST preserving the data address, the RMSR/TMSR
# buffer carve, a REAL TCP session against a loopback listener the test
# opens itself (OPEN → CONNECT → SEND → RECV → CLOSE, deliberately with no
# NetworkBackend, proving TCP needs none), MACRAW framing over a loopback
# backend, and a snapshot round-trip where a live socket must come back
# CLOSED rather than pretending to still be connected.
add_executable(test_uthernet2_w5100
    uthernet2_w5100_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/UthernetIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/W5100Device.cpp
    ${CMAKE_SOURCE_DIR}/src/W5100HostSockets.cpp
    ${CMAKE_SOURCE_DIR}/src/W5100NameResolver.cpp
    ${CMAKE_SOURCE_DIR}/src/SlotBus.cpp
)
target_include_directories(test_uthernet2_w5100 PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_uthernet2_w5100 PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(WIN32)
    # ws2_32: the networking TUs in this target are host-socket
    # code on Windows too since 2026-08-01 (src/SocketCompat.h).
    target_link_libraries(test_uthernet2_w5100 PRIVATE ws2_32)
endif()
add_test(NAME uthernet2_w5100_smoke COMMAND test_uthernet2_w5100)
set_tests_properties(uthernet2_w5100_smoke PROPERTIES TIMEOUT 90)


# ─── //c Disk II vs on-board IWM conflict ─────────────────────────────────
# POM2 mirrors $C0E0-$C0EF into the on-board IWM on //c-class profiles with
# an alt firmware bank. MAME wires its IWM as *the* slot-6 controller;
# POM2 keeps the DiskIICard authoritative for 5.25", so on a plain //c the
# mirror was a second controller on the same soft switches — its
# phase/motor handling fought the DiskIICard's over one drive, drifting the
# head and dropping DOS 3.3 RWTS into endless seek/retry storms. Print Shop
# on a //c could then neither save its setup nor load its print overlay, so
# printing to the ImageWriter silently produced nothing while the serial
# path itself was byte-exact. Gated on isPlus_; this pins both directions.
add_executable(test_iic_diskii_no_iwm_conflict
    iic_diskii_no_iwm_conflict_test.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryProfile_IIcClass.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
)
target_include_directories(test_iic_diskii_no_iwm_conflict PRIVATE
    ${CMAKE_SOURCE_DIR}/src ${POM2_GENERATED_DIR})
if(UNIX AND NOT APPLE)
    target_link_libraries(test_iic_diskii_no_iwm_conflict PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
add_test(NAME iic_diskii_no_iwm_conflict COMMAND test_iic_diskii_no_iwm_conflict)
set_tests_properties(iic_diskii_no_iwm_conflict PROPERTIES TIMEOUT 10)


# ─── //c printer port → ImageWriter ──────────────────────────────────────
# The //c has no physical slots, so the built-in SSC printer port (slot 1,
# tap armed by default) is the ONLY route to the host ImageWriter. Its
# built-in firmware — not the card's synthetic PR#n ROM — gates every
# character on the 6551 status register and spins until DCD reads active.
# Reporting DCD/DSR inactive with no telnet client is right for the modem
# port (MAME mos6551.cpp:37-39, AppleWin SerialComms.cpp:864) but wrong at
# an armed printer tap: PR#1 wedged the guest and no byte reached the spool
# on all three //c profiles. ssc_acia_smoke missed it because it exercises
# the tap against the card's synthetic ROM, which only checks TDRE.
# Pins the status contract, the firmware's wait-loop shape, and a real
# DOS 3.3 boot + PR#1 + PRINT reaching the spool (ROM/disk gated → SKIPs).
add_executable(test_iic_printer_port
    iic_printer_port_test.cpp
    ${CMAKE_SOURCE_DIR}/src/SuperSerialCard.cpp
    ${CMAKE_SOURCE_DIR}/src/SuperSerialCard_Lines.cpp
    ${CMAKE_SOURCE_DIR}/src/SuperSerialTcpTransport.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_iic_printer_port PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_iic_printer_port PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_iic_printer_port PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    # ws2_32: SuperSerialCard is host-socket code on Windows too.
    target_link_libraries(test_iic_printer_port PRIVATE winmm ws2_32)
endif()
add_test(NAME iic_printer_port COMMAND test_iic_printer_port)
# 240, not 60. 6.9 s native, 56 s under ASan+UBSan — 7 % of headroom, which
# any parallel `ctest -j` erases, and it duly timed out in a sanitizer sweep
# while passing when run alone. Same reasoning as disk_writeflux_framing: the
# budget is there to catch a HANG, and 240 s still does that with two orders
# of magnitude over the native cost.
set_tests_properties(iic_printer_port PROPERTIES TIMEOUT 240)

# ── //c+ cold-boot probe (diagnostic, not a CTest target) ───────────────
# Full on-board stack: IWM + SmartPortHub + 2x Sony 3.5" + slot-6 Disk II.
# See iicplus_boot_probe.cpp header for the SENSE bug it was written for.
add_executable(iicplus_boot_probe EXCLUDE_FROM_ALL
    iicplus_boot_probe.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(iicplus_boot_probe PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(iicplus_boot_probe PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(iicplus_boot_probe PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(iicplus_boot_probe PRIVATE winmm)
endif()

# ── //c+ boot + 5.25" write round-trip (pins the 2026-07 SENSE + routing fixes)
add_executable(test_iic_plus_boot_write
    iic_plus_boot_write_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_iic_plus_boot_write PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_iic_plus_boot_write PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_iic_plus_boot_write PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_iic_plus_boot_write PRIVATE winmm)
endif()
add_test(NAME iic_plus_boot_write
         COMMAND test_iic_plus_boot_write
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(iic_plus_boot_write PROPERTIES LABELS "slow" TIMEOUT 300)

# ─── Per-card snapshot/rewind serialization (2026-07-29 hunt) ────────────
add_executable(test_card_snapshot_state
    card_snapshot_state_test.cpp
    ${CMAKE_SOURCE_DIR}/src/CffaCard.cpp
    ${CMAKE_SOURCE_DIR}/src/AtaBlockDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/ClockCard.cpp
    ${CMAKE_SOURCE_DIR}/src/EchoPlusTMS5220Card.cpp
    ${CMAKE_SOURCE_DIR}/src/EchoPlusTMS5220Snapshot.cpp
    ${CMAKE_SOURCE_DIR}/src/Tms5220.cpp
    ${CMAKE_SOURCE_DIR}/src/NoSlotClock.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHardDiskCard.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortCard.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHdvUnit.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPort35Unit.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortUnit.cpp
    ${CMAKE_SOURCE_DIR}/src/SuperSerialCard.cpp
    ${CMAKE_SOURCE_DIR}/src/SuperSerialCard_Lines.cpp
    ${CMAKE_SOURCE_DIR}/src/SuperSerialTcpTransport.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
    ${CMAKE_SOURCE_DIR}/src/SlotBus.cpp
    ${CMAKE_SOURCE_DIR}/src/ResourcePaths.cpp
)
target_include_directories(test_card_snapshot_state PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(test_card_snapshot_state PRIVATE pom2_core_test)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_card_snapshot_state PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(WIN32)
    # ws2_32: the networking TUs in this target are host-socket
    # code on Windows too since 2026-08-01 (src/SocketCompat.h).
    target_link_libraries(test_card_snapshot_state PRIVATE ws2_32)
endif()
add_test(NAME card_snapshot_state COMMAND test_card_snapshot_state
    WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
set_tests_properties(card_snapshot_state PROPERTIES TIMEOUT 20)

# DIGIDREAM 1 audio A/B probe — diagnostic only (needs the demo disk +
# roms/), so it is built but NOT registered with ctest. Three variants can
# exist so the audio-thread replay path can be compared build-to-build; the
# extra two only appear when their source has been dropped in
# ${CMAKE_BINARY_DIR}/dd1_ab/ (e.g. `git show HEAD:src/Mockingboard.cpp`).
set(POM2_DD1_AB_COMMON
    dd1_audio_ab.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_ChatMauve.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Beam.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_LoRes7M.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Burst.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_OeDemod.cpp
    ${CMAKE_SOURCE_DIR}/src/ColourBurst.cpp
    ${CMAKE_SOURCE_DIR}/src/PalColourEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/BurstMonitor.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleWinNtsc.cpp
    ${CMAKE_SOURCE_DIR}/src/LeChatMauveCard.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Formant.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Native.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263PhonemeData.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/FloppySoundDevice.cpp
    ${POM2_TEST_CORE_SOURCES}
)
function(pom2_add_dd1_probe name mbsrc)
    add_executable(${name} EXCLUDE_FROM_ALL ${POM2_DD1_AB_COMMON} ${mbsrc})
    target_include_directories(${name} PRIVATE ${CMAKE_SOURCE_DIR}/src)
    if(UNIX AND NOT APPLE)
        target_link_libraries(${name} PRIVATE ${CMAKE_DL_LIBS} Threads::Threads m)
    endif()
    if(APPLE)
        target_link_libraries(${name} PRIVATE
            "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
    endif()
    if(WIN32)
        target_link_libraries(${name} PRIVATE winmm)
    endif()
endfunction()
pom2_add_dd1_probe(dd1_audio_ab ${CMAKE_SOURCE_DIR}/src/Mockingboard.cpp)
foreach(v old instr)
    if(EXISTS ${CMAKE_BINARY_DIR}/dd1_ab/Mockingboard_${v}.cpp)
        pom2_add_dd1_probe(dd1_audio_${v} ${CMAKE_BINARY_DIR}/dd1_ab/Mockingboard_${v}.cpp)
    endif()
endforeach()

# ═══════════════════════════════════════════════════════════════════════
# Regression pins added 2026-08-02 (bug-hunt sweep).
# ═══════════════════════════════════════════════════════════════════════

# ─── VBL frame phase across a RUNTIME video-standard switch ───────────────
# Pins that `advanceCycles`'s incremental frame base re-aligns when
# setVideoStandard() flips NTSC<->PAL on an ALREADY-RUNNING machine (the
# //c PAL profile switch). The existing pal_timing / vbl_smoke /
# vbl_edge_phase tests only ever switch on a fresh Memory (cycleCounter 0).
add_executable(test_vbl_standard_switch
    vbl_standard_switch_test.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_vbl_standard_switch PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_vbl_standard_switch PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_vbl_standard_switch PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_vbl_standard_switch PRIVATE winmm)
endif()

add_test(NAME vbl_standard_switch COMMAND test_vbl_standard_switch
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(vbl_standard_switch PROPERTIES TIMEOUT 20)

# ─── $C058-$C05F with IOUDIS at its reset default ─────────────────────────
# On //c-class those are annunciators, NOT the VBL interrupt (MAME
# apple2e.cpp:1808-1876). Pins that a plain LDA $C05B neither arms the mask
# nor asserts IRQ_SRC_VBL there, that LDA $C05A cannot ACK an interrupt
# armed through the real IOU decode, and that the IIe overlay vbl_smoke
# relies on is unchanged.
add_executable(test_vbl_ioudis_annunciator
    vbl_ioudis_annunciator_test.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_vbl_ioudis_annunciator PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_vbl_ioudis_annunciator PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_vbl_ioudis_annunciator PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_vbl_ioudis_annunciator PRIVATE winmm)
endif()

add_test(NAME vbl_ioudis_annunciator COMMAND test_vbl_ioudis_annunciator
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(vbl_ioudis_annunciator PROPERTIES TIMEOUT 10)

# ft_loader_sync: French Touch's cycle-exact sync (DIX loader.a .SyncDetect,
# transcribed) on a //e PAL and a //c PAL — the //e's $C019 VBLBAR edge and
# the //c's VBLINT edge must sit exactly 192 lines apart (2026-11-08).
add_executable(test_ft_loader_sync
    ft_loader_sync_test.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_ft_loader_sync PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_ft_loader_sync PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_ft_loader_sync PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_ft_loader_sync PRIVATE winmm)
endif()
add_test(NAME ft_loader_sync COMMAND test_ft_loader_sync
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(ft_loader_sync PROPERTIES TIMEOUT 30 SKIP_RETURN_CODE 77)

# ─── Disk35Image write-back atomicity guard ──────────────────────────────
add_executable(test_disk35_atomic_save
    disk35_atomic_save_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
)
target_include_directories(test_disk35_atomic_save PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME disk35_atomic_save COMMAND test_disk35_atomic_save)
set_tests_properties(disk35_atomic_save PROPERTIES TIMEOUT 20)

# ─── W5100 receive-path robustness ──────────────────────────────────────
# Pins the UDP half of W5100Device::receiveOnePacketFromSocket against a
# real loopback peer: an oversized datagram is dropped WHOLE (never
# truncated with a wrong in-band length — and never fatal, which is how
# Winsock's WSAEMSGSIZE used to read), a zero-length datagram is a
# datagram and not a peer close, and reads through the $8000 mirror decode
# registers like the low copy ($8426 pulls a packet, $8403 is SN_SR).
add_executable(test_w5100_udp_recv
    w5100_udp_recv_test.cpp
    ${CMAKE_SOURCE_DIR}/src/W5100Device.cpp
    ${CMAKE_SOURCE_DIR}/src/W5100HostSockets.cpp
    ${CMAKE_SOURCE_DIR}/src/W5100NameResolver.cpp
)
target_include_directories(test_w5100_udp_recv PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_w5100_udp_recv PRIVATE Threads::Threads)
endif()
if(WIN32)
    target_link_libraries(test_w5100_udp_recv PRIVATE ws2_32)
endif()
add_test(NAME w5100_udp_recv COMMAND test_w5100_udp_recv)
set_tests_properties(w5100_udp_recv PROPERTIES TIMEOUT 20)

# ─── Memory viewer write-path locking contract ───────────────────────────
# Pins the recursive-lock freeze: a byte typed into a Memory Viewer is only
# STAGED while it draws, and applied later by flushPendingWrites() — the
# write sink takes the non-recursive state mutex itself. Since 2026-11-30 the
# viewers draw from a copy taken under the lock (captureMemoryViewerFrame);
# the test drives a real headless Dear ImGui frame (no backend, no GL)
# through a click, two typed digits, and the wheel (three rows a notch).
# NOTE: the first test here that links ImGui.
add_executable(test_memory_viewer_write_lock
    memory_viewer_write_lock_test.cpp
    ${CMAKE_SOURCE_DIR}/src/memoryviewer/MemoryViewer_ImGui.cpp
    ${CMAKE_SOURCE_DIR}/src/Pom2MemoryViewer.cpp
    ${CMAKE_SOURCE_DIR}/src/memoryviewer/MemoryViewerPolicy.cpp
    ${CMAKE_SOURCE_DIR}/src/DisasmListing.cpp
    ${CMAKE_SOURCE_DIR}/src/DisasmNavigation.cpp
    ${CMAKE_SOURCE_DIR}/src/TextScreenCapture.cpp
    ${CMAKE_SOURCE_DIR}/src/Pom2Theme.cpp
    ${CMAKE_SOURCE_DIR}/src/Disassembler6502.cpp
    ${POM2_TEST_CORE_SOURCES}
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp
)
target_include_directories(test_memory_viewer_write_lock PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${IMGUI_DIR}
)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_memory_viewer_write_lock PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_memory_viewer_write_lock PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_memory_viewer_write_lock PRIVATE winmm)
endif()

add_test(NAME memory_viewer_write_lock COMMAND test_memory_viewer_write_lock)
set_tests_properties(memory_viewer_write_lock PROPERTIES TIMEOUT 10)

# ─── Memory Viewer policy (MemoryViewerPolicy.h) ─────────────────────────
# Grouik's requests of 2026-11-30, the parts with no ImGui in them: rows
# stepped by lines across the $FFFF wrap, "fit the width", the drag
# selection, the pointer history, follow PC / SP / ($zp), which bank shows
# which byte and which may be typed over, the text column's attributes, the
# Watch window's "changed" rule over 64 KiB, the pool of eight viewers and
# their settings text.
add_executable(test_memory_viewer_policy
    memory_viewer_policy_test.cpp
    ${CMAKE_SOURCE_DIR}/src/memoryviewer/MemoryViewerPolicy.cpp
)
target_include_directories(test_memory_viewer_policy PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME memory_viewer_policy COMMAND test_memory_viewer_policy)
set_tests_properties(memory_viewer_policy PROPERTIES TIMEOUT 5)

# ─── F1 shortcut help: which panel's section (ShortcutHelpSection.h) ──────
add_executable(test_shortcut_help
    shortcut_help_test.cpp
    ${CMAKE_SOURCE_DIR}/src/memoryviewer/MemoryViewerPolicy.cpp
)
target_include_directories(test_shortcut_help PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME shortcut_help COMMAND test_shortcut_help)
set_tests_properties(shortcut_help PROPERTIES TIMEOUT 5)


# ─── Audio-source teardown inventory ─────────────────────────────────────
# Pins the two-Mockingboard use-after-free: "mockingboard" (A/C) and
# "mockingboard_c" (Sound II) are distinct catalog keys so both plug, and the
# single `mockingboardCard` alias could only unregister ONE AudioSource before
# slotBus().clear() destroyed both. Registration oracle = mixSources writing
# AudioSource::lastBufferPeak.
add_executable(test_audio_source_teardown
    audio_source_teardown_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Mockingboard.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Formant.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Native.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263PhonemeData.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_audio_source_teardown PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_audio_source_teardown PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_audio_source_teardown PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_audio_source_teardown PRIVATE winmm)
endif()

add_test(NAME audio_source_teardown COMMAND test_audio_source_teardown)
set_tests_properties(audio_source_teardown PROPERTIES TIMEOUT 10)


# ─── Disk-path snapshot locking ──────────────────────────────────────────
# Pins that DiskIICard::getDiskPath() aliases mutable card state (so the
# profile-switch / Slot-Config / Disk-Library snapshots must copy BY VALUE
# under stateMutex, not hold a reference the AI server's HTTP thread rewrites).
add_executable(test_disk_path_snapshot
    disk_path_snapshot_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/FloppySoundDevice.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_disk_path_snapshot PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_disk_path_snapshot PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_disk_path_snapshot PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_disk_path_snapshot PRIVATE winmm)
endif()

add_test(NAME disk_path_snapshot COMMAND test_disk_path_snapshot)
set_tests_properties(disk_path_snapshot PROPERTIES TIMEOUT 15)

# ─── Disk II insert path on a 512 KB thread stack ────────────────────────
# Pins the 2026-08-23 arm64-macOS SIGBUS: the insert chain used to stack
# three ~242 KB DiskImage temporaries, overflowing macOS's 512 KB default
# std::thread stack (the AI server's HTTP thread crashed the real app). The
# test forces a 512 KB pthread stack so the regression fails on Linux too.
add_executable(test_diskii_insert_thread_stack
    diskii_insert_thread_stack_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/FloppySoundDevice.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_diskii_insert_thread_stack PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_diskii_insert_thread_stack PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_diskii_insert_thread_stack PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_diskii_insert_thread_stack PRIVATE winmm)
endif()

add_test(NAME diskii_insert_thread_stack COMMAND test_diskii_insert_thread_stack)
set_tests_properties(diskii_insert_thread_stack PROPERTIES TIMEOUT 15)

# ─── The Disk II write head's window (bug hunt 2026-12-04) ───────────────
# A 30 s write window on a 512 KiB thread (the macOS CPU worker's stack): the
# WOZ splice recursed once per revolution and overflowed it. Also: an erase
# with no transition, a step with Q7 high, Q6/Q7 kept at motor-on (both
# sequencers), RESET selects drive 1 and keeps the burst, the legacy gate's
# phase-1 inhibit, and the session clocks (a hostile empty-drive catch-up, a
# negative stopped angle, an ancient open window).
add_executable(test_diskii_write_window diskii_write_window_test.cpp)
target_include_directories(test_diskii_write_window PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(test_diskii_write_window PRIVATE pom2_core_test)
add_test(NAME diskii_write_window COMMAND test_diskii_write_window)
set_tests_properties(diskii_write_window PROPERTIES TIMEOUT 60)

# ─── Disk II: what DRIVES OFF clears (VALIDATION-008) ──────────────────
# The 556's MOTOR ON is the 74LS174's clear and the sequencer clock's gate
# (Apple drawing 050-0005-01, Sather Fig. 9.8): state 0 while off and at
# enable, both sequencers, the data register held while off (still zeroed at
# enable, MAME's choice, a known divergence); the phase latches survive;
# RESET clears the sequencer; an IWM host too.
add_executable(test_diskii_drives_off diskii_drives_off_test.cpp)
target_include_directories(test_diskii_drives_off PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(test_diskii_drives_off PRIVATE pom2_core_test)
add_test(NAME diskii_drives_off COMMAND test_diskii_drives_off)
set_tests_properties(diskii_drives_off PROPERTIES TIMEOUT 60)

# ─── Mockingboard emuCycles timeline test ──────────────────────────────
# The two ways the cycle-stamped stream stops describing the machine: a
# backward jump of the cycle counter (rewind / snapshot load), which used
# to block the audio thread's front-ordered replay queue for the whole
# rewind depth; and an out-of-band bank wipe (AY /RESET strobe, card
# reset), whose ~40 ms of already-queued pre-reset writes replayed on top
# of the zeroed bank and left the card holding its last note forever
# (DIX `loader.a RESET_AY`, called at every demo hand-off). Same source
# list as `mockingboard_audio_quality`.
add_executable(test_mockingboard_timeline
    mockingboard_timeline_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Mockingboard.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Formant.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Native.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263PhonemeData.cpp
    ${CMAKE_SOURCE_DIR}/src/M6502.cpp
    ${CMAKE_SOURCE_DIR}/src/M6502_Undoc.cpp
    ${CMAKE_SOURCE_DIR}/src/Memory.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryGamePort.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryCpuView.cpp
    ${CMAKE_SOURCE_DIR}/src/MemorySnapshotEnvironment.cpp
    ${CMAKE_SOURCE_DIR}/src/MemorySnapshotValidation.cpp
    ${CMAKE_SOURCE_DIR}/src/MemorySnapshot.cpp
    ${CMAKE_SOURCE_DIR}/src/CharRomDump.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryWatch.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryLanguageCard.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryPaste.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryVideoLog.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryBeamView.cpp
    ${CMAKE_SOURCE_DIR}/src/Keyboard.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryProfile_IIcClass.cpp
    ${CMAKE_SOURCE_DIR}/src/NoSlotClock.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/SlotBus.cpp
    ${CMAKE_SOURCE_DIR}/src/CassetteDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/AudioDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/SpeakerDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/ResourcePaths.cpp
)
target_include_directories(test_mockingboard_timeline PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_mockingboard_timeline PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_mockingboard_timeline PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_mockingboard_timeline PRIVATE winmm)
endif()

add_test(NAME mockingboard_timeline COMMAND test_mockingboard_timeline)
set_tests_properties(mockingboard_timeline PROPERTIES TIMEOUT 30)

# DIX "RETURN right after launch" crash probe (diagnostic executable, no
# add_test): boots disks_3.5/DIX.po (not in the tree: upstream's v1.1 release)
# on //e PAL through slot-4 Mockingboard +
# slot-5 SmartPort and injects a RETURN at a chosen emulated time.
add_executable(dix_return_crash_probe EXCLUDE_FROM_ALL
    dix_return_crash_probe.cpp
    ${CMAKE_SOURCE_DIR}/src/Mockingboard.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Formant.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Native.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263PhonemeData.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPort35Unit.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortCard.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHdvUnit.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortUnit.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
    ${CMAKE_SOURCE_DIR}/src/SystemProfile.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(dix_return_crash_probe PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(dix_return_crash_probe PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(dix_return_crash_probe PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(dix_return_crash_probe PRIVATE winmm)
endif()


# ─── FujiNet (SP-over-SLIP relay) ────────────────────────────────────────
# Four tests, deliberately layered so each one can fail for exactly one
# reason: framing with no I/O, the host serial primitive with no protocol,
# the protocol with no CPU, and the card with all three.

# 1. SLIP framing — pure, no sockets, no threads.
add_executable(test_slip_framer slip_framer_test.cpp)
target_include_directories(test_slip_framer PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME slip_framer COMMAND test_slip_framer
    WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
set_tests_properties(slip_framer PROPERTIES TIMEOUT 10)

# 2. Host serial port. The pty harness is POSIX-only; on Windows, where no
# pseudo-terminal stands in for a USB device, only its device-free part runs.
add_executable(test_serial_port
    serial_port_test.cpp
    ${CMAKE_SOURCE_DIR}/src/SerialPort.cpp
)
target_include_directories(test_serial_port PRIVATE ${CMAKE_SOURCE_DIR}/src)
# It scans src/SerialPort.cpp for the order open() lowers DTR and RTS in.
target_compile_definitions(test_serial_port PRIVATE POM2_TEST_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
if(UNIX AND NOT APPLE)
    target_link_libraries(test_serial_port PRIVATE Threads::Threads)
endif()
add_test(NAME serial_port COMMAND test_serial_port
    WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
set_tests_properties(serial_port PROPERTIES TIMEOUT 20)

# 2b. AdtServer: POM2's ADTPro server (its VSDrive part here) on a host
# serial port, for a real Apple II (docs/adt_server_plan.md). Same pty
# harness, same SKIP.
add_executable(test_adt_server
    adt_server_test.cpp
    ${CMAKE_SOURCE_DIR}/src/adtpro/AdtServer.cpp
)
target_include_directories(test_adt_server PRIVATE ${CMAKE_SOURCE_DIR}/src)
# The engine, the VSDrive protocol and the serial port come with the core.
target_link_libraries(test_adt_server PRIVATE pom2_core_test)
add_test(NAME adt_server COMMAND test_adt_server
    WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
set_tests_properties(adt_server PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77)
# POM2's ADTPro server (AdtEngine): every request of the ADTPro 2.x client,
# byte for byte, against a client written from its source; no port, no file
# outside a temporary folder. The engine comes with pom2_core_test.
add_executable(test_adt_engine
    adt_engine_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskBuilder.cpp
)
target_include_directories(test_adt_engine PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(test_adt_engine PRIVATE pom2_core_test)
add_test(NAME adt_engine COMMAND test_adt_engine WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
set_tests_properties(adt_engine PROPERTIES TIMEOUT 120)

if(UNIX AND TARGET pom2_adt)
    find_package(Python3 QUIET COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        add_test(NAME adt_disk_transfer COMMAND "${Python3_EXECUTABLE}"
                 "${CMAKE_CURRENT_SOURCE_DIR}/adt_disk_transfer_test.py" "$<TARGET_FILE:pom2_adt>")
        set_tests_properties(adt_disk_transfer PROPERTIES TIMEOUT 120)
    endif()
endif()


# 3. The SP-over-SLIP session layer against an in-process fake FujiNet.
# The FujiNet serial transport over a pty (TODO G5-13). POSIX only.
if(UNIX)
    add_executable(test_sp_serial_transport
        sp_serial_transport_test.cpp
        ${CMAKE_SOURCE_DIR}/src/SpSerialTransport.cpp
        ${CMAKE_SOURCE_DIR}/src/SerialPort.cpp
    )
    target_include_directories(test_sp_serial_transport PRIVATE ${CMAKE_SOURCE_DIR}/src)
    if(NOT APPLE)
        target_link_libraries(test_sp_serial_transport PRIVATE Threads::Threads)
    endif()
    add_test(NAME sp_serial_transport COMMAND test_sp_serial_transport)
    set_tests_properties(sp_serial_transport PROPERTIES TIMEOUT 90 SKIP_RETURN_CODE 77)
endif()

add_executable(test_sp_over_slip_link
    sp_over_slip_link_test.cpp
    ${CMAKE_SOURCE_DIR}/src/SpOverSlipLink.cpp
    ${CMAKE_SOURCE_DIR}/src/SpTcpTransport.cpp
    ${CMAKE_SOURCE_DIR}/src/SpSerialTransport.cpp
    ${CMAKE_SOURCE_DIR}/src/SerialPort.cpp
)
target_include_directories(test_sp_over_slip_link PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_sp_over_slip_link PRIVATE Threads::Threads)
endif()
if(WIN32)
    target_link_libraries(test_sp_over_slip_link PRIVATE ws2_32)
endif()
add_test(NAME sp_over_slip_link COMMAND test_sp_over_slip_link
    WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
set_tests_properties(sp_over_slip_link PROPERTIES TIMEOUT 90)

add_executable(test_fujinet_runtime
    fujinet_runtime_test.cpp
    ${CMAKE_SOURCE_DIR}/src/FujiNetRuntime.cpp)
target_include_directories(test_fujinet_runtime PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME fujinet_runtime COMMAND test_fujinet_runtime)

# 4. The card: a real 6502 through the synthesised slot ROM, against the
# same fake peer. Pins the stack fixup (including the page-1 wrap), the
# boot path with and WITHOUT a peer, and the I/O-page buffer refusal.
add_executable(test_fujinet_card
    fujinet_card_smoke_test.cpp
    ${CMAKE_SOURCE_DIR}/src/FujiNetCard.cpp
    ${CMAKE_SOURCE_DIR}/src/FujiNetRuntime.cpp
    ${CMAKE_SOURCE_DIR}/src/FujiNetCardFactory.cpp
    ${CMAKE_SOURCE_DIR}/src/FujiNetNetDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/ChildProcess.cpp
    ${CMAKE_SOURCE_DIR}/src/SpOverSlipLink.cpp
    ${CMAKE_SOURCE_DIR}/src/SpTcpTransport.cpp
    ${CMAKE_SOURCE_DIR}/src/SpSerialTransport.cpp
    ${CMAKE_SOURCE_DIR}/src/SerialPort.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_fujinet_card PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_fujinet_card PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_fujinet_card PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_fujinet_card PRIVATE winmm ws2_32)
endif()
add_test(NAME fujinet_card COMMAND test_fujinet_card
    WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
set_tests_properties(fujinet_card PROPERTIES TIMEOUT 90)


# 5. Helper-process supervision (the FujiNet program POM2 can launch).
# POSIX-only harness — it uses /bin/sh as a stand-in helper.
add_executable(test_child_process
    child_process_test.cpp
    ${CMAKE_SOURCE_DIR}/src/ChildProcess.cpp
)
target_include_directories(test_child_process PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_child_process PRIVATE Threads::Threads)
endif()
add_test(NAME child_process COMMAND test_child_process
    WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
set_tests_properties(child_process PROPERTIES TIMEOUT 120)


# ─── ImageWriter character ROMs (printer plan phase A) ───────────────────
# Pins that ESC a actually changes the face, that proportional advance comes
# from the glyph's escapement, and that the international sets are the ROM's
# real substitutions rather than the old nearest-CP437 approximation.
add_executable(test_printer_glyph
    printer_glyph_test.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_CustomChars.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_EscP.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_Paper.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_LineBuffer.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_Panel.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_CItoh.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_Diablo.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrFont.cpp
)
target_include_directories(test_printer_glyph PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_printer_glyph PRIVATE Threads::Threads m)
endif()
add_test(NAME printer_glyph COMMAND test_printer_glyph
    WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
set_tests_properties(printer_glyph PROPERTIES TIMEOUT 30)


# ─── Screen dump (printer plan phase B) ─────────────────────────────────
# Round-trips a known framebuffer through the generated ESC G stream and the
# REAL ImageWriter parser, which is what pins the scanner and the parser
# against each other (band bit order, band feed, auto-invert).
add_executable(test_printer_screen_dump
    printer_screen_dump_test.cpp
    ${CMAKE_SOURCE_DIR}/src/PrinterScreenDump.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_CustomChars.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_EscP.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_Paper.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_LineBuffer.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_Panel.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_CItoh.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_Diablo.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrFont.cpp
)
target_include_directories(test_printer_screen_dump PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_printer_screen_dump PRIVATE Threads::Threads m)
endif()
add_test(NAME printer_screen_dump COMMAND test_printer_screen_dump
    WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
set_tests_properties(printer_screen_dump PROPERTIES TIMEOUT 30)


# ─── Printer mechanical sound (printer plan phase F) ────────────────────
# No samples to diff and no ears in CI, so what is pinned is the grain
# scheduler's structure — above all that a dense burst THINS instead of
# queueing minutes of buzz.
add_executable(test_printer_sound
    printer_sound_test.cpp
    ${CMAKE_SOURCE_DIR}/src/PrinterSoundDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/AudioDevice.cpp
)
target_include_directories(test_printer_sound PRIVATE ${CMAKE_SOURCE_DIR}/src)
# The recorded ImageWriter II bank is tracked (CC BY), so the test reads
# it from the source tree whatever directory it runs in.
target_compile_definitions(test_printer_sound PRIVATE
    POM2_PRINTER_SAMPLES_DIR="${CMAKE_SOURCE_DIR}/roms/printer_samples")
if(UNIX AND NOT APPLE)
    target_link_libraries(test_printer_sound PRIVATE Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_printer_sound PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
add_test(NAME printer_sound COMMAND test_printer_sound
    WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
set_tests_properties(printer_sound PROPERTIES TIMEOUT 30)


# ─── Print history (printer plan phase E) ───────────────────────────────
# The durable half of the printer: what matters is that a store SURVIVES a
# session boundary and that its failure modes are boring — a foreign index
# empties rather than half-parses, the cap deletes files as well as rows, and
# the filename counter resumes so a reload cannot clobber an old page.
add_executable(test_printer_history
    printer_history_test.cpp
    ${CMAKE_SOURCE_DIR}/src/PrinterHistory.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_CustomChars.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_EscP.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_Paper.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_LineBuffer.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_Panel.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_CItoh.cpp
    ${CMAKE_SOURCE_DIR}/src/ImageWriter_Diablo.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrFont.cpp
)
target_include_directories(test_printer_history PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_printer_history PRIVATE Threads::Threads m)
endif()
add_test(NAME printer_history COMMAND test_printer_history
    WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
set_tests_properties(printer_history PROPERTIES TIMEOUT 30)


# ─── Durable atomic file replace ────────────────────────────────────────
# Header-only: every write-back path commits through replaceFileAtomic, and
# since the fsync was added to it a platform that reported the flush as a
# failure would break every save. Pins the success path, the empty payload,
# and that a failed commit leaves the destination untouched.
add_executable(test_atomic_file_replace
    atomic_file_replace_test.cpp
)
target_include_directories(test_atomic_file_replace PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME atomic_file_replace COMMAND test_atomic_file_replace)
set_tests_properties(atomic_file_replace PROPERTIES TIMEOUT 30)

# ─── Panel catalog + registry ───────────────────────────────────────────
# Pins src/PanelCatalog.h + src/PanelRegistry.*: the one list the menus, the
# command palette, the palette's dispatch and the settings round-trip are all
# derived from. Six hand-kept lists before; the cases pin what makes one list
# trustworthy (unique ids/keys, catalog order, unbound entries reported).
add_executable(test_panel_registry
    panel_registry_test.cpp
    ${CMAKE_SOURCE_DIR}/src/PanelRegistry.cpp
)
target_include_directories(test_panel_registry PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME panel_registry COMMAND test_panel_registry)
set_tests_properties(panel_registry PROPERTIES TIMEOUT 30)
# Every catalogued panel has a menu row (a source scan of MainWindow_*.cpp):
# the Card Monitor was reachable from the palette alone until 2026-12-22.
add_executable(test_panel_menu_rows panel_menu_rows_test.cpp)
target_include_directories(test_panel_menu_rows PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_compile_definitions(test_panel_menu_rows PRIVATE POM2_SOURCE_DIR=${CMAKE_SOURCE_DIR})
add_test(NAME panel_menu_rows COMMAND test_panel_menu_rows)
set_tests_properties(panel_menu_rows PROPERTIES TIMEOUT 30)
# A slider's Ctrl+click typing is clamped only with AlwaysClamp: a source scan
# of every Slider / Drag call of the creative tools and the Disk Commander.
add_executable(test_slider_clamp slider_clamp_test.cpp)
target_compile_definitions(test_slider_clamp PRIVATE POM2_SOURCE_DIR=${CMAKE_SOURCE_DIR})
add_test(NAME slider_clamp COMMAND test_slider_clamp)
set_tests_properties(slider_clamp PROPERTIES TIMEOUT 30)

# ─── Thread exception barrier ───────────────────────────────────────────
# Pins src/ThreadGuard.h. A regression here does not fail an assertion, it
# kills the process — so the throwing cases run in a forked child whose exit
# status is checked. See the file header.
add_executable(test_thread_guard
    thread_guard_test.cpp
)
target_include_directories(test_thread_guard PRIVATE ${CMAKE_SOURCE_DIR}/src)
find_package(Threads REQUIRED)
target_link_libraries(test_thread_guard PRIVATE Threads::Threads)
add_test(NAME thread_guard COMMAND test_thread_guard)
set_tests_properties(thread_guard PROPERTIES TIMEOUT 30)

# ─── Mounted-image lock across processes ────────────────────────────────
# Pins src/MediaFileLock.h: a second process (fork on POSIX, the binary
# relaunched with --hold on Windows) holds an image as a drive does.
add_executable(test_media_file_lock
    media_file_lock_test.cpp
)
target_include_directories(test_media_file_lock PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(test_media_file_lock PRIVATE Threads::Threads)
add_test(NAME media_file_lock COMMAND test_media_file_lock)
set_tests_properties(media_file_lock PROPERTIES TIMEOUT 60)

# ─── Run-control debugger ───────────────────────────────────────────────
# Pins src/Debugger.{h,cpp} and the M6502 hook. Case 2 is the load-bearing
# one: a breakpoint must stop BEFORE its instruction runs, or the register
# dump the user reads is the state coming out instead of going in. See the
# file header.
#
# Cases 14/15 drive the real EmulationController, which is why its object
# graph is linked in: what they pin is the RUN-CONTROL side of a reset — a
# step-over transient must not outlive Stop / F12 / a profile switch, and
# bootFromSlot must reset the cassette CPU side the way coldBoot does.
# ─── UI-017: instruction trace to a file + callgrind export ───────────────
# A known 6502 loop traced byte for byte, every format token, and the
# callgrind file read back by an independent reader (totals, routines by the
# nearest label, banks kept apart).

add_executable(test_instruction_trace
    instruction_trace_test.cpp
    ${CMAKE_SOURCE_DIR}/src/InstructionTrace.cpp
    ${CMAKE_SOURCE_DIR}/src/ProfileExport.cpp
    ${CMAKE_SOURCE_DIR}/src/Debugger.cpp
    ${CMAKE_SOURCE_DIR}/src/Disassembler6502.cpp
    ${CMAKE_SOURCE_DIR}/src/OsCallTrace.cpp
    ${CMAKE_SOURCE_DIR}/src/OsCallTrace_Guest.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController_Socket.cpp
    ${CMAKE_SOURCE_DIR}/src/ZipChip.cpp
    ${CMAKE_SOURCE_DIR}/src/FastChip.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController_Storage.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController_Clock.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController_TimeTravel.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController_Input.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController_Reset.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
    ${CMAKE_SOURCE_DIR}/src/BlockWriteBackExecutor.cpp
    ${CMAKE_SOURCE_DIR}/src/IIcExternalSmartPort.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortBusDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/RewindBuffer.cpp
    ${CMAKE_SOURCE_DIR}/src/MachineSnapshot.cpp
    ${CMAKE_SOURCE_DIR}/src/FloppySoundDevice.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_instruction_trace PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${IMGUI_DIR})     # miniaudio.h location for FloppySoundDevice
if(UNIX AND NOT APPLE)
    target_link_libraries(test_instruction_trace PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_instruction_trace PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_instruction_trace PRIVATE winmm)
endif()
add_test(NAME instruction_trace COMMAND test_instruction_trace)
set_tests_properties(instruction_trace PROPERTIES TIMEOUT 30)


add_executable(test_debugger
    debugger_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Debugger.cpp
    ${CMAKE_SOURCE_DIR}/src/Disassembler6502.cpp
    ${CMAKE_SOURCE_DIR}/src/OsCallTrace.cpp
    ${CMAKE_SOURCE_DIR}/src/OsCallTrace_Guest.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController_Socket.cpp
    ${CMAKE_SOURCE_DIR}/src/ZipChip.cpp
    ${CMAKE_SOURCE_DIR}/src/FastChip.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController_Storage.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController_Clock.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController_TimeTravel.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController_Input.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController_Reset.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
    ${CMAKE_SOURCE_DIR}/src/BlockWriteBackExecutor.cpp
    ${CMAKE_SOURCE_DIR}/src/IIcExternalSmartPort.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortBusDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/RewindBuffer.cpp
    ${CMAKE_SOURCE_DIR}/src/MachineSnapshot.cpp
    ${CMAKE_SOURCE_DIR}/src/FloppySoundDevice.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_debugger PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${IMGUI_DIR})     # miniaudio.h location for FloppySoundDevice
if(UNIX AND NOT APPLE)
    target_link_libraries(test_debugger PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_debugger PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_debugger PRIVATE winmm)
endif()
add_test(NAME debugger COMMAND test_debugger)
# Step Back replays earlier instructions from saved frames. Keep the
# sanitizer headroom, and start the boundary test near a saved frame so it
# exercises the transition without walking thousands of instructions back.
set_tests_properties(debugger PROPERTIES TIMEOUT 120)

# Debugger machine commands, exercised without ImGui or a CPU worker.
add_executable(test_debugger_edits debugger_edits_test.cpp
    ${CMAKE_SOURCE_DIR}/src/debugger/SymbolStops.cpp
    ${CMAKE_SOURCE_DIR}/src/debugger/DebuggerCommands.cpp
    ${CMAKE_SOURCE_DIR}/src/debugger/DebuggerWatchFrame.cpp)
target_link_libraries(test_debugger_edits PRIVATE pom2_core_test)
add_test(NAME debugger_edits COMMAND test_debugger_edits)
set_tests_properties(debugger_edits PROPERTIES TIMEOUT 15)

# ─── ACME report listing → debugger source map (AcmeReport.h, header-only) ──
add_executable(test_acme_report acme_report_test.cpp)
target_include_directories(test_acme_report PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME acme_report COMMAND test_acme_report)
set_tests_properties(acme_report PROPERTIES TIMEOUT 30)

# ─── Interrupt load: IRQ/NMI share of each video frame (InterruptLoad.h) ──
add_executable(test_interrupt_load
    interrupt_load_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Debugger.cpp
    ${CMAKE_SOURCE_DIR}/src/OsCallTrace.cpp
    ${CMAKE_SOURCE_DIR}/src/OsCallTrace_Guest.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_interrupt_load PRIVATE ${CMAKE_SOURCE_DIR}/src ${IMGUI_DIR})
if(UNIX AND NOT APPLE)
    target_link_libraries(test_interrupt_load PRIVATE ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_interrupt_load PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_interrupt_load PRIVATE winmm ws2_32)
endif()
add_test(NAME interrupt_load COMMAND test_interrupt_load)
set_tests_properties(interrupt_load PROPERTIES TIMEOUT 30)


# ─── Package payload manifest ───────────────────────────────────────────
# tools/fetch_test_media.py's cache logic, offline (PKG-4, bug hunt
# 2026-11-01): a cached zip that fails the manifest is downloaded once more
# and replaced, and a good one is not re-fetched. Every CI job runs that
# script first; a poisoned Actions cache used to fail every later run alike.
# Probes write under pom2test::probeOutDir(), never a literal path (CLI-3/4).
if(UNIX)
    # The self-test first (negative controls), then the real scan.
    add_test(NAME probe_output_paths
             COMMAND bash -c "bash '${CMAKE_SOURCE_DIR}/tools/check_probe_outputs.sh' --self-test && bash '${CMAKE_SOURCE_DIR}/tools/check_probe_outputs.sh'")
    set_tests_properties(probe_output_paths PROPERTIES TIMEOUT 30)
endif()

find_program(POM2_PYTHON3 NAMES python3 python)
if(POM2_PYTHON3)
    add_test(NAME fetch_test_media
             COMMAND ${POM2_PYTHON3} -I ${CMAKE_SOURCE_DIR}/tools/fetch_test_media.py --self-test)
    set_tests_properties(fetch_test_media PROPERTIES TIMEOUT 30)
    # tools/midi2ym.py (MIDI → YM5 for the AY Keyboard): a MIDI built in
    # memory, converted, and the YM read back by readYm's rules.
    add_test(NAME midi2ym
             COMMAND ${POM2_PYTHON3} -I ${CMAKE_SOURCE_DIR}/tools/midi2ym.py --self-test)
    set_tests_properties(midi2ym PROPERTIES TIMEOUT 30)
endif()

# Not a C++ test: what needs pinning here is packaging/bundle.manifest and its
# reader, packaging/stage_data.sh. Both failure modes it guards are SILENT —
# a package that lost fonts/ drops the UI to ImGui's bitmap face with blank
# icon boxes, and one that gained disks_5.4/ turns a 2 MB download into a
# 200 MB one carrying media that is not ours to redistribute. The self-test
# stages the payload into a temp dir, verifies it, then plants a deny-listed
# folder and requires the verifier to REJECT it — a guard that always passes
# is worse than no guard, because it reads as a guarantee.
#
# UNIX-only: the Windows release job builds with -DPOM2_ENABLE_TESTS=OFF, and
# the script is bash.
if(UNIX)
    add_test(NAME bundle_manifest
             COMMAND bash ${CMAKE_SOURCE_DIR}/packaging/stage_data.sh --self-test)
    set_tests_properties(bundle_manifest PROPERTIES TIMEOUT 60
                         RESOURCE_LOCK source_payload)
    # The Markdown a package carries: no link that needs the source tree
    # (packaging/package_docs.cmake). Self-test first, then the real files.
    # The script's path is bash's $0, quoted there: a source directory with a
    # space in its name must not split it.
    add_test(NAME package_docs
             COMMAND bash -c "\"$0\" --self-test && \"$0\""
                     "${CMAKE_SOURCE_DIR}/tools/check_package_docs.sh")
    set_tests_properties(package_docs PROPERTIES TIMEOUT 60)
    # The release's check on the Windows ZIP refuses what it must.
    add_test(NAME zip_paths_check
             COMMAND bash -c "python3 -B \"$0\" --self-test" "${CMAKE_SOURCE_DIR}/tools/check_zip_paths.py")
    # The window's class is the desktop entry's StartupWMClass.
    add_test(NAME window_class
             COMMAND bash "${CMAKE_SOURCE_DIR}/tools/check_window_class.sh")
    # The other two manifest parsers, run for real: CMake's parse against the
    # script's, `cmake --install` of this tree with leaks planted in roms/,
    # and the emcc exclude patterns through Emscripten's packager walk.
    # Needs the built binaries (install() copies them), hence after the build.
    # docs/PERFORMANCE.md's rule — the bench's RAM hash and cycle count do
    # not move — as a gate instead of a review convention (TODO G5-11).
    if(TARGET pom2_bench)
        add_test(NAME bench_identity
                 COMMAND bash ${CMAKE_SOURCE_DIR}/tools/check_bench_identity.sh
                         $<TARGET_FILE:pom2_bench>)
        set_tests_properties(bench_identity PROPERTIES TIMEOUT 120)
    endif()
    add_test(NAME bundle_manifest_install
             COMMAND bash ${CMAKE_SOURCE_DIR}/packaging/check_package_payload.sh
                     ${CMAKE_BINARY_DIR})
    set_tests_properties(bundle_manifest_install PROPERTIES TIMEOUT 120
                         RESOURCE_LOCK source_payload)
endif()


# ─── Headless boot capture (the release packages' smoke) ────────────────
# Runs the SAME command every release job runs against its packaged binary:
# boot roms/apple2.rom for 300 frames with no disk, render a frame, and
# fail if it came out a single flat colour. What it pins is the smoke ITSELF —
# if this drifts (a ROM probe path changes, tickFrame stops advancing, the
# display returns an empty buffer) every package job would start failing at
# once, on real hardware paths, with no local way to reproduce it.
#
# Needs roms/apple2.rom, which tools/fetch_test_media.py puts in a source
# checkout (git tracks no ROM); not registered when it is absent
# rather than failing, since a tree without dumps still configures.
if(UNIX AND EXISTS "${CMAKE_SOURCE_DIR}/roms/apple2.rom")
    add_test(NAME headless_boot_capture
             COMMAND pom2_headless --frames 300
                     --screenshot ${CMAKE_BINARY_DIR}/headless_boot.ppm
             WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
    set_tests_properties(headless_boot_capture PROPERTIES TIMEOUT 120)
endif()

# --until / --cycles / --registers: a run that ENDS, and says how. $FD1B is the
# Monitor's KEYIN, where a ][+ with no disk waits for a key: the stop lands on
# that address exactly, and the register line says so. $0300 is never executed
# by a machine sitting at its prompt, so a 200 000-cycle budget runs out
# (exit 4, message pinned) — and a cycle budget on its own ends within one
# instruction of the count asked for.
if(UNIX AND EXISTS "${CMAKE_SOURCE_DIR}/roms/apple2.rom")
    add_test(NAME headless_until_address
             COMMAND pom2_headless --until "$FD1B" --registers
             WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    set_tests_properties(headless_until_address PROPERTIES TIMEOUT 120
                         PASS_REGULAR_EXPRESSION "PC=FD1B A=[0-9A-F][0-9A-F] ")
    add_test(NAME headless_until_budget
             COMMAND pom2_headless --until 0x0300 --cycles 200000
             WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    set_tests_properties(headless_until_budget PROPERTIES TIMEOUT 120
                         PASS_REGULAR_EXPRESSION "\\$0300 was not reached in 20000[0-9] cycles")
    # Exit 4 exactly: WILL_FAIL took any non-zero exit (a parse error's 1,
    # the flat-capture 3), so the pin said nothing (bug hunt 2026-12-10).
    add_test(NAME headless_until_budget_exit
             COMMAND sh -c "\"$0\" --until 0x0300 --cycles 200000 >/dev/null; test $? -eq 4"
                     $<TARGET_FILE:pom2_headless>
             WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    set_tests_properties(headless_until_budget_exit PROPERTIES TIMEOUT 120)
    # SIGHUP ends it as SIGTERM does, with the log's reader gone too; one
    # ignored by nohup stays ignored (HangupSignal.h).
    add_test(NAME headless_hangup
             COMMAND sh ${CMAKE_SOURCE_DIR}/tests/headless_hangup.sh $<TARGET_FILE:pom2_headless>
                     ${CMAKE_SOURCE_DIR}/roms/apple2.rom ${CMAKE_SOURCE_DIR}/packaging/disks/DIRTBIKE.dsk
             WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    set_tests_properties(headless_hangup PROPERTIES TIMEOUT 120)
    add_test(NAME headless_cycle_budget
             COMMAND pom2_headless --cycles 500000 --registers
             WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    set_tests_properties(headless_cycle_budget PROPERTIES TIMEOUT 120
                         PASS_REGULAR_EXPRESSION "CYCLES=50000[0-9]")
endif()

# --pal-monitor / --cross-colour: a monitor name the shared table does not
# spell (BurstMonitor.h palMonitorKey) or an amount outside 0..1 is refused,
# with its own message, before anything boots — no ROM needed. The tool's
# "[POM2 headless] rom=…" banner comes before any boot: seeing it, or any
# other line of its chatter, fails them, whatever else the output says.
if(UNIX AND TARGET pom2_headless)
    add_test(NAME headless_pal_monitor_refused
             COMMAND pom2_headless --pal-monitor sony_pvm --frames 1)
    set_tests_properties(headless_pal_monitor_refused PROPERTIES TIMEOUT 30
                         PASS_REGULAR_EXPRESSION "--pal-monitor: jvc_tm1010pn or philips_cm8802, not sony_pvm"
                         FAIL_REGULAR_EXPRESSION "\\[POM2 headless\\]")
    add_test(NAME headless_cross_colour_refused
             COMMAND pom2_headless --cross-colour 1.5 --frames 1)
    set_tests_properties(headless_cross_colour_refused PROPERTIES TIMEOUT 30
                         PASS_REGULAR_EXPRESSION "--cross-colour expects a number in 0[.][.]1, got: 1[.]5"
                         FAIL_REGULAR_EXPRESSION "\\[POM2 headless\\]")
endif()

# --test-port + --load (ARCH-017): pom2_headless as a 6502 unit-test runner.
# hello.as is cc65's own apple2 output (an AppleSingle that names $0803), built
# from hello.c and tracked so the test needs no cc65: two lines on stdout and
# exit status 3, both demanded exactly. assert.bin is a raw ca65 binary at an
# address given on the command line: one assertion passes, the second fails,
# and the run ends with status 2 and the failure's own message. The --frames
# budget is the third test: a program that never exits is status 4.
if(UNIX AND EXISTS "${CMAKE_SOURCE_DIR}/roms/apple2.rom")
    add_test(NAME headless_test_port_exit
             COMMAND ${CMAKE_SOURCE_DIR}/tests/testport/expect_run.sh 3
                     "HELLO FROM THE 6502\\n2 + 3 = 5"
                     $<TARGET_FILE:pom2_headless> --test-port 7
                     --load tests/testport/hello.as
             WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    set_tests_properties(headless_test_port_exit PROPERTIES TIMEOUT 120)
    add_test(NAME headless_test_port_assert
             COMMAND ${CMAKE_SOURCE_DIR}/tests/testport/expect_run.sh 2
                     "RAW AT $0300\\nASSERT #2 FAILED: X != 1"
                     $<TARGET_FILE:pom2_headless> --test-port 7
                     --load 0x0300:tests/testport/assert.bin
             WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    set_tests_properties(headless_test_port_assert PROPERTIES TIMEOUT 120)
    # spin.bin never writes EXIT: the run ends on the budget — exit 4,
    # nothing on stdout.
    add_test(NAME headless_test_port_budget
             COMMAND ${CMAKE_SOURCE_DIR}/tests/testport/expect_run.sh 4 ""
                     $<TARGET_FILE:pom2_headless> --test-port 7 --frames 120
                     --load 0x0300:tests/testport/spin.bin
             WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    set_tests_properties(headless_test_port_budget PROPERTIES TIMEOUT 120)
    # AUDIO-013 end to end: tune.bin plays three notes on a Mockingboard and
    # exits through the port; --vgm/--ym/--wav twice give identical files.
    add_test(NAME headless_audio_capture_repeatable
             COMMAND ${CMAKE_SOURCE_DIR}/tests/testport/capture_twice.sh
                     $<TARGET_FILE:pom2_headless> ${CMAKE_BINARY_DIR}/audio_capture
             WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    set_tests_properties(headless_audio_capture_repeatable PROPERTIES TIMEOUT 120)
    # UI-017: hello.as traced and profiled from its launch, with the cc65
    # .dbg's symbols. The trace's first line is the program's first
    # instruction, byte for byte; the callgrind file names _main and _add.
    add_test(NAME headless_trace_profile
             COMMAND ${CMAKE_SOURCE_DIR}/tests/testport/trace_profile.sh
                     $<TARGET_FILE:pom2_headless> ${CMAKE_BINARY_DIR}/trace_profile
             WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    set_tests_properties(headless_trace_profile PROPERTIES TIMEOUT 120)
endif()

# --softcard + --type + --text-dump: boot the tracked SoftCard CP/M master,
# type DIR at second 14, and find a file of its listing on the text page.
# The suite's media are write-protected (sweep at the end of this file).
if(UNIX AND EXISTS "${CMAKE_SOURCE_DIR}/roms/apple2p.rom")
    add_test(NAME headless_softcard_capture
             COMMAND pom2_headless --rom roms/apple2p.rom
                     --disk disks_5.4/dsk/cpm22.dsk --softcard 4
                     --type "14:DIR\\r" --frames 1200 --text-dump
             WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    set_tests_properties(headless_softcard_capture PROPERTIES TIMEOUT 120
                         PASS_REGULAR_EXPRESSION "A: DUMP     COM : DOWNLOAD COM")
endif()

# --iie: the //e dump boots to its own banner. Without the mode the loader leaves
# $C100-$CFFF empty and the banner never appears.
if(UNIX AND EXISTS "${CMAKE_SOURCE_DIR}/roms/apple2e.rom")
    add_test(NAME headless_iie_capture
             COMMAND pom2_headless --iie --frames 1200 --text-dump
             WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    set_tests_properties(headless_iie_capture PROPERTIES TIMEOUT 120
                         PASS_REGULAR_EXPRESSION "Apple //e")
endif()

# The capture draws with the machine's own character generator: a //e's 4 KB
# set (MouseText, lower case), a ][+'s 2 KB one. Until 2026-12-16 none was
# loaded and every screenshot used POM2's built-in font (bug hunt, pass 3).
if(UNIX AND EXISTS "${CMAKE_SOURCE_DIR}/roms/apple2e.rom"
   AND EXISTS "${CMAKE_SOURCE_DIR}/roms/apple2e_char.rom")
    add_test(NAME headless_iie_char_rom
             COMMAND pom2_headless --iie --frames 120
             WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    set_tests_properties(headless_iie_char_rom PROPERTIES TIMEOUT 120
                         PASS_REGULAR_EXPRESSION "character ROM: [^\n]*apple2e_char[.]rom")
endif()
if(UNIX AND EXISTS "${CMAKE_SOURCE_DIR}/roms/apple2.rom"
   AND EXISTS "${CMAKE_SOURCE_DIR}/roms/apple2_char.rom")
    add_test(NAME headless_ii_char_rom
             COMMAND pom2_headless --frames 120
             WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    set_tests_properties(headless_ii_char_rom PROPERTIES TIMEOUT 120
                         PASS_REGULAR_EXPRESSION "character ROM: [^\n]*apple2_char[.]rom")
endif()

# The CPU matches the machine. $1A is INC A on a 65C02 and a NOP on an NMOS 6502,
# so the Monitor shows which chip ran: LDA #0 / $1A / STA $06 / RTS, then dump $06.
# The original ][ starts in the Monitor, where CALL -151 is only a beep.
foreach(_cpu_case apple2o:00 apple2p:00 apple2e_unenh:00 apple2e:01)
    string(REPLACE ":" ";" _cpu_case "${_cpu_case}")
    list(GET _cpu_case 0 _cpu_rom)
    list(GET _cpu_case 1 _cpu_byte)
    set(_cpu_mode "")
    if(_cpu_rom MATCHES "^apple2e")
        set(_cpu_mode --iie)
    endif()
    if(UNIX AND EXISTS "${CMAKE_SOURCE_DIR}/roms/${_cpu_rom}.rom")
        add_test(NAME headless_cpu_${_cpu_rom}
                 COMMAND pom2_headless ${_cpu_mode} --rom roms/${_cpu_rom}.rom
                         --type "3:CALL -151\\r" --type "4:300:A9 00 1A 85 06 60\\r"
                         --type "5:300G\\r" --type "6:6\\r" --frames 480 --text-dump
                 WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
        set_tests_properties(headless_cpu_${_cpu_rom} PROPERTIES TIMEOUT 120
                             PASS_REGULAR_EXPRESSION "0006- ${_cpu_byte}")
    endif()
endforeach()

# --disk takes a .zip like the GUI's positional (MediaSource.h): it used to
# reach insertDisk raw and be refused by its size. The zip is made here by
# `cmake -E tar --format=zip` around a copy of the tracked DIRTBIKE.dsk, and
# HOME / XDG_DATA_HOME point the media cache into the build tree.
if(UNIX AND EXISTS "${CMAKE_SOURCE_DIR}/roms/apple2.rom"
   AND EXISTS "${CMAKE_SOURCE_DIR}/disks_5.4/DIRTBIKE.dsk")
    set(_hz ${CMAKE_BINARY_DIR}/headless_zip)
    add_test(NAME headless_zip_disk_clean
             COMMAND ${CMAKE_COMMAND} -E remove_directory ${_hz})
    add_test(NAME headless_zip_disk_setup
             COMMAND ${CMAKE_COMMAND} -E make_directory ${_hz}/src ${_hz}/home)
    set_tests_properties(headless_zip_disk_clean PROPERTIES FIXTURES_SETUP headless_zip)
    add_test(NAME headless_zip_disk_copy
             COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_SOURCE_DIR}/disks_5.4/DIRTBIKE.dsk ${_hz}/src/)
    add_test(NAME headless_zip_disk_pack
             COMMAND ${CMAKE_COMMAND} -E tar cf ${_hz}/dirtbike.zip --format=zip DIRTBIKE.dsk
             WORKING_DIRECTORY ${_hz}/src)
    set_tests_properties(headless_zip_disk_setup PROPERTIES FIXTURES_SETUP headless_zip
                         DEPENDS headless_zip_disk_clean)
    set_tests_properties(headless_zip_disk_copy PROPERTIES FIXTURES_SETUP headless_zip
                         DEPENDS headless_zip_disk_setup)
    set_tests_properties(headless_zip_disk_pack PROPERTIES FIXTURES_SETUP headless_zip
                         DEPENDS headless_zip_disk_copy)
    add_test(NAME headless_zip_disk
             COMMAND pom2_headless --disk ${_hz}/dirtbike.zip --frames 60
             WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    set_tests_properties(headless_zip_disk PROPERTIES TIMEOUT 120
                         FIXTURES_REQUIRED headless_zip
                         ENVIRONMENT "HOME=${_hz}/home;XDG_DATA_HOME=${_hz}/home"
                         PASS_REGULAR_EXPRESSION "DIRTBIKE.dsk from the zip -> .*DIRTBIKE.dsk"
                         FAIL_REGULAR_EXPRESSION "insertDisk failed")
endif()

# ─────────────────────────────────────────────────────────────────────────
# Open-Apple / Solid-Apple source arbitration
# ─────────────────────────────────────────────────────────────────────────
# Pins src/AppleKeyLatch.h: $C061/$C062 bit 7 is one wire with two things
# pressing it — the host's Left/Right Alt and the on-screen //e keyboard's
# latches — and the sources must be INDEPENDENT. Regression pinned: the
# keyboard panel republishes its latches every frame and its closed branch
# kept firing for the whole session, so a direct assignment from either side
# stamped the other back to false. Opening the keyboard window once and
# closing it used to disable Left/Right Alt for good (Open-Apple+Ctrl+Reset
# stopped cold-booting), and it read as an emulator fault because Memory ORs
# the paddle buttons into the same case. Header-only and emulator-free.
add_executable(test_apple_key_latch apple_key_latch_test.cpp)
target_include_directories(test_apple_key_latch PRIVATE ${CMAKE_SOURCE_DIR}/src)

add_test(NAME apple_key_latch COMMAND test_apple_key_latch)
set_tests_properties(apple_key_latch PROPERTIES TIMEOUT 5)

# The host mouse buttons as PB0-PB2 (GitHub issue #26) — pins
# src/MousePaddleButtons.h: when they are paddle buttons (off/auto/on, a pad
# plugged in, a captured pointer, a guest that switched the mouse on), that a
# press counts only if it BEGAN on the screen and holds off it, the remap and
# the middle button's capture-toggle job, and that the output reaches the
# game-port side (a ][+ too). Header-only, no windowing stack.
add_executable(test_mouse_paddle_buttons mouse_paddle_buttons_test.cpp)
target_include_directories(test_mouse_paddle_buttons PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME mouse_paddle_buttons COMMAND test_mouse_paddle_buttons)
set_tests_properties(mouse_paddle_buttons PROPERTIES TIMEOUT 5)

# Cards with a picture of their own (CardVideoSource.h): which one the Apple
# II Screen and the Card Monitor panel get when two are plugged, and when the
# Card Monitor tab offers itself. Header-only, with fakes (bug hunt 2026-10-31).
add_executable(test_card_video_source card_video_source_test.cpp)
target_include_directories(test_card_video_source PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME card_video_source COMMAND test_card_video_source)
set_tests_properties(card_video_source PROPERTIES TIMEOUT 5)

# ─────────────────────────────────────────────────────────────────────────
# Parser fuzz smokes (bounded, deterministic, self-contained)
# ─────────────────────────────────────────────────────────────────────────
# The two widest untrusted-input surfaces in POM2: a disk image and a
# snapshot are both "a file the user got from somewhere". Each loader walks a
# structure driven by lengths and offsets that came out of that file, which is
# the classic place to trust a number you shouldn't.
#
# Both harnesses SYNTHESISE their seeds. Not one file under `disks_5.4/`,
# `disks_3.5/` or `hdv/` is tracked by git, so a corpus-reading fuzzer would
# silently test nothing on a fresh clone or in CI — passing for the worst
# possible reason. Both also seed from a VALID container: random bytes are
# rejected at the magic and never reach the walker where the bugs would be.
#
# Fixed seeds keep them deterministic (a failure reproduces exactly, and CI
# does not flake). Both accept `<seed> <iters>` for a longer soak when
# touching a parser:
#
#   ./tests/test_fuzz_disk_image 99 20000
#
# Run them under sanitizers after any change to a loader — that is where they
# earn their keep, since a plain build only catches an outright crash:
#
#   cmake -B build_asan -DCMAKE_CXX_FLAGS="-fsanitize=address,undefined" \
#         -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=address,undefined"
#   cmake --build build_asan -j8 --target test_fuzz_disk_image test_fuzz_snapshot
#   (cd build_asan && ctest -R fuzz_)
#
# Provenance: 72 000 mutants across both surfaces found nothing on 2026-08-20,
# which is the result these pin — the parsers were already right, and the
# point is to keep them that way.
add_executable(test_fuzz_disk_image
    fuzz_disk_image_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
)
target_include_directories(test_fuzz_disk_image PRIVATE ${CMAKE_SOURCE_DIR}/src)

add_test(NAME fuzz_disk_image COMMAND test_fuzz_disk_image)
set_tests_properties(fuzz_disk_image PROPERTIES TIMEOUT 120)

add_executable(test_fuzz_snapshot
    fuzz_snapshot_test.cpp
    ${CMAKE_SOURCE_DIR}/src/MachineSnapshot.cpp
    ${POM2_TEST_CORE_SOURCES}
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
    ${CMAKE_SOURCE_DIR}/src/TranswarpCard.cpp
    ${CMAKE_SOURCE_DIR}/src/M68705P3.cpp
    ${CMAKE_SOURCE_DIR}/src/ClockCard.cpp
    # The golden capture needs a populated machine or the MEX device trailer
    # and the SLOTn sections are all zero-length and the fuzzer mutates
    # lengths with nothing behind them (2026-09-07 R8).
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
)
target_include_directories(test_fuzz_snapshot PRIVATE ${CMAKE_SOURCE_DIR}/src)

add_test(NAME fuzz_snapshot COMMAND test_fuzz_snapshot)
set_tests_properties(fuzz_snapshot PROPERTIES TIMEOUT 120)


# ─── Test timeout policy ────────────────────────────────────────────────────
# Applied ONCE, here, over every test defined above — not per add_test, so it
# cannot drift back out of alignment as tests are added.
#
# Why it exists. 132 of the 189 declared TIMEOUTs were 5 or 10 seconds. That
# was fine at `ctest --parallel 2` (what CI used) and false at anything wider:
# on a 16-core box at `--parallel 8`, diskii_lss_smoke and printer_history both
# blew their budget while taking 0.30 s and 1.24 s when run alone. A gate whose
# greenness depends on the width of the runner is not a gate — it is a coin
# toss that happens to be landing heads, and it fails at exactly the moment
# somebody adds a test or CI moves to a bigger machine.
#
# FLOOR raises every test to a budget that survives a loaded machine. It does
# NOT weaken the gate: these are pass/fail assertions, not benchmarks, so a
# test that needs 30 s instead of 0.3 s is broken either way and the timeout is
# a deadlock backstop, not a performance bound.
#
# SCALE multiplies everything for environments where the whole suite is slower
# by a known factor: sanitizers (ASan+UBSan is 2-5x), an emulated architecture,
# a shared runner. CI's nightly sanitizer job sets it to 6.
set(POM2_TEST_TIMEOUT_FLOOR 30 CACHE STRING
    "Minimum ctest TIMEOUT in seconds, applied to every POM2 test")
set(POM2_TEST_TIMEOUT_SCALE 1 CACHE STRING
    "Integer multiplier applied to every ctest TIMEOUT (sanitizers: 6)")

if(NOT POM2_TEST_TIMEOUT_SCALE MATCHES "^[1-9][0-9]*$")
    message(FATAL_ERROR
        "POM2_TEST_TIMEOUT_SCALE must be a positive integer, got "
        "'${POM2_TEST_TIMEOUT_SCALE}'")
endif()

# The coverage job runs an unoptimised, instrumented build: its worst test
# took 476 s against a TIMEOUT of 180. Only the ctest backstop grows; the
# bounds inside the tests keep POM2_TEST_TIMEOUT_SCALE.
set(POM2_CTEST_TIMEOUT_SCALE ${POM2_TEST_TIMEOUT_SCALE})
if(POM2_COVERAGE)
    math(EXPR POM2_CTEST_TIMEOUT_SCALE "${POM2_TEST_TIMEOUT_SCALE} * 4")
endif()

# The floor/scale sweep itself lives at the END of this file, next to the
# SKIP_RETURN_CODE sweep: a test declared below this point used to keep its own
# TIMEOUT (mockingboard_t1_irq_phase, added 2026-09-02 with TIMEOUT 5, timed
# out at -j8 on 2026-09-07 while clearing in 0.02 s alone). A directory-wide
# sweep is only directory-wide if nothing is added after it.

# Tests whose assertions are about ELAPSED WALL-CLOCK TIME — a bounded wait, a
# poll deadline, a timeout that must fire — plus ai_control_server_smoke, which
# runs a real EmulationController worker thread behind its HTTP deadlines.
# (It no longer binds a fixed port: it asks the kernel for an ephemeral one,
# so the old "needs port 36502 to itself" reason is gone; the deadlines are
# not.) None of them can be made robust by a bigger budget — they measure the
# very thing contention distorts. ctest runs a RUN_SERIAL test with nothing
# else in flight, which is the only property that actually holds for them.
# They are short, so the cost to total suite time is small.
set(POM2_WALLCLOCK_TESTS
    ai_control_server_smoke
    ai_mouse_hle_probe
    child_process
    display_dirty_skip
    fujinet_card
    fujinet_net_device
    prodos_decode_safety
    rewind_transport
    serial_port
    sp_over_slip_link
    tnfs_client
    tnfs_client_hostile
    w5100_udp_recv
    # Added 2026-11-06 (bug hunt 2026-11-01 round 2, test quality #3): eight
    # that had come to assert wall clock since the list was written — the
    # autosave deadlines, the lock-hold budget, the serial and TCP transports,
    # the resolver's TTL, the ACIA's baud-rate credit, the LISTEN probe bound.
    block_autosave
    floppy_autosave
    storage_lock_budget
    sp_serial_transport
    ssc_tcp_transport
    uthernet2_w5100_smoke
    w5100_name_resolver
    ssc_acia_smoke
    # Added q10 2026-12-23: two bounded-work assertions (assert(ms < 100)) with
    # no TestTimeScale, so parallel load on a busy runner made the margin thin.
    paint_font
    # Added 2026-12-29: transfer deadlines, close and lock waits, a catch-up
    # budget, a job stopped at its time budget.
    socket_compat
    ssc_keyboard_bridge
    diskii_write_window
    media_file_lock
    cassette_hostile
    postscript_render
)
# Registered above on some platforms only (POSIX, Python, pom2_adt).
foreach(_pom2_t IN ITEMS adt_disk_transfer libretro_preview)
    if(TEST ${_pom2_t})
        list(APPEND POM2_WALLCLOCK_TESTS ${_pom2_t})
    endif()
endforeach()
# Applied at the END of this file (with the TIMEOUT sweep): half of the
# names above are declared below this point, and `if(TEST ...)` only sees a
# test that already exists.

# ─── Host-policy coordinators ───────────────────────────────────────────
# Ported from refactor/core-boundaries-and-coordinators. The coordinators are
# renderer-free value/command boundaries over SlotBus + EmulationController —
# they take no MainWindow dependency, which is why they cross the v0.8.5 panel
# decomposition unchanged and their tests come with them.
#
# These link pom2_core_test (the assertion-enabled core archive) per target
# rather than at directory scope, so the 197 pre-existing tests keep the
# explicit source bundles they were written with.
if(TARGET pom2_core_test)
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/Pom2Test.cmake)

# The colour burst per scanline (ColourBurst.h, the Apple's side) and the
# monitor models that answer it (BurstMonitor.h): synthetic TEXT edges.
pom2_add_headless_test(test_colour_burst
    NAME colour_burst TIMEOUT 10 PORTABLE
    SOURCES colour_burst_test.cpp
    LINK_LIBRARIES pom2_core_test)
# The PAL //e's colour encoder (PalColourEncoder.h): the palette it gives.
pom2_add_headless_test(test_pal_colour_encoder
    NAME pal_colour_encoder TIMEOUT 10 PORTABLE
    SOURCES pal_colour_encoder_test.cpp
    LINK_LIBRARIES pom2_core_test)
# The same through every colour pipeline, driven by a beam-raced 6502 loop of
# the test's own (TEXT thrown and cleared in HBL), PAL and NTSC.
pom2_add_headless_test(test_colour_burst_pipelines
    NAME colour_burst_pipelines TIMEOUT 30 PORTABLE
    SOURCES colour_burst_pipelines_test.cpp
    LINK_LIBRARIES pom2_core_test)
# The CRT Settings knobs the renderer reads (hue, sharpness, the PAL delay
# line, crisp TEXT, crisp MIXED text), each rendered at two values on every
# display mode, NTSC and PAL //e, against CrtPanelPolicy.h: a control the
# window shows must change the picture, one it hides must not.
pom2_add_headless_test(test_crt_panel_wiring
    NAME crt_panel_wiring TIMEOUT 30 PORTABLE
    SOURCES crt_panel_wiring_test.cpp
    LINK_LIBRARIES pom2_core_test)

pom2_add_headless_test(test_snesmax_card
    NAME snesmax_card TIMEOUT 20 PORTABLE
    SOURCES snesmax_card_test.cpp
    LINK_LIBRARIES pom2_core_test)

# ─── Passport MIDI: MC6840 + MC6850 + the host side (passport_midi_test.cpp)
# The host MIDI port is the null backend here: the test records a .mid and
# never opens a real output.
pom2_add_headless_test(test_passport_midi
    NAME passport_midi TIMEOUT 20 PORTABLE
    SOURCES passport_midi_test.cpp
            ${CMAKE_SOURCE_DIR}/src/MidiOutputCoordinator.cpp
            ${CMAKE_SOURCE_DIR}/src/HostMidiPort_null.cpp
    LINK_LIBRARIES pom2_core_test)

pom2_add_headless_test(test_printer_coordinator
    NAME printer_coordinator TIMEOUT 20
    SOURCES printer_coordinator_test.cpp
    LINK_LIBRARIES pom2_core_test)

# The ImageWriter II's side of the serial cable (2026-12-09): DTR busy/ready
# and XON/XOFF at the Technical Reference's thresholds, and the ESC ? answer,
# through a Super Serial Card and a //c printer port.
pom2_add_headless_test(test_imagewriter_serial
    NAME imagewriter_serial TIMEOUT 20
    SOURCES imagewriter_serial_test.cpp
    LINK_LIBRARIES pom2_core_test)

# ─── Apple Parallel Interface + the 1981 Grappler, with their ROMs ────────
pom2_add_headless_test(test_parallel_cards
    NAME parallel_cards TIMEOUT 60
    SOURCES parallel_cards_test.cpp
    LINK_LIBRARIES pom2_core_test)

# ─── Apple II Memory Expansion Card ("Slinky") ───────────────────────────
# MAME a2memexp registers, then the real 341-0344A firmware serving ProDOS
# STATUS / WRITE / READ through its $CnFF driver entry. Skips without the ROM.
pom2_add_headless_test(test_slinky_card
    NAME slinky_card TIMEOUT 30
    SOURCES slinky_card_test.cpp
    LINK_LIBRARIES pom2_core_test)
set_tests_properties(slinky_card PROPERTIES
                     WORKING_DIRECTORY ${CMAKE_SOURCE_DIR} SKIP_RETURN_CODE 77)

# ─── S.A.M. 8-bit DAC card ───────────────────────────────────────────────
# MAME DAC_8BIT_R2R levels, cycle-stamped writes reconstructed at the right
# output sample (offline, 10 CPU cycles per sample), and the bus path.
pom2_add_headless_test(test_sam_card
    NAME sam_card TIMEOUT 20
    SOURCES sam_card_test.cpp
    LINK_LIBRARIES pom2_core_test)

# The MEGA Audio's four-DAC S.A.M. (SamCard::Variant::MegaAudio, catalog
# megaaudio_sam): four independent voices at $C0n0-$C0n3, the $C0n4-$C0nF
# mirror, a one-DAC S.A.M. program still sounding, the L/R/L/R
# placement, its latches through a snapshot and a session.
pom2_add_headless_test(test_sam_megaaudio
    NAME sam_megaaudio TIMEOUT 30
    SOURCES sam_megaaudio_test.cpp
    LINK_LIBRARIES pom2_core_test)

# The A.L.F. Apple Music II (AlfMusicCard, Sn76489.h, Sn76489Synth.h): the
# $C0n0-$C0n2 decode, the latch/data protocol and its edge cases, tone pitch
# at the card's clock on NTSC and PAL and under an accelerator, the 2 dB
# attenuator, the SN76489 noise register bit for bit, stereo routing, and
# the card through a snapshot and a session. Hand-written register
# sequences only: no disk, no ROM.
pom2_add_headless_test(test_alf_music_card
    NAME alf_music_card TIMEOUT 30
    SOURCES alf_music_card_test.cpp
    LINK_LIBRARIES pom2_core_test)

# The Mountain Computer MusicSystem (MountainMusicSystem, MusicSystemAudio):
# the manual's register table, the double enable, the half-speed 6502, the
# unacknowledged interrupt, pitch and sides, snapshot and session. No disk.
pom2_add_headless_test(test_mountain_musicsystem
    NAME mountain_musicsystem TIMEOUT 30
    SOURCES mountain_musicsystem_test.cpp
    LINK_LIBRARIES pom2_core_test)

# Manual check: boot a MusicSystem or alphaSyntauri disk (none is in the
# repository) with the pair in slots 4-5 and write its sound to a WAV.
add_executable(musicsystem_probe EXCLUDE_FROM_ALL musicsystem_probe.cpp)
target_include_directories(musicsystem_probe PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(musicsystem_probe PRIVATE pom2_core_test)

# Unmodified upstream regression plus POM2 PCM/bus differential coverage.
add_executable(test_mea8000_upstream
    ${CMAKE_SOURCE_DIR}/third_party/porteparole-mea8000/tests/TestMea8000.cpp)
target_include_directories(test_mea8000_upstream PRIVATE
    ${CMAKE_SOURCE_DIR}/third_party/porteparole-mea8000/src)
add_test(NAME mea8000_upstream COMMAND test_mea8000_upstream)
set_tests_properties(mea8000_upstream PROPERTIES TIMEOUT 30)
pom2_add_headless_test(test_mea8000_snapshot_validation
    NAME mea8000_snapshot_validation TIMEOUT 20
    SOURCES mea8000_snapshot_validation_test.cpp
    LINK_LIBRARIES pom2_core_test)
pom2_add_headless_test(test_porte_parole_reference
    NAME porte_parole_reference TIMEOUT 30
    SOURCES porte_parole_reference_test.cpp
    LINK_LIBRARIES pom2_core_test)

pom2_add_headless_test(test_porte_parole_card
    NAME porte_parole_card TIMEOUT 30
    SOURCES porte_parole_card_test.cpp
    LINK_LIBRARIES pom2_core_test)

# The host-pacing law (HostPacing.h, owner's ruling 2026-11-30): under the
# speed menu's k every sound source is its x1 output played k times faster —
# pitch AND tempo — the Mockingboard, the Phasor, the speaker, the S.A.M.,
# the A.L.F., the Echo's SSI263, the Porte Parole and the Echo+; under an
# accelerator nothing moves; at x1 two clocks render what one renders. And
# the SSC's idle transmit interrupt keeps the guest's baud at x2.
pom2_add_headless_test(test_host_pacing_law
    NAME host_pacing_law TIMEOUT 60
    SOURCES host_pacing_law_test.cpp
    LINK_LIBRARIES pom2_core_test)

# Manual check: boot Ediciel's own Porte Parole disk (not in the repository)
# with the card in slot 4, type, and write the card's audio to a WAV.
add_executable(porte_parole_probe EXCLUDE_FROM_ALL porte_parole_probe.cpp)
target_include_directories(porte_parole_probe PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(porte_parole_probe PRIVATE pom2_core_test)

# Undocumented NMOS opcodes touch the bus at the documented opcode's cycle
# (bug hunt 2026-10-27).
pom2_add_headless_test(test_m6502_undoc_access_timing
    NAME m6502_undoc_access_timing TIMEOUT 20
    SOURCES m6502_undoc_access_timing_test.cpp
    LINK_LIBRARIES pom2_core_test)

# An /NMI that falls in a BRK or an IRQ's entry, clock by clock, against a
# real NMOS part's results (2026-12-12).
pom2_add_headless_test(test_m6502_nmi_timing
    NAME m6502_nmi_timing TIMEOUT 20
    SOURCES m6502_nmi_timing_test.cpp
    LINK_LIBRARIES pom2_core_test)

# ─── Zip Chip (CPU-socket accelerator) ───────────────────────────────────
# MAME apple2e.cpp's Zip registers through a real controller on a //e:
# lock/unlock, AN passthrough, speed in the frame budget, slot slow-down.
pom2_add_headless_test(test_zip_chip
    NAME zip_chip TIMEOUT 30
    SOURCES zip_chip_test.cpp
    LINK_LIBRARIES pom2_core_test)

# The Zip Chip in a ][+, booting a copied DOS 3.3 disk with Apple's Disk II
# PROMs and with POM2's own; exits 77 without the ][+ ROM or the test media.
pom2_add_headless_test(test_zip_chip_apple2_boot
    NAME zip_chip_apple2_boot TIMEOUT 120
    SOURCES zip_chip_apple2_boot_test.cpp
    LINK_LIBRARIES pom2_core_test)

# The Zip Chip in a plain //c, through the SDK as the libretro core seats it:
# the //c ROM boots a copied DOS 3.3 disk, then the chip's registers are
# driven by the 6502; exits 77 without the //c ROM or the test media.
add_executable(test_zip_chip_iic_boot zip_chip_iic_boot_test.cpp)
target_link_libraries(test_zip_chip_iic_boot PRIVATE POM2::core)
add_test(NAME zip_chip_iic_boot COMMAND test_zip_chip_iic_boot WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(zip_chip_iic_boot PROPERTIES TIMEOUT 180 SKIP_RETURN_CODE 77)

# ─── FASTChip //e (the other CPU-socket accelerator) ─────────────────────
# Its User's Guide registers through a real controller on a //e: the
# unlock, the speed table, the manual's routines run by the 6502.
pom2_add_headless_test(test_fast_chip
    NAME fast_chip TIMEOUT 30
    SOURCES fast_chip_test.cpp
    LINK_LIBRARIES pom2_core_test)

# The //c Plus's built-in accelerator, driven by its own ROM: 4 MHz after a
# reset, 1 MHz with Esc held through it.
pom2_add_headless_test(test_iicplus_accelerator
    NAME iicplus_accelerator TIMEOUT 60
    SOURCES iicplus_accelerator_test.cpp
    LINK_LIBRARIES pom2_core_test)

# ─── Printer-detection toolkit: options, access log, PNG render ──────────
pom2_add_headless_test(test_printer_detection
    NAME printer_detection TIMEOUT 30
    SOURCES printer_detection_test.cpp
    LINK_LIBRARIES pom2_core_test)

# ─── Grappler+: SELECT / PAPER EMPTY / no printer, through firmware 3.1 ───
pom2_add_headless_test(test_grappler_printer_state
    NAME grappler_printer_state TIMEOUT 60
    SOURCES grappler_printer_state_test.cpp
    LINK_LIBRARIES pom2_core_test)

# ─── Super Serial Card: Apple's EPROM + the SW1:5-6 mode switches ─────────
pom2_add_headless_test(test_ssc_firmware
    NAME ssc_firmware TIMEOUT 180
    SOURCES ssc_firmware_test.cpp
    LINK_LIBRARIES pom2_core_test)

# ─── Slot-card snapshot contract, every card in the catalog (TODO G5-2) ──
# ─── The IWM releases a 3.5" drive the hub has deselected ────────────────
# ─── The device clock is the machine's, not the standard's ────────────────
pom2_add_headless_test(test_device_clock_fanout
    NAME device_clock_fanout TIMEOUT 20
    SOURCES device_clock_fanout_test.cpp
    LINK_LIBRARIES pom2_core_test)

pom2_add_headless_test(test_iwm_underrun_diagnostic
    NAME iwm_underrun_diagnostic TIMEOUT 20
    SOURCES iwm_underrun_diagnostic_test.cpp
    LINK_LIBRARIES pom2_core_test)

pom2_add_headless_test(test_floppy_latch_events
    NAME floppy_latch_events TIMEOUT 20
    SOURCES floppy_latch_events_test.cpp
    LINK_LIBRARIES pom2_core_test)

pom2_add_headless_test(test_iwm_stale_sony
    NAME iwm_stale_sony TIMEOUT 30
    SOURCES iwm_stale_sony_test.cpp
    LINK_LIBRARIES pom2_core_test)

# A //c+ Ctrl-Reset keeps the Sony mechanisms and the IWM's routing.
pom2_add_headless_test(test_smartport_hub_warm_reset
    NAME smartport_hub_warm_reset TIMEOUT 30
    SOURCES smartport_hub_warm_reset_test.cpp
    LINK_LIBRARIES pom2_core_test)

# A profile switch, step by step, through pom2::switchProfile (TODO G5-6).
pom2_add_headless_test(test_profile_switch
    NAME profile_switch TIMEOUT 60
    SOURCES profile_switch_test.cpp
    LINK_LIBRARIES pom2_core_test)
set_tests_properties(profile_switch PROPERTIES WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

# The 3.5" platter's RPM against the standard's crystal clock (TODO G5-3).
pom2_add_headless_test(test_device_standard_clock
    NAME device_standard_clock TIMEOUT 30
    SOURCES device_standard_clock_test.cpp
    LINK_LIBRARIES pom2_core_test)

pom2_add_headless_test(test_card_snapshot_contract
    NAME card_snapshot_contract TIMEOUT 60
    SOURCES card_snapshot_contract_test.cpp
    LINK_LIBRARIES pom2_core_test)
# The factory-built half needs the shipped firmware dumps.
set_tests_properties(card_snapshot_contract PROPERTIES
                     WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

# Which accesses make a card let go of $C800-$CFFF: the convention ($CFFF,
# RESET keeps it — Apple's Fig. 8) and the four cards whose schematics say
# otherwise (SSC, Grappler, Grappler+, Liron, CFFA 2.0). The ROM half reads
# the dumps when they are present.
pom2_add_headless_test(test_c800_release
    NAME c800_release TIMEOUT 20
    SOURCES c800_release_test.cpp
    LINK_LIBRARIES pom2_core_test)
set_tests_properties(c800_release PROPERTIES
                     WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

pom2_add_headless_test(test_storage_deferred_diversion
    NAME storage_deferred_diversion TIMEOUT 90
    SOURCES storage_deferred_diversion_test.cpp
    LINK_LIBRARIES pom2_core_test)

pom2_add_headless_test(test_storage_folder_eject_race
    NAME storage_folder_eject_race TIMEOUT 20
    SOURCES storage_folder_eject_race_test.cpp
    LINK_LIBRARIES pom2_core_test)

pom2_add_headless_test(test_storage_bay_settings
    NAME storage_bay_settings TIMEOUT 20
    SOURCES storage_bay_settings_test.cpp
    LINK_LIBRARIES pom2_core_test)

pom2_add_headless_test(test_storage_coordinator
    NAME storage_coordinator TIMEOUT 20
    SOURCES storage_coordinator_test.cpp
    LINK_LIBRARIES pom2_core_test
    COMPILE_DEFINITIONS POM2_TEST_SOURCE_DIR="${CMAKE_SOURCE_DIR}")

# One folder, one bay (MED-1): a host folder served into two bays wrote each
# bay's view back over the other; the mount refuses the second.
pom2_add_headless_test(test_host_folder_one_bay
    NAME host_folder_one_bay TIMEOUT 20
    SOURCES host_folder_one_bay_test.cpp
    LINK_LIBRARIES pom2_core_test)

# The host-folder sync: a host file POM2 did not write is never overwritten,
# and nothing reaches the folder until its tick is set.
pom2_add_headless_test(test_prodos_host_sync
    NAME prodos_host_sync TIMEOUT 20
    SOURCES prodos_host_sync_test.cpp
    LINK_LIBRARIES pom2_core_test)

# One image, one writer (2026-12-04): a file the ADTPro Server window's ADT
# server serves (ServedMediaFiles.h) is refused to every drive, and a restore
# that took one back empties that drive. The claim itself: `adt_server`.
pom2_add_headless_test(test_served_media_mount
    NAME served_media_mount TIMEOUT 20
    SOURCES served_media_mount_test.cpp
    LINK_LIBRARIES pom2_core_test)

# The Disk Commander writes over a host file only if no drive, no ADTPro
# server (this process's or another's) holds it, and a typed Save as PNG path
# never replaces (bug hunt 2026-12-22).
pom2_add_headless_test(test_commander_media_guard
    NAME commander_media_guard TIMEOUT 20
    SOURCES commander_media_guard_test.cpp
    LINK_LIBRARIES pom2_core_test)

# A persisted media path that no longer resolves is warned about by EVERY
# card kind (bug hunt #15): the Disk II, HDV and CFFA restore branches used
# to skip the mount silently, and persistSessionSettings then erased the key.
pom2_add_headless_test(test_storage_restore_missing_path
    NAME storage_restore_missing_path TIMEOUT 20
    SOURCES storage_restore_missing_path_test.cpp
    LINK_LIBRARIES pom2_core_test)

# Log lines cannot be forged or turned into terminal escapes by an untrusted
# string (a path out of state.cfg, a filename off the host FS) — bug hunt #15.
add_executable(test_log_escape_sanitize log_escape_sanitize_test.cpp)
target_include_directories(test_log_escape_sanitize PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME log_escape_sanitize COMMAND test_log_escape_sanitize)
set_tests_properties(log_escape_sanitize PROPERTIES TIMEOUT 10)

# The lock rule, measured (bug hunt #11): a contender thread samples
# lockState() latency while each of the three formerly-locked write-backs runs.
pom2_add_headless_test(test_storage_lock_budget
    NAME storage_lock_budget TIMEOUT 300
    SOURCES storage_lock_budget_test.cpp
    LINK_LIBRARIES pom2_core_test)
set_tests_properties(storage_lock_budget PROPERTIES RUN_SERIAL TRUE LABELS slow)

# Controller run-control races (bug hunt #11): dead worker reaped, Step
# retirement vs Run, Stop cancels queued steps, bootFromSlot un-suspends audio.
pom2_add_headless_test(test_controller_mode_races
    NAME controller_mode_races TIMEOUT 300
    SOURCES controller_mode_races_test.cpp
    LINK_LIBRARIES pom2_core_test)
set_tests_properties(controller_mode_races PROPERTIES RUN_SERIAL TRUE LABELS slow)

# The notch is on the disk (MediaNotch.h): per disk, follows the disk, live
# through setMediaNotch, and the legacy per-card key migrates to it once.
pom2_add_headless_test(test_media_notch
    NAME media_notch TIMEOUT 60
    SOURCES media_notch_test.cpp
    LINK_LIBRARIES pom2_core_test)

pom2_add_headless_test(test_drive_rack_media
    NAME drive_rack_media TIMEOUT 20
    SOURCES drive_rack_media_test.cpp
    LINK_LIBRARIES pom2_core_test)

# Known defects of a pinned ROM dump are put right in memory, on that exact
# dump only (RomErrata.h): the ][+ dump's $FF59 IRQ/BRK vector.
pom2_add_headless_test(test_rom_errata
    NAME rom_errata TIMEOUT 10
    SOURCES rom_errata_test.cpp
    LINK_LIBRARIES pom2_core_test)
set_tests_properties(rom_errata PROPERTIES
                     WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
                     LABELS rom)

# Every ROM-driven card takes its real ROM path when the dumps are present
# (TODO G5-15). `ctest -L rom` runs the ROM-level checks on their own.
pom2_add_headless_test(test_rom_path_taken
    NAME rom_path_taken TIMEOUT 30
    SOURCES rom_path_taken_test.cpp
    LINK_LIBRARIES pom2_core_test)
set_tests_properties(rom_path_taken PROPERTIES
                     WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
                     LABELS rom)

# A host 3.5" eject waits for a firmware eject still being saved: a failed
# commit must find the medium to hand its writes back to.
pom2_add_headless_test(test_disk35_eject_pending
    NAME disk35_eject_pending TIMEOUT 30
    SOURCES disk35_eject_pending_test.cpp
    LINK_LIBRARIES pom2_core_test)
set_tests_properties(disk35_eject_pending PROPERTIES SKIP_RETURN_CODE 77)

# The on-board 3.5" bays' two data-loss paths (bug hunt 2026-10-06): a
# re-insert under another spelling of the same path must not install the
# pre-flush image, and an eject must not drop a block written while its
# commit ran unlocked.
pom2_add_headless_test(test_disk35_remount
    NAME disk35_remount TIMEOUT 60
    SOURCES disk35_remount_test.cpp
    LINK_LIBRARIES pom2_core_test)

# One contract across DiskImage / Disk35Image / Block512Backing and the
# SmartPort units that wrap the last two. Where a path diverges on purpose
# (Block512 does not fold write-back into isWriteProtected) the test
# states the divergence.
pom2_add_headless_test(test_media_contract
    NAME media_contract TIMEOUT 30 PORTABLE
    SOURCES media_contract_test.cpp
    LINK_LIBRARIES pom2_core_test)

# Eight SmartPort units enumerated by ProDOS 8 2.4+ (A2retroNET's shape),
# and two by default. Boots A2DeskTop's 800K image off unit 0 with seven
# synthesised volumes behind it and reads DEVLST.
pom2_add_headless_test(test_smartport_eight_units
    NAME smartport_eight_units TIMEOUT 120
    SOURCES smartport_eight_units_test.cpp
    LINK_LIBRARIES pom2_core_test)

pom2_add_headless_test(test_smartport_profile_read
    NAME smartport_profile_read TIMEOUT 240
    SOURCES smartport_profile_read_test.cpp
    LINK_LIBRARIES pom2_core_test)
set_tests_properties(smartport_profile_read PROPERTIES LABELS slow SKIP_RETURN_CODE 77
                     WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(smartport_eight_units PROPERTIES LABELS slow SKIP_RETURN_CODE 77
                     WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

# Six SmartPort units behind the //c's rear port: the bus responder grew
# from four to eight, and the //c firmware + ProDOS 2.4.3 enumerate them.
pom2_add_headless_test(test_iic_smartport_six_units
    NAME iic_smartport_six_units TIMEOUT 240
    SOURCES iic_smartport_six_units_test.cpp
    LINK_LIBRARIES pom2_core_test)
set_tests_properties(iic_smartport_six_units PROPERTIES LABELS slow SKIP_RETURN_CODE 77
                     WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

# The sound cards' cycle-stamped queue: FIFO semantics, and no allocation
# after construction — it is spliced on the realtime audio thread.
pom2_add_headless_test(test_ay_event_ring
    NAME ay_event_ring TIMEOUT 30
    SOURCES ay_event_ring_test.cpp
    LINK_LIBRARIES pom2_core_test)

# The Mockingboard 4c on a //c's internal expansion connector: DIGIDREAM
# ("SPECIAL IIc/MB4C") boots and finds it, and says "KO" without it.
pom2_add_headless_test(test_iic_mockingboard_4c
    NAME iic_mockingboard_4c TIMEOUT 240
    SOURCES iic_mockingboard_4c_test.cpp
    LINK_LIBRARIES pom2_core_test)
set_tests_properties(iic_mockingboard_4c PROPERTIES LABELS slow SKIP_RETURN_CODE 77
                     WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

# Bug hunt #19: there is ONE mix law. `Pom2Core::pullAudio` — the public
# integration API — used to hand-roll a second mixer with no pan, master gain,
# mute, mono, suspend or meters, and only one sound card.
pom2_add_headless_test(test_audio_mix_law
    NAME audio_mix_law TIMEOUT 30
    SOURCES audio_mix_law_test.cpp
    LINK_LIBRARIES pom2_core_test)

# The Slot Configuration window is built from the machine's own connector
# inventory: a //c exposes no expansion slot at all, a II+ no internal header.
pom2_add_headless_test(test_slot_connectors
    NAME slot_connectors TIMEOUT 10 PORTABLE
    SOURCES slot_connectors_test.cpp
    LINK_LIBRARIES pom2_core_test)

# The Page Monitor's rules (hgrpaint/PageMonitor.h, 2026-11-29): the page
# list it shares with the Paint editor, the owner's defaults (split, the page
# on screen beside the page not displayed), what a pane follows, and the
# settings form with its fallbacks. Header-only + scannedVideoPage.
pom2_add_headless_test(test_page_monitor_policy
    NAME page_monitor_policy TIMEOUT 10 PORTABLE
    SOURCES page_monitor_policy_test.cpp ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrPaintModel.cpp)

# The Disk Inspector's "Formats" picture (DiskFormatMap.h): what a stock
# DOS 3.3 RWTS reads of a 5.25" track — standard images throughout, damaged,
# non-standard and invalid slices, the orange raster.
pom2_add_headless_test(test_disk_format_map
    NAME disk_format_map TIMEOUT 20 PORTABLE
    SOURCES disk_format_map_test.cpp ${CMAKE_SOURCE_DIR}/src/DiskFormatMap.cpp
    LINK_LIBRARIES pom2_core_test)

# The Disk Inspector's head trail and block map (HeadTrail.h, DiskInspectorView).
pom2_add_headless_test(test_disk_head_trail
    NAME disk_head_trail TIMEOUT 20 PORTABLE
    SOURCES disk_head_trail_test.cpp ${CMAKE_SOURCE_DIR}/src/diskinspector/DiskInspectorView.cpp
            ${CMAKE_SOURCE_DIR}/src/BlockVolumeMap.cpp ${CMAKE_SOURCE_DIR}/src/ProDOSDiskFs.cpp
            ${CMAKE_SOURCE_DIR}/src/DiskSurface35.cpp
    LINK_LIBRARIES pom2_core_test)

# The Disk Inspector over a real machine (DiskInspectorDevices::gather, once
# a frame): DIX on a //e's smartport35 card (launch restore and two-phase
# mount), ProDOS booted from an HDV, a //c Plus booting its internal Sony.
# Trails fresh, heads where they belong, block maps lit only while shown,
# "Drive in use" following the device read. Needs the test media.
pom2_add_headless_test(test_disk_inspector_devices
    NAME disk_inspector_devices TIMEOUT 120
    SOURCES disk_inspector_devices_test.cpp ${CMAKE_SOURCE_DIR}/src/DiskInspectorDevices.cpp
            ${CMAKE_SOURCE_DIR}/src/diskinspector/DiskInspectorView.cpp ${CMAKE_SOURCE_DIR}/src/BlockVolumeMap.cpp
            ${CMAKE_SOURCE_DIR}/src/DiskSurface35.cpp
    LINK_LIBRARIES pom2_core_test)

# The Text editor's model (textpaint/): page cells and screen holes, ASCII <->
# screen codes, the codes a character set allows, the picture converter.
pom2_add_headless_test(test_text_art
    NAME text_art TIMEOUT 10 PORTABLE
    SOURCES text_art_test.cpp ${CMAKE_SOURCE_DIR}/src/textpaint/TextArt.cpp)

# The Text editor itself, driven through a real ImGui context with no backend
# (no GL, no window) and a fake host: keys in its own modals reach nothing,
# a key that wrote nothing starts no typing run, a hidden tab keeps its page
# and undo history while a true open follows the screen, Ctrl+V ends the
# typing, a key mid-drag is ignored, stale status lines go (review of
# 2026-12-05). The picture loader also runs against the real decoder.
pom2_add_headless_test(test_text_editor_keys
    NAME text_editor_keys TIMEOUT 15 PORTABLE
    SOURCES text_editor_keys_test.cpp
            ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrImageDecode.cpp
            ${CMAKE_SOURCE_DIR}/src/textpaint/TextArt.cpp
            ${CMAKE_SOURCE_DIR}/src/textpaint/TextEditor.cpp
            ${CMAKE_SOURCE_DIR}/src/textpaint/TextEditor_Import.cpp
            ${CMAKE_SOURCE_DIR}/src/textpaint/TextEditor_Layout.cpp
            ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrPaintModel.cpp
            ${IMGUI_DIR}/imgui.cpp
            ${IMGUI_DIR}/imgui_draw.cpp
            ${IMGUI_DIR}/imgui_tables.cpp
            ${IMGUI_DIR}/imgui_widgets.cpp
    INCLUDE_DIRECTORIES ${CMAKE_SOURCE_DIR}/src/hgrpaint ${IMGUI_DIR})

# The Paint and Text editors never change what the running machine shows
# (Grouik's report of 2026-12-22): from four program displays, every page of
# the Paint editor's row, a sprite sent from the Sprite editor, every page and
# width of the Text editor's leave every display switch, every status read
# and an input recording alone; the opt-in "Keep this page on screen" gives
# the PROGRAM's display back when it lets go (untick, window hidden, the other
# editor), and writes nothing after a reset or while the machine is stopped.
# Over a real EmulationController, through PaintDisplayHold.h — the code
# Pom2HgrPaintHost runs (that class links GL: paint_ui_probe covers it).
pom2_add_headless_test(test_paint_editor_display
    NAME paint_editor_display TIMEOUT 30 PORTABLE
    SOURCES paint_editor_display_test.cpp
            ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrPaintEditor.cpp
            ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrPaintEditor_Dialogs.cpp
            ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrPaintEditor_Layout.cpp
            ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrPaintEditor_Text.cpp
            ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrPaintEditor_Magnifier.cpp
            ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrPaintEditor_Pattern.cpp
            ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrPaintEditor_Font.cpp
            ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrPaintModel.cpp
            ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrConvert.cpp
            ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrImageDecode.cpp
            ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrFont.cpp
            ${CMAKE_SOURCE_DIR}/src/hgrpaint/Cam16.cpp
            ${CMAKE_SOURCE_DIR}/src/hgrpaint/DhgrNtsc8Palette.cpp
            ${CMAKE_SOURCE_DIR}/src/hgrpaint/FontLibrary.cpp
            ${CMAKE_SOURCE_DIR}/src/hgrpaint/PaintFont.cpp
            ${CMAKE_SOURCE_DIR}/src/hgrpaint/TrueTypeFace.cpp
            ${CMAKE_SOURCE_DIR}/src/textpaint/TextArt.cpp
            ${CMAKE_SOURCE_DIR}/src/textpaint/TextEditor.cpp
            ${CMAKE_SOURCE_DIR}/src/textpaint/TextEditor_Import.cpp
            ${CMAKE_SOURCE_DIR}/src/textpaint/TextEditor_Layout.cpp
            ${IMGUI_DIR}/imgui.cpp
            ${IMGUI_DIR}/imgui_draw.cpp
            ${IMGUI_DIR}/imgui_tables.cpp
            ${IMGUI_DIR}/imgui_widgets.cpp
    INCLUDE_DIRECTORIES ${CMAKE_SOURCE_DIR}/src/hgrpaint ${IMGUI_DIR}
    LINK_LIBRARIES pom2_core_test)

# Display ▸ Graphics card and Devices ▸ Z80 / CP/M cards (2026-11-28) are
# shortcuts onto the slot plan: what each machine is offered, which slot a
# click takes, that an occupied slot is never taken without asking — and that
# every plug the menu offers survives SlotConfigurationCoordinator::resolve.
pom2_add_headless_test(test_card_shortcut_menu
    NAME card_shortcut_menu TIMEOUT 10 PORTABLE
    SOURCES card_shortcut_menu_test.cpp ${CMAKE_SOURCE_DIR}/src/cardshortcuts/CardShortcutMenu.cpp
    LINK_LIBRARIES pom2_core_test)

pom2_add_headless_test(test_card_shortcut_ui
    NAME card_shortcut_ui TIMEOUT 15
    SOURCES card_shortcut_ui_test.cpp
            ${CMAKE_SOURCE_DIR}/src/cardshortcuts/CardShortcutMenu.cpp
            ${CMAKE_SOURCE_DIR}/src/cardshortcuts/CardShortcuts_ImGui.cpp
            ${CMAKE_SOURCE_DIR}/src/Pom2Theme.cpp
            ${IMGUI_DIR}/imgui.cpp
            ${IMGUI_DIR}/imgui_draw.cpp
            ${IMGUI_DIR}/imgui_tables.cpp
            ${IMGUI_DIR}/imgui_widgets.cpp
    INCLUDE_DIRECTORIES ${IMGUI_DIR}
    LINK_LIBRARIES pom2_core_test)

# The Speaker SFX editor's bank asks before it replaces unsaved work.
pom2_add_headless_test(test_sfx_editor_ui
    NAME sfx_editor_ui TIMEOUT 15
    SOURCES sfx_editor_ui_test.cpp
            ${CMAKE_SOURCE_DIR}/src/sfxbeep/SfxEditor.cpp
            ${CMAKE_SOURCE_DIR}/src/sfxbeep/SfxModel.cpp
            ${CMAKE_SOURCE_DIR}/src/sfxbeep/SfxAsmExport.cpp
            ${IMGUI_DIR}/imgui.cpp
            ${IMGUI_DIR}/imgui_draw.cpp
            ${IMGUI_DIR}/imgui_tables.cpp
            ${IMGUI_DIR}/imgui_widgets.cpp
    INCLUDE_DIRECTORIES ${IMGUI_DIR}
    LINK_LIBRARIES pom2_core_test)

# The ImageWriter window under a mouse, no GL: Delete on a Print history row.
pom2_add_headless_test(test_imagewriter_ui
    NAME imagewriter_ui TIMEOUT 30
    SOURCES imagewriter_ui_test.cpp
            ${CMAKE_SOURCE_DIR}/src/imagewriter/ImageWriter_ImGui.cpp
            ${CMAKE_SOURCE_DIR}/src/PinchZoom_ImGui.cpp
            ${CMAKE_SOURCE_DIR}/src/Pom2Theme.cpp
            ${IMGUI_DIR}/imgui.cpp
            ${IMGUI_DIR}/imgui_draw.cpp
            ${IMGUI_DIR}/imgui_tables.cpp
            ${IMGUI_DIR}/imgui_widgets.cpp
    INCLUDE_DIRECTORIES ${IMGUI_DIR}
    LINK_LIBRARIES pom2_core_test)

# View ▸ Layout's "Previous layout" and personal layouts (2026-11-29): names,
# file names (no path separator, ASCII, unique), the file format, the undo
# swap, the store's save / replace / rename / delete — and the stale-DockId
# filter without which loading a kept layout over live windows crashes a
# release build inside ImGui (UserLayouts.h, dropDanglingDockIds).
pom2_add_headless_test(test_user_layouts
    NAME user_layouts TIMEOUT 10 PORTABLE
    SOURCES user_layouts_test.cpp ${CMAKE_SOURCE_DIR}/src/UserLayouts.cpp
    LINK_LIBRARIES pom2_core_test)

# Bug hunt #19: speech runs on the emuCycles timeline like the PSG side, so
# a phoneme starts on the sample its stamped cycle falls in — it used to
# take effect at CPU-NOW, a whole jitter buffer ahead of the music.
pom2_add_headless_test(test_ssi263_speech_timeline
    NAME ssi263_speech_timeline TIMEOUT 60
    SOURCES ssi263_speech_timeline_test.cpp
    LINK_LIBRARIES pom2_core_test)

# Bug hunt #19: the diagnostic capture is ONE acquisition of the card mutex
# (it was 51 on the Mockingboard, 82 on the Phasor) and therefore ONE
# instant — the panel used to show a machine state that never existed.
pom2_add_headless_test(test_card_diagnostics_atomic
    NAME card_diagnostics_atomic TIMEOUT 120
    SOURCES card_diagnostics_atomic_test.cpp
    LINK_LIBRARIES pom2_core_test)

# Bug hunt #18: four Mockingboard edges — a DDR write delivering the AY's
# /RESET, the panel read-back matching the guest's, $C0nX on the floating
# bus, and a rewind that no longer re-attacks the envelopes.
pom2_add_headless_test(test_mockingboard_bus_edges
    NAME mockingboard_bus_edges TIMEOUT 60
    SOURCES mockingboard_bus_edges_test.cpp
    LINK_LIBRARIES pom2_core_test)

# The //c's Mockingboard 4c: ONE 6522 behind $C400 and $C480, its two AYs on
# that 6522's port A — sequential programming reaches each AY, "open both,
# send both, close both" with two bytes comes out mono (French Touch's report
# for the real card), a snapshot resumes an open AY function.
pom2_add_headless_test(test_mockingboard_4c_bus
    NAME mockingboard_4c_bus TIMEOUT 30
    SOURCES mockingboard_4c_bus_test.cpp
    LINK_LIBRARIES pom2_core_test)

# The MEGA Audio's emulated Mockingboard (a2heaven, FPGA 6522), with mb-audit
# as the oracle: DetectMegaAudioCard and the testTbl_MegaAudio values against
# the real 6522's on the A/C, the read-backs, and a T1-interrupt PAGE2 flip
# landing exactly one beam column later — what French Touch saw.
pom2_add_headless_test(test_mockingboard_megaaudio
    NAME mockingboard_megaaudio TIMEOUT 30
    SOURCES mockingboard_megaaudio_test.cpp
    LINK_LIBRARIES pom2_core_test)

# The ProDOS HD card's second drive: its ROM driver reaches drive 1 or 2 by
# bit 7 of ProDOS's unit byte, and ProDOS booted off drive 1 lists both.
pom2_add_headless_test(test_hdv_two_drives
    NAME hdv_two_drives TIMEOUT 120
    SOURCES hdv_two_drives_test.cpp
    LINK_LIBRARIES pom2_core_test)
set_tests_properties(hdv_two_drives PROPERTIES SKIP_RETURN_CODE 77
                     WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

# The same chain on a //e's Liron card:its real EPROM (the //c's bank-1
# SmartPort code) INITs 2, 4, 6 or 8 3.5" units, and ProDOS lists them all.
pom2_add_headless_test(test_liron_chain
    NAME liron_chain TIMEOUT 240
    SOURCES liron_chain_test.cpp
    LINK_LIBRARIES pom2_core_test)
set_tests_properties(liron_chain PROPERTIES LABELS slow SKIP_RETURN_CODE 77
                     WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

# The HLE SmartPortCard against the real Liron firmware (LironCard + the
# UniDisk bus responder): the same SmartPort calls, the same A, carry and
# returned bytes. The firmware is the oracle for host-side errors.
pom2_add_headless_test(test_smartport_liron_parity
    NAME smartport_liron_parity TIMEOUT 120
    SOURCES smartport_liron_parity_test.cpp
    LINK_LIBRARIES pom2_core_test)
set_tests_properties(smartport_liron_parity PROPERTIES SKIP_RETURN_CODE 77
                     WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

# An HDV mounted from the library adds a volume into the first free bay and
# refuses, mounting nothing, when the card's units are all taken.
pom2_add_headless_test(test_hdv_free_bay
    NAME hdv_free_bay TIMEOUT 60
    SOURCES hdv_free_bay_test.cpp
    LINK_LIBRARIES pom2_core_test)

# Boot order around a synthetic HDV / SmartPort card (2026-10-16): an empty
# one in slot 7 hands the //e autostart on to slot 6, the HDV card's $Cn07=$3C
# lets the four-byte autostart boot it, and a //c "Mount only" with an empty
# 3.5" unit 1 retypes unit 1 so the firmware's unit-1 boot finds the disk.
pom2_add_headless_test(test_hdv_boot_scan
    NAME hdv_boot_scan TIMEOUT 120
    SOURCES hdv_boot_scan_test.cpp
    LINK_LIBRARIES pom2_core_test)
set_tests_properties(hdv_boot_scan PROPERTIES SKIP_RETURN_CODE 77
                     WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

# The TransWarp multiplier is sampled per chunk: a slow window opening
# mid-frame slows the rest of the frame, not the next one.
pom2_add_headless_test(test_transwarp_chunk_sampling
    NAME transwarp_chunk_sampling TIMEOUT 60
    SOURCES transwarp_chunk_sampling_test.cpp
    LINK_LIBRARIES pom2_core_test)

pom2_add_headless_test(test_editor_memory_snapshot
    NAME editor_memory_snapshot TIMEOUT 10
    SOURCES editor_memory_snapshot_test.cpp ${CMAKE_SOURCE_DIR}/src/EditorMemorySnapshot.cpp
    LINK_LIBRARIES pom2_core_test)

pom2_add_headless_test(test_audio_coordinator
    NAME audio_coordinator TIMEOUT 20
    SOURCES audio_coordinator_test.cpp
    LINK_LIBRARIES pom2_core_test)

# Disk turbo's CPU-budget override composes with the base budget instead of
# stashing/restoring it in the UI layer (see the file header).
pom2_add_headless_test(test_disk_turbo_speed
    NAME disk_turbo_speed TIMEOUT 10
    SOURCES disk_turbo_speed_test.cpp
    LINK_LIBRARIES pom2_core_test)

pom2_add_headless_test(test_mouse_coordinator
    NAME mouse_coordinator TIMEOUT 20
    SOURCES mouse_coordinator_test.cpp
    LINK_LIBRARIES pom2_core_test)

pom2_add_headless_test(test_slot_configuration_coordinator
    NAME slot_configuration_coordinator TIMEOUT 10 PORTABLE
    SOURCES slot_configuration_coordinator_test.cpp
    LINK_LIBRARIES pom2_core_test)

pom2_add_headless_test(test_slot_configuration_build
    NAME slot_configuration_build TIMEOUT 20
    SOURCES slot_configuration_build_test.cpp
    LINK_LIBRARIES pom2_core_test)

pom2_add_headless_test(test_slot_card_factory
    NAME slot_card_factory TIMEOUT 20 PORTABLE
    SOURCES slot_card_factory_test.cpp
    LINK_LIBRARIES pom2_core_test)

pom2_add_headless_test(test_slot_provisioning_coordinator
    NAME slot_provisioning_coordinator TIMEOUT 20 PORTABLE
    SOURCES slot_provisioning_coordinator_test.cpp
    LINK_LIBRARIES pom2_core_test)

pom2_add_headless_test(test_slot_rebuild_coordinator
    NAME slot_rebuild_coordinator TIMEOUT 10 PORTABLE
    SOURCES slot_rebuild_coordinator_test.cpp
    LINK_LIBRARIES pom2_core_test)
endif()

# ─── Public facade contract ─────────────────────────────────────────────
# Pins include/pom2/core.hpp + src/Pom2Core.cpp: the PIMPL API must not leak
# internal Memory / M6502 definitions to a consumer. Ported without the
# find_package(pom2_core) install contract, which needs an installable library
# target that the v0.8.5 tree does not define.
if(TARGET pom2_core_test)
# The compatibility corpus's two files, parsed with no machine: the manifest
# grammar with its refusals, the expectations round trip, the frame hash.
pom2_add_headless_test(test_corpus_manifest
    NAME corpus_manifest TIMEOUT 10 PORTABLE
    SOURCES corpus_manifest_test.cpp ${CMAKE_SOURCE_DIR}/src/CorpusManifest.cpp)
# …and the corpus itself, the `ci` titles (DIX's menu and first part): boots
# them through pom2_corpus and compares with tests/corpus/corpus.expected.
# 77 = nothing could run (no //e ROM, no DIX): a skip, not a pass.
if(TARGET pom2_corpus)
    add_test(NAME corpus_ci
             COMMAND pom2_corpus --tag ci
             WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    set_tests_properties(corpus_ci PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77)
    # UI-021: DIX's menu recorded frame by frame in emulated time (PAL,
    # 1015625/20280 = 50.08 fps); the checks must be the frames the video
    # holds at that moment. 77 = the title could not run here.
    add_test(NAME corpus_video
             COMMAND ${CMAKE_SOURCE_DIR}/tests/corpus/video_check.sh
                     $<TARGET_FILE:pom2_corpus> ${CMAKE_BINARY_DIR}/corpus_video dix-menu 50.0801
             WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    set_tests_properties(corpus_video PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77)
    add_test(NAME corpus_bless
             COMMAND ${CMAKE_COMMAND} -DCORPUS=$<TARGET_FILE:pom2_corpus>
                     -DWORK=${CMAKE_CURRENT_BINARY_DIR}/corpus_bless_work
                     -P ${CMAKE_CURRENT_SOURCE_DIR}/corpus_bless_test.cmake)
    set_tests_properties(corpus_bless PROPERTIES TIMEOUT 20)
endif()
pom2_add_headless_test(test_pom2_core_api
    NAME pom2_core_api TIMEOUT 10 PORTABLE
    SOURCES pom2_core_api_test.cpp
    LINK_LIBRARIES pom2_core_test
    INCLUDE_DIRECTORIES ${CMAKE_SOURCE_DIR}/include
    COMPILE_DEFINITIONS POM2_TEST_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
# The hard disk half of that facade, asked of the guest: firmware boot, driver
# calls, a real ProDOS save, the 65535-block limit, malformed media, the //c.
# The second entry leaves the suite's protected default in place, which a
# process reads once: a protected run must refuse the guest, not drop its writes.
pom2_add_headless_test(test_pom2_core_hdd
    NAME pom2_core_hdd TIMEOUT 120 PORTABLE
    SOURCES pom2_core_hdd_test.cpp
    LINK_LIBRARIES pom2_core_test
    INCLUDE_DIRECTORIES ${CMAKE_SOURCE_DIR}/include
    COMPILE_DEFINITIONS POM2_TEST_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
add_test(NAME pom2_core_hdd_policy_protected
         COMMAND test_pom2_core_hdd --policy-protected)
# What a test harness asks of it: RAM by physical bank, the keyboard, its own
# identity. Each one pinned free of side effects on the machine it inspects.
# TIMEOUT: 3.2 s in Release on an M1 (2026-12-05, burst-gate pictures and the
# state-compatibility cases included); the coverage job, ~8x slower, took
# 12.5 s against the old 30 s BEFORE the burst-gate test (~156 composite
# pictures of three frames each) was added. 120 s keeps real margin there.
pom2_add_headless_test(test_pom2_core_harness
    NAME pom2_core_harness TIMEOUT 120 PORTABLE
    SOURCES pom2_core_harness_test.cpp
    LINK_LIBRARIES pom2_core_test
    INCLUDE_DIRECTORIES ${CMAKE_SOURCE_DIR}/include
    COMPILE_DEFINITIONS POM2_TEST_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
endif()

# ─── W5100 host-socket seam ─────────────────────────────────────────────
# Drives W5100Device with an injected socket factory, so TCP connect
# behaviour is exercised with NO host socket opened — nothing to bind, and
# nothing for a sandboxed or parallel CI run to collide with. The SYN_SENT
# cases in particular were previously reachable only against a real
# unreachable peer, i.e. timing-dependent.
if(TARGET pom2_core_test)
pom2_add_headless_test(test_w5100_socket_seam
    NAME w5100_socket_seam TIMEOUT 10 PORTABLE
    SOURCES w5100_socket_seam_test.cpp
    LINK_LIBRARIES pom2_core_test
    INCLUDE_DIRECTORIES ${CMAKE_CURRENT_SOURCE_DIR})
endif()

# ─── FujiNet command-surface seam ───────────────────────────────────────
# Drives FujiNetCard through an injected FujiNetLink: canned SmartPort
# replies, no socket, no helper process, no peer. Printer-unit detection
# depends entirely on what the far end enumerates, which a test previously
# had no way to control without standing up a real SP-over-SLIP peer.
if(TARGET pom2_core_test)
pom2_add_headless_test(test_fujinet_link_seam
    NAME fujinet_link_seam TIMEOUT 10 PORTABLE
    SOURCES fujinet_link_seam_test.cpp
    LINK_LIBRARIES pom2_core_test
    INCLUDE_DIRECTORIES ${CMAKE_CURRENT_SOURCE_DIR})
endif()

# ─── Super Serial transport seam ────────────────────────────────────────
# Drives the card's bridge behaviour with NO socket, listener or worker
# thread: the test plays the far end on its own thread, so the ordering
# assertions are deterministic instead of racing a worker. Every case here
# previously needed a real telnet client on loopback.
if(TARGET pom2_core_test)
pom2_add_headless_test(test_ssc_transport_seam
    NAME ssc_transport_seam TIMEOUT 10 PORTABLE
    SOURCES ssc_transport_seam_test.cpp
    LINK_LIBRARIES pom2_core_test
    INCLUDE_DIRECTORIES ${CMAKE_CURRENT_SOURCE_DIR})
endif()

# Stop then Start on the same port after served connections, written on
# SocketCompat.h alone so the Windows job (SO_EXCLUSIVEADDRUSE) runs it too:
# it is in the portable subset (cmake/Pom2PortableTests.cmake).
if(TARGET pom2_core_test)
pom2_add_headless_test(test_ai_control_rebind
    NAME ai_control_rebind TIMEOUT 90 PORTABLE
    SOURCES ai_control_rebind_test.cpp
    LINK_LIBRARIES pom2_core_test)
endif()

# The SSC's real loopback TCP transport (TODO G5-13). POSIX sockets in the
# test itself, hence UNIX only.
if(TARGET pom2_core_test AND UNIX)
pom2_add_headless_test(test_ssc_tcp_transport
    NAME ssc_tcp_transport TIMEOUT 90
    SOURCES ssc_tcp_transport_test.cpp
    LINK_LIBRARIES pom2_core_test)

if(UNIX AND NOT APPLE)
    pom2_add_headless_test(test_native_file_dialog
        NAME native_file_dialog TIMEOUT 20
        SOURCES native_file_dialog_test.cpp ${CMAKE_SOURCE_DIR}/src/NativeFileDialog.cpp
        LINK_LIBRARIES pom2_core_test)
    set_tests_properties(native_file_dialog PROPERTIES SKIP_RETURN_CODE 77)
endif()
endif()

# ─── Super Serial panel boundary ────────────────────────────────────────
# Two SSCs can be plugged at once (the //c's printer and modem ports), so
# "which card did that checkbox belong to" is a real question, and a slot
# rebuild between a tab rendering and the click landing is a real window.
if(TARGET pom2_core_test)
pom2_add_headless_test(test_serial_panel_boundary
    NAME serial_panel_boundary TIMEOUT 10 PORTABLE
    SOURCES serial_panel_boundary_test.cpp
    LINK_LIBRARIES pom2_core_test)
endif()

# ─── W5100 virtual-DNS resolver ─────────────────────────────────────────
# The lookup is injectable, so these run with no network and no waiting.
# The bounded wait was previously reachable only against a genuinely slow
# resolver, and the in-flight cap only by a guest looping OPEN faster than
# DNS could answer.
if(TARGET pom2_core_test)
pom2_add_headless_test(test_w5100_name_resolver
    NAME w5100_name_resolver TIMEOUT 90 PORTABLE
    SOURCES w5100_name_resolver_test.cpp
    LINK_LIBRARIES pom2_core_test)
endif()

# ─── //c IOUDIS gates the DHGR switches ─────────────────────────────────
# vbl_ioudis_annunciator pins the VBL half of the IIc IOU decode; this pins
# the display half. Skips when no //c ROM is present, so CI stays ROM-free.
add_executable(test_iic_ioudis_dhgr
    iic_ioudis_dhgr_test.cpp
    ${POM2_TEST_CORE_SOURCES}
    ${CMAKE_SOURCE_DIR}/src/IIcMouse.cpp
)
target_include_directories(test_iic_ioudis_dhgr PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(APPLE)
    target_link_libraries(test_iic_ioudis_dhgr PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(UNIX AND NOT APPLE)
    target_link_libraries(test_iic_ioudis_dhgr PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
add_test(NAME iic_ioudis_dhgr COMMAND test_iic_ioudis_dhgr)
set_tests_properties(iic_ioudis_dhgr PROPERTIES TIMEOUT 30)

# ─── II+ : $C00C/$C00D reach the RGB card and nothing else ──────────────
# Pins the deliberate II+/IIe asymmetry flagged by the 2026-07-12 Chat Mauve
# review: a II+ has no 80COL switch, so POM2 synthesises the RGB card's data
# line from the bus access — and that flag must stay inert for rendering.
add_executable(test_iiplus_rgb_data_line
    iiplus_rgb_data_line_test.cpp
    ${POM2_TEST_CORE_SOURCES}
    ${CMAKE_SOURCE_DIR}/src/Apple2Display.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_ChatMauve.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Beam.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_LoRes7M.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Burst.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_OeDemod.cpp
    ${CMAKE_SOURCE_DIR}/src/ColourBurst.cpp
    ${CMAKE_SOURCE_DIR}/src/PalColourEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/BurstMonitor.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleWinNtsc.cpp
    ${CMAKE_SOURCE_DIR}/src/CharRomCatalog.cpp
    ${CMAKE_SOURCE_DIR}/src/SystemProfile.cpp
    ${CMAKE_SOURCE_DIR}/src/LeChatMauveCard.cpp
)
target_include_directories(test_iiplus_rgb_data_line PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(APPLE)
    target_link_libraries(test_iiplus_rgb_data_line PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(UNIX AND NOT APPLE)
    target_link_libraries(test_iiplus_rgb_data_line PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
add_test(NAME iiplus_rgb_data_line COMMAND test_iiplus_rgb_data_line)
set_tests_properties(iiplus_rgb_data_line PROPERTIES TIMEOUT 30)

# ─── SDK install contract ───────────────────────────────────────────────
# The only test that exercises POM2 as a DEPENDENCY rather than as a build.
# It installs the pom2_core_sdk component into an isolated prefix, configures
# examples/pom2_core_consumer as a standalone project through
# find_package(pom2_core), builds it against POM2::core, and runs it.
#
# That end-to-end shape is the point: a broken export set, a missing header, a
# renamed target or a dependency the package file forgets to re-find all pass
# an in-tree build and fail here.
add_test(NAME pom2_core_sdk_consumer
    COMMAND ${CMAKE_COMMAND}
        -DPOM2_BINARY_DIR=${CMAKE_BINARY_DIR}
        -DPOM2_SOURCE_DIR=${CMAKE_SOURCE_DIR}
        -DPOM2_TEST_CONFIG=$<CONFIG>
        -DPOM2_TEST_GENERATOR=${CMAKE_GENERATOR}
        -DPOM2_TEST_GENERATOR_PLATFORM=${CMAKE_GENERATOR_PLATFORM}
        -DPOM2_TEST_GENERATOR_TOOLSET=${CMAKE_GENERATOR_TOOLSET}
        -DPOM2_TEST_EXECUTABLE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}
        -DPOM2_TEST_SANITIZE=${POM2_SANITIZE}
        -P ${CMAKE_CURRENT_SOURCE_DIR}/pom2_core_sdk_consumer_test.cmake)
# Installs and builds a second project, so it is slower than a unit test and
# depends on the SDK archive being built first.
set_tests_properties(pom2_core_sdk_consumer PROPERTIES TIMEOUT 600)
set_property(TEST pom2_core_sdk_consumer APPEND PROPERTY LABELS slow)

# The same end-to-end shape for the conversion package: installed alone, built
# from examples/ with no POM2 source on its include path, and run.
add_test(NAME pom2_imageconv_consumer
    COMMAND ${CMAKE_COMMAND}
        -DPOM2_BINARY_DIR=${CMAKE_BINARY_DIR}
        -DPOM2_SOURCE_DIR=${CMAKE_SOURCE_DIR}
        -DPOM2_TEST_CONFIG=$<CONFIG>
        -DPOM2_TEST_EXECUTABLE_SUFFIX=${CMAKE_EXECUTABLE_SUFFIX}
        -DPOM2_TEST_SANITIZE=${POM2_SANITIZE}
        -P ${CMAKE_CURRENT_SOURCE_DIR}/pom2_imageconv_consumer_test.cmake)
set_tests_properties(pom2_imageconv_consumer PROPERTIES TIMEOUT 300)
set_property(TEST pom2_imageconv_consumer APPEND PROPERTY LABELS slow)

# ─── SlotRomAsm — the hand-assembled-ROM assembler itself ───────────────
# Header-only, no core sources: the point is that this file can assert the
# failures are REACHABLE. Every card test can only assert its layout flag is
# clear, which an assembler whose finish() was `return true` would also
# satisfy.
# ─── The character-ROM catalog: keys, banks, and the profile partition ────
# 0 % covered until 2026-09-01 — reachable only from the UI, yet what it
# holds is a persistence contract (state.cfg stores the string key) written
# out three times: the catalog vector, the enum→key switch, the key→enum
# chain. A locale missing from the third reads back as ProfileDefault, so
# the user's localised char ROM silently reverts on the next launch.

add_executable(test_char_rom_catalog
    char_rom_catalog_test.cpp
    ${CMAKE_SOURCE_DIR}/src/CharRomCatalog.cpp
    ${CMAKE_SOURCE_DIR}/src/SystemProfile.cpp
    ${CMAKE_SOURCE_DIR}/src/ResourcePaths.cpp
)
target_include_directories(test_char_rom_catalog PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME char_rom_catalog
         COMMAND test_char_rom_catalog
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(char_rom_catalog PROPERTIES TIMEOUT 10)

# Local ROM lookup, fallback order, file size and CRC, without ImGui.
add_executable(test_rom_inventory rom_inventory_test.cpp
    ${CMAKE_SOURCE_DIR}/src/romstatus/RomInventory.cpp
    ${CMAKE_SOURCE_DIR}/src/RomFetch.cpp
    ${CMAKE_SOURCE_DIR}/src/ZipMember.cpp)
target_link_libraries(test_rom_inventory PRIVATE pom2_core_test)
add_test(NAME rom_inventory COMMAND test_rom_inventory)

# RetroBIOS fetch table: every destRel must be a path POM2 already probes,
# and the planner must skip a dest the predicate says is present. No
# network — the download path is the system curl helper, pinned here only
# as a mapping + skip contract.
add_executable(test_rom_fetch
    rom_fetch_test.cpp
    ${CMAKE_SOURCE_DIR}/src/RomFetch.cpp
    ${CMAKE_SOURCE_DIR}/src/ZipMember.cpp
    ${CMAKE_SOURCE_DIR}/src/ChildProcess.cpp
    ${CMAKE_SOURCE_DIR}/src/CharRomCatalog.cpp
    ${CMAKE_SOURCE_DIR}/src/ResourcePaths.cpp
    ${CMAKE_SOURCE_DIR}/src/SystemProfile.cpp
)
target_include_directories(test_rom_fetch PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_rom_fetch PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads)
endif()
if(WIN32)
    target_link_libraries(test_rom_fetch PRIVATE)
endif()
add_test(NAME rom_fetch
         COMMAND test_rom_fetch
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(rom_fetch PROPERTIES TIMEOUT 10)

# "Download missing ROMs" with POM2's archive.org item dark (403, or 200 with
# an HTML page): the per-entry RetroBIOS fallback runs, the summary names the
# archive as unavailable, nothing is kept. RomFetchSources::download plays
# the servers — no network.
add_executable(test_rom_fetch_archive_down
    rom_fetch_archive_down_test.cpp
    ${CMAKE_SOURCE_DIR}/src/RomFetch.cpp
    ${CMAKE_SOURCE_DIR}/src/ZipMember.cpp
    ${CMAKE_SOURCE_DIR}/src/ChildProcess.cpp
    ${CMAKE_SOURCE_DIR}/src/ResourcePaths.cpp
)
target_include_directories(test_rom_fetch_archive_down PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_rom_fetch_archive_down PRIVATE ${CMAKE_DL_LIBS} Threads::Threads)
endif()
add_test(NAME rom_fetch_archive_down COMMAND test_rom_fetch_archive_down
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})   # builds the archive's zip from roms/
set_tests_properties(rom_fetch_archive_down PROPERTIES TIMEOUT 30)

# ROM import by content: a dump the user has, whatever its name or a MAME
# romset .zip, identified by SHA-256 and installed under the probed name.
add_executable(test_rom_import
    rom_import_test.cpp
    ${CMAKE_SOURCE_DIR}/src/RomImport.cpp
    ${CMAKE_SOURCE_DIR}/src/RomFetch.cpp
    ${CMAKE_SOURCE_DIR}/src/ZipMember.cpp
    ${CMAKE_SOURCE_DIR}/src/ChildProcess.cpp
    ${CMAKE_SOURCE_DIR}/src/ResourcePaths.cpp
)
target_include_directories(test_rom_import PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_rom_import PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads)
endif()
add_test(NAME rom_import
         COMMAND test_rom_import
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(rom_import PROPERTIES TIMEOUT 10)
if(POM2_SSI263_PARAMETER_ROM)
    set_property(TEST rom_import APPEND PROPERTY ENVIRONMENT
        "POM2_TEST_SSI263_ROM=${POM2_SSI263_PARAMETER_ROM}")
endif()

# The same catalogue, downloaded for real from the pinned RetroBIOS commit
# into an empty scratch tree. Network-bound, so a probe and not a test: run
# it before moving POM2_RETROBIOS_COMMIT (RomFetch.h).
add_executable(rom_fetch_live_probe EXCLUDE_FROM_ALL
    rom_fetch_live_probe.cpp
    ${CMAKE_SOURCE_DIR}/src/RomFetch.cpp
    ${CMAKE_SOURCE_DIR}/src/ZipMember.cpp
    ${CMAKE_SOURCE_DIR}/src/ChildProcess.cpp
    ${CMAKE_SOURCE_DIR}/src/CharRomCatalog.cpp
    ${CMAKE_SOURCE_DIR}/src/ResourcePaths.cpp
    ${CMAKE_SOURCE_DIR}/src/SystemProfile.cpp
)
target_include_directories(rom_fetch_live_probe PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(rom_fetch_live_probe PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads)
endif()


add_executable(test_slot_rom_asm slot_rom_asm_test.cpp)
target_include_directories(test_slot_rom_asm PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME slot_rom_asm COMMAND test_slot_rom_asm)
set_tests_properties(slot_rom_asm PROPERTIES TIMEOUT 10)


add_executable(dix_menu_raster_probe EXCLUDE_FROM_ALL
    dix_menu_raster_probe.cpp
    ${CMAKE_SOURCE_DIR}/src/Mockingboard.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Formant.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Native.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263PhonemeData.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPort35Unit.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortCard.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHdvUnit.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortUnit.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
    ${CMAKE_SOURCE_DIR}/src/SystemProfile.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_ChatMauve.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Beam.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_LoRes7M.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Burst.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_OeDemod.cpp
    ${CMAKE_SOURCE_DIR}/src/ColourBurst.cpp
    ${CMAKE_SOURCE_DIR}/src/PalColourEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/BurstMonitor.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleWinNtsc.cpp
    ${CMAKE_SOURCE_DIR}/src/LeChatMauveCard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(dix_menu_raster_probe PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(dix_menu_raster_probe PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(dix_menu_raster_probe PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(dix_menu_raster_probe PRIVATE winmm)
endif()

add_executable(oldskool_raster_probe EXCLUDE_FROM_ALL
    oldskool_raster_probe.cpp
    ${CMAKE_SOURCE_DIR}/src/Mockingboard.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Formant.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Native.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263PhonemeData.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPort35Unit.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortCard.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHdvUnit.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortUnit.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
    ${CMAKE_SOURCE_DIR}/src/SystemProfile.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_ChatMauve.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Beam.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_LoRes7M.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Burst.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_OeDemod.cpp
    ${CMAKE_SOURCE_DIR}/src/ColourBurst.cpp
    ${CMAKE_SOURCE_DIR}/src/PalColourEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/BurstMonitor.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleWinNtsc.cpp
    ${CMAKE_SOURCE_DIR}/src/LeChatMauveCard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(oldskool_raster_probe PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(oldskool_raster_probe PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(oldskool_raster_probe PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(oldskool_raster_probe PRIVATE winmm)
endif()

add_executable(oldskool_crash_probe EXCLUDE_FROM_ALL
    oldskool_crash_probe.cpp
    ${CMAKE_SOURCE_DIR}/src/Mockingboard.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Formant.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Native.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263PhonemeData.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPort35Unit.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortCard.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHdvUnit.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortUnit.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
    ${CMAKE_SOURCE_DIR}/src/SystemProfile.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_ChatMauve.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Beam.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_LoRes7M.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Burst.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_OeDemod.cpp
    ${CMAKE_SOURCE_DIR}/src/ColourBurst.cpp
    ${CMAKE_SOURCE_DIR}/src/PalColourEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/BurstMonitor.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleWinNtsc.cpp
    ${CMAKE_SOURCE_DIR}/src/LeChatMauveCard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(oldskool_crash_probe PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(oldskool_crash_probe PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(oldskool_crash_probe PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(oldskool_crash_probe PRIVATE winmm)
endif()

add_executable(test_mockingboard_t1_irq_phase
    mockingboard_t1_irq_phase_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Mockingboard.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Formant.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Native.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263PhonemeData.cpp
    ${CMAKE_SOURCE_DIR}/src/M6502.cpp
    ${CMAKE_SOURCE_DIR}/src/M6502_Undoc.cpp
    ${CMAKE_SOURCE_DIR}/src/Memory.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryGamePort.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryCpuView.cpp
    ${CMAKE_SOURCE_DIR}/src/MemorySnapshotEnvironment.cpp
    ${CMAKE_SOURCE_DIR}/src/MemorySnapshotValidation.cpp
    ${CMAKE_SOURCE_DIR}/src/MemorySnapshot.cpp
    ${CMAKE_SOURCE_DIR}/src/CharRomDump.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryWatch.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryLanguageCard.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryPaste.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryVideoLog.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryBeamView.cpp
    ${CMAKE_SOURCE_DIR}/src/Keyboard.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryProfile_IIcClass.cpp
    ${CMAKE_SOURCE_DIR}/src/NoSlotClock.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/SlotBus.cpp
    ${CMAKE_SOURCE_DIR}/src/CassetteDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/AudioDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/SpeakerDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/ResourcePaths.cpp
)
target_include_directories(test_mockingboard_t1_irq_phase PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_mockingboard_t1_irq_phase PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_mockingboard_t1_irq_phase PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_mockingboard_t1_irq_phase PRIVATE winmm)
endif()

add_test(NAME mockingboard_t1_irq_phase COMMAND test_mockingboard_t1_irq_phase)
set_tests_properties(mockingboard_t1_irq_phase PROPERTIES TIMEOUT 5)

# The debugger's view of a Mockingboard page: Memory::peekCpuView at
# $Cs00-$CsFF shows the 6522 registers the CPU would read (every variant's
# decode), acknowledges nothing, and peeking the whole page after every
# instruction of a T1-IRQ program leaves the machine byte-identical.
add_executable(test_mockingboard_debug_peek
    mockingboard_debug_peek_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Mockingboard.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Formant.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Native.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263PhonemeData.cpp
    ${CMAKE_SOURCE_DIR}/src/M6502.cpp
    ${CMAKE_SOURCE_DIR}/src/M6502_Undoc.cpp
    ${CMAKE_SOURCE_DIR}/src/Memory.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryGamePort.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryCpuView.cpp
    ${CMAKE_SOURCE_DIR}/src/MemorySnapshotEnvironment.cpp
    ${CMAKE_SOURCE_DIR}/src/MemorySnapshotValidation.cpp
    ${CMAKE_SOURCE_DIR}/src/MemorySnapshot.cpp
    ${CMAKE_SOURCE_DIR}/src/CharRomDump.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryWatch.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryLanguageCard.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryPaste.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryVideoLog.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryBeamView.cpp
    ${CMAKE_SOURCE_DIR}/src/Keyboard.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryProfile_IIcClass.cpp
    ${CMAKE_SOURCE_DIR}/src/NoSlotClock.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/SlotBus.cpp
    ${CMAKE_SOURCE_DIR}/src/CassetteDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/AudioDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/SpeakerDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/ResourcePaths.cpp
)
target_include_directories(test_mockingboard_debug_peek PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_mockingboard_debug_peek PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_mockingboard_debug_peek PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_mockingboard_debug_peek PRIVATE winmm)
endif()

add_test(NAME mockingboard_debug_peek COMMAND test_mockingboard_debug_peek)
set_tests_properties(mockingboard_debug_peek PROPERTIES TIMEOUT 60)



# ─── Memory Heatmap window, driven by a mouse of its own (UI-022) ─────────
# A real EmulationController runs a //e program; the probe hovers, zooms,
# clicks, shift-drags and right-clicks the Memory Heatmap window drawn off
# screen with the OpenGL3 backend, checks what it selected and saves a PNG
# of each step under probeOutDir()/heatmap_ui. Needs a GL 3.2 context (exits
# 77 without one), hence a probe and not a ctest test.
if(TARGET pom2_core_test)
add_executable(heatmap_ui_probe EXCLUDE_FROM_ALL
    heatmap_ui_probe.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryHeatmap.cpp
    ${CMAKE_SOURCE_DIR}/src/memoryheatmap/MemoryHeatmapView.cpp
    ${CMAKE_SOURCE_DIR}/src/memoryheatmap/MemoryHeatmap_ImGui.cpp
    ${CMAKE_SOURCE_DIR}/src/memoryheatmap/MemoryHeatmap_ImGui_Machine.cpp
    ${CMAKE_SOURCE_DIR}/src/Pom2ToolGraphics.cpp
    ${CMAKE_SOURCE_DIR}/src/memoryheatmap/MemoryHeatmap_ImGui_Paint.cpp
    ${CMAKE_SOURCE_DIR}/src/memoryheatmap/MemoryHeatmap_ImGui_Panel.cpp
    ${CMAKE_SOURCE_DIR}/src/memoryheatmap/MemoryHeatmap_ImGui_Grids.cpp
    ${CMAKE_SOURCE_DIR}/src/memoryheatmap/MemoryHeatmap_ImGui_Show.cpp
    ${CMAKE_SOURCE_DIR}/src/memoryheatmap/MemoryHeatmap_ImGui_Status.cpp
    ${CMAKE_SOURCE_DIR}/src/memoryheatmap/MemoryHeatmap_ImGui_Toolbar.cpp
    ${CMAKE_SOURCE_DIR}/src/PinchZoom_ImGui.cpp
    ${CMAKE_SOURCE_DIR}/src/Pom2Theme.cpp
    ${CMAKE_SOURCE_DIR}/src/UiFonts.cpp
    ${CMAKE_SOURCE_DIR}/src/ScreenshotExport.cpp
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp
    ${IMGUI_DIR}/backends/imgui_impl_opengl3.cpp
)
target_include_directories(heatmap_ui_probe PRIVATE
    ${CMAKE_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR} ${IMGUI_DIR})
target_compile_definitions(heatmap_ui_probe PRIVATE GLFW_INCLUDE_NONE)
if(APPLE)
    target_compile_definitions(heatmap_ui_probe PRIVATE GL_SILENCE_DEPRECATION)
endif()
target_link_libraries(heatmap_ui_probe PRIVATE pom2_core_test ${GLFW_TARGET} ${OPENGL_LIBRARIES})
endif()

# disk_inspector_ui_probe — the Disk Inspector window (DiskInspector_ImGui)
# drawn off screen over real machines (DIX on a smartport35 card, ProDOS from
# an HDV, a 5.25" boot, "Drive in use" from the floppy to the hard disk, a
# //c Plus Sony), PNGs under probeOutDir()/disk_inspector_ui. Needs a GL 3.2
# context and the test media, hence a probe.
if(TARGET pom2_core_test)
add_executable(disk_inspector_ui_probe EXCLUDE_FROM_ALL
    disk_inspector_ui_probe.cpp
    ${CMAKE_SOURCE_DIR}/src/diskinspector/DiskInspector_ImGui.cpp
    ${CMAKE_SOURCE_DIR}/src/Pom2ToolGraphics.cpp
    ${CMAKE_SOURCE_DIR}/src/Pom2DiskInspector.cpp
    ${CMAKE_SOURCE_DIR}/src/diskinspector/DiskInspector_BlockMap.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskCopy42.cpp
    ${CMAKE_SOURCE_DIR}/src/diskcommander/DiskCatalog.cpp
    ${CMAKE_SOURCE_DIR}/src/diskcommander/CaptureBlocks.cpp
    ${CMAKE_SOURCE_DIR}/src/A2rFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/TrackstarImage.cpp
    ${CMAKE_SOURCE_DIR}/src/diskcommander/LegacyCatalog.cpp
    ${CMAKE_SOURCE_DIR}/src/diskcommander/ArchiveCatalog.cpp
    ${CMAKE_SOURCE_DIR}/src/diskcommander/PartitionTable.cpp
    ${CMAKE_SOURCE_DIR}/src/SevenZipArchive.cpp
    ${CMAKE_SOURCE_DIR}/src/ZipMember.cpp
    ${CMAKE_SOURCE_DIR}/src/NuFxArchive.cpp
    ${CMAKE_SOURCE_DIR}/src/Squeeze.cpp
    ${CMAKE_SOURCE_DIR}/src/BinaryII.cpp
    ${CMAKE_SOURCE_DIR}/src/BinSCII.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleSingle.cpp
    ${CMAKE_SOURCE_DIR}/src/CpmDiskFs.cpp
    ${CMAKE_SOURCE_DIR}/src/Dos33DiskFs.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSDiskFs.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSImageFile.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskInspectorDevices.cpp
    ${CMAKE_SOURCE_DIR}/src/diskinspector/DiskInspectorPaint.cpp
    ${CMAKE_SOURCE_DIR}/src/diskinspector/DiskInspectorView.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskFormatMap.cpp
    ${CMAKE_SOURCE_DIR}/src/BlockVolumeMap.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskSurface35.cpp
    ${CMAKE_SOURCE_DIR}/src/MemoryHeatmap.cpp
    ${CMAKE_SOURCE_DIR}/src/memoryheatmap/MemoryHeatmapView.cpp
    ${CMAKE_SOURCE_DIR}/src/Pom2Theme.cpp
    ${CMAKE_SOURCE_DIR}/src/UiFonts.cpp
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp
    ${IMGUI_DIR}/backends/imgui_impl_opengl3.cpp
)
target_include_directories(disk_inspector_ui_probe PRIVATE
    ${CMAKE_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR} ${IMGUI_DIR})
target_compile_definitions(disk_inspector_ui_probe PRIVATE GLFW_INCLUDE_NONE)
if(APPLE)
    target_compile_definitions(disk_inspector_ui_probe PRIVATE GL_SILENCE_DEPRECATION)
endif()
target_link_libraries(disk_inspector_ui_probe PRIVATE pom2_core_test pom2_lzma ${GLFW_TARGET} ${OPENGL_LIBRARIES})
endif()

# crt_settings_ui_probe — the CRT Settings window (CrtSettings_ImGui) drawn
# off screen once per family of display mode and machine (OpenEmulator NTSC /
# PAL, glass off, shader failed, AppleWin, colour table NTSC / PAL,
# monochrome, RGB card), PNGs under probeOutDir()/crt_settings_ui. Its output
# is for eyes, hence a probe.
if(TARGET pom2_core_test)
add_executable(crt_settings_ui_probe EXCLUDE_FROM_ALL
    crt_settings_ui_probe.cpp
    ${CMAKE_SOURCE_DIR}/src/crtsettings/CrtSettings_ImGui.cpp
    ${CMAKE_SOURCE_DIR}/src/Pom2Theme.cpp
    ${CMAKE_SOURCE_DIR}/src/UiFonts.cpp
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp
    ${IMGUI_DIR}/backends/imgui_impl_opengl3.cpp
)
target_include_directories(crt_settings_ui_probe PRIVATE
    ${CMAKE_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR} ${IMGUI_DIR})
target_compile_definitions(crt_settings_ui_probe PRIVATE GLFW_INCLUDE_NONE)
if(APPLE)
    target_compile_definitions(crt_settings_ui_probe PRIVATE GL_SILENCE_DEPRECATION)
endif()
target_link_libraries(crt_settings_ui_probe PRIVATE pom2_core_test ${GLFW_TARGET} ${OPENGL_LIBRARIES})
endif()

# vidhd_panel_ui_probe — the VidHD Control Panel window (VidHD_ImGui) drawn
# off screen: defaults, a themed card, a paused one, the IIGS mode. PNGs
# under probeOutDir()/vidhd_panel_ui; for eyes, hence a probe.
if(TARGET pom2_core_test)
add_executable(vidhd_panel_ui_probe EXCLUDE_FROM_ALL
    vidhd_panel_ui_probe.cpp
    ${CMAKE_SOURCE_DIR}/src/VidHD_ImGui.cpp
    ${CMAKE_SOURCE_DIR}/src/Pom2Theme.cpp
    ${CMAKE_SOURCE_DIR}/src/UiFonts.cpp
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp
    ${IMGUI_DIR}/backends/imgui_impl_opengl3.cpp
)
target_include_directories(vidhd_panel_ui_probe PRIVATE
    ${CMAKE_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR} ${IMGUI_DIR})
target_compile_definitions(vidhd_panel_ui_probe PRIVATE GLFW_INCLUDE_NONE)
if(APPLE)
    target_compile_definitions(vidhd_panel_ui_probe PRIVATE GL_SILENCE_DEPRECATION)
endif()
target_link_libraries(vidhd_panel_ui_probe PRIVATE pom2_core_test ${GLFW_TARGET} ${OPENGL_LIBRARIES})
endif()

# imagewriter_ui_probe — the ImageWriter window (ImageWriter_ImGui) drawn off
# screen in each state its status line names: idle, printing, a sheet on the
# platen, the Error light, deselected by the guest, the handshake waiting —
# and the paper: one-inch labels, a reverse feed across a perforation, paper out.
# PNGs under probeOutDir()/imagewriter_ui; for eyes, hence a probe.
if(TARGET pom2_core_test)
add_executable(imagewriter_ui_probe EXCLUDE_FROM_ALL
    imagewriter_ui_probe.cpp
    ${CMAKE_SOURCE_DIR}/src/imagewriter/ImageWriter_ImGui.cpp
    ${CMAKE_SOURCE_DIR}/src/Pom2ToolGraphics.cpp
    ${CMAKE_SOURCE_DIR}/src/PinchZoom_ImGui.cpp
    ${CMAKE_SOURCE_DIR}/src/NativeFileDialog.cpp
    ${CMAKE_SOURCE_DIR}/src/Pom2Theme.cpp
    ${CMAKE_SOURCE_DIR}/src/UiFonts.cpp
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp
    ${IMGUI_DIR}/backends/imgui_impl_opengl3.cpp
)
target_include_directories(imagewriter_ui_probe PRIVATE
    ${CMAKE_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR} ${IMGUI_DIR})
target_compile_definitions(imagewriter_ui_probe PRIVATE GLFW_INCLUDE_NONE)
if(APPLE)
    target_compile_definitions(imagewriter_ui_probe PRIVATE GL_SILENCE_DEPRECATION)
    target_sources(imagewriter_ui_probe PRIVATE ${CMAKE_SOURCE_DIR}/src/NativeFileDialog_mac.mm)
    target_link_libraries(imagewriter_ui_probe PRIVATE "-framework Cocoa")
endif()
target_link_libraries(imagewriter_ui_probe PRIVATE pom2_core_test ${GLFW_TARGET} ${OPENGL_LIBRARIES})
endif()

# adtpro_server_ui_probe — Tools > ADTPro Server (adtpro/AdtProServer_ImGui)
# drawn off screen: a real Apple II, the one in POM2 with an SSC, a //c, and
# a machine with no serial port (a stand-in machine; nothing starts). PNGs
# under probeOutDir()/adtpro_server_ui; for eyes, hence a probe.
if(TARGET pom2_core_test)
add_executable(adtpro_server_ui_probe EXCLUDE_FROM_ALL
    adtpro_server_ui_probe.cpp
    ${CMAKE_SOURCE_DIR}/src/adtpro/AdtProServer_ImGui.cpp
    ${CMAKE_SOURCE_DIR}/src/adtpro/AdtProServer_Apple.cpp
    ${CMAKE_SOURCE_DIR}/src/adtpro/AdtHost.cpp
    ${CMAKE_SOURCE_DIR}/src/adtpro/AdtServer.cpp
    ${CMAKE_SOURCE_DIR}/src/NativeFileDialog.cpp
    ${CMAKE_SOURCE_DIR}/src/Pom2Theme.cpp
    ${CMAKE_SOURCE_DIR}/src/UiFonts.cpp
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp
    ${IMGUI_DIR}/backends/imgui_impl_opengl3.cpp
)
target_include_directories(adtpro_server_ui_probe PRIVATE
    ${CMAKE_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR} ${IMGUI_DIR})
target_compile_definitions(adtpro_server_ui_probe PRIVATE GLFW_INCLUDE_NONE)
if(APPLE)
    target_compile_definitions(adtpro_server_ui_probe PRIVATE GL_SILENCE_DEPRECATION)
    target_sources(adtpro_server_ui_probe PRIVATE ${CMAKE_SOURCE_DIR}/src/NativeFileDialog_mac.mm)
    target_link_libraries(adtpro_server_ui_probe PRIVATE "-framework Cocoa")
endif()
target_link_libraries(adtpro_server_ui_probe PRIVATE pom2_core_test ${GLFW_TARGET} ${OPENGL_LIBRARIES})
endif()

# aykeys_ui_probe — Tools > Sound > AY Keyboard (aykeys/AyKeysEditor, drawn
# with aykeys/AySynthPanel) off screen: the first size, a large and a narrow
# one, a short one and UI scale 1.5, idle and with a tune playing and a key
# held (no audio device: the probe pumps the engine). PNGs under
# probeOutDir()/aykeys_ui; for eyes, hence a probe.
if(TARGET pom2_core_test)
add_executable(aykeys_ui_probe EXCLUDE_FROM_ALL
    aykeys_ui_probe.cpp
    ${CMAKE_SOURCE_DIR}/src/aykeys/AyKeysEditor.cpp
    ${CMAKE_SOURCE_DIR}/src/aykeys/AySynthPanel.cpp
    ${CMAKE_SOURCE_DIR}/src/aykeys/AyKeysEngine.cpp
    ${CMAKE_SOURCE_DIR}/src/aykeys/AyRegisterStream.cpp
    ${CMAKE_SOURCE_DIR}/src/aykeys/AyTuneLoader.cpp
    ${CMAKE_SOURCE_DIR}/src/aykeys/LhaArchive.cpp
    ${CMAKE_SOURCE_DIR}/src/aykeys/ElectricDuet.cpp
    ${CMAKE_SOURCE_DIR}/src/aykeys/Mb1Player.cpp
    ${CMAKE_SOURCE_DIR}/src/aykeys/Pt3Player.cpp
    ${CMAKE_SOURCE_DIR}/src/aykeys/Pt3Tables.cpp
    ${CMAKE_SOURCE_DIR}/src/Pom2Theme.cpp
    ${CMAKE_SOURCE_DIR}/src/UiFonts.cpp
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp
    ${IMGUI_DIR}/backends/imgui_impl_opengl3.cpp
)
target_include_directories(aykeys_ui_probe PRIVATE
    ${CMAKE_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR} ${IMGUI_DIR})
target_compile_definitions(aykeys_ui_probe PRIVATE GLFW_INCLUDE_NONE)
if(APPLE)
    target_compile_definitions(aykeys_ui_probe PRIVATE GL_SILENCE_DEPRECATION)
endif()
target_link_libraries(aykeys_ui_probe PRIVATE pom2_core_test ${GLFW_TARGET} ${OPENGL_LIBRARIES})
endif()

# ─── HGR / DHGR Paint editor window, at four sizes and two UI scales ───────
# The editor (src/hgrpaint, POM2's host) drawn off screen in every state that
# changes its layout — tools, DHGR / GR, the file browser and the import
# preview — at 1500x900 down to 800x560, UI scale 1.0 and 1.5; the Page
# Monitor (src/hgrpaint/PageMonitorView) at the same sizes, one pane, split,
# hovered and zoomed; then the HGR Sprite Editor (src/hgrsprite) at 380 to
# 1340 x 750.
# Saves a PNG of each under probeOutDir()/paint_ui and fails when a window of
# the editor clips its content (or needs a horizontal bar outside the
# canvas). Needs a GL 3.2 context (exits 77 without one), hence a probe.
if(TARGET pom2_core_test)
add_executable(paint_ui_probe EXCLUDE_FROM_ALL
    paint_ui_probe.cpp
    ${CMAKE_SOURCE_DIR}/src/Pom2HgrPaintHost.cpp
    ${CMAKE_SOURCE_DIR}/src/NativeFileDialog.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/Cam16.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/DhgrNtsc8Palette.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrConvert.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrImageDecode.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrPaintEditor.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrPaintEditor_Dialogs.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrPaintEditor_Layout.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrPaintEditor_Text.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrPaintEditor_Magnifier.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrPaintEditor_Pattern.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrPaintEditor_Font.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/FontLibrary.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/PaintFont.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/TrueTypeFace.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrPaintModel.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/PageMonitorView.cpp
    ${CMAKE_SOURCE_DIR}/src/textpaint/TextArt.cpp
    ${CMAKE_SOURCE_DIR}/src/textpaint/TextEditor.cpp
    ${CMAKE_SOURCE_DIR}/src/textpaint/TextEditor_Import.cpp
    ${CMAKE_SOURCE_DIR}/src/textpaint/TextEditor_Layout.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrsprite/HgrSpriteAsmExport.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrsprite/HgrSpriteBlit.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrsprite/HgrSpriteEditor.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrsprite/HgrSpriteStudio.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrsprite/HgrSpriteSheet.cpp
    ${CMAKE_SOURCE_DIR}/src/PinchZoom_ImGui.cpp
    ${CMAKE_SOURCE_DIR}/src/Pom2Theme.cpp
    ${CMAKE_SOURCE_DIR}/src/UiFonts.cpp
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp
    ${IMGUI_DIR}/backends/imgui_impl_opengl3.cpp
)
if(APPLE)
    target_sources(paint_ui_probe PRIVATE ${CMAKE_SOURCE_DIR}/src/NativeFileDialog_mac.mm)
    target_link_libraries(paint_ui_probe PRIVATE "-framework Cocoa")
endif()
target_compile_definitions(paint_ui_probe PRIVATE
    POM2_PROBE_FONT="${CMAKE_SOURCE_DIR}/fonts/DejaVuSans.ttf")
target_include_directories(paint_ui_probe PRIVATE
    ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/hgrpaint
    ${CMAKE_CURRENT_SOURCE_DIR} ${IMGUI_DIR})
target_compile_definitions(paint_ui_probe PRIVATE GLFW_INCLUDE_NONE)
if(APPLE)
    target_compile_definitions(paint_ui_probe PRIVATE GL_SILENCE_DEPRECATION)
endif()
target_link_libraries(paint_ui_probe PRIVATE pom2_core_test ${GLFW_TARGET} ${OPENGL_LIBRARIES})
endif()

# ─── `make probes` — one command that builds every EXCLUDE_FROM_ALL tool ──
# The probes are deliberately not ctest tests (see the header of this file):
# they assert nothing reproducible, several need media that is not in the
# tree, and a few take minutes. But "not a test" had drifted into "not
# buildable in practice": nobody knows the two dozen target names, so the
# 2026-09-07 corpus sweep concluded "no built binary can boot an HDV" while
# `hdv_boot_dump` sat right here, compiling fine, one `make` away.
#
# This aggregate fixes that without putting a minute-long eyeball tool into
# the default build or the default ctest run:
#     make probes           # build them all, catch the bit-rot
#     make hdv_boot_dump    # …or just the one you need
# Targets are added through if(TARGET) so a probe guarded by a missing
# dependency (the GL ones) drops out instead of failing configuration. Keep
# this LAST: nothing here registers a test, so the two directory-wide test
# sweeps above still cover everything.

# ═══ Bug hunt #12 (2026-09-09) — core: Disk II writes, SmartPort, timing ═══

# ── The accelerator clock fan-out runs at chunk granularity ──────────────
# The frame's budget has been chunk-granular since 2026-09-09 while
# refreshAcceleratorClock() stayed frame-granular; a TransWarp slow window
# opening or closing mid-frame then left every emuCycles consumer 2.6x (and
# 2.9x the other way) off for a whole frame.
pom2_add_headless_test(test_accelerator_clock_chunk
    NAME accelerator_clock_chunk TIMEOUT 30
    SOURCES accelerator_clock_chunk_test.cpp
    LINK_LIBRARIES pom2_core_test)

# ── The Phasor's AY clock scale is a timeline quantity ───────────────────
# A $C0(8+s)D mode switch must not retune the ~40 ms of stamped writes the
# render cursor has not reached yet (1997 Hz coming out at 3996 Hz, one
# octave, 40 ms early).
pom2_add_headless_test(test_phasor_mode_scale_timeline
    NAME phasor_mode_scale_timeline TIMEOUT 30
    SOURCES phasor_mode_scale_timeline_test.cpp
    LINK_LIBRARIES pom2_core_test)

# ── The SmartPort bus blob is self-delimiting — including the old one ────
# The id table was four entries until 2026-09-08 and eight after, and both
# owners hand the loader the remainder of THEIR blob. A loader that cannot see
# where the table ends eats the owner's tail and invents chain numbers.
add_executable(test_smartport_bus_blob_compat
    smartport_bus_blob_compat_test.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortBusDevice.cpp
)
target_include_directories(test_smartport_bus_blob_compat PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME smartport_bus_blob_compat COMMAND test_smartport_bus_blob_compat)
set_tests_properties(smartport_bus_blob_compat PROPERTIES TIMEOUT 10)

# ── A SmartPort bay past unitCount() is invisible to the guest ───────────
# The card has eight bays but answers for `unitCount()` of them. The SmartPort
# call engine enforced that; $C0n0 unit-select did not — it folded on
# kMaxUnits, so a guest reached (and wrote) a bay outside bayCount().
add_executable(test_smartport_unit_visibility
    smartport_unit_visibility_test.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortCard.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPort35Unit.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHdvUnit.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortUnit.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
    ${CMAKE_SOURCE_DIR}/src/SlotBus.cpp
)
target_include_directories(test_smartport_unit_visibility PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_smartport_unit_visibility PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
add_test(NAME smartport_unit_visibility COMMAND test_smartport_unit_visibility
    WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
set_tests_properties(smartport_unit_visibility PROPERTIES TIMEOUT 10)

# ── Disk II write-burst boundaries ───────────────────────────────────────
# Pins the two flush boundaries that mis-filed a write burst:
# commitInFlightWrite() re-bases writeStartTime (so a mid-burst
# flushPendingWrites / insert / eject is transparent on the medium), and a
# stepper pulse commits the burst BEFORE the head moves (so a write to one
# track cannot land on its neighbour). Drives the real LSS through
# roms/diskii_p6.rom; skips (77) without it.
add_executable(test_diskii_write_burst
    diskii_write_burst_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/SlotBus.cpp
)
target_include_directories(test_diskii_write_burst PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME diskii_write_burst COMMAND test_diskii_write_burst
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(diskii_write_burst PROPERTIES TIMEOUT 30 SKIP_RETURN_CODE 77)

# ── A nibble write must not destroy a WOZ quarter-track ──────────────────
# writeNibbleAt took the non-WOZ branch on a WOZ image: its
# invalidateWholeTrack cleared bitStream[qt], which expandTrackBits refuses
# to rebuild for a WOZ, so the quarter-track was left with zero bit cells and
# zero flux events — the track vanished from the medium. Pure DiskImage unit
# test, synthetic WOZ1, no ROMs needed.
add_executable(test_woz_nibble_write
    woz_nibble_write_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
)
target_include_directories(test_woz_nibble_write PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME woz_nibble_write COMMAND test_woz_nibble_write)
set_tests_properties(woz_nibble_write PROPERTIES TIMEOUT 10)

# ─── Snapshot loaders never half-apply (bug hunt #13, 2026-09-09) ────────
# The objects BELOW a card — nested in a card blob or in Memory's MEX
# trailer — are outside card_snapshot_contract's catalog sweep. Pins the two
# rules they broke: no live state a snapshot cannot carry (a SmartPort INIT
# to device 0), and "refused ⇒ nothing changed" (the bus device's rx_ and the
# SCC's device-wide header).
add_executable(test_snapshot_partial_apply
    snapshot_partial_apply_test.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortBusDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Scc8530Device.cpp
)
target_include_directories(test_snapshot_partial_apply
    PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME snapshot_partial_apply COMMAND test_snapshot_partial_apply)
set_tests_properties(snapshot_partial_apply PROPERTIES TIMEOUT 10)

# ─── The built-in virtual network (the transport with no libslirp) ─────────
# The test is the guest AND, through the NatHost.h seam, the remote peer, with
# its own clock: codec, the loopback fence as a table (the gateway is NOT the
# host's loopback; one opt-in opens it and nothing else), ARP / ping / DHCP,
# DNS answered from the host resolver with ONE lookup per name however often
# the guest repeats itself, UDP (replies only from an address written to),
# TCP (handshake held for the host connect, window and MSS, retransmission,
# both closes, refusal as a reset). Then the same over real sockets on
# 127.0.0.1, where a listener is reached with the opt-in and never without.
add_executable(test_builtin_nat
    builtin_nat_test.cpp
    ${CMAKE_SOURCE_DIR}/src/BuiltinNatBackend.cpp
    ${CMAKE_SOURCE_DIR}/src/NatPacket.cpp
    ${CMAKE_SOURCE_DIR}/src/NatDhcp.cpp
    ${CMAKE_SOURCE_DIR}/src/NatDns.cpp
    ${CMAKE_SOURCE_DIR}/src/NatUdp.cpp
    ${CMAKE_SOURCE_DIR}/src/NatTcp.cpp
    ${CMAKE_SOURCE_DIR}/src/NatHostSockets.cpp
    ${CMAKE_SOURCE_DIR}/src/W5100NameResolver.cpp)
target_include_directories(test_builtin_nat PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(NOT EMSCRIPTEN)
    target_link_libraries(test_builtin_nat PRIVATE ${POM2_NATIVE_DNS_LIB})
endif()
if(UNIX AND NOT APPLE)
    target_link_libraries(test_builtin_nat PRIVATE Threads::Threads)
endif()
if(WIN32)
    target_link_libraries(test_builtin_nat PRIVATE ws2_32)
endif()
add_test(NAME builtin_nat COMMAND test_builtin_nat)
set_tests_properties(builtin_nat PROPERTIES TIMEOUT 90)

# Real IP65 driver and TCP/IP stack executed on POM2's 6502, through the
# slot bus and MACRAW -> built-in NAT -> local host server. Utilities are
# the unchanged executables extracted from sbabcoc/Uthernet2's disks.
if(TARGET pom2_core_test AND NOT EMSCRIPTEN)
    add_executable(test_uthernet2_ip65 uthernet2_ip65_integration_test.cpp)
    target_link_libraries(test_uthernet2_ip65 PRIVATE pom2_core_test)
    foreach(_uthernet_mode ip65 telnet gopher)
        if(_uthernet_mode STREQUAL "ip65")
            set(_uthernet_fixture ip65test)
        else()
            set(_uthernet_fixture ${_uthernet_mode})
        endif()
        add_test(NAME uthernet2_${_uthernet_mode}_integration
            COMMAND test_uthernet2_ip65 ${_uthernet_mode}
                ${CMAKE_CURRENT_SOURCE_DIR}/fixtures/uthernet2/${_uthernet_fixture}.bin)
        set_tests_properties(uthernet2_${_uthernet_mode}_integration PROPERTIES
            TIMEOUT 90 LABELS "network;integration")
    endforeach()
endif()

# ─── The libslirp half of the loopback perimeter (bug hunt #14, 2026-09-09) ─
# `cfg.disable_host_loopback` only refuses the ALIAS route (10.0.2.2); a
# guest frame naming 127.0.0.1 directly was dialled by slirp with the shipped
# defaults. The backend drops 127/8, 0/8 and 169.254/16 destinations itself
# unless `uthernet_allow_loopback` opts in. Skips (77) without libslirp.
add_executable(test_slirp_loopback_fence
    slirp_loopback_fence_test.cpp
    ${CMAKE_SOURCE_DIR}/src/SlirpNetworkBackend.cpp)
target_include_directories(test_slirp_loopback_fence PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(POM2_SLIRP_TARGET)
    target_link_libraries(test_slirp_loopback_fence PRIVATE ${POM2_SLIRP_TARGET})
    target_compile_definitions(test_slirp_loopback_fence PRIVATE POM2_HAVE_SLIRP)
endif()
if(UNIX AND NOT APPLE)
    target_link_libraries(test_slirp_loopback_fence PRIVATE Threads::Threads)
endif()
add_test(NAME slirp_loopback_fence COMMAND test_slirp_loopback_fence)
set_tests_properties(slirp_loopback_fence PROPERTIES TIMEOUT 60 SKIP_RETURN_CODE 77)

# ─── The notch must never strand blocks the guest already wrote (hunt #14) ─
# Write-protect is the notch on the disk (CLAUDE.md), and the media panels
# flip it on a MOUNTED image. `takeWriteBack()` gated on `isWriteProtected()`,
# which includes that notch, so a disk protected AFTER a guest write reported
# a successful save and then ejected the write away. See the file header.
add_executable(test_block512_notch_flush
    block512_notch_flush_test.cpp
    ${POM2_TEST_CORE_SOURCES}
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHardDiskCard.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
)
target_include_directories(test_block512_notch_flush
    PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_block512_notch_flush PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_block512_notch_flush PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_block512_notch_flush PRIVATE winmm)
endif()
add_test(NAME block512_notch_flush COMMAND test_block512_notch_flush)
set_tests_properties(block512_notch_flush PROPERTIES TIMEOUT 10)

# ─── HDV slot-ROM driver: the full (carry, A) contract of every arm ───────
# ProDOS 8 TRM § 6.3 requires A = 0 on a successful driver call. READ fell out
# of its 512-byte loop into `CLC / RTS` with A = the last byte of the block.
# See the file header.
add_executable(test_hdv_driver_result
    hdv_driver_result_test.cpp
    ${POM2_TEST_CORE_SOURCES}
    ${CMAKE_SOURCE_DIR}/src/ProDOSHardDiskCard.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
)
target_include_directories(test_hdv_driver_result PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_hdv_driver_result PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_hdv_driver_result PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_hdv_driver_result PRIVATE winmm ws2_32)
endif()
add_test(NAME hdv_driver_result COMMAND test_hdv_driver_result)
set_tests_properties(hdv_driver_result PROPERTIES TIMEOUT 10)

# ─── A SmartPort call must report its OWN outcome (hunt #15) ─────────────────────────
# `SmartPortCard` has two front doors on the same units. The ProDOS driver
# ($Cn0A) latches failures in the legacy `ioError_` word, which only a
# $C0n0/1/2 register write clears; the $CE00 SmartPort handler writes none of
# those and ends with `LDA $C0nF` on every path. One legitimately failing
# ProDOS read therefore made every later SmartPort READ/STATUS return
# carry-set + $27 with the payload already delivered.
add_executable(test_smartport_call_error_isolation
    smartport_call_error_isolation_test.cpp
    ${POM2_TEST_CORE_SOURCES}
    ${CMAKE_SOURCE_DIR}/src/SmartPort35Unit.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortCard.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHdvUnit.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortUnit.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
)
target_include_directories(test_smartport_call_error_isolation
    PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_smartport_call_error_isolation PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_smartport_call_error_isolation PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_smartport_call_error_isolation PRIVATE winmm)
endif()
add_test(NAME smartport_call_error_isolation
         COMMAND test_smartport_call_error_isolation)
set_tests_properties(smartport_call_error_isolation PROPERTIES TIMEOUT 10)

# ─── The 3.5" guest-write path: writeFlux -> decodeAndCommit ──────────────
# Nothing exercised it before. It commits by what the CELLS say, and it
# filtered on the track but not on the latched head — so a sector whose side
# byte disagreed with the head landed on the far side of the platter (11
# blocks at track 20).
add_executable(test_sony35_write_head
    sony35_write_head_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
)
target_include_directories(test_sony35_write_head PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_sony35_write_head PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
add_test(NAME sony35_write_head COMMAND test_sony35_write_head)
set_tests_properties(sony35_write_head PROPERTIES TIMEOUT 15)

# ─── AI control server: the /mem bank parameter (bug hunt #16) ────────────
# `bank` used to be `bank == "aux"` with no else-branch, so every other value
# was served from the main bank behind a 200 — and `main` is the RAW array, so
# Language-Card RAM had no reachable spelling at all while the Debugger panel
# and the Memory viewer showed it at the same address. Adds `bank=cpu`
# (peekCpuView) and makes an unknown bank a 400. Same link line as
# test_ai_control_server: the endpoint needs the whole controller graph.
add_executable(test_ai_control_mem_bank
    ai_control_mem_bank_test.cpp
    ${CMAKE_SOURCE_DIR}/src/AiControlServer.cpp
    ${CMAKE_SOURCE_DIR}/src/TextScreenCapture.cpp
    ${CMAKE_SOURCE_DIR}/src/AiControlServer_Printer.cpp
    ${CMAKE_SOURCE_DIR}/src/PrinterPortControl.cpp
    ${CMAKE_SOURCE_DIR}/src/CentronicsPrinter.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleParallelCard.cpp
    ${CMAKE_SOURCE_DIR}/src/GrapplerClassicCard.cpp
    ${CMAKE_SOURCE_DIR}/src/GrapplerCard.cpp
    ${CMAKE_SOURCE_DIR}/src/PrinterCard.cpp
    ${CMAKE_SOURCE_DIR}/src/SuperSerialCard.cpp
    ${CMAKE_SOURCE_DIR}/src/SuperSerialCard_Lines.cpp
    ${CMAKE_SOURCE_DIR}/src/MediaMount.cpp
    ${CMAKE_SOURCE_DIR}/src/SystemProfile.cpp
    ${CMAKE_SOURCE_DIR}/src/MachineSnapshot.cpp
    ${CMAKE_SOURCE_DIR}/src/RewindBuffer.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_ChatMauve.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Beam.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_LoRes7M.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Burst.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_OeDemod.cpp
    ${CMAKE_SOURCE_DIR}/src/ColourBurst.cpp
    ${CMAKE_SOURCE_DIR}/src/PalColourEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/BurstMonitor.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleWinNtsc.cpp
    ${CMAKE_SOURCE_DIR}/src/LeChatMauveCard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController_Socket.cpp
    ${CMAKE_SOURCE_DIR}/src/ZipChip.cpp
    ${CMAKE_SOURCE_DIR}/src/FastChip.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController_Storage.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController_Clock.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController_TimeTravel.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController_Input.cpp
    ${CMAKE_SOURCE_DIR}/src/EmulationController_Reset.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/Block512Backing_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSVolume.cpp
    ${CMAKE_SOURCE_DIR}/src/HostFileTag.cpp
    ${CMAKE_SOURCE_DIR}/src/ProDOSHostNameMap.cpp
    ${CMAKE_SOURCE_DIR}/src/BlockWriteBackExecutor.cpp
    ${CMAKE_SOURCE_DIR}/src/IIcExternalSmartPort.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortBusDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Debugger.cpp
    ${CMAKE_SOURCE_DIR}/src/OsCallTrace.cpp
    ${CMAKE_SOURCE_DIR}/src/OsCallTrace_Guest.cpp
    ${CMAKE_SOURCE_DIR}/src/FloppySoundDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/MouseCard.cpp
    ${CMAKE_SOURCE_DIR}/src/MouseCardAppleWin.cpp
    ${CMAKE_SOURCE_DIR}/src/IIcMouse.cpp
    ${CMAKE_SOURCE_DIR}/src/M68705P3.cpp
    ${CMAKE_SOURCE_DIR}/src/MC6821.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_link_libraries(test_ai_control_mem_bank PRIVATE pom2_core_test)
target_include_directories(test_ai_control_mem_bank PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${IMGUI_DIR})     # miniaudio.h location for FloppySoundDevice
if(UNIX AND NOT APPLE)
    target_link_libraries(test_ai_control_mem_bank PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_ai_control_mem_bank PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_ai_control_mem_bank PRIVATE winmm ws2_32)
endif()
add_test(NAME ai_control_mem_bank COMMAND test_ai_control_mem_bank)
set_tests_properties(ai_control_mem_bank PROPERTIES TIMEOUT 60)

# ─── Disk II head reach + weak-zone MAME parity (bug hunt #16) ───────────
# Two READ-path pins:
#   1. the head must reach every whole track the WOZ quarter-track map can
#      carry (40), not stop at the 35-track .dsk count — MAME
#      `floppy_image_device::seek_phase_w` clamps to (drive tracks - 1) * 4;
#   2. an erased stretch must read as a weak zone: many distinct bytes and
#      a DIFFERENT pattern on each revolution (MAME's 4 µs / 50 % pulse
#      train), while staying deterministic for rewind.
# Builds its own WOZ1 fixtures in the temp dir, needs no ROM and no media.
add_executable(test_diskii_track_reach_weak
    diskii_track_reach_weak_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/SlotBus.cpp
)
target_include_directories(test_diskii_track_reach_weak
    PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_diskii_track_reach_weak PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_diskii_track_reach_weak PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_diskii_track_reach_weak PRIVATE winmm)
endif()

add_test(NAME diskii_track_reach_weak COMMAND test_diskii_track_reach_weak)
set_tests_properties(diskii_track_reach_weak PROPERTIES TIMEOUT 20)

# Synthetic WOZ protection signals: independent flux oracle and controller cadence.
add_executable(test_disk_protection_signals
    disk_protection_signals_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/SlotBus.cpp
)
target_include_directories(test_disk_protection_signals
    PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_disk_protection_signals PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_disk_protection_signals PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_disk_protection_signals PRIVATE winmm)
endif()

add_test(NAME disk_protection_flux COMMAND test_disk_protection_signals flux)
add_test(NAME diskii_read_cadence COMMAND test_disk_protection_signals cadence)
set_tests_properties(disk_protection_flux diskii_read_cadence PROPERTIES TIMEOUT 30)


# ─── Two ctest entries that check the build's own contracts (hunt #16) ────
# sdk_component_excluded: the developer SDK (libpom2_core.a, headers, the
# CMake package) must stay off a plain `cmake --install` — every packager
# runs the plain form, and until 2026-09-09 every AppImage, .deb and tarball
# shipped 55 MB of it. test_property_sweep: reads the GENERATED
# CTestTestfile back and fails on any entry the directory-wide sweeps at the
# end of this file missed (a test registered after them).
add_test(NAME sdk_component_excluded
         COMMAND ${CMAKE_COMMAND}
                 -DINSTALLFILE=${CMAKE_BINARY_DIR}/cmake_install.cmake
                 -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckSdkComponentExcluded.cmake)
add_test(NAME test_property_sweep
         COMMAND ${CMAKE_COMMAND}
                 -DCTESTFILE=${CMAKE_CURRENT_BINARY_DIR}/CTestTestfile.cmake
                 -DFLOOR=${POM2_TEST_TIMEOUT_FLOOR}
                 -DSCALE=${POM2_CTEST_TIMEOUT_SCALE}
                 -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckTestProperties.cmake)

# ─── SSI263 phoneme map / FILFREQ decode (bug hunt #16) ──────────────────
# Pins the phoneme CODE -> PCM table INDEX mapping (AppleWin indexes
# g_nPhonemeInfo[] by code-2, and code $00 is the PA pause = silence) and
# the SSI263's A2-only FILFREQ decode (registers 4..7 all land on FILFREQ).
add_executable(test_ssi263_phoneme_map
    ssi263_phoneme_map_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Formant.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263Native.cpp
    ${CMAKE_SOURCE_DIR}/src/Ssi263PhonemeData.cpp
)
target_include_directories(test_ssi263_phoneme_map PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME ssi263_phoneme_map COMMAND test_ssi263_phoneme_map)
set_tests_properties(ssi263_phoneme_map PROPERTIES TIMEOUT 20)

# ─── AY-3-8910 noise reset state (bug hunt #16) ──────────────────────────
# Pins the noise generator's output on the first base tick after a reset
# against MAME's `noise_output() = m_rng & 1` with `m_rng` seeded to 1.
# Header-only synth core, so no extra sources.
add_executable(test_ay_noise_reset ay_noise_reset_state_test.cpp)
target_include_directories(test_ay_noise_reset PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME ay_noise_reset_state COMMAND test_ay_noise_reset)
set_tests_properties(ay_noise_reset_state PROPERTIES TIMEOUT 5)

# ─── AY-3-8913 voicing (AUDIO-014) ───────────────────────────────────────
# The 8910 tick model hashed against the tree before the voicing existed;
# the 8913's equality comparators: held tone (12-bit wrap) and envelope
# (16-bit, two matches), lock-step after /RESET, noise and held-address reads.
add_executable(test_ay8913_voicing ay8913_voicing_test.cpp)
target_include_directories(test_ay8913_voicing PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME ay8913_voicing COMMAND test_ay8913_voicing)
set_tests_properties(ay8913_voicing PROPERTIES TIMEOUT 15)

# ─── The //c+ MIG and the hub agree, and the //c answers its status reads ─
# Bug hunt #17: `$C028` -> bank 0 cleared only the hub's copy of "internal
# 3.5" selected" while the snapshot serialised the profile's; a restored MIG
# blob never reached the hub (the internal Sony unreachable after a rewind);
# and RDDHIRES ($C079-$C07F odd) / RDVBLMSK ($C041) answered the floating bus
# on a //c where MAME's c000_iic_r answers the latch. ROM-optional.
add_executable(test_iic_mig_hub_sync
    iic_mig_hub_sync_test.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_iic_mig_hub_sync PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_iic_mig_hub_sync PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_iic_mig_hub_sync PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_iic_mig_hub_sync PRIVATE winmm)
endif()
add_test(NAME iic_mig_hub_sync
         COMMAND test_iic_mig_hub_sync
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(iic_mig_hub_sync PROPERTIES TIMEOUT 30)

# The //c Plus ROM's own 5.25" block driver, write then read back.
add_executable(test_iicplus_rom_blockwrite iicplus_rom_blockwrite_test.cpp)
target_link_libraries(test_iicplus_rom_blockwrite PRIVATE pom2_core_test)
add_test(NAME iicplus_rom_blockwrite
         COMMAND test_iicplus_rom_blockwrite
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(iicplus_rom_blockwrite PROPERTIES TIMEOUT 120)

# ─── HGR paint fill at the canvas edge columns (bug hunt #17) ─────────────
# fillRegion floods by PERCEIVED colour, and the NTSC sliding window has no
# context at x = 0/1 and x = 279, so those columns decode as a colour of their
# own and the flood used to stop one column short — 192 of the 7680 visible
# page bytes left holding the old picture on every chromatic recolour. Drives
# the model through the REAL Apple2Display painter.
add_executable(test_hgr_paint_fill_edge
    hgr_paint_fill_edge_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_ChatMauve.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Beam.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_LoRes7M.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_Burst.cpp
    ${CMAKE_SOURCE_DIR}/src/Apple2Display_OeDemod.cpp
    ${CMAKE_SOURCE_DIR}/src/ColourBurst.cpp
    ${CMAKE_SOURCE_DIR}/src/PalColourEncoder.cpp
    ${CMAKE_SOURCE_DIR}/src/BurstMonitor.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleWinNtsc.cpp
    ${CMAKE_SOURCE_DIR}/src/LeChatMauveCard.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrPaintModel.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/Cam16.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/DhgrNtsc8Palette.cpp
    ${CMAKE_SOURCE_DIR}/src/hgrpaint/HgrConvert.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_hgr_paint_fill_edge PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_hgr_paint_fill_edge PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_hgr_paint_fill_edge PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_hgr_paint_fill_edge PRIVATE winmm)
endif()
add_test(NAME hgr_paint_fill_edge COMMAND test_hgr_paint_fill_edge)
set_tests_properties(hgr_paint_fill_edge PROPERTIES TIMEOUT 60)

# ─── Cassette hostile input + //c I/O fence (bug hunt #17) ───────────────
# WAVE_FORMAT_EXTENSIBLE, a `data` chunk longer than the file, a DC-biased
# rip, the auto-started capture's phase, and $C060/$C068 reaching the deck on
# a //c (the 40/80-column switch there). Round trips through the real ROM.
add_executable(test_cassette_hostile
    cassette_hostile_test.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_cassette_hostile PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_cassette_hostile PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(test_cassette_hostile PRIVATE
        "-framework CoreAudio" "-framework AudioToolbox" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(test_cassette_hostile PRIVATE winmm)
endif()
add_test(NAME cassette_hostile COMMAND test_cassette_hostile
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(cassette_hostile PROPERTIES TIMEOUT 30)

# ─── Bug hunt #17: the SDLC seams a LocalTalk frame crosses ───────────────
# WR0 Send Abort left the one-byte transmit buffer loaded, so the first byte
# of the retransmission was discarded and the aborted frame's stale byte
# opened the next one; and `receiveFrame` shoved a whole frame into a FIFO
# that signals full at two bytes, losing everything past it with neither the
# overrun bit nor End Of Frame reaching RR1. Device-only, no ROM needed.

add_executable(test_scc8530_sdlc_recovery
    scc8530_sdlc_recovery_test.cpp
    ${CMAKE_SOURCE_DIR}/src/Scc8530Device.cpp
)
target_include_directories(test_scc8530_sdlc_recovery
    PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME scc8530_sdlc_recovery COMMAND test_scc8530_sdlc_recovery)
set_tests_properties(scc8530_sdlc_recovery PROPERTIES TIMEOUT 10)


# ─── Bug hunt #17: the card's 65C02 ran at the caller's granularity ───────
# `M6502::run(n)` overshoots to the end of the instruction and the surplus
# was dropped, so the card's clock depended on the slice size — and the slot
# bus is fanned out from M6502::step(), one host instruction (2-7 cycles) at
# a time, where the card ran +22 % fast against its own SCC. The pin is the
# invariant: the same firmware must cost the same Apple II cycles at every
# granularity. ROM-gated: SKIPs cleanly.

add_executable(test_workstation_card_pacing
    workstation_card_pacing_test.cpp
    ${CMAKE_SOURCE_DIR}/src/WorkstationCard.cpp
    ${CMAKE_SOURCE_DIR}/src/Scc8530Device.cpp
    ${POM2_TEST_CORE_SOURCES}
)
target_include_directories(test_workstation_card_pacing
    PRIVATE ${CMAKE_SOURCE_DIR}/src)
if(UNIX AND NOT APPLE)
    target_link_libraries(test_workstation_card_pacing PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
add_test(NAME workstation_card_pacing
         COMMAND test_workstation_card_pacing
         WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(workstation_card_pacing PROPERTIES
    TIMEOUT 30 SKIP_RETURN_CODE 77)

# Manual protected-disk integration evidence; deliberately no ctest gate.
if(TARGET pom2_core_test)
    add_executable(protected_disk_boot_probe EXCLUDE_FROM_ALL protected_disk_boot_probe.cpp)
    target_link_libraries(protected_disk_boot_probe PRIVATE pom2_core_test)
    add_executable(nox_mb4c_boot_probe EXCLUDE_FROM_ALL nox_mb4c_boot_probe.cpp)
    target_link_libraries(nox_mb4c_boot_probe PRIVATE pom2_core_test)
    # A2osX (disks_3.5) on a //e or a //c assembled piece by piece.
    add_executable(a2osx_boot_probe EXCLUDE_FROM_ALL a2osx_boot_probe.cpp)
    target_link_libraries(a2osx_boot_probe PRIVATE pom2_core_test)
    add_executable(os_trace_probe EXCLUDE_FROM_ALL os_trace_probe.cpp)
    target_link_libraries(os_trace_probe PRIVATE pom2_core_test)
    # DIX's automatic mode on the fresh-install //e PAL (VALIDATION-002).
    add_executable(dix_auto_tour_probe EXCLUDE_FROM_ALL dix_auto_tour_probe.cpp)
    target_link_libraries(dix_auto_tour_probe PRIVATE pom2_core_test)
    # grouik_sync_probe — manual: replays French Touch's own "IRL" sync
    # annotations (DIX loader.a, CCII part1.a) against POM2's beam.
    add_executable(grouik_sync_probe EXCLUDE_FROM_ALL grouik_sync_probe.cpp)
    target_link_libraries(grouik_sync_probe PRIVATE pom2_core_test)
endif()

# lss_window_probe — manual: how long each nibble keeps bit 7 set in the read
# latch, with Apple's P6 (second argument) or POM2's own sequencer (none).
add_executable(lss_window_probe EXCLUDE_FROM_ALL
    lss_window_probe.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/SlotBus.cpp
)
target_include_directories(lss_window_probe PRIVATE ${CMAKE_SOURCE_DIR}/src)

# lss_write_probe — manual: the flux an RWTS-shaped write burst lays on a WOZ,
# Apple's P6 against POM2's own sequencer, transition for transition.
add_executable(lss_write_probe EXCLUDE_FROM_ALL
    lss_write_probe.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImageWozFlux.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_WriteBack.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskImage_Catalog.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Cycles.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Sequencer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskIICard_Trace.cpp
    ${CMAKE_SOURCE_DIR}/src/IWMDevice.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Bitstream.cpp
    ${CMAKE_SOURCE_DIR}/src/Disk35Image_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Gcr.cpp
    ${CMAKE_SOURCE_DIR}/src/SmartPortHub.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive.cpp
    ${CMAKE_SOURCE_DIR}/src/Sony35Drive_Session.cpp
    ${CMAKE_SOURCE_DIR}/src/SlotBus.cpp
)
target_include_directories(lss_write_probe PRIVATE ${CMAKE_SOURCE_DIR}/src)

# The Sirius Joyport gameplay probes — manual: each takes a ROM, a Disk II
# PROM and a commercial disk (Bandits, Wavy Navy) on its command line, none of
# which a runner has. Registered as ctest tests by mistake on 2026-11-06, they
# could only ever return 77, and CI's skip check fails on that.
add_executable(test_sirius_joyport_game EXCLUDE_FROM_ALL sirius_joyport_game_probe.cpp)
target_include_directories(test_sirius_joyport_game PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(test_sirius_joyport_game PRIVATE pom2_core_test)
add_executable(test_sirius_joyport_bandits EXCLUDE_FROM_ALL sirius_joyport_bandits_probe.cpp)
target_include_directories(test_sirius_joyport_bandits PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(test_sirius_joyport_bandits PRIVATE pom2_core_test)

set(POM2_PROBE_TARGETS
    test_sirius_joyport_game
    test_sirius_joyport_bandits
    a2osx_boot_probe
    os_trace_probe
    artifact_probe
    c2plus_boot_probe
    cffa_boot_dump
    copy2plus_boot_dump
    dd2_ay_trace
    dix_auto_tour_probe
    grouik_sync_probe
    dix_menu_raster_probe
    dix_return_crash_probe
    iic_a2fc_printer_port_probe
    als_boot_probe
    premium_softcard_probe
    hdv_boot_dump
    hero_probe
    iicplus_boot_probe
    madef_phase_probe
    oldskool_crash_probe
    oldskool_raster_probe
    nox_mb4c_boot_probe
    protected_disk_boot_probe
    render_total_replay_modes
    rom_fetch_live_probe
    test_choplifter_iie_trace
    test_iic_dual_boot_trace
    test_iicplus_boot_trace
    test_total_replay_boot_trace
    u5_woz_save_probe
    lss_window_probe
    lss_write_probe
    porte_parole_probe
    musicsystem_probe
    heatmap_ui_probe
    disk_inspector_ui_probe
    crt_settings_ui_probe
    vidhd_panel_ui_probe
    imagewriter_ui_probe
    adtpro_server_ui_probe
    aykeys_ui_probe
    paint_ui_probe
)
set(_pom2_probe_present)
foreach(_pom2_p IN LISTS POM2_PROBE_TARGETS)
    if(TARGET ${_pom2_p})
        list(APPEND _pom2_probe_present ${_pom2_p})
    endif()
endforeach()
if(_pom2_probe_present)
    add_custom_target(probes DEPENDS ${_pom2_probe_present})
    list(LENGTH _pom2_probe_present _pom2_probe_count)
    message(STATUS "POM2: ${_pom2_probe_count} probe targets available "
                   "via `make probes`")
endif()

if(TARGET pom2_core_test)
pom2_add_headless_test(test_iic_mouse_firmware
    NAME iic_mouse_firmware TIMEOUT 15 PORTABLE
    SOURCES iic_mouse_firmware_test.cpp
    LINK_LIBRARIES pom2_core_test)
endif()

if(TARGET pom2_core_test)
pom2_add_headless_test(test_iic_mouse_lle
    NAME iic_mouse_lle TIMEOUT 15 PORTABLE
    SOURCES iic_mouse_lle_test.cpp
    LINK_LIBRARIES pom2_core_test)
endif()

if(TARGET pom2_core_test)
pom2_add_headless_test(test_iic_acia_idle
    NAME iic_acia_idle TIMEOUT 15 PORTABLE
    SOURCES iic_acia_idle_test.cpp
    LINK_LIBRARIES pom2_core_test)
endif()

if(TARGET pom2_core_test)
pom2_add_headless_test(test_block_autosave
    NAME block_autosave TIMEOUT 120 PORTABLE
    SOURCES block_autosave_test.cpp
    LINK_LIBRARIES pom2_core_test)
endif()

# The floppy half of the same policy (MediaAutosave.h): 5.25" and 3.5" images
# reach their host files while still mounted. Waits out one retry period.
if(TARGET pom2_core_test)
pom2_add_headless_test(test_floppy_autosave
    NAME floppy_autosave TIMEOUT 180 PORTABLE
    SOURCES floppy_autosave_test.cpp
    LINK_LIBRARIES pom2_core_test)
endif()

# A disk whose LAST save fails when its owner is destroyed (quit, headless
# end, libretro unload, SDK Core) goes to a rescue copy beside the image or
# under the host's fallback folder, and the next launch is told (MediaRescue.h).
if(TARGET pom2_core_test)
pom2_add_headless_test(test_media_rescue
    NAME media_rescue TIMEOUT 30 PORTABLE
    SOURCES media_rescue_test.cpp
    LINK_LIBRARIES pom2_core_test)
endif()

# ─── Videx Videoterm 80-column card (][ / ][+) ────────────────────────────
# MAME a2videoterm port: bus decode + HD6845S register file, the picture
# (9-dot cells, alternate set, scroll/wrap, cursor blink from emuCycles) and
# the TEXT + AN0 soft video switch through Apple2Display, the VDXT snapshot,
# and — ROM-gated, SKIP 77 without the dumps — PR#3 on the real ][+ ROM with
# the real firmware. The first three use a synthetic ROM and font.
if(TARGET pom2_core_test)
pom2_add_headless_test(test_videx_videoterm_bus
    NAME videx_videoterm_bus TIMEOUT 20 PORTABLE
    SOURCES videx_videoterm_bus_test.cpp
    LINK_LIBRARIES pom2_core_test)
pom2_add_headless_test(test_videx_videoterm_render
    NAME videx_videoterm_render TIMEOUT 20 PORTABLE
    SOURCES videx_videoterm_render_test.cpp
    LINK_LIBRARIES pom2_core_test)
pom2_add_headless_test(test_videx_videoterm_snapshot
    NAME videx_videoterm_snapshot TIMEOUT 20 PORTABLE
    SOURCES videx_videoterm_snapshot_test.cpp
    LINK_LIBRARIES pom2_core_test)
pom2_add_headless_test(test_videx_videoterm_boot
    NAME videx_videoterm_boot TIMEOUT 60
    SOURCES videx_videoterm_boot_test.cpp ${CMAKE_SOURCE_DIR}/src/Dos33DiskFs.cpp
    LINK_LIBRARIES pom2_core_test
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(videx_videoterm_boot PROPERTIES SKIP_RETURN_CODE 77)
endif()

# ─── VidHD (Super Hi-Res on a //e) — DISPLAY-001 ──────────────────────────
# AppleWin VidHD port: the $C0n0-2 signature, NEWVIDEO & co. latched off
# motherboard writes, 320 / 320+fill / 640 pictures read from aux RAM
# (RamWorks bank included) through Apple2Display, the VDHD snapshot. No ROM.
if(TARGET pom2_core_test)
pom2_add_headless_test(test_vidhd_card
    NAME vidhd_card TIMEOUT 20 PORTABLE
    SOURCES vidhd_card_test.cpp
    LINK_LIBRARIES pom2_core_test)
endif()
# The Control Panel's rules (VidHDPreferences.h): header-only, no core.
add_executable(test_vidhd_preferences vidhd_preferences_test.cpp)
target_include_directories(test_vidhd_preferences PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME vidhd_preferences COMMAND test_vidhd_preferences)
set_tests_properties(vidhd_preferences PROPERTIES TIMEOUT 5)

# AY tone modulation, all envelope shapes, reset selection and VIA strobes.
add_executable(test_ay_mame_parity ay_mame_parity_test.cpp)
target_include_directories(test_ay_mame_parity PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME ay_mame_parity COMMAND test_ay_mame_parity)
set_tests_properties(ay_mame_parity PROPERTIES TIMEOUT 15)

# The clicks/s diagnostic must leave the pan slider under the pointer.
add_executable(test_audio_mixer_ui
    audio_mixer_ui_test.cpp
    ${CMAKE_SOURCE_DIR}/src/audiomixer/AudioMixer_ImGui.cpp
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp)
target_include_directories(test_audio_mixer_ui PRIVATE ${CMAKE_SOURCE_DIR}/src ${IMGUI_DIR})
add_test(NAME audio_mixer_ui COMMAND test_audio_mixer_ui)
set_tests_properties(audio_mixer_ui PROPERTIES TIMEOUT 10)

add_executable(test_file_path_picker
    file_path_picker_test.cpp
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp)
target_include_directories(test_file_path_picker PRIVATE ${CMAKE_SOURCE_DIR}/src ${IMGUI_DIR})
add_test(NAME file_path_picker COMMAND test_file_path_picker)
set_tests_properties(file_path_picker PROPERTIES TIMEOUT 15)

# A modal that must be answered survives the windows POM2 focuses during its
# first frames: the first-launch ROM offer was closed before it was drawn
# (bug hunt pass 5, 2026-12-17; PersistentModal.h).
add_executable(test_persistent_modal
    persistent_modal_test.cpp
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp)
target_include_directories(test_persistent_modal PRIVATE ${CMAKE_SOURCE_DIR}/src ${IMGUI_DIR})
add_test(NAME persistent_modal COMMAND test_persistent_modal)
set_tests_properties(persistent_modal PROPERTIES TIMEOUT 15)

pom2_add_headless_test(test_rewind_trace
    NAME rewind_trace TIMEOUT 15
    SOURCES rewind_trace_test.cpp
            ${CMAKE_SOURCE_DIR}/src/Rewind_ImGui.cpp
            ${IMGUI_DIR}/imgui.cpp
            ${IMGUI_DIR}/imgui_draw.cpp
            ${IMGUI_DIR}/imgui_tables.cpp
            ${IMGUI_DIR}/imgui_widgets.cpp
    INCLUDE_DIRECTORIES ${IMGUI_DIR}
    COMPILE_DEFINITIONS IMGUI_ENABLE_TEST_ENGINE
    LINK_LIBRARIES pom2_core_test)

pom2_add_headless_test(test_ssi263_voice_picker
    NAME ssi263_voice_picker TIMEOUT 15
    SOURCES ssi263_voice_picker_test.cpp
            ${IMGUI_DIR}/imgui.cpp
            ${IMGUI_DIR}/imgui_draw.cpp
            ${IMGUI_DIR}/imgui_tables.cpp
            ${IMGUI_DIR}/imgui_widgets.cpp
    INCLUDE_DIRECTORIES ${IMGUI_DIR}
    COMPILE_DEFINITIONS IMGUI_ENABLE_TEST_ENGINE
    LINK_LIBRARIES pom2_core_test)

add_executable(test_session_file_picker
    session_file_picker_test.cpp
    ${CMAKE_SOURCE_DIR}/src/SessionFilePicker.cpp
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp)
target_include_directories(test_session_file_picker PRIVATE ${CMAKE_SOURCE_DIR}/src ${IMGUI_DIR})
target_link_libraries(test_session_file_picker PRIVATE pom2_core_test)
add_test(NAME session_file_picker COMMAND test_session_file_picker)
set_tests_properties(session_file_picker PROPERTIES TIMEOUT 15)

add_executable(test_drive_rack_interaction
    drive_rack_interaction_test.cpp
    ${CMAKE_SOURCE_DIR}/src/DriveRackFilePicker.cpp
    ${CMAKE_SOURCE_DIR}/src/ResourcePaths.cpp
    ${CMAKE_SOURCE_DIR}/src/DriveRack_ImGui.cpp
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp)
target_include_directories(test_drive_rack_interaction PRIVATE ${CMAKE_SOURCE_DIR}/src ${IMGUI_DIR})
add_test(NAME drive_rack_interaction COMMAND test_drive_rack_interaction)
set_tests_properties(drive_rack_interaction PROPERTIES TIMEOUT 10)

# The coordinator's snapshots must stay renderable after a concurrent slot
# rebuild destroys the card they describe. No GL context is needed here.
pom2_add_headless_test(test_frontend_device_panel_concurrency
    NAME frontend_device_panel_concurrency TIMEOUT 30
    SOURCES frontend_device_panel_concurrency_test.cpp
            ${CMAKE_SOURCE_DIR}/src/Uthernet_ImGui.cpp
            ${IMGUI_DIR}/imgui.cpp
            ${IMGUI_DIR}/imgui_draw.cpp
            ${IMGUI_DIR}/imgui_tables.cpp
            ${IMGUI_DIR}/imgui_widgets.cpp
    INCLUDE_DIRECTORIES ${IMGUI_DIR}
    LINK_LIBRARIES pom2_core_test)

pom2_add_headless_test(test_drive_rack_mount
    NAME drive_rack_mount TIMEOUT 20
    SOURCES drive_rack_mount_test.cpp ${CMAKE_SOURCE_DIR}/src/DriveRackMount.cpp
            ${CMAKE_SOURCE_DIR}/src/DriveRackInventory.cpp ${CMAKE_SOURCE_DIR}/src/DiskInspectorDevices.cpp
            ${CMAKE_SOURCE_DIR}/src/diskinspector/DiskInspectorView.cpp
            ${CMAKE_SOURCE_DIR}/src/BlockVolumeMap.cpp ${CMAKE_SOURCE_DIR}/src/DiskSurface35.cpp
            ${CMAKE_SOURCE_DIR}/src/MediaSource.cpp ${CMAKE_SOURCE_DIR}/src/ZipMember.cpp
            ${CMAKE_SOURCE_DIR}/src/SevenZipArchive.cpp
            ${CMAKE_SOURCE_DIR}/src/ExchangeMedia.cpp ${CMAKE_SOURCE_DIR}/src/A2rFlux.cpp ${CMAKE_SOURCE_DIR}/src/TrackstarImage.cpp ${CMAKE_SOURCE_DIR}/src/NuFxArchive.cpp
            ${CMAKE_SOURCE_DIR}/src/Squeeze.cpp
            ${CMAKE_SOURCE_DIR}/src/DiskCopy42.cpp ${CMAKE_SOURCE_DIR}/src/ProDOSDiskFs.cpp
            ${CMAKE_SOURCE_DIR}/src/DiskBuilder.cpp
    LINK_LIBRARIES pom2_core_test pom2_lzma)

pom2_add_headless_test(test_rebuilt_disk_watch
    NAME rebuilt_disk_watch TIMEOUT 30
    SOURCES rebuilt_disk_watch_test.cpp ${CMAKE_SOURCE_DIR}/src/RebuiltDiskWatch.cpp
            ${CMAKE_SOURCE_DIR}/src/DriveRackMount.cpp
            ${CMAKE_SOURCE_DIR}/src/DriveRackInventory.cpp ${CMAKE_SOURCE_DIR}/src/DiskInspectorDevices.cpp
            ${CMAKE_SOURCE_DIR}/src/diskinspector/DiskInspectorView.cpp
            ${CMAKE_SOURCE_DIR}/src/BlockVolumeMap.cpp ${CMAKE_SOURCE_DIR}/src/DiskSurface35.cpp
            ${CMAKE_SOURCE_DIR}/src/MediaSource.cpp ${CMAKE_SOURCE_DIR}/src/ZipMember.cpp
            ${CMAKE_SOURCE_DIR}/src/SevenZipArchive.cpp
            ${CMAKE_SOURCE_DIR}/src/ExchangeMedia.cpp ${CMAKE_SOURCE_DIR}/src/A2rFlux.cpp ${CMAKE_SOURCE_DIR}/src/TrackstarImage.cpp ${CMAKE_SOURCE_DIR}/src/NuFxArchive.cpp
            ${CMAKE_SOURCE_DIR}/src/Squeeze.cpp
            ${CMAKE_SOURCE_DIR}/src/DiskCopy42.cpp ${CMAKE_SOURCE_DIR}/src/ProDOSDiskFs.cpp
            ${CMAKE_SOURCE_DIR}/src/DiskBuilder.cpp
    LINK_LIBRARIES pom2_core_test pom2_lzma)

pom2_add_headless_test(test_boot_configuration
    NAME boot_configuration TIMEOUT 60
    SOURCES boot_configuration_test.cpp ${CMAKE_SOURCE_DIR}/src/mediaboot/MediaRouting.cpp
    LINK_LIBRARIES pom2_core_test)

add_executable(test_keyboard_skin
    keyboard_skin_test.cpp
    ${CMAKE_SOURCE_DIR}/src/KeyboardSkin.cpp
    ${CMAKE_SOURCE_DIR}/src/AppleIIeKeyboardLayout.cpp
    ${CMAKE_SOURCE_DIR}/src/Keyboard_ImGui.cpp
    ${CMAKE_SOURCE_DIR}/src/Pom2Theme.cpp
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp)
target_include_directories(test_keyboard_skin PRIVATE ${CMAKE_SOURCE_DIR}/src ${IMGUI_DIR})
add_test(NAME keyboard_skin COMMAND test_keyboard_skin)
set_tests_properties(keyboard_skin PROPERTIES TIMEOUT 10)

add_executable(test_assembler6502 assembler6502_test.cpp ${CMAKE_SOURCE_DIR}/src/Assembler6502.cpp ${CMAKE_SOURCE_DIR}/src/Disassembler6502.cpp)
target_include_directories(test_assembler6502 PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME assembler6502 COMMAND test_assembler6502)

add_executable(test_session_block_media session_block_media_test.cpp)
target_link_libraries(test_session_block_media PRIVATE pom2_core_test)
add_test(NAME session_block_media COMMAND test_session_block_media)

add_executable(test_session_writable_media session_writable_media_test.cpp)
target_link_libraries(test_session_writable_media PRIVATE pom2_core_test)
add_test(NAME session_writable_media COMMAND test_session_writable_media)

add_executable(test_session_iic session_iic_test.cpp)
target_link_libraries(test_session_iic PRIVATE pom2_core_test)
add_test(NAME session_iic COMMAND test_session_iic)

add_executable(test_browser_session_store browser_session_store_test.cpp)
target_link_libraries(test_browser_session_store PRIVATE pom2_core_test)
add_test(NAME browser_session_store COMMAND test_browser_session_store)
find_program(POM2_BROWSER_TEST_NODE node)
if(POM2_BROWSER_TEST_NODE)
    add_test(NAME browser_files COMMAND ${POM2_BROWSER_TEST_NODE} ${CMAKE_SOURCE_DIR}/tools/browser_files_test.mjs)
endif()

add_executable(test_tms5220 tms5220_test.cpp ${CMAKE_SOURCE_DIR}/src/Tms5220.cpp)
target_include_directories(test_tms5220 PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME tms5220 COMMAND test_tms5220)
add_executable(test_echoplus_tms5220 echoplus_tms5220_test.cpp)
target_link_libraries(test_echoplus_tms5220 PRIVATE pom2_core_test)
add_test(NAME echoplus_tms5220 COMMAND test_echoplus_tms5220)

add_executable(test_disk35_flux_write disk35_flux_write_test.cpp)
target_link_libraries(test_disk35_flux_write PRIVATE pom2_core_test)
add_test(NAME disk35_flux_write COMMAND test_disk35_flux_write)


# A2osX (disks_3.5) as a hardware bench: boot to the shell on a //e and a
# //c, size the SmartPort bays, and have ten of its drivers find their card.
add_executable(test_a2osx_boot a2osx_boot_test.cpp)
target_link_libraries(test_a2osx_boot PRIVATE pom2_core_test)
add_test(NAME a2osx_boot COMMAND test_a2osx_boot WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(a2osx_boot PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77)

# Speediboot end to end inside POM2 (adt_speediboot_test.cpp): a //e with a
# Super Serial Card and a //c on its modem port, no DOS, IN#2 + Ctrl-A 14B,
# the loader, ProDOS and the ADTPro client over the emulated line, then the
# client receives ADTPRO-2.1.0.DSK onto a blank disk. SKIP without the ROMs.
add_executable(test_adt_speediboot adt_speediboot_test.cpp)
target_link_libraries(test_adt_speediboot PRIVATE pom2_core_test)
add_test(NAME adt_speediboot COMMAND test_adt_speediboot WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(adt_speediboot PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77)

add_executable(test_session_machine session_machine_test.cpp)
target_link_libraries(test_session_machine PRIVATE pom2_core_test)
add_test(NAME session_machine COMMAND test_session_machine)
set_tests_properties(session_machine PROPERTIES TIMEOUT 30)

# UTF-8 paths through every helper of src/Utf8Path.h, in a folder named in
# four scripts — on Windows (Pom2PortableTests.cmake) under the runner's
# legacy ANSI code page, where a narrow call left anywhere fails it.
add_executable(test_utf8_paths utf8_paths_test.cpp)
target_link_libraries(test_utf8_paths PRIVATE pom2_core_test)
# The libretro core's .m3u reader: a playlist saved in an ANSI code page.
target_sources(test_utf8_paths PRIVATE ${CMAKE_SOURCE_DIR}/libretro/disk_playlist.cpp)
target_include_directories(test_utf8_paths PRIVATE ${CMAKE_SOURCE_DIR}/libretro)
# withDefaultExtension on a name that is not UTF-8 (the file's dialogs are
# never opened; Windows links their libraries all the same).
target_sources(test_utf8_paths PRIVATE ${CMAKE_SOURCE_DIR}/src/NativeFileDialog.cpp)
if(WIN32)
    target_link_libraries(test_utf8_paths PRIVATE comdlg32 shell32 ole32 user32)
endif()
add_test(NAME utf8_paths COMMAND test_utf8_paths WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(utf8_paths PROPERTIES TIMEOUT 60)

# Session kinds 22-26 (both Mouse Cards, Grappler+, Grappler 1981, Apple
# Parallel Interface) and the SmartPort card on the Liron dump (identity 2):
# byte-identical recapture, the guest continuing on the restored card, the
# host mouse re-seeded without a jump, refusals that leave the machine as it
# was — and the fresh-install //e saved as it is. Uses roms/ dumps when
# present, a pattern otherwise: never skips.
add_executable(test_session_cards session_cards_test.cpp)
target_link_libraries(test_session_cards PRIVATE pom2_core_test)
add_test(NAME session_cards COMMAND test_session_cards)
set_tests_properties(session_cards PROPERTIES TIMEOUT 60)

# Session kinds 33-41, the cards with their own processor or bus protocol
# (SessionCardsCpu.cpp): SoftCard, SoftCard II, ALS CP/M Card, Applicard,
# Premium SoftCard //e (aux slot), Workstation Card, Liron, DAN ][, CCS 7710.
# Each card's CPU runs a hand-assembled loop; save -> load into a fresh
# machine -> byte-identical recapture -> original and restored run side by
# side and stay identical, transfers in flight resume, malformed records are
# refused with the machine untouched. Pattern ROMs: never skips.
add_executable(test_session_cards_cpu session_cards_cpu_test.cpp)
target_link_libraries(test_session_cards_cpu PRIVATE pom2_core_test)
add_test(NAME session_cards_cpu COMMAND test_session_cards_cpu)
set_tests_properties(session_cards_cpu PROPERTIES TIMEOUT 120)

# Session kinds 42-44 (Uthernet I, Uthernet II, FujiNet) and the Super Serial
# Card saved with its link up: the cable is unplugged at a restore. The W5100's
# connection comes back SOCK_CLOSED + TIMEOUT with its unread bytes still
# readable, its UDP / LISTEN sockets go through the guest's own fences again
# (a session cannot carry a socket past the loopback perimeter), the CS8900A
# keeps the frames in its buffer, the SSC its RDR byte and the unplug's DCD
# edge; MACRAW and the CS8900A run on side by side with the original.
# Opens no network: a fake W5100 socket factory, in-process loopback
# backends, a fake SSC transport, no FujiNet link started.
add_executable(test_session_cards_net session_cards_net_test.cpp)
target_link_libraries(test_session_cards_net PRIVATE pom2_core_test)
add_test(NAME session_cards_net COMMAND test_session_cards_net)
set_tests_properties(session_cards_net PROPERTIES TIMEOUT 60)

# configureUthernetII driven directly (src/NetworkCardSettings.cpp is in the
# app, not in pom2_core): `uthernet_slirp_restricted` both ways on one card,
# the loopback fence, virtual DNS, the configured own listener ports.
add_executable(test_network_card_settings network_card_settings_test.cpp
    ${CMAKE_SOURCE_DIR}/src/NetworkCardSettings.cpp)
target_link_libraries(test_network_card_settings PRIVATE pom2_core_test)
add_test(NAME network_card_settings COMMAND test_network_card_settings)
set_tests_properties(network_card_settings PROPERTIES TIMEOUT 30)

# Real vendor media supplied by the caller. See tests/corpus/README.md.
add_executable(test_vendor_media EXCLUDE_FROM_ALL vendor_media_test.cpp)
target_link_libraries(test_vendor_media PRIVATE pom2_core_test)

# The catalog-wide ratchet (docs/session-format.md § Preparing a machine):
# EVERY key of the slot catalog on every profile, built as Slot Config builds
# it (resolve -> SlotCardFactory -> restoreMediaFromSettings), plus each Chat
# Mauve model, the configured cards, the machine options (No-Slot Clock,
# Zip Chip, FASTChip, RamWorks up to 8 MB, the Premium SoftCard) and the
# fresh-install maps: save -> load into a fresh machine of another profile ->
# byte-identical recapture -> original and restored run on side by side and
# stay identical. A refusal fails, naming the card; a catalog key no profile
# could round-trip fails. Pattern ROMs where roms/ lacks a dump: never skips.
# Runs protected like every test; the media-carrying cards are walked again
# under the product's writable default inside the process
# (ScopedMediaWriteDefault, MediaWritePolicy.h), on media of its own making.
add_executable(test_session_catalog session_catalog_test.cpp)
target_link_libraries(test_session_catalog PRIVATE pom2_core_test)
add_test(NAME session_catalog COMMAND test_session_catalog)
set_tests_properties(session_catalog PROPERTIES TIMEOUT 240 LABELS slow)

# The host-pacing law as an invariant (owner's ruling 2026-11-30, "seen from
# inside the machine, nothing distinguishes a x2 universe from a normal one"):
# every catalog card on a //e and a ][+ (and a //c PAL's built-ins), built by
# session_catalog's builder (SessionCatalogSupport.h), runs the same program
# to the same emulated cycle at x1, x0.5, x2, x4, 10 % and MAX — byte-identical
# session captures and identical guest output (printer spools, the SSC's
# bytes, MIDI with its cycle stamps). Then an accelerator inside a x2
# universe (the clocks multiply), the ImageWriter's BUSY / ACK handshake on
# the machine's time (and nothing moving while paused), the keyboard's
# auto-repeat per machine, and a recording made at x1 replayed at x2.
add_executable(test_pacing_invisible pacing_invisible_test.cpp)
target_link_libraries(test_pacing_invisible PRIVATE pom2_core_test)
add_test(NAME pacing_invisible COMMAND test_pacing_invisible)
# 49 s optimised on an M-class Mac. The coverage job runs it unoptimised and
# instrumented on a shared runner, where 300 s was not enough (two runs in a
# row, 2026-12-01): the job measured nothing, "the suite is not green". The
# final sweep multiplies this by 4 there: 1500 s.
set_tests_properties(pacing_invisible PROPERTIES TIMEOUT 375 LABELS slow)

# The compressed session container (file version 8, ZlibStream.h): smaller,
# deterministic, the records unchanged; version-7 files (written by the kept
# uncompressed writer) still load; HOSTPATH / DEBUGGER still found; truncated,
# corrupted, oversized, mis-stated and trailing streams refused with the
# machine untouched; the zlib pair round-trips and refuses truncations.
add_executable(test_session_container session_container_test.cpp)
target_link_libraries(test_session_container PRIVATE pom2_core_test)
add_test(NAME session_container COMMAND test_session_container)
set_tests_properties(session_container PROPERTIES TIMEOUT 60)

# Host input recording: the .pom2rec codec, and a real //e session recorded
# and played on a fresh machine with every fingerprint checked
# (EmulationController_Input.cpp, InputRecording.h). Needs roms/apple2e.rom
# (the test media archive): 77 without it.
add_executable(test_input_recording input_recording_test.cpp)
target_link_libraries(test_input_recording PRIVATE pom2_core_test)
add_test(NAME input_recording COMMAND test_input_recording)
set_tests_properties(input_recording PROPERTIES TIMEOUT 60 SKIP_RETURN_CODE 77)

pom2_add_headless_test(test_sirius_joyport
    NAME sirius_joyport TIMEOUT 10
    SOURCES sirius_joyport_test.cpp
    LINK_LIBRARIES pom2_core_test)

# Optional external-media validation; missing arguments report SKIPPED.
pom2_add_headless_test(test_text_screen_capture
    NAME text_screen_capture TIMEOUT 10
    SOURCES text_screen_capture_test.cpp
    LINK_LIBRARIES pom2_core_test)

pom2_add_headless_test(test_screenshot_export
    NAME screenshot_export TIMEOUT 10
    SOURCES screenshot_export_test.cpp ${CMAKE_SOURCE_DIR}/src/ScreenshotExport.cpp
    LINK_LIBRARIES Threads::Threads)

# An IWM access is stamped at its own bus cycle, not the instruction start:
# the //c+ on-board IWM and the Liron card's (bug hunt 2026-11-07). One
# instruction per probe, then IWMDevice::emuCycles against start + offset.
pom2_add_headless_test(test_iwm_access_stamp
    NAME iwm_access_stamp TIMEOUT 30
    SOURCES iwm_access_stamp_test.cpp
    LINK_LIBRARIES pom2_core_test)
set_tests_properties(iwm_access_stamp PROPERTIES SKIP_RETURN_CODE 77
                     WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

# ─── WASM-004: per-drive link parameters (wasm/setup_link.js) ─────────────
# The browser's drive planner and copy-link builder, run under node with no
# browser and no Emscripten build. Registered only where node is installed.
find_program(POM2_NODE_EXECUTABLE node)
if(POM2_NODE_EXECUTABLE)
    add_test(NAME wasm_setup_link
             COMMAND ${POM2_NODE_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/wasm_setup_link_test.mjs
                     ${CMAKE_SOURCE_DIR}/wasm/setup_link.js)
    set_tests_properties(wasm_setup_link PROPERTIES TIMEOUT 30)
endif()

# ─── The ADTPro Server's Ethernet and cassette transports ─────────────────
# (docs/adt_server_plan.md). The transports are in the core; AdtServer and
# AdtHost (the loop and its thread) are linked here as the application does.
#
# adt_audio_codec: the cassette signal alone (AdtAudioCodec) — the format
# value by value, round trips through half-cycles and through samples at
# several rates, and a line's damage (DC, level, polarity, noise, speed).
add_executable(test_adt_audio_codec
    adt_audio_codec_test.cpp
    ${CMAKE_SOURCE_DIR}/src/adtpro/AdtAudioCodec.cpp)
target_include_directories(test_adt_audio_codec PRIVATE ${CMAKE_SOURCE_DIR}/src)
add_test(NAME adt_audio_codec COMMAND test_adt_audio_codec)
set_tests_properties(adt_audio_codec PROPERTIES TIMEOUT 60)

# adt_udp: the datagram format against vectors from ADTPro's source, the
# server on a real loopback UDP socket (an ephemeral port) with a client
# speaking the client's side, and the virtual host of the emulated network
# (AdtGuestUdpBackend). Loopback only.
add_executable(test_adt_udp
    adt_udp_test.cpp
    ${CMAKE_SOURCE_DIR}/src/adtpro/AdtHost.cpp
    ${CMAKE_SOURCE_DIR}/src/adtpro/AdtServer.cpp
    ${CMAKE_SOURCE_DIR}/src/DiskBuilder.cpp)
target_include_directories(test_adt_udp PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(test_adt_udp PRIVATE pom2_core_test)
add_test(NAME adt_udp COMMAND test_adt_udp WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
set_tests_properties(adt_udp PROPERTIES TIMEOUT 120)

# adt_cassette: the cassette transport inside POM2 with the real Monitor ROM
# and ADTPro's real audio client — the Monitor's W decoded, a bootstrap file
# read by the Monitor's R, ADTPro's bare-metal audio bootstrap, then a disk
# received and sent by the client over the cassette line (AdtCassetteLine).
# Skipped without roms/apple2e_unenh.rom.
add_executable(test_adt_cassette adt_cassette_test.cpp)
target_include_directories(test_adt_cassette PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(test_adt_cassette PRIVATE pom2_core_test)
add_test(NAME adt_cassette COMMAND test_adt_cassette WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(adt_cassette PROPERTIES TIMEOUT 600 SKIP_RETURN_CODE 77)

# adt_audio: the cassette transport for a real Apple II (AdtAudioLink) with a
# simulated sound card and a simulated Apple on the other side of it, in
# simulated time: a disk each way through samples at two rates, a
# transmission cut short, a bootstrap file, the device going away. No sound
# card is opened.
add_executable(test_adt_audio adt_audio_link_test.cpp)
target_include_directories(test_adt_audio PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(test_adt_audio PRIVATE pom2_core_test)
add_test(NAME adt_audio COMMAND test_adt_audio WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
set_tests_properties(adt_audio PROPERTIES TIMEOUT 120)

# adt_ethernet_guest: ADTPro's real Ethernet client inside POM2 against the
# virtual host of the emulated network (AdtGuestUdpBackend, 10.0.2.65) — an
# Uthernet I, then an Uthernet II, with no host transport behind; a disk
# received and sent, byte for byte. Skipped without roms/apple2e_unenh.rom.
add_executable(test_adt_ethernet_guest adt_ethernet_guest_test.cpp)
target_include_directories(test_adt_ethernet_guest PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(test_adt_ethernet_guest PRIVATE pom2_core_test)
add_test(NAME adt_ethernet_guest COMMAND test_adt_ethernet_guest WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
set_tests_properties(adt_ethernet_guest PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77)

# adt_session: the emulated machine's ADTPro servers on an Uthernet and on the
# cassette jacks across a session load (closed with no lock held, writes
# committed, claims released, no line left in the deck), a refused load (both
# go on serving) and a session save (nothing of them in the file).
add_executable(test_adt_session adt_session_test.cpp)
target_include_directories(test_adt_session PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(test_adt_session PRIVATE pom2_core_test)
add_test(NAME adt_session COMMAND test_adt_session WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
set_tests_properties(adt_session PROPERTIES TIMEOUT 60)

# adt_volumes: the files the ADTPro Server is given, as a user meets them — a
# .2mg served with its header kept, DOS-order and nibble images refused by
# name, a volume write-protected while served left untouched (and the notch
# refused from POM2 meanwhile), a diversion said, a disk sent under a served
# volume's name refused, a missing folder said, the advice under an error, and
# pom2_adt's wav/unwav output rules.
add_executable(test_adt_volumes
    adt_volumes_test.cpp
    ${CMAKE_SOURCE_DIR}/src/adtpro/pom2_adt_audio.cpp)
target_include_directories(test_adt_volumes PRIVATE ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(test_adt_volumes PRIVATE pom2_core_test)
add_test(NAME adt_volumes COMMAND test_adt_volumes WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
set_tests_properties(adt_volumes PROPERTIES TIMEOUT 120)


# ─── ImageWriter soak (2026-12-09): one long job through every path ───────
# Tens of pages of numbered lines and every command class, direct, Grappler+,
# SSC with and without the handshake, //c port; instant and real speed in
# machine time at host pacing x1 and x8. Read back through the glyph tap.
pom2_add_headless_test(test_imagewriter_soak
    NAME imagewriter_soak TIMEOUT 60
    SOURCES imagewriter_soak_test.cpp
    LINK_LIBRARIES pom2_core_test)

# ─── ADTPro Server window: a file dropped on it (2026-12-09) ──────────────
# A .dsk dropped is copied into the disk folder, never over a file there; a
# .po becomes a drive; a file that is no disk image is not taken. An ImGui
# context with no frame and no GL, as the drop arrives between two frames.
set(_adt_panel_drop_sources
    adt_panel_drop_test.cpp
    ${CMAKE_SOURCE_DIR}/src/adtpro/AdtProServer_ImGui.cpp
    ${CMAKE_SOURCE_DIR}/src/adtpro/AdtProServer_Apple.cpp
    ${CMAKE_SOURCE_DIR}/src/adtpro/AdtHost.cpp
    ${CMAKE_SOURCE_DIR}/src/adtpro/AdtServer.cpp
    ${CMAKE_SOURCE_DIR}/src/NativeFileDialog.cpp
    ${CMAKE_SOURCE_DIR}/src/Pom2Theme.cpp
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp)
if(APPLE)
    list(APPEND _adt_panel_drop_sources ${CMAKE_SOURCE_DIR}/src/NativeFileDialog_mac.mm)
endif()
pom2_add_headless_test(test_adt_panel_drop
    NAME adt_panel_drop TIMEOUT 30
    SOURCES ${_adt_panel_drop_sources}
    INCLUDE_DIRECTORIES ${IMGUI_DIR}
    LINK_LIBRARIES pom2_core_test)
if(APPLE)
    target_link_libraries(test_adt_panel_drop PRIVATE "-framework Cocoa")
endif()

# Content only the libretro frontend's VFS can open (Android's saf://): the
# private copy, and the errors of one that cannot be kept. Needs no libretro
# build, so it runs in every tree.
add_executable(test_libretro_content_vfs libretro_content_vfs_test.cpp
    ${CMAKE_SOURCE_DIR}/libretro/content_vfs.cpp)
target_include_directories(test_libretro_content_vfs PRIVATE
    ${CMAKE_SOURCE_DIR}/libretro ${CMAKE_SOURCE_DIR}/src)
target_include_directories(test_libretro_content_vfs SYSTEM PRIVATE
    ${CMAKE_SOURCE_DIR}/src/third_party/libretro)
add_test(NAME libretro_content_vfs COMMAND test_libretro_content_vfs)

# ─── A read that fails half-way, and a thread the system refuses ──────────
# ReadWholeFile.h and its readers (settings, print history, rescue notices,
# --load, the disk tools): a part of a file is never taken for the file. The
# test replaces fopen() with a stream that fails after 4 KB, which has no
# equivalent on Windows.
# thread_refused: every start that may be refused reports it and holds nothing.
if(TARGET pom2_core_test)
if(UNIX)
pom2_add_headless_test(test_read_whole_file
    NAME read_whole_file TIMEOUT 30
    SOURCES read_whole_file_test.cpp
    LINK_LIBRARIES pom2_core_test ${CMAKE_DL_LIBS})
endif()
pom2_add_headless_test(test_thread_refused
    NAME thread_refused TIMEOUT 60 PORTABLE
    SOURCES thread_refused_test.cpp
            ${CMAKE_SOURCE_DIR}/src/adtpro/AdtHost.cpp
            ${CMAKE_SOURCE_DIR}/src/adtpro/AdtServer.cpp
            ${CMAKE_SOURCE_DIR}/src/MidiOutputCoordinator.cpp
            ${CMAKE_SOURCE_DIR}/src/HostMidiPort_null.cpp
    LINK_LIBRARIES pom2_core_test)
endif()

# ─── The VS Code debug adapter's DAP protocol (no emulator, no build) ─────
# tools/vscode-pom2/pom2_dap.py: DEV.md pins it as the adapter's test, but it
# was registered with nothing and ran in no job (q10, 2026-12-23). Pure
# Python over the tracked adapter; needs only an interpreter.
find_package(Python3 QUIET COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    add_test(NAME pom2_dap COMMAND "${Python3_EXECUTABLE}" -B
             "${CMAKE_CURRENT_SOURCE_DIR}/pom2_dap_test.py")
    set_tests_properties(pom2_dap PROPERTIES TIMEOUT 60)
endif()

# ═══ The directory-wide sweeps — LAST, and kept last ══════════════════════
# A directory-wide sweep is only directory-wide if nothing is added after it.
# Twice now (2026-09-07, 2026-09-09 — bug hunt #16 found fourteen entries
# registered below the sweeps: eight with a TIMEOUT under the floor, ten with
# no SKIP_RETURN_CODE, all running with media WRITABLE) tests appended at the
# bottom of this file silently missed them. `test_property_sweep` reads the
# generated CTestTestfile back and fails on the first entry these did not
# reach, so the next append cannot repeat it — but the rule stands: add tests
# ABOVE this banner.
# ─── Skip semantics, applied to every test above ──────────────────────────
# A test that cannot find its fixture must report SKIPPED, not PASSED. Before
# this, only the two Tom Harte suites carried SKIP_RETURN_CODE and ~57 other
# call sites did `printf("SKIP …"); return 0;` — so a missing ROM or disk image
# produced a green "Passed 0.00 sec" line for a binary that had verified
# nothing. That is exactly the failure mode TODO.md's honesty gate is about,
# and it is the reason five fixture-path regressions went unnoticed for months.
#
# The convention is now uniform: 77 means "skipped", every other non-zero value
# means "failed". Applied here as a directory-wide sweep rather than test by
# test so a NEW add_test() cannot forget it.
get_property(_pom2_all_tests DIRECTORY PROPERTY TESTS)
if(_pom2_all_tests)
    set_tests_properties(${_pom2_all_tests} PROPERTIES SKIP_RETURN_CODE 77)
    # Media are writable by default in the product (MediaWritePolicy.h), but
    # dozens of tests boot the TRACKED images under disks_5.4/, disks_3.5/
    # and hdv/, and the Disk II / SmartPort units commit dirty media in their
    # destructors — the first writable full run rewrote a tracked 2MG with a
    # ProDOS boot's block updates. The suite therefore runs write-protected;
    # `media_write_default` clears the variable and pins the real default.
    foreach(_pom2_t IN LISTS _pom2_all_tests)
        set_property(TEST ${_pom2_t} APPEND PROPERTY ENVIRONMENT
                     "POM2_MEDIA_WRITE_DEFAULT=protected")
    endforeach()
    list(LENGTH _pom2_all_tests _pom2_test_count)
    message(STATUS "POM2: ${_pom2_test_count} ctest entries registered "
                   "(SKIP_RETURN_CODE 77 applied to all)")
endif()

foreach(_pom2_t IN LISTS POM2_WALLCLOCK_TESTS)
    if(TEST ${_pom2_t})
        set_tests_properties(${_pom2_t} PROPERTIES RUN_SERIAL TRUE)
    else()
        message(FATAL_ERROR
            "POM2_WALLCLOCK_TESTS names '${_pom2_t}', which is not a test. "
            "Renamed or removed? Update the list in tests/CMakeLists.txt.")
    endif()
endforeach()

# TIMEOUT floor + scale, applied LAST so it really covers every test (see the
# note where POM2_TEST_TIMEOUT_FLOOR is defined). The bounds INSIDE the tests
# get POM2_TEST_TIME_SCALE (tests/TestTimeScale.h), without the coverage factor.
get_property(_pom2_all_tests DIRECTORY PROPERTY TESTS)
foreach(_pom2_t IN LISTS _pom2_all_tests)
    set_property(TEST ${_pom2_t} APPEND PROPERTY ENVIRONMENT
                 "POM2_TEST_TIME_SCALE=${POM2_TEST_TIMEOUT_SCALE}")
    get_test_property(${_pom2_t} TIMEOUT _pom2_to)
    if(NOT _pom2_to MATCHES "^[0-9]+$")
        set(_pom2_to 0)                       # no TIMEOUT set — take the floor
    endif()
    if(_pom2_to LESS ${POM2_TEST_TIMEOUT_FLOOR})
        set(_pom2_to ${POM2_TEST_TIMEOUT_FLOOR})
    endif()
    math(EXPR _pom2_to "${_pom2_to} * ${POM2_CTEST_TIMEOUT_SCALE}")
    set_tests_properties(${_pom2_t} PROPERTIES TIMEOUT ${_pom2_to})
endforeach()
