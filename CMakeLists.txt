cmake_minimum_required(VERSION 3.16)

# CMP0091 NEW: the MSVC runtime library is chosen via the MSVC_RUNTIME_LIBRARY
# target property instead of being baked into CMAKE_CXX_FLAGS_<CONFIG>. Required
# by POM2_WIN_STATIC_RUNTIME (see the Windows section near the bottom) — without
# it the property is silently ignored and the release exe would go out linked
# against the DYNAMIC CRT, reintroducing the app-local-DLL failure the static
# link exists to prevent. Must be set before project().
cmake_policy(SET CMP0091 NEW)

project(pom2_imgui VERSION 1.3.6 LANGUAGES CXX)

# The MSVC runtime, linked statically into EVERY target (/MT), before any is
# created: the desktop exe, pom2_core, the tests that link it, and the libretro
# core. RetroArch for Windows is a MinGW build that ships no VC++ runtime, so a
# pom2_libretro.dll that imports MSVCP140/VCRUNTIME140 fails to open on a PC
# without the redistributable — as libretro-v1.2.3's did (bug hunt
# 2026-11-25). One setting for all targets, or /MT and /MD meet at link
# (LNK2038). Requires a static-CRT vcpkg triplet (x64-windows-static), which
# every Windows job uses.
option(POM2_WIN_STATIC_RUNTIME "Link the MSVC runtime statically (/MT)" ON)
set(POM2_SDK_MSVC_RUNTIME "")   # handed to SDK consumers by cmake/pom2_*Config.cmake.in
if(MSVC AND POM2_WIN_STATIC_RUNTIME)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    set(POM2_SDK_MSVC_RUNTIME "${CMAKE_MSVC_RUNTIME_LIBRARY}")
endif()
option(POM2_LIBRETRO_ONLY "Build only the native libretro module and the core SDK" OFF)
# RetroArch's web build links one core statically: libretro's emscripten
# template configures with -DLIBRETRO_STATIC=ON -DLIBRETRO_SUFFIX=_emscripten
# and takes pom2_libretro_emscripten.bc (libretro/CMakeLists.txt).
option(LIBRETRO_STATIC "Build the libretro core as one static archive (RetroArch web)" OFF)
if(POM2_LIBRETRO_ONLY AND EMSCRIPTEN AND NOT LIBRETRO_STATIC)
    message(FATAL_ERROR "POM2_LIBRETRO_ONLY under Emscripten needs LIBRETRO_STATIC=ON")
endif()
# Under Emscripten the libretro block is reached only with POM2_LIBRETRO_ONLY
# (the browser build skips it), so POM2_BUILD_LIBRETRO alone would configure
# the browser frontend and no core, silently.
if(EMSCRIPTEN AND POM2_BUILD_LIBRETRO AND NOT POM2_LIBRETRO_ONLY)
    message(FATAL_ERROR "the libretro core under Emscripten needs POM2_LIBRETRO_ONLY=ON and LIBRETRO_STATIC=ON")
endif()
if(APPLE AND NOT POM2_LIBRETRO_ONLY)
    # Native macOS hooks use Objective-C++: Finder/Dock open-file events
    # and the AppKit file chooser.
    enable_language(OBJCXX)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# ─── Package payload manifest ──────────────────────────────────────────────
# `packaging/bundle.manifest` is the SINGLE list of what ships inside a POM2
# package, read here once and consumed twice: by the WASM --preload-file block
# (browser) and by the install() rules (every desktop package, since the
# AppImage is staged with `cmake --install`). packaging/stage_data.sh parses the
# same file for the macOS .app and the Windows .zip. Format documented in the
# manifest itself; parse it here rather than in each consumer so a fifth
# consumer cannot start its own drifting copy.
#
# Outputs, all CMake lists:
#   POM2_BUNDLE_DIRS   folders copied whole            ("fonts" "pic")
#   POM2_BUNDLE_FILES  "<src>|<dst>" pairs             ("pic/x.jpg|pic/x.jpg")
#   POM2_BUNDLE_WASM   browser-only folders            ("floppyemu")
#   POM2_BUNDLE_DENY   paths that may never be packaged ("disks_5.4" "hdv")
#   POM2_BUNDLE_DENYGLOB  name patterns, case-insensitive ("*.zip")
set(POM2_BUNDLE_MANIFEST "${CMAKE_CURRENT_SOURCE_DIR}/packaging/bundle.manifest")
set(POM2_BUNDLE_DIRS  "")
set(POM2_BUNDLE_FILES "")
set(POM2_BUNDLE_LAZY "")
set(POM2_BUNDLE_WASM  "")
set(POM2_BUNDLE_DENY  "")
set(POM2_BUNDLE_DENYGLOB "")

# A denyglob is matched case-insensitively against files AND directories. CMake
# PATTERN is a case-sensitive name glob, so translate to REGEX: every letter
# becomes a [aA] class, `.` is escaped and `*` becomes `.*`. install(DIRECTORY)
# applies an EXCLUDE'd REGEX to directories as well as files, which is the
# other half of the fix — a `foo.ZIP/` folder used to walk straight through.
function(pom2_glob_to_ci_regex glob out_var)
    set(_re "")
    string(LENGTH "${glob}" _len)
    math(EXPR _last "${_len} - 1")
    foreach(_i RANGE 0 ${_last})
        string(SUBSTRING "${glob}" ${_i} 1 _c)
        if(_c STREQUAL "*")
            string(APPEND _re ".*")
        elseif(_c STREQUAL "?")
            string(APPEND _re ".")
        elseif(_c MATCHES "^[A-Za-z]$")
            string(TOLOWER "${_c}" _lo)
            string(TOUPPER "${_c}" _up)
            string(APPEND _re "[${_lo}${_up}]")
        elseif(_c MATCHES "^[A-Za-z0-9_-]$")
            string(APPEND _re "${_c}")
        else()
            string(APPEND _re "\\${_c}")
        endif()
    endforeach()
    set(${out_var} "${_re}$" PARENT_SCOPE)
endfunction()
if(EXISTS "${POM2_BUNDLE_MANIFEST}")
    # Re-run CMake when the manifest changes: it decides install() rules and
    # link options, and a stale configure would package the previous list.
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
                 "${POM2_BUNDLE_MANIFEST}")
    # ENCODING UTF-8 is REQUIRED, not decoration: plain file(STRINGS) extracts
    # runs of printable ASCII and treats anything else as binary to skip, so it
    # SPLITS every comment line at its em-dash and hands back the tail as if it
    # were another line — which then parses as a bogus entry.
    file(STRINGS "${POM2_BUNDLE_MANIFEST}" _pom2_manifest_lines ENCODING UTF-8)
    foreach(_line IN LISTS _pom2_manifest_lines)
        # Strip the comment with FIND/SUBSTRING, NOT a regex: CMake's `.` does
        # not match the bytes of a multi-byte UTF-8 character, so `#.*$` stops
        # dead at the first em-dash and leaves the tail of a prose comment
        # behind — which then parses as a manifest entry ("unknown entry kind
        # 'the'"). No manifest path may contain a '#'.
        string(FIND "${_line}" "#" _hash)
        if(NOT _hash EQUAL -1)
            string(SUBSTRING "${_line}" 0 ${_hash} _line)
        endif()
        string(STRIP "${_line}" _line)
        if(_line STREQUAL "")
            continue()
        endif()
        separate_arguments(_fields UNIX_COMMAND "${_line}")
        list(GET _fields 0 _kind)
        list(LENGTH _fields _n)
        if(_n LESS 2)
            message(FATAL_ERROR "bundle.manifest: '${_line}' has no path")
        endif()
        list(GET _fields 1 _src)
        if(_kind STREQUAL "dir")
            list(APPEND POM2_BUNDLE_DIRS "${_src}")
        elseif(_kind STREQUAL "file" OR _kind STREQUAL "lazy")
            set(_dst "${_src}")
            if(_n GREATER 2)
                list(GET _fields 2 _dst)
            endif()
            list(APPEND POM2_BUNDLE_FILES "${_src}|${_dst}")
            if(_kind STREQUAL "lazy")
                list(APPEND POM2_BUNDLE_LAZY "${_dst}")
            endif()
        elseif(_kind STREQUAL "wasm")
            list(APPEND POM2_BUNDLE_WASM "${_src}")
        elseif(_kind STREQUAL "denyglob")
            # `dir` entries copy the WORKING TREE, so an archive dropped into
            # roms/ and never committed would ship. Excluded from both the
            # install rules and the WASM preload below.
            list(APPEND POM2_BUNDLE_DENYGLOB "${_src}")
        elseif(_kind STREQUAL "deny")
            # Not "nothing to do at configure time", as this used to say: a
            # denied path NESTED inside an allowed dir (roms/hdv/, say) is
            # copied wholesale by install(DIRECTORY) and preloaded by emcc.
            # The name is excluded from both below.
            list(APPEND POM2_BUNDLE_DENY "${_src}")
        else()
            message(FATAL_ERROR "bundle.manifest: unknown entry kind '${_kind}'")
        endif()
    endforeach()
else()
    message(WARNING "packaging/bundle.manifest missing — packages will ship no assets")
endif()

# The emcc --exclude-file patterns, computed here (not inside the EMSCRIPTEN
# block) so a native build can dump them for `bundle_manifest_install`, which
# runs them through Emscripten's own packager walk.
#
# emcc matches --exclude-file with fnmatch, which has no case-insensitive flag
# here — spell the classes out so `ROMS.ZIP` is excluded as surely as
# `roms.zip`, matching the install() REGEX below. Each denyglob is emitted
# twice: the FILE form, and the DIRECTORY form — a `weird.ZIP/` folder inside
# roms/ used to ship its contents in POM2.data (measured 2026-09-09) while the
# other two consumers pruned it. emsdk 6.0.8's packager tests DIRECTORIES
# against the patterns too, so there the file form already prunes such a
# folder and the directory form is belt and braces (`bundle_manifest_install`
# found that out by mutation); it stays for a packager that walks files only. A preloaded `dir` is the working tree, so a
# denied folder that ended up inside roms/ is excluded by name too.
set(POM2_WASM_EXCLUDES "")
foreach(_g ${POM2_BUNDLE_DENYGLOB})
    set(_pom2_ci_glob "")
    string(LENGTH "${_g}" _pom2_glen)
    math(EXPR _pom2_glast "${_pom2_glen} - 1")
    foreach(_pom2_gi RANGE 0 ${_pom2_glast})
        string(SUBSTRING "${_g}" ${_pom2_gi} 1 _pom2_gc)
        if(_pom2_gc MATCHES "^[A-Za-z]$")
            string(TOLOWER "${_pom2_gc}" _pom2_glo)
            string(TOUPPER "${_pom2_gc}" _pom2_gup)
            string(APPEND _pom2_ci_glob "[${_pom2_glo}${_pom2_gup}]")
        else()
            string(APPEND _pom2_ci_glob "${_pom2_gc}")
        endif()
    endforeach()
    list(APPEND POM2_WASM_EXCLUDES "${_pom2_ci_glob}" "${_pom2_ci_glob}/*")
endforeach()
foreach(_d ${POM2_BUNDLE_DENY})
    get_filename_component(_pom2_deny_name "${_d}" NAME)
    # Both shapes: a deny entry may name a FILE (the design captures in pic/).
    list(APPEND POM2_WASM_EXCLUDES "*/${_pom2_deny_name}" "*/${_pom2_deny_name}/*")
endforeach()

# What this configure understood, for `bundle_manifest_install` to compare with
# packaging/stage_data.sh's own parse (`--list parsed`): three parsers read the
# manifest, and nothing used to check that they agree.
set(_pom2_parsed "")
foreach(_x ${POM2_BUNDLE_DIRS})
    string(APPEND _pom2_parsed "dir\t${_x}\n")
endforeach()
foreach(_x ${POM2_BUNDLE_FILES})
    string(REPLACE "|" "\t" _x "${_x}")
    string(APPEND _pom2_parsed "file\t${_x}\n")
endforeach()
foreach(_k LAZY WASM DENY DENYGLOB)
    string(TOLOWER "${_k}" _kl)
    foreach(_x ${POM2_BUNDLE_${_k}})
        string(APPEND _pom2_parsed "${_kl}\t${_x}\n")
    endforeach()
endforeach()
foreach(_x ${POM2_WASM_EXCLUDES})
    string(APPEND _pom2_parsed "wasm-exclude\t${_x}\n")
endforeach()
file(WRITE "${CMAKE_BINARY_DIR}/bundle_manifest.parsed" "${_pom2_parsed}")

if(NOT CMAKE_CONFIGURATION_TYPES AND NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
    set_property(CACHE CMAKE_BUILD_TYPE PROPERTY STRINGS
                 Debug Release RelWithDebInfo MinSizeRel)
endif()

# ─── Optional sanitizer build ─────────────────────────────────────────────
# Use with: cmake -DPOM2_SANITIZE=address|thread|undefined ..
# Applied globally (compile + link) so the GLFW / OpenGL / miniaudio C ABI
# call-throughs are instrumented too — `thread` in particular needs every
# TU built with the flag or it deadlocks/false-positives. Empty string =
# disabled. Sanitizers conflict pairwise (asan ≠ tsan), so only one at a
# time; the option's STRINGS hint surfaces the typical choices in
# cmake-gui / ccmake.
set(POM2_SANITIZE "" CACHE STRING
    "Build with -fsanitize=<value>. Empty = off. address/thread/undefined.")
set_property(CACHE POM2_SANITIZE PROPERTY STRINGS
             "" "address" "thread" "undefined" "address,undefined")
if(POM2_SANITIZE)
    if(MSVC)
        message(WARNING "POM2_SANITIZE is gcc/clang-only; ignoring under MSVC.")
    else()
        message(STATUS "POM2 sanitizer build: -fsanitize=${POM2_SANITIZE}")
        add_compile_options(-fsanitize=${POM2_SANITIZE} -fno-omit-frame-pointer -g)
        add_link_options   (-fsanitize=${POM2_SANITIZE})
    endif()
endif()

# The 7z decoder (LZMA SDK, public domain): an OBJECT library, pom2_lzma,
# linked by every target that compiles SevenZipArchive.cpp. After the
# sanitizer options, which reach only the targets created after them: the
# decoder reads untrusted archives, it is the code a sanitizer run is for.
include(cmake/Pom2Lzma.cmake)

# ─── Dear ImGui (vendored) ────────────────────────────────────────────────
set(IMGUI_DIR ${CMAKE_CURRENT_SOURCE_DIR}/imgui)
if(NOT POM2_LIBRETRO_ONLY)
    if(NOT EXISTS "${IMGUI_DIR}/imgui.cpp")
        message(FATAL_ERROR
            "Dear ImGui not found in ${IMGUI_DIR}. Run ./setup_imgui.sh first.")
    endif()

    file(GLOB IMGUI_SOURCES
        ${IMGUI_DIR}/imgui.cpp
        ${IMGUI_DIR}/imgui_demo.cpp
        ${IMGUI_DIR}/imgui_draw.cpp
        ${IMGUI_DIR}/imgui_tables.cpp
        ${IMGUI_DIR}/imgui_widgets.cpp
        ${IMGUI_DIR}/backends/imgui_impl_glfw.cpp
        ${IMGUI_DIR}/backends/imgui_impl_opengl3.cpp
    )
endif()

# ─── POM2 sources ────────────────────────────────────────────────────────
# All first-party C++ lives under src/. The prefix is spelled here once per
# file so set_source_files_properties() below still gets a clean key.
set(POM2_SRC_DIR ${CMAKE_CURRENT_SOURCE_DIR}/src)

# ─── Generated version header ────────────────────────────────────────────
# Single source of truth for the version string = project(... VERSION ...)
# above. configure_file() expands @PROJECT_VERSION@ into the build tree, and
# re-runs whenever CMakeLists.txt changes, so a version bump rebuilds every
# consumer (main.cpp banner/title, MainWindow About + runtime title).
set(POM2_GENERATED_DIR ${CMAKE_CURRENT_BINARY_DIR}/generated)
#
# The OUTPUT must name the file, not the directory. It used to name both — the
# directory as the output and `include/Version.h` as a third argument — and
# configure_file takes exactly two paths, so CMake wrote the header to a FILE
# called `generated` and dropped the third argument with an author warning
# nobody reads. Two consequences, and the second is why it survived:
#
#   * a clean checkout would not compile at all. `generated` is a file, so
#     -I it resolves nothing and MainWindow.cpp:27 fails with "'Version.h'
#     file not found". Every CI job except Linux's died there.
#   * an EXISTING build tree kept working, on a build/generated/Version.h left
#     behind by the previous arrangement. It said 0.8.3. So the banner, the
#     window title and the About box have been reporting a two-release-old
#     version out of a header the build no longer generates — from the very
#     mechanism introduced to make the version have one source of truth.
configure_file(
    ${POM2_SRC_DIR}/Version.h.in
    ${POM2_GENERATED_DIR}/Version.h
    @ONLY)

include(src/diskcommander/Sources.cmake)
include(src/kiosk/Sources.cmake)
set(SOURCES
    src/SessionArchive.cpp
    src/ZlibStream.cpp
    src/SessionSnapshot.cpp
    src/SessionIIc.cpp
    src/SessionFiles.cpp
    src/SessionMedia.cpp
    src/SessionDebugger.cpp
    src/QuickSlots.cpp
    src/InputRecording.cpp
    src/SessionMachine.cpp
    src/SessionCards.cpp
    src/SessionCardsCpu.cpp
    src/SessionCardsNet.cpp
    src/SessionLoadQueue.cpp
    src/BrowserSessionStore.cpp
    src/DiskImage_Session.cpp
    src/DiskImage_SessionWritable.cpp
    src/DiskIICard_Session.cpp
    src/M6502.cpp
    src/M6502_Undoc.cpp
    src/Z80.cpp
    src/AlsCpmCard.cpp
    src/SoftCardIICard.cpp
    src/SoftCard2Protocol.cpp
    src/ApplicardCard.cpp
    src/Ccs7710Card.cpp
    src/Mc6840Ptm.cpp
    src/Mc6850Acia.cpp
    src/PassportMidiCard.cpp
    src/MidiMessageAssembler.cpp
    src/MidiFileWriter.cpp
    src/AyMusicExport.cpp
    src/InstructionTrace.cpp
    src/ProfileExport.cpp
    src/WavRecorder.cpp
    src/EzColorCard.cpp
    src/TMS9918.cpp
    src/Dan2Card.cpp
    src/SaturnCard.cpp
    src/VidexUltratermCard.cpp
    src/PremiumSoftCard.cpp
    src/SoftCardZ80.cpp
    src/Memory.cpp
    src/MemoryGamePort.cpp
    src/MemoryCpuView.cpp
    src/MemorySnapshotEnvironment.cpp
    src/MemorySnapshotValidation.cpp
    src/MemorySnapshot.cpp
    src/MemoryWatch.cpp
    src/MemoryLanguageCard.cpp
    src/MemoryPaste.cpp
    src/MemoryVideoLog.cpp
    src/MemoryBeamView.cpp
    src/Keyboard.cpp
    src/MemoryProfile_IIcClass.cpp
    src/MachineSnapshot.cpp
    src/RewindBuffer.cpp
    src/AiControlServer.cpp
    src/AiControlServer_Printer.cpp
    src/AiControlServer_Program.cpp
    src/AiControlServer_Mouse.cpp
    src/ProgramLoad.cpp
    src/AppleSingle.cpp
    src/ApplesoftTokenizer.cpp
    src/HostFileImport.cpp
    src/PrinterPortControl.cpp
    src/PrinterRender.cpp
    src/Apple2Display.cpp
    src/TextScreenCapture.cpp
    src/Apple2Display_ChatMauve.cpp
    src/Apple2Display_Beam.cpp
    src/Apple2Display_LoRes7M.cpp
    src/Apple2Display_Burst.cpp
    src/Apple2Display_OeDemod.cpp
    src/ColourBurst.cpp
    src/PalColourEncoder.cpp
    src/BurstMonitor.cpp
    src/AppleWinNtsc.cpp
    src/AtaBlockDevice.cpp
    src/AudioDevice.cpp
    src/CassetteDevice.cpp
    src/CassetteDevice_Session.cpp
    src/CffaCard.cpp
    src/CffaCard_Session.cpp
    src/cassettedeck/CassetteDeck_ImGui.cpp
    src/cassettedeck/Pom2CassetteDeck.cpp
    src/CliDispatcher.cpp
    src/CliRunner.cpp
    src/ClockCard.cpp
    src/Disassembler6502.cpp
    src/Disk35Image.cpp
    src/Disk35Image_Bitstream.cpp
    src/Disk35Image_Session.cpp
    src/Disk35Controller_ImGui.cpp
    src/DiskController_ImGui.cpp
    src/DiskFlux_ImGui.cpp
    src/DriveRack_ImGui.cpp
    src/DriveRackFilePicker.cpp
    src/SessionFilePicker.cpp
    src/MainWindow_SessionFiles.cpp
    src/BrowserFiles.cpp
    src/DriveRackInventory.cpp
    src/DriveRackMount.cpp
    src/RebuiltDiskWatch.cpp
    src/RebuiltDiskWatchPolicy.cpp
    src/cardshortcuts/CardShortcutMenu.cpp
    src/MainWindow_DriveRack.cpp
    src/diskinspector/DiskInspector_ImGui.cpp
    src/DiskInspectorDevices.cpp
    src/diskinspector/DiskInspectorPaint.cpp
    src/diskinspector/DiskInspectorView.cpp
    src/DiskFormatMap.cpp
    src/BlockVolumeMap.cpp
    src/DiskSurface35.cpp
    src/DiskIICard.cpp
    src/DiskIICard_Cycles.cpp
    src/DiskIICard_Sequencer.cpp
    src/DiskIICard_Trace.cpp
    src/Debugger.cpp
    src/OsCallTrace.cpp
    src/OsCallTrace_Guest.cpp
    src/debugger/Debugger_ImGui.cpp
    src/debugger/Debugger_ImGui_Breakpoints.cpp
    src/debugger/Debugger_ImGui_Watch.cpp
    src/debugger/Debugger_ImGui_Restart.cpp
    src/debugger/SymbolStops.cpp
    src/debugger/Debugger_Assembler.cpp
    src/debugger/DebuggerCommands.cpp
    src/debugger/DebuggerWatchFrame.cpp
    src/debugger/Debugger_ImGui_Machine.cpp
    src/DisasmNavigation.cpp
    src/DisasmListing.cpp
    src/screeninspector/ScreenInspector_ImGui.cpp
    src/MemoryHeatmap.cpp
    src/memoryheatmap/MemoryHeatmap_ImGui.cpp
    src/memoryheatmap/MemoryHeatmap_ImGui_Machine.cpp
    src/memoryheatmap/MemoryHeatmap_ImGui_Paint.cpp
    src/memoryheatmap/MemoryHeatmap_ImGui_Panel.cpp
    src/memoryheatmap/MemoryHeatmap_ImGui_Grids.cpp
    src/memoryheatmap/MemoryHeatmap_ImGui_Show.cpp
    src/memoryheatmap/MemoryHeatmap_ImGui_Status.cpp
    src/memoryheatmap/MemoryHeatmap_ImGui_Toolbar.cpp
    src/memoryheatmap/MemoryHeatmapView.cpp
    src/WindowCapture.cpp
    src/ScreenProbe.cpp
    src/FetchedPagesFile.cpp
    src/Assembler6502.cpp
    src/MediaMount.cpp
    src/MediaBoot.cpp
    src/DiskImage.cpp
    src/DiskImageWozFlux.cpp
    src/DiskImage_WriteBack.cpp
    src/DiskImage_Catalog.cpp
    src/disklibrary/DiskLibrary_ImGui.cpp
    ${DISKCOMMANDER_CATALOG_SOURCES}
    ${DISKCOMMANDER_FRONTEND_SOURCES}
    src/BinaryII.cpp
    src/BinSCII.cpp
    src/diskinspector/DiskInspector_BlockMap.cpp
    src/CpmDiskFs.cpp
    src/Dos33DiskFs.cpp
    src/ProDOSImageFile.cpp
    src/EchoPlusCard.cpp
    src/EchoPlusTMS5220Card.cpp
    src/EchoPlusTMS5220Snapshot.cpp
    src/Tms5220.cpp
    src/EmulationController.cpp
    src/EmulationController_Socket.cpp
    src/ZipChip.cpp
    src/FastChip.cpp
    src/EmulationController_Storage.cpp
    src/EmulationController_Clock.cpp
    src/EmulationController_TimeTravel.cpp
    src/EmulationController_Input.cpp
    src/EmulationController_Reset.cpp
    src/BlockWriteBackExecutor.cpp
    src/IIcExternalSmartPort.cpp
    src/FloppySoundDevice.cpp
    src/HdvController_ImGui.cpp
    src/IWMDevice.cpp
    src/SmartPortHub.cpp
    src/Sony35Gcr.cpp
    src/Sony35Drive.cpp
    src/Sony35Drive_Session.cpp
    src/CharRomCatalog.cpp
    src/CharRomDump.cpp
    src/JoystickInput.cpp
    src/joystickpanel/JoystickPanel_ImGui.cpp
    src/LeChatMauveCard.cpp
    src/LeChatMauve_ImGui.cpp
    src/LironCard.cpp
    src/UniDiskProcessor.cpp
    src/ProFileCard.cpp
    src/SuperDriveGcrCard.cpp
    src/scsi/AppleScsiCard.cpp
    src/scsi/Ncr5380.cpp
    src/scsi/ScsiBus.cpp
    src/SmartPortBusDevice.cpp
    src/M68705P3.cpp
    src/MainWindow.cpp
    src/MainWindow_MemoryMaps.cpp
    src/MainWindow_Panels.cpp
    src/MainWindow_AudioMixer.cpp
    src/audiomixer/AudioMixer_ImGui.cpp
    src/MainWindow_Mockingboard.cpp
    src/MainWindow_Phasor.cpp
    src/MainWindow_EchoPlus.cpp
    src/AyPanelWidgets.cpp
    src/AyTracePanel.cpp
    src/AyTraceReplay.cpp
    src/MainWindow_Midi.cpp
    src/MainWindow_Recording.cpp
    src/MainWindow_RebuiltDisk.cpp
    src/MainWindow_NetworkPanels.cpp
    src/MainWindow_Serial.cpp
    src/MainWindow_FujiNet.cpp
    src/MainWindow_PrinterPanel.cpp
    src/MainWindow_ImageWriter.cpp
    src/MainWindow_SettingsPanels.cpp
    src/mouseinspector/MouseInspector_ImGui.cpp
    src/voxelsettings/VoxelSettings_ImGui.cpp
    src/noslotclock/NoSlotClock_ImGui.cpp
    src/MainWindow_Joystick.cpp
    src/MainWindow_Toolbar.cpp
    src/MainWindow_CrtPanel.cpp
    src/crtsettings/CrtSettings_ImGui.cpp
    src/MainWindow_Abstraction.cpp
    src/MainWindow_DebugPanels.cpp
    src/MainWindow_Cassette.cpp
    src/MainWindow_HgrEditors.cpp
    src/MainWindow_Keyboard.cpp
    src/MainWindow_Welcome.cpp
    src/EditorMemorySnapshot.cpp
    src/PanelTexture.cpp
    src/MainWindow_PageMonitor.cpp
    src/MainWindow_Printer.cpp
    src/MainWindow_TextEditor.cpp
    src/MainWindow_Thanks.cpp
    src/ThanksPictures.cpp
    src/Pom2SfxHost.cpp
    src/sfxbeep/SfxAsmExport.cpp
    src/sfxbeep/SfxEditor.cpp
    src/sfxbeep/SfxModel.cpp
    src/sfxbeep/SfxPulse.cpp
    src/Pom2AyKeysHost.cpp
    src/MainWindow_AyKeys.cpp
    src/MainWindow_AdtPro.cpp
    src/adtpro/AdtProServer_ImGui.cpp
    src/adtpro/AdtProServer_Apple.cpp
    src/adtpro/AdtHost.cpp
    src/adtpro/AdtServer.cpp
    src/aykeys/AyKeysEditor.cpp
    src/aykeys/AySynthPanel.cpp
    src/aykeys/AyKeysEngine.cpp
    src/aykeys/AyRegisterStream.cpp
    src/aykeys/AyTuneLoader.cpp
    src/aykeys/LhaArchive.cpp
    src/aykeys/ElectricDuet.cpp
    src/aykeys/Mb1Player.cpp
    src/aykeys/Pt3Player.cpp
    src/aykeys/Pt3Tables.cpp
    src/MainWindow_BugReport.cpp
    src/MainWindow_CardMonitor.cpp
    src/MainWindow_VidHD.cpp
    src/VidHD_ImGui.cpp
    src/MainWindow_CardShortcuts.cpp
    src/cardshortcuts/CardShortcuts_ImGui.cpp
    src/MainWindow_Layouts.cpp
    src/MainWindow_Shutdown.cpp
    src/MainWindow_Startup.cpp
    src/MainWindow_StartupSettings.cpp
    src/MainWindow_Docking.cpp
    src/MainWindow_Appearance.cpp
    src/UserLayouts.cpp
    src/MainWindow_BasicListing.cpp
    src/MainWindow_OpenUrl.cpp
    src/ApplesoftListing.cpp
    src/DiskBuilder.cpp
    src/ProDOSDiskFs.cpp
    src/IntegerBasicListing.cpp
    src/MainWindow_RomOffer.cpp
    src/UnsavedMediaNotice_ImGui.cpp
    src/MainWindow_Slots.cpp
    src/MainWindow_SlotPanel.cpp
    src/SlotCardPicker.cpp
    src/MainWindow_MediaPanel.cpp
    src/mediapanel/MediaPanel.cpp
    src/mediapanel/MediaPanel_ImGui.cpp
    src/MainWindow_Geometry.cpp
    src/MainWindow_Kiosk.cpp
    ${KIOSK_CORE_SOURCES}
    ${KIOSK_IMGUI_SOURCES}
    src/MainWindow_StoragePanels.cpp
    src/MainWindow_DiskII.cpp
    src/MainWindow_Disk35.cpp
    src/MainWindow_FloppyEmu.cpp
    src/MediaDirectoryCache.cpp
    src/MainWindow_DiskLibrary.cpp
    src/MainWindow_DiskCommander.cpp
    src/Pom2ToolGraphics.cpp
    src/Pom2MemoryViewer.cpp
    src/Pom2DiskInspector.cpp
    src/Pom2ScreenInspector.cpp
    src/basiclisting/BasicListing.cpp
    src/NewDiskette.cpp
    src/MainWindow_Media.cpp
    src/mediaboot/MediaRouting.cpp
    src/MainWindow_Chrome.cpp
    src/HardwareMenu.cpp
    src/MainWindow_Commands.cpp
    src/MainWindow_Help.cpp
    src/MainWindow_StatusBar.cpp
    src/MainWindow_Screen.cpp
    src/ScreenshotExport.cpp
    src/ScreenshotExport.h
    src/RetroArtwork.cpp
    src/MainWindow_Input.cpp
    src/MainWindow_MouseInput.cpp
    src/MainWindow_JoystickInput.cpp
    src/MainWindow_FileInput.cpp
    src/MainWindow_SlotConfig.cpp
    src/MainWindow_SlotChanges.cpp
    src/NetworkCardSettings.cpp
    src/MainWindow_Session.cpp
    src/MainWindow_ConfigProfiles.cpp
    src/PanelRegistry.cpp
    # Host-policy coordinators ported from refactor/core-boundaries-and-coordinators.
    # Renderer-free value/command boundaries over SlotBus + EmulationController;
    # they take no MainWindow dependency, which is why they port across the
    # v0.8.5 panel decomposition unchanged.
    # Public C++17 facade (include/pom2/core.hpp) — PIMPL over Memory/M6502,
    # ported with its contract test. The installable find_package(pom2_core)
    # package is exported below as POM2::core by the pom2_core_sdk install
    # component; the source tree and installed consumer use the same facade.
    src/Pom2Core.cpp
    src/CassetteRecords.cpp
    src/Pom2Core_Snapshot.cpp
    src/Pom2Core_Machine.cpp
    src/Pom2Core_Display.cpp
    src/W5100HostSockets.cpp
    src/W5100NameResolver.cpp
    src/AudioCoordinator.cpp
    src/DebugCoordinator.cpp
    src/DevicePanelCoordinator.cpp
    src/MouseCoordinator.cpp
    src/NetworkCoordinator.cpp
    src/PrinterCoordinator.cpp
    src/PrinterMechanism.cpp
    src/SlotCardFactory.cpp
    src/SlotConfigurationCoordinator.cpp
    src/SlotConfigurationCoordinator_Build.cpp
    src/SlotProvisioningCoordinator.cpp
    src/SlotRebuildCoordinator.cpp
    src/DriveActivity.cpp
    src/StorageCoordinator.cpp
    src/StorageCoordinator_Diversions.cpp
    src/StorageCoordinator_Notch.cpp
    src/StorageCoordinator_HdvBays.cpp
    src/StorageCoordinator_Internal.cpp
    src/StorageCoordinator_Chains.cpp
    src/StorageCoordinator_Persist.cpp
    src/StorageCoordinator_Restore.cpp
    src/StorageCoordinator_Routed.cpp
    src/StorageCoordinator_SmartPortPanel.cpp
    src/ProfileSwitch.cpp
    src/SlotRestart.cpp
    src/MC6821.cpp
    src/memoryviewer/MemoryViewer_ImGui.cpp
    src/memoryviewer/MemoryViewerPolicy.cpp
    src/Mockingboard.cpp
    src/MouseCard.cpp
    src/MouseCardAppleWin.cpp
    src/IIcMouse.cpp
    src/NoSlotClock.cpp
    src/GrapplerCard.cpp
    src/GrapplerClassicCard.cpp
    src/Hd6845Crtc.cpp
    src/VidexVideotermCard.cpp
    src/VidHDCard.cpp
    src/AppleParallelCard.cpp
    src/CentronicsPrinter.cpp
    src/NtscPostProcessor.cpp
    src/CrtEffectStack.cpp
    src/ScreenEffects.cpp
    src/Voxel3DRenderer.cpp
    src/OpenGLShader.cpp
    src/PhasorCard.cpp
    src/PrinterCard.cpp
    src/ImageWriter.cpp
    src/ImageWriter_CustomChars.cpp
    src/ImageWriter_EscP.cpp
    src/ImageWriter_Paper.cpp
    src/ImageWriter_LineBuffer.cpp
    src/ImageWriter_Panel.cpp
    src/ImageWriter_CItoh.cpp
    src/ImageWriter_Diablo.cpp
    src/ImageWriterPdf.cpp
    src/imagewriter/ImageWriter_ImGui.cpp
    src/Rewind_ImGui.cpp
    src/Ssi263.cpp
    src/Ssi263Formant.cpp
    src/Ssi263Native.cpp
    src/Ssi263PhonemeData.cpp
    src/Block512Backing.cpp
    src/Block512Backing_WriteBack.cpp
    src/Block512Backing_Session.cpp
    src/ProDOSHardDiskCard.cpp
    src/ProDOSVolume.cpp
    src/HostFileTag.cpp
    src/ProDOSHostNameMap.cpp
    src/ResourcePaths.cpp
    src/FloppyEmuDevice.cpp
    src/FloppyEmu_ImGui.cpp
    src/Settings.cpp
    src/ConfigProfileStore.cpp
    src/SessionSettings.cpp
    src/Pom2HgrPaintHost.cpp
    src/hgrpaint/Cam16.cpp
    src/hgrpaint/DhgrNtsc8Palette.cpp
    src/hgrpaint/HgrConvert.cpp
    src/hgrpaint/HgrFont.cpp
    src/hgrpaint/HgrImageDecode.cpp
    src/hgrpaint/HgrPaintEditor.cpp
    src/hgrpaint/HgrPaintEditor_Dialogs.cpp
    src/hgrpaint/HgrPaintEditor_Layout.cpp
    src/hgrpaint/HgrPaintEditor_Text.cpp
    src/hgrpaint/HgrPaintEditor_Magnifier.cpp
    src/hgrpaint/HgrPaintEditor_Pattern.cpp
    src/hgrpaint/HgrPaintEditor_Font.cpp
    src/hgrpaint/FontLibrary.cpp
    src/hgrpaint/HgrPaintModel.cpp
    src/hgrpaint/PageMonitorView.cpp
    src/hgrpaint/PaintFont.cpp
    src/hgrpaint/TrueTypeFace.cpp
    src/textpaint/TextArt.cpp
    src/textpaint/TextEditor.cpp
    src/textpaint/TextEditor_Import.cpp
    src/textpaint/TextEditor_Layout.cpp
    src/hgrsprite/HgrSpriteAsmExport.cpp
    src/hgrsprite/HgrSpriteBlit.cpp
    src/hgrsprite/HgrSpriteEditor.cpp
    src/hgrsprite/HgrSpriteStudio.cpp
    src/hgrsprite/HgrSpriteSheet.cpp
    src/SlotBus.cpp
    src/FourPlayCard.cpp
    src/SnesMaxCard.cpp
    src/TranswarpCard.cpp
    src/SlinkyCard.cpp
    src/SamCard.cpp
    src/AlfMusicCard.cpp
    src/MountainMusicSystem.cpp
    src/MusicSystemAudio.cpp
    src/Mea8000.cpp
    src/PorteParoleCard.cpp
    src/Dac8Audio.cpp
    src/Scc8530Device.cpp
    src/WorkstationCard.cpp
    src/Cs8900aDevice.cpp
    src/UthernetCard.cpp
    src/W5100Device.cpp
    src/UthernetIICard.cpp
    src/SlirpNetworkBackend.cpp
    src/BuiltinNatBackend.cpp
    src/NatPacket.cpp
    src/NatDhcp.cpp
    src/NatDns.cpp
    src/NatUdp.cpp
    src/NatTcp.cpp
    src/NatHostSockets.cpp
    src/Uthernet_ImGui.cpp
    src/SmartPort35Unit.cpp
    src/SmartPortCard.cpp
    src/SerialPort.cpp
    src/ChildProcess.cpp
    src/PostScriptRender.cpp
    src/PrinterScreenDump.cpp
    src/PrinterSoundDevice.cpp
    src/PrinterHistory.cpp
    src/SpOverSlipLink.cpp
    src/SpTcpTransport.cpp
    src/SpSerialTransport.cpp
    src/FujiNetCard.cpp
    src/FujiNetRuntime.cpp
    src/FujiNetCardFactory.cpp
    src/FujiNetNetDevice.cpp
    src/FujiNet_ImGui.cpp
    src/SmartPortHdvUnit.cpp
    src/SmartPortUnit.cpp
    src/SmartPort_ImGui.cpp
    src/SnapshotIO.cpp
    src/TnfsClient.cpp
    src/TnfsMedia.cpp
    src/MediaRequest.cpp
    src/MediaSource.cpp
    src/ExchangeMedia.cpp
    src/A2rFlux.cpp
    src/TrackstarImage.cpp
    src/NuFxArchive.cpp
    src/Squeeze.cpp
    src/DiskCopy42.cpp
    src/SpeakerDevice.cpp
    src/SuperSerialCard.cpp
    src/SuperSerialCard_Lines.cpp
    src/SuperSerialTcpTransport.cpp
    src/adtpro/VsDriveProtocol.cpp
    src/adtpro/AdtMachineTransport.cpp
    src/adtpro/AdtBootstrap.cpp
    src/adtpro/AdtEngine.cpp
    src/adtpro/AdtNibble.cpp
    src/adtpro/AdtAdvice.cpp
    src/adtpro/AdtAutoStart.cpp
    src/adtpro/AdtAudioBootstrap.cpp
    src/adtpro/AdtAudioCodec.cpp
    src/adtpro/AdtAudioLink.cpp
    src/adtpro/AdtCassetteLine.cpp
    src/adtpro/AdtGuestUdpBackend.cpp
    src/adtpro/AdtUdpLink.cpp
    src/AudioCaptureDevice.cpp
    src/AudioLineOutput.cpp
    src/HostAddresses.cpp
    src/SystemProfile.cpp
    src/commandpalette/CommandPalette_ImGui.cpp
    src/Pom2Theme.cpp
    src/UiFonts.cpp
    src/RomFetch.cpp
    src/RomImport.cpp
    src/ZipMember.cpp
    src/SevenZipArchive.cpp
    src/romstatus/RomStatus_ImGui.cpp
    src/romstatus/RomInventory.cpp
    src/AbstractionCatalog.cpp
    src/AbstractionLevels_ImGui.cpp
    src/AppleIIeKeyboardLayout.cpp
    src/KeyboardSkin.cpp
    src/Keyboard_ImGui.cpp
    src/toolbar/Toolbar_ImGui.cpp
    src/HostConsole.cpp
    src/HostOpenFiles.cpp
    src/PinchZoom_ImGui.cpp
    src/PinchZoomHost.cpp
    src/SessionEndHost.cpp
    src/NativeFileDialog.cpp
    src/main.cpp
)
if(APPLE)
    list(APPEND SOURCES src/HostOpenFiles_mac.mm src/NativeFileDialog_mac.mm
                        src/PinchZoomHost_mac.mm)
endif()

# ─── Architecture layers ──────────────────────────────────────────────────
# POM2 still emits ONE static archive; these manifests do not change how
# anything is built. What they buy is a configure-time check that the layering
# the code claims is the layering it has: a lower layer may not include a
# higher one, and every first-party header a classified file reaches must
# itself be classified.
#
# The rank order is FOUNDATION < MEDIA < MACHINE < DEVICES < RUNTIME <
# FRONTEND. A violation fails `cmake`, not a test run, so it is caught before
# anything is compiled.
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/Pom2Architecture.cmake)

set(POM2_DEVICES_HEADERS
    src/EchoPlusSpeechFilter.h
    src/MegaAudioSlot.h
    src/Sc01a.h
    src/AyInspector.h
    src/scsi/IScsiTarget.h
    src/StockTimeline.h
    src/Sn76489.h
    src/Sn76489Synth.h
    src/Tms9918BeamClock.h
    src/Tms9918Diagnostics.h
    src/Tms5220Tables.h
    src/Cffa3000Card.h
    src/Ay3_8910.h
    src/AyEventRing.h
    src/AyPsgSynth.h
    src/FujiNetCard.h
    src/FujiNetRuntime.h
    src/FujiNetLink.h
    src/FujiNetNetwork.h
    src/SlotBusClock.h
    src/FujiNetTransport.h
    src/VirtualIISoundCatalog.h
    src/VirtualIISoundLoader.h
    src/MountableMediaCard.h
    src/PascalPrinterRom.h
    src/ProDOSBlockCard.h
    src/CardVideoSource.h
    src/VidHDPreferences.h
    src/SlotRomAsm.h
    src/DiskIIBootRom.h
    src/DiskIIBootRom13.h
    src/SuperSerialTransport.h
    src/Via6522.h
    src/W5100Resolver.h
    src/W5100Socket.h
)

set(POM2_DEVICES_SOURCES
    src/DiskIICard_Session.cpp
    src/CffaCard.cpp
    src/CffaCard_Session.cpp
    src/ClockCard.cpp
    src/Cs8900aDevice.cpp
    src/DiskIICard.cpp
    src/DiskIICard_Cycles.cpp
    src/DiskIICard_Sequencer.cpp
    src/DiskIICard_Trace.cpp
    src/EchoPlusCard.cpp
    src/EchoPlusTMS5220Card.cpp
    src/EchoPlusTMS5220Snapshot.cpp
    src/Tms5220.cpp
    src/FloppyEmuDevice.cpp
    src/FujiNetCard.cpp
    src/FujiNetRuntime.cpp
    src/GrapplerCard.cpp
    src/GrapplerClassicCard.cpp
    src/Hd6845Crtc.cpp
    src/VidexVideotermCard.cpp
    src/VidHDCard.cpp
    src/AppleParallelCard.cpp
    src/CentronicsPrinter.cpp
    src/LeChatMauveCard.cpp
    src/IIcExternalSmartPort.cpp
    src/LironCard.cpp
    src/UniDiskProcessor.cpp
    src/ProFileCard.cpp
    src/SuperDriveGcrCard.cpp
    src/scsi/AppleScsiCard.cpp
    src/scsi/Ncr5380.cpp
    src/scsi/ScsiBus.cpp
    src/SmartPortBusDevice.cpp
    src/M68705P3.cpp
    src/MC6821.cpp
    src/Mockingboard.cpp
    src/MouseCard.cpp
    src/MouseCardAppleWin.cpp
    src/IIcMouse.cpp
    src/PhasorCard.cpp
    src/PrinterCard.cpp
    src/ProDOSHardDiskCard.cpp
    src/FourPlayCard.cpp
    src/TestPortCard.cpp
    src/SnesMaxCard.cpp
    src/TranswarpCard.cpp
    src/SlinkyCard.cpp
    src/SamCard.cpp
    src/AlfMusicCard.cpp
    src/MountainMusicSystem.cpp
    src/MusicSystemAudio.cpp
    src/Mea8000.cpp
    src/PorteParoleCard.cpp
    src/Dac8Audio.cpp
    src/Scc8530Device.cpp
    src/SmartPort35Unit.cpp
    src/SmartPortCard.cpp
    src/SmartPortHdvUnit.cpp
    src/SmartPortUnit.cpp
    src/AlsCpmCard.cpp
    src/SoftCardIICard.cpp
    src/SoftCard2Protocol.cpp
    src/ApplicardCard.cpp
    src/Ccs7710Card.cpp
    src/Mc6840Ptm.cpp
    src/Mc6850Acia.cpp
    src/PassportMidiCard.cpp
    src/MidiMessageAssembler.cpp
    src/MidiFileWriter.cpp
    src/AyMusicExport.cpp
    src/WavRecorder.cpp
    src/EzColorCard.cpp
    src/TMS9918.cpp
    src/Dan2Card.cpp
    src/SaturnCard.cpp
    src/VidexUltratermCard.cpp
    src/PremiumSoftCard.cpp
    src/SoftCardZ80.cpp
    src/Ssi263.cpp
    src/Ssi263Formant.cpp
    src/Ssi263Native.cpp
    src/Ssi263PhonemeData.cpp
    src/SuperSerialCard.cpp
    src/SuperSerialCard_Lines.cpp
    src/UthernetCard.cpp
    src/UthernetIICard.cpp
    src/W5100Device.cpp
    src/WorkstationCard.cpp
)

# Platform primitives with ZERO first-party includes: process supervision and
# serial ports, in the same category as SocketCompat.h. They were RUNTIME on
# the branch, which forced FujiNetCard into an upward include just to own its
# helper process. Foundation is where they actually belong — the guard asking
# the question is what surfaced it.
#
# FujiNetCard itself is now a DEVICES card like any other: it takes its link,
# transport and `N:` device through the FujiNetLink / FujiNetTransport /
# FujiNetNetwork interfaces, and makeFujiNetCard (RUNTIME) is the only place
# that names SpOverSlipLink or FujiNetNetDevice.
set(POM2_FOUNDATION_SOURCES
    src/SessionArchive.cpp
    src/ZlibStream.cpp
    src/CorpusManifest.cpp
    src/CharRomDump.cpp
    src/ChildProcess.cpp
    src/SerialPort.cpp
)

set(POM2_FOUNDATION_HEADERS
    src/Cp437.h
    src/GuestNameText.h
    src/VidHDShrRow.h
    src/SampleRing.h
    src/HostPause.h
    src/ReadWholeFile.h
    src/Utf8Path.h
    src/Utf8Args.h
    src/HangupSignal.h
    src/SessionArchive.h
    src/ZlibStream.h
    src/CorpusManifest.h
    src/SessionIO.h
    src/SessionMediaBudget.h
    src/DriveSoundPolicy.h
    src/MediaWritePolicy.h
    src/MediaNotch.h
    src/Sha256.h
    src/TwoImgHeader.h
    src/AudioBufferLadder.h
    src/AudioWarmup.h
    src/AudioBufferPolicy.h
    src/AudioDeviceWatch.h
    src/cassettedeck/DeckCounter.h
    src/WozBitTiming.h
    src/WozFluxPhase.h
    src/WozLimits.h
    src/WozCompat.h
    src/AudioSource.h
    src/ByteIO.h
    src/EventRing.h
    src/CharRomDump.h
    src/ChildProcess.h
    src/FloppySoundSink.h
    src/Logger.h
    src/HostIoEpoch.h
    src/MachineRestartEpoch.h
    src/HostClock.h
    src/HostPacing.h
    src/InputEvent.h
    src/NetworkBackend.h
    src/NetworkValues.h
    src/PersistentFs.h
    src/Pom2Build.h
    src/PrinterSoundSink.h
    src/SerialPort.h
    src/LironCommand.h
    src/SmartPortCallHandler.h
    src/SmartPortBusPort.h
    src/SettingsList.h
)

set(POM2_FRONTEND_HEADERS
    src/FloppyBrowserCache.h
    src/ToolGraphics.h
    src/ToolFont.h
    src/disklibrary/DrivePicture.h
    src/DriveRackInventory.h
    src/mediaboot/MediaRouting.h
    src/DriveRackMount.h
    src/RebuiltDiskWatch.h
    src/disklibrary/LibraryPicture.h
    src/screeninspector/ScreenInspectorHost.h
    src/diskinspector/DiskInspectorHost.h
    src/OwnListenerPorts.h
    src/HoverFocus.h
    src/RecentDisksMenu.h
    src/LibretroPreview.h
    src/disklibrary/PreviewPath.h
    src/diskcommander/CommanderState.h
    src/diskcommander/CommanderMediaGuard.h
    src/diskcommander/CommanderFilter.h
    src/diskcommander/CommanderFormats.h
    src/diskcommander/CopyRules.h
    src/diskcommander/LineEndings.h
    src/diskcommander/AnimationPlayback.h
    src/diskcommander/ExtendedPreview.h
    src/adtpro/AdtLegacySettings.h
    src/adtpro/AdtProServer_Widgets.h
    src/UnsavedMediaNotice_ImGui.h
    src/SettingRebuild.h
    src/FujiNetConfigHostClick.h
    src/AudioCoordinator.h
    src/DebugCoordinator.h
    src/debugger/Debugger_ImGui.h
    src/debugger/DebuggerCommands.h
    src/debugger/DebuggerStopInput.h
    src/debugger/SymbolStops.h
    src/debugger/DebuggerMemoryRow.h
    src/debugger/DebuggerWatchFrame.h
    src/DebugAddressMenu.h
    src/DisasmNavigation.h
    src/AyTracePanel.h
    src/AyTraceReplay.h
    src/diskinspector/DiskInspectorPane.h
    src/DiskSurfaceMap.h
    src/DisasmListing.h
    src/DisasmOperand.h
    src/BeamPosition.h
    src/screeninspector/ScreenInspector_ImGui.h
    src/CycleMonitor.h
    src/MemoryHeatmap.h
    src/memoryheatmap/MemoryHeatmap_ImGui.h
    src/memoryheatmap/MemoryHeatmapView.h
    src/WindowCapture.h
    src/ScreenProbe.h
    src/AppleIoNames.h
    src/ThanksCredits.h
    src/ThanksPictures.h
    src/Pom2SfxHost.h
    src/FetchedPagesFile.h
    src/SlowMotion.h
    src/NativeFileDialog.h
    src/FilePathPicker.h
    src/SessionFilePicker.h
    src/DevicePanelCoordinator.h
    src/HostConsole.h
    src/HostOpenFiles.h
    src/PinchZoom.h
    src/PinchZoom_ImGui.h
    src/PinchZoomHost.h
    src/SessionEndHost.h
    src/IconsFontAwesome6.h
    src/CrtPresets.h
    src/CrtPanelPolicy.h
    src/ScreenEffects.h
    src/HardwareMenu.h
    src/toolbar/ToolbarClock.h
    src/NtscParams.h
    src/crtsettings/CrtSettings_ImGui.h
    src/mouseinspector/MouseInspector_ImGui.h
    src/voxelsettings/VoxelSettings_ImGui.h
    src/noslotclock/NoSlotClock_ImGui.h
    src/Ssi263Voice_ImGui.h
    src/audiomixer/AudioMixer_ImGui.h
    src/VidHD_ImGui.h
    src/KeyChord.h
    src/keyboard/KeyRouting.h
    src/keyboard/NationalKeys.h
    src/kiosk/KioskNavigation.h
    src/commandpalette/CardShortcutCommands.h
    src/commandpalette/QuickSlotCommands.h
    src/HostAltKeys.h
    src/BugReportUrl.h
    src/ShortcutHelpSection.h
    src/KeyboardJoystick.h
    src/Mat4.h
    src/MouseCoordinator.h
    src/MouseGrab.h
    src/WindowFit.h
    src/MousePaddleButtons.h
    src/MouseSync.h
    src/NetworkCoordinator.h
    src/PaddleMouse.h
    src/PaintCardBatcher.h
    src/PanelCatalog.h
    src/PanelRegistry.h
    src/PersistentModal.h
    src/RomOfferText.h
    src/Pom2GL.h
    src/PrinterCoordinator.h
    src/PrinterMechanism.h
    src/PrinterFeedCursor.h
    src/RomCatalog.h
    src/SlotCardCatalog.h
    src/SlotConnectors.h
    src/SlotCardPolicy.h
    src/SlotCardPicker.h
    src/MediaPanelPaths.h
    src/mediapanel/MediaPanel.h
    src/mediapanel/MediaPanel_ImGui.h
    src/SerialPanelState.h
    src/cardshortcuts/CardShortcutMenu.h
    src/cardshortcuts/MegaAudioPlan.h
    src/cardshortcuts/CardShortcuts_ImGui.h
    src/SlotCardFactory.h
    src/SlotConfigurationCoordinator.h
    src/SlotProvisioningCoordinator.h
    src/SlotRebuildCoordinator.h
    src/SlotRestart.h
    src/StatusLed.h
    src/StorageCoordinator.h
    src/hgrpaint/HgrPaintEditorTables.h
    src/hgrpaint/IHgrPaintHost.h
    src/PaintDisplayHold.h
    src/hgrpaint/ImportCommon.h
    src/hgrpaint/PageMonitor.h
    src/hgrpaint/PageMonitorView.h
    src/hgrpaint/PaintFont.h
    src/hgrpaint/TrueTypeFace.h
    src/hgrpaint/FontLibrary.h
    src/hgrpaint/TextToolPolicy.h
    src/textpaint/TextArt.h
    src/textpaint/TextEditor.h
    src/textpaint/TextPageModel.h
    src/textpaint/TextPageFiles.h
    src/hgrpaint/PaintLayout.h
    src/hgrsprite/HgrSpriteLayout.h
    src/sfxbeep/ISfxHost.h
    src/sfxbeep/SfxAsmExport.h
    src/sfxbeep/SfxBank.h
    src/sfxbeep/SfxEditor.h
    src/sfxbeep/SfxModel.h
    src/sfxbeep/SfxPulse.h
    src/AyKeysAudio.h
    src/SfxPreviewAudio.h
    src/Pom2AyKeysHost.h
    src/aykeys/AyKeysEditor.h
    src/aykeys/AySynthPanel.h
    src/aykeys/AyKeysEngine.h
    src/aykeys/AyKeysVoice.h
    src/aykeys/AyRegisterStream.h
    src/aykeys/AyTimeText.h
    src/aykeys/AyTimeline.h
    src/aykeys/AyTuneLoader.h
    src/aykeys/LhaArchive.h
    src/aykeys/IAyKeysHost.h
    src/aykeys/ElectricDuet.h
    src/aykeys/Mb1Player.h
    src/aykeys/Pt3Player.h
    src/aykeys/Pt3Tables.h
)

set(POM2_FRONTEND_SOURCES
    src/AudioCoordinator.cpp
    src/debugger/Debugger_ImGui.cpp
    src/debugger/Debugger_ImGui_Breakpoints.cpp
    src/debugger/Debugger_ImGui_Watch.cpp
    src/debugger/Debugger_ImGui_Restart.cpp
    src/debugger/SymbolStops.cpp
    src/debugger/Debugger_Assembler.cpp
    src/debugger/DebuggerCommands.cpp
    src/debugger/DebuggerWatchFrame.cpp
    src/debugger/Debugger_ImGui_Machine.cpp
    src/DisasmNavigation.cpp
    src/DisasmListing.cpp
    src/screeninspector/ScreenInspector_ImGui.cpp
    src/MemoryHeatmap.cpp
    src/memoryheatmap/MemoryHeatmap_ImGui.cpp
    src/memoryheatmap/MemoryHeatmap_ImGui_Machine.cpp
    src/memoryheatmap/MemoryHeatmap_ImGui_Paint.cpp
    src/memoryheatmap/MemoryHeatmap_ImGui_Panel.cpp
    src/memoryheatmap/MemoryHeatmap_ImGui_Grids.cpp
    src/memoryheatmap/MemoryHeatmap_ImGui_Show.cpp
    src/memoryheatmap/MemoryHeatmap_ImGui_Status.cpp
    src/memoryheatmap/MemoryHeatmap_ImGui_Toolbar.cpp
    src/memoryheatmap/MemoryHeatmapView.cpp
    src/WindowCapture.cpp
    src/ScreenProbe.cpp
    src/FetchedPagesFile.cpp
    src/PanelRegistry.cpp
    src/MainWindow_AudioMixer.cpp
    src/audiomixer/AudioMixer_ImGui.cpp
    src/MainWindow_Mockingboard.cpp
    src/MainWindow_Phasor.cpp
    src/MainWindow_EchoPlus.cpp
    src/AyPanelWidgets.cpp
    src/AyTracePanel.cpp
    src/AyTraceReplay.cpp
    src/MainWindow_Midi.cpp
    src/MainWindow_Recording.cpp
    src/MainWindow_RebuiltDisk.cpp
    src/MainWindow_Abstraction.cpp
    src/MainWindow_DebugPanels.cpp
    src/MainWindow_Cassette.cpp
    src/MainWindow_HgrEditors.cpp
    src/MainWindow_Keyboard.cpp
    src/MainWindow_Welcome.cpp
    src/EditorMemorySnapshot.cpp
    src/PanelTexture.cpp
    src/MainWindow_PageMonitor.cpp
    src/MainWindow_Printer.cpp
    src/MainWindow_TextEditor.cpp
    src/MainWindow_Thanks.cpp
    src/ThanksPictures.cpp
    src/Pom2SfxHost.cpp
    src/sfxbeep/SfxAsmExport.cpp
    src/sfxbeep/SfxEditor.cpp
    src/sfxbeep/SfxModel.cpp
    src/sfxbeep/SfxPulse.cpp
    src/Pom2AyKeysHost.cpp
    src/MainWindow_AyKeys.cpp
    src/MainWindow_AdtPro.cpp
    src/adtpro/AdtProServer_ImGui.cpp
    src/adtpro/AdtProServer_Apple.cpp
    src/adtpro/AdtHost.cpp
    src/adtpro/AdtServer.cpp
    src/aykeys/AyKeysEditor.cpp
    src/aykeys/AySynthPanel.cpp
    src/aykeys/AyKeysEngine.cpp
    src/aykeys/AyRegisterStream.cpp
    src/aykeys/AyTuneLoader.cpp
    src/aykeys/LhaArchive.cpp
    src/aykeys/ElectricDuet.cpp
    src/aykeys/Mb1Player.cpp
    src/aykeys/Pt3Player.cpp
    src/aykeys/Pt3Tables.cpp
    src/MainWindow_BugReport.cpp
    src/MainWindow_CardMonitor.cpp
    src/MainWindow_VidHD.cpp
    src/VidHD_ImGui.cpp
    src/MainWindow_CardShortcuts.cpp
    src/cardshortcuts/CardShortcuts_ImGui.cpp
    src/MainWindow_Layouts.cpp
    src/MainWindow_Shutdown.cpp
    src/MainWindow_Startup.cpp
    src/MainWindow_StartupSettings.cpp
    src/MainWindow_Docking.cpp
    src/MainWindow_Appearance.cpp
    src/UserLayouts.cpp
    src/MainWindow_BasicListing.cpp
    src/MainWindow_OpenUrl.cpp
    src/MainWindow_RomOffer.cpp
    src/UnsavedMediaNotice_ImGui.cpp
    src/MainWindow_Panels.cpp
    src/MainWindow_SettingsPanels.cpp
    src/mouseinspector/MouseInspector_ImGui.cpp
    src/voxelsettings/VoxelSettings_ImGui.cpp
    src/noslotclock/NoSlotClock_ImGui.cpp
    src/MainWindow_Joystick.cpp
    src/MainWindow_Toolbar.cpp
    src/MainWindow_CrtPanel.cpp
    src/crtsettings/CrtSettings_ImGui.cpp
    # The two other application roots. main.cpp is already here; a benchmark
    # and a headless runner are composition roots too, and classifying them
    # anywhere lower would just be a lie the guard then enforces.
    src/pom2_bench.cpp
    src/pom2_corpus.cpp
    src/adtpro/pom2_adt.cpp
    src/adtpro/pom2_adt_audio.cpp
    src/pom2_cpm.cpp
    src/pom2_disk.cpp
    src/pom2_burst_predict.cpp
    src/pom2_dos33.cpp
    src/pom2_prodos.cpp
    src/pom2_headless.cpp
    src/DebugCoordinator.cpp
    src/DevicePanelCoordinator.cpp
    src/MouseCoordinator.cpp
    src/NetworkCoordinator.cpp
    src/PrinterCoordinator.cpp
    src/PrinterMechanism.cpp
    src/SlotCardFactory.cpp
    src/SlotConfigurationCoordinator.cpp
    src/SlotConfigurationCoordinator_Build.cpp
    src/SlotProvisioningCoordinator.cpp
    src/SlotRebuildCoordinator.cpp
    src/DriveActivity.cpp
    src/StorageCoordinator.cpp
    src/StorageCoordinator_Diversions.cpp
    src/StorageCoordinator_Notch.cpp
    src/StorageCoordinator_HdvBays.cpp
    src/StorageCoordinator_Internal.cpp
    src/StorageCoordinator_Chains.cpp
    src/StorageCoordinator_Persist.cpp
    src/StorageCoordinator_Restore.cpp
    src/StorageCoordinator_Routed.cpp
    src/StorageCoordinator_SmartPortPanel.cpp
    src/ProfileSwitch.cpp
    src/SlotRestart.cpp
    src/cassettedeck/CassetteDeck_ImGui.cpp
    src/cassettedeck/Pom2CassetteDeck.cpp
    src/CliDispatcher.cpp
    src/CliRunner.cpp
    src/Disk35Controller_ImGui.cpp
    src/DiskController_ImGui.cpp
    src/DiskFlux_ImGui.cpp
    src/DriveRack_ImGui.cpp
    src/DriveRackFilePicker.cpp
    src/SessionFilePicker.cpp
    src/MainWindow_SessionFiles.cpp
    src/BrowserFiles.cpp
    src/DriveRackInventory.cpp
    src/DriveRackMount.cpp
    src/RebuiltDiskWatch.cpp
    src/RebuiltDiskWatchPolicy.cpp
    src/cardshortcuts/CardShortcutMenu.cpp
    src/MainWindow_DriveRack.cpp
    src/diskinspector/DiskInspector_ImGui.cpp
    src/DiskInspectorDevices.cpp
    src/diskinspector/DiskInspectorPaint.cpp
    src/diskinspector/DiskInspectorView.cpp
    src/DiskFormatMap.cpp
    src/BlockVolumeMap.cpp
    src/DiskSurface35.cpp
    src/disklibrary/DiskLibrary_ImGui.cpp
    ${DISKCOMMANDER_FRONTEND_SOURCES}
    src/diskinspector/DiskInspector_BlockMap.cpp
    src/HdvController_ImGui.cpp
    src/JoystickInput.cpp
    src/joystickpanel/JoystickPanel_ImGui.cpp
    src/LeChatMauve_ImGui.cpp
    src/MainWindow.cpp
    src/MainWindow_NetworkPanels.cpp
    src/MainWindow_Serial.cpp
    src/MainWindow_FujiNet.cpp
    src/MainWindow_PrinterPanel.cpp
    src/MainWindow_ImageWriter.cpp
    src/MainWindow_MemoryMaps.cpp
    src/MainWindow_Slots.cpp
    src/MainWindow_SlotPanel.cpp
    src/SlotCardPicker.cpp
    src/MainWindow_MediaPanel.cpp
    src/mediapanel/MediaPanel.cpp
    src/mediapanel/MediaPanel_ImGui.cpp
    src/MainWindow_Geometry.cpp
    src/MainWindow_Kiosk.cpp
    ${KIOSK_CORE_SOURCES}
    ${KIOSK_IMGUI_SOURCES}
    src/MainWindow_StoragePanels.cpp
    src/MainWindow_DiskII.cpp
    src/MainWindow_Disk35.cpp
    src/MainWindow_FloppyEmu.cpp
    src/MediaDirectoryCache.cpp
    src/MainWindow_DiskLibrary.cpp
    src/MainWindow_DiskCommander.cpp
    src/Pom2ToolGraphics.cpp
    src/Pom2MemoryViewer.cpp
    src/Pom2DiskInspector.cpp
    src/Pom2ScreenInspector.cpp
    src/basiclisting/BasicListing.cpp
    src/MainWindow_Media.cpp
    src/mediaboot/MediaRouting.cpp
    src/MainWindow_Chrome.cpp
    src/HardwareMenu.cpp
    src/MainWindow_Commands.cpp
    src/MainWindow_Help.cpp
    src/MainWindow_StatusBar.cpp
    src/MainWindow_Screen.cpp
    src/ScreenshotExport.cpp
    src/ScreenshotExport.h
    src/RetroArtwork.cpp
    src/MainWindow_Input.cpp
    src/MainWindow_MouseInput.cpp
    src/MainWindow_JoystickInput.cpp
    src/MainWindow_FileInput.cpp
    src/MainWindow_SlotConfig.cpp
    src/MainWindow_SlotChanges.cpp
    src/NetworkCardSettings.cpp
    src/MainWindow_Session.cpp
    src/MainWindow_ConfigProfiles.cpp
    src/memoryviewer/MemoryViewer_ImGui.cpp
    src/memoryviewer/MemoryViewerPolicy.cpp
    src/NtscPostProcessor.cpp
    src/CrtEffectStack.cpp
    src/ScreenEffects.cpp
    src/Voxel3DRenderer.cpp
    src/OpenGLShader.cpp
    src/imagewriter/ImageWriter_ImGui.cpp
    src/Rewind_ImGui.cpp
    src/FloppyEmu_ImGui.cpp
    src/Settings.cpp
    src/ConfigProfileStore.cpp
    src/SessionSettings.cpp
    src/Pom2HgrPaintHost.cpp
    src/hgrpaint/Cam16.cpp
    src/hgrpaint/DhgrNtsc8Palette.cpp
    src/hgrpaint/HgrConvert.cpp
    src/hgrpaint/HgrImageDecode.cpp
    src/hgrpaint/HgrPaintEditor.cpp
    src/hgrpaint/HgrPaintEditor_Dialogs.cpp
    src/hgrpaint/HgrPaintEditor_Layout.cpp
    src/hgrpaint/HgrPaintEditor_Text.cpp
    src/hgrpaint/HgrPaintEditor_Magnifier.cpp
    src/hgrpaint/HgrPaintEditor_Pattern.cpp
    src/hgrpaint/HgrPaintEditor_Font.cpp
    src/hgrpaint/FontLibrary.cpp
    src/hgrpaint/HgrPaintModel.cpp
    src/hgrpaint/PageMonitorView.cpp
    src/hgrpaint/PaintFont.cpp
    src/hgrpaint/TrueTypeFace.cpp
    src/textpaint/TextArt.cpp
    src/textpaint/TextEditor.cpp
    src/textpaint/TextEditor_Import.cpp
    src/textpaint/TextEditor_Layout.cpp
    src/hgrsprite/HgrSpriteAsmExport.cpp
    src/hgrsprite/HgrSpriteBlit.cpp
    src/hgrsprite/HgrSpriteEditor.cpp
    src/hgrsprite/HgrSpriteStudio.cpp
    src/hgrsprite/HgrSpriteSheet.cpp
    src/Uthernet_ImGui.cpp
    src/FujiNet_ImGui.cpp
    src/SmartPort_ImGui.cpp
    src/commandpalette/CommandPalette_ImGui.cpp
    src/Pom2Theme.cpp
    src/UiFonts.cpp
    src/romstatus/RomStatus_ImGui.cpp
    src/romstatus/RomInventory.cpp
    src/AbstractionCatalog.cpp
    src/AbstractionLevels_ImGui.cpp
    src/AppleIIeKeyboardLayout.cpp
    src/KeyboardSkin.cpp
    src/Keyboard_ImGui.cpp
    src/toolbar/Toolbar_ImGui.cpp
    src/HostConsole.cpp
    src/HostOpenFiles.cpp
    src/PinchZoom_ImGui.cpp
    src/PinchZoomHost.cpp
    src/SessionEndHost.cpp
    src/NativeFileDialog.cpp
    src/main.cpp
)

set(POM2_MACHINE_HEADERS
    src/CassetteLine.h
    src/IWMDriveTimer.h
    src/Z80StateBlob.h
    src/DebugAddress.h
    src/Opcode6502.h
    src/ChatMauvePalette.h
    src/Apple2VideoDecode.h
    src/AppleKeyLatch.h
    src/CpuClock.h
    src/ScreenLead.h
    src/CpuSocketAccelerator.h
    src/MemoryProfile.h
    src/MemoryWatchSink.h
    src/HeatReplayMute.h
    src/PaddleInputs.h
    src/RomErrata.h
    src/SiriusJoyport.h
    src/SlotPeripheral.h
    src/CardTraceSink.h
)

set(POM2_MACHINE_SOURCES
    src/Assembler6502.cpp
    src/Keyboard.cpp
    src/MemoryWatch.cpp
    src/MemoryLanguageCard.cpp
    src/MemoryPaste.cpp
    src/MemoryVideoLog.cpp
    src/MemoryBeamView.cpp
    src/M6502.cpp
    src/M6502_Undoc.cpp
    src/Z80.cpp
    src/Memory.cpp
    src/MemoryGamePort.cpp
    src/MemoryCpuView.cpp
    src/MemorySnapshotEnvironment.cpp
    src/MemorySnapshotValidation.cpp
    src/MemorySnapshot.cpp
    src/MemoryProfile_IIcClass.cpp
    src/AppleWinNtsc.cpp
    src/CassetteDevice.cpp
    src/CassetteDevice_Session.cpp
    src/Disassembler6502.cpp
    src/IWMDevice.cpp
    src/SmartPortHub.cpp
    src/Sony35Drive.cpp
    src/Sony35Drive_Session.cpp
    src/NoSlotClock.cpp
    src/ZipChip.cpp
    src/FastChip.cpp
    src/SlotBus.cpp
    src/SpeakerDevice.cpp
    src/SystemProfile.cpp
)

set(POM2_MEDIA_HEADERS
    src/ZipMember.h
    src/SevenZipArchive.h
    src/SectorFields.h
    src/DisketteFile.h
    src/NewDiskette.h
    src/DiskSlotClass.h
    src/hgrpaint/HgrPageTag.h
    src/HeadTrail.h
    src/Disk35Mfm.h
    src/Disk35Bitstream.h
    src/AtomicFileReplace.h
    src/PngFile.h
    src/SectorOrderSniff.h
    src/MediaAutosave.h
    src/MediaFileLock.h
    src/HostToolFiles.h
    src/ServedMediaFiles.h
    src/MediaRescue.h
    src/TwoImg.h
    src/MacBinary.h
)

set(POM2_MEDIA_SOURCES
    src/ZipMember.cpp
    src/SevenZipArchive.cpp
    src/TrackstarImage.cpp
    src/A2rFlux.cpp
    src/NewDiskette.cpp
    src/DiskCopy42.cpp
    ${DISKCOMMANDER_CATALOG_SOURCES}
    src/CpmDiskFs.cpp
    src/Dos33DiskFs.cpp
    src/ApplesoftListing.cpp
    src/WozRecover.cpp
    src/ApplesoftTokenizer.cpp
    src/AppleSingle.cpp
    src/DiskBuilder.cpp
    src/ProDOSDiskFs.cpp
    src/ProDOSImageFile.cpp
    src/HostFileImport.cpp
    src/IntegerBasicListing.cpp
    src/DiskImage_Session.cpp
    src/DiskImage_SessionWritable.cpp
    src/AtaBlockDevice.cpp
    src/Block512Backing.cpp
    src/Block512Backing_WriteBack.cpp
    src/Block512Backing_Session.cpp
    src/Disk35Image.cpp
    src/Disk35Image_Bitstream.cpp
    src/Disk35Image_Session.cpp
    src/DiskImage.cpp
    src/DiskImageWozFlux.cpp
    src/DiskImage_WriteBack.cpp
    src/DiskImage_Catalog.cpp
    src/ProDOSVolume.cpp
    src/HostFileTag.cpp
    src/ProDOSHostNameMap.cpp
    src/ResourcePaths.cpp
    src/SnapshotIO.cpp
    src/Sony35Gcr.cpp
    src/NuFxArchive.cpp
    src/Squeeze.cpp
    src/BinaryII.cpp
    src/BinSCII.cpp
)

set(POM2_RUNTIME_HEADERS
    src/HayesModem.h
    src/McpProtocol.h
    src/AiControlServer_Listener.h
    src/MixedTextChoice.h
    src/HostMidiPort.h
    src/MachineTimeDevice.h
    src/StateMutex.h
    src/AcmeReport.h
    src/Cc65DebugInfo.h
    src/SessionSnapshot.h
    src/SessionIIc.h
    src/SessionFiles.h
    src/SessionMedia.h
    src/SessionDebugger.h
    src/DebuggerWatchList.h
    src/QuickSlots.h
    src/InputRecording.h
    src/PrinterRender.h
    src/AiControlJson.h
    src/PrinterPortControl.h
    src/AudioMix.h
    src/Pom2CoreImpl.h
    src/ProfileBurstBoard.h
    src/Apple2Display_Internal.h
    include/pom2/core.hpp
    src/Debugger.h
    src/InterruptLoad.h
    src/OsCallTrace.h
    src/DebugExpression.h
    src/DebuggerSymbols.h
    src/DebuggerInstruction.h
    src/DebuggerPatch.h
    src/InstructionTraceSink.h
    src/DebuggerSourceMap.h
    # MediaMount.h is pure contract — one <string> include and forward
    # declarations — but its implementation reaches DiskIICard and
    # EmulationController, so the pair is runtime. Nothing below the frontend
    # includes it, which is what makes the move free.
    src/MediaMount.h
    src/FujiNetCardFactory.h
    src/FujiNetNetDevice.h
    src/ImageWriterDmpForeign.h
    src/ImageWriterRom.h
    src/ImageWriterDip.h
    src/ImageWriterSerialLink.h
    src/SlipFramer.h
    src/SocketCompat.h
    src/SocketUtil.h
    src/SpOverSlipLink.h
    src/SpTransport.h
    src/SuperSerialTcpTransport.h
    src/adtpro/VsDriveProtocol.h
    src/adtpro/AdtMachineTransport.h
    src/adtpro/AdtVolumeClaim.h
    src/adtpro/AdtBootstrap.h
    src/adtpro/AdtEngine.h
    src/adtpro/AdtNibble.h
    src/adtpro/AdtAdvice.h
    src/adtpro/AdtAutoStart.h
    src/adtpro/AdtAudioBootstrap.h
    src/adtpro/AdtAudioCodec.h
    src/adtpro/AdtAudioLink.h
    src/adtpro/AdtCassetteLine.h
    src/adtpro/AdtGuestUdpBackend.h
    src/adtpro/AdtLink.h
    src/adtpro/AdtUdpEnvelope.h
    src/adtpro/AdtUdpLink.h
    src/AudioCaptureDevice.h
    src/AudioLineOutput.h
    src/HostAddresses.h
    src/ThreadGuard.h
    src/ThreadPriority.h
    src/W5100NameResolver.h
    src/BuiltinNatBackend.h
    src/NatPacket.h
    src/NatDhcp.h
    src/NatDns.h
    src/NatGuestSink.h
    src/NatHost.h
    src/NatUdp.h
    src/NatTcp.h
    src/SuperSerialKeyboard.h
)

set(POM2_RUNTIME_SOURCES
    src/InstructionTrace.cpp
    src/ProfileExport.cpp
    src/MidiOutputCoordinator.cpp
    src/HostMidiPort_mac.cpp
    src/HostMidiPort_win.cpp
    src/HostMidiPort_alsa.cpp
    src/HostMidiPort_null.cpp
    src/SessionSnapshot.cpp
    src/SessionIIc.cpp
    src/SessionFiles.cpp
    src/SessionMedia.cpp
    src/SessionDebugger.cpp
    src/QuickSlots.cpp
    src/InputRecording.cpp
    src/SessionMachine.cpp
    src/SessionCards.cpp
    src/SessionCardsCpu.cpp
    src/SessionCardsNet.cpp
    src/SessionLoadQueue.cpp
    src/BrowserSessionStore.cpp
    src/AiControlServer.cpp
    src/AiControlServer_Printer.cpp
    src/AiControlServer_Program.cpp
    src/AiControlServer_Mouse.cpp
    src/ProgramLoad.cpp
    src/PrinterPortControl.cpp
    src/PrinterRender.cpp
    src/Debugger.cpp
    src/OsCallTrace.cpp
    src/OsCallTrace_Guest.cpp
    src/MediaMount.cpp
    src/MediaBoot.cpp
    src/TnfsClient.cpp
    src/TnfsMedia.cpp
    src/MediaRequest.cpp
    src/MediaSource.cpp
    src/ExchangeMedia.cpp
    src/Apple2Display.cpp
    src/TextScreenCapture.cpp
    src/Apple2Display_ChatMauve.cpp
    src/Apple2Display_Beam.cpp
    src/Apple2Display_LoRes7M.cpp
    src/Apple2Display_Burst.cpp
    src/Apple2Display_OeDemod.cpp
    src/ColourBurst.cpp
    src/PalColourEncoder.cpp
    src/BurstMonitor.cpp
    src/BurstPredict.cpp
    src/AudioDevice.cpp
    src/CharRomCatalog.cpp
    src/EmulationController.cpp
    src/EmulationController_Socket.cpp
    src/EmulationController_Storage.cpp
    src/EmulationController_Clock.cpp
    src/EmulationController_TimeTravel.cpp
    src/EmulationController_Input.cpp
    src/EmulationController_Reset.cpp
    src/BlockWriteBackExecutor.cpp
    src/FloppySoundDevice.cpp
    src/FujiNetCardFactory.cpp
    src/FujiNetNetDevice.cpp
    src/ImageWriter.cpp
    src/ImageWriter_CustomChars.cpp
    src/ImageWriter_EscP.cpp
    src/ImageWriter_Paper.cpp
    src/ImageWriter_LineBuffer.cpp
    src/ImageWriter_Panel.cpp
    src/ImageWriter_CItoh.cpp
    src/ImageWriter_Diablo.cpp
    src/ImageWriterPdf.cpp
    src/MachineSnapshot.cpp
    src/Pom2Core.cpp
    src/CassetteRecords.cpp
    src/Pom2Core_Snapshot.cpp
    src/Pom2Core_Machine.cpp
    src/Pom2Core_Display.cpp
    src/PrinterHistory.cpp
    src/PostScriptRender.cpp
    src/PrinterScreenDump.cpp
    src/PrinterSoundDevice.cpp
    src/RomFetch.cpp
    src/RomImport.cpp
    src/RewindBuffer.cpp
    src/SlirpNetworkBackend.cpp
    src/BuiltinNatBackend.cpp
    src/NatPacket.cpp
    src/NatDhcp.cpp
    src/NatDns.cpp
    src/NatUdp.cpp
    src/NatTcp.cpp
    src/NatHostSockets.cpp
    src/SpOverSlipLink.cpp
    src/SpSerialTransport.cpp
    src/SpTcpTransport.cpp
    src/SuperSerialTcpTransport.cpp
    src/adtpro/VsDriveProtocol.cpp
    src/adtpro/AdtMachineTransport.cpp
    src/adtpro/AdtBootstrap.cpp
    src/adtpro/AdtEngine.cpp
    src/adtpro/AdtNibble.cpp
    src/adtpro/AdtAdvice.cpp
    src/adtpro/AdtAutoStart.cpp
    src/adtpro/AdtAudioBootstrap.cpp
    src/adtpro/AdtAudioCodec.cpp
    src/adtpro/AdtAudioLink.cpp
    src/adtpro/AdtCassetteLine.cpp
    src/adtpro/AdtGuestUdpBackend.cpp
    src/adtpro/AdtUdpLink.cpp
    src/AudioCaptureDevice.cpp
    src/AudioLineOutput.cpp
    src/HostAddresses.cpp
    src/W5100HostSockets.cpp
    src/W5100NameResolver.cpp
    src/hgrpaint/HgrFont.cpp
)

pom2_enforce_source_layers(${CMAKE_CURRENT_SOURCE_DIR})

# The frontend composition root regrew from 5590 to 11511 lines with a rule
# against it written down and no mechanism behind it. The decomposition
# (2026-08-28) took MainWindow.cpp to ~1680 and split the rest across eleven
# siblings; this is what keeps any ONE of them from becoming the next
# monolith. Deliberately family-wide: the failure mode is not "MainWindow.cpp
# grows", it is "the panel that grows is whichever one is convenient".
pom2_enforce_mainwindow_line_limit(${CMAKE_CURRENT_SOURCE_DIR} 2000)

set(HEADERS
    src/HostPause.h
    src/ReadWholeFile.h
    src/Utf8Path.h
    src/MediaRescue.h
    src/UnsavedMediaNotice_ImGui.h
    src/Utf8Args.h
    src/HangupSignal.h
    src/SessionArchive.h
    src/ZlibStream.h
    src/SessionSnapshot.h
    src/SessionIIc.h
    src/SessionCardsCpu.h
    src/SessionFiles.h
    src/SessionMedia.h
    src/SessionDebugger.h
    src/QuickSlots.h
    src/InputRecording.h
    src/SessionIO.h
    src/SessionMediaBudget.h
    src/M6502.h
    src/Z80.h
    src/CardTraceSink.h
    src/AlsCpmCard.h
    src/SoftCardIICard.h
    src/SoftCard2Protocol.h
    src/ApplicardCard.h
    src/Ccs7710Card.h
    src/Mc6840Ptm.h
    src/Mc6850Acia.h
    src/PassportMidiCard.h
    src/MidiMessageAssembler.h
    src/MidiFileWriter.h
    src/MidiOutputCoordinator.h
    src/HostMidiPort.h
    src/AcmeReport.h
    src/Cc65DebugInfo.h
    src/EzColorCard.h
    src/TMS9918.h
    src/Dan2Card.h
    src/Tms9918BeamClock.h
    src/Tms9918Diagnostics.h
    src/SaturnCard.h
    src/VidexUltratermCard.h
    src/PremiumSoftCard.h
    src/Z80StateBlob.h
    src/SoftCardZ80.h
    src/ByteIO.h
    src/EventRing.h
    src/Memory.h
    src/Debugger.h
    src/InterruptLoad.h
    src/debugger/Debugger_ImGui.h
    src/debugger/DebuggerCommands.h
    src/debugger/DebuggerStopInput.h
    src/debugger/SymbolStops.h
    src/debugger/DebuggerMemoryRow.h
    src/debugger/DebuggerWatchFrame.h
    src/DebuggerWatchList.h
    src/DebugAddressMenu.h
    src/DisasmNavigation.h
    src/AyTracePanel.h
    src/AyTraceReplay.h
    src/diskinspector/DiskInspectorPane.h
    src/DiskSurfaceMap.h
    src/diskinspector/DiskInspector_ImGui.h
    src/DiskInspectorDevices.h
    src/diskinspector/DiskInspectorPaint.h
    src/diskinspector/DiskInspectorView.h
    src/BlockVolumeMap.h
    src/DiskSurface35.h
    src/HeadTrail.h
    src/DisasmListing.h
    src/DisasmOperand.h
    src/BeamPosition.h
    src/screeninspector/ScreenInspector_ImGui.h
    src/CycleMonitor.h
    src/MemoryHeatmap.h
    src/memoryheatmap/MemoryHeatmap_ImGui.h
    src/memoryheatmap/MemoryHeatmapView.h
    src/WindowCapture.h
    src/ScreenProbe.h
    src/AppleIoNames.h
    src/ThanksCredits.h
    src/ThanksPictures.h
    src/Pom2SfxHost.h
    src/AyKeysAudio.h
    src/SfxPreviewAudio.h
    src/Pom2AyKeysHost.h
    src/FetchedPagesFile.h
    src/SlowMotion.h
    src/MediaMount.h
    src/MemoryProfile.h
    src/MemoryProfile_IIcClass.h
    src/MachineSnapshot.h
    src/RewindBuffer.h
    src/AiControlServer.h
    src/AiControlServer_Listener.h
    src/ProgramLoad.h
    src/AiControlJson.h
    src/PrinterPortControl.h
    src/PrinterRender.h
    src/Apple2Display.h
    src/AppleWinNtsc.h
    src/AtaBlockDevice.h
    src/AudioDevice.h
    src/CassetteDevice.h
    src/cassettedeck/CassetteDeck_ImGui.h
    src/CffaCard.h
    src/Cffa3000Card.h
    src/CharRomCatalog.h
    src/RomFetch.h
    src/RomImport.h
    src/ProfileSwitch.h
    src/ExchangeMedia.h
    src/A2rFlux.h
    src/CassetteRecords.h
    src/NuFxArchive.h
    src/DiskCopy42.h
    src/CliDispatcher.h
    src/ClockCard.h
    src/Disassembler6502.h
    src/Disk35Image.h
    src/Disk35Controller_ImGui.h
    src/DiskController_ImGui.h
    src/DiskIIBootRom.h
    src/DiskIIBootRom13.h
    src/DiskIICard.h
    src/DiskImage.h
    src/SectorFields.h
    src/SmartPortHub.h
    src/Sony35Drive.h
    src/EchoPlusCard.h
    src/EchoPlusSpeechFilter.h
    src/EchoPlusTMS5220Card.h
    src/EmulationController.h
    src/StateMutex.h
    src/BlockWriteBackExecutor.h
    src/MediaAutosave.h
    src/MediaFileLock.h
    src/HostToolFiles.h
    src/ServedMediaFiles.h
    src/FloppySoundDevice.h
    src/VirtualIISoundCatalog.h
    src/VirtualIISoundLoader.h
    src/FloppySoundSink.h
    src/HdvController_ImGui.h
    src/JoystickInput.h
    src/joystickpanel/JoystickPanel_ImGui.h
    src/IconsFontAwesome6.h
    src/LeChatMauveCard.h
    src/IIcExternalSmartPort.h
    src/LironCard.h
    src/SmartPortBusDevice.h
    src/SmartPortBusPort.h
    src/LeChatMauve_ImGui.h
    src/M68705P3.h
    src/MainWindow.h
    src/MC6821.h
    src/memoryviewer/MemoryViewer_ImGui.h
    src/memoryviewer/MemoryViewerPolicy.h
    src/Mockingboard.h
    src/MouseCard.h
    src/MouseCardAppleWin.h
    src/IIcMouse.h
    src/NtscPostProcessor.h
    src/Voxel3DRenderer.h
    src/Mat4.h
    src/commandpalette/CommandPalette_ImGui.h
    src/Pom2Theme.h
    src/UiFonts.h
    src/PinchZoom.h
    src/PinchZoom_ImGui.h
    src/PinchZoomHost.h
    src/SessionEndHost.h
    src/OpenGLShader.h
    src/MountableMediaCard.h
    src/SlotBusClock.h
    src/Ay3_8910.h
    src/GrapplerCard.h
    src/PascalPrinterRom.h
    src/GrapplerClassicCard.h
    src/CardVideoSource.h
    src/Hd6845Crtc.h
    src/VidexVideotermCard.h
    src/VidHDCard.h
    src/AppleParallelCard.h
    src/CentronicsPrinter.h
    src/PhasorCard.h
    src/PrinterCard.h
    src/ImageWriter.h
    src/ImageWriterPdf.h
    src/imagewriter/ImageWriter_ImGui.h
    src/Rewind_ImGui.h
    src/Ssi263.h
    src/Ssi263Formant.h
    src/Ssi263Native.h
    src/Ssi263PhonemeData.h
    src/Via6522.h
    src/Block512Backing.h
    src/ProDOSHardDiskCard.h
    src/ProDOSVolume.h
    src/Logger.h
    src/HostIoEpoch.h
    src/MachineRestartEpoch.h
    src/HostClock.h
    src/HostPacing.h
    src/MachineTimeDevice.h
    src/PrinterMechanism.h
    src/InputEvent.h
    src/Settings.h
    src/ConfigProfileStore.h
    src/SessionSettings.h
    src/SettingRebuild.h
    src/SettingsList.h
    src/PersistentFs.h
    src/CpuClock.h
    src/RomErrata.h
    src/ResourcePaths.h
    src/FloppyEmuDevice.h
    src/FloppyEmu_ImGui.h
    src/SlotBus.h
    src/SlotCardCatalog.h
    src/SlotPeripheral.h
    src/NetworkBackend.h
    src/SlirpNetworkBackend.h
    src/Cs8900aDevice.h
    src/FourPlayCard.h
    src/SnesMaxCard.h
    src/TranswarpCard.h
    src/SlinkyCard.h
    src/ZipChip.h
    src/FastChip.h
    src/CpuSocketAccelerator.h
    src/SamCard.h
    src/AlfMusicCard.h
    src/MountainMusicSystem.h
    src/MusicSystemAudio.h
    src/Sn76489.h
    src/Sn76489Synth.h
    src/StockTimeline.h
    src/Mea8000.h
    src/PorteParoleCard.h
    src/Dac8Audio.h
    src/Scc8530Device.h
    src/WorkstationCard.h
    src/UthernetCard.h
    src/W5100Device.h
    src/UthernetIICard.h
    src/Uthernet_ImGui.h
    src/SmartPort35Unit.h
    src/SmartPortCard.h
    src/SmartPortHdvUnit.h
    src/SmartPortUnit.h
    src/SnapshotIO.h
    src/SpeakerDevice.h
    src/StatusLed.h
    src/SuperSerialCard.h
    src/SuperSerialKeyboard.h
    src/ThreadGuard.h
    src/ThreadPriority.h
    src/MacBinary.h
)

# Strict warnings on POM2 first-party sources only. Vendored Dear ImGui
# keeps its upstream baseline so this CMakeLists doesn't churn every time
# we resync `imgui/`. Applied per source-file rather than per target so
# the same flags propagate naturally to pom2_headless (which compiles a
# subset of ${SOURCES}) without listing them twice.
#
# POM2_WERROR promotes them to errors. OFF by default so a contributor on a
# compiler version we have not seen is not blocked by a warning we cannot
# reproduce; ON for one CI leg, which is what makes "zero warnings" a state
# the repo can be held to rather than a number in a TODO. The count went 14 →
# 0 on 2026-08-28, and one of the fourteen was a value-returning lambda that
# fell off its end (UB, working only by NRVO) in the Super Serial panel — the
# case for the flag, in one line.
option(POM2_WERROR "Treat warnings in first-party sources as errors" OFF)

# ─── Coverage instrumentation ────────────────────────────────────────────
# Clang source-based coverage (not gcov): it counts REGIONS rather than
# lines, so a half-taken `a && b` and an untaken `else` show up instead of
# reading as covered. Applied to the whole build rather than to first-party
# sources alone — the counters have to exist in every TU that links, and
# vendored code is filtered out at report time by tools/coverage.sh instead.
#
# Why this exists: the 2026-08-28 plan asserted that three subsystems had no
# tests. All three did. Guessing at whole files is what a coverage number
# replaces, and it names LINES.
option(POM2_COVERAGE "Build with clang source-based coverage instrumentation" OFF)
if(POM2_COVERAGE)
    if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        message(FATAL_ERROR
            "POM2_COVERAGE needs clang (source-based coverage); this is "
            "${CMAKE_CXX_COMPILER_ID}. Use a clang toolchain or drop the option.")
    endif()
    # -g0 is not an optimisation, it is a size limit. The coverage tree is a
    # Debug build (asserts must stay live — the tests use them) of ~215
    # statically-linked binaries, and llvm-cov reads the coverage MAPPING, not
    # DWARF. Carrying debug info as well took the tree to 3.9 GB on macOS and
    # to more than a GitHub runner has on Linux, where the DWARF is embedded
    # rather than split into a .dSYM. Dropping it costs nothing this build
    # uses.
    add_compile_options(-fprofile-instr-generate -fcoverage-mapping -g0)
    add_link_options(-fprofile-instr-generate)
endif()

if(MSVC)
    set(POM2_WARN_FLAGS "/W4")
    if(POM2_WERROR)
        string(APPEND POM2_WARN_FLAGS " /WX")
    endif()
else()
    set(POM2_WARN_FLAGS "-Wall -Wextra -Wshadow")
    if(POM2_WERROR)
        string(APPEND POM2_WARN_FLAGS " -Werror")
        # GCC 15 (ubuntu-26.04's, 2026-11) reports the flow-sensitive
        # object-size diagnostics on libstdc++'s inlined std::vector code
        # where ours has no defect, one per CI run: -Warray-bounds on an
        # insert of a 7-byte literal's range (tnfs_client_hostile),
        # -Wstringop-overflow on a push_back after an initializer list
        # (Woz35Fixture.h), -Wfree-nonheap-object on reserve + push_back +
        # insert (SpOverSlipLink::control). That family stays WARNINGS —
        # still printed, so a real one is seen — but no longer stops a
        # -Werror build. -Wuse-after-free and -Wmaybe-uninitialized stay
        # fatal. GCC < 15 and clang are untouched.
        if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU"
           AND CMAKE_CXX_COMPILER_VERSION VERSION_GREATER_EQUAL 15)
            string(APPEND POM2_WARN_FLAGS
                " -Wno-error=array-bounds -Wno-error=stringop-overflow"
                " -Wno-error=stringop-overread -Wno-error=free-nonheap-object")
        endif()
    endif()
endif()
# ─── Host MIDI output (the Passport MIDI card's sound) ─────────────────────
# One backend per platform (HostMidiPort.h). Linux uses the ALSA sequencer
# when the build finds ALSA, and otherwise has no port — the .mid recording
# works everywhere. The machine side (card, chips, recorder) is in the
# lists above; only the host side is app-only.
set(POM2_HOST_MIDI_BACKEND src/HostMidiPort_null.cpp)
set(POM2_HOST_MIDI_ALSA OFF)
if(APPLE)
    set(POM2_HOST_MIDI_BACKEND src/HostMidiPort_mac.cpp)
elseif(WIN32)
    set(POM2_HOST_MIDI_BACKEND src/HostMidiPort_win.cpp)
elseif(UNIX AND NOT EMSCRIPTEN)
    find_package(ALSA QUIET)
    if(ALSA_FOUND)
        set(POM2_HOST_MIDI_BACKEND src/HostMidiPort_alsa.cpp)
        set(POM2_HOST_MIDI_ALSA ON)
    endif()
endif()
list(APPEND SOURCES src/MidiOutputCoordinator.cpp ${POM2_HOST_MIDI_BACKEND})

foreach(_pom2_src ${SOURCES})
    set_source_files_properties(${_pom2_src} PROPERTIES
        COMPILE_FLAGS "${POM2_WARN_FLAGS}")
endforeach()

# ─── Optional: libslirp (Ethernet user-mode NAT) ─────────────────────────
# Powers the Uthernet I (CS8900A), whose guest-side software carries its
# own TCP/IP stack and therefore needs whole Ethernet frames bridged to
# the host. libslirp does that in user space — no root, no TAP device, no
# host configuration — which is why it is preferred over libpcap here.
#
# STRICTLY OPTIONAL. Without it:
#   * Uthernet II still works completely for TCP and UDP (its W5100 is a
#     hardware stack that POM2 maps onto ordinary host sockets), which
#     covers every period IRC / telnet / FTP client. Only its MACRAW and
#     IPRAW modes go dark.
#   * Uthernet I still plugs, resets and probes correctly, but sees no
#     traffic.
# Install with: apt install libslirp-dev / brew install libslirp.
# Force off with -DPOM2_ENABLE_SLIRP=OFF.
# ─── OpenGL ES tier (Raspberry Pi & co) ────────────────────────────────────
# POM2_GLES=ON swaps the desktop GL 3.2 core context for an OpenGL ES 3.0 one
# (GLSL ES 300). That is the tier Raspberry Pi 4/5 actually expose: Mesa's V3D
# caps *desktop* GL at 3.1, so POM2's GL 3.2 core request simply fails there and
# the emulator never opens a window. It also covers most ARM SoCs and older
# iGPUs.
#
# No source fork: the GL subset POM2 uses (VAO/VBO, shaders, FBO, 2D textures)
# is common to both tiers, so the same TUs compile for both. Pom2Build.h's
# POM2_GL_ES macro picks the GLES headers, the `#version 300 es` shader
# prologue, and the direct-link entry points. WASM is GLES already — WebGL 2 IS
# GLES 3.0 — and turns POM2_GL_ES on by itself, without this option.
option(POM2_GLES "Target OpenGL ES 3.0 instead of desktop GL 3.2 (Raspberry Pi & co)" OFF)
if(POM2_GLES)
    if(EMSCRIPTEN)
        message(FATAL_ERROR
            "POM2_GLES is implied by the WASM build (WebGL 2 = GLES 3.0) — drop the flag.")
    endif()
    message(STATUS "POM2: GL tier = OpenGL ES 3.0 / GLSL ES 300")
endif()

option(POM2_ENABLE_SLIRP "Enable libslirp Ethernet backend when available" ON)
set(POM2_SLIRP_TARGET "")
# WIN32 is excluded deliberately, and it is NOT the same gap the host sockets
# were. vcpkg does carry a libslirp port, so the library itself is obtainable;
# what is missing is the POM2 side — SlirpNetworkBackend's poll loop is written
# against POSIX poll() over the fds libslirp hands back, and porting that to
# Winsock cannot be verified without a Windows libslirp build to test against.
# Enabling the detection here would only trade a documented absence for a wall
# of missing-header errors. Uthernet II is unaffected: its W5100 is a hardware
# TCP/IP stack running on ordinary host sockets, which Windows now has.
if(POM2_ENABLE_SLIRP AND NOT EMSCRIPTEN AND NOT WIN32)
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(SLIRP QUIET IMPORTED_TARGET slirp)
        if(SLIRP_FOUND)
            set(POM2_SLIRP_TARGET PkgConfig::SLIRP)
            message(STATUS "POM2: libslirp ${SLIRP_VERSION} found — "
                           "Uthernet I Ethernet enabled")
        endif()
    endif()
endif()
if(NOT POM2_SLIRP_TARGET)
    message(STATUS "POM2: libslirp not found — Uthernet I will have no host "
                   "transport (Uthernet II TCP/UDP is unaffected)")
endif()

if(NOT POM2_LIBRETRO_ONLY)
# The Windows resource script embeds the application icon AND the VERSIONINFO
# block into POM2.exe. It is generated from packaging/windows/POM2.rc.in so the
# version numbers come from `project(... VERSION ...)` above — the same single
# source of truth as Version.h — instead of being a second place to bump.
# Listed as a target source so CMake drives rc.exe (MSVC) or windres (MinGW)
# automatically; on every other platform the list is empty.
# CMake leaves an unspecified version component as the EMPTY STRING, so a
# two-component `project(... VERSION 1.1 ...)` — legal, and what v0.7 and v0.8
# were tagged as — expands POM2.rc.in's
# `FILEVERSION @MAJOR@,@MINOR@,@PATCH@,0` to `FILEVERSION 1,1,,0`, which
# rc.exe and windres both reject. Nothing upstream objects: the release
# workflow compares the tag to PROJECT_VERSION as a string,
# check_version_strings.sh reads `[0-9.]*`, and the publish job has an
# explicit two-component branch — so the whole release path is written on the
# assumption that `1.1` is legal, and only the Windows leg would die, after
# every other package had been built. Verified with `cmake -P` (2026-11-01).
foreach(_pom2_vc MAJOR MINOR PATCH)
    if(NOT DEFINED PROJECT_VERSION_${_pom2_vc} OR PROJECT_VERSION_${_pom2_vc} STREQUAL "")
        set(PROJECT_VERSION_${_pom2_vc} 0)
    endif()
endforeach()
unset(_pom2_vc)

set(POM2_PLATFORM_SOURCES "")
if(WIN32)
    set(POM2_WINDOWS_RES_DIR "${CMAKE_CURRENT_SOURCE_DIR}/packaging/windows")
    configure_file(
        ${POM2_WINDOWS_RES_DIR}/POM2.rc.in
        ${POM2_GENERATED_DIR}/POM2.rc
        @ONLY)
    list(APPEND POM2_PLATFORM_SOURCES ${POM2_GENERATED_DIR}/POM2.rc)
endif()

add_executable(${PROJECT_NAME}
    ${SOURCES} ${HEADERS} ${IMGUI_SOURCES} ${POM2_PLATFORM_SOURCES})
# Plain signature, as every other link of this target.
target_link_libraries(${PROJECT_NAME} pom2_lzma)
set_target_properties(${PROJECT_NAME} PROPERTIES OUTPUT_NAME "POM2")

if(POM2_SLIRP_TARGET)
    target_link_libraries(${PROJECT_NAME} ${POM2_SLIRP_TARGET})
    target_compile_definitions(${PROJECT_NAME} PRIVATE POM2_HAVE_SLIRP)
endif()

# Convenience alias: the CMake target is ${PROJECT_NAME} (pom2_imgui) but the
# output binary is POM2, so `cmake --build . --target POM2` is otherwise a
# silent no-op (make: "Nothing to be done for 'POM2'"). This phony target maps
# the intuitive name back to the real one. Use either; `cmake --build .` (no
# --target) still builds everything.
add_custom_target(POM2 DEPENDS ${PROJECT_NAME})

target_include_directories(${PROJECT_NAME} PRIVATE
    ${IMGUI_DIR}
    ${IMGUI_DIR}/backends
    ${POM2_SRC_DIR}
    ${POM2_SRC_DIR}/hgrpaint   # portable HGR Paint editor (shared with POM1)
    ${POM2_SRC_DIR}/hgrsprite  # portable HGR sprite editor (same host seam)
    ${POM2_GENERATED_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/include   # the SDK's <pom2/core.hpp>
)

# ─── Platform deps ───────────────────────────────────────────────────────
if(EMSCRIPTEN)
    # Browser build: Emscripten ships GLFW3 + WebGL2 ports built-in. The
    # host-socket bridges (telnet, AI control HTTP) are compiled out via
    # the POM2_HAS_SOCKETS gate (Pom2Build.h — 0 under Emscripten) in
    # SuperSerialCard.cpp / AiControlServer.cpp — symbols stay declared
    # so callers still link.
    #
    # Single-threaded build by design — runs on any static host
    # (GitHub Pages, Cloudflare Pages, plain S3, etc.) without the
    # COOP/COEP headers that pthreads / SharedArrayBuffer would
    # require. The CPU worker thread is replaced by
    # `EmulationController::tickFrame()` called from the main render
    # loop (see main.cpp). Trade-off: no parallel audio thread: without
    # -sAUDIO_WORKLET miniaudio plays through a ScriptProcessorNode whose
    # callback runs on the main thread between frames, hence the browser's
    # 2048/4096-frame period (AudioDevice.cpp, AudioBufferPolicy.h).
    #
    # FORCE_FILESYSTEM + preload-file: ROMs are baked into POM2.data
    # at build time. Settings persistence routes through IDBFS
    # (mounted at /persistent in the shell preRun hook).
    set(_pom2_lazy_js "Module.pom2LazyDisks = [")
    foreach(_dst IN LISTS POM2_BUNDLE_LAZY)
        string(APPEND _pom2_lazy_js "\"${_dst}\",")
    endforeach()
    string(APPEND _pom2_lazy_js "];\n")
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/bundled_disks.js"
                  CONTENT "${_pom2_lazy_js}")
    set(POM2_WASM_LINK
        "-sUSE_GLFW=3"
        "-sUSE_WEBGL2=1"
        "-sFULL_ES3=1"
        "-sMIN_WEBGL_VERSION=2"
        "-sMAX_WEBGL_VERSION=2"
        "-sALLOW_MEMORY_GROWTH=1"
        "-sINITIAL_MEMORY=134217728"      # 128 MiB
        "-sSTACK_SIZE=1048576"            # 1 MiB stack
        "-sEXIT_RUNTIME=0"
        "-sFORCE_FILESYSTEM=1"
        "-lidbfs.js"
        "-sEXPORTED_RUNTIME_METHODS=['FS','IDBFS','ccall','cwrap']"
        "SHELL:--pre-js ${CMAKE_CURRENT_BINARY_DIR}/bundled_disks.js"
        "SHELL:--pre-js ${CMAKE_CURRENT_SOURCE_DIR}/wasm/setup_link.js"
        "SHELL:--pre-js ${CMAKE_CURRENT_SOURCE_DIR}/wasm/browser_files.js"
        "SHELL:--pre-js ${CMAKE_CURRENT_SOURCE_DIR}/wasm/pinch_zoom.js"
        "--shell-file" "${CMAKE_CURRENT_SOURCE_DIR}/wasm/shell.html"
    )
    # Preload the package payload into POM2.data. Each clause maps an on-disk
    # source to the virtual path the binary's std::ifstream / ResourcePaths
    # probes resolve against (`./roms/...`, `./fonts/...` — exactly what the
    # CWD-based search finds on native), so the browser build reads its assets
    # through the same code path as every desktop package.
    #
    # The LIST comes from packaging/bundle.manifest, parsed once at the top of
    # this file — the same list the install() rules use. `wasm` entries are the
    # browser-only extras: the //c + //e ROMs (next paragraph) and the legacy
    # floppyemu/ media folder, which desktop packages skip. `wasm/shell.html`
    # boots bundled_disks/DIX-fix.po on iic-pal, a `file` entry. `deny` entries (disks_5.4, hdv, …) are hundreds of MB and
    # would blow past GitHub Pages' per-file limits and choke browser preload.
    #
    # The browser bundle is the one payload that carries Apple ROMs — the //c
    # and //e base, as `wasm` entries — because it cannot download them
    # (archive.org sends no CORS header). The repository holds none: run
    # tools/fetch_test_media.py before building WASM (CI does).
    #
    # --preload-file: pass src+dst as ONE token via SHELL: so CMake doesn't try
    # to interpret the bare `@` as a response-file marker.
    set(POM2_WASM_PRELOAD "")
    foreach(_pom2_dir ${POM2_BUNDLE_DIRS} ${POM2_BUNDLE_WASM})
        list(APPEND POM2_WASM_PRELOAD "${_pom2_dir}|${_pom2_dir}")
    endforeach()
    list(APPEND POM2_WASM_PRELOAD ${POM2_BUNDLE_FILES})
    # Opt-in extra: the small 3.5" library. disks_3.5 is `deny`-listed, and the
    # manifest means that literally — so turning this ON produces a LOCAL DEV
    # bundle that `stage_data.sh --verify` would reject, never something to
    # publish. Say so at configure time rather than silently overriding the
    # one file that is supposed to decide the payload.
    option(POM2_WASM_BUNDLE_DISKS
        "Include disks_3.5 in the WASM bundle (local dev only — it is deny-listed)" OFF)
    if(POM2_WASM_BUNDLE_DISKS)
        if("disks_3.5" IN_LIST POM2_BUNDLE_DENY)
            message(WARNING
                "POM2_WASM_BUNDLE_DISKS=ON preloads disks_3.5, which "
                "packaging/bundle.manifest DENIES. The resulting bundle is a "
                "local development build: do not publish it, and expect "
                "stage_data.sh --verify to reject any package made from it.")
        endif()
        list(APPEND POM2_WASM_PRELOAD "disks_3.5|disks_3.5")
    endif()
    foreach(_pom2_pair ${POM2_WASM_PRELOAD})
        string(REPLACE "|" ";" _pom2_parts "${_pom2_pair}")
        list(GET _pom2_parts 0 _pom2_src)
        list(GET _pom2_parts 1 _pom2_dst)
        if(_pom2_dst IN_LIST POM2_BUNDLE_LAZY)
            continue()
        endif()
        if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${_pom2_src}")
            list(APPEND POM2_WASM_LINK
                "SHELL:--preload-file ${CMAKE_CURRENT_SOURCE_DIR}/${_pom2_src}@/${_pom2_dst}")
        else()
            # Dropped from the bundle — say so (PKG-3, bug hunt 2026-11-01
            # round 3: the //c + //e ROMs could ship silently absent). The
            # release job fails earlier on it: stage_data.sh --verify-wasm-sources.
            message(WARNING "WASM preload: ${_pom2_src} is missing and will not "
                            "be in the browser bundle (run tools/fetch_test_media.py)")
        endif()
    endforeach()
    # emcc's --exclude-file applies to every --preload-file above. Same reason
    # as the install() PATTERN EXCLUDE: a preloaded folder is the working tree,
    # and an uncommitted archive in roms/ would otherwise be downloaded by every
    # visitor to the browser demo. The patterns are POM2_WASM_EXCLUDES, built
    # next to the manifest parse (and exercised by `bundle_manifest_install`).
    foreach(_pom2_pat ${POM2_WASM_EXCLUDES})
        if(POM2_WASM_BUNDLE_DISKS AND _pom2_pat STREQUAL "*/disks_3.5/*")
            continue()
        endif()
        list(APPEND POM2_WASM_LINK "SHELL:--exclude-file ${_pom2_pat}")
    endforeach()
    target_link_options(${PROJECT_NAME} PRIVATE ${POM2_WASM_LINK})
    # A file preview reports a malformed file by an exception it catches
    # itself. Built without exception support, as the rest is, each throw was
    # an abort(): the tab died with the machine and its unsaved writes.
    set_source_files_properties(
        src/diskcommander/AuthoredGraphics.cpp src/diskcommander/GuestGraphics.cpp
        src/diskcommander/WordProcessorPreview.cpp src/diskcommander/VisiCalcPreview.cpp
        PROPERTIES COMPILE_OPTIONS -fexceptions)
    target_link_options(${PROJECT_NAME} PRIVATE -fexceptions)
    set_property(TARGET ${PROJECT_NAME} APPEND PROPERTY LINK_DEPENDS
        "${CMAKE_CURRENT_BINARY_DIR}/bundled_disks.js"
        "${CMAKE_CURRENT_SOURCE_DIR}/wasm/setup_link.js"
        "${CMAKE_CURRENT_SOURCE_DIR}/wasm/browser_files.js"
        "${CMAKE_CURRENT_SOURCE_DIR}/wasm/pinch_zoom.js"
        "${CMAKE_CURRENT_SOURCE_DIR}/wasm/shell.html")
    # Match shell.html's <canvas id="canvas"> ID convention.
    set_target_properties(${PROJECT_NAME} PROPERTIES
        OUTPUT_NAME "POM2"
        SUFFIX      ".html"
    )
else()
    # On the GLES tier we link libGLESv2 + libEGL instead of libGL.
    # find_package(OpenGL) would drag in the desktop driver stack, which on a
    # Raspberry Pi is the software rasteriser fallback — a silent ~2 fps
    # regression rather than an honest link error.
    if(NOT POM2_GLES)
        find_package(OpenGL REQUIRED)
    endif()

    find_package(glfw3 3.3 QUIET CONFIG)
    if(glfw3_FOUND)
        set(GLFW_TARGET glfw)
    else()
        find_package(PkgConfig REQUIRED)
        pkg_check_modules(GLFW3 REQUIRED IMPORTED_TARGET glfw3)
        set(GLFW_TARGET PkgConfig::GLFW3)
    endif()

    target_link_libraries(${PROJECT_NAME} ${GLFW_TARGET})

    if(POM2_GLES)
        # libGLESv2 declares AND exports every GL 2.0+ entry point, so the GLES
        # TUs call them directly and skip the glfwGetProcAddress dance that the
        # desktop Linux/Windows path needs (see POM2_GL_ES in OpenGLShader.cpp /
        # CrtEffectStack.cpp / NtscPostProcessor.cpp).
        #
        # EGL is located but NOT meaningfully linked: main.cpp asks GLFW for
        # GLFW_EGL_CONTEXT_API (GLX can only hand out a GLES context when the X
        # server advertises GLX_EXT_create_context_es2_profile, which V3D —
        # the Raspberry Pi's driver — does not), and GLFW **dlopens** libEGL
        # itself at that point. POM2 calls no EGL symbol directly, so the
        # linker drops the reference under --as-needed and libEGL never becomes
        # a DT_NEEDED of the binary. Verified: `readelf -d` shows libGLESv2
        # only.
        #
        # find_library is therefore a PRESENCE CHECK, and a valuable one: a
        # system missing libEGL would otherwise configure and build perfectly,
        # then fail at runtime with an opaque "context creation failed" the
        # first time a user launches it. Failing here names the missing package
        # instead.
        find_library(POM2_GLESV2_LIB NAMES GLESv2)
        find_library(POM2_EGL_LIB    NAMES EGL)
        if(NOT POM2_GLESV2_LIB OR NOT POM2_EGL_LIB)
            message(FATAL_ERROR
                "POM2_GLES=ON but libGLESv2 / libEGL were not found. "
                "On Debian / Raspberry Pi OS: "
                "apt install libgles2-mesa-dev libegl1-mesa-dev")
        endif()
        target_link_libraries(${PROJECT_NAME} ${POM2_GLESV2_LIB} ${POM2_EGL_LIB})
        # POM2_BUILD_GLES flips Pom2Build.h's POM2_GL_ES; IMGUI_IMPL_OPENGL_ES3
        # switches Dear ImGui's GL3 backend to the same profile (the WASM build
        # already sets it for the same reason).
        target_compile_definitions(${PROJECT_NAME} PRIVATE
            POM2_BUILD_GLES=1
            IMGUI_IMPL_OPENGL_ES3)
    else()
        target_link_libraries(${PROJECT_NAME} ${OPENGL_LIBRARIES})
    endif()

    # Miniaudio + stb_vorbis (vendored single-header decoders) need libdl /
    # libpthread / libm on Linux; CoreAudio + AudioToolbox + AudioUnit on
    # macOS; nothing extra on Windows beyond winmm.
    if(UNIX AND NOT APPLE)
        find_package(Threads REQUIRED)
        target_link_libraries(${PROJECT_NAME} ${CMAKE_DL_LIBS} Threads::Threads m)
    endif()
    if(APPLE)
        target_link_libraries(${PROJECT_NAME}
            "-framework CoreAudio"
            "-framework AudioToolbox" "-framework CoreFoundation"
            "-framework AudioUnit"
            "-framework CoreMIDI"   # HostMidiPort_mac.cpp
        )
    endif()
    if(POM2_HOST_MIDI_ALSA)
        target_link_libraries(${PROJECT_NAME} ALSA::ALSA)
    endif()
    if(WIN32)
        # ws2_32: the whole Winsock2 API. Since 2026-08-01 Windows is a full
        # host-socket target (POM2_HAS_SOCKETS is 1 there) — the Uthernet II's
        # TCP/UDP sockets, the SSC telnet bridge and the AI control server all
        # go through it, on top of the htons/ntohs framing helpers that were
        # the only reason to link it before. See src/SocketCompat.h.
        target_link_libraries(${PROJECT_NAME} winmm ws2_32 comdlg32 shell32 ole32)
    endif()

    if(APPLE)
        target_link_libraries(${PROJECT_NAME}
            "-framework Cocoa"
            "-framework IOKit"
            "-framework CoreVideo"
        )
        target_compile_definitions(${PROJECT_NAME} PRIVATE GL_SILENCE_DEPRECATION)
    endif()

    if(WIN32)
        target_link_libraries(${PROJECT_NAME} opengl32)
    endif()
endif()
endif() # Desktop and browser frontends

# ─── pom2_core_test ───────────────────────────────────────────────────────
# Assertion-enabled twin of the emulator core, ported from
# refactor/core-boundaries-and-coordinators. Tests link this one archive
# instead of each re-listing a private bundle of core sources; static-archive
# semantics keep unused device objects out of every executable.
#
# It is the core MINUS the renderer: no MainWindow, no *_ImGui, no GL, no
# hgrpaint/hgrsprite. That is the same boundary the branch drew with CMake
# object layers; expressed here against v0.8.5's flat source list so the
# released decomposition is left alone.
#
# JoystickInput.cpp (GLFW) and DebugCoordinator.cpp (Dear ImGui) are the two
# core-list files that do reach the renderer, so they stay out of the archive.
#
# -UNDEBUG is applied by tests/CMakeLists.txt at directory scope, so this
# archive is compiled with asserts live — see the note at the top of that file.
if(NOT EMSCRIPTEN OR POM2_LIBRETRO_ONLY)
# The core sources, shared by the installable SDK archive and the
# assertion-enabled test twin. One list so the two cannot drift.
set(POM2_CORE_SOURCES
    src/SessionArchive.cpp
    src/ZlibStream.cpp
    src/SessionSnapshot.cpp
    src/SessionIIc.cpp
    src/SessionFiles.cpp
    src/SessionMedia.cpp
    src/SessionDebugger.cpp
    src/QuickSlots.cpp
    src/InputRecording.cpp
    src/SessionMachine.cpp
    src/SessionCards.cpp
    src/SessionCardsCpu.cpp
    src/SessionCardsNet.cpp
    src/SessionLoadQueue.cpp
    src/BrowserSessionStore.cpp
    src/DiskImage_Session.cpp
    src/DiskImage_SessionWritable.cpp
    src/DiskIICard_Session.cpp
    src/M6502.cpp
    src/M6502_Undoc.cpp
    src/Z80.cpp
    src/AlsCpmCard.cpp
    src/SoftCardIICard.cpp
    src/SoftCard2Protocol.cpp
    src/ApplicardCard.cpp
    src/Ccs7710Card.cpp
    src/Mc6840Ptm.cpp
    src/Mc6850Acia.cpp
    src/PassportMidiCard.cpp
    src/MidiMessageAssembler.cpp
    src/MidiFileWriter.cpp
    src/AyMusicExport.cpp
    src/InstructionTrace.cpp
    src/ProfileExport.cpp
    src/WavRecorder.cpp
    src/EzColorCard.cpp
    src/TMS9918.cpp
    src/Dan2Card.cpp
    src/SaturnCard.cpp
    src/VidexUltratermCard.cpp
    src/PremiumSoftCard.cpp
    src/SoftCardZ80.cpp
    src/Memory.cpp
    src/MemoryGamePort.cpp
    src/MemoryCpuView.cpp
    src/MemorySnapshotEnvironment.cpp
    src/MemorySnapshotValidation.cpp
    src/MemorySnapshot.cpp
    src/MemoryWatch.cpp
    src/MemoryLanguageCard.cpp
    src/MemoryPaste.cpp
    src/MemoryVideoLog.cpp
    src/MemoryBeamView.cpp
    src/Keyboard.cpp
    src/MemoryProfile_IIcClass.cpp
    src/MachineSnapshot.cpp
    src/RewindBuffer.cpp
    src/AiControlServer.cpp
    src/AiControlServer_Printer.cpp
    src/AiControlServer_Program.cpp
    src/AiControlServer_Mouse.cpp
    src/ProgramLoad.cpp
    src/AppleSingle.cpp
    src/PrinterPortControl.cpp
    src/PrinterRender.cpp
    src/W5100HostSockets.cpp
    src/W5100NameResolver.cpp
    src/Pom2Core.cpp
    src/CassetteRecords.cpp
    src/Pom2Core_Snapshot.cpp
    src/Pom2Core_Machine.cpp
    src/Pom2Core_Display.cpp
    src/Apple2Display.cpp
    src/TextScreenCapture.cpp
    src/Apple2Display_ChatMauve.cpp
    src/Apple2Display_Beam.cpp
    src/Apple2Display_LoRes7M.cpp
    src/Apple2Display_Burst.cpp
    src/Apple2Display_OeDemod.cpp
    src/ColourBurst.cpp
    src/PalColourEncoder.cpp
    src/BurstMonitor.cpp
    src/AppleWinNtsc.cpp
    src/AtaBlockDevice.cpp
    src/AudioDevice.cpp
    src/CassetteDevice.cpp
    src/CassetteDevice_Session.cpp
    src/CffaCard.cpp
    src/CffaCard_Session.cpp
    src/CliDispatcher.cpp
    src/CliRunner.cpp
    src/ClockCard.cpp
    src/Disassembler6502.cpp
    src/Disk35Image.cpp
    src/Disk35Image_Bitstream.cpp
    src/Disk35Image_Session.cpp
    src/DiskIICard.cpp
    src/DiskIICard_Cycles.cpp
    src/DiskIICard_Sequencer.cpp
    src/DiskIICard_Trace.cpp
    src/Debugger.cpp
    src/OsCallTrace.cpp
    src/OsCallTrace_Guest.cpp
    src/MediaMount.cpp
    src/MediaBoot.cpp
    src/DiskImage.cpp
    src/DiskImageWozFlux.cpp
    src/DiskImage_WriteBack.cpp
    src/DiskImage_Catalog.cpp
    src/EchoPlusCard.cpp
    src/EchoPlusTMS5220Card.cpp
    src/EchoPlusTMS5220Snapshot.cpp
    src/Tms5220.cpp
    src/EmulationController.cpp
    src/EmulationController_Socket.cpp
    src/ZipChip.cpp
    src/FastChip.cpp
    src/EmulationController_Storage.cpp
    src/EmulationController_Clock.cpp
    src/EmulationController_TimeTravel.cpp
    src/EmulationController_Input.cpp
    src/EmulationController_Reset.cpp
    src/BlockWriteBackExecutor.cpp
    src/IIcExternalSmartPort.cpp
    src/FloppySoundDevice.cpp
    src/IWMDevice.cpp
    src/SmartPortHub.cpp
    src/Sony35Gcr.cpp
    src/Sony35Drive.cpp
    src/Sony35Drive_Session.cpp
    src/CharRomCatalog.cpp
    src/CharRomDump.cpp
    src/LeChatMauveCard.cpp
    src/LironCard.cpp
    src/UniDiskProcessor.cpp
    src/ProFileCard.cpp
    src/SuperDriveGcrCard.cpp
    src/scsi/AppleScsiCard.cpp
    src/scsi/Ncr5380.cpp
    src/scsi/ScsiBus.cpp
    src/SmartPortBusDevice.cpp
    src/M68705P3.cpp
    src/AudioCoordinator.cpp
    src/DevicePanelCoordinator.cpp
    src/MouseCoordinator.cpp
    src/NetworkCoordinator.cpp
    src/PrinterCoordinator.cpp
    src/PrinterMechanism.cpp
    src/SlotCardFactory.cpp
    src/SlotConfigurationCoordinator.cpp
    src/SlotConfigurationCoordinator_Build.cpp
    src/SlotProvisioningCoordinator.cpp
    src/SlotRebuildCoordinator.cpp
    src/DriveActivity.cpp
    src/StorageCoordinator.cpp
    src/StorageCoordinator_Diversions.cpp
    src/StorageCoordinator_Notch.cpp
    src/StorageCoordinator_HdvBays.cpp
    src/StorageCoordinator_Internal.cpp
    src/StorageCoordinator_Chains.cpp
    src/StorageCoordinator_Persist.cpp
    src/StorageCoordinator_Restore.cpp
    src/StorageCoordinator_Routed.cpp
    src/StorageCoordinator_SmartPortPanel.cpp
    src/ProfileSwitch.cpp
    src/SlotRestart.cpp
    src/MC6821.cpp
    src/Mockingboard.cpp
    src/MouseCard.cpp
    src/MouseCardAppleWin.cpp
    src/IIcMouse.cpp
    src/NoSlotClock.cpp
    src/GrapplerCard.cpp
    src/GrapplerClassicCard.cpp
    src/Hd6845Crtc.cpp
    src/VidexVideotermCard.cpp
    src/VidHDCard.cpp
    src/AppleParallelCard.cpp
    src/CentronicsPrinter.cpp
    src/PhasorCard.cpp
    src/PrinterCard.cpp
    # ImageWriter draws its text faces from the BBFont table; without it a
    # program linking only the core library could not render a page.
    src/hgrpaint/HgrFont.cpp
    src/ImageWriter.cpp
    src/ImageWriter_CustomChars.cpp
    src/ImageWriter_EscP.cpp
    src/ImageWriter_Paper.cpp
    src/ImageWriter_LineBuffer.cpp
    src/ImageWriter_Panel.cpp
    src/ImageWriter_CItoh.cpp
    src/ImageWriter_Diablo.cpp
    src/ImageWriterPdf.cpp
    src/Ssi263.cpp
    src/Ssi263Formant.cpp
    src/Ssi263Native.cpp
    src/Ssi263PhonemeData.cpp
    src/Block512Backing.cpp
    src/Block512Backing_WriteBack.cpp
    src/Block512Backing_Session.cpp
    src/ProDOSHardDiskCard.cpp
    src/ProDOSVolume.cpp
    src/HostFileTag.cpp
    src/ProDOSHostNameMap.cpp
    src/ResourcePaths.cpp
    src/FloppyEmuDevice.cpp
    src/Settings.cpp
    src/SessionSettings.cpp
    src/SlotBus.cpp
    src/FourPlayCard.cpp
    src/SnesMaxCard.cpp
    src/TranswarpCard.cpp
    src/SlinkyCard.cpp
    src/SamCard.cpp
    src/AlfMusicCard.cpp
    src/MountainMusicSystem.cpp
    src/MusicSystemAudio.cpp
    src/Mea8000.cpp
    src/PorteParoleCard.cpp
    src/Dac8Audio.cpp
    src/Scc8530Device.cpp
    src/WorkstationCard.cpp
    src/Cs8900aDevice.cpp
    src/UthernetCard.cpp
    src/W5100Device.cpp
    src/UthernetIICard.cpp
    src/SlirpNetworkBackend.cpp
    src/BuiltinNatBackend.cpp
    src/NatPacket.cpp
    src/NatDhcp.cpp
    src/NatDns.cpp
    src/NatUdp.cpp
    src/NatTcp.cpp
    src/NatHostSockets.cpp
    src/SmartPort35Unit.cpp
    src/SmartPortCard.cpp
    src/SerialPort.cpp
    src/ChildProcess.cpp
    src/PostScriptRender.cpp
    src/PrinterScreenDump.cpp
    src/PrinterSoundDevice.cpp
    src/PrinterHistory.cpp
    src/SpOverSlipLink.cpp
    src/SpTcpTransport.cpp
    src/SpSerialTransport.cpp
    src/FujiNetCard.cpp
    src/FujiNetRuntime.cpp
    src/FujiNetCardFactory.cpp
    src/FujiNetNetDevice.cpp
    src/SmartPortHdvUnit.cpp
    src/SmartPortUnit.cpp
    src/SnapshotIO.cpp
    src/SpeakerDevice.cpp
    src/SuperSerialCard.cpp
    src/SuperSerialCard_Lines.cpp
    src/SuperSerialTcpTransport.cpp
    src/adtpro/VsDriveProtocol.cpp
    src/adtpro/AdtMachineTransport.cpp
    src/adtpro/AdtBootstrap.cpp
    src/adtpro/AdtEngine.cpp
    src/adtpro/AdtNibble.cpp
    src/adtpro/AdtAdvice.cpp
    src/adtpro/AdtAutoStart.cpp
    src/adtpro/AdtAudioBootstrap.cpp
    src/adtpro/AdtAudioCodec.cpp
    src/adtpro/AdtAudioLink.cpp
    src/adtpro/AdtCassetteLine.cpp
    src/adtpro/AdtGuestUdpBackend.cpp
    src/adtpro/AdtUdpLink.cpp
    src/AudioCaptureDevice.cpp
    src/AudioLineOutput.cpp
    src/HostAddresses.cpp
    src/SystemProfile.cpp
    src/AppleIIeKeyboardLayout.cpp
    src/KeyboardSkin.cpp
)

# ─── pom2_core : the installable SDK archive ──────────────────────────────
# The same core, built for consumers rather than for tests: asserts follow the
# build type instead of being forced on, and the only header it exposes is the
# PIMPL facade. `include/` is PUBLIC so a consumer gets <pom2/core.hpp> and
# nothing else — src/ stays private, which is what keeps Memory and M6502 out
# of the public surface (pinned by pom2_core_api).
add_library(pom2_core STATIC ${POM2_CORE_SOURCES})
add_library(POM2::core ALIAS pom2_core)
# The ALIAS above only exists inside this build. EXPORT_NAME is what makes the
# INSTALLED package spell it POM2::core too — without it a consumer has to
# write POM2::pom2_core, and the two spellings would diverge silently.
set_target_properties(pom2_core PROPERTIES
    EXPORT_NAME core
    POSITION_INDEPENDENT_CODE ON)
# The same floating-point results on every platform: a netplay pair (an
# ARM64 Mac against an x86-64 PC) compares the serialized state, which holds
# doubles — the speaker's stamp clock, a slot card's bus-tick fraction. Clang
# fuses a*b+c into one FMA on ARM64 and not on x86-64 unless told otherwise,
# and the two round differently. MSVC contracts only under /fp:contract.
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(pom2_core PRIVATE -ffp-contract=off)
endif()

option(POM2_BUILD_LIBRETRO "Build the native POM2 libretro module" OFF)
if(POM2_BUILD_LIBRETRO OR POM2_LIBRETRO_ONLY)
    if(EMSCRIPTEN AND NOT LIBRETRO_STATIC)
        message(FATAL_ERROR "POM2_BUILD_LIBRETRO under Emscripten needs LIBRETRO_STATIC=ON")
    endif()
    add_subdirectory(libretro)
endif()

target_include_directories(pom2_core
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
    PRIVATE
        ${POM2_SRC_DIR}
        ${POM2_GENERATED_DIR}
)
target_compile_features(pom2_core PUBLIC cxx_std_17)

set(POM2_CORE_PACKAGE_NEEDS_THREADS 0)
set(POM2_CORE_PACKAGE_WITH_SLIRP 0)
# RetroArch's web build runs without threads (Makefile.emscripten,
# HAVE_THREADS ?= 0): -pthread here would ask its link for shared memory.
if(UNIX AND NOT APPLE AND NOT EMSCRIPTEN)
    find_package(Threads REQUIRED)
    target_link_libraries(pom2_core PUBLIC ${CMAKE_DL_LIBS} Threads::Threads m)
    set(POM2_CORE_PACKAGE_NEEDS_THREADS 1)
endif()
if(CMAKE_SYSTEM_NAME MATCHES "^(iOS|tvOS)$")
    # The libretro core on iOS and tvOS hands its samples to RetroArch and
    # never opens an audio device. miniaudio's CoreAudio backend there pulls
    # AVFoundation, an Objective-C header a C++ file cannot compile, and the
    # AudioUnit framework exists only on macOS.
    target_compile_definitions(pom2_core PRIVATE MA_NO_COREAUDIO)
    target_link_libraries(pom2_core PUBLIC "-framework AudioToolbox" "-framework CoreFoundation")
elseif(APPLE)
    target_link_libraries(pom2_core PUBLIC
        "-framework CoreAudio" "-framework AudioToolbox" "-framework CoreFoundation" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(pom2_core PUBLIC winmm ws2_32)
endif()
# Native DNS wire queries (NatHostSockets): host resolver on Unix, system DNS
# server configuration on Windows. Keep the SDK's link interface self-contained.
# GCC 8 and earlier keep std::filesystem in a separate library, libstdc++fs;
# GCC 9.1 moved it into libstdc++ (libretro's Linux image is GCC 9).
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 9.1)
    target_link_libraries(pom2_core PUBLIC stdc++fs)
endif()
# Android's Bionic has no libresolv: NatHostSockets answers no host DNS there.
if(WIN32)
    set(POM2_NATIVE_DNS_LIB iphlpapi)
elseif(ANDROID OR EMSCRIPTEN)
    set(POM2_NATIVE_DNS_LIB "")
else()
    set(POM2_NATIVE_DNS_LIB resolv)
endif()
if(POM2_NATIVE_DNS_LIB)
    target_link_libraries(pom2_core PUBLIC ${POM2_NATIVE_DNS_LIB})
endif()
if(POM2_SLIRP_TARGET)
    target_link_libraries(pom2_core PUBLIC ${POM2_SLIRP_TARGET})
    # POM2_HAVE_SLIRP was defined on the GUI target only, so pom2_core linked
    # libslirp and then compiled SlirpNetworkBackend's #else STUB against it:
    # 315 lines of real backend that shipped in the SDK archive, were exercised
    # by nothing, and counted as covered because the file was in the build.
    # PUBLIC so a consumer's own TU sees the same shape as the archive.
    target_compile_definitions(pom2_core PUBLIC POM2_HAVE_SLIRP)
    set(POM2_CORE_PACKAGE_WITH_SLIRP 1)
endif()

# Everything below is one component, so `--install --component pom2_core_sdk`
# gives a consumer the archive, the header and the package files and nothing
# else — no ROMs, no fonts, no emulator binary.
include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

# EXCLUDE_FROM_ALL on all four: a COMPONENT alone only says which subset
# `--install --component pom2_core_sdk` delivers — it does NOT keep the subset
# out of a plain `cmake --install`, which installs every component. Every
# packager runs the plain form (packaging/linux/build_appimage.sh:70,
# build_dist.sh:99 and :142, packaging/raspberry/build_in_bookworm_pi.sh:254,
# and CPack for the .deb/.tar.gz), so until 2026-09-09 the AppImages, the .deb
# and the tarball all shipped usr/lib/libpom2_core.a — 55 MB as this tree
# builds it — plus usr/include/pom2/ and usr/lib/cmake/pom2_core/. Nothing
# noticed: `stage_data.sh --verify` is pointed at usr/share/POM2 and never
# looks at usr/lib, and the AppImage verify step greps usr/lib for graphics
# drivers only. EXCLUDE_FROM_ALL keeps the developer SDK on the
# `--component pom2_core_sdk` path it was written for — which is the path
# tests/pom2_core_sdk_consumer_test.cmake:16 already takes.
install(TARGETS pom2_core
        EXPORT pom2_coreTargets
        COMPONENT pom2_core_sdk
        EXCLUDE_FROM_ALL
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
install(DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/include/pom2
        DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
        COMPONENT pom2_core_sdk
        EXCLUDE_FROM_ALL)
install(EXPORT pom2_coreTargets
        FILE pom2_coreTargets.cmake
        NAMESPACE POM2::
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/pom2_core
        COMPONENT pom2_core_sdk
        EXCLUDE_FROM_ALL)

configure_package_config_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/cmake/pom2_coreConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/pom2_coreConfig.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/pom2_core)
write_basic_package_version_file(
    ${CMAKE_CURRENT_BINARY_DIR}/pom2_coreConfigVersion.cmake
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMinorVersion)
install(FILES
            ${CMAKE_CURRENT_BINARY_DIR}/pom2_coreConfig.cmake
            ${CMAKE_CURRENT_BINARY_DIR}/pom2_coreConfigVersion.cmake
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/pom2_core
        COMPONENT pom2_core_sdk
        EXCLUDE_FROM_ALL)

# The commit Core::sdkInfo() reports, re-read on every build (cmake/Pom2CoreBuildId.cmake).
add_custom_target(pom2_core_build_id
    COMMAND ${CMAKE_COMMAND} -DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
            -DOUT=${POM2_GENERATED_DIR}/Pom2CoreBuildId.h
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/Pom2CoreBuildId.cmake
    BYPRODUCTS ${POM2_GENERATED_DIR}/Pom2CoreBuildId.h
    VERBATIM)
add_dependencies(pom2_core pom2_core_build_id)

if(POM2_LIBRETRO_ONLY)
    if(MINGW)
        # Some MinGW headers emit an unused MapViewOfFile2 implementation
        # in the miniaudio translation unit. Target the base Windows 10 SDK
        # contract so this optional API cannot become a load-time dependency.
        set_property(SOURCE src/AudioDevice.cpp APPEND PROPERTY
                     COMPILE_DEFINITIONS NTDDI_VERSION=0x0A000000)
    endif()
    return()
endif()

# ─── pom2_imageconv : the image conversion package ───────────────────────
# hgrpaint's conversion half, which owes nothing to the emulator: a program that
# turns images into HGR or DHGR pages links this and needs no POM2 checkout. Its
# own component and package, because it has none of the core's dependencies and
# a build of pom2_core alone must still be able to install pom2_core_sdk. The
# headers keep their relative names, stb included, so a converter written against
# the sources compiles against the install unchanged.
set(POM2_IMAGECONV_HEADERS
    ${POM2_SRC_DIR}/hgrpaint/Cam16.h
    ${POM2_SRC_DIR}/hgrpaint/DhgrNtsc8Palette.h
    ${POM2_SRC_DIR}/hgrpaint/HgrConvert.h
    ${POM2_SRC_DIR}/hgrpaint/HgrPaintModel.h
    ${POM2_SRC_DIR}/hgrpaint/ImportCommon.h)
add_library(pom2_imageconv STATIC
    ${POM2_SRC_DIR}/hgrpaint/Cam16.cpp
    ${POM2_SRC_DIR}/hgrpaint/DhgrNtsc8Palette.cpp
    ${POM2_SRC_DIR}/hgrpaint/HgrConvert.cpp
    ${POM2_SRC_DIR}/hgrpaint/HgrPaintModel.cpp)
add_library(POM2::imageconv ALIAS pom2_imageconv)
set_target_properties(pom2_imageconv PROPERTIES EXPORT_NAME imageconv)
target_include_directories(pom2_imageconv
    PUBLIC
        $<BUILD_INTERFACE:${POM2_SRC_DIR}>
        $<BUILD_INTERFACE:${POM2_SRC_DIR}/hgrpaint>
        $<INSTALL_INTERFACE:include/pom2/imageconv>
        $<INSTALL_INTERFACE:include/pom2/imageconv/hgrpaint>)
target_compile_features(pom2_imageconv PUBLIC cxx_std_17)
# The folder-to-ProDOS-volume builder travels with it: a tool that converts a
# game's images also has to put them on the game's volume, and this owes nothing
# to the emulator either. Three sources, because ProDOSVolume.cpp names files by
# HostFileTag and remembers them in ProDOSHostNameMap.
add_library(pom2_prodosvolume STATIC
    ${POM2_SRC_DIR}/ProDOSVolume.cpp
    ${POM2_SRC_DIR}/HostFileTag.cpp
    ${POM2_SRC_DIR}/ProDOSHostNameMap.cpp)
add_library(POM2::prodosvolume ALIAS pom2_prodosvolume)
set_target_properties(pom2_prodosvolume PROPERTIES EXPORT_NAME prodosvolume)
target_include_directories(pom2_prodosvolume
    PUBLIC
        $<BUILD_INTERFACE:${POM2_SRC_DIR}>
        $<INSTALL_INTERFACE:include/pom2/imageconv>)
target_compile_features(pom2_prodosvolume PUBLIC cxx_std_17)
install(TARGETS pom2_imageconv pom2_prodosvolume
        EXPORT pom2_imageconvTargets
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
        COMPONENT pom2_imageconv_sdk
        EXCLUDE_FROM_ALL)
install(FILES ${POM2_IMAGECONV_HEADERS}
        DESTINATION include/pom2/imageconv/hgrpaint
        COMPONENT pom2_imageconv_sdk
        EXCLUDE_FROM_ALL)
install(FILES ${POM2_SRC_DIR}/stb_image.h ${POM2_SRC_DIR}/stb_image_write.h
              ${POM2_SRC_DIR}/ProDOSVolume.h ${POM2_SRC_DIR}/ProDOSHostNameMap.h
        DESTINATION include/pom2/imageconv
        COMPONENT pom2_imageconv_sdk
        EXCLUDE_FROM_ALL)
install(EXPORT pom2_imageconvTargets
        FILE pom2_imageconvTargets.cmake
        NAMESPACE POM2::
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/pom2_imageconv
        COMPONENT pom2_imageconv_sdk
        EXCLUDE_FROM_ALL)
configure_package_config_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/cmake/pom2_imageconvConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/pom2_imageconvConfig.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/pom2_imageconv)
write_basic_package_version_file(
    ${CMAKE_CURRENT_BINARY_DIR}/pom2_imageconvConfigVersion.cmake
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMinorVersion)
install(FILES
            ${CMAKE_CURRENT_BINARY_DIR}/pom2_imageconvConfig.cmake
            ${CMAKE_CURRENT_BINARY_DIR}/pom2_imageconvConfigVersion.cmake
        DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/pom2_imageconv
        COMPONENT pom2_imageconv_sdk
        EXCLUDE_FROM_ALL)

add_library(pom2_core_test STATIC ${POM2_CORE_SOURCES})
add_dependencies(pom2_core_test pom2_core_build_id)
target_include_directories(pom2_core_test PUBLIC
    ${POM2_SRC_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${POM2_GENERATED_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${IMGUI_DIR}     # miniaudio.h location only, no ImGui linkage
)
target_compile_options(pom2_core_test PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-UNDEBUG>)
if(UNIX AND NOT APPLE)
    target_link_libraries(pom2_core_test PUBLIC ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(pom2_core_test PUBLIC
        "-framework CoreAudio" "-framework AudioToolbox" "-framework CoreFoundation" "-framework AudioUnit")
endif()
if(WIN32)
    target_link_libraries(pom2_core_test PUBLIC winmm ws2_32)
endif()
if(POM2_SLIRP_TARGET)
    target_link_libraries(pom2_core_test PUBLIC ${POM2_SLIRP_TARGET})
    # Same definition as pom2_core: without it the test archive built the stub
    # and every slirp test would have been pinning the wrong branch.
    target_compile_definitions(pom2_core_test PUBLIC POM2_HAVE_SLIRP)
endif()
endif()

# ─── pom2_headless ────────────────────────────────────────────────────────
# Console-only binary: same emulator core (Memory + M6502 + SlotBus + the
# Disk II / Super Serial cards) wired to a TCP listener via the SSC, so
# you can `telnet 127.0.0.1 6502` and drive the Apple II from anywhere
# without an X server / Cocoa window. Used for self-tests and CI.
# Skipped under Emscripten — no TCP listener, no terminal anyway.
if(NOT EMSCRIPTEN)
add_executable(pom2_headless
    src/ProDOSHardDiskCard.cpp
    src/pom2_headless.cpp
    src/ProFileCard.cpp
    src/SuperDriveGcrCard.cpp
    src/scsi/AppleScsiCard.cpp
    src/scsi/Ncr5380.cpp
    src/scsi/ScsiBus.cpp
    # Display + its char-ROM catalogue and the two colour back-ends it can call
    # into: --frames/--screenshot renders a real frame (the release packages'
    # boot smoke). No GL anywhere — Apple2Display decodes into a CPU buffer.
    src/Apple2Display.cpp
    src/TextScreenCapture.cpp
    src/Apple2Display_ChatMauve.cpp
    src/Apple2Display_Beam.cpp
    src/Apple2Display_LoRes7M.cpp
    src/Apple2Display_Burst.cpp
    src/Apple2Display_OeDemod.cpp
    src/ColourBurst.cpp
    src/PalColourEncoder.cpp
    src/BurstMonitor.cpp
    src/AppleWinNtsc.cpp
    src/CharRomCatalog.cpp
    src/CharRomDump.cpp
    src/AudioDevice.cpp
    src/CassetteDevice.cpp
    src/CassetteDevice_Session.cpp
    src/ClockCard.cpp
    src/Disk35Image.cpp
    src/Disk35Image_Bitstream.cpp
    src/Disk35Image_Session.cpp
    src/DiskImage.cpp
    src/DiskImageWozFlux.cpp
    src/DiskImage_WriteBack.cpp
    src/DiskImage_Catalog.cpp
    src/DiskIICard.cpp
    src/DiskIICard_Cycles.cpp
    src/DiskIICard_Sequencer.cpp
    src/DiskIICard_Trace.cpp
    src/EmulationController.cpp
    src/EmulationController_Socket.cpp
    src/ZipChip.cpp
    src/FastChip.cpp
    src/EmulationController_Storage.cpp
    src/EmulationController_Clock.cpp
    src/EmulationController_TimeTravel.cpp
    src/EmulationController_Input.cpp
    src/EmulationController_Reset.cpp
    src/BlockWriteBackExecutor.cpp
    src/Block512Backing.cpp
    src/Block512Backing_WriteBack.cpp
    src/Block512Backing_Session.cpp
    src/ProDOSVolume.cpp
    src/HostFileTag.cpp
    src/ProDOSHostNameMap.cpp
    src/IIcExternalSmartPort.cpp
    src/SmartPortBusDevice.cpp
    src/Debugger.cpp
    src/OsCallTrace.cpp
    src/OsCallTrace_Guest.cpp
    src/FloppySoundDevice.cpp
    src/IWMDevice.cpp
    src/SmartPortHub.cpp
    src/Sony35Gcr.cpp
    src/Sony35Drive.cpp
    src/Sony35Drive_Session.cpp
    src/LeChatMauveCard.cpp
    src/M6502.cpp
    src/M6502_Undoc.cpp
    src/MachineSnapshot.cpp
    src/Memory.cpp
    src/MemoryGamePort.cpp
    src/MemoryCpuView.cpp
    src/MemorySnapshotEnvironment.cpp
    src/MemorySnapshotValidation.cpp
    src/MemorySnapshot.cpp
    src/MemoryWatch.cpp
    src/MemoryLanguageCard.cpp
    src/MemoryPaste.cpp
    src/MemoryVideoLog.cpp
    src/MemoryBeamView.cpp
    src/Keyboard.cpp
    src/MemoryProfile_IIcClass.cpp
    src/Mockingboard.cpp
    src/NoSlotClock.cpp
    # --disk takes a .zip, a .gz or an http(s) URL like the GUI positional.
    src/MediaSource.cpp
    src/ExchangeMedia.cpp
    src/A2rFlux.cpp
    src/TrackstarImage.cpp
    src/NuFxArchive.cpp
    src/Squeeze.cpp
    src/DiskCopy42.cpp
    src/ProDOSDiskFs.cpp
    src/DiskBuilder.cpp
    src/ZipMember.cpp
    src/SevenZipArchive.cpp
    src/ChildProcess.cpp
    src/ResourcePaths.cpp
    src/RewindBuffer.cpp
    src/SlotBus.cpp
    src/SnapshotIO.cpp
    src/SpeakerDevice.cpp
    src/Ssi263.cpp
    src/Ssi263Formant.cpp
    src/Ssi263Native.cpp
    src/Ssi263PhonemeData.cpp
    src/AlsCpmCard.cpp
    src/SoftCardIICard.cpp
    src/SoftCard2Protocol.cpp
    src/SoftCardZ80.cpp
    src/SuperSerialCard.cpp
    src/SuperSerialCard_Lines.cpp
    src/SuperSerialTcpTransport.cpp
    src/SystemProfile.cpp
    # --test-port: the paravirtual test port (ARCH-017)
    src/TestPortCard.cpp
    src/AyMusicExport.cpp
    src/InstructionTrace.cpp
    src/Disassembler6502.cpp
    src/ProfileExport.cpp
    src/WavRecorder.cpp
    src/AppleSingle.cpp
    src/Z80.cpp
)
target_link_libraries(pom2_headless PRIVATE pom2_lzma)   # SevenZipArchive.cpp
if(NOT EMSCRIPTEN)
    if(TARGET pom2_core_test)
        target_link_libraries(pom2_core_test PUBLIC ${POM2_NATIVE_DNS_LIB})
    endif()
    target_link_libraries(pom2_headless PRIVATE ${POM2_NATIVE_DNS_LIB})
    if(TARGET ${PROJECT_NAME})
        target_link_libraries(${PROJECT_NAME} ${POM2_NATIVE_DNS_LIB})
    endif()
endif()

target_include_directories(pom2_headless PRIVATE
    ${POM2_SRC_DIR}
    ${POM2_GENERATED_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/include   # the SDK's <pom2/core.hpp>
    ${IMGUI_DIR}     # only for miniaudio.h location, no ImGui linkage
)
if(UNIX AND NOT APPLE)
    target_link_libraries(pom2_headless PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(pom2_headless PRIVATE
        "-framework CoreAudio"
        "-framework AudioToolbox" "-framework CoreFoundation"
        "-framework AudioUnit"
    )
endif()
if(WIN32)
    # ws2_32 for the same reason the GUI target links it (see above): since
    # 2026-08-01 POM2_HAS_SOCKETS is 1 on Windows, so SuperSerialCard's telnet
    # listener and the W5100 sockets are compiled in here too. Before that
    # commit the socket code vanished behind the guard on Windows and this
    # target genuinely needed nothing — which is why the omission only
    # surfaced on the first Windows package build afterwards, as 17 unresolved
    # Winsock externals out of SuperSerialCard.obj.
    target_link_libraries(pom2_headless PRIVATE winmm ws2_32)
endif()
endif() # NOT EMSCRIPTEN (pom2_headless)

# ─── pom2_cpm ─────────────────────────────────────────────────────────────
# Host tool: list / get / put / rm files on an Apple II CP/M disk image
# (SoftCard / ALS 16-sector format, src/CpmDiskFs.h) without cpmtools.
if(NOT EMSCRIPTEN)
add_executable(pom2_cpm
    src/pom2_cpm.cpp
    src/CpmDiskFs.cpp
    src/HostFileTag.cpp
)
target_include_directories(pom2_cpm PRIVATE ${POM2_SRC_DIR})
endif()

# ─── pom2_adt ─────────────────────────────────────────────────────────────
# Host tool: POM2 as the host of a REAL Apple II over a serial cable — POM2's
# ADTPro server: the client's disk transfers, VSDrive volumes and Speediboot
# (src/adtpro/AdtServer.h, AdtEngine.h, docs/adt_server_plan.md). The engine,
# the VSDrive protocol and the serial port are in the core.
if(NOT EMSCRIPTEN)
add_executable(pom2_adt
    src/adtpro/pom2_adt.cpp
    src/adtpro/pom2_adt_audio.cpp
    src/adtpro/AdtServer.cpp
)
target_include_directories(pom2_adt PRIVATE ${POM2_SRC_DIR} ${POM2_GENERATED_DIR})
target_link_libraries(pom2_adt PRIVATE pom2_core)
endif()

# ─── pom2_dos33 ───────────────────────────────────────────────────────────
# Host tool: catalog / get / put / rm on a DOS 3.3 disk image, and an
# Applesoft file as a text listing (src/Dos33DiskFs.h, ApplesoftListing.h).
if(NOT EMSCRIPTEN)
add_executable(pom2_dos33
    src/pom2_dos33.cpp
    src/Dos33DiskFs.cpp
    src/ApplesoftListing.cpp
    src/ApplesoftTokenizer.cpp
    src/AppleSingle.cpp
    src/HostFileImport.cpp
    src/IntegerBasicListing.cpp
    src/HostFileTag.cpp
)
target_include_directories(pom2_dos33 PRIVATE ${POM2_SRC_DIR})

# ─── pom2_corpus ──────────────────────────────────────────────────────────
# The compatibility corpus (VALIDATION-006): boots every title of
# tests/corpus/corpus.manifest headless through the SDK facade, hashes the
# frame at each check and prints a pass rate. Links the SDK archive itself,
# so it runs the machine a library consumer gets. tests/corpus/README.md.
add_executable(pom2_corpus
    src/pom2_corpus.cpp
    src/CorpusManifest.cpp
)
target_include_directories(pom2_corpus PRIVATE ${POM2_SRC_DIR} ${POM2_GENERATED_DIR})
target_link_libraries(pom2_corpus PRIVATE pom2_core)
endif()

# ─── pom2_prodos ──────────────────────────────────────────────────────────
# Host tool: ls / get / put / rm / mkdir / list on a ProDOS volume, in place
# (src/ProDOSDiskFs.h). The ProDOS counterpart of pom2_dos33.
if(NOT EMSCRIPTEN)
add_executable(pom2_prodos
    src/pom2_prodos.cpp
    src/ProDOSDiskFs.cpp
    src/ProDOSImageFile.cpp
    src/ApplesoftListing.cpp
    src/ApplesoftTokenizer.cpp
    src/AppleSingle.cpp
    src/HostFileImport.cpp
    src/IntegerBasicListing.cpp
    src/HostFileTag.cpp
)
target_include_directories(pom2_prodos PRIVATE ${POM2_SRC_DIR})
endif()

# ─── pom2_disk ────────────────────────────────────────────────────────────
# Host tool on the disk itself rather than inside it: a formatted empty DOS
# 3.3 or ProDOS disk, a disk that boots a binary with no operating system
# (src/DiskBuilder.h — none of it Apple's code), what a WOZ says of itself,
# and a healthy copy of a damaged one (src/WozRecover.h).
if(NOT EMSCRIPTEN)
add_executable(pom2_disk
    src/pom2_disk.cpp
    src/DiskCopy42.cpp
    src/diskcommander/DiskCatalog.cpp
    src/diskcommander/ArchiveCatalog.cpp
    src/diskcommander/PartitionTable.cpp
    src/ZipMember.cpp
    src/SevenZipArchive.cpp
    src/NuFxArchive.cpp
    src/Squeeze.cpp
    src/BinaryII.cpp
    src/BinSCII.cpp
    src/AppleSingle.cpp
    src/diskcommander/LegacyCatalog.cpp
    src/CpmDiskFs.cpp
    src/Dos33DiskFs.cpp
    src/ProDOSImageFile.cpp
    src/TrackstarImage.cpp
    src/DiskBuilder.cpp
    src/ProDOSDiskFs.cpp
    src/WozRecover.cpp
    src/DiskImage.cpp
    src/DiskImageWozFlux.cpp
    src/DiskImage_WriteBack.cpp
    src/DiskImage_Catalog.cpp
    src/diskcommander/CaptureBlocks.cpp
    src/Disk35Image.cpp
    src/Disk35Image_Bitstream.cpp
    src/Disk35Image_Session.cpp
    src/Sony35Gcr.cpp
    src/Block512Backing.cpp
    src/Block512Backing_WriteBack.cpp
    src/A2rFlux.cpp
    src/ProDOSVolume.cpp
    src/HostFileTag.cpp
    src/ProDOSHostNameMap.cpp
)
target_include_directories(pom2_disk PRIVATE ${POM2_SRC_DIR})
target_link_libraries(pom2_disk PRIVATE pom2_lzma)   # SevenZipArchive.cpp
endif()

# ─── pom2_burst_predict ───────────────────────────────────────────────────
# The //e calibration disk's quick test, host side: what POM2's monitor models
# predict a tester answers, and which values of their fitted constants agree
# with a tester's answers (src/BurstPredict.h). Reads stdin, writes stdout;
# driven by tools/calibration/decode_burst.py. A developer's tool, not
# installed.
if(NOT EMSCRIPTEN)
add_executable(pom2_burst_predict
    src/pom2_burst_predict.cpp
    src/BurstPredict.cpp
    src/BurstMonitor.cpp
    src/ColourBurst.cpp
)
target_include_directories(pom2_burst_predict PRIVATE ${POM2_SRC_DIR})
endif()

# ─── pom2_bench ───────────────────────────────────────────────────────────
# Deterministic headless run of N frames — no threads, no audio device, no
# sockets, no wall-clock pacing. Two roles, both of which need that closed
# shape (see the header comment in src/pom2_bench.cpp):
#   * callgrind subject — instruction counts are stable run to run, which
#     compares two builds far better than wall time;
#   * PGO training driver — packaging/raspberry/pgo_train.sh sweeps it over
#     several machine profiles and video pipelines.
# It links the emulator core + Apple2Display only; nothing that would pull in
# GLFW/ImGui or open a device.
if(NOT EMSCRIPTEN)
add_executable(pom2_bench
    src/pom2_bench.cpp
    src/MemoryHeatmap.cpp
    src/Disassembler6502.cpp
    src/Apple2Display.cpp
    src/TextScreenCapture.cpp
    src/Apple2Display_ChatMauve.cpp
    src/Apple2Display_Beam.cpp
    src/Apple2Display_LoRes7M.cpp
    src/Apple2Display_Burst.cpp
    src/Apple2Display_OeDemod.cpp
    src/ColourBurst.cpp
    src/PalColourEncoder.cpp
    src/BurstMonitor.cpp
    src/AppleWinNtsc.cpp
    src/AudioDevice.cpp
    src/CassetteDevice.cpp
    src/CassetteDevice_Session.cpp
    src/Disk35Image.cpp
    src/Disk35Image_Bitstream.cpp
    src/Disk35Image_Session.cpp
    src/DiskIICard.cpp
    src/DiskIICard_Cycles.cpp
    src/DiskIICard_Sequencer.cpp
    src/DiskIICard_Trace.cpp
    src/DiskImage.cpp
    src/DiskImageWozFlux.cpp
    src/DiskImage_WriteBack.cpp
    src/DiskImage_Catalog.cpp
    src/FloppySoundDevice.cpp
    src/IWMDevice.cpp
    src/LeChatMauveCard.cpp
    src/M6502.cpp
    src/M6502_Undoc.cpp
    src/Memory.cpp
    src/MemoryGamePort.cpp
    src/MemoryCpuView.cpp
    src/MemorySnapshotEnvironment.cpp
    src/MemorySnapshotValidation.cpp
    src/MemorySnapshot.cpp
    src/CharRomDump.cpp
    src/MemoryWatch.cpp
    src/MemoryLanguageCard.cpp
    src/MemoryPaste.cpp
    src/MemoryVideoLog.cpp
    src/MemoryBeamView.cpp
    src/Keyboard.cpp
    src/MemoryProfile_IIcClass.cpp
    src/NoSlotClock.cpp
    src/ResourcePaths.cpp
    src/SlotBus.cpp
    src/SmartPortHub.cpp
    src/SnapshotIO.cpp
    src/Sony35Gcr.cpp
    src/Sony35Drive.cpp
    src/Sony35Drive_Session.cpp
    src/SpeakerDevice.cpp
)
target_include_directories(pom2_bench PRIVATE
    ${POM2_SRC_DIR}
    ${POM2_GENERATED_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${IMGUI_DIR}     # miniaudio.h location only, no ImGui linkage
)
if(UNIX AND NOT APPLE)
    target_link_libraries(pom2_bench PRIVATE
        ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    target_link_libraries(pom2_bench PRIVATE
        "-framework CoreAudio"
        "-framework AudioToolbox" "-framework CoreFoundation"
        "-framework AudioUnit"
    )
endif()
if(WIN32)
    target_link_libraries(pom2_bench PRIVATE winmm ws2_32)
endif()
endif() # NOT EMSCRIPTEN (pom2_bench)

if(MSVC)
    target_compile_definitions(${PROJECT_NAME} PRIVATE
        _CRT_SECURE_NO_WARNINGS
        NOMINMAX
        WIN32_LEAN_AND_MEAN)
    target_compile_options(${PROJECT_NAME} PRIVATE /utf-8)
endif()

# ─── Windows: static CRT ───────────────────────────────────────────────────
# Link the C runtime statically (/MT) so the released POM2.exe ships ALONE, with
# no app-local vcruntime140.dll / msvcp140.dll beside it.
#
# This is not a size preference, it is a correctness one. When an app-local
# msvcp140.dll sits next to the exe, the loader hands OUR copy to the GPU
# vendor's OpenGL ICD while msvcp140_1.dll still comes from System32 — a mix the
# lockstep-versioned msvcp140* family does not tolerate, and the ICD then fails
# to load. The symptom is a black window or an outright launch failure on
# machines whose installed redistributable differs from the build agent's, and
# it is invisible in CI (runners have no vendor GPU and fall back to software
# GL). The release workflow enforces the result structurally instead: zero DLLs
# in the package root and an import table naming no CRT.
#
# Requires GLFW built with the matching runtime — hence the x64-windows-static
# vcpkg triplet in the release workflow, which already sets
# VCPKG_CRT_LINKAGE=static. Do NOT use x64-windows-static-md: that keeps the CRT
# dynamic and puts the app-local DLL right back.
# POM2_WIN_STATIC_RUNTIME is declared after project(), where it sets the
# runtime for every target; the desktop exe and pom2_headless keep it here too.
if(MSVC AND POM2_WIN_STATIC_RUNTIME)
    set_property(TARGET ${PROJECT_NAME} PROPERTY
                 MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    if(TARGET pom2_headless)
        set_property(TARGET pom2_headless PROPERTY
                     MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    endif()
endif()

# ─── Tests ───────────────────────────────────────────────────────────────
option(POM2_ENABLE_TESTS "Build POM2 unit tests" ON)
if(POM2_ENABLE_TESTS AND NOT EMSCRIPTEN)
    enable_testing()
    add_subdirectory(tests)
endif()

# Enable LTO on non-Debug builds when the toolchain supports it.
include(CheckIPOSupported)
check_ipo_supported(RESULT POM2_IPO_SUPPORTED OUTPUT POM2_IPO_ERROR)
if(POM2_IPO_SUPPORTED)
    set_property(TARGET ${PROJECT_NAME} PROPERTY
                 INTERPROCEDURAL_OPTIMIZATION_RELEASE TRUE)
    set_property(TARGET ${PROJECT_NAME} PROPERTY
                 INTERPROCEDURAL_OPTIMIZATION_RELWITHDEBINFO TRUE)
    # pom2_bench must be built EXACTLY like the shipped binary or its numbers
    # describe a build nobody runs — LTO alone is worth ~20 % on the emulation
    # core (docs/PERFORMANCE.md § build recipe). Skipped when the caller sets
    # CMAKE_INTERPROCEDURAL_OPTIMIZATION explicitly, which is how the profiling
    # and PGO-pass-1 builds ask for LTO off.
    if(TARGET pom2_bench AND NOT DEFINED CMAKE_INTERPROCEDURAL_OPTIMIZATION)
        set_property(TARGET pom2_bench PROPERTY
                     INTERPROCEDURAL_OPTIMIZATION_RELEASE TRUE)
        set_property(TARGET pom2_bench PROPERTY
                     INTERPROCEDURAL_OPTIMIZATION_RELWITHDEBINFO TRUE)
    endif()
endif()

# ─── Install + packaging ──────────────────────────────────────────────────
# Layout: the binary in <prefix>/bin, redistributable assets in
# <prefix>/share/POM2. ResourcePaths resolves assets via <exeDir>/../share/
# POM2 (and the per-user ~/.local/share/POM2), so this same tree works for
# a relocatable tarball (CPack TGZ), an FHS /usr install (CPack DEB), and an
# AppImage. A desktop package ships NO firmware dump: roms/ carries only the
# floppy and printer sound samples and its README (packaging/bundle.manifest),
# and stage_data.sh --verify fails a package that carries a dump.
include(GNUInstallDirs)
set(POM2_DATADIR "${CMAKE_INSTALL_DATADIR}/POM2")
# Where `cmake --install` puts the payload, for `bundle_manifest_install`.
file(APPEND "${CMAKE_BINARY_DIR}/bundle_manifest.parsed" "datadir\t${POM2_DATADIR}\n")
# GNUInstallDirs derives DOCDIR from the (internal) project name pom2_imgui;
# force the user-facing "POM2" so docs land in share/doc/POM2.
set(CMAKE_INSTALL_DOCDIR "${CMAKE_INSTALL_DATADIR}/doc/POM2")

install(TARGETS ${PROJECT_NAME}
        RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")

# The console binary ships too. Two reasons, and the second is why it is not
# optional: it gives users a display-less way to drive the machine (telnet), and
# it is what every release job runs as its BOOT SMOKE — `pom2_headless --frames
# 300 --screenshot` from the packaged tree proves the packaged binary starts and
# executes 6502 code (the job passes the CI tree's roms/apple2.rom with --rom:
# a package ships no ROM). `POM2 --help` proves neither.
if(TARGET pom2_headless)
    install(TARGETS pom2_headless
            RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
endif()
if(TARGET pom2_cpm)
    install(TARGETS pom2_cpm
            RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
endif()
if(TARGET pom2_adt)
    install(TARGETS pom2_adt
            RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
endif()
if(TARGET pom2_dos33)
    install(TARGETS pom2_dos33
            RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
endif()
if(TARGET pom2_prodos)
    install(TARGETS pom2_prodos
            RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
endif()
if(TARGET pom2_disk)
    install(TARGETS pom2_disk
            RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
endif()

# ─── Package payload, driven by packaging/bundle.manifest ──────────────────
# The manifest is the single source of truth for what ships inside a package
# (see pom2_read_bundle_manifest above). These install() rules and the WASM
# --preload-file list are both generated from it, so a folder can no longer be
# in the browser bundle and missing from the desktop packages — which is what
# happened to fonts/, pic/ and floppyemu/ while four hand-written lists drifted.
foreach(_pom2_dir ${POM2_BUNDLE_DIRS})
    # A tree without roms/ still configures (source checkouts without the
    # dumps); release builds always have it, and stage_data.sh --verify is
    # what fails a package that lost it.
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${_pom2_dir}")
        # PATTERN ... EXCLUDE for every denyglob: install(DIRECTORY) copies the
        # working tree, so an uncommitted archive in roms/ would otherwise be
        # packaged (it happened — see packaging/bundle.manifest).
        set(_pom2_excl "")
        foreach(_g ${POM2_BUNDLE_DENYGLOB})
            pom2_glob_to_ci_regex("${_g}" _pom2_g_re)
            list(APPEND _pom2_excl REGEX "${_pom2_g_re}" EXCLUDE)
        endforeach()
        # And every `deny` name, so a denied folder nested inside an allowed
        # one (roms/hdv/, prodos_folder/ dropped under fonts/, …) cannot ride
        # in. The manifest calls itself the single source of truth for the
        # payload; before this it was the single source of truth only for the
        # things it says to INCLUDE.
        foreach(_d ${POM2_BUNDLE_DENY})
            get_filename_component(_pom2_deny_name "${_d}" NAME)
            list(APPEND _pom2_excl PATTERN "${_pom2_deny_name}" EXCLUDE)
        endforeach()
        install(DIRECTORY "${_pom2_dir}/"
                DESTINATION "${POM2_DATADIR}/${_pom2_dir}"
                ${_pom2_excl})
    endif()
endforeach()
foreach(_pom2_pair ${POM2_BUNDLE_FILES})
    # "<src>|<dst>" — split, then install with the destination's own name so a
    # manifest rename (packaging/roms_README.txt -> roms/README.txt) works.
    string(REPLACE "|" ";" _pom2_parts "${_pom2_pair}")
    list(GET _pom2_parts 0 _pom2_src)
    list(GET _pom2_parts 1 _pom2_dst)
    get_filename_component(_pom2_dst_dir  "${_pom2_dst}" DIRECTORY)
    get_filename_component(_pom2_dst_name "${_pom2_dst}" NAME)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${_pom2_src}")
        install(FILES "${_pom2_src}"
                DESTINATION "${POM2_DATADIR}/${_pom2_dst_dir}"
                RENAME "${_pom2_dst_name}")
    endif()
endforeach()

# FujiNet-PC is a native, platform-specific third-party program, staged from
# SHA-256 pinned upstream archives into the build tree by the Linux packagers.
# It is intentionally outside bundle.manifest (which also feeds WASM preload).
# OPTIONAL keeps ordinary source builds and their tests offline; release
# scripts fetch and verify it before invoking cmake --install / CPack.
if(UNIX AND NOT APPLE AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|amd64)$")
    install(DIRECTORY "${CMAKE_BINARY_DIR}/fujinet-pc-APPLE/"
            DESTINATION "${POM2_DATADIR}/fujinet-pc-APPLE"
            USE_SOURCE_PERMISSIONS   # a program: 0644 is what DIRECTORY gives without it
            OPTIONAL)
endif()

# Docs + desktop integration.
# A package carries README.md, THIRD-PARTY.md and LICENSE — not CHANGELOG.md,
# DEV.md or TODO.md (3 MB of text; the README links to them online), and no
# docs/. The two Markdown files are installed from
# packaging/package_docs.cmake's copies, not from the tree: every link written
# relative to the repository root is made absolute on this version's tag (the
# README's Documentation section was dead links in every package until
# 2026-12-04). Guard: tools/check_package_docs.sh (ctest package_docs).
set(_pom2_pkgdocs_dir "${CMAKE_BINARY_DIR}/generated/package_docs")
set(_pom2_pkgdocs_src README.md THIRD-PARTY.md)
set(_pom2_pkgdocs_out "")
set(_pom2_pkgdocs_in "")
foreach(_pom2_pd IN LISTS _pom2_pkgdocs_src)
    list(APPEND _pom2_pkgdocs_out "${_pom2_pkgdocs_dir}/${_pom2_pd}")
    list(APPEND _pom2_pkgdocs_in  "${CMAKE_SOURCE_DIR}/${_pom2_pd}")
endforeach()
add_custom_command(
    OUTPUT ${_pom2_pkgdocs_out}
    COMMAND ${CMAKE_COMMAND} -DPOM2_DOC_REF=v${PROJECT_VERSION}
            -DPOM2_DOC_OUT=${_pom2_pkgdocs_dir}
            -P ${CMAKE_SOURCE_DIR}/packaging/package_docs.cmake
    DEPENDS ${_pom2_pkgdocs_in} ${CMAKE_SOURCE_DIR}/packaging/package_docs.cmake
    COMMENT "Markdown for the package (links made absolute on v${PROJECT_VERSION})"
    VERBATIM)
add_custom_target(pom2_package_docs ALL DEPENDS ${_pom2_pkgdocs_out})
install(FILES ${_pom2_pkgdocs_out} LICENSE
        DESTINATION "${CMAKE_INSTALL_DOCDIR}")
install(FILES packaging/POM2.desktop
        DESTINATION "${CMAKE_INSTALL_DATADIR}/applications")

# Application icon (hicolor theme): scalable SVG + rasterised PNGs. The
# .desktop's `Icon=POM2` and the MIME type's <icon> resolve to these; AppImage
# tooling (linuxdeploy) also picks the icon up from here.
install(FILES packaging/POM2.svg
        DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps")
foreach(_sz 16 32 48 64 128 256)
    install(FILES "packaging/POM2-${_sz}.png"
            DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/${_sz}x${_sz}/apps"
            RENAME POM2.png)
endforeach()

# Disk-image MIME type (application/x-apple2-disk) referenced by POM2.desktop's
# MimeType=, so a double-clicked .dsk/.woz/.hdv/.2mg/… opens in POM2.
install(FILES packaging/pom2-disk.xml
        DESTINATION "${CMAKE_INSTALL_DATADIR}/mime/packages")

# ─── CPack ─────────────────────────────────────────────────────────────────
# `cpack -G TGZ` → relocatable POM2-<ver>-Linux.tar.gz (bin/ + share/POM2).
# `cpack -G DEB` → .deb depending on the system GLFW + OpenGL runtimes.
# build_dist.sh drives this and collects the artifacts into DIST/.
set(CPACK_PACKAGE_NAME            "POM2")
set(CPACK_PACKAGE_VENDOR          "POM2")
set(CPACK_PACKAGE_VERSION         "${PROJECT_VERSION}")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY
    "Apple II / II+ / //e / //c / //c+ emulator")
set(CPACK_PACKAGE_HOMEPAGE_URL    "https://github.com/habib256/pom2")
set(CPACK_RESOURCE_FILE_LICENSE   "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE")
set(CPACK_PACKAGE_CONTACT         "1260156+habib256@users.noreply.github.com")
set(CPACK_PACKAGE_FILE_NAME
    "POM2-v${PROJECT_VERSION}-linux-${CMAKE_SYSTEM_PROCESSOR}")
set(CPACK_STRIP_FILES             ON)

# Debian package: link against the distro's shared GLFW + OpenGL.
set(CPACK_DEBIAN_PACKAGE_DEPENDS  "libglfw3 (>= 3.3), libgl1")
set(CPACK_DEBIAN_PACKAGE_SECTION  "otherosfs")
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
# Maintainer scripts: refresh the MIME / desktop / icon caches on install &
# removal so the disk-image association and app icon take effect immediately.
set(CPACK_DEBIAN_PACKAGE_CONTROL_EXTRA
    "${CMAKE_CURRENT_SOURCE_DIR}/packaging/deb/postinst"
    "${CMAKE_CURRENT_SOURCE_DIR}/packaging/deb/postrm")

include(CPack)
