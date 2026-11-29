
spec2def(kd_02_1137.dll kd_02_1137.spec ADD_IMPORTLIB)
add_definitions(-D_KDNET_EXTENSION_MACROS_)

list(APPEND SOURCE
    kdext.c
    vicnic.c
    vnicdev.c
    kdvic.h)

add_library(kd_02_1137 MODULE
    ${SOURCE}
    kd_02_1137.rc
    ${CMAKE_CURRENT_BINARY_DIR}/kd_02_1137.def)

set_module_type(kd_02_1137 kerneldll ENTRYPOINT 0)
set_subsystem(kd_02_1137 native)
add_importlibs(kd_02_1137 ntoskrnl hal)
add_dependencies(kd_02_1137 psdk bugcodes)
add_cd_file(TARGET kd_02_1137 DESTINATION reactos/system32 NO_CAB FOR all)
