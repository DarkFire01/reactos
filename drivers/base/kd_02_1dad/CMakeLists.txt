
spec2def(kd_02_1dad.dll kd_02_1dad.spec ADD_IMPORTLIB)
add_definitions(-D_KDNET_EXTENSION_MACROS_)

list(APPEND SOURCE
    kdext.c
    funadmin.c
    funeth.c
    kdfun.h)

add_library(kd_02_1dad MODULE
    ${SOURCE}
    kd_02_1dad.rc
    ${CMAKE_CURRENT_BINARY_DIR}/kd_02_1dad.def)

set_module_type(kd_02_1dad kerneldll ENTRYPOINT 0)
set_subsystem(kd_02_1dad native)
add_importlibs(kd_02_1dad ntoskrnl hal)
add_dependencies(kd_02_1dad psdk bugcodes)
add_cd_file(TARGET kd_02_1dad DESTINATION reactos/system32 NO_CAB FOR all)
