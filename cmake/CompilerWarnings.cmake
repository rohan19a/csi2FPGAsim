# csi2sim_set_warnings(<target>)
#
# The warning set from Jason Turner's C++ Coding Standards (DESIGN §4):
#   -Wall -Wextra -Wshadow -Wnon-virtual-dtor -Wpedantic   (/W4 on MSVC)
# plus -Werror (/WX) when CSI2SIM_WARNINGS_AS_ERRORS is ON. Third-party headers are
# included as SYSTEM, so their warnings never reach these flags.

function(csi2sim_set_warnings target)
  if(MSVC)
    set(warnings /W4 /permissive-)
    if(CSI2SIM_WARNINGS_AS_ERRORS)
      list(APPEND warnings /WX)
    endif()
  else()
    set(warnings -Wall -Wextra -Wshadow -Wnon-virtual-dtor -Wpedantic)
    if(CSI2SIM_WARNINGS_AS_ERRORS)
      list(APPEND warnings -Werror)
    endif()
  endif()
  get_target_property(type ${target} TYPE)
  if(type STREQUAL "INTERFACE_LIBRARY")
    return() # header-only: the consuming target's warnings apply
  endif()
  target_compile_options(${target} PRIVATE ${warnings})
endfunction()
