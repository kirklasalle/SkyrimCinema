cmake_minimum_required(VERSION 3.21)
project(SkyrimCinema VERSION 0.2.0 LANGUAGES CXX)

include(CTest)
include(FetchContent)

option(BUILD_DIRECTOR_TOOLS "Build profile persistence tools and preflight tests" OFF)
option(BUILD_SKSE_PLUGIN "Build the version-checked Skyrim SKSE plugin" OFF)

if(BUILD_SKSE_PLUGIN)
    if(NOT MSVC)
        message(FATAL_ERROR "The Skyrim SKSE plugin currently requires the x64 MSVC toolchain.")
    endif()
    if(NOT DEFINED CMAKE_TOOLCHAIN_FILE OR
       NOT CMAKE_TOOLCHAIN_FILE MATCHES "vcpkg.cmake$")
        message(FATAL_ERROR
            "The SKSE plugin requires vcpkg. Configure with "
            "-DCMAKE_TOOLCHAIN_FILE=\"$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake\".")
    endif()
    if(NOT DEFINED VCPKG_TARGET_TRIPLET)
        set(VCPKG_TARGET_TRIPLET "x64-windows-static" CACHE STRING "vcpkg target triplet")
    endif()
    if(NOT VCPKG_TARGET_TRIPLET STREQUAL "x64-windows-static")
        message(FATAL_ERROR "The current SKSE plugin build requires VCPKG_TARGET_TRIPLET=x64-windows-static.")
    endif()
endif()

# Set static CRT before defining any targets so all libraries/executables share /MT(d).
if(MSVC AND (BUILD_SKSE_PLUGIN OR VCPKG_TARGET_TRIPLET STREQUAL "x64-windows-static"))
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

if(BUILD_DIRECTOR_TOOLS OR BUILD_SKSE_PLUGIN)
    if(NOT WIN32)
        message(FATAL_ERROR "Director persistence currently uses the Windows atomic file API.")
    endif()
    find_package(nlohmann_json CONFIG REQUIRED)
    add_library(skyrim_cinema_director
        "src/camera_operator.cpp"
        "src/camera_profiles.cpp"
        "src/camera_rig_solver.cpp"
        "src/dev_scenario.cpp"
        "src/edit_sequence.cpp"
        "src/hotkey_config.cpp"
        "src/jkl_transport.cpp"
        "src/key_conflicts.cpp"
        "src/preflight.cpp"
        "src/replay_file.cpp"
        "src/resource_governor.cpp"
        "src/scc_console.cpp"
        "src/storage_budget.cpp"
        "src/vr_simulcam.cpp")
    target_include_directories(skyrim_cinema_director PUBLIC "${PROJECT_SOURCE_DIR}/include")
    target_compile_features(skyrim_cinema_director PUBLIC cxx_std_20)
    set_target_properties(skyrim_cinema_director PROPERTIES CXX_EXTENSIONS OFF)
    target_link_libraries(skyrim_cinema_director
        PUBLIC skyrim_cinema_replay
        PRIVATE nlohmann_json::nlohmann_json bcrypt user32)
    if(MSVC)
        target_compile_options(skyrim_cinema_director PRIVATE
            /W4 /WX /permissive- /utf-8 "$<$<CONFIG:Release>:/guard:cf>")
    endif()

    add_library(skyrim_cinema_media STATIC
        "src/audio_capture.cpp"
        "src/audio_playback.cpp"
        "src/video_compositor.cpp"
        "src/video_recorder.cpp"
        "src/video_player.cpp"
        "src/video_exporter.cpp")
    target_include_directories(skyrim_cinema_media PUBLIC "${PROJECT_SOURCE_DIR}/include")
    target_compile_features(skyrim_cinema_media PUBLIC cxx_std_20)
    set_target_properties(skyrim_cinema_media PROPERTIES CXX_EXTENSIONS OFF)
    target_link_libraries(skyrim_cinema_media PUBLIC skyrim_cinema_director
        PRIVATE mfplat mfreadwrite mfuuid windowscodecs d3d11 dxgi ole32 mmdevapi)
    if(MSVC)
        target_compile_options(skyrim_cinema_media PRIVATE
            /W4 /WX /permissive- /utf-8 "$<$<CONFIG:Release>:/guard:cf>")
    endif()
endif()

if(BUILD_DIRECTOR_TOOLS)
    add_executable(cinema_profiles "src/profile_tool.cpp")
    target_link_libraries(cinema_profiles PRIVATE skyrim_cinema_director)
    set_target_properties(cinema_profiles PROPERTIES CXX_EXTENSIONS OFF)
    if(MSVC)
        target_compile_options(cinema_profiles PRIVATE
            /W4 /WX /permissive- /utf-8 "$<$<CONFIG:Release>:/guard:cf>")
        target_link_options(cinema_profiles PRIVATE "$<$<CONFIG:Release>:/GUARD:CF>")
    endif()

    if(BUILD_TESTING)
        add_executable(director_tests "tests/director_tests.cpp")
        target_link_libraries(director_tests PRIVATE skyrim_cinema_director skyrim_cinema_media)
        set_target_properties(director_tests PROPERTIES CXX_EXTENSIONS OFF)
        if(MSVC)
            target_compile_options(director_tests PRIVATE /W4 /WX /permissive- /utf-8)
        endif()
        add_test(NAME director_tests COMMAND director_tests)
    endif()
endif()

add_library(skyrim_cinema_replay "src/replay_buffer.cpp")
target_include_directories(skyrim_cinema_replay PUBLIC "${PROJECT_SOURCE_DIR}/include")
target_compile_features(skyrim_cinema_replay PUBLIC cxx_std_20)
set_target_properties(skyrim_cinema_replay PROPERTIES CXX_EXTENSIONS OFF)

if(MSVC)
    target_compile_options(skyrim_cinema_replay PRIVATE
        /W4 /WX /permissive- /utf-8 "$<$<CONFIG:Release>:/guard:cf>")
else()
    target_compile_options(skyrim_cinema_replay PRIVATE -Wall -Wextra -Wpedantic -Werror)
endif()

if(BUILD_TESTING)
    add_executable(replay_buffer_tests "tests/replay_buffer_tests.cpp")
    target_link_libraries(replay_buffer_tests PRIVATE skyrim_cinema_replay)
    set_target_properties(replay_buffer_tests PROPERTIES CXX_EXTENSIONS OFF)

    if(MSVC)
        target_compile_options(replay_buffer_tests PRIVATE /W4 /WX /permissive- /utf-8)
    else()
        target_compile_options(replay_buffer_tests PRIVATE -Wall -Wextra -Wpedantic -Werror)
    endif()

    add_test(NAME replay_buffer_tests COMMAND replay_buffer_tests)
endif()

if(BUILD_SKSE_PLUGIN)
    find_package(imgui CONFIG REQUIRED)

    add_executable(cinema_isolation_probe "src/isolation_probe.cpp")
    target_compile_features(cinema_isolation_probe PRIVATE cxx_std_20)
    target_compile_options(cinema_isolation_probe PRIVATE
        /W4 /WX /permissive- /utf-8 "$<$<CONFIG:Release>:/guard:cf>")
    target_link_options(cinema_isolation_probe PRIVATE "$<$<CONFIG:Release>:/GUARD:CF>")
    target_link_libraries(cinema_isolation_probe PRIVATE shell32 ole32)
    set_target_properties(cinema_isolation_probe PROPERTIES CXX_EXTENSIONS OFF)

    set(BUILD_TESTS OFF CACHE BOOL "Disable third-party CommonLib tests" FORCE)
    set(ENABLE_SKYRIM_SE OFF CACHE BOOL "Build for the selected Skyrim runtime" FORCE)
    set(ENABLE_SKYRIM_AE ON CACHE BOOL "Build for the selected Skyrim runtime" FORCE)
    set(ENABLE_SKYRIM_VR OFF CACHE BOOL "Build for the selected Skyrim runtime" FORCE)
    set(SKSE_SUPPORT_XBYAK OFF CACHE BOOL "Do not enable unused CommonLib trampoline support" FORCE)

    FetchContent_Declare(
        skyrim_cinema_commonlib
        GIT_REPOSITORY https://github.com/Zzyxz/CommonLibSSE-NG.git
        GIT_TAG 4e39be7a64dc397ac853bd60eabb848dbe1d468b
        GIT_SHALLOW FALSE
        SOURCE_SUBDIR extern/CommonLibSSE
    )
    FetchContent_MakeAvailable(skyrim_cinema_commonlib)

    add_library(skyrim_cinema_plugin SHARED
        "src/console_hook.cpp"
        "src/director_ui.cpp"
        "src/dx11_overlay.cpp"
        "src/skse_plugin.cpp"
        "src/skyrim_scene_bridge.cpp")
    target_include_directories(skyrim_cinema_plugin PRIVATE "${PROJECT_SOURCE_DIR}/src")
    target_compile_features(skyrim_cinema_plugin PRIVATE cxx_std_23)
    target_link_libraries(skyrim_cinema_plugin PRIVATE
        CommonLibSSE::CommonLibSSE
        skyrim_cinema_director
        skyrim_cinema_media
        skyrim_cinema_replay
        nlohmann_json::nlohmann_json
        imgui::imgui
        d3d11
        dxgi)
    target_compile_options(skyrim_cinema_plugin PRIVATE
        /W4 /WX /permissive- /utf-8 /external:anglebrackets /external:W0
        "$<$<CONFIG:Release>:/guard:cf>")
    target_compile_options(skyrim_cinema_plugin PRIVATE "$<$<CONFIG:Release>:/Zi>")
    target_link_options(skyrim_cinema_plugin PRIVATE
        "$<$<CONFIG:Release>:/DEBUG>"
        "$<$<CONFIG:Release>:/GUARD:CF>")
    set_target_properties(skyrim_cinema_plugin PROPERTIES
        OUTPUT_NAME SkyrimCinema
        CXX_EXTENSIONS OFF
    )

    set(SKYRIM_CINEMA_TEST_STAGE "${CMAKE_BINARY_DIR}/test-profile" CACHE PATH
        "Safe build-output staging folder; it is not the Skyrim installation.")
    add_custom_command(TARGET skyrim_cinema_plugin POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E make_directory
            "${SKYRIM_CINEMA_TEST_STAGE}/Data/SKSE/Plugins"
        COMMAND "${CMAKE_COMMAND}" -E make_directory
            "${SKYRIM_CINEMA_TEST_STAGE}/symbols"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "$<TARGET_FILE:skyrim_cinema_plugin>"
            "${SKYRIM_CINEMA_TEST_STAGE}/Data/SKSE/Plugins/"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "$<TARGET_PDB_FILE:skyrim_cinema_plugin>"
            "${SKYRIM_CINEMA_TEST_STAGE}/symbols/"
        VERBATIM
    )
    message(STATUS "SKSE plugin stage: ${SKYRIM_CINEMA_TEST_STAGE}/Data/SKSE/Plugins")
    message(STATUS "The plugin is built only for Skyrim runtime 1.7.104; no game files will be modified.")
endif()
