
spec2def(kd_02_1af4.dll kd_02_1af4.spec ADD_IMPORTLIB)
add_definitions(-D_KDNET_EXTENSION_MACROS_)

list(APPEND SOURCE
    kdext.c
    virtio.c
    kdvirtio.h)

add_library(kd_02_1af4 MODULE
    ${SOURCE}
    kd_02_1af4.rc
    ${CMAKE_CURRENT_BINARY_DIR}/kd_02_1af4.def)

set_module_type(kd_02_1af4 kerneldll ENTRYPOINT 0)
set_subsystem(kd_02_1af4 native)
add_importlibs(kd_02_1af4 ntoskrnl hal)
add_dependencies(kd_02_1af4 psdk bugcodes)
add_cd_file(TARGET kd_02_1af4 DESTINATION reactos/system32 NO_CAB FOR all)
