# A CPU plugin core gives the C dynarec's results: runs each workload (int,
# branch, string) for a few slices on both and compares the hashes of the
# state they leave (test-386 hash). Run by ctest:
#
#   cmake -DTEST386=PATH -DCPU=TABLE:MODEL -DFPU=NAME -DPLUGIN=DIR,DIR -P same_hash.cmake
#
# Copyright (C) 2026 Pedro A. Pelaez
# Licensed under the GNU General Public License, version 2 (see COPYING).
foreach(workload int branch string)
        set(hashes "")
        foreach(core dynarec c)
                set(args hash ${workload} --core ${core} --slices 5 --cpu ${CPU} --fpu ${FPU})
                if(core STREQUAL "c")
                        list(APPEND args --cplugin ${PLUGIN})
                endif()
                execute_process(COMMAND ${TEST386} ${args} OUTPUT_VARIABLE out ERROR_VARIABLE err RESULT_VARIABLE rc)
                string(REGEX MATCH "[0-9a-f]+\n$" hash "${out}")
                if(NOT rc EQUAL 0 OR hash STREQUAL "")
                        message(FATAL_ERROR "${CPU}, ${workload} on the ${core} core: exit code ${rc}\n${out}${err}")
                endif()
                list(APPEND hashes ${hash})
        endforeach()
        list(GET hashes 0 reference)
        list(GET hashes 1 plugin)
        if(NOT reference STREQUAL plugin)
                message(FATAL_ERROR "${CPU}, ${workload}: the C dynarec gives ${reference}, the plugin ${plugin}")
        endif()
        message(STATUS "${CPU}, ${workload}: ${plugin}")
endforeach()
