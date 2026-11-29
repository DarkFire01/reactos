
spec2def(kd_8003_10de.dll kd_8003_10de.spec ADD_IMPORTLIB)
add_definitions(-DKD5143_MTU3)
include_directories(${CMAKE_CURRENT_SOURCE_DIR}/../kd_8003_5143)

list(APPEND SOURCE
    kdext.c
    mtu3.c
    uart.c
    ../kd_8003_5143/usbfn.c
    kd10de.h)

add_library(kd_8003_10de MODULE
    ${SOURCE}
    kd_8003_10de.rc
    ${CMAKE_CURRENT_BINARY_DIR}/kd_8003_10de.def)

set_module_type(kd_8003_10de kerneldll ENTRYPOINT 0)
set_subsystem(kd_8003_10de native)
add_importlibs(kd_8003_10de ntoskrnl hal)
add_dependencies(kd_8003_10de psdk bugcodes)
add_cd_file(TARGET kd_8003_10de DESTINATION reactos/system32 NO_CAB FOR all)
