
list(APPEND SOURCE
    driver.c
    message.c
    usbio.c
    dc1ctrl.h)

add_library(dc1-controller MODULE ${SOURCE} dc1-controller.rc)
set_module_type(dc1-controller kmdfdriver)

target_compile_definitions(dc1-controller PRIVATE
    WDF_DEVICE_NO_WDMSEC_H _WIN32_WINNT=0x603 NTDDI_VERSION=0x06030000)

target_link_libraries(dc1-controller ntoskrnl_vista libcntpr ${PSEH_LIB})
add_importlibs(dc1-controller usbd wdfldr ntoskrnl hal)
add_cd_file(TARGET dc1-controller DESTINATION reactos/system32/drivers NO_CAB FOR all)
add_driver_inf(dc1-controller dc1-controller.inf)
