if(VITA)
    # The PS Vita draws no debug windows: ImGui's core only, without the SDL and OpenGL backends
    add_library(imgui
            imgui.cpp
            imgui_draw.cpp
            imgui_tables.cpp
            imgui_widgets.cpp
            imgui_stdlib.cpp
            imgui_style.cpp)
    # no shell to open links with
    target_compile_definitions(imgui PRIVATE IMGUI_DISABLE_DEFAULT_SHELL_FUNCTIONS)
else()
add_library(imgui
        imgui.cpp
        imgui_draw.cpp
        imgui_tables.cpp
        imgui_widgets.cpp
        imgui_impl_sdl3.cpp
        imgui_impl_opengl3.cpp
        imgui_stdlib.cpp
        imgui_style.cpp)

target_link_libraries(imgui SDL3::SDL3)
endif()
