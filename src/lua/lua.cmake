set(PCEM_DEFINES ${PCEM_DEFINES} PCEM_LUA)

set(PCEM_PRIVATE_API ${PCEM_PRIVATE_API}
        ${CMAKE_SOURCE_DIR}/includes/private/lua/lua-engine.h
        ${CMAKE_SOURCE_DIR}/includes/private/lua/lua-bridge.h
        ${CMAKE_SOURCE_DIR}/includes/private/lua/lua-machine.h
        ${CMAKE_SOURCE_DIR}/includes/private/lua/lua-x86.h
        ${CMAKE_SOURCE_DIR}/includes/private/lua/lua-cpu.h
        )

set(PCEM_SRC ${PCEM_SRC}
        lua/lua-engine.c
        lua/lua-state.c
        lua/lua-machine.c
        lua/lua-x86.c
        lua/lua-cpu.c
        )

set(PCEM_ADDITIONAL_LIBS ${PCEM_ADDITIONAL_LIBS} PkgConfig::LUAJIT)
