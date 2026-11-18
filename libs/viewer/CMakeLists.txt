# csi2sim::viewer_model: the GUI-independent half of the viewer (DESIGN §15): snapshot
# exchange, pipeline interface, packet inspection, live painting, RGBA conversion.
# Pure C++, so it is always built and unit-tested without SDL.
add_library(csi2sim_viewer_model STATIC
  src/board.cpp
  src/image.cpp
  src/pipeline.cpp)
add_library(csi2sim::viewer_model ALIAS csi2sim_viewer_model)
target_include_directories(csi2sim_viewer_model PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(csi2sim_viewer_model PUBLIC csi2sim::core)
csi2sim_configure_target(csi2sim_viewer_model)

# csi2sim::viewer: the SDL3 + Dear ImGui window. video_pipeline.hpp (header-only) also
# needs csi2sim::sim and a Verilated model, which the viewer executable provides.
if(CSI2SIM_BUILD_VIEWER)
  add_library(csi2sim_viewer STATIC src/viewer.cpp)
  add_library(csi2sim::viewer ALIAS csi2sim_viewer)
  target_link_libraries(csi2sim_viewer
    PUBLIC csi2sim::viewer_model csi2sim::sim
    PRIVATE csi2sim_imgui)
  csi2sim_configure_target(csi2sim_viewer)
endif()

if(CSI2SIM_BUILD_TESTS)
  add_subdirectory(tests)
endif()
