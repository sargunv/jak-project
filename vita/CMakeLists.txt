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
