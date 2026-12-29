# Build the embedded window without the POM2 application or emulation core.
cmake_minimum_required(VERSION 3.16)
project(DiskCommander LANGUAGES C CXX)
include(../Sources.cmake)
include(../../../cmake/Pom2Lzma.cmake)   # the 7z decoder
set(src "${CMAKE_CURRENT_SOURCE_DIR}/../..")
set(DISKCOMMANDER_IMGUI_DIR "${src}/../imgui" CACHE PATH "Dear ImGui source directory")

# The three original Apple II animation players require a 6502 and memory bus.
list(FILTER DISKCOMMANDER_FRONTEND_SOURCES EXCLUDE REGEX "/GuestGraphics[.]cpp$")
set(readers
    Squeeze.cpp BinaryII.cpp BinSCII.cpp NuFxArchive.cpp AppleSingle.cpp
    DiskCopy42.cpp CpmDiskFs.cpp Dos33DiskFs.cpp ProDOSImageFile.cpp ProDOSDiskFs.cpp
    DiskBuilder.cpp DiskImage.cpp DiskImageWozFlux.cpp DiskImage_WriteBack.cpp
    DiskImage_Catalog.cpp Disk35Image.cpp Disk35Image_Bitstream.cpp Disk35Image_Session.cpp
    Sony35Gcr.cpp Block512Backing.cpp Block512Backing_WriteBack.cpp ProDOSVolume.cpp
    ProDOSHostNameMap.cpp
    A2rFlux.cpp TrackstarImage.cpp ZipMember.cpp SevenZipArchive.cpp ZlibStream.cpp BlockVolumeMap.cpp
    HostFileImport.cpp HostFileTag.cpp Disassembler6502.cpp
    ApplesoftListing.cpp ApplesoftTokenizer.cpp IntegerBasicListing.cpp
    aykeys/AyRegisterStream.cpp aykeys/AyTuneLoader.cpp aykeys/LhaArchive.cpp
    aykeys/ElectricDuet.cpp aykeys/Mb1Player.cpp aykeys/Pt3Player.cpp aykeys/Pt3Tables.cpp
    hgrpaint/Cam16.cpp hgrpaint/DhgrNtsc8Palette.cpp hgrpaint/HgrConvert.cpp
    hgrpaint/HgrPaintModel.cpp)
list(TRANSFORM readers PREPEND "${src}/")
add_library(diskcommander STATIC ${DISKCOMMANDER_CATALOG_SOURCES}
    ${DISKCOMMANDER_FRONTEND_SOURCES} ${readers})
target_compile_features(diskcommander PUBLIC cxx_std_17)
target_compile_definitions(diskcommander PRIVATE DISKCOMMANDER_NO_GUEST_CPU)
target_include_directories(diskcommander PUBLIC .. "${src}" PRIVATE "${src}/hgrpaint")
# A catalog is read and decoded on a thread of its own (CatalogOpenJob.h).
find_package(Threads REQUIRED)
target_link_libraries(diskcommander PUBLIC Threads::Threads PRIVATE pom2_lzma)

if(TARGET imgui)
    target_link_libraries(diskcommander PUBLIC imgui)
else()
    target_include_directories(diskcommander PRIVATE "${DISKCOMMANDER_IMGUI_DIR}")
endif()

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    enable_testing()
    add_executable(diskcommander_smoke "${src}/../tests/diskcommander_smoke.cpp"
        ${DISKCOMMANDER_IMGUI_DIR}/imgui.cpp ${DISKCOMMANDER_IMGUI_DIR}/imgui_draw.cpp
        ${DISKCOMMANDER_IMGUI_DIR}/imgui_widgets.cpp ${DISKCOMMANDER_IMGUI_DIR}/imgui_tables.cpp)
    target_include_directories(diskcommander_smoke PRIVATE "${DISKCOMMANDER_IMGUI_DIR}")
    target_link_libraries(diskcommander_smoke PRIVATE diskcommander)
    add_test(NAME diskcommander_smoke COMMAND diskcommander_smoke)
    set_tests_properties(diskcommander_smoke PROPERTIES TIMEOUT 180)   # a hang backstop
endif()
