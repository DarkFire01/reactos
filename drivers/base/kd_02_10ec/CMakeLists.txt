
spec2def(kd_02_10ec.dll kd_02_10ec.spec ADD_IMPORTLIB)
add_definitions(-D_KDNET_EXTENSION_MACROS_)

list(APPEND SOURCE
    kdext.c
    rtlchip.c
    rtlio.c
    rtlnic.c
    rtlphy.c
    rtltab.c
    kdrtl.h)

add_library(kd_02_10ec MODULE
    ${SOURCE}
    kd_02_10ec.rc
    ${CMAKE_CURRENT_BINARY_DIR}/kd_02_10ec.def)

set_module_type(kd_02_10ec kerneldll ENTRYPOINT 0)
set_subsystem(kd_02_10ec native)
add_importlibs(kd_02_10ec ntoskrnl hal)
add_dependencies(kd_02_10ec psdk bugcodes)
add_cd_file(TARGET kd_02_10ec DESTINATION reactos/system32 NO_CAB FOR all)
