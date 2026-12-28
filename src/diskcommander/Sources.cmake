# Source inventory for embedding Disk Commander. Entries are relative to the
# including CMake directory so the same lists also work with POM2 layer checks.
file(RELATIVE_PATH _dc_dir "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_LIST_DIR}")
if(_dc_dir STREQUAL "")
    set(_dc_dir ".")
endif()
set(DISKCOMMANDER_CATALOG_SOURCES
    ${_dc_dir}/DiskCatalog.cpp
    ${_dc_dir}/CaptureBlocks.cpp
    ${_dc_dir}/LegacyCatalog.cpp
    ${_dc_dir}/ArchiveCatalog.cpp
    ${_dc_dir}/PartitionTable.cpp
)
set(DISKCOMMANDER_FRONTEND_SOURCES
    ${_dc_dir}/DiskCommander_ImGui.cpp
    ${_dc_dir}/CommanderPreview.cpp
    ${_dc_dir}/CatalogOpenJob.cpp
    ${_dc_dir}/DiskCommander.cpp
    ${_dc_dir}/CommanderTransfer.cpp
    ${_dc_dir}/CommanderMenu.cpp
    ${_dc_dir}/CommanderTools.cpp
    ${_dc_dir}/CommanderDosTools.cpp
    ${_dc_dir}/CommanderDialogParts.cpp
    ${_dc_dir}/DosDiskTools.cpp
    ${_dc_dir}/CommanderNested.cpp
    ${_dc_dir}/CommanderExport.cpp
    ${_dc_dir}/PreviewExport.cpp
    ${_dc_dir}/CatalogTune.cpp
    ${_dc_dir}/DiskFileImport.cpp
    ${_dc_dir}/FlatVolume.cpp
    ${_dc_dir}/DiskFilePreview.cpp
    ${_dc_dir}/LegacyDocuments.cpp
    ${_dc_dir}/GraphicPreview.cpp
    ${_dc_dir}/WordProcessorPreview.cpp
    ${_dc_dir}/VisiCalcPreview.cpp
    ${_dc_dir}/TextPreview.cpp
    ${_dc_dir}/GuestGraphics.cpp
    ${_dc_dir}/AuthoredGraphics.cpp
    ${_dc_dir}/GlyphPreview.cpp
    ${_dc_dir}/ClassicDocuments.cpp
    ${_dc_dir}/AppleScreenPreview.cpp
)
unset(_dc_dir)
