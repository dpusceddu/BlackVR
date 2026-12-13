# Black (original Xbox), statically recompiled

cmake_minimum_required(VERSION 3.25)
project(black LANGUAGES C CXX)
if(WIN32)
    enable_language(RC)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# the SDK: sdk/ here, a checkout beside this repository, else downloaded
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/sdk/cmake/XbeRecomp.cmake)
    set(SDK ${CMAKE_CURRENT_SOURCE_DIR}/sdk)
elseif(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/../XboxXBE-Recomp/cmake/XbeRecomp.cmake)
    set(SDK ${CMAKE_CURRENT_SOURCE_DIR}/../XboxXBE-Recomp)
else()
    include(FetchContent)
    FetchContent_Declare(xbe_sdk GIT_REPOSITORY https://github.com/TGP482/XboxXBE-Recomp.git GIT_TAG main)
    FetchContent_MakeAvailable(xbe_sdk)
    set(SDK ${xbe_sdk_SOURCE_DIR})
endif()
include(${SDK}/cmake/XbeRecomp.cmake)
if(XBE_TOOLS_ONLY)
    return()
endif()
# src/sound, src/d3d, src/audio, src/app/game_code*.cpp and src/common/game_files.cpp replace the SDK ones
list(FILTER XBE_RUNTIME_SOURCES EXCLUDE REGEX "/(xdk/dsound|xdk/d3d8|gpu/d3d12|gpu/render_thread|audio/xaudio2|app/game_code|app/game_code_linux|app/game_files)\\.cpp$")

# these game sources are Windows': Linux has src/*/*_linux.cpp in their place
string(APPEND XBE_WINDOWS_ONLY "|/src/app/game_code\\.cpp$|/src/(audio/xaudio2|common/(cursor|monitor))\\.cpp$")
if(NOT WIN32)
    list(FILTER XBE_RUNTIME_SOURCES EXCLUDE REGEX "/gpu/texturedumper\\.cpp$")
endif()
file(GLOB XBE_HOST_SOURCES CONFIGURE_DEPENDS src/*/*.cpp)
list(FILTER XBE_HOST_SOURCES EXCLUDE REGEX "/src/game/")
xbe_platform_sources(XBE_HOST_SOURCES)
set_source_files_properties(src/common/gyro.cpp src/common/game_files.cpp src/common/setup_window.cpp src/app/game_code.cpp
    PROPERTIES INCLUDE_DIRECTORIES "${sdl3_SOURCE_DIR}/include")
if(NOT WIN32)
    file(GLOB GAME_SDL_SOURCES CONFIGURE_DEPENDS src/*/*_linux.cpp)
    set_source_files_properties(${GAME_SDL_SOURCES} src/d3d/vulkan.cpp src/vr/quest_screen.cpp src/common/mouse_keyboard.cpp src/common/menu.cpp
        src/common/game_info.cpp src/common/focus_pause.cpp src/common/game_files.cpp src/common/setup_window.cpp
        PROPERTIES INCLUDE_DIRECTORIES "${sdl3_SOURCE_DIR}/include")
endif()

# partitions as config/game.toml sets them
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS config/game.toml)
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/config/game.toml)
    file(STRINGS config/game.toml GAME_PARTITIONS REGEX "^partitions *=")
    string(REGEX MATCH "[0-9]+" GAME_PARTITIONS "${GAME_PARTITIONS}")
endif()
if(NOT GAME_PARTITIONS)
    set(GAME_PARTITIONS 8)
endif()

add_xbe_image(Black default.xbe game.toml ${GAME_PARTITIONS} game)
if(ANDROID)
    # the Khronos loader built for Android, which finds the headset's runtime through its broker
    include(FetchContent)
    set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(BUILD_API_LAYERS OFF CACHE BOOL "" FORCE)
    set(BUILD_CONFORMANCE_TESTS OFF CACHE BOOL "" FORCE)
    set(DYNAMIC_LOADER ON CACHE BOOL "" FORCE)
    FetchContent_Declare(openxr GIT_REPOSITORY https://github.com/KhronosGroup/OpenXR-SDK.git
                         GIT_TAG release-1.1.65 GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(openxr)
    target_link_libraries(Black PRIVATE openxr_loader)
elseif(NOT WIN32)
    find_path(OPENXR_INCLUDE_DIR openxr/openxr.h REQUIRED)
    find_library(OPENXR_LOADER openxr_loader REQUIRED)
    target_include_directories(Black PRIVATE ${OPENXR_INCLUDE_DIR})
    target_link_libraries(Black PRIVATE ${OPENXR_LOADER})
else()
    # Vulkan and shaderc from the Vulkan SDK (VULKAN_SDK), VMA as the SDK takes it on Linux, and the Khronos OpenXR
    # loader built here: openxr_loader.dll goes beside the executable, and finds the runtime the player has active
    find_package(Vulkan REQUIRED)
    find_library(BLACK_SHADERC NAMES shaderc_combined shaderc_shared HINTS ${Vulkan_INCLUDE_DIRS}/../Lib REQUIRED)
    include(FetchContent)
    FetchContent_Declare(vma GIT_REPOSITORY https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator.git
                         GIT_TAG v3.1.0 GIT_SHALLOW TRUE SOURCE_SUBDIR none)
    set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(BUILD_API_LAYERS OFF CACHE BOOL "" FORCE)
    set(BUILD_CONFORMANCE_TESTS OFF CACHE BOOL "" FORCE)
    set(DYNAMIC_LOADER ON CACHE BOOL "" FORCE)
    FetchContent_Declare(openxr GIT_REPOSITORY https://github.com/KhronosGroup/OpenXR-SDK.git
                         GIT_TAG release-1.1.65 GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(vma openxr)
    target_sources(Black PRIVATE ${imgui_SOURCE_DIR}/backends/imgui_impl_vulkan.cpp)
    target_include_directories(Black SYSTEM PRIVATE ${vma_SOURCE_DIR}/include ${Vulkan_INCLUDE_DIRS})
    target_link_libraries(Black PRIVATE Vulkan::Vulkan ${BLACK_SHADERC} openxr_loader)
    set_target_properties(openxr_loader PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    # clang's GNU-style driver is not MSVC to the loader's CMake, which then leaves out its export list
    if(NOT MSVC)
        target_sources(openxr_loader PRIVATE ${openxr_SOURCE_DIR}/src/loader/openxr-loader.def)
    endif()
endif()

# build_info.h for the main menu version watermark and Windows version resource, rewritten only when changed
find_package(Git QUIET)
set(BUILD_INFO ${CMAKE_CURRENT_BINARY_DIR}/build_info.h)
add_custom_target(build_info
    COMMAND ${CMAKE_COMMAND} -DSRC=${CMAKE_CURRENT_SOURCE_DIR} -DOUT=${BUILD_INFO} -DGIT=${GIT_EXECUTABLE}
            "-DBLACK_VERSION=${BLACK_VERSION}" -P ${CMAKE_CURRENT_SOURCE_DIR}/tools/build_info.cmake
    BYPRODUCTS ${BUILD_INFO}
    VERBATIM)
add_dependencies(Black build_info)
target_include_directories(Black PRIVATE ${CMAKE_CURRENT_BINARY_DIR})

if(WIN32)
    # src/vr/launch_options.cpp splits the command line; app::ExeDir finds %LOCALAPPDATA%
    target_link_libraries(Black PRIVATE shell32 ole32)
    # a development build keeps its data beside the exe, with the DLL it was built with; the release zip leaves
    # this file out, so a player's data goes to %LOCALAPPDATA%\BlackVR
    file(TOUCH ${CMAKE_CURRENT_BINARY_DIR}/portable.txt)
    # version.rc also embeds src/common/europe.patch
    set_source_files_properties(src/common/version.rc PROPERTIES
        INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR};${CMAKE_CURRENT_SOURCE_DIR}/src/common"
        OBJECT_DEPENDS "${BUILD_INFO};${CMAKE_CURRENT_SOURCE_DIR}/src/common/europe.patch")
    target_sources(Black PRIVATE src/common/version.rc)
    set_target_properties(Black PROPERTIES OUTPUT_NAME BLACK)
else()
    # src/common/europe.patch as a byte array, game_files.cpp's in place of the Windows resource
    set(EUROPE_PATCH ${CMAKE_CURRENT_BINARY_DIR}/europe_patch.cpp)
    add_custom_command(OUTPUT ${EUROPE_PATCH}
        COMMAND ${CMAKE_COMMAND} -DIN=${CMAKE_CURRENT_SOURCE_DIR}/src/common/europe.patch -DOUT=${EUROPE_PATCH}
                -DNAME=kEuropePatch -P ${CMAKE_CURRENT_SOURCE_DIR}/tools/embed.cmake
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/common/europe.patch ${CMAKE_CURRENT_SOURCE_DIR}/tools/embed.cmake
        VERBATIM)
    target_sources(Black PRIVATE ${EUROPE_PATCH})
    if(NOT ANDROID)
        set_target_properties(Black PROPERTIES OUTPUT_NAME black)
    endif()
endif()

if(NOT ANDROID)
    set(APP_ICON ${CMAKE_CURRENT_BINARY_DIR}/app_icon.cpp)
    add_custom_command(OUTPUT ${APP_ICON}
        COMMAND ${CMAKE_COMMAND} -DIN=${CMAKE_CURRENT_SOURCE_DIR}/android/res/mipmap-xxhdpi/ic_launcher.png
                -DOUT=${APP_ICON} -DNAME=kAppIconPng -P ${CMAKE_CURRENT_SOURCE_DIR}/tools/embed.cmake
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/android/res/mipmap-xxhdpi/ic_launcher.png
                ${CMAKE_CURRENT_SOURCE_DIR}/tools/embed.cmake
        VERBATIM)
    target_sources(Black PRIVATE ${APP_ICON})
endif()
