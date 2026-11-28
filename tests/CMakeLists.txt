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
