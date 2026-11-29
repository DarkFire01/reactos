
spec2def(kd_02_19a2.dll kd_02_19a2.spec ADD_IMPORTLIB)
add_definitions(-D_KDNET_EXTENSION_MACROS_)

list(APPEND SOURCE
    ../kd_02_10df/becmd.c
    ../kd_02_10df/benic.c
    ../kd_02_10df/bequeue.c
    ../kd_02_10df/kdext.c
    ../kd_02_10df/kdemulex.h)

add_library(kd_02_19a2 MODULE
    ${SOURCE}
    kd_02_19a2.rc
    ${CMAKE_CURRENT_BINARY_DIR}/kd_02_19a2.def)

set_module_type(kd_02_19a2 kerneldll ENTRYPOINT 0)
set_subsystem(kd_02_19a2 native)
add_importlibs(kd_02_19a2 ntoskrnl hal)
add_dependencies(kd_02_19a2 psdk bugcodes)
add_cd_file(TARGET kd_02_19a2 DESTINATION reactos/system32 NO_CAB FOR all)
