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
