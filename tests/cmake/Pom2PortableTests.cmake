# The same deterministic subset runs locally and in Windows CI. Keep the
# assertions enabled in Release and protect repository media in every case.
set(_pom2_portable_cases
    cpu_cycle_count bus_fastpath memory_cpu_view pal_timing debugger
    w5100_socket_seam vidhd_card snesmax_card snapshot_environment snapshot_preflight session_snapshot session_machine
    # Every media write-back commits through AtomicFileReplace.h, and its six
    # _WIN32 branches (MoveFileExW, the read-only attribute, FlushFileBuffers)
    # ran in no CI job until this one (2026-11-01 round-2 audit, item 4).
    atomic_file_replace
    # A disk the last save could not write goes to a rescue copy (2026-12-03):
    # the exclusive publish (MoveFileExW without REPLACE_EXISTING) and the
    # failing saves it rescues from, on the file system that matters most.
    media_rescue
    # Hard disk images saved over a file already there (2026-12-24): a stream
    # left open on the image made every such save fail on Windows alone.
    block_autosave media_contract
    # Windows paths, proven where Windows runs (2026-11-29): UTF-8 names in
    # non-ASCII folders through every helper of src/Utf8Path.h, with the
    # runner's ANSI code page left as it is (no manifest on a test binary);
    # the keyboard chord policy (AltGr) and the CLI parser's Windows paths.
    utf8_paths key_chord_policy cli_kiosk
    # The AI control server re-binding its own port after served
    # connections, where SO_EXCLUSIVEADDRUSE makes that a question
    # (finishSendingAndDrain, SocketUtil.h; 2026-12-22).
    ai_control_rebind)
# tests/CMakeLists.txt returns before its directory-wide sweeps when only
# this subset is configured, so the two properties the sweeps give every
# other test are given here: 77 means SKIPPED (bus_fastpath and
# memory_cpu_view return it — a skip on Linux was a hard failure here, from
# the same source line), and the in-test time scale (TestTimeScale.h).
if(NOT DEFINED POM2_TEST_TIMEOUT_SCALE)
    set(POM2_TEST_TIMEOUT_SCALE 1)
endif()
foreach(_case IN LISTS _pom2_portable_cases)
    pom2_add_headless_test(test_${_case}
        NAME ${_case} TIMEOUT 120 PORTABLE
        SOURCES ${_case}_test.cpp
        LINK_LIBRARIES pom2_core_test
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    set_tests_properties(${_case} PROPERTIES
        SKIP_RETURN_CODE 77
        ENVIRONMENT "POM2_MEDIA_WRITE_DEFAULT=protected;POM2_TEST_TIME_SCALE=${POM2_TEST_TIMEOUT_SCALE}")
endforeach()
# A failed discovery must not turn a green Windows build into zero tests.
list(LENGTH _pom2_portable_cases _pom2_portable_count)
# The libretro core's .m3u reader, as the full suite builds utf8_paths.
target_sources(test_utf8_paths PRIVATE ${CMAKE_SOURCE_DIR}/libretro/disk_playlist.cpp)
target_include_directories(test_utf8_paths PRIVATE ${CMAKE_SOURCE_DIR}/libretro)
# withDefaultExtension, as the full suite builds utf8_paths.
target_sources(test_utf8_paths PRIVATE ${CMAKE_SOURCE_DIR}/src/NativeFileDialog.cpp)
if(WIN32)
    target_link_libraries(test_utf8_paths PRIVATE comdlg32 shell32 ole32 user32)
endif()
# The two whose full-suite registration names the source tree.
target_compile_definitions(test_key_chord_policy PRIVATE POM2_SOURCE_DIR=${CMAKE_SOURCE_DIR})
target_compile_definitions(test_cli_kiosk PRIVATE POM2_TEST_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
if(NOT _pom2_portable_count EQUAL 20)
    message(FATAL_ERROR "Update the portable suite count with its case list")
endif()
