# Set a more convenient ARM flag
# match the __aarch64__ source guards
string(TOLOWER "${CMAKE_SYSTEM_PROCESSOR}" OG_PROCESSOR_LOWER)
if(OG_PROCESSOR_LOWER MATCHES "^(arm64|aarch64)$")
    set(ARM64_ARCH TRUE)
    message(STATUS "ARM64 architecture detected (${CMAKE_SYSTEM_PROCESSOR})")
else()
    set(ARM64_ARCH FALSE)
    message(STATUS "Non-ARM64 architecture detected (${CMAKE_SYSTEM_PROCESSOR})")
endif()

if(VITA)
    # The PS Vita (ARMv7, VitaSDK): runs every GOAL function as native code built ahead of time,
    # so it has its own kernel entry points instead of the x86-64 and arm64 call trampolines
    set(OG_ASM_FUNCS_FILE vita/asm_funcs_armv7.S)
    enable_language(ASM)
elseif(ARM64_ARCH)
    # Add your ARM64-specific configuration or build options here
    set(OG_ASM_FUNCS_FILE kernel/asm_funcs_arm64.s)
    enable_language(ASM)
    set(CMAKE_ASM_SOURCE_FILE_EXTENSIONS ${CMAKE_ASM_SOURCE_FILE_EXTENSIONS} s)
    # pass -arch only to Apple Clang
    if(APPLE)
        set_source_files_properties(${OG_ASM_FUNCS_FILE} PROPERTIES COMPILE_FLAGS "-arch arm64 -g")
    else()
        set_source_files_properties(${OG_ASM_FUNCS_FILE} PROPERTIES COMPILE_FLAGS "-g")
    endif()
else()
    set(OG_ASM_FUNCS_FILE kernel/asm_funcs_x86_64.asm)
    enable_language(ASM_NASM)
    set(CMAKE_ASM_NASM_SOURCE_FILE_EXTENSIONS ${CMAKE_ASM_NASM_SOURCE_FILE_EXTENSIONS} asm)
    set(CMAKE_ASM_NASM_COMPILE_OBJECT "<CMAKE_ASM_NASM_COMPILER> <INCLUDES> -f ${CMAKE_ASM_NASM_OBJECT_FORMAT} -o <OBJECT> <SOURCE>")
    set_source_files_properties(${OG_ASM_FUNCS_FILE} PROPERTIES COMPILE_FLAGS "-g")
endif()

set(RUNTIME_SOURCE
        external/discord_jak1.cpp
        external/discord_jak2.cpp
        external/discord_jak3.cpp
        external/discord_jakx.cpp
        external/discord.cpp
        graphics/display.cpp
        graphics/gfx_test.cpp
        graphics/gfx.cpp
        graphics/jak2_texture_remap.cpp
        graphics/jak3_texture_remap.cpp
        graphics/jakx_texture_remap.cpp
        graphics/screenshot.cpp
        graphics/opengl_renderer/background/background_common.cpp
        graphics/opengl_renderer/background/Hfrag.cpp
        graphics/opengl_renderer/background/Shrub.cpp
        graphics/opengl_renderer/background/TFragment.cpp
        graphics/opengl_renderer/background/Tie3.cpp
        graphics/opengl_renderer/BlitDisplays.cpp
        graphics/opengl_renderer/BucketRenderer.cpp
        graphics/opengl_renderer/CollideMeshRenderer.cpp
        graphics/opengl_renderer/debug_gui.cpp
        graphics/opengl_renderer/DepthCue.cpp
        graphics/opengl_renderer/DirectRenderer.cpp
        graphics/opengl_renderer/DirectRenderer2.cpp
        graphics/opengl_renderer/dma_helpers.cpp
        graphics/opengl_renderer/EyeRenderer.cpp
        graphics/opengl_renderer/foreground/Generic2_Build.cpp
        graphics/opengl_renderer/foreground/Generic2_DMA.cpp
        graphics/opengl_renderer/foreground/Generic2_OpenGL.cpp
        graphics/opengl_renderer/foreground/Generic2.cpp
        graphics/opengl_renderer/foreground/Generic2BucketRenderer.cpp
        graphics/opengl_renderer/foreground/Merc2.cpp
        graphics/opengl_renderer/foreground/Merc2BucketRenderer.cpp
        graphics/opengl_renderer/foreground/Shadow2.cpp
        graphics/opengl_renderer/loader/Loader.cpp
        graphics/opengl_renderer/loader/LoaderStages.cpp
        graphics/opengl_renderer/ocean/CommonOceanRenderer.cpp
        graphics/opengl_renderer/ocean/OceanEnvmap.cpp
        graphics/opengl_renderer/ocean/OceanMid_PS2.cpp
        graphics/opengl_renderer/ocean/OceanMid.cpp
        graphics/opengl_renderer/ocean/OceanMidAndFar.cpp
        graphics/opengl_renderer/ocean/OceanNear_PS2.cpp
        graphics/opengl_renderer/ocean/OceanNear.cpp
        graphics/opengl_renderer/ocean/OceanTexture_PC.cpp
        graphics/opengl_renderer/ocean/OceanTexture.cpp
        graphics/opengl_renderer/opengl_utils.cpp
        graphics/opengl_renderer/FrameCapture.cpp
        graphics/opengl_renderer/FrameReplay.cpp
        graphics/opengl_renderer/OpenGLRenderer.cpp
        graphics/opengl_renderer/Profiler.cpp
        graphics/opengl_renderer/ProgressRenderer.cpp
        graphics/opengl_renderer/Shader.cpp
        graphics/opengl_renderer/Shadow_PS2.cpp
        graphics/opengl_renderer/ShadowRenderer.cpp
        graphics/opengl_renderer/SkyBlendCPU.cpp
        graphics/opengl_renderer/SkyBlendGPU.cpp
        graphics/opengl_renderer/SkyRenderer.cpp
        graphics/opengl_renderer/SlowTimeEffect.cpp
        graphics/opengl_renderer/sprite/GlowRenderer.cpp
        graphics/opengl_renderer/sprite/Sprite3_Distort.cpp
        graphics/opengl_renderer/sprite/Sprite3_Glow.cpp
        graphics/opengl_renderer/sprite/Sprite3.cpp
        graphics/opengl_renderer/TextureAnimator.cpp
        graphics/opengl_renderer/TextureAnimatorDefs.cpp
        graphics/opengl_renderer/TextureUploadHandler.cpp
        graphics/opengl_renderer/VisDataHandler.cpp
        graphics/opengl_renderer/Warp.cpp
        graphics/pipelines/opengl.cpp
        graphics/sceGraphicsInterface.cpp
        graphics/texture/jak1_tpage_dir.cpp
        graphics/texture/jak2_tpage_dir.cpp
        graphics/texture/jak3_tpage_dir.cpp
        graphics/texture/TextureConverter.cpp
        graphics/texture/TexturePool.cpp
        ${OG_ASM_FUNCS_FILE}
        kernel/common/fileio.cpp
        kernel/common/kboot.cpp
        kernel/common/kdgo.cpp
        kernel/common/kdsnetm.cpp
        kernel/common/klink.cpp
        kernel/common/klisten.cpp
        kernel/common/kmachine.cpp
        kernel/common/kmalloc.cpp
        kernel/common/kmemcard.cpp
        kernel/common/kprint.cpp
        kernel/common/kscheme.cpp
        kernel/common/ksocket.cpp
        kernel/common/ksound.cpp
        kernel/jak1/fileio.cpp
        kernel/jak1/kboot.cpp
        kernel/jak1/kdgo.cpp
        kernel/jak1/klink.cpp
        goal2c/goal2c_jak1.cpp
        goal2c/det_sound_jak1.cpp
        kernel/jak1/klisten.cpp
        kernel/jak1/kmachine.cpp
        kernel/jak1/kprint.cpp
        kernel/jak1/kscheme.cpp
        kernel/jak1/ksound.cpp
        kernel/jak2/fileio.cpp
        kernel/jak2/kboot.cpp
        kernel/jak2/kdgo.cpp
        kernel/jak2/klink.cpp
        kernel/jak2/klisten.cpp
        kernel/jak2/kmachine.cpp
        kernel/jak2/kmachine_extras.cpp
        kernel/jak2/kmalloc.cpp
        kernel/jak2/kprint.cpp
        kernel/jak2/kscheme.cpp
        kernel/jak2/ksound.cpp
        kernel/jak3/fileio.cpp
        kernel/jak3/kboot.cpp
        kernel/jak3/kdgo.cpp
        kernel/jak3/kdsnetm.cpp
        kernel/jak3/klink.cpp
        kernel/jak3/klisten.cpp
        kernel/jak3/kmachine.cpp
        kernel/jak3/kmachine_extras.cpp
        kernel/jak3/kmalloc.cpp
        kernel/jak3/kmemcard.cpp
        kernel/jak3/kprint.cpp
        kernel/jak3/kscheme.cpp
        kernel/jak3/ksocket.cpp
        kernel/jak3/ksound.cpp
        kernel/jakx/fileio.cpp
        kernel/jakx/kboot.cpp
        kernel/jakx/kdgo.cpp
        kernel/jakx/kdsnetm.cpp
        kernel/jakx/klink.cpp
        kernel/jakx/klisten.cpp
        kernel/jakx/kmachine.cpp
        kernel/jakx/kmachine_extras.cpp
        kernel/jakx/kmalloc.cpp
        kernel/jakx/kmemcard.cpp
        kernel/jakx/kprint.cpp
        kernel/jakx/kscheme.cpp
        kernel/jakx/ksocket.cpp
        kernel/jakx/ksound.cpp
        mips2c/jak1_functions/bones.cpp
        mips2c/jak1_functions/collide_cache.cpp
        mips2c/jak1_functions/collide_edge_grab.cpp
        mips2c/jak1_functions/collide_func.cpp
        mips2c/jak1_functions/collide_mesh.cpp
        mips2c/jak1_functions/collide_probe.cpp
        mips2c/jak1_functions/draw_string.cpp
        mips2c/jak1_functions/generic_effect.cpp
        mips2c/jak1_functions/generic_effect2.cpp
        mips2c/jak1_functions/generic_merc.cpp
        mips2c/jak1_functions/generic_tie.cpp
        mips2c/jak1_functions/joint.cpp
        mips2c/jak1_functions/merc_blend_shape.cpp
        mips2c/jak1_functions/ocean_vu0.cpp
        mips2c/jak1_functions/ocean.cpp
        mips2c/jak1_functions/ripple.cpp
        mips2c/jak1_functions/shadow.cpp
        mips2c/jak1_functions/sky_tng.cpp
        mips2c/jak1_functions/sparticle_launcher.cpp
        mips2c/jak1_functions/sparticle.cpp
        mips2c/jak1_functions/test_func.cpp
        mips2c/jak1_functions/texture.cpp
        mips2c/jak1_functions/tfrag.cpp
        mips2c/jak1_functions/tie_methods.cpp
        mips2c/jak1_functions/time_of_day.cpp
        mips2c/jak2_functions/bones.cpp
        mips2c/jak2_functions/collide_cache.cpp
        mips2c/jak2_functions/collide_edge_grab.cpp
        mips2c/jak2_functions/collide_func.cpp
        mips2c/jak2_functions/collide_hash.cpp
        mips2c/jak2_functions/collide_mesh.cpp
        mips2c/jak2_functions/debug.cpp
        mips2c/jak2_functions/font.cpp
        mips2c/jak2_functions/foreground.cpp
        mips2c/jak2_functions/generic_effect.cpp
        mips2c/jak2_functions/generic_merc.cpp
        mips2c/jak2_functions/joint.cpp
        mips2c/jak2_functions/lights.cpp
        mips2c/jak2_functions/merc_blend_shape.cpp
        mips2c/jak2_functions/nav_control.cpp
        mips2c/jak2_functions/nav_mesh.cpp
        mips2c/jak2_functions/ocean_vu0.cpp
        mips2c/jak2_functions/ocean.cpp
        mips2c/jak2_functions/ripple.cpp
        mips2c/jak2_functions/shadow.cpp
        mips2c/jak2_functions/sky.cpp
        mips2c/jak2_functions/sparticle_launcher.cpp
        mips2c/jak2_functions/sparticle.cpp
        mips2c/jak2_functions/spatial_hash.cpp
        mips2c/jak2_functions/squid.cpp
        mips2c/jak2_functions/texture.cpp
        mips2c/jak2_functions/vortex.cpp
        mips2c/jak3_functions/collide_func.cpp
        mips2c/jak3_functions/debug.cpp
        mips2c/jak3_functions/font.cpp
        mips2c/jak3_functions/foreground.cpp
        mips2c/jak3_functions/generic_effect.cpp
        mips2c/jak3_functions/joint.cpp
        mips2c/jak3_functions/lights.cpp
        mips2c/jak3_functions/sky.cpp
        mips2c/jak3_functions/texture.cpp
        mips2c/jak3_functions/particle_curves.cpp
        mips2c/jak3_functions/cloth.cpp
        mips2c/jak3_functions/collide_cache.cpp
        mips2c/jak3_functions/collide_hash.cpp
        mips2c/jak3_functions/collide_edge_grab.cpp
        mips2c/jak3_functions/collide_mesh.cpp
        mips2c/jak3_functions/spatial_hash.cpp
        mips2c/jak3_functions/sparticle.cpp
        mips2c/jak3_functions/sparticle_launcher.cpp
        mips2c/jak3_functions/nav_control.cpp
        mips2c/jak3_functions/nav_engine.cpp
        mips2c/jak3_functions/merc_blend_shape.cpp
        mips2c/jak3_functions/wvehicle_part.cpp
        mips2c/jak3_functions/ripple.cpp
        mips2c/jak3_functions/shadow.cpp
        mips2c/jak3_functions/ocean.cpp
        mips2c/jak3_functions/ocean_vu0.cpp
        mips2c/jak3_functions/generic_merc.cpp
        mips2c/jakx_functions/collide_func.cpp
        mips2c/jakx_functions/debug.cpp
        mips2c/jakx_functions/font.cpp
        mips2c/jakx_functions/generic_effect.cpp
        mips2c/jakx_functions/joint.cpp
        mips2c/jakx_functions/lights.cpp
        mips2c/jakx_functions/sky.cpp
        mips2c/jakx_functions/texture.cpp
        mips2c/jakx_functions/particle_curves.cpp
        mips2c/jakx_functions/cloth.cpp
        mips2c/jakx_functions/collide_cache.cpp
        mips2c/jakx_functions/collide_hash.cpp
        mips2c/jakx_functions/collide_mesh.cpp
        mips2c/jakx_functions/spatial_hash.cpp
        mips2c/jakx_functions/sparticle.cpp
        mips2c/jakx_functions/sparticle_launcher.cpp
        mips2c/jakx_functions/nav_control.cpp
        mips2c/jakx_functions/nav_engine.cpp
        mips2c/jakx_functions/merc_blend_shape.cpp
        mips2c/jakx_functions/wvehicle_part.cpp
        mips2c/jakx_functions/ripple.cpp
        mips2c/jakx_functions/shadow.cpp
        mips2c/jakx_functions/ocean.cpp
        mips2c/jakx_functions/generic_merc.cpp
        mips2c/mips2c_table.cpp
        overlord/common/dma.cpp
        overlord/common/fake_iso.cpp
        overlord/common/iso_api.cpp
        overlord/common/iso.cpp
        overlord/common/isocommon.cpp
        overlord/common/989_plugins/plugin_strv.cpp
        overlord/common/overlord.cpp
        overlord/common/sbank.cpp
        overlord/common/soundcommon.cpp
        overlord/common/srpc.cpp
        overlord/common/ssound.cpp
        overlord/jak1/dma.cpp
        overlord/jak1/fake_iso.cpp
        overlord/jak1/iso_api.cpp
        overlord/jak1/iso_queue.cpp
        overlord/jak1/iso.cpp
        overlord/jak1/isocommon.cpp
        overlord/jak1/overlord.cpp
        overlord/jak1/ramdisk.cpp
        overlord/jak1/srpc.cpp
        overlord/jak1/ssound.cpp
        overlord/jak1/stream.cpp
        overlord/jak2/dma.cpp
        overlord/jak2/iso_api.cpp
        overlord/jak2/iso_cd.cpp
        overlord/jak2/iso_queue.cpp
        overlord/jak2/iso.cpp
        overlord/jak2/list.cpp
        overlord/jak2/overlord.cpp
        overlord/jak2/pages.cpp
        overlord/jak2/989_plugins/plugin_strv.cpp
        overlord/jak2/spustreams.cpp
        overlord/jak2/srpc.cpp
        overlord/jak2/ssound.cpp
        overlord/jak2/stream.cpp
        overlord/jak2/streamlfo.cpp
        overlord/jak2/streamlist.cpp
        overlord/jak2/vag.cpp
        overlord/jak3/overlord.cpp
        overlord/jak3/pagemanager.cpp
        overlord/jak3/iso_cd.cpp
        overlord/jak3/dma.cpp
        overlord/jak3/iso.cpp
        overlord/jak3/iso_queue.cpp
        overlord/jak3/srpc.cpp
        overlord/jak3/vag.cpp
        overlord/jak3/ssound.cpp
        overlord/jak3/iso_api.cpp
        overlord/jak3/spustreams.cpp
        overlord/jak3/list.cpp
        overlord/jak3/vblank_handler.cpp
        overlord/jak3/dvd_driver.cpp
        overlord/jak3/basefile.cpp
        overlord/jak3/basefilesystem.cpp
        overlord/jak3/ramdisk.cpp
        overlord/jak3/isocommon.cpp
        overlord/jak3/init.cpp
        overlord/jak3/stream.cpp
        overlord/jak3/sbank.cpp
        overlord/jak3/soundcommon.cpp
        overlord/jak3/streamlist.cpp
        overlord/jak3/989_plugins/plugin_strv.cpp
        overlord/jakx/overlord.cpp
        overlord/jakx/pagemanager.cpp
        overlord/jakx/iso_cd.cpp
        overlord/jakx/dma.cpp
        overlord/jakx/iso.cpp
        overlord/jakx/iso_queue.cpp
        overlord/jakx/srpc.cpp
        overlord/jakx/vag.cpp
        overlord/jakx/ssound.cpp
        overlord/jakx/iso_api.cpp
        overlord/jakx/spustreams.cpp
        overlord/jakx/list.cpp
        overlord/jakx/vblank_handler.cpp
        overlord/jakx/dvd_driver.cpp
        overlord/jakx/basefile.cpp
        overlord/jakx/basefilesystem.cpp
        overlord/jakx/ramdisk.cpp
        overlord/jakx/isocommon.cpp
        overlord/jakx/init.cpp
        overlord/jakx/stream.cpp
        overlord/jakx/sbank.cpp
        overlord/jakx/soundcommon.cpp
        overlord/jakx/streamlist.cpp
        runtime.cpp
        sce/deci2.cpp
        sce/iop.cpp
        sce/libcdvd_ee.cpp
        sce/libdma.cpp
        sce/libgraph.cpp
        sce/libpad.cpp
        sce/libscf.cpp
        sce/sif_ee_memcard.cpp
        sce/sif_ee.cpp
        sce/stubs.cpp
        settings/settings.cpp
        system/background_worker.cpp
        system/Deci2Server.cpp
        system/hid/devices/dualsense_effects.cpp
        system/hid/devices/game_controller.cpp
        system/hid/devices/keyboard.cpp
        system/hid/devices/mouse.cpp
        system/hid/display_manager.cpp
        system/hid/input_bindings.cpp
        system/hid/input_manager.cpp
        system/hid/sdl_util.cpp
        system/IOP_Kernel.cpp
        system/iop_thread.cpp
        system/SystemThread.cpp
        tools/filter_menu/filter_menu.cpp
        tools/subtitle_editor/subtitle_editor_db.cpp
        tools/subtitle_editor/subtitle_editor_repl_client.cpp
        tools/subtitle_editor/subtitle_editor.cpp
        )

add_subdirectory(sound)

# we build the runtime as a static library.
if(VITA)
    # The renderer draws with vitaGL (vita/vitagl.cmake, docs/vita/README.md). Without it
    # (OG_VITA_RENDERER=OFF) the game runs as with --no-display.
    option(OG_VITA_RENDERER "Vita: build the renderer, on vitaGL" ON)
    if(OG_VITA_RENDERER)
        list(FILTER RUNTIME_SOURCE EXCLUDE REGEX "^graphics/gfx_test.cpp$")
        add_library(runtime STATIC ${RUNTIME_SOURCE}
            graphics/vitagl_compat.cpp
            graphics/opengl_renderer/vita_glsl.cpp
            vita/vita_commands.cpp
            vita/vita_display.cpp
            vita/vita_input.cpp
            vita/vita_kernel.cpp
            vita/vita_mips2c.cpp
            vita/vita_perf.cpp
            vita/vita_platform.cpp
            vita/vita_stubs.cpp)
        include(${PROJECT_SOURCE_DIR}/vita/vitagl.cmake)
        add_dependencies(runtime og_vitagl_build)
        option(OG_VITA_GL_TRACE "Vita: log texture and buffer uploads and draws (vitagl_compat.h)" OFF)
        if(OG_VITA_GL_TRACE)
            target_compile_definitions(runtime PUBLIC OG_VITA_GL_TRACE)
        endif()
    else()
        list(FILTER RUNTIME_SOURCE EXCLUDE REGEX "^graphics/(opengl_renderer|pipelines)/|^graphics/gfx_test.cpp$|^tools/")
        add_library(runtime STATIC ${RUNTIME_SOURCE}
            vita/vita_commands.cpp
            vita/vita_input.cpp
            vita/vita_kernel.cpp
            vita/vita_mips2c.cpp
            vita/vita_perf.cpp
            vita/vita_platform.cpp
            vita/vita_stubs.cpp)
        target_compile_definitions(runtime PUBLIC OG_VITA_NO_RENDERER)
    endif()
elseif(ANDROID)
    # Android only has OpenGL ES
    add_library(runtime STATIC ${RUNTIME_SOURCE} android/activity.cpp
        "../third-party/glad-gles/src/glad.c")
    target_compile_definitions(runtime PUBLIC OG_GLES)
else()
    add_library(runtime STATIC ${RUNTIME_SOURCE} "../third-party/glad/src/glad.c")
endif()

# vita/scripts/vita-replay.py compares the game's floats on the desktop with the Vita's, whose
# Cortex-A9 (VFPv3, NEON) has no fused multiply-add. clang fuses a * b + c in C++ by default on
# arm64, so OG_NO_FP_CONTRACT builds Jak 1's mips2c code without it, for that comparison. Off by
# default: the desktop game is unchanged.
option(OG_NO_FP_CONTRACT "Build Jak 1's mips2c code without fused multiply-adds" OFF)
if(OG_NO_FP_CONTRACT AND NOT VITA)
    file(GLOB OG_JAK1_MIPS2C CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/mips2c/jak1_functions/*.cpp")
    set_source_files_properties(${OG_JAK1_MIPS2C} PROPERTIES COMPILE_OPTIONS "-ffp-contract=off")
endif()

if(VITA)
    target_link_libraries(runtime common fmt SDL3::SDL3 discord-rpc sound stb_image libco)
    if(OG_VITA_RENDERER)
        # ImGui's core, without its SDL and OpenGL backends (the Vita draws no debug windows)
        target_link_libraries(runtime imgui ${OG_VITAGL_LIBS})
    endif()
else()
target_link_libraries(runtime common fmt SDL3::SDL3 imgui discord-rpc sound stb_image libco)
endif()
if(OG_WEB_REQUESTS)
    target_link_libraries(runtime libcurl)
    target_compile_definitions(runtime PRIVATE OG_WEB_REQUESTS)
endif()
if(WIN32)
    target_link_libraries(runtime mman)
elseif(VITA)
    target_link_libraries(runtime pthread)
elseif(ANDROID)
    # bionic provides pthreads in libc
    target_link_libraries(runtime dl)
else()
    target_link_libraries(runtime pthread dl)
endif()

if(VITA)
    include("${VITASDK}/share/vita.cmake" REQUIRED)
    add_executable(gk main.cpp)
    # The game this build runs (one per VPK: each game's code from goal2c is linked in, and the
    # games' files share names): jak1 (OGVT00010), jak2 (OGVT00020, preset Release-vita-jak2) or
    # jak3 (OGVT00030, preset Release-vita-jak3)
    set(OG_VITA_GAME "jak1" CACHE STRING "Vita: the game the runtime runs (jak1, jak2 or jak3)")
    set_property(CACHE OG_VITA_GAME PROPERTY STRINGS jak1 jak2 jak3)
    target_compile_definitions(gk PRIVATE OG_VITA_GAME="${OG_VITA_GAME}")
    target_compile_definitions(runtime PRIVATE OG_VITA_GAME="${OG_VITA_GAME}")
    if(OG_VITA_GAME STREQUAL "jak2")
        set(OG_VITA_TITLE_ID OGVT00020)
        set(OG_VITA_TITLE "OpenGOAL Jak II")
    elseif(OG_VITA_GAME STREQUAL "jak3")
        set(OG_VITA_TITLE_ID OGVT00030)
        set(OG_VITA_TITLE "OpenGOAL Jak 3")
    else()
        set(OG_VITA_TITLE_ID OGVT00010)
        set(OG_VITA_TITLE "OpenGOAL")
    endif()
    # The game's GOAL code from goal2c (vita/scripts/vita-goal2c.py): its LLVM IR (<obj>.ll, built
    # with clang, the default) or its C (<obj>.c, with --backend c), whichever the folder holds.
    # Without it the runtime builds, but can't run the game.
    set(OG_VITA_GOAL2C_DIR "${PROJECT_SOURCE_DIR}/out/goal2c/vita/${OG_VITA_GAME}" CACHE PATH
        "goal2c's code for the game (vita/scripts/vita-goal2c.py)")
    set(OG_VITA_CLANG "" CACHE FILEPATH "clang for goal2c's LLVM IR (mise's conda:clang)")
    if(EXISTS "${OG_VITA_GOAL2C_DIR}/registry.c")
        file(GLOB OG_VITA_GOAL2C_IR CONFIGURE_DEPENDS "${OG_VITA_GOAL2C_DIR}/*.ll")
        list(LENGTH OG_VITA_GOAL2C_IR OG_VITA_GOAL2C_IR_COUNT)
        if(OG_VITA_GOAL2C_IR_COUNT GREATER 0)
            if(NOT OG_VITA_CLANG)
                message(FATAL_ERROR "Vita: goal2c's LLVM IR needs a clang: -DOG_VITA_CLANG=<clang> "
                                    "(mise run vita:runtime passes mise's)")
            endif()
            message(STATUS "Vita: ${OG_VITA_GOAL2C_IR_COUNT} files of goal2c LLVM IR from "
                           "${OG_VITA_GOAL2C_DIR}, with ${OG_VITA_CLANG}")
            # The IR has no target: clang builds it for the Vita's Cortex-A9 (Thumb-2, as gcc's
            # default, NEON and hard float, the AAPCS-VFP that VitaSDK uses), as the phase 0 bench
            # (vita/CMakeLists.txt). Its objects link with gcc's as they are.
            set(OG_VITA_GOAL2C_OBJS "")
            foreach(ll ${OG_VITA_GOAL2C_IR})
                get_filename_component(stem "${ll}" NAME_WE)
                set(o "${CMAKE_CURRENT_BINARY_DIR}/goal2c-ll/${stem}.o")
                add_custom_command(
                    OUTPUT "${o}"
                    COMMAND "${OG_VITA_CLANG}" --target=armv7a-none-eabihf -mthumb -mcpu=cortex-a9
                            -mfpu=neon -mfloat-abi=hard -O2 -Wno-override-module -c -x ir "${ll}"
                            -o "${o}"
                    DEPENDS "${ll}"
                    COMMENT "clang ${stem}.ll"
                    VERBATIM)
                list(APPEND OG_VITA_GOAL2C_OBJS "${o}")
            endforeach()
            file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/goal2c-ll")
            add_library(goal2c_jak1 OBJECT "${OG_VITA_GOAL2C_DIR}/registry.c")
            target_include_directories(goal2c_jak1 PRIVATE ${PROJECT_SOURCE_DIR}/goalc/c_backend/runtime)
            target_compile_options(goal2c_jak1 PRIVATE -std=gnu11 -O2 -w)
            target_sources(gk PRIVATE $<TARGET_OBJECTS:goal2c_jak1> ${OG_VITA_GOAL2C_OBJS})
            set_source_files_properties(${OG_VITA_GOAL2C_OBJS} PROPERTIES EXTERNAL_OBJECT TRUE
                                        GENERATED TRUE)
        else()
            file(GLOB OG_VITA_GOAL2C_SOURCES CONFIGURE_DEPENDS "${OG_VITA_GOAL2C_DIR}/*.c")
            list(LENGTH OG_VITA_GOAL2C_SOURCES OG_VITA_GOAL2C_COUNT)
            message(STATUS "Vita: ${OG_VITA_GOAL2C_COUNT} files of goal2c C from ${OG_VITA_GOAL2C_DIR}")
            add_library(goal2c_jak1 OBJECT ${OG_VITA_GOAL2C_SOURCES})
            target_include_directories(goal2c_jak1 PRIVATE ${PROJECT_SOURCE_DIR}/goalc/c_backend/runtime)
            # The edge cases (NaN compares, float to int, fmin/fmax) follow goalc's arm64 backend,
            # the one the C was translated from, so traces can be compared with an arm64 desktop.
            target_compile_definitions(goal2c_jak1 PRIVATE G2C_NATIVE_PP G2C_SEM_ARM64 G2C_NATIVE_CHECK)
            target_compile_options(goal2c_jak1 PRIVATE -std=gnu11 -O2 -g -fno-strict-aliasing -w)
            target_sources(gk PRIVATE $<TARGET_OBJECTS:goal2c_jak1>)
        endif()
    else()
        message(WARNING "Vita: no goal2c C in ${OG_VITA_GOAL2C_DIR}: the runtime won't run the game "
                        "(run vita/scripts/vita-goal2c.py)")
    endif()
    # libstdc++ only sees pthreads (std::thread, mutexes) with all of libpthread linked in
    target_link_libraries(gk runtime -Wl,--whole-archive pthread -Wl,--no-whole-archive
        SceIofilemgr_stub SceLibKernel_stub SceKernelThreadMgr_stub SceSysmodule_stub
        SceAppMgr_stub SceAppUtil_stub ScePower_stub SceCtrl_stub SceTouch_stub SceAudio_stub
        SceNet_stub SceNetCtl_stub
        m z)
    # Drop unused code (with the renderer it's ~18 MB). Besides the size: vita-elf-create needs a few
    # KB free after the code segment, before the data segment's 64 KB boundary, and fails when the
    # code ends just short of it (as the replay app found, vita/CMakeLists.txt).
    target_compile_options(runtime PRIVATE -ffunction-sections -fdata-sections)
    target_link_options(gk PRIVATE -Wl,--gc-sections)
    # That room, always: the toolchain's default linker script with 8 KB more before the data
    # segment's alignment, so vita-elf-create never finds the code ending just short of it.
    execute_process(COMMAND "${CMAKE_LINKER}" --verbose OUTPUT_VARIABLE og_vita_ld_verbose)
    string(REGEX REPLACE "^.*\n=+\n(.*)\n=+\n.*$" "\\1" og_vita_ld_script "${og_vita_ld_verbose}")
    string(REPLACE ". = DATA_SEGMENT_ALIGN (" ". = . + 0x2000;\n  . = DATA_SEGMENT_ALIGN ("
                   og_vita_ld_script "${og_vita_ld_script}")
    if(NOT og_vita_ld_script MATCHES "\\. = \\. \\+ 0x2000;")
        message(FATAL_ERROR "couldn't add room before the data segment to the default linker script")
    endif()
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/gk-vita.ld" "${og_vita_ld_script}")
    target_link_options(gk PRIVATE "-Wl,-T,${CMAKE_CURRENT_BINARY_DIR}/gk-vita.ld")
    # OG_VITA_BIG_ALLOCS's log of big allocations, the heap's growth with the allocation that
    # grew it, OG_VITA_HEAP_MAP's callers, and the level heap (game/vita/vita_platform.cpp)
    target_link_options(gk PRIVATE -Wl,--wrap=malloc -Wl,--wrap=memalign -Wl,--wrap=_Znwj
                        -Wl,--wrap=_Znaj -Wl,--wrap=_sbrk_r -Wl,--wrap=_malloc_r
                        -Wl,--wrap=_realloc_r -Wl,--wrap=_free_r -Wl,--wrap=_calloc_r
                        -Wl,--wrap=_memalign_r -Wl,--wrap=_ZnwjSt11align_val_t
                        -Wl,--wrap=_ZnajSt11align_val_t)
    if(OG_VITA_RENDERER)
        # vitaGL's copies to address 0 are skipped and logged (game/vita/vita_display.cpp)
        target_link_options(gk PRIVATE -Wl,--wrap=sceClibMemcpy -Wl,--wrap=sceDmacMemcpy)
    endif()
    # Extended memory mode (ATTRIBUTE2 = 12): GOAL memory and two levels need more than the 256 MB
    # of a normal app (docs/vita/ROADMAP.md)
    set(VITA_MKSFOEX_FLAGS "-d ATTRIBUTE2=12")
    vita_create_self(eboot.bin gk UNSAFE)
    # the renderer's shaders, at their path in the repository (Shader.cpp reads them from app0:)
    set(OG_VITA_VPK_FILES "")
    if(OG_VITA_RENDERER)
        file(GLOB og_shader_files RELATIVE "${PROJECT_SOURCE_DIR}"
            "${PROJECT_SOURCE_DIR}/game/graphics/opengl_renderer/shaders/*")
        list(APPEND OG_VITA_VPK_FILES FILE)
        foreach(f ${og_shader_files})
            list(APPEND OG_VITA_VPK_FILES "${PROJECT_SOURCE_DIR}/${f}" "${f}")
        endforeach()
    endif()
    vita_create_vpk(opengoal.vpk ${OG_VITA_TITLE_ID} eboot.bin
        VERSION 00.01
        NAME "${OG_VITA_TITLE}"
        ${OG_VITA_VPK_FILES})
elseif(ANDROID)
    # SDLActivity loads libmain.so and calls its main()
    add_library(gk SHARED main.cpp android/logcat.cpp)
    set_target_properties(gk PROPERTIES OUTPUT_NAME main)
    target_link_libraries(gk runtime android log GLESv3 EGL)
    # The app's launcher runs the extractor through this (NativeProcess.kt)
    add_library(og_process SHARED android/process_jni.cpp)
else()
    add_executable(gk main.cpp)
    target_link_libraries(gk runtime)
    # draws a frame capture without the game (graphics/opengl_renderer/FrameCapture.h)
    add_executable(render-replay tools/render_replay/render_replay.cpp)
    target_link_libraries(render-replay runtime)
endif()
if(WIN32)
    set_target_properties(gk PROPERTIES VS_DPI_AWARE "PerMonitor")
endif()
