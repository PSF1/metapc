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

# The Lua core (plugins/lua/808x.lua) against the same hashes, and step by
# step against the C core, which points at the first step where they differ.
if(PCEM_LUA)
        target_sources(test-808x PRIVATE
                ${CMAKE_SOURCE_DIR}/src/lua/lua-state.c
                ${CMAKE_SOURCE_DIR}/src/lua/lua-machine.c
                ${CMAKE_SOURCE_DIR}/src/lua/lua-x86.c
                ${CMAKE_SOURCE_DIR}/src/lua/lua-cpu.c
                ${CMAKE_SOURCE_DIR}/src/cpu/cpu_plugins.c
                ${CMAKE_SOURCE_DIR}/src/cpu/cpu_tables.c
                )
        target_compile_definitions(test-808x PRIVATE
                TEST_WITH_LUA
                TEST_LUA_PLUGIN="${CMAKE_SOURCE_DIR}/plugins/lua/808x.lua"
                )
        target_sources(test-808x PRIVATE cpu808x/test_plugins.c)
        target_link_libraries(test-808x PRIVATE PkgConfig::LUAJIT)

        add_test(NAME cpu808x-lua-core
                COMMAND test-808x check ${CMAKE_CURRENT_SOURCE_DIR}/cpu808x/golden-808x.txt --core lua)
        add_test(NAME cpu808x-lua-vs-c
                COMMAND test-808x diff 0 100)
        # The CPU plugin API: models added by plugins, refused plugins, failing cores.
        add_test(NAME lua-cpu-plugin-api
                COMMAND test-808x plugins ${CMAKE_CURRENT_SOURCE_DIR}/cpu808x/plugins)
endif()

# The 80186/80188 core (plugins/lua/186.lua), a CPU PCem has no C core for,
# on tests captured from real chips (cpu186/data, from the SingleStepTests
# suites: see cpu186/README.md).
find_package(ZLIB)
if(PCEM_LUA AND ZLIB_FOUND)
        add_executable(test-186
                ${CMAKE_SOURCE_DIR}/src/cpu/808x.c
                ${CMAKE_SOURCE_DIR}/src/cpu/x87.c
                ${CMAKE_SOURCE_DIR}/src/cpu/x87_timings.c
                ${CMAKE_SOURCE_DIR}/src/cpu/cpu_plugins.c
                ${CMAKE_SOURCE_DIR}/src/cpu/cpu_tables.c
                ${CMAKE_SOURCE_DIR}/src/lua/lua-state.c
                ${CMAKE_SOURCE_DIR}/src/lua/lua-machine.c
                ${CMAKE_SOURCE_DIR}/src/lua/lua-x86.c
                ${CMAKE_SOURCE_DIR}/src/lua/lua-cpu.c
                cpu808x/test_stubs.c
                cpu186/singlestep.c
                cpu186/test_186.c
                )
        target_include_directories(test-186 PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/cpu808x ${CMAKE_CURRENT_SOURCE_DIR}/cpu186)
        target_compile_options(test-186 PRIVATE -fno-common)
        target_compile_definitions(test-186 PRIVATE
                TEST_WITH_LUA
                TEST_186_PLUGIN="${CMAKE_SOURCE_DIR}/plugins/lua/186.lua"
                )
        target_link_libraries(test-186 PRIVATE PkgConfig::LUAJIT ZLIB::ZLIB)
        if(NOT APPLE)
                target_link_libraries(test-186 PRIVATE m)
        endif()
        add_test(NAME cpu186-singlestep
                COMMAND test-186 ${CMAKE_CURRENT_SOURCE_DIR}/cpu186/data)
        # Interrupts, HLT, traps, the peripheral block, timing sanity.
        add_test(NAME cpu186-scenarios COMMAND test-186 scenarios)
        # Random code with timer interrupts and NMIs: the core never fails.
        add_test(NAME cpu186-fuzz COMMAND test-186 fuzz 50)

        # The NEC V20/V30 core (plugins/lua/nec.lua), on the SingleStepTests
        # V20 suite (cpunec/data: see cpunec/README.md) and on scenarios,
        # its 8080 emulation mode among them.
        add_executable(test-nec
                ${CMAKE_SOURCE_DIR}/src/cpu/808x.c
                ${CMAKE_SOURCE_DIR}/src/cpu/x87.c
                ${CMAKE_SOURCE_DIR}/src/cpu/x87_timings.c
                ${CMAKE_SOURCE_DIR}/src/cpu/cpu_plugins.c
                ${CMAKE_SOURCE_DIR}/src/cpu/cpu_tables.c
                ${CMAKE_SOURCE_DIR}/src/lua/lua-state.c
                ${CMAKE_SOURCE_DIR}/src/lua/lua-machine.c
                ${CMAKE_SOURCE_DIR}/src/lua/lua-x86.c
                ${CMAKE_SOURCE_DIR}/src/lua/lua-cpu.c
                cpu808x/test_stubs.c
                cpu186/singlestep.c
                cpunec/test_nec.c
                )
        target_include_directories(test-nec PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/cpu808x ${CMAKE_CURRENT_SOURCE_DIR}/cpu186)
        target_compile_options(test-nec PRIVATE -fno-common)
        target_compile_definitions(test-nec PRIVATE
                TEST_WITH_LUA
                TEST_NEC_PLUGIN="${CMAKE_SOURCE_DIR}/plugins/lua/nec.lua"
                )
        target_link_libraries(test-nec PRIVATE PkgConfig::LUAJIT ZLIB::ZLIB)
        if(NOT APPLE)
                target_link_libraries(test-nec PRIVATE m)
        endif()
        add_test(NAME cpunec-singlestep
                COMMAND test-nec ${CMAKE_CURRENT_SOURCE_DIR}/cpunec/data)
        add_test(NAME cpunec-scenarios COMMAND test-nec scenarios)
        add_test(NAME cpunec-fuzz COMMAND test-nec fuzz 50)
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
        ${CMAKE_SOURCE_DIR}/src/cpu/cpu_tables.c
        ${CMAKE_SOURCE_DIR}/src/cpu/x86seg.c
        ${CMAKE_SOURCE_DIR}/src/cpu/x87.c
        ${CMAKE_SOURCE_DIR}/src/cpu/x87_timings.c
        ${CMAKE_SOURCE_DIR}/src/memory/mem.c
        ${TEST386_CODEGEN}
        ${TEST386_BACKEND}
        cpu386/test_stubs.c
        cpu386/test_gen.c
        cpu386/test_386.c
        )
target_include_directories(test-386 PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/cpu386)
if(NOT APPLE)
        target_link_libraries(test-386 PRIVATE m)
endif()
if(PCEM_LUA)
        target_sources(test-386 PRIVATE
                ${CMAKE_SOURCE_DIR}/src/lua/lua-state.c
                ${CMAKE_SOURCE_DIR}/src/lua/lua-machine.c
                ${CMAKE_SOURCE_DIR}/src/lua/lua-x86.c
                ${CMAKE_SOURCE_DIR}/src/lua/lua-cpu.c
                ${CMAKE_SOURCE_DIR}/src/cpu/cpu_plugins.c
                )
        target_sources(test-386 PRIVATE cpu386/test_diff.c)
        target_compile_definitions(test-386 PRIVATE TEST_WITH_LUA)
        target_link_libraries(test-386 PRIVATE PkgConfig::LUAJIT)
endif()
if(PCEM_TINYCC)
        # C plugins (src/cplugin): the K6-2 plugin against the C dynarec.
        target_sources(test-386 PRIVATE
                ${CMAKE_SOURCE_DIR}/src/cplugin/c-plugins.c
                ${CMAKE_SOURCE_DIR}/src/cplugin/c-exports.c
                cpu386/test_cdiff.c
                )
        if(NOT PCEM_LUA)
                target_sources(test-386 PRIVATE ${CMAKE_SOURCE_DIR}/src/cpu/cpu_plugins.c)
        endif()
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
# The programs boot and run on both C cores.
add_test(NAME cpu386-c-dynarec COMMAND test-386 hash int --core dynarec --slices 2)
add_test(NAME cpu386-c-interpreter COMMAND test-386 hash int --core interp --slices 2)
# The K6-2 C plugin (plugins/c/k6) compiles and runs the same programs. It
# carries the dynarec's x86-64 backend only.
if(PCEM_TINYCC AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
        add_test(NAME cpu386-c-plugin-k6
                COMMAND test-386 hash int --core c --slices 2 --cplugin ${CMAKE_SOURCE_DIR}/plugins/c/k6)
endif()
# The K6-2+ Lua core (plugins/lua/k6.lua, installed with enabled = false:
# the tests load it directly, enabled or not) against the C interpreter, on
# random programs, compared after every block it runs.
if(PCEM_LUA)
        add_test(NAME cpu386-lua-k6-vs-c
                COMMAND test-386 diff 0 100 --plugin ${CMAKE_SOURCE_DIR}/plugins/lua/k6.lua)
        # The same with every instruction a block of its own, so each one is
        # compared on its own.
        add_test(NAME cpu386-lua-k6-vs-c-single
                COMMAND test-386 diff 100 100 --plugin ${CMAKE_SOURCE_DIR}/plugins/lua/k6.lua)
        set_tests_properties(cpu386-lua-k6-vs-c-single PROPERTIES ENVIRONMENT K6_MAXINS=1)
endif()

# Chipsets as Lua plugins against C code: the OPTi 82C495 plugin
# (plugins/lua/opti495.lua) against src/models/opti495.c, the OPTi 82C802G
# plugin (plugins/lua/opti802g.lua) against 86Box's code for it
# (chipset/86box, see its README.md), the 82C802G's port 92h and DRAM
# banks; and the chipset plugin API.
if(PCEM_LUA)
        add_library(test-chipset-86box OBJECT
                chipset/86box/opti895.c
                chipset/86box/shim.c
                )
        target_include_directories(test-chipset-86box BEFORE PRIVATE
                ${CMAKE_CURRENT_SOURCE_DIR}/chipset/86box
                ${CMAKE_CURRENT_SOURCE_DIR}/chipset/86box/include
                )
        add_executable(test-chipset
                ${CMAKE_SOURCE_DIR}/src/io.c
                ${CMAKE_SOURCE_DIR}/src/models/opti495.c
                ${CMAKE_SOURCE_DIR}/src/lua/lua-state.c
                ${CMAKE_SOURCE_DIR}/src/lua/lua-machine.c
                ${CMAKE_SOURCE_DIR}/src/lua/lua-io.c
                ${CMAKE_SOURCE_DIR}/src/lua/lua-board.c
                ${CMAKE_SOURCE_DIR}/src/lua/lua-chipset.c
                chipset/test_chipset.c
                $<TARGET_OBJECTS:test-chipset-86box>
                )
        target_compile_options(test-chipset PRIVATE -fno-common)
        target_compile_definitions(test-chipset PRIVATE
                PCEM_LUA
                TEST_PLUGIN_DIR="${CMAKE_SOURCE_DIR}/plugins/lua"
                )
        target_link_libraries(test-chipset PRIVATE PkgConfig::LUAJIT)
        if(NOT APPLE)
                target_link_libraries(test-chipset PRIVATE m)
        endif()
        add_test(NAME chipset-opti495-lua-vs-c COMMAND test-chipset diff opti495 500)
        add_test(NAME chipset-opti802g-lua-vs-86box COMMAND test-chipset diff opti802g 500)
        add_test(NAME chipset-opti802g-port92 COMMAND test-chipset port92)
        add_test(NAME chipset-opti802g-banks COMMAND test-chipset banks)
        foreach(plugin bad-name future-api no-start)
                add_test(NAME lua-chipset-api-${plugin}
                        COMMAND test-chipset load ${CMAKE_CURRENT_SOURCE_DIR}/chipset/plugins/${plugin}.lua --expect refused)
        endforeach()
        foreach(plugin start-fails bad-handler-args)
                add_test(NAME lua-chipset-api-${plugin}
                        COMMAND test-chipset load ${CMAKE_CURRENT_SOURCE_DIR}/chipset/plugins/${plugin}.lua --expect c)
        endforeach()
        add_test(NAME lua-chipset-api-handler-fails
                COMMAND test-chipset load ${CMAKE_CURRENT_SOURCE_DIR}/chipset/plugins/handler-fails.lua --expect handler-fails)
endif()

# The MCP server's JSON and loopback HTTP (src/mcp/). Driving a machine
# through it needs ROMs: tests/mcp/boot_test.py does that by hand.
add_executable(test-mcp
        ${CMAKE_SOURCE_DIR}/src/mcp/mcp-json.cc
        ${CMAKE_SOURCE_DIR}/src/mcp/mcp-net.cc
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

# The motherboard slots of the configuration dialog (src/wx-ui/board-layout.cc):
# slot layouts, which card fits which slot and where a machine's cards go.
add_executable(test-board
        ${CMAKE_SOURCE_DIR}/src/wx-ui/board-layout.cc
        board/test_board.cc
        )
target_include_directories(test-board PRIVATE ${CMAKE_SOURCE_DIR}/includes/private/wx-ui)
add_test(NAME board-layout COMMAND test-board)
