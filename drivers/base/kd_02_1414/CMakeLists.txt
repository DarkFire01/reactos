
spec2def(kd_02_1414.dll kd_02_1414.spec ADD_IMPORTLIB)
add_definitions(-D_KDNET_EXTENSION_MACROS_)

list(APPEND SOURCE
    kdext.c
    gdma.c
    hwc.c
    mana.c
    kdmana.h)

add_library(kd_02_1414 MODULE
    ${SOURCE}
    kd_02_1414.rc
    ${CMAKE_CURRENT_BINARY_DIR}/kd_02_1414.def)

set_module_type(kd_02_1414 kerneldll ENTRYPOINT 0)
set_subsystem(kd_02_1414 native)
add_importlibs(kd_02_1414 ntoskrnl hal)
add_dependencies(kd_02_1414 psdk bugcodes)
add_cd_file(TARGET kd_02_1414 DESTINATION reactos/system32 NO_CAB FOR all)
