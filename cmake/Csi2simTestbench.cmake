# csi2sim_add_testbench(<name>
#     TOP <module>
#     RTL <files...>
#     SOURCES <testbench .cpp files...>
#     [PARAMS NAME=VALUE ...]        -> -GNAME=VALUE
#     [INCLUDE_DIRS <dirs...>]       Verilog include dirs (their *.sv/*.svh/*.v/*.vh are dependencies)
#     [DEPENDS <files...>]           extra files that should trigger re-Verilation
#     [VERILATOR_ARGS <args...>]
#     [TRACE]                        build with FST tracing support
#     [STANDALONE])                  sources define main(): no doctest main, no CTest test
#
# Creates an executable linking csi2sim::sim (+ core), doctest's main and the Verilated
# model (class V<TOP>), and registers it with CTest (unless STANDALONE, DESIGN amendment 16).
#
# Verilation runs at *build* time via `verilator --build`, which compiles the model into
# a static archive with Verilator's own makefiles. This is deliberate (DESIGN amendment 6):
# Verilator's CMake verilate() fixes the generated-file list at configure time, but the
# generated file names hash the design contents, so ordinary RTL edits broke the build.

set(CSI2SIM_VERILATOR_DEFAULT_ARGS -O3 --x-assign fast --x-initial unique -Wno-fatal
    CACHE STRING "Default Verilator args for csi2sim testbenches")

function(_csi2sim_find_verilator)
    if(CSI2SIM_VERILATOR_ROOT)
        return()
    endif()
    find_program(CSI2SIM_VERILATOR verilator HINTS $ENV{VERILATOR_ROOT}/bin)
    if(NOT CSI2SIM_VERILATOR)
        message(FATAL_ERROR "csi2sim: verilator not found on PATH")
    endif()
    execute_process(COMMAND ${CSI2SIM_VERILATOR} --getenv VERILATOR_ROOT
                    OUTPUT_VARIABLE root OUTPUT_STRIP_TRAILING_WHITESPACE
                    RESULT_VARIABLE rc)
    if(rc OR NOT EXISTS "${root}/include/verilated.h")
        message(FATAL_ERROR "csi2sim: cannot determine VERILATOR_ROOT from ${CSI2SIM_VERILATOR}")
    endif()
    set(CSI2SIM_VERILATOR_ROOT "${root}" CACHE INTERNAL "")
endfunction()

function(csi2sim_add_testbench name)
    cmake_parse_arguments(TB "TRACE;STANDALONE" "TOP"
                          "RTL;SOURCES;PARAMS;INCLUDE_DIRS;DEPENDS;VERILATOR_ARGS" ${ARGN})
    if(NOT TB_TOP OR NOT TB_RTL OR NOT TB_SOURCES)
        message(FATAL_ERROR "csi2sim_add_testbench(${name}): TOP, RTL and SOURCES are required")
    endif()
    _csi2sim_find_verilator()
    # Imported targets are directory-scoped: find Threads in the *caller's* directory.
    find_package(Threads REQUIRED)

    set(prefix V${TB_TOP})
    set(mdir ${CMAKE_CURRENT_BINARY_DIR}/${name}.verilator)

    set(rtl)
    foreach(f IN LISTS TB_RTL)
        get_filename_component(abs ${f} ABSOLUTE)
        list(APPEND rtl ${abs})
    endforeach()

    set(deps ${rtl} ${TB_DEPENDS})
    set(incs)
    foreach(d IN LISTS TB_INCLUDE_DIRS)
        get_filename_component(abs ${d} ABSOLUTE)
        list(APPEND incs -I${abs})
        file(GLOB inc_files CONFIGURE_DEPENDS ${abs}/*.sv ${abs}/*.svh ${abs}/*.v ${abs}/*.vh)
        list(APPEND deps ${inc_files})
    endforeach()

    set(args --cc --build -j 0 --top-module ${TB_TOP} --prefix ${prefix} -Mdir ${mdir}
             ${CSI2SIM_VERILATOR_DEFAULT_ARGS} ${incs})
    foreach(p IN LISTS TB_PARAMS)
        list(APPEND args -G${p})
    endforeach()
    if(TB_TRACE)
        list(APPEND args --trace-fst)
    endif()
    list(APPEND args ${TB_VERILATOR_ARGS}
         -MAKEFLAGS "CXX=${CMAKE_CXX_COMPILER} OPT_FAST=-O2 OPT_SLOW=-O1 OPT_GLOBAL=-O2")

    set(model_lib ${mdir}/lib${prefix}.a)
    set(runtime_lib ${mdir}/libverilated.a)
    add_custom_command(
        OUTPUT ${model_lib} ${runtime_lib} ${mdir}/${prefix}.h
        COMMAND ${CSI2SIM_VERILATOR} ${args} ${rtl}
        DEPENDS ${deps}
        COMMENT "Verilating ${TB_TOP} for ${name}"
        VERBATIM)
    add_custom_target(${name}_verilate DEPENDS ${model_lib} ${runtime_lib})

    add_executable(${name} ${TB_SOURCES})
    add_dependencies(${name} ${name}_verilate)
    target_compile_features(${name} PRIVATE cxx_std_20)
    target_include_directories(${name} SYSTEM PRIVATE
        ${mdir} ${CSI2SIM_VERILATOR_ROOT}/include ${CSI2SIM_VERILATOR_ROOT}/include/vltstd)
    target_link_libraries(${name} PRIVATE
        csi2sim::sim ${model_lib} ${runtime_lib} Threads::Threads)
    if(NOT TB_STANDALONE)
        target_link_libraries(${name} PRIVATE csi2sim::doctest_main)
    endif()
    if(TB_TRACE)
        target_compile_definitions(${name} PRIVATE VM_TRACE=1 VM_TRACE_FST=1)
        target_link_libraries(${name} PRIVATE z)
    endif()
    if(APPLE)
        # Optional legacy time callbacks, unused with VerilatedContext time (as verilated.mk does).
        target_link_options(${name} PRIVATE "LINKER:-U,__Z15vl_time_stamp64v,-U,__Z13sc_time_stampv")
    endif()
    csi2sim_configure_target(${name})
    # Relink when the archives change (they are not regular CMake targets).
    set_property(TARGET ${name} APPEND PROPERTY LINK_DEPENDS ${model_lib} ${runtime_lib})

    if(NOT TB_STANDALONE)
        add_test(NAME ${name} COMMAND ${name} WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    endif()
endfunction()
