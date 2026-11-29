
spec2def(kd_02_1969.dll kd_02_1969.spec ADD_IMPORTLIB)
add_definitions(-D_KDNET_EXTENSION_MACROS_)

list(APPEND SOURCE
    kdext.c
    atlmac.c
    atlnic.c
    atlphy.c
    kdatl.h)

add_library(kd_02_1969 MODULE
    ${SOURCE}
    kd_02_1969.rc
    ${CMAKE_CURRENT_BINARY_DIR}/kd_02_1969.def)

set_module_type(kd_02_1969 kerneldll ENTRYPOINT 0)
set_subsystem(kd_02_1969 native)
add_importlibs(kd_02_1969 ntoskrnl hal)
add_dependencies(kd_02_1969 psdk bugcodes)
add_cd_file(TARGET kd_02_1969 DESTINATION reactos/system32 NO_CAB FOR all)
