# SPDX-License-Identifier: AGPL-3.0-only
# Build against the official OBS 32.0.1 public ABI. Only headers are used.
# OBS itself, including its DLLs and plug-ins, is never bundled or modified.
set(obs_tag "32.0.1")
set(obs_root "${CMAKE_CURRENT_SOURCE_DIR}/.deps/obs-studio-${obs_tag}")
set(obs_sha "be287309574d1f6fe1f2ff6560e3d922881dea16f8307c49500b56aac8284da9")
set(obs_zip "${obs_root}.zip")
if(NOT EXISTS "${obs_zip}")
    execute_process(COMMAND "$ENV{SystemRoot}/System32/curl.exe" --disable --fail --location --proto "=https"
        --silent --show-error --retry 3 --connect-timeout 15 --max-time 150
        --output "${obs_zip}.partial" "https://codeload.github.com/obsproject/obs-studio/zip/refs/tags/${obs_tag}"
        COMMAND_ERROR_IS_FATAL ANY)
    file(RENAME "${obs_zip}.partial" "${obs_zip}")
endif()
file(SHA256 "${obs_zip}" obs_actual)
if(NOT obs_actual STREQUAL obs_sha)
    message(FATAL_ERROR "OBS headers failed verification. Check ${obs_zip}")
endif()
if(NOT EXISTS "${obs_root}/libobs/obs-module.h" OR NOT EXISTS "${obs_root}/COPYING")
    file(ARCHIVE_EXTRACT INPUT "${obs_zip}" DESTINATION "${CMAKE_CURRENT_SOURCE_DIR}/.deps"
         PATTERNS "obs-studio-${obs_tag}/libobs/*" "obs-studio-${obs_tag}/COPYING")
endif()
set(OBS_RELEASE_CANDIDATE 0)
set(OBS_BETA 0)
configure_file("${obs_root}/libobs/obsconfig.h.in" "${CMAKE_CURRENT_BINARY_DIR}/obs-sdk/obsconfig.h" @ONLY)
# lib.exe can construct the tiny import library without a local OBS install.
set(obs_def "${CMAKE_CURRENT_BINARY_DIR}/obs-sdk/obs.def")
set(obs_lib "${CMAKE_CURRENT_BINARY_DIR}/obs-sdk/obs.lib")
file(CONFIGURE OUTPUT "${obs_def}" CONTENT [=[
LIBRARY obs.dll
EXPORTS
    obs_register_source_s
    obs_source_output_audio
    obs_properties_create
    obs_properties_add_list
    obs_property_list_add_int
    obs_data_set_default_int
    obs_data_get_int
    obs_data_set_int
    obs_data_create
    obs_data_release
    obs_startup
    obs_shutdown
    obs_reset_audio
    obs_reset_video
    obs_open_module
    obs_init_module
    obs_source_create
    obs_source_update
    obs_source_release
    obs_source_add_audio_capture_callback
    obs_source_remove_audio_capture_callback
    obs_source_get_display_name
    obs_source_get_output_flags
    obs_wait_for_destroy_queue
    obs_set_output_source
    obs_source_set_audio_mixers
    obs_add_raw_audio_callback
    obs_remove_raw_audio_callback
]=])
add_custom_command(OUTPUT "${obs_lib}" COMMAND "${CMAKE_AR}" /nologo /machine:x64
    "/def:${obs_def}" "/out:${obs_lib}" DEPENDS "${obs_def}" VERBATIM)
add_custom_target(obs_import DEPENDS "${obs_lib}")
add_library(obs_sdk INTERFACE)
add_dependencies(obs_sdk obs_import)
target_include_directories(obs_sdk INTERFACE "${obs_root}/libobs" "${CMAKE_CURRENT_BINARY_DIR}/obs-sdk" obs native)
target_compile_definitions(obs_sdk INTERFACE WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)
target_link_libraries(obs_sdk INTERFACE "${obs_lib}")
add_library(kotoa-audio MODULE obs/Source.cpp)
target_link_libraries(kotoa-audio PRIVATE obs_sdk)
add_custom_target(kotoa_obs_files ALL
    COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:Kotoa>/obs/kotoa-audio/bin/64bit"
        "$<TARGET_FILE_DIR:Kotoa>/obs/kotoa-audio/data"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "$<TARGET_FILE:kotoa-audio>"
        "$<TARGET_FILE_DIR:Kotoa>/obs/kotoa-audio/bin/64bit/kotoa-audio.dll"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/obs/README.md"
        "$<TARGET_FILE_DIR:Kotoa>/obs/README.md"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/obs/README.md"
        "$<TARGET_FILE_DIR:Kotoa>/obs/kotoa-audio/data/README.md"
    DEPENDS kotoa-audio VERBATIM)
add_dependencies(kotoa_ui kotoa_obs_files)
add_library(kotoa_obs_install STATIC native/ObsInstall.cpp)
target_include_directories(kotoa_obs_install PUBLIC native)
target_link_libraries(kotoa_obs_install PUBLIC version shell32 ole32)
target_link_libraries(Kotoa PRIVATE kotoa_obs_install)
install(TARGETS kotoa-audio RUNTIME DESTINATION obs/kotoa-audio/bin/64bit LIBRARY DESTINATION obs/kotoa-audio/bin/64bit)
install(FILES "${obs_root}/COPYING" DESTINATION licenses/OBS)
install(FILES obs/README.md DESTINATION obs/kotoa-audio/data)
install(FILES obs/README.md DESTINATION obs)
if(BUILD_TESTING)
    add_executable(obs_install_tests tests/obs_install.cpp)
    target_link_libraries(obs_install_tests PRIVATE kotoa_obs_install)
    add_dependencies(obs_install_tests kotoa_obs_files)
    add_test(NAME obs-install COMMAND obs_install_tests "$<TARGET_FILE_DIR:Kotoa>")
    set(KOTOA_OBS_BIN "$ENV{ProgramFiles}/obs-studio/bin/64bit" CACHE PATH "Optional installed OBS runtime for integration tests")
    if(EXISTS "${KOTOA_OBS_BIN}/obs.dll")
        add_executable(obs_tests tests/obs.cpp)
        target_link_libraries(obs_tests PRIVATE obs_sdk)
        add_dependencies(obs_tests kotoa-audio)
        add_test(NAME obs-integration COMMAND obs_tests "$<TARGET_FILE:kotoa-audio>")
        set_tests_properties(obs-integration PROPERTIES TIMEOUT 25
            ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${KOTOA_OBS_BIN}")
    endif()
endif()
