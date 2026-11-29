
spec2def(kd_07_1415.dll kd_07_1415.spec ADD_IMPORTLIB)
add_definitions(-D_KDNET_EXTENSION_MACROS_)

list(APPEND SOURCE
    oxpci95x.c)

add_library(kd_07_1415 MODULE
    ${SOURCE}
    kd_07_1415.rc
    ${CMAKE_CURRENT_BINARY_DIR}/kd_07_1415.def)

set_module_type(kd_07_1415 kerneldll ENTRYPOINT 0)
set_subsystem(kd_07_1415 native)
add_importlibs(kd_07_1415 ntoskrnl hal)
add_dependencies(kd_07_1415 psdk bugcodes)
add_cd_file(TARGET kd_07_1415 DESTINATION reactos/system32 NO_CAB FOR all)
