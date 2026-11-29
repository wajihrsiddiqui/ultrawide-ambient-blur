# SPDX-License-Identifier: GPL-2.0-or-later
# Pure-math unit tests (no libobs).
add_executable(aeb-unit-tests unit-tests.cpp)
target_include_directories(aeb-unit-tests PRIVATE "${PROJECT_SOURCE_DIR}/src")
aeb_apply_build_policy(aeb-unit-tests)
add_test(NAME unit-tests COMMAND aeb-unit-tests)

# Headless libobs integration test: boots the installed OBS's libobs (Direct3D 11, no frontend) and drives the built
# plugin. It runs from the OBS binary directory, where libobs finds its own data (../../data/libobs) and DLLs.
add_executable(aeb-obs-host-test obs-host-test.cpp)
target_link_libraries(aeb-obs-host-test PRIVATE OBS::libobs)
target_compile_definitions(aeb-obs-host-test PRIVATE AEB_EXPECTED_VERSION="${PROJECT_VERSION}")
aeb_apply_build_policy(aeb-obs-host-test)
add_dependencies(aeb-obs-host-test ${PROJECT_NAME})

file(TO_NATIVE_PATH "${LocalOBS_BIN_DIR}" _aeb_obs_bin_native)
add_test(NAME obs-host-test
  COMMAND aeb-obs-host-test "$<TARGET_FILE:${PROJECT_NAME}>" "${AEB_RUN_DATA_DIR}" "${LocalOBS_BIN_DIR}")
set_tests_properties(obs-host-test PROPERTIES
  WORKING_DIRECTORY "${LocalOBS_BIN_DIR}"
  ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${_aeb_obs_bin_native}"
  TIMEOUT 180)

# Preview renderer (not a test): renders a picture through Ambient Edge Blur with the same headless libobs, for tuning
# looks and making documentation images. See the usage note at the top of aeb-preview.cpp.
add_executable(aeb-preview aeb-preview.cpp)
target_link_libraries(aeb-preview PRIVATE OBS::libobs)
aeb_apply_build_policy(aeb-preview)
add_dependencies(aeb-preview ${PROJECT_NAME})
