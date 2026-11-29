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
  cmake_parse_arguments(app "" "" "SFO_FLAGS" ${ARGN})
  vita_create_self(${target}.self ${target} UNSAFE)
  set(VITA_MKSFOEX_FLAGS "${app_SFO_FLAGS}")
  set(VITA_PACK_VPK_FLAGS "")
  vita_create_vpk(${target}.vpk ${title_id} ${target}.self VERSION ${VITA_VERSION} NAME "${name}")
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
