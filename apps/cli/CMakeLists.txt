# The `csi2sim` command-line tool (DESIGN §11).
add_executable(csi2sim_cli main.cpp)
set_target_properties(csi2sim_cli PROPERTIES OUTPUT_NAME csi2sim)
target_link_libraries(csi2sim_cli PRIVATE csi2sim::core)
csi2sim_configure_target(csi2sim_cli)

find_program(CSI2SIM_FFMPEG ffmpeg)
if(CSI2SIM_BUILD_TESTS AND CSI2SIM_FFMPEG)
  add_test(NAME csi2sim_cli_roundtrip
           COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/cli_roundtrip.sh $<TARGET_FILE:csi2sim_cli>)
endif()
