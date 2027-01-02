cmake_minimum_required(VERSION 3.21)
project(TMB_Launcher LANGUAGES C CXX)

# No C++ modules are used; keep GCC's module mapper out of relocatable kits with spaced/non-ASCII paths.
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

# TMB Launcher.exe (tmb-launcher on Linux): what a player double-clicks. It checks their disc image, runs
# tools/tmb_build.py with the build kit's Python (the system's python3 on Linux), shows its progress, and starts the
# game. Its own small project (the game's CMake needs the disc): SDL3 and Dear ImGui at the releases BozoEngine pins
# (its runtime/CMakeLists.txt: the same archives and SHA-256), ImGui's own SDL3 and OpenGL 3 backends, BozoEngine's PNG
# writer (the selftest's screenshots). On Windows a static GUI-subsystem exe that needs no DLL; on Linux libstdc++ and
# libgcc linked in, libcurl loaded when the update check runs.
#
#   cmake -S launcher -B build/launcher -G Ninja -DCMAKE_BUILD_TYPE=Release
#   cmake --build build/launcher        -> build/launcher/TMB Launcher.exe, or build/launcher/tmb-launcher
#
# Offline (the build kit): -DFETCHCONTENT_SOURCE_DIR_SDL3=<kit>/deps/sdl3-src and -DFETCHCONTENT_SOURCE_DIR_IMGUI=<kit>/deps/
# imgui-src.

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# BozoEngine's tree (default: the release cmake/bozo_engine.json pins, in BozoEngine/ beside launcher/): its PNG writer
# only.
set(LAUNCHER_BOZO_DIR "" CACHE PATH "BozoEngine's source tree (default: the pinned release, in BozoEngine/)")
if(NOT LAUNCHER_BOZO_DIR)
    include("${CMAKE_CURRENT_SOURCE_DIR}/../cmake/bozo_engine_fetch.cmake")
    set(LAUNCHER_BOZO_DIR "${bozo_engine_tree}")
endif()
if(NOT EXISTS "${LAUNCHER_BOZO_DIR}/runtime/render/png_write.cpp")
    message(FATAL_ERROR "No BozoEngine at ${LAUNCHER_BOZO_DIR}")
endif()

include(FetchContent)
# SDL3, static, without audio, camera, GPU or renderer (the launcher starts only the video subsystem: mouse and
# keyboard, OpenGL).
set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
set(SDL_TESTS OFF CACHE BOOL "" FORCE)
set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SDL_INSTALL OFF CACHE BOOL "" FORCE)
set(SDL_AUDIO OFF CACHE BOOL "" FORCE)
set(SDL_CAMERA OFF CACHE BOOL "" FORCE)
set(SDL_GPU OFF CACHE BOOL "" FORCE)
set(SDL_RENDER OFF CACHE BOOL "" FORCE)
set(SDL_VULKAN OFF CACHE BOOL "" FORCE)
FetchContent_Declare(SDL3
    URL https://github.com/libsdl-org/SDL/releases/download/release-3.4.20/SDL3-3.4.20.tar.gz
    URL_HASH SHA256=f3bb06f55bed9557227a700af2ea62e49497ebdf58037732a731a5fb3ef8581f
    DOWNLOAD_EXTRACT_TIMESTAMP ON)
FetchContent_MakeAvailable(SDL3)
FetchContent_Declare(imgui
    URL https://github.com/ocornut/imgui/archive/b1bcb12a624af7509894c8e77dd47416997777fa.tar.gz
    URL_HASH SHA256=123926eb22d4990dea06bec0739d92f7790c8ee505b3d903fe2de7e5940f2c27
    DOWNLOAD_EXTRACT_TIMESTAMP ON)
FetchContent_MakeAvailable(imgui) # no CMakeLists.txt of its own: only fetched

add_library(launcher_imgui STATIC
    "${imgui_SOURCE_DIR}/imgui.cpp" "${imgui_SOURCE_DIR}/imgui_draw.cpp"
    "${imgui_SOURCE_DIR}/imgui_tables.cpp" "${imgui_SOURCE_DIR}/imgui_widgets.cpp"
    "${imgui_SOURCE_DIR}/backends/imgui_impl_sdl3.cpp" "${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp")
target_include_directories(launcher_imgui PUBLIC "${imgui_SOURCE_DIR}" "${imgui_SOURCE_DIR}/backends")
# No demo window, no debug tools.
target_compile_definitions(launcher_imgui PUBLIC IMGUI_DISABLE_DEMO_WINDOWS IMGUI_DISABLE_DEBUG_TOOLS
                                                 IMGUI_DISABLE_OBSOLETE_FUNCTIONS)
target_link_libraries(launcher_imgui PUBLIC SDL3::SDL3-static)
target_compile_options(launcher_imgui PRIVATE -w)

# The type: Barlow (SIL Open Font License 1.1) and Special Elite (Apache License 2.0), from google/fonts, in fonts/ with their
# licences and embedded as resources.
set(LAUNCHER_TEXTFONT "${CMAKE_CURRENT_SOURCE_DIR}/fonts/Barlow-Medium.ttf")
set(LAUNCHER_HEADFONT "${CMAKE_CURRENT_SOURCE_DIR}/fonts/SpecialElite-Regular.ttf")
set(LAUNCHER_OFL "${CMAKE_CURRENT_SOURCE_DIR}/fonts/Barlow-OFL.txt")

# The icon: a tyre in front of a fire, drawn by launcher/make_icon.py (16 to 256 px).
set(_icon "${CMAKE_CURRENT_SOURCE_DIR}/twisted.ico")

# The release's version and source commit (tools/make_release.py passes them): shown in the footer, compared with
# GitHub's latest release by the update check, in the exe's version information. "dev" builds skip the check at start.
set(LAUNCHER_VERSION "dev" CACHE STRING "The release version (tools/make_release.py: the tag or --version)")
set(LAUNCHER_COMMIT "" CACHE STRING "The TMB_Recomp commit the release is made from")
if(NOT LAUNCHER_VERSION MATCHES "^[A-Za-z0-9._+-]+$" OR NOT LAUNCHER_COMMIT MATCHES "^[0-9a-f]*$")
    message(FATAL_ERROR "LAUNCHER_VERSION / LAUNCHER_COMMIT: unexpected characters")
endif()
set(LAUNCHER_VERSION_NUMBERS 0 0 0)
if(LAUNCHER_VERSION MATCHES "^v?([0-9]+)[.]([0-9]+)[.]([0-9]+)")
    set(LAUNCHER_VERSION_NUMBERS ${CMAKE_MATCH_1} ${CMAKE_MATCH_2} ${CMAKE_MATCH_3})
endif()
list(JOIN LAUNCHER_VERSION_NUMBERS "," LAUNCHER_FILEVERSION)

set(LAUNCHER_SOURCES src/main.cpp src/ui.cpp src/window.cpp src/build_model.cpp src/config.cpp
    "${LAUNCHER_BOZO_DIR}/runtime/render/png_write.cpp")

if(WIN32)
    set(LAUNCHER_ICON "${_icon}")
    set(LAUNCHER_MANIFEST "${CMAKE_CURRENT_SOURCE_DIR}/launcher.manifest")
    configure_file(launcher.rc.in "${CMAKE_BINARY_DIR}/launcher.rc" @ONLY)
    set_source_files_properties("${CMAKE_BINARY_DIR}/launcher.rc" PROPERTIES OBJECT_DEPENDS "${_icon};${LAUNCHER_TEXTFONT};${LAUNCHER_HEADFONT};${LAUNCHER_MANIFEST}")
    enable_language(RC)

    # Discord log-in (net/login.h): our server's https, one secret kept for this Windows user. Only on Windows.
    set(LAUNCHER_NET_SOURCES
        "${CMAKE_CURRENT_SOURCE_DIR}/../net/login.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../net/address.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../net/json.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../net/https_win.cpp")
    add_executable(tmb_launcher WIN32 ${LAUNCHER_SOURCES} ${LAUNCHER_NET_SOURCES} src/platform_win.cpp "${CMAKE_BINARY_DIR}/launcher.rc")
    set_target_properties(tmb_launcher PROPERTIES OUTPUT_NAME "TMB Launcher")
    target_include_directories(tmb_launcher PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../net")
    target_compile_definitions(tmb_launcher PRIVATE TMB_LOGIN=1)
    target_link_libraries(tmb_launcher PRIVATE launcher_imgui comdlg32 shell32 ole32 winhttp ws2_32 bcrypt crypt32)
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        # No DLL besides Windows' own: libstdc++, libgcc and winpthread linked in; no debug information.
        target_link_options(tmb_launcher PRIVATE -static -s)
    endif()
else()
    # The font and its licence assembled into the executable (.incbin), read back by plat::resource.
    add_executable(tmb_launcher ${LAUNCHER_SOURCES} src/platform_linux.cpp)
    set_target_properties(tmb_launcher PROPERTIES OUTPUT_NAME "tmb-launcher")
    set_source_files_properties(src/platform_linux.cpp PROPERTIES
        COMPILE_DEFINITIONS "TMB_TEXTFONT_FILE=\"${LAUNCHER_TEXTFONT}\";TMB_HEADFONT_FILE=\"${LAUNCHER_HEADFONT}\";TMB_OFL_FILE=\"${LAUNCHER_OFL}\""
        OBJECT_DEPENDS "${LAUNCHER_TEXTFONT};${LAUNCHER_HEADFONT};${LAUNCHER_OFL}")
    find_package(Threads REQUIRED)
    target_link_libraries(tmb_launcher PRIVATE launcher_imgui Threads::Threads ${CMAKE_DL_LIBS})
    target_link_options(tmb_launcher PRIVATE -static-libstdc++ -static-libgcc -s)
endif()
target_include_directories(tmb_launcher PRIVATE "${LAUNCHER_BOZO_DIR}/runtime/include")
target_compile_definitions(tmb_launcher PRIVATE TMB_VERSION="${LAUNCHER_VERSION}" TMB_COMMIT="${LAUNCHER_COMMIT}")
