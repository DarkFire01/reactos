
list(APPEND SOURCE
    ctrl.cpp
    device.cpp
    directory.cpp
    driver.cpp
    fdo.cpp
    io.cpp
    lpc.cpp
    pnp.cpp
    process.cpp
    property.cpp
    registry.cpp
    stack.cpp
    wudfrd.h)

add_library(wudfrd MODULE ${SOURCE} wudfrd.rc)
set_module_type(wudfrd kmdfdriver)
set_target_properties(wudfrd PROPERTIES LINKER_LANGUAGE CXX)

target_compile_definitions(wudfrd PRIVATE
    WDF_DEVICE_NO_WDMSEC_H _WIN32_WINNT=0x603 NTDDI_VERSION=0x06030000)

target_include_directories(wudfrd PRIVATE ${REACTOS_SOURCE_DIR}/sdk/include/reactos/wudf)

target_link_libraries(wudfrd ntoskrnl_vista libcntpr ${PSEH_LIB})
add_importlibs(wudfrd wdfldr ntoskrnl hal)
add_cd_file(TARGET wudfrd DESTINATION reactos/system32/drivers FOR all)
add_registry_inf(wudfrd_reg.inf)
