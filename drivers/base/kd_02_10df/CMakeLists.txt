
spec2def(kd_02_10df.dll kd_02_10df.spec ADD_IMPORTLIB)
add_definitions(-D_KDNET_EXTENSION_MACROS_)

list(APPEND SOURCE
    becmd.c
    benic.c
    bequeue.c
    kdext.c
    kdemulex.h)

add_library(kd_02_10df MODULE
    ${SOURCE}
    kd_02_10df.rc
    ${CMAKE_CURRENT_BINARY_DIR}/kd_02_10df.def)

set_module_type(kd_02_10df kerneldll ENTRYPOINT 0)
set_subsystem(kd_02_10df native)
add_importlibs(kd_02_10df ntoskrnl hal)
add_dependencies(kd_02_10df psdk bugcodes)
add_cd_file(TARGET kd_02_10df DESTINATION reactos/system32 NO_CAB FOR all)
