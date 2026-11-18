# csi2sim_enable_coverage(<target>)
#
# CSI2SIM_ENABLE_COVERAGE instruments the target. Use with a Debug build, since
# optimisation distorts line coverage. Clang: source-based coverage (run the tests with
# LLVM_PROFILE_FILE set, then llvm-profdata merge + llvm-cov report). GCC: gcov (lcov).

function(csi2sim_enable_coverage target)
  if(NOT CSI2SIM_ENABLE_COVERAGE)
    return()
  endif()
  get_target_property(type ${target} TYPE)
  if(type STREQUAL "INTERFACE_LIBRARY")
    return()
  endif()
  if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    target_compile_options(${target} PRIVATE -fprofile-instr-generate -fcoverage-mapping)
    target_link_options(${target} PRIVATE -fprofile-instr-generate)
  elseif(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    target_compile_options(${target} PRIVATE --coverage)
    target_link_options(${target} PRIVATE --coverage)
  else()
    message(WARNING "csi2sim: coverage is not supported for ${CMAKE_CXX_COMPILER_ID}")
  endif()
endfunction()
