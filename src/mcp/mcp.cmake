set(PCEM_PRIVATE_API ${PCEM_PRIVATE_API}
        ${CMAKE_SOURCE_DIR}/includes/private/mcp/mcp.h
        ${CMAKE_SOURCE_DIR}/includes/private/mcp/mcp-emu.h
        ${CMAKE_SOURCE_DIR}/includes/private/mcp/mcp-json.h
        ${CMAKE_SOURCE_DIR}/includes/private/mcp/mcp-portlog.h
        ${CMAKE_SOURCE_DIR}/includes/private/mcp/mcp-ui.h
        )

set(PCEM_SRC ${PCEM_SRC}
        mcp/mcp-emu.c
        mcp/mcp-json.cc
        mcp/mcp-launcher.cc
        mcp/mcp-net.cc
        mcp/mcp-png.c
        mcp/mcp-portlog.c
        mcp/mcp-portlog-text.cc
        mcp/mcp-server.cc
        mcp/mcp-text.c
        mcp/mcp-tools.cc
        )

# The screenshots are PNG, deflated with zlib.
find_package(ZLIB REQUIRED)
set(PCEM_ADDITIONAL_LIBS ${PCEM_ADDITIONAL_LIBS} ZLIB::ZLIB)
if(${CMAKE_SYSTEM_NAME} STREQUAL "Windows")
        set(PCEM_ADDITIONAL_LIBS ${PCEM_ADDITIONAL_LIBS} ws2_32)
        # The machine's own windows (wx-mcp-ui.cc): Windows' accessibility API reads task dialogs.
        set(PCEM_ADDITIONAL_LIBS ${PCEM_ADDITIONAL_LIBS} oleacc ole32 oleaut32)
endif()
