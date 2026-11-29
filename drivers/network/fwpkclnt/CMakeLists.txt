
# The filter engine client is an NT 6 driver
remove_definitions(-D_WIN32_WINNT=0x502 -DNTDDI_VERSION=0x05020400)
add_definitions(-D_WIN32_WINNT=0x600 -DNTDDI_VERSION=0x06000000)

spec2def(fwpkclnt.sys fwpkclnt.spec ADD_IMPORTLIB)

list(APPEND SOURCE
    fwpm.c
    fwps.c
    ipsec.c
    fwpkp.h)

add_library(fwpkclnt MODULE ${SOURCE} fwpkclnt.rc ${CMAKE_CURRENT_BINARY_DIR}/fwpkclnt.def)
set_module_type(fwpkclnt kernelmodedriver)
target_compile_definitions(fwpkclnt PRIVATE NDIS620=1)
add_importlibs(fwpkclnt ndis ntoskrnl hal)
add_cd_file(TARGET fwpkclnt DESTINATION reactos/system32/drivers NO_CAB FOR all)
