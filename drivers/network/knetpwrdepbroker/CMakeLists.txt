
spec2def(knetpwrdepbroker.sys knetpwrdepbroker.spec ADD_IMPORTLIB)

list(APPEND SOURCE
    knetpwrdepbroker.c
    ${CMAKE_CURRENT_BINARY_DIR}/knetpwrdepbroker.def)

add_library(knetpwrdepbroker MODULE ${SOURCE} knetpwrdepbroker.rc)
set_module_type(knetpwrdepbroker kernelmodedriver)
add_importlibs(knetpwrdepbroker ntoskrnl)
add_cd_file(TARGET knetpwrdepbroker DESTINATION reactos/system32/drivers NO_CAB FOR all)
