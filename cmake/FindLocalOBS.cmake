# SPDX-License-Identifier: GPL-2.0-or-later
#[=======================================================================[.rst:
FindLocalOBS
------------

Compile OBS Studio plugins against the OBS Studio installed on this Windows machine.

The OBS Windows installer ships no headers and no import libraries. This module:

1. Locates the installation: ``OBS_INSTALL_DIR`` (cache entry or environment variable), the
   installer's ``HKLM\SOFTWARE\OBS Studio`` registry key, ``%ProgramFiles%\obs-studio``, Steam.
2. Reads the exact version from ``obs.dll`` (override with ``OBS_VERSION_OVERRIDE``).
3. Uses the libobs headers of exactly that obs-studio tag: ``OBS_SOURCE_DIR`` when set,
   otherwise a cached, TLS-verified download into ``OBS_DEPS_CACHE_DIR`` (optionally pinned
   with ``OBS_SOURCE_SHA256``). Headers newer than the DLL are rejected: libobs versions its
   structs by size, and a struct larger than the running libobs knows is refused at runtime.
4. Generates ``obsconfig.h``, which the public headers include but only OBS's build tree has.
5. Synthesizes ``obs.lib`` from the DLL's actual export table (``obs-pe-tool.ps1`` +
   ``lib.exe``), so using an API the installed OBS does not export is a link error instead of
   a plugin that fails to load. It is regenerated whenever ``obs.dll`` changes, and CMake
   re-configures automatically after an OBS update.

Imported target:
  ``OBS::libobs``

Result variables:
  ``LocalOBS_FOUND``, ``LocalOBS_VERSION`` (``MAJOR.MINOR.PATCH``), ``LocalOBS_VERSION_TAG``
  (e.g. ``32.2.2`` or ``32.1.0-rc1``), ``LocalOBS_INSTALL_DIR``, ``LocalOBS_BIN_DIR``,
  ``LocalOBS_EXECUTABLE``, ``LocalOBS_SOURCE_DIR``, ``LocalOBS_IMPLIB``
#]=======================================================================]

include(FindPackageHandleStandardArgs)
include("${CMAKE_CURRENT_LIST_DIR}/LocalOBSHelpers.cmake")

set(OBS_INSTALL_DIR "" CACHE PATH "OBS Studio installation root (empty: auto-detect)")
set(OBS_SOURCE_DIR "" CACHE PATH
  "obs-studio source tree providing the libobs headers (empty: download the tag matching obs.dll)")
set(OBS_SOURCE_SHA256 "" CACHE STRING "Optional SHA-256 pin for the downloaded obs-studio source archive")
set(OBS_VERSION_OVERRIDE "" CACHE STRING "obs-studio tag to use instead of the version read from obs.dll")
set(OBS_DEPS_CACHE_DIR "${PROJECT_SOURCE_DIR}/.deps" CACHE PATH "Download cache for obs-studio sources")
mark_as_advanced(OBS_SOURCE_SHA256 OBS_VERSION_OVERRIDE OBS_DEPS_CACHE_DIR)

set(LocalOBS_VERSION "")
set(LocalOBS_VERSION_TAG "")
set(LocalOBS_SOURCE_DIR "")
set(LocalOBS_IMPLIB "")
set(_local_obs_reason "")

if(NOT CMAKE_HOST_WIN32 OR NOT WIN32)
  set(LocalOBS_INSTALL_DIR "LocalOBS_INSTALL_DIR-NOTFOUND")
  set(_local_obs_reason "FindLocalOBS supports Windows hosts and targets only.")
else()
  local_obs_locate_install(LocalOBS_INSTALL_DIR)
  if(NOT LocalOBS_INSTALL_DIR)
    set(_local_obs_reason "No OBS Studio installation found; install OBS Studio or set OBS_INSTALL_DIR.")
  endif()
endif()

if(LocalOBS_INSTALL_DIR)
  set(LocalOBS_BIN_DIR "${LocalOBS_INSTALL_DIR}/bin/64bit")
  set(LocalOBS_DLL "${LocalOBS_BIN_DIR}/obs.dll")
  set(LocalOBS_EXECUTABLE "${LocalOBS_BIN_DIR}/obs64.exe")

  if(OBS_VERSION_OVERRIDE)
    set(LocalOBS_VERSION_TAG "${OBS_VERSION_OVERRIDE}")
  else()
    local_obs_query_version("${LocalOBS_DLL}" LocalOBS_VERSION_TAG)
  endif()
  if(NOT LocalOBS_VERSION_TAG MATCHES "^([0-9]+)\\.([0-9]+)\\.([0-9]+)")
    message(FATAL_ERROR "Cannot interpret OBS version '${LocalOBS_VERSION_TAG}'; set OBS_VERSION_OVERRIDE.")
  endif()
  set(LocalOBS_VERSION "${CMAKE_MATCH_1}.${CMAKE_MATCH_2}.${CMAKE_MATCH_3}")

  if(LocalOBS_FIND_VERSION AND LocalOBS_VERSION VERSION_LESS LocalOBS_FIND_VERSION)
    set(_local_obs_reason
      "Installed OBS Studio ${LocalOBS_VERSION_TAG} is older than the required ${LocalOBS_FIND_VERSION}.")
  else()
    # --- libobs headers ------------------------------------------------------------------------
    if(OBS_SOURCE_DIR)
      file(TO_CMAKE_PATH "${OBS_SOURCE_DIR}" LocalOBS_SOURCE_DIR)
    else()
      local_obs_fetch_sources("${LocalOBS_VERSION_TAG}" "${OBS_DEPS_CACHE_DIR}" LocalOBS_SOURCE_DIR)
    endif()
    if(NOT EXISTS "${LocalOBS_SOURCE_DIR}/libobs/obs-module.h")
      message(FATAL_ERROR "'${LocalOBS_SOURCE_DIR}' does not contain libobs/obs-module.h.")
    endif()

    local_obs_header_version("${LocalOBS_SOURCE_DIR}" _local_obs_header_version)
    if(_local_obs_header_version VERSION_GREATER LocalOBS_VERSION)
      message(FATAL_ERROR "libobs headers (${_local_obs_header_version}) are newer than the installed "
        "obs.dll (${LocalOBS_VERSION}). Point OBS_SOURCE_DIR at an obs-studio ${LocalOBS_VERSION_TAG} tree.")
    elseif(_local_obs_header_version VERSION_LESS LocalOBS_VERSION)
      message(WARNING "Compiling against libobs ${_local_obs_header_version} headers for an installed "
        "OBS ${LocalOBS_VERSION}; the plugin will be limited to the older API.")
    endif()

    set(_local_obs_sdk "${CMAKE_BINARY_DIR}/local-obs")
    local_obs_generate_config_header("${LocalOBS_SOURCE_DIR}" "${LocalOBS_VERSION_TAG}" "${_local_obs_sdk}/include")

    # --- obs.lib from the DLL's export table -------------------------------------------------
    set(_local_obs_def "${_local_obs_sdk}/obs.def")
    set(LocalOBS_IMPLIB "${_local_obs_sdk}/obs.lib")
    set(_local_obs_stamp "${_local_obs_sdk}/obs.lib.stamp")

    get_property(_local_obs_tool GLOBAL PROPERTY LOCAL_OBS_PE_TOOL)
    file(SIZE "${LocalOBS_DLL}" _local_obs_dll_size)
    file(TIMESTAMP "${LocalOBS_DLL}" _local_obs_dll_mtime "%Y%m%dT%H%M%S" UTC)
    file(TIMESTAMP "${_local_obs_tool}" _local_obs_tool_mtime "%Y%m%dT%H%M%S" UTC)
    string(CONCAT _local_obs_key
      "dll=${LocalOBS_DLL}\nsize=${_local_obs_dll_size}\nmtime=${_local_obs_dll_mtime}\n"
      "tool=${_local_obs_tool_mtime}\nlib=${CMAKE_AR}\n")

    set(_local_obs_cached_key "")
    if(EXISTS "${_local_obs_stamp}" AND EXISTS "${LocalOBS_IMPLIB}")
      file(READ "${_local_obs_stamp}" _local_obs_cached_key)
    endif()

    if(NOT _local_obs_cached_key STREQUAL _local_obs_key)
      get_filename_component(_local_obs_ar_name "${CMAKE_AR}" NAME_WE)
      string(TOLOWER "${_local_obs_ar_name}" _local_obs_ar_name)
      if(NOT EXISTS "${CMAKE_AR}" OR NOT _local_obs_ar_name MATCHES "^(lib|llvm-lib)$")
        message(FATAL_ERROR "An MSVC-compatible librarian (lib.exe or llvm-lib.exe) is required to create "
          "obs.lib, but CMAKE_AR is '${CMAKE_AR}'. Configure with the Visual Studio generator.")
      endif()

      local_obs_write_def("${LocalOBS_DLL}" "${_local_obs_def}" _local_obs_machine _local_obs_exports)
      if(CMAKE_CXX_COMPILER_ARCHITECTURE_ID)
        string(TOUPPER "${CMAKE_CXX_COMPILER_ARCHITECTURE_ID}" _local_obs_target_arch)
        string(TOUPPER "${_local_obs_machine}" _local_obs_dll_arch)
        if(NOT _local_obs_target_arch STREQUAL _local_obs_dll_arch)
          message(FATAL_ERROR "The installed obs.dll is ${_local_obs_machine} but the compiler targets "
            "${CMAKE_CXX_COMPILER_ARCHITECTURE_ID}. Use a matching architecture (-A ${_local_obs_machine}).")
        endif()
      endif()

      execute_process(
        COMMAND "${CMAKE_AR}" /NOLOGO "/MACHINE:${_local_obs_machine}"
                "/DEF:${_local_obs_def}" "/OUT:${LocalOBS_IMPLIB}"
        RESULT_VARIABLE _local_obs_result
        OUTPUT_VARIABLE _local_obs_output
        ERROR_VARIABLE _local_obs_output)
      if(NOT _local_obs_result EQUAL 0 OR NOT EXISTS "${LocalOBS_IMPLIB}")
        message(FATAL_ERROR "Creating ${LocalOBS_IMPLIB} failed (${_local_obs_result}):\n${_local_obs_output}")
      endif()
      file(WRITE "${_local_obs_stamp}" "${_local_obs_key}")
      message(STATUS "Generated obs.lib from ${_local_obs_exports} obs.dll exports (${_local_obs_machine})")
    endif()

    # Re-run configuration (version probe, headers, import library) whenever OBS is updated.
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${LocalOBS_DLL}")

    if(NOT TARGET OBS::libobs)
      add_library(OBS::libobs SHARED IMPORTED)
      # Imported include directories are consumed as SYSTEM (/external:I), keeping libobs's
      # own warnings out of the plugin's /W4 /WX build.
      set_target_properties(OBS::libobs PROPERTIES
        IMPORTED_LOCATION "${LocalOBS_DLL}"
        IMPORTED_IMPLIB "${LocalOBS_IMPLIB}"
        INTERFACE_INCLUDE_DIRECTORIES "${LocalOBS_SOURCE_DIR}/libobs;${_local_obs_sdk}/include")
    endif()
  endif()
endif()

find_package_handle_standard_args(LocalOBS
  REQUIRED_VARS LocalOBS_INSTALL_DIR LocalOBS_SOURCE_DIR LocalOBS_IMPLIB
  VERSION_VAR LocalOBS_VERSION
  REASON_FAILURE_MESSAGE "${_local_obs_reason}")

unset(_local_obs_reason)
unset(_local_obs_sdk)
unset(_local_obs_def)
unset(_local_obs_stamp)
unset(_local_obs_tool)
unset(_local_obs_key)
unset(_local_obs_cached_key)
unset(_local_obs_header_version)
