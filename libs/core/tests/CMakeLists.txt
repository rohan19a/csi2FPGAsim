add_executable(csi2sim_core_tests
  test_axis.cpp
  test_codec.cpp
  test_frame_io.cpp
  test_packet.cpp
  test_payload.cpp
  test_ppi.cpp)
target_link_libraries(csi2sim_core_tests PRIVATE csi2sim::core csi2sim::doctest_main)
csi2sim_configure_target(csi2sim_core_tests)
add_test(NAME csi2sim_core_tests COMMAND csi2sim_core_tests)
