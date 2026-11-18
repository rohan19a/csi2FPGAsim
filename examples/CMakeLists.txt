# Verilator examples, one folder per RTL design (DESIGN §3).
find_program(CSI2SIM_VERILATOR verilator HINTS $ENV{VERILATOR_ROOT}/bin)
if(NOT CSI2SIM_VERILATOR)
  message(WARNING "Verilator not found: examples disabled")
  return()
endif()

option(CSI2SIM_EXAMPLES_TRACE "Build examples with FST trace support" OFF)
set(_trace)
if(CSI2SIM_EXAMPLES_TRACE)
  set(_trace TRACE)
endif()

# ---- axis_invert: AXI4-Stream video through an inverter -----------------------
set(_invert_rtl ${CMAKE_CURRENT_SOURCE_DIR}/axis_invert/rtl/axis_video_invert.sv)

csi2sim_add_testbench(tb_axis_invert
  TOP axis_video_invert
  RTL ${_invert_rtl}
  SOURCES axis_invert/tb_axis_invert.cpp
  PARAMS DATA_W=16
  ${_trace})

# Live GUI around the same RTL (DESIGN §15).
if(CSI2SIM_BUILD_VIEWER)
  csi2sim_add_testbench(view_axis_invert
    TOP axis_video_invert
    RTL ${_invert_rtl}
    SOURCES axis_invert/view_axis_invert.cpp
    PARAMS DATA_W=16
    STANDALONE
    ${_trace})
  target_link_libraries(view_axis_invert PRIVATE csi2sim::viewer)
  add_test(NAME view_axis_invert_headless
           COMMAND view_axis_invert --headless 3 --size 320x180
           WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
endif()

# ---- ppi_loopback: CSI-2 lanes through registered RTL, built per lane count ---
foreach(lanes 1 2 4)
  csi2sim_add_testbench(tb_ppi_loopback_l${lanes}
    TOP ppi_loopback
    RTL ${CMAKE_CURRENT_SOURCE_DIR}/ppi_loopback/rtl/ppi_loopback.sv
    SOURCES ppi_loopback/tb_ppi_loopback.cpp
    PARAMS LANES=${lanes}
    ${_trace})
  target_compile_definitions(tb_ppi_loopback_l${lanes} PRIVATE TB_LANES=${lanes})
endforeach()
