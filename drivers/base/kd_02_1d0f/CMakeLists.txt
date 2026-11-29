
spec2def(kd_02_1d0f.dll kd_02_1d0f.spec ADD_IMPORTLIB)
add_definitions(-D_KDNET_EXTENSION_MACROS_)

list(APPEND SOURCE
    kdext.c
    enacom.c
    enaeth.c
    enanic.c
    enapci.c
    kdena.h)

add_library(kd_02_1d0f MODULE
    ${SOURCE}
    kd_02_1d0f.rc
    ${CMAKE_CURRENT_BINARY_DIR}/kd_02_1d0f.def)

set_module_type(kd_02_1d0f kerneldll ENTRYPOINT 0)
set_subsystem(kd_02_1d0f native)
add_importlibs(kd_02_1d0f ntoskrnl hal)
add_dependencies(kd_02_1d0f psdk bugcodes)
add_cd_file(TARGET kd_02_1d0f DESTINATION reactos/system32 NO_CAB FOR all)
