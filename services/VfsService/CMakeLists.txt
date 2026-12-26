cmake_minimum_required(VERSION 3.22)

set(CREATION_SUITE_VFS_SERVICE_VERSION "0.0.1" CACHE STRING "Djehuti Suite VFS Service version")
project(CreationSuiteVfsService VERSION ${CREATION_SUITE_VFS_SERVICE_VERSION} LANGUAGES CXX)

include("${CMAKE_CURRENT_SOURCE_DIR}/../../shared/CMake/CreationSuiteBuildSettings.cmake")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT DEFINED JUCE_DIR)
    message(FATAL_ERROR "Set JUCE_DIR to your JUCE root directory before configuring (same JUCE checkout the other Creation apps use).")
endif()

find_package(httplib CONFIG REQUIRED)
find_package(ixwebsocket CONFIG REQUIRED)

if(NOT TARGET juce::juce_core)
    add_subdirectory("${JUCE_DIR}" juce)
endif()
if(NOT TARGET creation_suite_vfs)
    add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../../shared/VFS" CreationSuiteSharedVFS)
endif()
if(NOT TARGET creation_suite_asset_system)
    add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../../shared/AssetSystem" CreationSuiteSharedAssetSystem)
endif()
if(NOT TARGET creation_suite_services)
    add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../../shared/Services" CreationSuiteSharedServices)
endif()

juce_add_console_app(CreationSuiteVfsService
    PRODUCT_NAME "DjehutiSuiteVFSService"
    COMPANY_NAME "LagDaemon Software"
    BUNDLE_ID "com.lagdaemon.creationsuite.vfsservice"
)

juce_generate_juce_header(CreationSuiteVfsService)

target_sources(CreationSuiteVfsService PRIVATE
    Source/Main.cpp
    Source/VfsProjectStore.cpp
)

target_compile_definitions(CreationSuiteVfsService PRIVATE
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    # vcpkg's zlib (pulled in by ixwebsocket for permessage-deflate) would
    # otherwise collide with JUCE's own bundled zlib symbols at link time
    # (both compiled into this target's juce_core.obj) -- tell JUCE to use
    # the external one instead of vendoring its own.
    JUCE_INCLUDE_ZLIB_CODE=0
    JUCE_APPLICATION_NAME_STRING="$<TARGET_PROPERTY:CreationSuiteVfsService,JUCE_PRODUCT_NAME>"
    JUCE_APPLICATION_VERSION_STRING="$<TARGET_PROPERTY:CreationSuiteVfsService,JUCE_VERSION>"
)

# Keep this long-lived local service build predictable on Windows. MSVC's
# /MP fan-out can race its own generated objects and PDBs when other suite
# builds are active; the outer build already requests one worker as well.
if(MSVC)
    target_compile_options(CreationSuiteVfsService PRIVATE /MP1 /FS)
endif()

find_package(ZLIB REQUIRED)

# The zlib this program links, taken from where ZLIB was actually found. (CMAKE_PREFIX_PATH is not that place: its first entry
# can be the LLVM tree, and a copy step that looked there silently staged no DLL.) A static zlib has no DLL to stage.
get_filename_component(CREATION_VFS_ZLIB_PREFIX "${ZLIB_INCLUDE_DIR}" DIRECTORY)
set(CREATION_VFS_ZLIB_DLL_COMMANDS "")
foreach(_dll "${CREATION_VFS_ZLIB_PREFIX}/bin/z.dll" "${CREATION_VFS_ZLIB_PREFIX}/debug/bin/zd.dll")
    if(EXISTS "${_dll}")
        list(APPEND CREATION_VFS_ZLIB_DLL_COMMANDS COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_dll}" "@SHARED_BIN@/")
    endif()
endforeach()

# ORDER MATTERS: zlib and the libraries that use it come BEFORE the suite's own libraries. This program tells JUCE to use the
# external zlib (JUCE_INCLUDE_ZLIB_CODE=0 above), but the suite libraries below were compiled with JUCE's bundled zlib, so
# their copy of juce_core defines a C symbol (inflate) that this program's copy needs from the real zlib. When zlib is a static
# library (the release build) and comes after them, the linker satisfies `inflate` from the suite library's juce_core, pulls
# that whole copy in beside this program's own, and fails with thousands of "already defined" errors (LNK2005). With a
# DLL zlib (a developer build) the symbol is an import and the problem never shows, which is why this only failed in the release
# pipeline. Putting zlib first lets it satisfy `inflate` before the suite libraries are searched.
target_link_libraries(CreationSuiteVfsService PRIVATE
    ixwebsocket::ixwebsocket
    ZLIB::ZLIB
    creation_suite_asset_system
    creation_suite_services
    httplib::httplib
    juce::juce_core
    juce::juce_events
    juce::juce_recommended_config_flags
    juce::juce_recommended_lto_flags
    juce::juce_recommended_warning_flags
)

# Headless check of chunked uploads (real HTTP server around the service's store and routes).
juce_add_console_app(VfsChunkUploadSmoke PRODUCT_NAME "VfsChunkUploadSmoke")
juce_generate_juce_header(VfsChunkUploadSmoke)
target_sources(VfsChunkUploadSmoke PRIVATE Tests/VfsChunkUploadSmoke.cpp Source/VfsProjectStore.cpp)
target_compile_definitions(VfsChunkUploadSmoke PRIVATE
    JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_INCLUDE_ZLIB_CODE=0
    JUCE_APPLICATION_NAME_STRING="VfsChunkUploadSmoke" JUCE_APPLICATION_VERSION_STRING="0.0.1")
if(MSVC)
    target_compile_options(VfsChunkUploadSmoke PRIVATE /MP1 /FS)
endif()
target_link_libraries(VfsChunkUploadSmoke PRIVATE
    creation_suite_asset_system creation_suite_services httplib::httplib ZLIB::ZLIB
    juce::juce_core juce::juce_events juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)

creation_suite_get_shared_bin_dir(CREATION_VFS_SHARED_BIN_DIR)

# Was hardcoded to "codex-<config>-bin" regardless of which agent built it --
# every other suite target uses this same dynamic per-agent helper (see
# CreationSuiteBuildSettings.cmake's creation_suite_get_shared_bin_dir/
# creation_suite_add_shared_bin_copy), which resolves the agent id from the
# checkout's own directory name (CreationSuite-<Agent>). A hardcoded
# destination here meant every agent's build silently overwrote (or, once
# that destination was locked by another agent's running process, failed to
# overwrite) Codex's copy instead of producing its own -- and a client built
# against a *different* agent's already-stale VfsService binary is exactly
# what caused Djehuti Station to hang on startup after the AppData folder
# rename (the client's rebuilt code expected the new folder name; the old
# service binary still assumed the old one).
string(REPLACE "@SHARED_BIN@" "${CREATION_VFS_SHARED_BIN_DIR}" CREATION_VFS_ZLIB_DLL_COMMANDS "${CREATION_VFS_ZLIB_DLL_COMMANDS}")
option(CREATION_VFS_COPY_SHARED_BIN "Copy service into shared runtime directory" ON)
if(CREATION_VFS_COPY_SHARED_BIN)
add_custom_command(TARGET CreationSuiteVfsService POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CREATION_VFS_SHARED_BIN_DIR}"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:CreationSuiteVfsService>" "${CREATION_VFS_SHARED_BIN_DIR}/"
    ${CREATION_VFS_ZLIB_DLL_COMMANDS}
    COMMENT "Copying CreationSuiteVfsService (and its runtime DLLs) to the shared per-agent bin directory"
)

endif()

install(TARGETS CreationSuiteVfsService
    RUNTIME DESTINATION .
)

set_target_properties(CreationSuiteVfsService PROPERTIES OUTPUT_NAME "DjehutiSuiteVfsService")

# Imported zlib packages may be consumed without a vcpkg toolchain. Keep runtime
# DLLs beside these directly built executables; never install or copy a toolchain.
if(WIN32)
    foreach(config DEBUG RELEASE)
        if(ZLIB_LIBRARY_${config})
            get_filename_component(zlib_lib_dir "${ZLIB_LIBRARY_${config}}" DIRECTORY)
            get_filename_component(zlib_config_root "${zlib_lib_dir}" DIRECTORY)
            get_filename_component(zlib_stem "${ZLIB_LIBRARY_${config}}" NAME_WE)
            set(zlib_dll "${zlib_config_root}/bin/${zlib_stem}.dll")
            if(EXISTS "${zlib_dll}")
                foreach(executable CreationSuiteVfsService VfsChunkUploadSmoke)
                    add_custom_command(TARGET ${executable} POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different "${zlib_dll}" "$<TARGET_FILE_DIR:${executable}>/")
                endforeach()
            endif()
        endif()
    endforeach()
endif()
