# csi2sim_enable_static_analysis(<target>)
#
# CSI2SIM_ENABLE_CLANG_TIDY: run clang-tidy (configured by .clang-tidy) on every
# translation unit of the target as it compiles.
# CSI2SIM_ENABLE_CPPCHECK: run cppcheck the same way (all checks, inline suppressions).

if(CSI2SIM_ENABLE_CLANG_TIDY)
  find_program(CSI2SIM_CLANG_TIDY NAMES clang-tidy
               HINTS /opt/homebrew/opt/llvm/bin /usr/local/opt/llvm/bin)
  if(NOT CSI2SIM_CLANG_TIDY)
    message(FATAL_ERROR "CSI2SIM_ENABLE_CLANG_TIDY is ON but clang-tidy was not found")
  endif()
  # macOS with a non-Apple clang-tidy (e.g. Homebrew LLVM): point it at the SDK
  # that Apple clang compiles against. CMake 4 no longer passes -isysroot unless
  # CMAKE_OSX_SYSROOT is set, and when CMake runs clang-tidy it would otherwise
  # pair LLVM's own libc++ headers with the SDK's C headers (FLT_MIN and friends
  # then go missing).
  set(_csi2sim_tidy_sysroot "${CMAKE_OSX_SYSROOT}")
  if(APPLE AND NOT _csi2sim_tidy_sysroot)
    execute_process(COMMAND xcrun --show-sdk-path
                    OUTPUT_VARIABLE _csi2sim_tidy_sysroot
                    OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
  endif()
endif()
if(CSI2SIM_ENABLE_CPPCHECK)
  find_program(CSI2SIM_CPPCHECK NAMES cppcheck)
  if(NOT CSI2SIM_CPPCHECK)
    message(FATAL_ERROR "CSI2SIM_ENABLE_CPPCHECK is ON but cppcheck was not found "
                        "(brew install cppcheck)")
  endif()
endif()

function(csi2sim_enable_static_analysis target)
  get_target_property(type ${target} TYPE)
  if(type STREQUAL "INTERFACE_LIBRARY")
    return()
  endif()
  if(CSI2SIM_ENABLE_CLANG_TIDY)
    set(tidy "${CSI2SIM_CLANG_TIDY}")
    if(_csi2sim_tidy_sysroot)
      list(APPEND tidy "--extra-arg=-isysroot${_csi2sim_tidy_sysroot}")
      if(EXISTS "${_csi2sim_tidy_sysroot}/usr/include/c++/v1")
        list(APPEND tidy
             "--extra-arg=-stdlib++-isystem${_csi2sim_tidy_sysroot}/usr/include/c++/v1")
      endif()
    endif()
    set_target_properties(${target} PROPERTIES CXX_CLANG_TIDY "${tidy}")
  endif()
  if(CSI2SIM_ENABLE_CPPCHECK)
    set_target_properties(${target} PROPERTIES CXX_CPPCHECK
      "${CSI2SIM_CPPCHECK};--enable=all;--inline-suppr;--quiet;--suppress=missingIncludeSystem;--suppress=unmatchedSuppression")
  endif()
endfunction()
