
include_directories(${REACTOS_SOURCE_DIR}/sdk/include/reactos/drivers)

list(APPEND SOURCE
    broker.c
    client.c
    condrv.c
    connect.c
    display.c
    ioqueue.c
    server.c
    condrvp.h)

add_library(condrv MODULE
    ${SOURCE}
    condrv.rc)

set_module_type(condrv kernelmodedriver)
target_link_libraries(condrv ${PSEH_LIB})
add_importlibs(condrv ntoskrnl hal)
add_pch(condrv condrvp.h SOURCE)
add_cd_file(TARGET condrv DESTINATION reactos/system32/drivers NO_CAB FOR all)
