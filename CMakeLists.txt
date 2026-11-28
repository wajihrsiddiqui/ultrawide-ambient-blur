# SPDX-License-Identifier: GPL-2.0-or-later
cmake_minimum_required(VERSION 3.26...4.5)

project(ambient-edge-blur
  VERSION 1.0.0
  DESCRIPTION "Ambient edge blur and SDR-to-HDR inverse tone mapping filters for OBS Studio"
  HOMEPAGE_URL "https://github.com/wajihrsiddiqui/ultrawide-ambient-blur"
  LANGUAGES CXX)

set(AEB_DISPLAY_NAME "Ambient Edge Blur")

# -----------------------------------------------------------------------------------------------
# Toolchain requirements
# -----------------------------------------------------------------------------------------------
if(NOT WIN32 OR NOT MSVC)
  message(FATAL_ERROR
    "${PROJECT_NAME} targets Windows with an MSVC-compatible toolchain (Visual Studio 2022 or 2026, "
    "workload 'Desktop development with C++'). Detected: ${CMAKE_SYSTEM_NAME} / ${CMAKE_CXX_COMPILER_ID}.")
endif()
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
  message(FATAL_ERROR "OBS Studio is 64-bit only; configure with -A x64 or use a preset from CMakePresets.json.")
endif()

option(AEB_WARNINGS_AS_ERRORS "Treat compiler warnings in plugin sources as errors" ON)
option(AEB_BUILD_TESTS "Build the unit tests and the headless libobs integration test" ON)

# -----------------------------------------------------------------------------------------------
# libobs, taken from the OBS Studio installed on this machine (see cmake/FindLocalOBS.cmake).
# 30.1 is the first release exporting every API the filters use (obs_sceneitem_get_bounds_crop).
# -----------------------------------------------------------------------------------------------
list(APPEND CMAKE_MODULE_PATH "${PROJECT_SOURCE_DIR}/cmake")
find_package(LocalOBS 30.1 REQUIRED)

# Compiler/linker policy shared by the plugin and its tests.
function(aeb_apply_build_policy target)
  target_compile_features(${target} PRIVATE cxx_std_20)
  set_target_properties(${target} PROPERTIES
    CXX_EXTENSIONS OFF
    # /Zi in every configuration: Release binaries ship with matching PDBs for crash triage.
    MSVC_DEBUG_INFORMATION_FORMAT ProgramDatabase)
  target_compile_definitions(${target} PRIVATE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    UNICODE
    _UNICODE
    # OBS uses the system-wide msvcp140.dll; keep std::mutex ABI-compatible with older runtimes.
    _DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR)
  target_compile_options(${target} PRIVATE
    /W4
    /permissive-
    /Zc:__cplusplus
    /utf-8
    /guard:cf
    "$<$<CXX_COMPILER_ID:MSVC>:/MP;/Zc:inline;/Zc:throwingNew>"
    "$<$<BOOL:${AEB_WARNINGS_AS_ERRORS}>:/WX>"
    "$<$<NOT:$<CONFIG:Debug>>:/Gy;$<$<CXX_COMPILER_ID:MSVC>:/Gw>>")
  target_link_options(${target} PRIVATE
    /DEBUG:FULL
    /INCREMENTAL:NO
    /guard:cf
    /CETCOMPAT
    "$<$<NOT:$<CONFIG:Debug>>:/OPT:REF;/OPT:ICF>")
endfunction()

# -----------------------------------------------------------------------------------------------
# Plugin module
# -----------------------------------------------------------------------------------------------
add_library(${PROJECT_NAME} MODULE)

target_sources(${PROJECT_NAME} PRIVATE
  src/plugin-main.cpp
  src/plugin-support.hpp
  src/obs-raii.hpp
  src/ambient-edge-blur-filter.cpp
  src/ambient-edge-blur-filter.hpp
  src/item-geometry.hpp
  src/kawase-plan.hpp
  src/sdr-to-hdr-filter.cpp
  src/sdr-to-hdr-filter.hpp
  src/tonemap-math.hpp)

# Runtime data. Listed explicitly so it appears in the IDE and is re-staged when edited.
set(AEB_DATA_FILES
  data/effects/ambient-edge-blur.effect
  data/effects/sdr-to-hdr.effect
  data/locale/en-US.ini)
target_sources(${PROJECT_NAME} PRIVATE ${AEB_DATA_FILES})
set_source_files_properties(${AEB_DATA_FILES} PROPERTIES HEADER_FILE_ONLY TRUE)
source_group(TREE "${PROJECT_SOURCE_DIR}" FILES ${AEB_DATA_FILES})

# Generated build-configuration header and Win32 VERSIONINFO resource.
set(AEB_GENERATED_DIR "${PROJECT_BINARY_DIR}/generated")
configure_file(cmake/plugin-config.hpp.in "${AEB_GENERATED_DIR}/plugin-config.hpp" @ONLY)
configure_file(cmake/plugin.rc.in "${AEB_GENERATED_DIR}/plugin.rc" @ONLY)
target_sources(${PROJECT_NAME} PRIVATE
  "${AEB_GENERATED_DIR}/plugin-config.hpp"
  "${AEB_GENERATED_DIR}/plugin.rc")

target_include_directories(${PROJECT_NAME} PRIVATE src "${AEB_GENERATED_DIR}")
target_link_libraries(${PROJECT_NAME} PRIVATE OBS::libobs dxgi) # dxgi: HDR display detection for the presets
aeb_apply_build_policy(${PROJECT_NAME})
set_target_properties(${PROJECT_NAME} PROPERTIES PREFIX "")

# -----------------------------------------------------------------------------------------------
# Plugin layout. OBS 33 introduced "modern" third-party plugins and loads the older layout as
# "legacy" (still supported, but scheduled for removal):
#   modern (OBS >= 33)  <root>/<module>/<module>.dll            <root>/<module>/data/
#   legacy (OBS <  33)  <root>/<module>/bin/64bit/<module>.dll  <root>/<module>/data/
# libobs refuses plugins compiled against a newer libobs, so the layout follows the installed OBS.
# <root> is %ProgramData%\obs-studio\plugins once installed. During development it is the build's
# run directory, and Visual Studio's F5 starts the installed obs64.exe with this build through
# OBS_PLUGINS_PATH (OBS 33+; OBS 32 used OBS_PLUGINS_PATH + OBS_PLUGINS_DATA_PATH instead).
# -----------------------------------------------------------------------------------------------
set(AEB_RUNDIR "${PROJECT_BINARY_DIR}/rundir")
if(LocalOBS_VERSION VERSION_GREATER_EQUAL 33.0)
  set(AEB_PLUGIN_LAYOUT modern)
  set(AEB_INSTALL_BIN_DIR "${PROJECT_NAME}")
  set(AEB_RUN_BIN_DIR "${AEB_RUNDIR}/$<CONFIG>/${PROJECT_NAME}")
  set(AEB_RUN_DATA_DIR "${AEB_RUNDIR}/$<CONFIG>/${PROJECT_NAME}/data")
  set(AEB_DEBUGGER_ENVIRONMENT "OBS_PLUGINS_PATH=${AEB_RUNDIR}/$(Configuration)")
else()
  set(AEB_PLUGIN_LAYOUT legacy)
  set(AEB_INSTALL_BIN_DIR "${PROJECT_NAME}/bin/64bit")
  set(AEB_RUN_BIN_DIR "${AEB_RUNDIR}/$<CONFIG>/bin/64bit")
  set(AEB_RUN_DATA_DIR "${AEB_RUNDIR}/$<CONFIG>/data/${PROJECT_NAME}")
  set(AEB_DEBUGGER_ENVIRONMENT
    "OBS_PLUGINS_PATH=${AEB_RUNDIR}/$(Configuration)/bin/64bit\nOBS_PLUGINS_DATA_PATH=${AEB_RUNDIR}/$(Configuration)/data")
endif()

set_target_properties(${PROJECT_NAME} PROPERTIES LIBRARY_OUTPUT_DIRECTORY "${AEB_RUN_BIN_DIR}")

# Plugin Manager metadata: OBS 33+ reads <module>/data/manifest.json (older versions ignore it).
set(AEB_MANIFEST "${AEB_GENERATED_DIR}/manifest.json")
configure_file(cmake/manifest.json.in "${AEB_MANIFEST}" @ONLY)

# Stage the data on every build (copies only what changed), so shader edits are picked up even
# when no C++ needs recompiling. The plugin depends on it, so building the plugin alone suffices.
add_custom_target(${PROJECT_NAME}-data
  COMMAND "${CMAKE_COMMAND}" -E copy_directory_if_different "${PROJECT_SOURCE_DIR}/data" "${AEB_RUN_DATA_DIR}"
  COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${AEB_MANIFEST}" "${AEB_RUN_DATA_DIR}/manifest.json"
  COMMENT "Staging ${PROJECT_NAME} data (${AEB_PLUGIN_LAYOUT} layout)"
  VERBATIM)
add_dependencies(${PROJECT_NAME} ${PROJECT_NAME}-data)

set_target_properties(${PROJECT_NAME} PROPERTIES
  VS_DEBUGGER_COMMAND "${LocalOBS_EXECUTABLE}"
  VS_DEBUGGER_WORKING_DIRECTORY "${LocalOBS_BIN_DIR}"
  VS_DEBUGGER_COMMAND_ARGUMENTS "--verbose"
  VS_DEBUGGER_ENVIRONMENT "${AEB_DEBUGGER_ENVIRONMENT}")
set_property(DIRECTORY PROPERTY VS_STARTUP_PROJECT ${PROJECT_NAME})

# -----------------------------------------------------------------------------------------------
# Tests
# -----------------------------------------------------------------------------------------------
if(AEB_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()

# -----------------------------------------------------------------------------------------------
# Installation into %ProgramData%\obs-studio\plugins (no administrator rights or Program Files
# writes needed), in the plugin layout chosen above.
# -----------------------------------------------------------------------------------------------
if(CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT)
  file(TO_CMAKE_PATH "$ENV{ProgramData}/obs-studio/plugins" _aeb_install_prefix)
  set(CMAKE_INSTALL_PREFIX "${_aeb_install_prefix}" CACHE PATH
    "OBS plugin root; the plugin installs to <prefix>/${PROJECT_NAME}" FORCE)
endif()

install(TARGETS ${PROJECT_NAME} LIBRARY DESTINATION "${AEB_INSTALL_BIN_DIR}" COMPONENT plugin)
install(FILES "$<TARGET_PDB_FILE:${PROJECT_NAME}>" DESTINATION "${AEB_INSTALL_BIN_DIR}" COMPONENT plugin)
install(DIRECTORY data/ DESTINATION "${PROJECT_NAME}/data" COMPONENT plugin)
install(FILES "${AEB_MANIFEST}" DESTINATION "${PROJECT_NAME}/data" COMPONENT plugin)

# Shipped next to the plugin: the license (GPL binaries travel with it) and a short install note. A plugin built
# against libobs X.Y loads in OBS X.Y and newer, so the note names the version this build was made with.
string(REGEX MATCH "^[0-9]+\\.[0-9]+" AEB_MIN_OBS_VERSION "${LocalOBS_VERSION}")
configure_file(packaging/README.txt.in "${CMAKE_CURRENT_BINARY_DIR}/package/README.txt" @ONLY NEWLINE_STYLE CRLF)
install(FILES LICENSE "${CMAKE_CURRENT_BINARY_DIR}/package/README.txt" DESTINATION "${PROJECT_NAME}"
  COMPONENT plugin)

# Redistributable archive: extract into %ProgramData%\obs-studio\plugins\.
set(CPACK_GENERATOR ZIP)
set(CPACK_PACKAGE_FILE_NAME "${PROJECT_NAME}-${PROJECT_VERSION}-windows-x64")
set(CPACK_INCLUDE_TOPLEVEL_DIRECTORY OFF)
include(CPack)

message(STATUS "${PROJECT_NAME} ${PROJECT_VERSION}: building against libobs ${LocalOBS_VERSION_TAG} (${LocalOBS_INSTALL_DIR})")
message(STATUS "  layout    : ${AEB_PLUGIN_LAYOUT} (${AEB_INSTALL_BIN_DIR}/${PROJECT_NAME}.dll)")
message(STATUS "  dev rundir: ${AEB_RUNDIR}")
message(STATUS "  install   : ${CMAKE_INSTALL_PREFIX}/${PROJECT_NAME}")
