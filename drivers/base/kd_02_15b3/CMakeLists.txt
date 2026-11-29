
spec2def(kd_02_15b3.dll kd_02_15b3.spec ADD_IMPORTLIB)
add_definitions(-D_KDNET_EXTENSION_MACROS_)

list(APPEND SOURCE
    kdext.c
    mlx4.c
    mlx4cmd.c
    mlx5.c
    mlx5gw.c
    kdmlx.h)

add_library(kd_02_15b3 MODULE
    ${SOURCE}
    kd_02_15b3.rc
    ${CMAKE_CURRENT_BINARY_DIR}/kd_02_15b3.def)

set_module_type(kd_02_15b3 kerneldll ENTRYPOINT 0)
set_subsystem(kd_02_15b3 native)
add_importlibs(kd_02_15b3 ntoskrnl hal)
add_dependencies(kd_02_15b3 psdk bugcodes)
add_cd_file(TARGET kd_02_15b3 DESTINATION reactos/system32 NO_CAB FOR all)
