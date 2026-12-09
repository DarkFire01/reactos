
list(APPEND SOURCE
    driver.c
    hid.c
    xinput.c
    xinputhid.h)

add_library(xinputhid MODULE ${SOURCE} xinputhid.rc)
set_module_type(xinputhid kmdfdriver)

target_compile_definitions(xinputhid PRIVATE
    WDF_DEVICE_NO_WDMSEC_H _WIN32_WINNT=0x603 NTDDI_VERSION=0x06030000)

target_link_libraries(xinputhid ntoskrnl_vista libcntpr ${PSEH_LIB})
add_importlibs(xinputhid hidparse wdfldr ntoskrnl hal)
add_cd_file(TARGET xinputhid DESTINATION reactos/system32/drivers NO_CAB FOR all)
add_driver_inf(xinputhid xinputhid.inf)
