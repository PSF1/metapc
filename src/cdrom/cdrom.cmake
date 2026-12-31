set(PCEM_PRIVATE_API ${PCEM_PRIVATE_API}
        ${CMAKE_SOURCE_DIR}/includes/private/cdrom/cdrom-image.h
        ${CMAKE_SOURCE_DIR}/includes/private/cdrom/cdrom-host.h
        ${CMAKE_SOURCE_DIR}/includes/private/cdrom/cdrom-ioctl.h
        ${CMAKE_SOURCE_DIR}/includes/private/cdrom/cdrom-null.h
        ${CMAKE_SOURCE_DIR}/includes/private/cdrom/cdrom-recorder.h
        ${CMAKE_SOURCE_DIR}/includes/private/cdrom/cdrom-sector.h
        )

set(PCEM_SRC ${PCEM_SRC}
        cdrom/cdrom-image.cc
        cdrom/cdrom-host.c
        cdrom/cdrom-null.c
        cdrom/cdrom-recorder.c
        cdrom/cdrom-sector.c
        )

if(${CMAKE_SYSTEM_NAME} STREQUAL "Linux")
        set(PCEM_SRC ${PCEM_SRC} ${PCEM_SRC_CDROM}
                cdrom/cdrom-ioctl-linux.c
                )
endif()

if(${CMAKE_SYSTEM_NAME} STREQUAL "Windows")
        set(PCEM_SRC ${PCEM_SRC} ${PCEM_SRC_CDROM}
                cdrom/cdrom-ioctl.c
                )
endif()

if(${CMAKE_SYSTEM_NAME} STREQUAL "Darwin")
        set(PCEM_SRC ${PCEM_SRC} ${PCEM_SRC_CDROM}
                cdrom/cdrom-ioctl-osx.c
                )
endif()

