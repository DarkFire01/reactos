
list(APPEND SOURCE
    fdo.c
    loops.c
    pdo.c
    vhf.h
    vhfwire.h)

add_library(vhf MODULE ${SOURCE} vhf.rc)
set_module_type(vhf kmdfdriver)

target_compile_definitions(vhf PRIVATE
    WDF_DEVICE_NO_WDMSEC_H _WIN32_WINNT=0x603 NTDDI_VERSION=0x06030000)

target_link_libraries(vhf ntoskrnl_vista libcntpr ${PSEH_LIB})
add_importlibs(vhf hidparse wdfldr ntoskrnl hal)
add_cd_file(TARGET vhf DESTINATION reactos/system32/drivers NO_CAB FOR all)
add_driver_inf(vhf vhf.inf)
add_registry_inf(vhf_reg.inf)

add_subdirectory(vhfkm)
