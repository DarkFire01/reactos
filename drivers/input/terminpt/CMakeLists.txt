
list(APPEND SOURCE
    terminpt.c
    port.c
    control.c)

list(APPEND PCH_SKIP_SOURCE
    guid.c)

add_library(terminpt MODULE
    ${SOURCE}
    ${PCH_SKIP_SOURCE}
    terminpt.rc)

set_module_type(terminpt kernelmodedriver)
add_pch(terminpt terminpt.h "${PCH_SKIP_SOURCE}")
add_importlibs(terminpt ntoskrnl hal wmilib)
add_cd_file(TARGET terminpt DESTINATION reactos/system32/drivers FOR all)
