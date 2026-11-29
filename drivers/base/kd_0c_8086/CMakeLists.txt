
spec2def(kd_0c_8086.dll kd_0c_8086.spec ADD_IMPORTLIB)
add_definitions(-DKD5143_PCH)
include_directories(${CMAKE_CURRENT_SOURCE_DIR}/../kd_8003_5143)

list(APPEND SOURCE
    kdext.c
    uart.c
    ../kd_8003_5143/dwc3.c
    ../kd_8003_5143/usbfn.c
    kd0c8086.h)

add_library(kd_0c_8086 MODULE
    ${SOURCE}
    kd_0c_8086.rc
    ${CMAKE_CURRENT_BINARY_DIR}/kd_0c_8086.def)

set_module_type(kd_0c_8086 kerneldll ENTRYPOINT 0)
set_subsystem(kd_0c_8086 native)
add_importlibs(kd_0c_8086 ntoskrnl hal)
add_dependencies(kd_0c_8086 psdk bugcodes)
add_cd_file(TARGET kd_0c_8086 DESTINATION reactos/system32 NO_CAB FOR all)
