# SPDX-License-Identifier: GPL-2.0-or-later
# Helpers for compiling OBS Studio plugins against the binary OBS installation on a Windows
# machine. OBS's Windows installer ships no headers and no import libraries, so these helpers:
#
#   * locate the installation,
#   * read the exact version from obs.dll's version resource,
#   * obtain the libobs headers for exactly that obs-studio tag, and
#   * describe obs.dll's real export table as a .def file (turned into obs.lib by lib.exe).
#
# Every function here also works in script mode (cmake -P) so discovery can be exercised
# without a compiler. FindLocalOBS.cmake composes them into the OBS::libobs imported target.

include_guard(GLOBAL)

set_property(GLOBAL PROPERTY LOCAL_OBS_PE_TOOL "${CMAKE_CURRENT_LIST_DIR}/obs-pe-tool.ps1")

# local_obs_find_powershell(<out-var>)
#   Windows PowerShell 5.1 ships with every supported Windows version; pwsh is accepted too.
function(local_obs_find_powershell out_var)
  if(NOT LOCAL_OBS_POWERSHELL)
    find_program(LOCAL_OBS_POWERSHELL
      NAMES powershell pwsh
      HINTS "$ENV{SystemRoot}/System32/WindowsPowerShell/v1.0"
      DOC "PowerShell used to inspect the installed obs.dll")
  endif()
  if(NOT LOCAL_OBS_POWERSHELL)
    message(FATAL_ERROR "PowerShell was not found; it is required to inspect the installed obs.dll.")
  endif()
  set(${out_var} "${LOCAL_OBS_POWERSHELL}" PARENT_SCOPE)
endfunction()

# _local_obs_run_tool(<out-var> <tool-args>...)
#   Runs obs-pe-tool.ps1 and fails configuration with its diagnostics if it does not succeed.
function(_local_obs_run_tool out_var)
  local_obs_find_powershell(powershell)
  get_property(tool GLOBAL PROPERTY LOCAL_OBS_PE_TOOL)
  execute_process(
    COMMAND "${powershell}" -NoLogo -NoProfile -NonInteractive -ExecutionPolicy Bypass
            -File "${tool}" ${ARGN}
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output
    ERROR_VARIABLE diagnostics
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_STRIP_TRAILING_WHITESPACE)
  if(NOT result EQUAL 0)
    message(FATAL_ERROR "obs-pe-tool.ps1 ${ARGN} failed (exit code ${result}):\n${diagnostics}\n${output}")
  endif()
  if(diagnostics)
    message(WARNING "obs-pe-tool.ps1: ${diagnostics}")
  endif()
  set(${out_var} "${output}" PARENT_SCOPE)
endfunction()

# local_obs_locate_install(<out-var>)
#   Resolution order:
#     1. OBS_INSTALL_DIR (CMake variable/cache entry), then ENV{OBS_INSTALL_DIR}: authoritative,
#        configuration fails if it does not contain bin/64bit/obs.dll.
#     2. The default value of HKLM\SOFTWARE\OBS Studio (written by the official installer).
#     3. %ProgramW6432%\obs-studio and %ProgramFiles%\obs-studio.
#     4. The Steam library at HKCU\Software\Valve\Steam -> SteamPath.
#   Sets <out-var> to the installation root, or to <out-var>-NOTFOUND.
function(local_obs_locate_install out_var)
  set(explicit "")
  if(OBS_INSTALL_DIR)
    set(explicit "${OBS_INSTALL_DIR}")
  elseif(NOT "$ENV{OBS_INSTALL_DIR}" STREQUAL "")
    set(explicit "$ENV{OBS_INSTALL_DIR}")
  endif()

  if(explicit)
    file(TO_CMAKE_PATH "${explicit}" root)
    if(NOT EXISTS "${root}/bin/64bit/obs.dll")
      message(FATAL_ERROR "OBS_INSTALL_DIR='${root}' does not contain bin/64bit/obs.dll.")
    endif()
    set(${out_var} "${root}" PARENT_SCOPE)
    return()
  endif()

  set(candidates "")
  cmake_host_system_information(RESULT registry_root
    QUERY WINDOWS_REGISTRY "HKLM/SOFTWARE/OBS Studio" VIEW 64
    ERROR_VARIABLE registry_error)
  if(registry_root)
    list(APPEND candidates "${registry_root}")
  endif()
  foreach(program_files IN ITEMS "$ENV{ProgramW6432}" "$ENV{ProgramFiles}")
    if(program_files)
      list(APPEND candidates "${program_files}/obs-studio")
    endif()
  endforeach()
  cmake_host_system_information(RESULT steam_root
    QUERY WINDOWS_REGISTRY "HKCU/Software/Valve/Steam" VALUE "SteamPath"
    ERROR_VARIABLE steam_error)
  if(steam_root)
    list(APPEND candidates "${steam_root}/steamapps/common/OBS Studio")
  endif()

  foreach(candidate IN LISTS candidates)
    file(TO_CMAKE_PATH "${candidate}" root)
    if(EXISTS "${root}/bin/64bit/obs.dll")
      set(${out_var} "${root}" PARENT_SCOPE)
      return()
    endif()
  endforeach()
  set(${out_var} "${out_var}-NOTFOUND" PARENT_SCOPE)
endfunction()

# local_obs_query_version(<path/to/obs.dll> <out-var>)
#   Reads the DLL's ProductVersion, e.g. "32.2.2" or "32.1.0-rc1". This string is also the
#   obs-studio git tag the headers are taken from.
function(local_obs_query_version dll out_var)
  _local_obs_run_tool(output -Mode Version -Dll "${dll}")
  if(NOT output MATCHES "version=([^\r\n]+)")
    message(FATAL_ERROR "Unexpected obs-pe-tool.ps1 output while reading the version of ${dll}:\n${output}")
  endif()
  set(${out_var} "${CMAKE_MATCH_1}" PARENT_SCOPE)
endfunction()

# local_obs_write_def(<path/to/obs.dll> <out.def> <out-machine-var> <out-export-count-var>)
#   Writes a module-definition file describing the DLL's export table and reports the image's
#   machine type ("x64", "ARM64", ...).
function(local_obs_write_def dll def_file machine_var count_var)
  _local_obs_run_tool(output -Mode Def -Dll "${dll}" -Out "${def_file}")
  if(NOT output MATCHES "(^|\n)machine=([A-Za-z0-9]+)")
    message(FATAL_ERROR "Unexpected obs-pe-tool.ps1 output while reading the exports of ${dll}:\n${output}")
  endif()
  set(machine "${CMAKE_MATCH_2}")
  if(NOT output MATCHES "(^|\n)exports=([0-9]+)")
    message(FATAL_ERROR "Unexpected obs-pe-tool.ps1 output while reading the exports of ${dll}:\n${output}")
  endif()
  set(count "${CMAKE_MATCH_2}")
  if(count LESS 100)
    message(FATAL_ERROR "${dll} exports only ${count} symbols; this does not look like libobs.")
  endif()
  set(${machine_var} "${machine}" PARENT_SCOPE)
  set(${count_var} "${count}" PARENT_SCOPE)
endfunction()

# local_obs_header_version(<obs-studio-source-dir> <out-var>)
#   Reads LIBOBS_API_{MAJOR,MINOR,PATCH}_VER from libobs/obs-config.h -> "MAJOR.MINOR.PATCH".
function(local_obs_header_version source_dir out_var)
  set(config_header "${source_dir}/libobs/obs-config.h")
  if(NOT EXISTS "${config_header}")
    message(FATAL_ERROR "'${source_dir}' is not an obs-studio source tree (libobs/obs-config.h is missing).")
  endif()
  file(STRINGS "${config_header}" defines
    REGEX "^[ \t]*#[ \t]*define[ \t]+LIBOBS_API_(MAJOR|MINOR|PATCH)_VER[ \t]+[0-9]+")
  set(parts "")
  foreach(part IN ITEMS MAJOR MINOR PATCH)
    if(NOT defines MATCHES "LIBOBS_API_${part}_VER[ \t]+([0-9]+)")
      message(FATAL_ERROR "Could not parse LIBOBS_API_${part}_VER from ${config_header}.")
    endif()
    list(APPEND parts "${CMAKE_MATCH_1}")
  endforeach()
  list(JOIN parts "." version)
  set(${out_var} "${version}" PARENT_SCOPE)
endfunction()

# local_obs_generate_config_header(<obs-studio-source-dir> <tag> <out-include-dir>)
#   libobs/obs-config.h (included by obs.h) includes "obsconfig.h", which only exists in an OBS
#   build tree. Generate it from the tag's own obsconfig.h.in with the values the official
#   Windows build uses (cmake/windows/defaults.cmake, cmake/common/versionconfig.cmake).
#   Runs in function scope so variables from the calling project cannot leak into it.
function(local_obs_generate_config_header source_dir tag include_dir)
  set(template "${source_dir}/libobs/obsconfig.h.in")
  if(NOT EXISTS "${template}")
    message(FATAL_ERROR "${template} not found; cannot generate obsconfig.h.")
  endif()

  set(OBS_DATA_PATH "../../data")
  set(OBS_PLUGIN_PATH "../../obs-plugins/64bit")
  set(OBS_PLUGIN_DESTINATION "obs-plugins/64bit")
  set(OBS_INSTALL_PREFIX "")
  foreach(linux_only IN ITEMS GIO_FOUND PULSEAUDIO_FOUND XCB_XINPUT_FOUND ENABLE_WAYLAND)
    set(${linux_only} OFF)
  endforeach()

  set(OBS_RELEASE_CANDIDATE 0)
  set(OBS_BETA 0)
  if(tag MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+-rc([0-9]+)")
    set(OBS_RELEASE_CANDIDATE "${CMAKE_MATCH_1}")
  elseif(tag MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+-beta([0-9]+)")
    set(OBS_BETA "${CMAKE_MATCH_1}")
  endif()

  configure_file("${template}" "${include_dir}/obsconfig.h" @ONLY)
endfunction()

# local_obs_fetch_sources(<tag> <cache-dir> <out-var>)
#   Ensures <cache-dir>/obs-studio-<tag>/libobs exists, downloading the tagged source archive
#   from github.com/obsproject/obs-studio over verified TLS when needed. Only libobs/ is
#   extracted. Optional pin: OBS_SOURCE_SHA256. Concurrent configures are serialized with a
#   file lock and the cache entry is only published (stamped) after a complete extraction.
function(local_obs_fetch_sources tag cache_dir out_var)
  if(NOT tag MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+(-[A-Za-z0-9.]+)?$")
    message(FATAL_ERROR "Refusing to download obs-studio for malformed tag '${tag}'. Set OBS_VERSION_OVERRIDE or OBS_SOURCE_DIR.")
  endif()

  file(TO_CMAKE_PATH "${cache_dir}" cache_dir)
  set(destination "${cache_dir}/obs-studio-${tag}")
  set(stamp "${destination}/.download-complete")
  if(EXISTS "${stamp}")
    set(${out_var} "${destination}" PARENT_SCOPE)
    return()
  endif()

  file(MAKE_DIRECTORY "${cache_dir}")
  set(lock_file "${cache_dir}/obs-studio-${tag}.lock")
  file(LOCK "${lock_file}" GUARD FUNCTION TIMEOUT 900 RESULT_VARIABLE lock_result)
  if(NOT lock_result EQUAL 0)
    message(FATAL_ERROR "Could not acquire ${lock_file}: ${lock_result}")
  endif()

  # Another configure may have populated the cache while this one waited for the lock.
  if(NOT EXISTS "${stamp}")
    set(url "https://github.com/obsproject/obs-studio/archive/refs/tags/${tag}.tar.gz")
    set(archive "${cache_dir}/obs-studio-${tag}.tar.gz.part")
    set(staging "${cache_dir}/.staging-obs-studio-${tag}")

    set(download_args TLS_VERIFY ON INACTIVITY_TIMEOUT 60 TIMEOUT 1800 STATUS download_status)
    if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.30)
      list(APPEND download_args TLS_VERSION 1.2)
    endif()
    if(OBS_SOURCE_SHA256)
      list(APPEND download_args EXPECTED_HASH "SHA256=${OBS_SOURCE_SHA256}")
    endif()

    message(STATUS "Downloading libobs ${tag} headers from ${url}")
    file(REMOVE "${archive}")
    file(DOWNLOAD "${url}" "${archive}" ${download_args})
    list(GET download_status 0 status_code)
    list(GET download_status 1 status_text)
    if(NOT status_code EQUAL 0)
      file(REMOVE "${archive}")
      message(FATAL_ERROR "Downloading ${url} failed: ${status_text} (${status_code}).\n"
        "To configure offline, set OBS_SOURCE_DIR to an obs-studio ${tag} source tree.")
    endif()
    file(SHA256 "${archive}" archive_sha256)

    file(REMOVE_RECURSE "${staging}" "${destination}")
    file(ARCHIVE_EXTRACT INPUT "${archive}" DESTINATION "${staging}" PATTERNS "obs-studio-${tag}/libobs")
    if(NOT EXISTS "${staging}/obs-studio-${tag}/libobs/obs-module.h")
      file(REMOVE_RECURSE "${staging}")
      file(REMOVE "${archive}")
      message(FATAL_ERROR "Unexpected archive layout from ${url}: libobs/obs-module.h is missing.")
    endif()

    file(RENAME "${staging}/obs-studio-${tag}" "${destination}")
    file(REMOVE_RECURSE "${staging}")
    file(REMOVE "${archive}")
    file(WRITE "${stamp}" "url=${url}\nsha256=${archive_sha256}\n")
    message(STATUS "Cached libobs ${tag} headers in ${destination}")
    message(STATUS "  archive sha256: ${archive_sha256} (pin with -DOBS_SOURCE_SHA256=...)")
  endif()

  file(LOCK "${lock_file}" RELEASE)
  set(${out_var} "${destination}" PARENT_SCOPE)
endfunction()
