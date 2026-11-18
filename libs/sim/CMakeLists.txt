# csi2sim::sim: header-only Verilator scheduler, port binding and AXIS/PPI components
# (DESIGN §9). Consumers also need verilated.h; csi2sim_add_testbench() provides it.

add_library(csi2sim_sim INTERFACE)
add_library(csi2sim::sim ALIAS csi2sim_sim)
target_include_directories(csi2sim_sim INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(csi2sim_sim INTERFACE csi2sim::core)
