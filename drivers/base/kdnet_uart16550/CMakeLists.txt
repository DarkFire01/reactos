
spec2def(kdnet_uart16550.dll kdnet_uart16550.spec ADD_IMPORTLIB)
add_definitions(-D_KDNET_EXTENSION_MACROS_)

list(APPEND SOURCE
    uart16550.c)

add_library(kdnet_uart16550 MODULE
    ${SOURCE}
    kdnet_uart16550.rc
    ${CMAKE_CURRENT_BINARY_DIR}/kdnet_uart16550.def)

set_module_type(kdnet_uart16550 kerneldll ENTRYPOINT 0)
set_subsystem(kdnet_uart16550 native)
add_importlibs(kdnet_uart16550 ntoskrnl hal)
add_dependencies(kdnet_uart16550 psdk bugcodes)
add_cd_file(TARGET kdnet_uart16550 DESTINATION reactos/system32 NO_CAB FOR all)
