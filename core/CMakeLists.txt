cmake_minimum_required(VERSION 3.20)

project(core LANGUAGES CXX)

# Core UI subsystem (ImGui + ImPlot + backend)
if(NOT RFSIM_FTLC)
    add_library(core STATIC
        src/core.cpp
        src/ui_theme.cpp
    )

    add_library(simulator::core ALIAS core)
endif()

# UI-free colour token header (core/include/ui_tokens.h). INTERFACE target so
# UI-free consumers such as node_graph_engine include the tokens without
# linking the ImGui/GLFW core.
add_library(ui_tokens INTERFACE)
target_include_directories(ui_tokens INTERFACE ${PROJECT_SOURCE_DIR}/include)
add_library(simulator::ui_tokens ALIAS ui_tokens)

if(NOT RFSIM_FTLC)
    # --------------------------------------------------
    # Include directories
    # --------------------------------------------------
    target_include_directories(core
        PUBLIC
            ${PROJECT_SOURCE_DIR}/include       # core public headers
        PRIVATE
            ${imgui_SOURCE_DIR}
            ${imgui_SOURCE_DIR}/backends
            ${implot_SOURCE_DIR}
            ${glfw_SOURCE_DIR}/include
    )

    # --------------------------------------------------
    # Link required UI libraries
    # --------------------------------------------------
    target_link_libraries(core
        PUBLIC
            imgui
            implot
            glfw
            OpenGL::GL
            common
            simulator::layout
    )

    # Optional: group UI dependencies into a folder in IDEs
    set_target_properties(core PROPERTIES FOLDER "UI")
endif()
