cmake_minimum_required(VERSION 3.24)
project(Kotoa VERSION 0.3.0 LANGUAGES C CXX)
include(CTest)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(MSVC)
    add_compile_options(/utf-8 /bigobj /permissive- /Zc:__cplusplus /EHsc)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    if(CMAKE_GENERATOR MATCHES "Ninja" AND CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
        # Some CMake versions decode a UTF-8 /showIncludes prefix with the
        # Windows ANSI code page. Ninja then misses every changed header.
        # Probe the actual raw prefix, including on non-English installations.
        set(probe_dir "${CMAKE_BINARY_DIR}/CMakeFiles")
        file(WRITE "${probe_dir}/kotoa-include-probe.h" "\n")
        file(WRITE "${probe_dir}/kotoa-include-probe.cpp" "#include \"kotoa-include-probe.h\"\n")
        execute_process(COMMAND "${CMAKE_CXX_COMPILER}" /nologo /showIncludes /Zs kotoa-include-probe.cpp
            WORKING_DIRECTORY "${probe_dir}" OUTPUT_VARIABLE probe ERROR_VARIABLE probe ENCODING NONE)
        if(probe MATCHES "([^\n\r]+: +)[^\n\r]*kotoa-include-probe.h")
            set(CMAKE_CL_SHOWINCLUDES_PREFIX "${CMAKE_MATCH_1}")
        else()
            message(FATAL_ERROR "Could not detect MSVC include prefix: ${probe}")
        endif()
    endif()
endif()

option(KOTOA_DESKTOP "Build the Windows desktop host" ${WIN32})

add_library(kotoa_engine STATIC engine/Graph.cpp engine/Dsp.cpp engine/Builtins.cpp)
target_include_directories(kotoa_engine PUBLIC engine)
if(BUILD_TESTING)
    add_executable(engine_tests tests/engine.cpp)
    target_link_libraries(engine_tests PRIVATE kotoa_engine)
    add_test(NAME routing COMMAND engine_tests)
    add_executable(control_tests tests/controls.cpp)
    target_link_libraries(control_tests PRIVATE kotoa_engine)
    add_test(NAME mixer-controls COMMAND control_tests)
    add_executable(alignment_tests tests/alignment.cpp)
    target_link_libraries(alignment_tests PRIVATE kotoa_engine)
    add_test(NAME alignment COMMAND alignment_tests)
    add_executable(realtime_tests tests/realtime.cpp)
    target_link_libraries(realtime_tests PRIVATE kotoa_engine)
    add_test(NAME realtime COMMAND realtime_tests)
    add_executable(transport_tests tests/transport.cpp)
    target_include_directories(transport_tests PRIVATE driver)
    target_link_libraries(transport_tests PRIVATE kotoa_engine)
    add_test(NAME transport COMMAND transport_tests)
endif()

if(KOTOA_DESKTOP)
    if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
        message(FATAL_ERROR "The Kotoa desktop host requires Windows x64")
    endif()
    include(FetchContent)
    set(JUCE_MODULES_ONLY ON)
    set(juce_tag "9.0.7")
    set(juce_hash "4a852a59d10ac530670f8e9d680309d5d1ac73982ff318b79221d9181339ed3c")
    set(juce_url "https://codeload.github.com/juce-framework/JUCE/zip/refs/tags/${juce_tag}")
    # Use the OS downloader with bounded retries. Some VS-bundled CMake
    # versions can hang in the middle of a FetchContent network request.
    function(kotoa_archive name version url hash result)
        set(archive "${CMAKE_CURRENT_SOURCE_DIR}/.deps/${name}-${version}.zip")
        set(${result} "${archive}" PARENT_SCOPE)
        if(EXISTS "${archive}" OR FETCHCONTENT_SOURCE_DIR_${name})
            return()
        endif()
        set(curl "$ENV{SystemRoot}/System32/curl.exe")
        if(EXISTS "${curl}")
            message(STATUS "Downloading ${name} ${version} into .deps")
            file(MAKE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.deps")
            string(RANDOM LENGTH 12 token)
            set(tmp "${archive}.${token}.partial")
            execute_process(COMMAND "${curl}" --disable --fail --location --proto "=https"
                --silent --show-error --retry 3 --connect-timeout 15 --max-time 120
                --output "${tmp}" "${url}" RESULT_VARIABLE status)
            if(NOT status STREQUAL "0")
                file(REMOVE "${tmp}")
                message(FATAL_ERROR "${name} download failed (${status}). Cache ${url} at ${archive}.")
            endif()
            file(SHA256 "${tmp}" actual)
            if(NOT actual STREQUAL hash)
                file(REMOVE "${tmp}")
                message(FATAL_ERROR "Downloaded ${name} archive failed its SHA-256 check.")
            endif()
            file(RENAME "${tmp}" "${archive}")
        else()
            set(${result} "${url}" PARENT_SCOPE)
        endif()
    endfunction()
    kotoa_archive(JUCE "${juce_tag}" "${juce_url}" "${juce_hash}" archive)
    FetchContent_Declare(juce URL "${archive}" URL_HASH "SHA256=${juce_hash}"
        TIMEOUT 150 INACTIVITY_TIMEOUT 30)
    FetchContent_MakeAvailable(juce)
    include(native/PluginHost.cmake)
    set(webview "${CMAKE_CURRENT_SOURCE_DIR}/.deps/Microsoft.Web.WebView2/build/native")
    if(NOT EXISTS "${webview}/include/WebView2.h")
        message(FATAL_ERROR "Download WebView2 SDK with scripts/Dependencies.ps1")
    endif()
    add_library(kotoa_host STATIC)
    target_compile_definitions(kotoa_host PUBLIC
        WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE JUCE_GLOBAL_MODULE_SETTINGS_INCLUDED=1
        JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_PLUGINHOST_VST=1 JUCE_PLUGINHOST_VST3=1
        JUCE_MODAL_LOOPS_PERMITTED=1 JUCE_REPORT_APP_USAGE=0)
    target_link_libraries(kotoa_host PRIVATE juce::juce_audio_processors)
    target_include_directories(kotoa_host PRIVATE "${fst_include}" PUBLIC "${juce_SOURCE_DIR}/modules")
    add_library(kotoa_plugins STATIC native/Plugins.cpp native/PluginModules.cpp)
    target_include_directories(kotoa_plugins PUBLIC native)
    target_link_libraries(kotoa_plugins PUBLIC kotoa_host kotoa_engine)
    if(BUILD_TESTING)
        add_executable(virtual_matrix tests/matrix.cpp)
        target_include_directories(virtual_matrix PRIVATE native driver)
        target_link_libraries(virtual_matrix PRIVATE avrt propsys)
        add_test(NAME matrix-offline COMMAND virtual_matrix --self-test)
        add_executable(timing_tests tests/timing.cpp)
        target_include_directories(timing_tests PRIVATE native)
        target_link_libraries(timing_tests PRIVATE avrt)
        add_test(NAME audio-clock COMMAND timing_tests)
        set_tests_properties(audio-clock PROPERTIES TIMEOUT 15)
        add_executable(vst_tests tests/vst.cpp native/PluginCheck.cpp)
        target_link_libraries(vst_tests PRIVATE kotoa_plugins)
        add_library(mock_vst2 MODULE tests/mock_vst2.cpp)
        target_include_directories(mock_vst2 PRIVATE "${fst_include}")
        add_library(mock_shell MODULE tests/mock_vst2.cpp)
        target_include_directories(mock_shell PRIVATE "${fst_include}")
        target_compile_definitions(mock_shell PRIVATE KOTOA_MOCK_SHELL=1)
        add_library(mock_vst3 MODULE tests/mock_vst3.cpp
            "${juce_SOURCE_DIR}/modules/juce_audio_plugin_client/juce_audio_plugin_client_VST3.cpp")
        set_target_properties(mock_vst3 PROPERTIES SUFFIX ".vst3")
        target_link_libraries(mock_vst3 PRIVATE kotoa_host)
        target_include_directories(mock_vst3 PRIVATE
            "${juce_SOURCE_DIR}/modules/juce_audio_processors_headless/format_types/VST3_SDK")
        target_compile_definitions(mock_vst3 PRIVATE
            JucePlugin_Build_VST3=1 JUCE_VST3_CAN_REPLACE_VST2=0
            JucePlugin_Name="Test Gain" JucePlugin_Manufacturer="Kotoa"
            JucePlugin_ManufacturerWebsite="" JucePlugin_ManufacturerEmail=""
            JucePlugin_ManufacturerCode=0x4b746f61 JucePlugin_PluginCode=0x4b746761 JucePlugin_VSTUniqueID=0x4b746761
            JucePlugin_VersionString="1.0" JucePlugin_VersionCode=0x10000
            JucePlugin_IsSynth=0 JucePlugin_ProducesMidiOutput=0 JucePlugin_WantsMidiInput=0
            JucePlugin_EditorRequiresKeyboardFocus=0)
        add_executable(plugin_tests tests/plugin_host.cpp)
        target_link_libraries(plugin_tests PRIVATE kotoa_plugins)
        add_dependencies(plugin_tests mock_vst2 mock_shell mock_vst3)
        add_test(NAME vst2-host COMMAND plugin_tests "$<TARGET_FILE:mock_vst2>" "$<TARGET_FILE:mock_shell>"
            "$<TARGET_FILE:mock_vst3>")
        set_tests_properties(vst2-host PROPERTIES TIMEOUT 40)
    endif()
    add_library(kotoa_session STATIC native/Profile.cpp native/Updates.cpp native/Devices.cpp native/Racks.cpp native/Session.cpp native/ProcessCapture.cpp native/Banana.cpp)
    target_include_directories(kotoa_session PUBLIC driver obs)
    target_compile_definitions(kotoa_session PUBLIC KOTOA_VERSION="${PROJECT_VERSION}")
    target_link_libraries(kotoa_session PUBLIC kotoa_plugins avrt propsys mmdevapi winhttp)
    if(BUILD_TESTING)
        # Opt-in only. Never open real devices from the regular test suite.
        add_executable(audio_probe tests/audio_probe.cpp)
        target_link_libraries(audio_probe PRIVATE kotoa_session)
        add_executable(process_probe tests/process.cpp)
        target_link_libraries(process_probe PRIVATE kotoa_session)
        add_custom_command(TARGET process_probe POST_BUILD COMMAND
            ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:process_probe>"
            "$<TARGET_FILE_DIR:process_probe>/test_player.exe" VERBATIM)
        add_executable(desktop_tests tests/desktop.cpp)
        target_link_libraries(desktop_tests PRIVATE kotoa_session)
        add_test(NAME desktop COMMAND desktop_tests)
        add_executable(scene_tests tests/scenes.cpp)
        target_link_libraries(scene_tests PRIVATE kotoa_session)
        add_dependencies(scene_tests mock_vst2 mock_vst3)
        add_test(NAME scene-switching COMMAND scene_tests "$<TARGET_FILE:mock_vst2>" "$<TARGET_FILE:mock_vst3>")
        set_tests_properties(scene-switching PROPERTIES TIMEOUT 30)
        add_library(mock_banana SHARED tests/mock_banana.cpp)
        add_executable(backend_tests tests/backends.cpp)
        target_link_libraries(backend_tests PRIVATE kotoa_session mock_banana)
        add_test(NAME audio-backends COMMAND backend_tests "$<TARGET_FILE:mock_banana>")
        set_tests_properties(audio-backends PROPERTIES TIMEOUT 20)
        find_program(KOTOA_NODE node REQUIRED)
        add_executable(template_tests tests/templates.cpp)
        target_link_libraries(template_tests PRIVATE kotoa_session)
        add_test(NAME preset-audio COMMAND "${KOTOA_NODE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/web/tests/template-audio.mjs" "$<TARGET_FILE:template_tests>")
    endif()
    add_executable(Kotoa WIN32 native/Main.cpp native/Window.cpp native/Kotoa.rc)
    target_include_directories(Kotoa PRIVATE "${webview}/include")
    target_link_libraries(Kotoa PRIVATE kotoa_session
        "${webview}/x64/WebView2LoaderStatic.lib"
        dwmapi version shlwapi advapi32 comctl32 runtimeobject)
    add_custom_target(kotoa_ui ALL
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_CURRENT_SOURCE_DIR}/web/dist" "$<TARGET_FILE_DIR:Kotoa>/ui"
        DEPENDS Kotoa VERBATIM)
    # JUCE also provides install rules for its entire development SDK. Keep the
    # portable app in a dedicated component so none of those files are shipped.
    set(CMAKE_INSTALL_DEFAULT_COMPONENT_NAME KotoaDesktop)
    include(obs/Plugin.cmake)
    install(TARGETS Kotoa RUNTIME DESTINATION .)
    install(DIRECTORY web/dist/ DESTINATION ui)
    file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/kotoa-version.txt" CONTENT "${PROJECT_VERSION}")
    install(FILES LICENSE THIRD_PARTY.md docs/quick-start.md DESTINATION .)
    install(FILES "${juce_SOURCE_DIR}/LICENSE.md" "${juce_SOURCE_DIR}/JUCE.spdx.json" DESTINATION licenses/JUCE)
    foreach(notice IN ITEMS juce_core/zip/zlib/LICENSE juce_graphics/drawables/lunasvg/LICENSE
        juce_graphics/drawables/lunasvg/plutovg/LICENSE juce_graphics/fonts/harfbuzz/COPYING
        juce_graphics/image_formats/libwebp/COPYING juce_graphics/image_formats/pnglib/LICENSE
        juce_graphics/unicode/sheenbidi/LICENSE)
        cmake_path(GET notice PARENT_PATH relative)
        install(FILES "${juce_SOURCE_DIR}/modules/${notice}" DESTINATION "licenses/JUCE/${relative}")
    endforeach()
    install(FILES "${juce_SOURCE_DIR}/modules/juce_audio_processors_headless/format_types/VST3_SDK/LICENSE.txt"
        DESTINATION licenses/VST3)
    install(FILES "${fst_SOURCE_DIR}/LICENSE" "${fst_SOURCE_DIR}/README.md" DESTINATION licenses/FST)
    install(FILES .deps/Microsoft.Web.WebView2/LICENSE.txt .deps/Microsoft.Web.WebView2/NOTICE.txt
        DESTINATION licenses/WebView2)
    foreach(lib IN ITEMS react react-dom scheduler lucide-react
        @fontsource-variable/plus-jakarta-sans @fontsource-variable/jetbrains-mono)
        install(FILES "web/node_modules/${lib}/LICENSE" DESTINATION "licenses/${lib}")
    endforeach()
endif()
