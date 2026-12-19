# SPDX-License-Identifier: GPL-2.0-only
#
# The Linux launcher (docs/dev/linux-port.md, Launcher): SDL3 and Dear ImGui with the SDL renderer.
# Dear ImGui is the pinned checkout tools/build_ps4gpu.py places under build/linux/gpu/deps/imgui; SDL3
# headers come from build/linux/sdl/usr/include unless SDL3_INCLUDE_DIR names others. Nothing is vendored.
#
#   cmake -S apps/linux-launcher -B build/linux-launcher -G Ninja -DCMAKE_BUILD_TYPE=Release
#   ninja -C build/linux-launcher
cmake_minimum_required(VERSION 3.20)
project(persona_dancing_launcher LANGUAGES CXX)

get_filename_component(REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
set(IMGUI_DIR "${REPO_ROOT}/build/linux/gpu/deps/imgui" CACHE PATH "Dear ImGui checkout (pinned in tools/build_ps4gpu.py)")
set(SDL3_INCLUDE_DIR "${REPO_ROOT}/build/linux/sdl/usr/include" CACHE PATH "SDL3 headers")
set(SDL3_LIBRARY "libSDL3.so.0" CACHE STRING "SDL3 shared library to link (-l:NAME)")

foreach(required "${IMGUI_DIR}/imgui.h" "${IMGUI_DIR}/backends/imgui_impl_sdlrenderer3.cpp" "${SDL3_INCLUDE_DIR}/SDL3/SDL.h")
  if(NOT EXISTS "${required}")
    message(FATAL_ERROR "Missing ${required}; see docs/dev/linux-port.md (Local inputs)")
  endif()
endforeach()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_executable(persona-dancing-launcher
  launcher.cpp
  ${IMGUI_DIR}/imgui.cpp
  ${IMGUI_DIR}/imgui_draw.cpp
  ${IMGUI_DIR}/imgui_tables.cpp
  ${IMGUI_DIR}/imgui_widgets.cpp
  ${IMGUI_DIR}/backends/imgui_impl_sdl3.cpp
  ${IMGUI_DIR}/backends/imgui_impl_sdlrenderer3.cpp)
target_include_directories(persona-dancing-launcher PRIVATE
  ${IMGUI_DIR} ${IMGUI_DIR}/backends ${SDL3_INCLUDE_DIR} ${REPO_ROOT}/runtime/gpu/ps4gpu)
target_compile_definitions(persona-dancing-launcher PRIVATE IMGUI_DISABLE_OBSOLETE_FUNCTIONS)
target_compile_options(persona-dancing-launcher PRIVATE -Wall -Wextra)
set_source_files_properties(${IMGUI_DIR}/imgui.cpp ${IMGUI_DIR}/imgui_draw.cpp ${IMGUI_DIR}/imgui_tables.cpp
  ${IMGUI_DIR}/imgui_widgets.cpp ${IMGUI_DIR}/backends/imgui_impl_sdl3.cpp ${IMGUI_DIR}/backends/imgui_impl_sdlrenderer3.cpp
  PROPERTIES COMPILE_OPTIONS "-w")
target_link_libraries(persona-dancing-launcher PRIVATE "-l:${SDL3_LIBRARY}")
