# `format` rewrites every first-party C++ file with clang-format (.clang-format);
# `check-format` fails if any file would change (DESIGN §4). third_party/ is excluded.

find_program(CSI2SIM_CLANG_FORMAT NAMES clang-format
             HINTS /opt/homebrew/opt/llvm/bin /usr/local/opt/llvm/bin)
if(NOT CSI2SIM_CLANG_FORMAT)
  message(STATUS "csi2sim: clang-format not found: format targets disabled")
  return()
endif()

file(GLOB_RECURSE _csi2sim_format_files CONFIGURE_DEPENDS
     ${PROJECT_SOURCE_DIR}/libs/*.cpp ${PROJECT_SOURCE_DIR}/libs/*.hpp
     ${PROJECT_SOURCE_DIR}/apps/*.cpp ${PROJECT_SOURCE_DIR}/apps/*.hpp
     ${PROJECT_SOURCE_DIR}/examples/*.cpp ${PROJECT_SOURCE_DIR}/examples/*.hpp)

add_custom_target(format
  COMMAND ${CSI2SIM_CLANG_FORMAT} -i ${_csi2sim_format_files}
  WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
  COMMENT "clang-format: rewriting sources"
  VERBATIM)
add_custom_target(check-format
  COMMAND ${CSI2SIM_CLANG_FORMAT} --dry-run --Werror ${_csi2sim_format_files}
  WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
  COMMENT "clang-format: checking sources"
  VERBATIM)
