set(PCEM_DEFINES ${PCEM_DEFINES} PCEM_TINYCC)

set(PCEM_PRIVATE_API ${PCEM_PRIVATE_API}
        ${CMAKE_SOURCE_DIR}/includes/private/cplugin/c-plugins.h
        ${CMAKE_SOURCE_DIR}/includes/private/cplugin/c-exports.h
        ${CMAKE_SOURCE_DIR}/includes/private/cplugin/c-exports-table.h
        )

set(PCEM_SRC ${PCEM_SRC}
        cplugin/c-plugins.c
        cplugin/c-plugins-find.c
        cplugin/c-exports.c
        )

include_directories(${TINYCC_INCLUDE_DIR})
set(PCEM_ADDITIONAL_LIBS ${PCEM_ADDITIONAL_LIBS} ${TINYCC_LIBRARIES})
