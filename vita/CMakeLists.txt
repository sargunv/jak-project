# Vita test apps: a hello world that checks the toolchain and emulator, and the phase 0 spikes.
# A project of its own, configured with VitaSDK's toolchain, apart from the desktop build:
#
#   mise run vita:build     (cmake -S vita -B out/build/vita, with VITASDK set)
#
# See docs/vita/README.md. jak-vita's vita/ (https://github.com/Diegoio68/jak-vita, ISC) was the
# reference for this setup.
cmake_minimum_required(VERSION 3.16)

if(NOT DEFINED CMAKE_TOOLCHAIN_FILE)
  if(NOT DEFINED ENV{VITASDK})
    message(FATAL_ERROR "Set VITASDK (mise run vita:setup installs it and mise sets it)")
  endif()
  set(CMAKE_TOOLCHAIN_FILE "$ENV{VITASDK}/share/vita.toolchain.cmake" CACHE PATH "toolchain file")
endif()

project(opengoal_vita_tests C CXX)
include("${VITASDK}/share/vita.cmake" REQUIRED)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
add_compile_options(-Wall -Wextra -O2)

set(VITA_VERSION "00.01")

# vita_create_vpk is a macro that appends to these, so each app starts from its own flags.
macro(og_vita_app target title_id name)
  cmake_parse_arguments(app "" "" "SFO_FLAGS;FILES" ${ARGN})
  vita_create_self(${target}.self ${target} UNSAFE)
  set(VITA_MKSFOEX_FLAGS "${app_SFO_FLAGS}")
  set(VITA_PACK_VPK_FLAGS "")
  vita_create_vpk(${target}.vpk ${title_id} ${target}.self VERSION ${VITA_VERSION} NAME "${name}"
                  FILE ${app_FILES})
endmacro()

# hello: vitaGL draws a test pattern for 10 seconds (OGVT00001)
add_executable(hello hello/main.cpp common/log.cpp)
target_link_libraries(hello
  vitaGL vitashark SceShaccCgExt mathneon taihen_stub SceShaccCg_stub SceKernelDmacMgr_stub
  SceGxm_stub SceDisplay_stub SceCommonDialog_stub SceAppMgr_stub SceAppUtil_stub
  SceSysmodule_stub SceIofilemgr_stub SceCtrl_stub ScePower_stub m)
og_vita_app(hello OGVT00001 "OpenGOAL hello")

# spike: memory and executable memory probes (OGVT00002), and the same with the extended memory
# attribute in param.sfo (OGVT00003)
foreach(variant spike spike_ext)
  add_executable(${variant} spike/main.cpp common/log.cpp)
  target_link_libraries(${variant} SceAppMgr_stub SceKernelDmacMgr_stub)
endforeach()
target_compile_definitions(spike PRIVATE SPIKE_LOG="ux0:data/opengoal/spike.log")
target_compile_definitions(spike_ext PRIVATE SPIKE_LOG="ux0:data/opengoal/spike_ext.log")
og_vita_app(spike OGVT00002 "OpenGOAL spike")
og_vita_app(spike_ext OGVT00003 "OpenGOAL spike ext" SFO_FLAGS "-d ATTRIBUTE2=12")

# bench: goal2c's C (gcc) against its LLVM IR (clang) on the same GOAL code, the phase 0 spike
# (OGVT00004). Built when vita/scripts/llvm-spike.py has written its inputs to OG_BENCH_DIR and
# OG_VITA_CLANG names a clang (mise run vita:bench does both). See vita/bench/bench.c.
set(OG_BENCH_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../out/goal2c/vita-bench" CACHE PATH
    "llvm-spike.py's output")
set(OG_VITA_CLANG "" CACHE FILEPATH "clang for goal2c's LLVM IR")
if(EXISTS "${OG_BENCH_DIR}/bench_data.h" AND OG_VITA_CLANG)
  set(g2c_rt "${CMAKE_CURRENT_SOURCE_DIR}/../goalc/c_backend/runtime")
  set(bench_files math vector res)
  set(bench_objs "")
  foreach(file ${bench_files})
    # the C, twice: 64-bit GPRs and 32-bit ones, each with its names renamed
    foreach(v c64 c32)
      set(renames "")
      foreach(n g2c_mem g2c_pp_ptr g2c_rt_symbol g2c_rt_static)
        list(APPEND renames "${n}=${n}_${v}")
      endforeach()
      foreach(f ${bench_files})
        foreach(n info funcs link)
          list(APPEND renames "g2c_${f}_${n}=g2c_${f}_${n}_${v}")
        endforeach()
      endforeach()
      add_library(bench_${file}_${v} OBJECT "${OG_BENCH_DIR}/${file}.c")
      target_include_directories(bench_${file}_${v} PRIVATE "${g2c_rt}")
      # functions 64-byte aligned (a cache line), as jak-vita's bench: placement moved its
      # timings by up to 40% between builds of the same C
      target_compile_options(bench_${file}_${v} PRIVATE -std=c11 -falign-functions=64)
      target_compile_definitions(bench_${file}_${v} PRIVATE G2C_SEM_ARM64 ${renames})
      if(v STREQUAL "c32")
        target_compile_definitions(bench_${file}_${v} PRIVATE G2C_GPR32)
      endif()
      list(APPEND bench_objs $<TARGET_OBJECTS:bench_${file}_${v}>)
    endforeach()
    # the IR, twice, with clang (Thumb-2, as gcc's default here)
    foreach(v ll64 ll32)
      set(o "${CMAKE_CURRENT_BINARY_DIR}/bench-ll/${file}.${v}.o")
      add_custom_command(
        OUTPUT "${o}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/bench-ll"
        COMMAND "${OG_VITA_CLANG}" --target=armv7a-none-eabihf -mthumb -mcpu=cortex-a9
                -mfpu=neon -mfloat-abi=hard -O2 -Wno-override-module -mllvm
                -align-all-functions=6 -c -x ir "${OG_BENCH_DIR}/${file}.${v}.ll" -o "${o}"
        DEPENDS "${OG_BENCH_DIR}/${file}.${v}.ll"
        COMMENT "clang ${file}.${v}.ll")
      list(APPEND bench_objs "${o}")
    endforeach()
  endforeach()
  add_executable(bench bench/bench.c bench/variants.c bench/vita_main.cpp common/log.cpp
                       ${bench_objs})
  target_include_directories(bench PRIVATE "${g2c_rt}" "${OG_BENCH_DIR}")
  target_link_libraries(bench ScePower_stub)
  og_vita_app(bench OGVT00004 "OpenGOAL bench")
else()
  message(STATUS "bench: not built (run mise run vita:bench)")
endif()

# vitaGL for the renderer, built from source at the commit of the vitaGL package
# (vita/tools/versions.sh), with uniform blocks for merc's bones, textureSize (direct_basic_textured)
# and libshacccg's error messages in glGetShaderInfoLog. Not HAVE_SHADER_CACHE: its cache drops
# what vitaGL knows of a shader's uniform blocks, so merc's bones break on the second run. The
# other apps use the package.
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/tools/versions.sh" og_vitagl_pins REGEX "^VITAGL_")
foreach(line ${og_vitagl_pins})
  if(line MATCHES "^(VITAGL_[A-Z_0-9]+)=(.*)$")
    set(${CMAKE_MATCH_1} "${CMAKE_MATCH_2}")
  endif()
endforeach()
string(REPLACE "$VITAGL_COMMIT" "${VITAGL_COMMIT}" VITAGL_SRC_URL "${VITAGL_SRC_URL}")
include(ExternalProject)
ExternalProject_Add(og_vitagl_build
  URL "${VITAGL_SRC_URL}"
  URL_HASH SHA256=${VITAGL_SRC_SHA256}
  DOWNLOAD_EXTRACT_TIMESTAMP ON
  # vita/patches/: keep a framebuffer's depth across render target switches
  PATCH_COMMAND patch -p1 -i "${CMAKE_CURRENT_SOURCE_DIR}/patches/vitagl-fbo-depth-store.patch"
  CONFIGURE_COMMAND ""
  BUILD_IN_SOURCE ON
  BUILD_COMMAND ${CMAKE_COMMAND} -E env "PATH=$ENV{VITASDK}/bin:$ENV{PATH}"
                make -j6 NO_DEBUG=1 HAVE_GLSL_UBOS=1 HAVE_GLSL_TEXTURE_SIZE=1 HAVE_SHARK_LOG=1
  INSTALL_COMMAND ""
  BUILD_BYPRODUCTS "<SOURCE_DIR>/libvitaGL.a")
ExternalProject_Get_Property(og_vitagl_build SOURCE_DIR)
add_library(og_vitagl STATIC IMPORTED)
set_target_properties(og_vitagl PROPERTIES IMPORTED_LOCATION "${SOURCE_DIR}/libvitaGL.a")
add_dependencies(og_vitagl og_vitagl_build)

# replay: draws a desktop frame capture with the renderer on vitaGL (OGVT00005), see
# vita/replay/main.cpp. Builds the renderer and the parts of common it needs, with fmt, zstd and
# imgui's core, from the repository.
set(og_root "${CMAKE_CURRENT_SOURCE_DIR}/..")
file(GLOB og_renderer_sources
  "${og_root}/game/graphics/opengl_renderer/*.cpp"
  "${og_root}/game/graphics/opengl_renderer/*/*.cpp"
  "${og_root}/game/graphics/texture/*.cpp")
# the ImGui debug windows need the display, input and kernel
list(FILTER og_renderer_sources EXCLUDE REGEX "opengl_renderer/debug_gui.cpp$")
file(GLOB og_zstd_sources
  "${og_root}/third-party/zstd/lib/common/*.c"
  "${og_root}/third-party/zstd/lib/compress/*.c"
  "${og_root}/third-party/zstd/lib/decompress/*.c")
set(og_common_sources
  common/custom_data/TFrag3Data.cpp
  common/dma/dma.cpp
  common/dma/dma_copy.cpp
  common/dma/gs.cpp
  common/global_profiler/GlobalProfiler.cpp
  common/log/log.cpp
  common/math/geometry.cpp
  common/util/Assert.cpp
  common/texture/texture_slots.cpp
  common/util/compress.cpp
  common/util/diff.cpp
  common/util/FileUtil.cpp
  common/util/string_util.cpp
  common/util/Timer.cpp
  common/versions/versions.cpp
  game/graphics/vitagl_compat.cpp
  game/tools/filter_menu/filter_menu.cpp
  third-party/fmt/src/format.cc
  third-party/lzokay/lzokay.cpp
  third-party/imgui/imgui.cpp
  third-party/imgui/imgui_draw.cpp
  third-party/imgui/imgui_tables.cpp
  third-party/imgui/imgui_widgets.cpp
  third-party/imgui/imgui_stdlib.cpp)
list(TRANSFORM og_common_sources PREPEND "${og_root}/")
add_executable(replay replay/main.cpp replay/stubs.cpp common/log.cpp ${og_renderer_sources} ${og_common_sources}
                      ${og_zstd_sources})
target_include_directories(replay PRIVATE "${og_root}" "${og_root}/third-party/fmt/include"
                                          "${og_root}/third-party/zstd/lib")
set_source_files_properties(${og_zstd_sources} PROPERTIES COMPILE_OPTIONS "-w")
# fpng (FileUtil.cpp) wants the byte order spelled out
option(OG_VITA_GL_TRACE "replay: log texture and buffer uploads (vitagl_compat.h)" OFF)
if(OG_VITA_GL_TRACE)
  target_compile_definitions(replay PRIVATE OG_VITA_GL_TRACE)
endif()
target_compile_definitions(replay PRIVATE ZSTD_DISABLE_ASM __BYTE_ORDER=1234
                                          IMGUI_DISABLE_DEFAULT_SHELL_FUNCTIONS)
target_compile_options(replay PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-std=gnu++20>
                                      -mfpu=neon -Wno-unused-parameter -Wno-sign-compare)
add_dependencies(replay og_vitagl_build)
target_link_libraries(replay
  og_vitagl vitashark SceShaccCgExt mathneon taihen_stub SceShaccCg_stub SceKernelDmacMgr_stub
  SceGxm_stub SceDisplay_stub SceCommonDialog_stub SceAppMgr_stub SceAppUtil_stub
  SceSysmodule_stub SceIofilemgr_stub SceCtrl_stub ScePower_stub m)
# libstdc++'s std::thread (the loader's thread) finds pthreads through weak symbols, so link all
# of it
target_link_options(replay PRIVATE -Wl,--whole-archive -lpthread -Wl,--no-whole-archive)
# Drop unused code. Besides the size: vita-elf-create needs a few KB free after the code segment,
# before the data segment's 64 KB boundary, and fails when the code ends just short of it.
target_compile_options(replay PRIVATE -ffunction-sections -fdata-sections)
target_link_options(replay PRIVATE -Wl,--gc-sections)
file(GLOB og_shader_files RELATIVE "${og_root}"
  "${og_root}/game/graphics/opengl_renderer/shaders/*")
set(og_shader_vpk_files "")
foreach(f ${og_shader_files})
  list(APPEND og_shader_vpk_files "${og_root}/${f}" "${f}")
endforeach()
# extended memory (ATTRIBUTE2=12): the levels' textures aren't compressed yet
og_vita_app(replay OGVT00005 "OpenGOAL replay" SFO_FLAGS "-d ATTRIBUTE2=12"
            FILES ${og_shader_vpk_files})
