# Vendored dependencies. Included as SYSTEM so their headers never trigger project
# warnings; never formatted or linted (DESIGN §3, §4).

# doctest 2.4.11 (MIT): header-only test framework, plus a prebuilt main().
add_library(csi2sim_doctest INTERFACE)
add_library(csi2sim::doctest ALIAS csi2sim_doctest)
target_include_directories(csi2sim_doctest SYSTEM INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/doctest)

add_library(csi2sim_doctest_main STATIC doctest/doctest_main.cpp)
add_library(csi2sim::doctest_main ALIAS csi2sim_doctest_main)
target_link_libraries(csi2sim_doctest_main PUBLIC csi2sim_doctest)
target_compile_features(csi2sim_doctest_main PUBLIC cxx_std_20)

# Dear ImGui v1.91.9b (MIT) with the SDL3 platform and SDL_Renderer3 backends.
if(CSI2SIM_BUILD_VIEWER)
  set(_imgui ${CMAKE_CURRENT_SOURCE_DIR}/imgui)
  add_library(csi2sim_imgui STATIC
    ${_imgui}/imgui.cpp
    ${_imgui}/imgui_draw.cpp
    ${_imgui}/imgui_tables.cpp
    ${_imgui}/imgui_widgets.cpp
    ${_imgui}/backends/imgui_impl_sdl3.cpp
    ${_imgui}/backends/imgui_impl_sdlrenderer3.cpp)
  target_include_directories(csi2sim_imgui SYSTEM PUBLIC ${_imgui} ${_imgui}/backends)
  target_link_libraries(csi2sim_imgui PUBLIC SDL3::SDL3)
endif()
