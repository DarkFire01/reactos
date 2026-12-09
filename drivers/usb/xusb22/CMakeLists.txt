
list(APPEND SOURCE
    audio.c
    charge.c
    driver.c
    g726.c
    hid.c
    pad.c
    protocol.c
    usbio.c
    work.c
    xinput.c
    xusb22.h)

add_library(xusb22 MODULE ${SOURCE} xusb22.rc)
set_module_type(xusb22 kmdfdriver)

target_compile_definitions(xusb22 PRIVATE
    WDF_DEVICE_NO_WDMSEC_H _WIN32_WINNT=0x603 NTDDI_VERSION=0x06030000)

target_link_libraries(xusb22 ntoskrnl_vista cryptlib libcntpr ${PSEH_LIB})
add_importlibs(xusb22 wdfldr ntoskrnl hal)
add_cd_file(TARGET xusb22 DESTINATION reactos/system32/drivers NO_CAB FOR all)
add_driver_inf(xusb22 xusb22.inf)
