# SPDX-License-Identifier: GPL-2.0-or-later
# ps4gpu: shadPS4 c9018ee's GPU stack (Liverpool PM4 processor, shader recompiler, Vulkan
# rasterizer) for the arm64 macOS runtime, behind ps4gpu.h (decision 0004).
#
# Configured by tools/build_ps4gpu.py, which exports pinned shadPS4 sources, applies
# shadps4/c9018ee-ps4gpu.patch and passes every dependency location explicitly:
#   PS4GPU_SHADPS4_DIR   patched shadPS4 export (src/, externals/{gcn,stb,renderdoc})
#   PS4GPU_SIRIT_DIR, PS4GPU_SPIRV_HEADERS_DIR, PS4GPU_VULKAN_HEADERS_DIR, PS4GPU_VMA_DIR,
#   PS4GPU_HALF_DIR, PS4GPU_IMGUI_DIR, PS4GPU_MAGIC_ENUM_DIR
#                        pinned git dependencies (PS4GPU_IMGUI_DIR: shadPS4's imgui fork 7e1b65d)
#   PS4GPU_BREW_PREFIX   Homebrew prefix (boost, fmt, xxhash, abseil, robin-map,
#                        glslangValidator), versions verified by the tool
# iPhoneOS (tools/build_ps4gpu.py build-ios, decision 0005; CMAKE_SYSTEM_NAME=iOS) adds:
#   PS4GPU_DEPS_PREFIX   include/ with the headers of the libraries above for iOS (fmt, xxHash and
#                        Abseil built for iphoneos from the pinned sources; the header-only ones
#                        linked from Homebrew). Homebrew's include directory is not used.
#   PS4GPU_FONT_EMBED    host build of imgui's binary_to_compressed_c
# Only the static libraries are built for iOS; the tools and tests are macOS programs.
cmake_minimum_required(VERSION 3.24)
project(ps4gpu C CXX)
if(APPLE)
    enable_language(OBJCXX)
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(APPLE)
    set(CMAKE_OSX_ARCHITECTURES arm64)
    set(CMAKE_OSX_DEPLOYMENT_TARGET 26.0)
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
    foreach(var PS4GPU_DEPS_PREFIX PS4GPU_FONT_EMBED)
        if(NOT DEFINED ${var} OR NOT EXISTS "${${var}}")
            message(FATAL_ERROR "${var} must exist for iOS (use tools/build_ps4gpu.py build-ios)")
        endif()
    endforeach()
    set(PS4GPU_IOS ON)
else()
    set(PS4GPU_IOS OFF)
endif()

foreach(var PS4GPU_SHADPS4_DIR PS4GPU_SIRIT_DIR PS4GPU_SPIRV_HEADERS_DIR PS4GPU_VULKAN_HEADERS_DIR
            PS4GPU_VMA_DIR PS4GPU_HALF_DIR PS4GPU_IMGUI_DIR PS4GPU_MAGIC_ENUM_DIR)
    if(NOT DEFINED ${var} OR NOT IS_DIRECTORY "${${var}}")
        message(FATAL_ERROR "${var} must name an existing directory (use tools/build_ps4gpu.py)")
    endif()
endforeach()

set(GPU ${CMAKE_CURRENT_LIST_DIR})
set(SRC ${PS4GPU_SHADPS4_DIR}/src)
set(EXT ${PS4GPU_SHADPS4_DIR}/externals)
set(BREW ${PS4GPU_BREW_PREFIX})
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(DEPS_INCLUDE ${PS4GPU_DEPS_PREFIX}/include)
    find_program(GLSLANG_COMPILER NAMES glslangValidator glslang HINTS ${PS4GPU_DEPS_PREFIX}/bin REQUIRED)
    find_library(FMT_LIBRARY NAMES fmt REQUIRED)
    foreach(lib xxhash absl_raw_hash_set absl_hash)
        find_library(${lib}_LIBRARY NAMES ${lib} REQUIRED)
        list(APPEND HASH_LIBRARIES ${${lib}_LIBRARY})
    endforeach()
    find_library(SDL_LIBRARY NAMES SDL3 libSDL3.so.0 REQUIRED)
    find_path(SDL_INCLUDE SDL3/SDL.h REQUIRED)
elseif(PS4GPU_IOS)
    # Static iOS libraries are linked into ps4_app by tools/ios_build.py, not here.
    set(DEPS_INCLUDE ${PS4GPU_DEPS_PREFIX}/include)
    set(FMT_LIBRARY "")
    set(HASH_LIBRARIES "")
else()
    set(DEPS_INCLUDE ${BREW}/include)
    set(FMT_LIBRARY ${BREW}/lib/libfmt.dylib)
    set(HASH_LIBRARIES ${BREW}/lib/libxxhash.dylib ${BREW}/lib/libabsl_raw_hash_set.dylib
        ${BREW}/lib/libabsl_hash.dylib)
endif()

add_compile_options(-Wno-ignored-attributes -Wno-unused-command-line-argument)

# --- sirit (shadps4-emu/sirit fc2b42d) with SPIRV-Headers 2acb319 ---
file(GLOB SIRIT_SOURCES ${PS4GPU_SIRIT_DIR}/src/*.cpp ${PS4GPU_SIRIT_DIR}/src/instructions/*.cpp)
add_library(sirit STATIC ${SIRIT_SOURCES})
target_include_directories(sirit PUBLIC ${PS4GPU_SIRIT_DIR}/include
                           ${PS4GPU_SPIRV_HEADERS_DIR}/include PRIVATE ${PS4GPU_SIRIT_DIR}/src)
set_target_properties(sirit PROPERTIES CXX_STANDARD 20)

# --- shader recompiler ---
file(GLOB_RECURSE SR_SOURCES ${SRC}/shader_recompiler/*.cpp)
set(COMMON_SOURCES
    ${SRC}/common/logging/classes.cpp
    ${SRC}/video_core/amdgpu/pixel_format.cpp
    ${GPU}/shim/common/log_shim.cpp
    ${GPU}/shim/common/assert_shim.cpp
    ${GPU}/shim/core/kernel_shim.cpp
    ${GPU}/shim/common/path_shim.cpp
    ${SRC}/common/io_file.cpp
    ${SRC}/common/error.cpp
    ${GPU}/ps4gpu/guest_memory.cpp)
add_library(ps4gpu_recompiler STATIC ${SR_SOURCES} ${COMMON_SOURCES})
target_include_directories(ps4gpu_recompiler PUBLIC
    ${GPU}/shim ${GPU}/ps4gpu ${SRC} ${PS4GPU_SHADPS4_DIR} ${EXT}
    ${PS4GPU_VULKAN_HEADERS_DIR}/include
    ${PS4GPU_MAGIC_ENUM_DIR}/include
    ${DEPS_INCLUDE})
target_compile_definitions(ps4gpu_recompiler PUBLIC BOOST_ASIO_STANDALONE)
target_link_libraries(ps4gpu_recompiler PUBLIC sirit ${FMT_LIBRARY})

# --- host shaders (glslangValidator from Homebrew; shadPS4 pins glslang ba16404) ---
if(APPLE)
    set(GLSLANG_COMPILER ${BREW}/bin/glslangValidator)
endif()
add_subdirectory(${SRC}/video_core/host_shaders ${CMAKE_BINARY_DIR}/host_shaders)

# --- video_core (no ImGui or shadPS4 presenter; ps4gpu/presenter.cpp presents; FSR 1 is used by
# ps4gpu/display_passes.cpp) ---
file(GLOB_RECURSE VC_SOURCES ${SRC}/video_core/*.cpp)
list(FILTER VC_SOURCES EXCLUDE REGEX
     "vk_presenter\\.cpp$|cache_storage\\.cpp$|amdgpu/pixel_format\\.cpp$")
set(VC_COMMON
    ${GPU}/shim/common/thread_shim.cpp
    ${SRC}/common/signal_context.cpp
    ${SRC}/common/spin_lock.cpp
    ${SRC}/common/slot_vector.cpp
    ${SRC}/common/number_utils.cpp
    ${SRC}/common/string_util.cpp
    ${SRC}/common/recursive_lock.cpp
    ${GPU}/shim/core/memory_shim.cpp
    ${GPU}/shim/video_core/pipeline_store.cpp)
add_library(ps4gpu_video STATIC ${VC_SOURCES} ${VC_COMMON})
add_dependencies(ps4gpu_video host_shaders)
# The pipeline cache of earlier runs is used only while the sources that made it are the same.
file(GLOB_RECURSE CACHE_ID_SOURCES CONFIGURE_DEPENDS ${SRC}/shader_recompiler/*.cpp ${SRC}/shader_recompiler/*.h
     ${SRC}/video_core/amdgpu/*.cpp ${SRC}/video_core/amdgpu/*.h ${PS4GPU_SIRIT_DIR}/src/*.cpp)
foreach(name vk_pipeline_cache.cpp vk_pipeline_cache.h vk_pipeline_serialization.cpp vk_graphics_pipeline.cpp
             vk_graphics_pipeline.h vk_compute_pipeline.cpp vk_compute_pipeline.h liverpool_to_vk.cpp liverpool_to_vk.h)
    list(APPEND CACHE_ID_SOURCES ${SRC}/video_core/renderer_vulkan/${name})
endforeach()
list(SORT CACHE_ID_SOURCES COMPARE FILE_BASENAME)
string(REPLACE ";" "\n" CACHE_ID_LIST "${CACHE_ID_SOURCES}")
file(GENERATE OUTPUT ${CMAKE_BINARY_DIR}/cache_id/sources.txt CONTENT "${CACHE_ID_LIST}\n")
add_custom_command(
    OUTPUT ${CMAKE_BINARY_DIR}/cache_id/ps4gpu_cache_id.h
    COMMAND ${CMAKE_COMMAND} -DLIST=${CMAKE_BINARY_DIR}/cache_id/sources.txt
            -DOUT=${CMAKE_BINARY_DIR}/cache_id/ps4gpu_cache_id.h -P ${GPU}/cache_id.cmake
    DEPENDS ${CACHE_ID_SOURCES} ${GPU}/cache_id.cmake ${CMAKE_BINARY_DIR}/cache_id/sources.txt
    VERBATIM)
add_custom_target(ps4gpu_cache_id DEPENDS ${CMAKE_BINARY_DIR}/cache_id/ps4gpu_cache_id.h)
add_dependencies(ps4gpu_video ps4gpu_cache_id)
target_include_directories(ps4gpu_video PRIVATE ${CMAKE_BINARY_DIR}/cache_id)
target_include_directories(ps4gpu_video PUBLIC ${HOST_SHADERS_INCLUDE}
    ${PS4GPU_VMA_DIR}/include ${PS4GPU_HALF_DIR}/include ${EXT}/renderdoc ${EXT}/stb)
if(APPLE)
    target_compile_definitions(ps4gpu_video PUBLIC VK_USE_PLATFORM_METAL_EXT)
endif()
target_link_libraries(ps4gpu_video PUBLIC ps4gpu_recompiler ${HASH_LIBRARIES})

# --- Dear ImGui (settings menu): core, shadPS4's Vulkan renderer, embedded Barlow and NotoSans (OFL-1.1) ---
set(IMGUI_CONFIG_DEFINE IMGUI_USER_CONFIG="${SRC}/imgui/imgui_config.h" IMGUI_DISABLE_DEMO_WINDOWS
    IMGUI_DISABLE_DEBUG_TOOLS)
if(PS4GPU_IOS)
    set(FONT_EMBED ${PS4GPU_FONT_EMBED})
else()
    add_executable(ps4gpu_font_embed ${PS4GPU_IMGUI_DIR}/misc/fonts/binary_to_compressed_c.cpp)
    set(FONT_EMBED ps4gpu_font_embed)
endif()
set(MENU_FONT_font ${SRC}/imgui/renderer/fonts/NotoSans-Regular.ttf)
set(MENU_FONT_heading ${GPU}/ps4gpu/fonts/BarlowCondensed-Black.ttf)
set(MENU_FONT_text ${GPU}/ps4gpu/fonts/BarlowSemiCondensed-SemiBold.ttf)
set(MENU_FONT_CPP "")
foreach(name font heading text)
    set(out ${CMAKE_BINARY_DIR}/generated/ps4gpu_menu_${name}.g.cpp)
    add_custom_command(
        OUTPUT ${out}
        COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/generated
        COMMAND ${FONT_EMBED} -u8 -nostatic ${MENU_FONT_${name}} ps4gpu_menu_${name} > ${out}
        DEPENDS ${FONT_EMBED} ${MENU_FONT_${name}}
        VERBATIM)
    list(APPEND MENU_FONT_CPP ${out})
endforeach()
add_library(ps4gpu_imgui STATIC
    ${PS4GPU_IMGUI_DIR}/imgui.cpp ${PS4GPU_IMGUI_DIR}/imgui_draw.cpp
    ${PS4GPU_IMGUI_DIR}/imgui_tables.cpp ${PS4GPU_IMGUI_DIR}/imgui_widgets.cpp
    ${SRC}/imgui/renderer/imgui_impl_vulkan.cpp ${GPU}/ps4gpu/menu_font.cpp)
set_source_files_properties(${GPU}/ps4gpu/menu_font.cpp PROPERTIES OBJECT_DEPENDS "${MENU_FONT_CPP}")
target_include_directories(ps4gpu_imgui PUBLIC ${PS4GPU_IMGUI_DIR}
                           PRIVATE ${CMAKE_BINARY_DIR}/generated)
target_compile_definitions(ps4gpu_imgui PUBLIC ${IMGUI_CONFIG_DEFINE})
target_link_libraries(ps4gpu_imgui PUBLIC ps4gpu_video)

# --- ps4gpu C interface, presenter and settings menu ---
# Project shaders of the display passes (decision 0007), compiled like shadPS4's host shaders.
set(PS4GPU_SHADER_DIR ${CMAKE_BINARY_DIR}/ps4gpu_shaders)
set(PS4GPU_SHADER_HEADERS "")
foreach(SHADER fxaa resample)
    set(HEADER ${PS4GPU_SHADER_DIR}/ps4gpu_${SHADER}_frag.h)
    string(TOUPPER "PS4GPU_${SHADER}_FRAG" SYMBOL)
    add_custom_command(
        OUTPUT ${HEADER}
        COMMAND ${CMAKE_COMMAND} -E make_directory ${PS4GPU_SHADER_DIR}
        COMMAND ${GLSLANG_COMPILER} --target-env vulkan1.3 -o ${HEADER} --vn ${SYMBOL}
                ${GPU}/ps4gpu/shaders/${SHADER}.frag
        COMMAND ${CMAKE_COMMAND} "-DHEADER_FILE=${HEADER}"
                -P ${SRC}/video_core/host_shaders/AddShaderHeaderInclude.cmake
        DEPENDS ${GPU}/ps4gpu/shaders/${SHADER}.frag
        VERBATIM)
    list(APPEND PS4GPU_SHADER_HEADERS ${HEADER})
endforeach()
add_custom_target(ps4gpu_shaders DEPENDS ${PS4GPU_SHADER_HEADERS})

add_library(ps4gpu STATIC ${GPU}/ps4gpu/ps4gpu.cpp ${GPU}/ps4gpu/presenter.cpp
            ${GPU}/ps4gpu/menu.cpp ${GPU}/ps4gpu/display_passes.cpp)
add_dependencies(ps4gpu ps4gpu_shaders)
target_include_directories(ps4gpu PRIVATE ${PS4GPU_SHADER_DIR})
target_link_libraries(ps4gpu PUBLIC ps4gpu_video ps4gpu_imgui)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_include_directories(ps4gpu PRIVATE ${SDL_INCLUDE})
    target_link_libraries(ps4gpu PUBLIC ${SDL_LIBRARY})
    add_executable(ps4gpu_seam_test ${GPU}/tools/ps4gpu_seam_test.cpp ${GPU}/../linux/guest_memory.c)
    # The generated game uses a C link rule. Keep its complete GPU link line here,
    # alongside the dependencies used by the standalone seam test.
    set(link_flags "")
    foreach(target ps4gpu ps4gpu_imgui ps4gpu_video ps4gpu_recompiler sirit)
        string(APPEND link_flags "\"$<TARGET_FILE:${target}>\"\n")
    endforeach()
    foreach(lib ${FMT_LIBRARY} ${HASH_LIBRARIES} ${SDL_LIBRARY})
        string(APPEND link_flags "\"${lib}\"\n")
    endforeach()
    file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/link.rsp" CONTENT "${link_flags}-lstdc++ -lm -ldl -pthread\n")
    target_link_libraries(ps4gpu_seam_test PRIVATE ps4gpu)
    # The Linux AppImage kit (tools/package_linux_app.py, decision 0012): one libps4gpu.so with fmt, xxHash,
    # Abseil and the C++ runtime inside, exporting only the C API (ps4gpu_*), so the player's C compiler
    # links the game without C++ development files. Needs CMAKE_POSITION_INDEPENDENT_CODE=ON and static
    # dependency libraries in PS4GPU_DEPS_PREFIX/lib.
    option(PS4GPU_SHARED "Also build libps4gpu.so (target ps4gpu_shared)" OFF)
    if(PS4GPU_SHARED)
        file(GLOB ABSL_ARCHIVES ${PS4GPU_DEPS_PREFIX}/lib/libabsl_*.a)
        # The version script alone hides everything else (fmt, Abseil, libstdc++); --exclude-libs would
        # also hide the ps4gpu_* functions, which come from an archive too.
        file(WRITE ${CMAKE_BINARY_DIR}/ps4gpu_shared.map "{ global: ps4gpu_*; local: *; };\n")
        file(WRITE ${CMAKE_BINARY_DIR}/ps4gpu_shared.c "/* libps4gpu.so: the code is in the archives below. */\n")
        add_library(ps4gpu_shared SHARED ${CMAKE_BINARY_DIR}/ps4gpu_shared.c)
        set_target_properties(ps4gpu_shared PROPERTIES OUTPUT_NAME ps4gpu LINKER_LANGUAGE CXX
                              LINK_DEPENDS ${CMAKE_BINARY_DIR}/ps4gpu_shared.map)
        add_dependencies(ps4gpu_shared ps4gpu ps4gpu_imgui ps4gpu_video ps4gpu_recompiler sirit)
        target_link_libraries(ps4gpu_shared PRIVATE
            -Wl,--whole-archive $<TARGET_FILE:ps4gpu> -Wl,--no-whole-archive
            $<TARGET_FILE:ps4gpu_imgui> $<TARGET_FILE:ps4gpu_video> $<TARGET_FILE:ps4gpu_recompiler>
            $<TARGET_FILE:sirit> ${FMT_LIBRARY} -Wl,--start-group ${HASH_LIBRARIES} ${ABSL_ARCHIVES} -Wl,--end-group
            ${SDL_LIBRARY} -static-libstdc++ -static-libgcc -Wl,--no-undefined
            -Wl,--version-script=${CMAKE_BINARY_DIR}/ps4gpu_shared.map -Wl,--gc-sections -lm -ldl -pthread)
    endif()
    return()
elseif(PS4GPU_IOS)
    return()
endif()

# --- development tools and tests (read ignored captures at run time) ---
add_executable(srt_walker_test ${GPU}/tools/srt_walker_test.cpp)
target_link_libraries(srt_walker_test PRIVATE ps4gpu_recompiler)
add_executable(perf_overlay_test ${GPU}/tools/perf_overlay_test.cpp)
target_include_directories(perf_overlay_test PRIVATE ${GPU}/ps4gpu)
add_executable(pipeline_store_test ${GPU}/tools/pipeline_store_test.cpp ${GPU}/shim/video_core/pipeline_store.cpp)
target_include_directories(pipeline_store_test PRIVATE ${GPU}/shim)
add_executable(sr_harness ${GPU}/tools/sr_harness.cpp ${GPU}/tools/sharp_oracle.cpp)
target_link_libraries(sr_harness PRIVATE ps4gpu_recompiler)
add_executable(gpu_replay ${GPU}/tools/gpu_replay_main.cpp)
target_link_libraries(gpu_replay PRIVATE ps4gpu "-framework Foundation" "-framework CoreFoundation"
    "-framework QuartzCore" "-framework Metal")
add_executable(ps4gpu_seam_test ${GPU}/tools/ps4gpu_seam_test.cpp)
target_link_libraries(ps4gpu_seam_test PRIVATE ps4gpu "-framework Foundation"
    "-framework QuartzCore" "-framework Metal")
