# vitaGL for the renderer, built from source at the commit of the vitaGL package
# (vita/tools/versions.sh), with uniform blocks for merc's bones, textureSize (direct_basic_textured),
# libshacccg's error messages in glGetShaderInfoLog, and its shader cache (compiled shaders in
# ux0:data/shader_cache/<title id>, which vita/patches/ makes keep uniform blocks).
#
# Included by vita/CMakeLists.txt (the replay app) and game/CMakeLists.txt (the game runtime).
# Defines the imported library og_vitagl. The other test apps use VitaSDK's vitaGL package.
set(og_vita_dir "${CMAKE_CURRENT_LIST_DIR}")
file(STRINGS "${og_vita_dir}/tools/versions.sh" og_vitagl_pins REGEX "^VITAGL_")
foreach(line ${og_vitagl_pins})
  if(line MATCHES "^(VITAGL_[A-Z_0-9]+)=(.*)$")
    set(${CMAKE_MATCH_1} "${CMAKE_MATCH_2}")
  endif()
endforeach()
string(REPLACE "$VITAGL_COMMIT" "${VITAGL_COMMIT}" VITAGL_SRC_URL "${VITAGL_SRC_URL}")
# OG_VITAGL_LOG_ERRORS: vitaGL logs its errors (failed allocations among them) with sceClibPrintf,
# which Vita3K puts in its log
option(OG_VITAGL_LOG_ERRORS "vitaGL: log errors with sceClibPrintf (LOG_ERRORS=1)" OFF)
set(og_vitagl_log "")
if(OG_VITAGL_LOG_ERRORS)
  set(og_vitagl_log LOG_ERRORS=1)
endif()
# the patches' hash is in the patch step's command, so a new or changed patch runs the steps again
file(GLOB og_vitagl_patches CONFIGURE_DEPENDS "${og_vita_dir}/patches/vitagl-*.patch")
set(og_vitagl_patch_text "")
foreach(p ${og_vitagl_patches})
  file(READ "${p}" t)
  string(APPEND og_vitagl_patch_text "${t}")
endforeach()
string(SHA256 og_vitagl_patch_hash "${og_vitagl_patch_text}")
include(ExternalProject)
ExternalProject_Add(og_vitagl_build
  URL "${VITAGL_SRC_URL}"
  URL_HASH SHA256=${VITAGL_SRC_SHA256}
  DOWNLOAD_EXTRACT_TIMESTAMP ON
  # vita/patches/: keep a framebuffer's depth across render target switches, uniform blocks in the
  # shader cache, and no copies into allocations that failed (which it reports to the runtime)
  PATCH_COMMAND ${CMAKE_COMMAND} -E env "OG_VITAGL_PATCHES=${og_vitagl_patch_hash}"
                sh "${og_vita_dir}/patches/apply.sh"
  CONFIGURE_COMMAND ""
  BUILD_IN_SOURCE ON
  # clean first: the step runs again when the patches or flags change, which make doesn't see
  BUILD_COMMAND ${CMAKE_COMMAND} -E env "PATH=$ENV{VITASDK}/bin:$ENV{PATH}" make clean
  COMMAND ${CMAKE_COMMAND} -E env "PATH=$ENV{VITASDK}/bin:$ENV{PATH}"
                make -j6 NO_DEBUG=1 HAVE_GLSL_UBOS=1 HAVE_GLSL_TEXTURE_SIZE=1 HAVE_SHARK_LOG=1
                HAVE_SHADER_CACHE=1 ${og_vitagl_log}
  INSTALL_COMMAND ""
  BUILD_BYPRODUCTS "<SOURCE_DIR>/libvitaGL.a")
ExternalProject_Get_Property(og_vitagl_build SOURCE_DIR)
add_library(og_vitagl STATIC IMPORTED)
set_target_properties(og_vitagl PROPERTIES IMPORTED_LOCATION "${SOURCE_DIR}/libvitaGL.a")
add_dependencies(og_vitagl og_vitagl_build)
# what vitaGL links against (VitaSDK's packages and stubs)
set(OG_VITAGL_LIBS
  og_vitagl vitashark SceShaccCgExt mathneon taihen_stub SceShaccCg_stub SceKernelDmacMgr_stub
  SceGxm_stub SceDisplay_stub SceCommonDialog_stub)
