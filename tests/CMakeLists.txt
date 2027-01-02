# Unit tests. Each test program builds the piece of MetaPC it checks
# together with small stand-ins for the rest of the emulator, so it runs
# without ROMs, a window or a configuration. Run them with ctest.

# The 808x CPU core, checked against hashes recorded from the C core.
add_executable(test-808x
        ${CMAKE_SOURCE_DIR}/src/cpu/808x.c
        ${CMAKE_SOURCE_DIR}/src/cpu/x87.c
        ${CMAKE_SOURCE_DIR}/src/cpu/x87_timings.c
        cpu808x/test_stubs.c
        cpu808x/test_808x.c
        )
target_include_directories(test-808x PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/cpu808x)
target_compile_options(test-808x PRIVATE -fno-common)
if(NOT APPLE)
        target_link_libraries(test-808x PRIVATE m)
endif()

add_test(NAME cpu808x-c-core
        COMMAND test-808x check ${CMAKE_CURRENT_SOURCE_DIR}/cpu808x/golden-808x.txt --core c)

# C plugins (src/cplugin) for 808x-class CPUs: what the tests below link
# in to load them, with the part of MetaPC's list of exports these plugins
# use (cpu808x/test_cexports.c).
function(test_808x_cplugin target)
        target_sources(${target} PRIVATE
                ${CMAKE_SOURCE_DIR}/src/cplugin/c-plugins.c
                ${CMAKE_SOURCE_DIR}/src/cpu/cpu_plugins.c
                ${CMAKE_SOURCE_DIR}/src/cpu/cpu_tables.c
                ${CMAKE_CURRENT_SOURCE_DIR}/cpu808x/test_cexports.c
                )
        target_include_directories(${target} PRIVATE ${TINYCC_INCLUDE_DIR})
        target_compile_definitions(${target} PRIVATE
                TEST_WITH_TINYCC
                TEST_C_PLUGIN_SDK="${CMAKE_SOURCE_DIR}/includes"
                TEST_C_PLUGIN_TCC="${TINYCC_RUNTIME_DIR}"
                TEST_C_PLUGIN_DIR="${CMAKE_SOURCE_DIR}/plugins/cpu"
                )
        target_link_libraries(${target} PRIVATE ${TINYCC_LIBRARIES})
        if(${CMAKE_SYSTEM_NAME} STREQUAL "Windows")
                # libtcc.dll next to the test, so that it can start.
                add_custom_command(TARGET ${target} POST_BUILD
                        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${TINYCC_LIBRARY} $<TARGET_FILE_DIR:${target}>)
        endif()
endfunction()

# The C plugin (plugins/cpu/808x, a copy of src/cpu/808x.c) against the same
# hashes, and step by step against the C core, which points at the first
# step where they differ; and the parts of the C plugin API CPU plugins use
# (new types and models, refused plugins).
if(PCEM_TINYCC)
        test_808x_cplugin(test-808x)
        target_sources(test-808x PRIVATE cpu808x/test_plugins.c)

        add_test(NAME cpu808x-c-plugin
                COMMAND test-808x check ${CMAKE_CURRENT_SOURCE_DIR}/cpu808x/golden-808x.txt --core plugin)
        add_test(NAME cpu808x-c-plugin-vs-c
                COMMAND test-808x diff 0 100)
        add_test(NAME c-cpu-plugin-api
                COMMAND test-808x plugins ${CMAKE_CURRENT_SOURCE_DIR}/cpu808x/plugins)
endif()

# The 80186/80188 core (plugins/cpu/186), a CPU PCem has no C core for, on
# tests captured from real chips (cpu186/data, from the SingleStepTests
# suites: see cpu186/README.md).
find_package(ZLIB)
if(PCEM_TINYCC AND ZLIB_FOUND)
        add_executable(test-186
                ${CMAKE_SOURCE_DIR}/src/cpu/808x.c
                ${CMAKE_SOURCE_DIR}/src/cpu/x87.c
                ${CMAKE_SOURCE_DIR}/src/cpu/x87_timings.c
                cpu808x/test_stubs.c
                cpu186/singlestep.c
                singlestep/moo.c
                cpu186/test_186.c
                )
        target_include_directories(test-186 PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/cpu808x ${CMAKE_CURRENT_SOURCE_DIR}/cpu186
                ${CMAKE_CURRENT_SOURCE_DIR}/singlestep)
        target_compile_options(test-186 PRIVATE -fno-common)
        test_808x_cplugin(test-186)
        target_link_libraries(test-186 PRIVATE ZLIB::ZLIB)
        if(NOT APPLE)
                target_link_libraries(test-186 PRIVATE m)
        endif()
        add_test(NAME cpu186-singlestep
                COMMAND test-186 ${CMAKE_CURRENT_SOURCE_DIR}/cpu186/data)
        # Interrupts, HLT, traps, the peripheral block, timing sanity.
        add_test(NAME cpu186-scenarios COMMAND test-186 scenarios)
        # Random code with timer interrupts and NMIs: the core never fails.
        add_test(NAME cpu186-fuzz COMMAND test-186 fuzz 50)

        # The 8088/8086 core, the C one and its plugin, on tests captured
        # from a real 8088 (singlestep/data/8088: see singlestep/README.md).
        add_executable(test-88
                ${CMAKE_SOURCE_DIR}/src/cpu/808x.c
                ${CMAKE_SOURCE_DIR}/src/cpu/x87.c
                ${CMAKE_SOURCE_DIR}/src/cpu/x87_timings.c
                cpu808x/test_stubs.c
                cpu186/singlestep.c
                singlestep/moo.c
                cpu808x/test_88.c
                )
        target_include_directories(test-88 PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/cpu808x ${CMAKE_CURRENT_SOURCE_DIR}/cpu186
                ${CMAKE_CURRENT_SOURCE_DIR}/singlestep)
        target_compile_options(test-88 PRIVATE -fno-common)
        test_808x_cplugin(test-88)
        target_link_libraries(test-88 PRIVATE ZLIB::ZLIB)
        if(NOT APPLE)
                target_link_libraries(test-88 PRIVATE m)
        endif()
        add_test(NAME cpu808x-c-core-singlestep
                COMMAND test-88 ${CMAKE_CURRENT_SOURCE_DIR}/singlestep/data --core c)
        add_test(NAME cpu808x-c-plugin-singlestep
                COMMAND test-88 ${CMAKE_CURRENT_SOURCE_DIR}/singlestep/data --core plugin)
        add_test(NAME cpu808x-c-core-hlt COMMAND test-88 hlt --core c)
        add_test(NAME cpu808x-c-plugin-hlt COMMAND test-88 hlt --core plugin)

        # The NEC V20/V30 core (plugins/cpu/nec), on the SingleStepTests V20
        # suite (cpunec/data: see cpunec/README.md) and on scenarios, its
        # 8080 emulation mode among them.
        add_executable(test-nec
                ${CMAKE_SOURCE_DIR}/src/cpu/808x.c
                ${CMAKE_SOURCE_DIR}/src/cpu/x87.c
                ${CMAKE_SOURCE_DIR}/src/cpu/x87_timings.c
                cpu808x/test_stubs.c
                cpu186/singlestep.c
                singlestep/moo.c
                cpunec/test_nec.c
                )
        target_include_directories(test-nec PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/cpu808x ${CMAKE_CURRENT_SOURCE_DIR}/cpu186
                ${CMAKE_CURRENT_SOURCE_DIR}/singlestep)
        target_compile_options(test-nec PRIVATE -fno-common)
        test_808x_cplugin(test-nec)
        target_link_libraries(test-nec PRIVATE ZLIB::ZLIB)
        if(NOT APPLE)
                target_link_libraries(test-nec PRIVATE m)
        endif()
        add_test(NAME cpunec-singlestep
                COMMAND test-nec ${CMAKE_CURRENT_SOURCE_DIR}/cpunec/data)
        add_test(NAME cpunec-scenarios COMMAND test-nec scenarios)
        add_test(NAME cpunec-fuzz COMMAND test-nec fuzz 50)
        # PROBE80.COM (issue #24) on the core: its 8080 flags are the V20's
        # x86 ones (AC_8080 0 in plugins/cpu/nec/nec.c) until a real chip says
        # otherwise. It writes PROBE80.BIN to its working directory.
        file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/probe80)
        add_test(NAME cpunec-probe80
                COMMAND test-nec probe80 ${CMAKE_CURRENT_SOURCE_DIR}/cpunec/probe80/PROBE80.COM --expect x86
                WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/probe80)
endif()

# The 386-and-later core (interpreter and dynarec), with the CPU models
# set up as in the emulator.
file(GLOB TEST386_CODEGEN ${CMAKE_SOURCE_DIR}/src/codegen/*.c)
list(REMOVE_ITEM TEST386_CODEGEN ${CMAKE_SOURCE_DIR}/src/codegen/codegen_x86-64.c) # old, not built
if(${PCEM_CPU_TYPE} STREQUAL "x86_64")
        file(GLOB TEST386_BACKEND ${CMAKE_SOURCE_DIR}/src/codegen/x86-64/*.c)
elseif(${PCEM_CPU_TYPE} STREQUAL "i386")
        file(GLOB TEST386_BACKEND ${CMAKE_SOURCE_DIR}/src/codegen/x86/*.c)
elseif(${PCEM_CPU_TYPE} STREQUAL "arm64")
        file(GLOB TEST386_BACKEND ${CMAKE_SOURCE_DIR}/src/codegen/arm64/*.c)
elseif(${PCEM_CPU_TYPE} STREQUAL "arm")
        file(GLOB TEST386_BACKEND ${CMAKE_SOURCE_DIR}/src/codegen/arm32/*.c)
endif()
add_executable(test-386
        ${CMAKE_SOURCE_DIR}/src/cpu/808x.c
        ${CMAKE_SOURCE_DIR}/src/cpu/386.c
        ${CMAKE_SOURCE_DIR}/src/cpu/386_common.c
        ${CMAKE_SOURCE_DIR}/src/cpu/386_dynarec.c
        ${CMAKE_SOURCE_DIR}/src/cpu/386_dynarec_ops.c
        ${CMAKE_SOURCE_DIR}/src/cpu/cpu.c
        ${CMAKE_SOURCE_DIR}/src/cpu/cpu_plugins.c
        ${CMAKE_SOURCE_DIR}/src/cpu/cpu_tables.c
        ${CMAKE_SOURCE_DIR}/src/cpu/x86seg.c
        ${CMAKE_SOURCE_DIR}/src/cpu/x87.c
        ${CMAKE_SOURCE_DIR}/src/cpu/x87_timings.c
        ${CMAKE_SOURCE_DIR}/src/memory/mem.c
        ${CMAKE_SOURCE_DIR}/src/cpu/smp_lock.c
        ${TEST386_CODEGEN}
        ${TEST386_BACKEND}
        cpu386/test_stubs.c
        cpu386/test_gen.c
        cpu386/test_pmode.c
        cpu386/test_models.c
        cpu386/test_ops.c
        cpu386/test_blocks.c
        cpu386/test_chip.c
        cpu386/test_386.c
        )
if(WIN32 AND ${PCEM_CPU_TYPE} STREQUAL "x86_64")
        target_sources(test-386 PRIVATE cpu386/test_hardware.c)
endif()
target_include_directories(test-386 PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/cpu386)
if(NOT APPLE)
        target_link_libraries(test-386 PRIVATE m)
endif()
if(PCEM_TINYCC)
        # C plugins (src/cplugin): the K6-2 plugin against the C dynarec.
        target_sources(test-386 PRIVATE
                ${CMAKE_SOURCE_DIR}/src/cplugin/c-plugins.c
                ${CMAKE_SOURCE_DIR}/src/cplugin/c-exports.c
                ${CMAKE_SOURCE_DIR}/src/memory/mem_window.c
                cpu386/test_cdiff.c
                )
        target_include_directories(test-386 PRIVATE ${TINYCC_INCLUDE_DIR})
        target_compile_definitions(test-386 PRIVATE
                TEST_WITH_TINYCC
                TEST_C_PLUGIN_SDK="${CMAKE_SOURCE_DIR}/includes"
                TEST_C_PLUGIN_TCC="${TINYCC_RUNTIME_DIR}"
                )
        target_link_libraries(test-386 PRIVATE ${TINYCC_LIBRARIES})
        if(${CMAKE_SYSTEM_NAME} STREQUAL "Windows")
                # libtcc.dll next to test-386, so that the tests can start it.
                add_custom_command(TARGET test-386 POST_BUILD
                        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${TINYCC_LIBRARY} $<TARGET_FILE_DIR:test-386>)
        endif()
endif()
# Tests captured from a real 80286 and a real 80386EX (singlestep/data: see
# singlestep/README.md), with the differences known.
if(ZLIB_FOUND)
        target_sources(test-386 PRIVATE cpu386/test_singlestep.c cpu386/test_x87.c singlestep/moo.c)
        target_include_directories(test-386 PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/singlestep)
        target_compile_definitions(test-386 PRIVATE TEST_WITH_ZLIB)
        target_link_libraries(test-386 PRIVATE ZLIB::ZLIB)
        set(SINGLESTEP_286 singlestep 80286 ${CMAKE_CURRENT_SOURCE_DIR}/singlestep/data
                --cpu 286:286/12 --known ${CMAKE_CURRENT_SOURCE_DIR}/singlestep/known-80286.txt)
        set(SINGLESTEP_386 singlestep 80386 ${CMAKE_CURRENT_SOURCE_DIR}/singlestep/data
                --cpu i386DX:i386DX/33 --known ${CMAKE_CURRENT_SOURCE_DIR}/singlestep/known-80386.txt)
        add_test(NAME cpu286-c-interpreter-singlestep COMMAND test-386 ${SINGLESTEP_286} --core interp)
        add_test(NAME cpu386-c-interpreter-singlestep COMMAND test-386 ${SINGLESTEP_386} --core interp)
        add_test(NAME cpu386-c-dynarec-singlestep COMMAND test-386 ${SINGLESTEP_386} --core dynarec)
        # The x87 against a real CPU's (cpu386/data: see its README.md).
        set(X87_TESTS x87 ${CMAKE_CURRENT_SOURCE_DIR}/cpu386/data/x87.txt.gz "--cpu" "Pentium:Pentium 75"
                --known ${CMAKE_CURRENT_SOURCE_DIR}/cpu386/data/known-x87.txt)
        add_test(NAME cpu386-c-interpreter-x87 COMMAND test-386 ${X87_TESTS} --core interp)
        add_test(NAME cpu386-c-dynarec-x87 COMMAND test-386 ${X87_TESTS} --core dynarec)
        if(PCEM_TINYCC AND PCEM_CPU_TYPE MATCHES "^(x86_64|arm64)$")
                set(I386_PLUGIN ${CMAKE_SOURCE_DIR}/plugins/cpu/dynarec,${CMAKE_SOURCE_DIR}/plugins/cpu/386)
                add_test(NAME cpu386-c-plugin-386-singlestep
                        COMMAND test-386 ${SINGLESTEP_386} --core c --cplugin ${I386_PLUGIN})
                add_test(NAME cpu386-c-plugin-386-interp-singlestep
                        COMMAND test-386 ${SINGLESTEP_386} --core c-interp --cplugin ${I386_PLUGIN})
                set(PENTIUM_PLUGIN ${CMAKE_SOURCE_DIR}/plugins/cpu/dynarec,${CMAKE_SOURCE_DIR}/plugins/cpu/pentium)
                add_test(NAME cpu386-c-plugin-pentium-x87
                        COMMAND test-386 ${X87_TESTS} --core c --cplugin ${PENTIUM_PLUGIN})
                add_test(NAME cpu386-c-plugin-pentium-interp-x87
                        COMMAND test-386 ${X87_TESTS} --core c-interp --cplugin ${PENTIUM_PLUGIN})
        endif()
endif()

# The programs boot and run on both C cores.
add_test(NAME cpu386-c-dynarec COMMAND test-386 hash int --core dynarec --slices 2)
add_test(NAME cpu386-c-interpreter COMMAND test-386 hash int --core interp --slices 2)
# Code past the end of RAM: the dynarec interprets it (issue #6)
add_test(NAME cpu386-c-dynarec-outside-ram COMMAND test-386 check outside-ram --core dynarec)
# A change in one memory mapping leaves the others as they were
add_test(NAME memory-mappings COMMAND test-386 check mappings)
# Which NaN FADD, FMUL, FYL2X, PFADD, PFMUL, ... give, and FABS, do not depend on the compiler (issue #5)
add_test(NAME cpu386-c-dynarec-nans COMMAND test-386 check nans --core dynarec)
add_test(NAME cpu386-c-interpreter-nans COMMAND test-386 check nans --core interp)
# PACKUSWB and ismmx in recompiled MMX code (upstream PCem #355, arm64)
add_test(NAME cpu386-c-dynarec-mmx COMMAND test-386 check mmx --core dynarec)
add_test(NAME cpu386-c-interpreter-mmx COMMAND test-386 check mmx --core interp)
# Devices see the time of the instruction that accesses a port, also in the
# middle of a dynarec block (the DTK 386SX BIOS's 8254 test)
add_test(NAME cpu386-c-dynarec-io-time COMMAND test-386 check io-time --core dynarec)
add_test(NAME cpu386-c-interpreter-io-time COMMAND test-386 check io-time --core interp)
# FIST/FISTP of a NaN or a number that does not fit: the integer indefinite
add_test(NAME cpu386-c-dynarec-fist COMMAND test-386 check fist --core dynarec)
add_test(NAME cpu386-c-interpreter-fist COMMAND test-386 check fist --core interp)
# Code copied into RAM and then run; code that patches its own loop
add_test(NAME cpu386-c-dynarec-loaded-code COMMAND test-386 check loaded-code --core dynarec)
# Loops closed by a backward JMP
add_test(NAME cpu386-c-dynarec-jmp-loop COMMAND test-386 check jmp-loop --core dynarec)
# flags_rebuild() against the functions that give one flag each
add_test(NAME cpu386-flags COMMAND test-386 check flags)
# REP MOVS and STOS many elements at once, against one by one
add_test(NAME cpu386-c-dynarec-rep COMMAND test-386 check rep --core dynarec)
add_test(NAME cpu386-c-interpreter-rep COMMAND test-386 check rep --core interp)
# From a recompiled block to the next: what has to stop there, and which block
# comes; and the flags the blocks work out (issue #67, test_blocks.c)
add_test(NAME cpu386-c-dynarec-blocks COMMAND test-386 check blocks --core dynarec)
add_test(NAME cpu386-c-dynarec-flag-use COMMAND test-386 check flag-use --core dynarec)
# An interrupt ends HLT and returns after it
add_test(NAME cpu386-c-dynarec-hlt COMMAND test-386 check hlt --core dynarec)
add_test(NAME cpu386-c-interpreter-hlt COMMAND test-386 check hlt --core interp)
# One instruction behind 500000 prefixes (issue #69)
add_test(NAME cpu386-c-dynarec-prefix-chain COMMAND test-386 check prefix-chain --core dynarec)
add_test(NAME cpu386-c-interpreter-prefix-chain COMMAND test-386 check prefix-chain --core interp)
# The C functions called from translated code get an aligned stack
add_test(NAME cpu386-c-dynarec-call-stack COMMAND test-386 check call-stack --core dynarec)
add_test(NAME cpu386-c-interpreter-call-stack COMMAND test-386 check call-stack --core interp)
# Protected mode: segments, gates, interrupts, task switches (test_pmode.c)
add_test(NAME cpu386-c-dynarec-pmode COMMAND test-386 check pmode --core dynarec)
add_test(NAME cpu386-c-interpreter-pmode COMMAND test-386 check pmode --core interp)
# Every CPU model: its signature, CPUID and the instructions it has (test_models.c)
add_test(NAME cpu386-c-dynarec-models COMMAND test-386 check models --core dynarec)
add_test(NAME cpu386-c-interpreter-models COMMAND test-386 check models --core interp)
# Every instruction the dynarec recompiles, in a recompiled block, against the
# interpreter (test_ops.c, issue #33)
add_test(NAME cpu386-c-dynarec-ops COMMAND test-386 check ops --core dynarec)
add_test(NAME cpu386-c-dynarec-ops-486 COMMAND test-386 check ops --core dynarec --cpu i486:i486DX2/66 --fpu builtin)
add_test(NAME cpu386-c-dynarec-ops-486sx COMMAND test-386 check ops --core dynarec --cpu i486:i486SX/33 --fpu none)
add_test(NAME cpu386-c-dynarec-ops-pentium-mmx COMMAND test-386 check ops --core dynarec --cpu "Pentium:Pentium MMX 233")
add_test(NAME cpu386-c-dynarec-ops-6x86 COMMAND test-386 check ops --core dynarec --cpu "6x86:6x86-PR200+")
add_test(NAME cpu386-c-dynarec-ops-k6 COMMAND test-386 check ops --core dynarec --cpu "K6_SS7:K6/300")
# The CPU plugins of the 386 to the P6 (plugins/cpu/386, 486, cyrix, winchip,
# pentium, k6, p6), all built on the dynarec plugin (plugins/cpu/dynarec, a
# copy of the C dynarec with its x86-64 and arm64 backends): each runs the
# same programs as the C dynarec, with the same results, on every CPU type
# it implements. The K6-2+ plugin also on the checks above.
if(PCEM_TINYCC AND PCEM_CPU_TYPE MATCHES "^(x86_64|arm64)$")
        set(K6_PLUGIN ${CMAKE_SOURCE_DIR}/plugins/cpu/dynarec,${CMAKE_SOURCE_DIR}/plugins/cpu/k6)
        add_test(NAME cpu386-c-plugin-k6
                COMMAND test-386 hash int --core c --slices 2 --cplugin ${K6_PLUGIN})
        add_test(NAME cpu386-c-plugin-k6-outside-ram
                COMMAND test-386 check outside-ram --core c --cplugin ${K6_PLUGIN})
        add_test(NAME cpu386-c-plugin-k6-nans
                COMMAND test-386 check nans --core c --cplugin ${K6_PLUGIN})
        add_test(NAME cpu386-c-plugin-k6-mmx
                COMMAND test-386 check mmx --core c --cplugin ${K6_PLUGIN})
        add_test(NAME cpu386-c-plugin-k6-io-time
                COMMAND test-386 check io-time --core c --cplugin ${K6_PLUGIN})
        add_test(NAME cpu386-c-plugin-k6-fist
                COMMAND test-386 check fist --core c --cplugin ${K6_PLUGIN})
        add_test(NAME cpu386-c-plugin-k6-loaded-code
                COMMAND test-386 check loaded-code --core c --cplugin ${K6_PLUGIN})
        add_test(NAME cpu386-c-plugin-k6-jmp-loop
                COMMAND test-386 check jmp-loop --core c --cplugin ${K6_PLUGIN})
        add_test(NAME cpu386-c-plugin-k6-rep
                COMMAND test-386 check rep --core c --cplugin ${K6_PLUGIN})
        add_test(NAME cpu386-c-plugin-k6-blocks
                COMMAND test-386 check blocks --core c --cplugin ${K6_PLUGIN})
        add_test(NAME cpu386-c-plugin-k6-flag-use
                COMMAND test-386 check flag-use --core c --cplugin ${K6_PLUGIN})
        add_test(NAME cpu386-c-plugin-k6-hlt
                COMMAND test-386 check hlt --core c --cplugin ${K6_PLUGIN})
        add_test(NAME cpu386-c-plugin-k6-interp-hlt
                COMMAND test-386 check hlt --core c-interp --cplugin ${K6_PLUGIN})
        add_test(NAME cpu386-c-plugin-k6-prefix-chain
                COMMAND test-386 check prefix-chain --core c --cplugin ${K6_PLUGIN})
        add_test(NAME cpu386-c-plugin-k6-call-stack
                COMMAND test-386 check call-stack --core c --cplugin ${K6_PLUGIN})
        add_test(NAME cpu386-c-plugin-k6-interp-prefix-chain
                COMMAND test-386 check prefix-chain --core c-interp --cplugin ${K6_PLUGIN})
        add_test(NAME cpu386-c-plugin-k6-ops
                COMMAND test-386 check ops --core c --cplugin ${K6_PLUGIN})
        add_test(NAME cpu386-c-plugin-486sx-ops
                COMMAND test-386 check ops --core c --cpu i486:i486SX/33 --fpu none
                        --cplugin ${CMAKE_SOURCE_DIR}/plugins/cpu/dynarec,${CMAKE_SOURCE_DIR}/plugins/cpu/486)
        add_test(NAME cpu386-c-plugin-k6-interp-ops
                COMMAND test-386 check ops --core c-interp --cplugin ${K6_PLUGIN})
        add_test(NAME cpu386-c-plugin-k6-pmode
                COMMAND test-386 check pmode --core c --cplugin ${K6_PLUGIN})
        add_test(NAME cpu386-c-plugin-k6-interp-pmode
                COMMAND test-386 check pmode --core c-interp --cplugin ${K6_PLUGIN})
        # plugin|TABLE:MODEL|FPU, one model of each CPU type (also tools/cdiff-families.sh's list)
        file(STRINGS ${CMAKE_SOURCE_DIR}/tools/cdiff-cpus.txt CPU_PLUGIN_MODELS REGEX "^[^#]")
        foreach(entry ${CPU_PLUGIN_MODELS})
                string(STRIP "${entry}" entry)
                string(REPLACE "|" ";" fields "${entry}")
                list(GET fields 0 plugin)
                list(GET fields 1 cpu)
                list(GET fields 2 fpu)
                string(REGEX REPLACE "[^A-Za-z0-9+.-]" "_" name "${cpu}")
                add_test(NAME cpu386-c-plugin-${plugin}-${name}
                        COMMAND ${CMAKE_COMMAND} -DTEST386=$<TARGET_FILE:test-386> "-DCPU=${cpu}" -DFPU=${fpu}
                                "-DPLUGIN=${CMAKE_SOURCE_DIR}/plugins/cpu/dynarec,${CMAKE_SOURCE_DIR}/plugins/cpu/${plugin}"
                                -P ${CMAKE_CURRENT_SOURCE_DIR}/cpu386/same_hash.cmake)
        endforeach()
endif()
# Chipsets as C plugins against C code: the OPTi 82C495 plugin
# (plugins/chipset/opti495) against src/models/opti495.c, the OPTi 82C802G plugin
# (plugins/chipset/opti802g) against 86Box's code for it (chipset/86box, see its
# README.md), the 82C802G's port 92h and DRAM banks; the ACC 2036, 2168
# and 3221 plugin (plugins/chipset/acc) against src/models/acc*.c, the last two
# also together (Packard Bell PB410A); the ALi M1429 plugin
# (plugins/chipset/ali1429) against src/models/ali1429.c; the CS8230 plugin
# (plugins/chipset/cs8230) against src/models/cs8230.c; the NEAT plugin
# (plugins/chipset/neat) against src/models/neat.c; the SL82C460 plugin
# (plugins/chipset/sl82c460) against src/models/sl82c460.c; the VL82C480 plugin
# (plugins/chipset/vl82c480) against src/models/vl82c480.c; the WD76C10 plugin
# (plugins/chipset/wd76c10) against src/models/wd76c10.c; the UMC plugin
# (plugins/chipset/um866x) against src/models/um8669f.c and um8881f.c (PCI
# configuration space); the FDC37C669 plugin (plugins/chipset/fdc37c669) against
# src/models/fdc37c669.c, at both of its configuration ports; the FDC37C665
# plugin (plugins/chipset/fdc37c665) against src/floppy/fdc37c665.c and the
# FDC37C932FR plugin (plugins/chipset/fdc37c932fr) against
# src/floppy/fdc37c93x.c; the PC87306
# plugin (plugins/chipset/pc87306) against src/models/pc87306.c and the
# PC87307 plugin (plugins/chipset/pc87307) against src/models/pc87307.c; the W83877
# plugin (plugins/chipset/w83877) against src/models/w83877tf.c; the W83977TF
# plugin (plugins/chipset/w83977tf) against src/models/w83977tf.c; the 82091AA
# plugin (plugins/chipset/i82091aa) against src/models/82091aa.c; the F82C710
# plugin (plugins/chipset/f82c710) against src/devices/f82c710_upc.c, with its
# mouse port; the Compaq
# Deskpro 386 plugin (plugins/chipset/compaq)
# against src/models/compaq.c (memory handlers); the i430FX plugin
# (plugins/chipset/i430fx) against src/models/i430fx.c (PCI, SMRAM); the i430LX
# plugin (plugins/chipset/i430lx) against src/models/i430lx.c (its reset port too); the i430HX
# plugin (plugins/chipset/i430hx) against src/models/i430hx.c,
# the i430VX plugin (plugins/chipset/i430vx) against src/models/i430vx.c,
# the i440FX plugin (plugins/chipset/i440fx) against src/models/i440fx.c,
# the i440BX plugin (plugins/chipset/i440bx) against src/models/i440bx.c, and
# the MVP3 plugin (plugins/chipset/mvp3) against src/models/mvp3.c (their AGP
# bridge and aperture too); the SCAMP plugin (plugins/chipset/scamp) against
# src/models/scamp.c; the Acer 386SX plugin (plugins/chipset/acer386sx)
# against src/models/acer386sx.c; the SiS 496/497 plugin (plugins/chipset/sis496)
# against src/devices/sis496.c; the Dell System 200 plugin (plugins/chipset/dells200)
# against src/models/dells200.c; the plugin of the Intel boards' registers
# (plugins/chipset/intel_board) against src/models/intel.c; the PIIX and
# PIIX4 plugin (plugins/chipset/piix) against
# src/models/piix.c and piix_pm.c, with their IDE bus master, and
# the VT82C586B plugin (plugins/chipset/vt82c586b) against
# src/models/vt82c586b.c; the SIO plugin (plugins/chipset/sio) against
# src/models/sio.c; the CMD640 plugin (plugins/chipset/cmd640) against
# src/models/cmd640.c; the SCAT
# plugin (plugins/chipset/scat) against src/models/scat.c and the Headland plugin
# (plugins/chipset/headland) against src/models/headland.c (ports and the RAM they
# map themselves); the APIC plugins (plugins/chipset/apic and ioapic) against
# src/cpu/apic.c and src/models/ioapic.c, with two CPUs; and the chipset plugin
# API (plugins that are refused or fail).
if(PCEM_TINYCC)
        add_library(test-chipset-86box OBJECT
                chipset/86box/opti895.c
                chipset/86box/shim.c
                )
        # 86Box's smram_enable() is not MetaPC's smram_enable (the i430FX's
        # hook for System Management Mode), which the test also has.
        target_compile_definitions(test-chipset-86box PRIVATE smram_enable=ref86box_smram_enable)
        target_include_directories(test-chipset-86box BEFORE PRIVATE
                ${CMAKE_CURRENT_SOURCE_DIR}/chipset/86box
                ${CMAKE_CURRENT_SOURCE_DIR}/chipset/86box/include
                )
        # The APIC's timer is in floating point: the C code as the plugin has it, with no
        # multiply and add in one step (which gcc makes on Arm).
        set_source_files_properties(${CMAKE_SOURCE_DIR}/src/cpu/apic.c PROPERTIES COMPILE_OPTIONS -ffp-contract=off)
        add_executable(test-chipset
                ${CMAKE_SOURCE_DIR}/src/io.c
                ${CMAKE_SOURCE_DIR}/src/cpu/apic.c
                ${CMAKE_SOURCE_DIR}/src/models/ioapic.c
                ${CMAKE_SOURCE_DIR}/src/post_card.c
                ${CMAKE_SOURCE_DIR}/src/models/opti495.c
                ${CMAKE_SOURCE_DIR}/src/models/acc2036.c
                ${CMAKE_SOURCE_DIR}/src/models/acc2168.c
                ${CMAKE_SOURCE_DIR}/src/models/acc3221.c
                ${CMAKE_SOURCE_DIR}/src/models/ali1429.c
                ${CMAKE_SOURCE_DIR}/src/models/cs8230.c
                ${CMAKE_SOURCE_DIR}/src/models/neat.c
                ${CMAKE_SOURCE_DIR}/src/models/sl82c460.c
                ${CMAKE_SOURCE_DIR}/src/models/vl82c480.c
                ${CMAKE_SOURCE_DIR}/src/models/wd76c10.c
                ${CMAKE_SOURCE_DIR}/src/models/um8669f.c
                ${CMAKE_SOURCE_DIR}/src/models/um8881f.c
                ${CMAKE_SOURCE_DIR}/src/models/fdc37c669.c
                ${CMAKE_SOURCE_DIR}/src/floppy/fdc37c665.c
                ${CMAKE_SOURCE_DIR}/src/floppy/fdc37c93x.c
                ${CMAKE_SOURCE_DIR}/src/models/pc87306.c
                ${CMAKE_SOURCE_DIR}/src/models/pc87307.c
                ${CMAKE_SOURCE_DIR}/src/models/w83877tf.c
                ${CMAKE_SOURCE_DIR}/src/models/w83977tf.c
                ${CMAKE_SOURCE_DIR}/src/models/82091aa.c
                ${CMAKE_SOURCE_DIR}/src/devices/f82c710_upc.c
                ${CMAKE_SOURCE_DIR}/src/models/compaq.c
                ${CMAKE_SOURCE_DIR}/src/models/i430fx.c
                ${CMAKE_SOURCE_DIR}/src/models/i430lx.c
                ${CMAKE_SOURCE_DIR}/src/models/i430hx.c
                ${CMAKE_SOURCE_DIR}/src/models/i430vx.c
                ${CMAKE_SOURCE_DIR}/src/models/i440fx.c
                ${CMAKE_SOURCE_DIR}/src/models/i440bx.c
                ${CMAKE_SOURCE_DIR}/src/models/mvp3.c
                ${CMAKE_SOURCE_DIR}/src/models/scamp.c
                ${CMAKE_SOURCE_DIR}/src/models/acer386sx.c
                ${CMAKE_SOURCE_DIR}/src/devices/sis496.c
                ${CMAKE_SOURCE_DIR}/src/models/dells200.c
                ${CMAKE_SOURCE_DIR}/src/models/intel.c
                ${CMAKE_SOURCE_DIR}/src/models/piix.c
                ${CMAKE_SOURCE_DIR}/src/models/piix_pm.c
                ${CMAKE_SOURCE_DIR}/src/ide/ide_sff8038i.c
                ${CMAKE_SOURCE_DIR}/src/models/vt82c586b.c
                ${CMAKE_SOURCE_DIR}/src/models/sio.c
                ${CMAKE_SOURCE_DIR}/src/models/cmd640.c
                ${CMAKE_SOURCE_DIR}/src/models/scat.c
                ${CMAKE_SOURCE_DIR}/src/models/headland.c
                ${CMAKE_SOURCE_DIR}/src/thread.c
                ${CMAKE_SOURCE_DIR}/src/cplugin/c-plugins.c
                chipset/test_cexports.c
                chipset/test_chipset.c
                $<TARGET_OBJECTS:test-chipset-86box>
                )
        target_compile_options(test-chipset PRIVATE -fno-common)
        target_include_directories(test-chipset PRIVATE ${TINYCC_INCLUDE_DIR})
        target_compile_definitions(test-chipset PRIVATE
                PCEM_TINYCC
                TEST_C_PLUGIN_SDK="${CMAKE_SOURCE_DIR}/includes"
                TEST_C_PLUGIN_TCC="${TINYCC_RUNTIME_DIR}"
                TEST_C_PLUGIN_DIR="${CMAKE_SOURCE_DIR}/plugins/chipset"
                TEST_BAD_PLUGIN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/chipset/plugins"
                )
        target_link_libraries(test-chipset PRIVATE ${TINYCC_LIBRARIES})
        if(NOT APPLE)
                target_link_libraries(test-chipset PRIVATE m)
        endif()
        if(${CMAKE_SYSTEM_NAME} STREQUAL "Windows")
                # libtcc.dll next to the test, so that it can start.
                add_custom_command(TARGET test-chipset POST_BUILD
                        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${TINYCC_LIBRARY} $<TARGET_FILE_DIR:test-chipset>)
        endif()
        add_test(NAME chipset-opti495-plugin-vs-c COMMAND test-chipset diff opti495 500)
        add_test(NAME chipset-opti802g-plugin-vs-86box COMMAND test-chipset diff opti802g 500)
        foreach(chipset acc2036 acc2168 acc3221 pb410a ali1429 cs8230 neat sl82c460 vl82c480 wd76c10 um8669f fdc37c669 fdc37c669_370 fdc37c665 fdc37c932fr pc87306 pc87307 w83877f w83877tf w83977tf i82091aa f82c710 um8881f compaq i430fx i430lx i430hx i430vx i440fx i440bx mvp3 scamp acer386sx sis496 dells200 intel_batman intel_endeavor intel_zappa piix piix4 vt82c586b sio cmd640 scat scatsx headland apic ioapic apics)
                add_test(NAME chipset-${chipset}-plugin-vs-c COMMAND test-chipset diff ${chipset} 500)
        endforeach()
        add_test(NAME chipset-opti802g-port92 COMMAND test-chipset port92)
        add_test(NAME chipset-pc87307-devices COMMAND test-chipset pc87307-devices)
        add_test(NAME chipset-w83977tf-devices COMMAND test-chipset w83977tf-devices)
        add_test(NAME chipset-82091aa-serial2 COMMAND test-chipset 82091aa-serial2)
        add_test(NAME chipset-82091aa-lpt2 COMMAND test-chipset 82091aa-lpt2)
        add_test(NAME chipset-f82c710-mouse COMMAND test-chipset f82c710-mouse)
        add_test(NAME chipset-i430lx-reset-port COMMAND test-chipset i430lx-reset-port)
        add_test(NAME chipset-scamp-banks COMMAND test-chipset scamp-banks)
        add_test(NAME chipset-acer386sx-start COMMAND test-chipset acer386sx-start)
        add_test(NAME chipset-sis496-shadow COMMAND test-chipset sis496-shadow)
        add_test(NAME chipset-pam-start COMMAND test-chipset pam-start)
        add_test(NAME chipset-piix4-power-management COMMAND test-chipset piix4-pm)
        add_test(NAME chipset-apic-fallback COMMAND test-chipset apic-fallback)
        add_test(NAME chipset-apic-p6 COMMAND test-chipset apic-p6)
        add_test(NAME chipset-fdc37c665-id COMMAND test-chipset fdc37c665-id)
        add_test(NAME chipset-apic-reset-race COMMAND test-chipset apic-reset-race)
        add_test(NAME chipset-apic-wake-race COMMAND test-chipset apic-wake-race)
        add_test(NAME chipset-opti802g-banks COMMAND test-chipset banks)
        # no C code to compare with: against its manual
        add_test(NAME chipset-suntac286 COMMAND test-chipset suntac286)
        foreach(plugin bad-name future-api old-api)
                add_test(NAME c-chipset-plugin-api-${plugin}
                        COMMAND test-chipset load ${CMAKE_CURRENT_SOURCE_DIR}/chipset/plugins/${plugin} --expect refused)
        endforeach()
        foreach(plugin no-start start-fails does-not-compile init-refuses)
                add_test(NAME c-chipset-plugin-api-${plugin}
                        COMMAND test-chipset load ${CMAKE_CURRENT_SOURCE_DIR}/chipset/plugins/${plugin} --expect c)
        endforeach()
endif()

# Expansion cards as C plugins against C code: the Creative Music System plugin
# (plugins/card/cms) against src/sound/sound_cms.c; and the card plugin API
# (plugins that are refused or fail, and the functions a card may have).
if(PCEM_TINYCC)
        add_executable(test-card
                ${CMAKE_SOURCE_DIR}/src/io.c
                ${CMAKE_SOURCE_DIR}/src/post_card.c
                ${CMAKE_SOURCE_DIR}/src/plugin-api/device.c
                ${CMAKE_SOURCE_DIR}/src/sound/sound_cms.c
                ${CMAKE_SOURCE_DIR}/src/cplugin/c-plugins.c
                card/test_cexports.c
                card/test_card.c
                )
        target_compile_options(test-card PRIVATE -fno-common)
        target_include_directories(test-card PRIVATE ${TINYCC_INCLUDE_DIR})
        target_compile_definitions(test-card PRIVATE
                PCEM_TINYCC
                TEST_C_PLUGIN_SDK="${CMAKE_SOURCE_DIR}/includes"
                TEST_C_PLUGIN_TCC="${TINYCC_RUNTIME_DIR}"
                TEST_C_PLUGIN_DIR="${CMAKE_SOURCE_DIR}/plugins/card"
                )
        target_link_libraries(test-card PRIVATE ${TINYCC_LIBRARIES})
        if(NOT APPLE)
                target_link_libraries(test-card PRIVATE m)
        endif()
        if(${CMAKE_SYSTEM_NAME} STREQUAL "Windows")
                # libtcc.dll next to the test, so that it can start.
                add_custom_command(TARGET test-card POST_BUILD
                        COMMAND ${CMAKE_COMMAND} -E copy_if_different ${TINYCC_LIBRARY} $<TARGET_FILE_DIR:test-card>)
        endif()
        foreach(card cms)
                add_test(NAME card-${card}-plugin-vs-c COMMAND test-card diff ${card} 200)
                add_test(NAME card-${card}-programs-heard COMMAND test-card heard ${card})
        endforeach()
        add_test(NAME c-card-plugin-api-hooks COMMAND test-card hooks ${CMAKE_CURRENT_SOURCE_DIR}/card/plugins/hooks)
        foreach(plugin bad-name chipset-name old-api)
                add_test(NAME c-card-plugin-api-${plugin}
                        COMMAND test-card load ${CMAKE_CURRENT_SOURCE_DIR}/card/plugins/${plugin} --expect refused)
        endforeach()
        foreach(plugin no-device start-fails does-not-compile)
                add_test(NAME c-card-plugin-api-${plugin}
                        COMMAND test-card load ${CMAKE_CURRENT_SOURCE_DIR}/card/plugins/${plugin} --expect c)
        endforeach()
endif()

# The MCP server's JSON, loopback HTTP and port access log (src/mcp/). Driving a machine
# through it needs an installed MetaPC: tests/mcp/boot_test.py boots one on
# the free Bochs BIOS, after the build, on the package (.github/workflows).
add_executable(test-mcp
        ${CMAKE_SOURCE_DIR}/src/mcp/mcp-json.cc
        ${CMAKE_SOURCE_DIR}/src/mcp/mcp-net.cc
        ${CMAKE_SOURCE_DIR}/src/mcp/mcp-portlog.c
        ${CMAKE_SOURCE_DIR}/src/mcp/mcp-portlog-text.cc
        mcp/test_mcp.cc
        )
target_include_directories(test-mcp PRIVATE ${CMAKE_SOURCE_DIR}/includes/private/mcp ${CMAKE_SOURCE_DIR}/src/mcp)
if(WIN32)
        target_link_libraries(test-mcp PRIVATE ws2_32)
else()
        find_package(Threads REQUIRED)
        target_link_libraries(test-mcp PRIVATE Threads::Threads)
endif()
add_test(NAME mcp-json-http COMMAND test-mcp)

# The MCP server's text screen (src/mcp/mcp-text.c): which page of the video memory is shown.
add_executable(test-mcp-text
        ${CMAKE_SOURCE_DIR}/src/mcp/mcp-text.c
        mcp/test_mcp_text.c
        )
target_include_directories(test-mcp-text PRIVATE ${CMAKE_SOURCE_DIR}/includes/private/mcp)
add_test(NAME mcp-text-screen COMMAND test-mcp-text)

# The motherboard slots of the configuration dialog (src/wx-ui/board-layout.cc):
# slot layouts, which card fits which slot and where a machine's cards go.
add_executable(test-board
        ${CMAKE_SOURCE_DIR}/src/wx-ui/board-layout.cc
        board/test_board.cc
        )
target_include_directories(test-board PRIVATE ${CMAKE_SOURCE_DIR}/includes/private/wx-ui)
add_test(NAME board-layout COMMAND test-board)

# The update notice of the machine manager (src/wx-ui/release-check.cc):
# which GitHub release, if any, is newer than the running MetaPC.
add_executable(test-release-check
        ${CMAKE_SOURCE_DIR}/src/wx-ui/release-check.cc
        ${CMAKE_SOURCE_DIR}/src/mcp/mcp-json.cc
        release-check/test_release_check.cc
        )
target_include_directories(test-release-check PRIVATE ${CMAKE_SOURCE_DIR}/includes/private/wx-ui
        ${CMAKE_SOURCE_DIR}/includes/private/mcp)
add_test(NAME release-check COMMAND test-release-check)

# The track files of a CUE sheet (src/wx-ui/cue-files.cc), which go into a
# machine file with it.
add_executable(test-cue-files
        ${CMAKE_SOURCE_DIR}/src/wx-ui/cue-files.cc
        cue-files/test_cue_files.cc
        )
target_include_directories(test-cue-files PRIVATE ${CMAKE_SOURCE_DIR}/includes/private/wx-ui)
add_test(NAME cue-files COMMAND test-cue-files)

# Machine files (*.metapc), clones and a machine's own files
# (src/wx-ui/machine-archive.cc): exported, imported, damaged, cancelled.
# As version v1.5.0, so that there are newer and older ones.
if(PCEM_DISPLAY_ENGINE STREQUAL "wxWidgets")
        add_executable(test-machine-archive
                ${CMAKE_SOURCE_DIR}/src/wx-ui/machine-archive.cc
                ${CMAKE_SOURCE_DIR}/src/wx-ui/cue-files.cc
                ${CMAKE_SOURCE_DIR}/src/wx-ui/release-check.cc
                ${CMAKE_SOURCE_DIR}/src/mcp/mcp-json.cc
                ${CMAKE_SOURCE_DIR}/src/plugin-api/paths.c
                ${CMAKE_SOURCE_DIR}/src/plugin-api/config.c
                ${CMAKE_SOURCE_DIR}/src/plugin-api/fs-utils.c
                machinefile/test_machine_archive.cc
                )
        target_include_directories(test-machine-archive PRIVATE
                ${CMAKE_SOURCE_DIR}/includes/private
                ${CMAKE_SOURCE_DIR}/includes/private/wx-ui
                ${CMAKE_SOURCE_DIR}/includes/private/mcp
                ${CMAKE_SOURCE_DIR}/includes/private/cdrom
                ${CMAKE_SOURCE_DIR}/includes/private/ide
                ${CMAKE_SOURCE_DIR}/includes/private/plugin-api
                ${CMAKE_SOURCE_DIR}/includes/public
                )
        target_compile_definitions(test-machine-archive PRIVATE pcem_plugin_api_EXPORTS)
        target_compile_options(test-machine-archive PRIVATE -UPCEM_VERSION_STRING "-DPCEM_VERSION_STRING=\"v1.5.0\"")
        target_link_libraries(test-machine-archive PRIVATE ${wxWidgets_LIBRARIES} ${SDL2_LIBRARIES})
        file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/ma)
        add_test(NAME machine-files COMMAND test-machine-archive ${CMAKE_CURRENT_BINARY_DIR}/ma)
        set_tests_properties(machine-files PROPERTIES TIMEOUT 120)

        # What the motherboard search (src/wx-ui/wx-trw.cc) says of a board's
        # Super I/O chip, on boards made in the test: nothing is downloaded.
        add_executable(test-trw-check
                ${CMAKE_SOURCE_DIR}/src/wx-ui/wx-trw.cc
                ${CMAKE_SOURCE_DIR}/src/wx-ui/board-layout.cc
                ${CMAKE_SOURCE_DIR}/src/models/board_io.c
                ${CMAKE_SOURCE_DIR}/src/models/board_parts.c
                ${CMAKE_SOURCE_DIR}/src/plugin-api/paths.c
                ${CMAKE_SOURCE_DIR}/src/plugin-api/config.c
                ${CMAKE_SOURCE_DIR}/src/plugin-api/fs-utils.c
                trw/test_trw_check.cc
                )
        target_include_directories(test-trw-check PRIVATE
                ${CMAKE_SOURCE_DIR}/includes/private/wx-ui
                ${CMAKE_SOURCE_DIR}/includes/private/plugin-api
                ${CMAKE_SOURCE_DIR}/includes/public
                )
        target_compile_definitions(test-trw-check PRIVATE pcem_plugin_api_EXPORTS)
        target_compile_options(test-trw-check PRIVATE -UPCEM_VERSION_STRING "-DPCEM_VERSION_STRING=\"vNext\"")
        target_link_libraries(test-trw-check PRIVATE ${wxWidgets_LIBRARIES} ${SDL2_LIBRARIES})
        add_test(NAME motherboard-search COMMAND test-trw-check)

        # The BIOS image taken out of a zip file, whole or in two halves
        # (src/wx-ui/wx-bios.cc), on zip files made in the test.
        add_executable(test-bios-extract
                ${CMAKE_SOURCE_DIR}/src/wx-ui/wx-bios.cc
                ${CMAKE_SOURCE_DIR}/src/plugin-api/paths.c
                ${CMAKE_SOURCE_DIR}/src/plugin-api/config.c
                ${CMAKE_SOURCE_DIR}/src/plugin-api/fs-utils.c
                trw/test_bios_extract.cc
                )
        target_include_directories(test-bios-extract PRIVATE
                ${CMAKE_SOURCE_DIR}/includes/private/wx-ui
                ${CMAKE_SOURCE_DIR}/includes/private/plugin-api
                ${CMAKE_SOURCE_DIR}/includes/public
                )
        target_compile_definitions(test-bios-extract PRIVATE pcem_plugin_api_EXPORTS)
        target_compile_options(test-bios-extract PRIVATE -UPCEM_VERSION_STRING "-DPCEM_VERSION_STRING=\"vNext\"")
        target_link_libraries(test-bios-extract PRIVATE ${wxWidgets_LIBRARIES} ${SDL2_LIBRARIES})
        add_test(NAME bios-files COMMAND test-bios-extract)
endif()

# The cassette recorder (src/devices/tape_deck.c): TAP, TZX and WAV images
# decode to the pulses the ZX Spectrum ROM reads, and the deck plays, stops
# at the end and at TZX stop marks, winds and counts.
add_executable(test-tape
        ${CMAKE_SOURCE_DIR}/src/devices/tape_deck.c
        tape/test_tape.c
        )
target_include_directories(test-tape PRIVATE ${CMAKE_SOURCE_DIR}/includes/private/devices)
target_compile_definitions(test-tape PRIVATE TAPE_DECK_TEST)
if(NOT APPLE)
        target_link_libraries(test-tape PRIVATE m)
endif()
add_test(NAME tape-deck COMMAND test-tape)

# The CD-R/RW recorder (src/scsi/scsi_cd.c on src/cdrom/cdrom-recorder.c):
# a blank disc burnt command by command as a host adapter sends them, closed,
# reread and reloaded; CD-RW blanking, test writes, reserved tracks, a disc
# ejected half burnt, write pacing, drives that cannot write.
add_executable(test-cd-recorder
        ${CMAKE_SOURCE_DIR}/src/scsi/scsi_cd.c
        ${CMAKE_SOURCE_DIR}/src/cdrom/cdrom-image.cc
        ${CMAKE_SOURCE_DIR}/src/cdrom/cdrom-recorder.c
        ${CMAKE_SOURCE_DIR}/src/cdrom/cdrom-sector.c
        ${CMAKE_SOURCE_DIR}/src/dosbox/cdrom_image.cpp
        cdrom/test_cd_recorder.c
        )
target_compile_options(test-cd-recorder PRIVATE -fno-common)
add_test(NAME cd-recorder COMMAND test-cd-recorder)

# CD images (src/cdrom/cdrom-image.cc, src/dosbox/cdrom_image.cpp): ISO and CUE
# sheets of one and several sessions, as the drive reads them.
add_executable(test-cd-image
        ${CMAKE_SOURCE_DIR}/src/cdrom/cdrom-image.cc
        ${CMAKE_SOURCE_DIR}/src/cdrom/cdrom-recorder.c
        ${CMAKE_SOURCE_DIR}/src/cdrom/cdrom-sector.c
        ${CMAKE_SOURCE_DIR}/src/dosbox/cdrom_image.cpp
        cdrom/test_cd_image.cc
        )
target_compile_options(test-cd-image PRIVATE -fno-common)
file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/cd-image)
add_test(NAME cd-image COMMAND test-cd-image ${CMAKE_CURRENT_BINARY_DIR}/cd-image)

# Audio sources and the inputs they plug into (src/sound/audio_route.c): the
# configured connection, one plug per jack, silence from an empty jack, one
# render per sound frame whoever reads it.
add_executable(test-audio-route
        ${CMAKE_SOURCE_DIR}/src/sound/audio_route.c
        audio/test_audio_route.c
        )
target_include_directories(test-audio-route PRIVATE ${CMAKE_SOURCE_DIR}/includes/private/sound)
target_compile_definitions(test-audio-route PRIVATE AUDIO_ROUTE_TEST)
add_test(NAME audio-route COMMAND test-audio-route)

# A CD drive as an audio source: 44.1 kHz from the drive into 48 kHz frames.
add_executable(test-cd-source
        ${CMAKE_SOURCE_DIR}/src/sound/audio_route.c
        ${CMAKE_SOURCE_DIR}/src/sound/cd_source.c
        audio/test_cd_source.c
        )
target_include_directories(test-cd-source PRIVATE ${CMAKE_SOURCE_DIR}/includes/private/sound)
target_compile_definitions(test-cd-source PRIVATE AUDIO_ROUTE_TEST)
if(NOT WIN32)
        target_link_libraries(test-cd-source m)
endif()
add_test(NAME cd-source COMMAND test-cd-source)

# The parallel ports (src/lpt/lpt.c): each port at its own address with its
# own device, moved by a Super I/O with its device; the cassette interface
# on whichever port it is plugged into; old configurations (lpt1_device).
add_executable(test-lpt
        ${CMAKE_SOURCE_DIR}/src/io.c
        ${CMAKE_SOURCE_DIR}/src/cpu/smp_lock.c
        ${CMAKE_SOURCE_DIR}/src/post_card.c
        ${CMAKE_SOURCE_DIR}/src/lpt/lpt.c
        ${CMAKE_SOURCE_DIR}/src/lpt/lpt_tape.c
        ${CMAKE_SOURCE_DIR}/src/sound/audio_route.c
        lpt/test_lpt.c
        )
target_include_directories(test-lpt PRIVATE ${CMAKE_SOURCE_DIR}/includes/private/sound)
target_compile_definitions(test-lpt PRIVATE AUDIO_ROUTE_TEST)
target_compile_options(test-lpt PRIVATE -fno-common)
add_test(NAME parallel-ports COMMAND test-lpt)

# Floppy images (src/disc/disc_img.c): raw and IBM SaveDskF images, boot
# sectors whose geometry cannot be, images refused or closed twice.
add_executable(test-disc-img
        ${CMAKE_SOURCE_DIR}/src/disc/disc_img.c
        disc/test_disc_img.c
        )
target_compile_options(test-disc-img PRIVATE -fno-common)
file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/disc-img)
add_test(NAME floppy-images COMMAND test-disc-img ${CMAKE_CURRENT_BINARY_DIR}/disc-img)

# Hard disk images (src/hdd): raw, VHD (fixed, dynamic, differencing) and
# ramdisk; data kept across openings, transfers outside the disk, files closed.
add_executable(test-hdd-images
        ${CMAKE_SOURCE_DIR}/src/hdd/hdd_file.c
        ${CMAKE_SOURCE_DIR}/src/hdd/ramdisk/ramdisk.c
        ${CMAKE_SOURCE_DIR}/src/hdd/minivhd/cwalk.c
        ${CMAKE_SOURCE_DIR}/src/hdd/minivhd/libxml2_encoding.c
        ${CMAKE_SOURCE_DIR}/src/hdd/minivhd/minivhd_convert.c
        ${CMAKE_SOURCE_DIR}/src/hdd/minivhd/minivhd_create.c
        ${CMAKE_SOURCE_DIR}/src/hdd/minivhd/minivhd_io.c
        ${CMAKE_SOURCE_DIR}/src/hdd/minivhd/minivhd_manage.c
        ${CMAKE_SOURCE_DIR}/src/hdd/minivhd/minivhd_struct_rw.c
        ${CMAKE_SOURCE_DIR}/src/hdd/minivhd/minivhd_util.c
        hdd/test_hdd_images.c
        )
target_compile_options(test-hdd-images PRIVATE -fno-common)
file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/hdd-images)
add_test(NAME hard-disk-images COMMAND test-hdd-images ${CMAKE_CURRENT_BINARY_DIR}/hdd-images)

# IDE hard disks (src/ide/ide.c): the error for sectors the disk does not
# have or the host cannot read, by PIO, multiple and DMA, LBA and CHS.
add_executable(test-ide
        ${CMAKE_SOURCE_DIR}/src/ide/ide.c
        ide/test_ide.c
        )
target_compile_options(test-ide PRIVATE -fno-common)
add_test(NAME ide-hard-disks COMMAND test-ide)

# The floppy controller, the drives and the IMG and FDI images together
# (src/floppy, src/disc), through the ports as a BIOS uses them.
add_executable(test-floppy
        ${CMAKE_SOURCE_DIR}/src/disc/disc.c
        ${CMAKE_SOURCE_DIR}/src/disc/disc_fdi.c
        ${CMAKE_SOURCE_DIR}/src/disc/disc_img.c
        ${CMAKE_SOURCE_DIR}/src/disc/disc_sector.c
        ${CMAKE_SOURCE_DIR}/src/fdi2raw.c
        ${CMAKE_SOURCE_DIR}/src/floppy/fdc.c
        ${CMAKE_SOURCE_DIR}/src/floppy/fdd.c
        ${CMAKE_SOURCE_DIR}/src/timer.c
        floppy/test_floppy.c
        )
target_compile_options(test-floppy PRIVATE -fno-common)
file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/floppy)
add_test(NAME floppy-controller COMMAND test-floppy ${CMAKE_CURRENT_BINARY_DIR}/floppy)

# The line renderers of the SVGA cards (src/video/vid_svga_render.c): text and
# every colour depth from known VRAM, compared pixel by pixel.
add_executable(test-svga-render
        ${CMAKE_SOURCE_DIR}/src/video/vid_svga_render.c
        video/test_svga_render.c
        )
target_compile_options(test-svga-render PRIVATE -fno-common)
add_test(NAME svga-render COMMAND test-svga-render)

# Drive sounds (src/sound/sound_drives.c): every hard disk seek the guest
# makes is heard, also several commands to one cylinder or there and back.
add_executable(test-drive-sounds
        ${CMAKE_SOURCE_DIR}/src/sound/sound_drives.c
        sound/test_drive_sounds.c
        )
target_compile_options(test-drive-sounds PRIVATE -fno-common)
if(NOT APPLE)
        target_link_libraries(test-drive-sounds PRIVATE m)
endif()
add_test(NAME drive-sounds COMMAND test-drive-sounds)

add_executable(test-pc-speaker
        ${CMAKE_SOURCE_DIR}/src/sound/sound_speaker.c
        sound/test_pc_speaker.c
        )
target_compile_options(test-pc-speaker PRIVATE -fno-common)
if(NOT APPLE)
        target_link_libraries(test-pc-speaker PRIVATE m)
endif()
add_test(NAME pc-speaker COMMAND test-pc-speaker)

# The shape of a resizable 4:3 screen (includes/private/video/screen_shape.h)
add_executable(test-screen-shape video/test_screen_shape.c)
add_test(NAME screen-shape COMMAND test-screen-shape)

# Fakes OpenAL with the OpenAL Soft headers; Apple's framework declares the API differently
if(NOT APPLE)
        add_executable(test-openal-reopen
                ${CMAKE_SOURCE_DIR}/src/sound/soundopenal.c
                sound/test_openal_reopen.c
                )
        target_compile_definitions(test-openal-reopen PRIVATE AL_LIBTYPE_STATIC)
        target_compile_options(test-openal-reopen PRIVATE -fno-common)
        target_link_libraries(test-openal-reopen PRIVATE m)
        add_test(NAME openal-reopen COMMAND test-openal-reopen)
endif()

# Game ports (src/joystick/gameport.c): the motherboard's and the sound
# card's; the joystick on the one the configuration names, or the first.
add_executable(test-gameport
        ${CMAKE_SOURCE_DIR}/src/io.c
        ${CMAKE_SOURCE_DIR}/src/cpu/smp_lock.c
        ${CMAKE_SOURCE_DIR}/src/post_card.c
        ${CMAKE_SOURCE_DIR}/src/joystick/gameport.c
        gameport/test_gameport.c
        )
target_compile_options(test-gameport PRIVATE -fno-common)
add_test(NAME game-ports COMMAND test-gameport)

# The ports a real motherboard has (src/models/board_io.c): The Retro Web's
# table, the multi-I/O card's ports after the board's, old machines' joystick.
add_executable(test-board-io
        ${CMAKE_SOURCE_DIR}/src/models/board_io.c
        boardio/test_board_io.c
        )
target_compile_options(test-board-io PRIVATE -fno-common)
add_test(NAME board-ports COMMAND test-board-io)

# The chips a board can have in place of its own (src/models/board_parts.c),
# and the log's warning when a configuration names one it cannot have.
add_executable(test-board-parts
        ${CMAKE_SOURCE_DIR}/src/models/board_parts.c
        boardparts/test_board_parts.c
        )
target_compile_options(test-board-parts PRIVATE -fno-common)
add_test(NAME board-parts COMMAND test-board-parts)

# AGP (src/bus/agp.c, src/bus/pci.c): the bus behind the PCI-to-AGP bridge
# of the i440BX and the VIA MVP3 (src/models/i440bx.c, mvp3.c), the
# aperture and its remapping table, the AGP capability of a card, the
# Banshee/Voodoo3 command FIFO in AGP memory (src/video/vid_voodoo_agp.c).
add_executable(test-agp
        ${CMAKE_SOURCE_DIR}/src/bus/agp.c
        ${CMAKE_SOURCE_DIR}/src/bus/pci.c
        ${CMAKE_SOURCE_DIR}/src/models/i440bx.c
        ${CMAKE_SOURCE_DIR}/src/models/mvp3.c
        ${CMAKE_SOURCE_DIR}/src/video/vid_voodoo_agp.c
        agp/test_agp.c
        )
target_compile_options(test-agp PRIVATE -fno-common)
add_test(NAME agp COMMAND test-agp)

# PCI configuration mechanism 2 (src/bus/pci.c), of the i430LX boards: the
# devices' registers opened and closed through port CF8h.
add_executable(test-pci
        ${CMAKE_SOURCE_DIR}/src/bus/pci.c
        ${CMAKE_SOURCE_DIR}/src/io.c
        ${CMAKE_SOURCE_DIR}/src/cpu/smp_lock.c
        ${CMAKE_SOURCE_DIR}/src/post_card.c
        pci/test_pci.c
        )
target_compile_options(test-pci PRIVATE -fno-common)
add_test(NAME pci-mechanism-2 COMMAND test-pci)

# The POST card (src/post_card.c): the codes written to port 80h, the BIOS
# found in the ROM and what its codes mean, on the free BIOSes MetaPC ships.
add_executable(test-post-card
        ${CMAKE_SOURCE_DIR}/src/post_card.c
        postcard/test_post_card.c
        )
target_include_directories(test-post-card PRIVATE ${CMAKE_SOURCE_DIR}/includes/private)
target_compile_options(test-post-card PRIVATE -fno-common)
add_test(NAME post-card COMMAND test-post-card ${CMAKE_SOURCE_DIR})

# The data paths in pcem.cfg: relative to the program in its folder, so the
# folder can be moved; a folder that was moved falls back to the data
# folder's own.
add_executable(test-paths
        ${CMAKE_SOURCE_DIR}/src/plugin-api/paths.c
        ${CMAKE_SOURCE_DIR}/src/plugin-api/config.c
        ${CMAKE_SOURCE_DIR}/src/plugin-api/fs-utils.c
        paths/test_paths.c
        )
target_include_directories(test-paths PRIVATE
        ${CMAKE_SOURCE_DIR}/includes/private
        ${CMAKE_SOURCE_DIR}/includes/private/plugin-api
        ${CMAKE_SOURCE_DIR}/includes/public
        )
# the plugin API's own sources, not their users
target_compile_definitions(test-paths PRIVATE pcem_plugin_api_EXPORTS)
target_link_libraries(test-paths PRIVATE ${SDL2_LIBRARIES})
add_test(NAME paths-portable COMMAND test-paths)

# The locks of a multiprocessor board whose CPUs run on their own threads
# (src/cpu/smp_lock.c), from two host threads: on Arm hosts too, where a
# missing barrier would lose additions.
add_executable(test-smp-lock
        ${CMAKE_SOURCE_DIR}/src/cpu/smp_lock.c
        ${CMAKE_SOURCE_DIR}/src/thread.c
        smp/test_smp_lock.c
        )
target_compile_options(test-smp-lock PRIVATE -fno-common)
if(NOT WIN32)
        find_package(Threads REQUIRED)
        target_link_libraries(test-smp-lock PRIVATE Threads::Threads)
endif()
add_test(NAME smp-locks COMMAND test-smp-lock)

# The PIIX4's power management registers (src/models/piix_pm.c): GPEN and
# PMEN are two registers.
add_executable(test-piix-pm
        ${CMAKE_SOURCE_DIR}/src/models/piix_pm.c
        piix/test_piix_pm.c
        )
target_compile_options(test-piix-pm PRIVATE -fno-common)
add_test(NAME piix4-power-management COMMAND test-piix-pm)

# The 8254 timer (src/models/pit.c) in mode 4, Linux's one-shot clock events.
add_executable(test-pit
        ${CMAKE_SOURCE_DIR}/src/models/pit.c
        ${CMAKE_SOURCE_DIR}/src/timer.c
        pit/test_pit.c
        )
target_compile_options(test-pit PRIVATE -fno-common)
add_test(NAME pit-mode4 COMMAND test-pit)

# The file each machine keeps the contents of its flash BIOS in.
add_executable(test-flash-file
        ${CMAKE_SOURCE_DIR}/src/flash/flash_file.c
        ${CMAKE_SOURCE_DIR}/src/flash/intel_flash.c
        flash/test_flash_file.c
        )
target_compile_options(test-flash-file PRIVATE -fno-common)
add_test(NAME flash-file COMMAND test-flash-file)

# The same years in both of MetaPC's own copyright notices.
add_test(NAME copyright-notices
        COMMAND ${CMAKE_COMMAND} -DROOT=${CMAKE_SOURCE_DIR} -P ${CMAKE_CURRENT_SOURCE_DIR}/notices/check.cmake)
