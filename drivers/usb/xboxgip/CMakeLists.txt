
list(APPEND SOURCE
    driver.c
    hid.c
    metadata.c
    protocol.c
    xboxgip.h)

add_library(xboxgip MODULE ${SOURCE} xboxgip.rc)
set_module_type(xboxgip kmdfdriver)

target_compile_definitions(xboxgip PRIVATE
    WDF_DEVICE_NO_WDMSEC_H _WIN32_WINNT=0x603 NTDDI_VERSION=0x06030000)

target_link_libraries(xboxgip ntoskrnl_vista libcntpr ${PSEH_LIB})
add_importlibs(xboxgip wdfldr ntoskrnl hal)
add_cd_file(TARGET xboxgip DESTINATION reactos/system32/drivers NO_CAB FOR all)
