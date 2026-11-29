spec2def(kd_02_14e4.dll kd_02_14e4.spec ADD_IMPORTLIB)
add_definitions(-D_KDNET_EXTENSION_MACROS_)

list(APPEND SOURCE
    kdext.c
    tg3.c
    tg3fiber.c
    tg3hw.c
    tg3nic.c
    tg3nvram.c
    tg3phy.c
    bnx2.c
    bnx2x.c
    bnxt.c
    bnxthw.c
    bnxthwrm.c
    bnxtnic.c
    bnxt.h
    kdbcm.h
    tg3.h)

add_library(kd_02_14e4 MODULE
    ${SOURCE}
    kd_02_14e4.rc
    ${CMAKE_CURRENT_BINARY_DIR}/kd_02_14e4.def)

set_module_type(kd_02_14e4 kerneldll ENTRYPOINT 0)
set_subsystem(kd_02_14e4 native)
add_importlibs(kd_02_14e4 ntoskrnl hal)
add_dependencies(kd_02_14e4 psdk bugcodes)
add_cd_file(TARGET kd_02_14e4 DESTINATION reactos/system32 NO_CAB FOR all)
