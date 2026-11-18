# csi2sim::core: frames, video I/O, CSI-2 packets, PPI lanes, AXI4-Stream beats.
# No Verilator, no GUI (DESIGN §2).

add_library(csi2sim_core STATIC
  src/frame.cpp
  src/detail/subprocess.cpp
  src/io/frame_io.cpp
  src/csi2/packet.cpp
  src/csi2/payload.cpp
  src/csi2/encoder.cpp
  src/csi2/decoder.cpp
  src/phy/ppi.cpp
  src/video/axis_video.cpp)
add_library(csi2sim::core ALIAS csi2sim_core)
target_include_directories(csi2sim_core
  PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include
  PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_features(csi2sim_core PUBLIC cxx_std_20)
csi2sim_configure_target(csi2sim_core)

if(CSI2SIM_BUILD_TESTS)
  add_subdirectory(tests)
endif()
