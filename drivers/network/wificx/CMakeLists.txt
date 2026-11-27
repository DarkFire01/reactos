
remove_definitions(-D_WIN32_WINNT=0x502)

set(WDIWIFI_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../wdiwifi)

list(APPEND SOURCE
    adapter.c
    api.c
    attrib.c
    device.c
    driver.c
    netcxbind.c
    power.c
    request.c
    wificxp.h)

# The WDI upper edge wdiwifi runs, built again here behind the WIFIREQUEST transport
list(APPEND UE_SOURCE
    ${WDIWIFI_DIR}/command.c
    ${WDIWIFI_DIR}/config.c
    ${WDIWIFI_DIR}/control.c
    ${WDIWIFI_DIR}/power.c
    ${WDIWIFI_DIR}/scan.c
    ${WDIWIFI_DIR}/tlv.c)

# Built apart from the module, which carries the KMDF entry's own version defines
add_library(wificx_lib STATIC ${SOURCE} ${UE_SOURCE})
add_dependencies(wificx_lib bugcodes xdk)

target_compile_definitions(wificx_lib PRIVATE
    NDIS_MINIPORT_DRIVER=1
    NDIS689_MINIPORT=1
    NET_VERSION_MAJOR=2
    NET_VERSION_MINOR=4
    WIFI_VERSION_MAJOR=1
    WIFI_VERSION_MINOR=2
    WDF_DEVICE_NO_WDMSEC_H
    _WIN32_WINNT=0x0A00
    NTDDI_VERSION=0x0A000010)

target_include_directories(wificx_lib PRIVATE
    ${WDIWIFI_DIR}
    ${REACTOS_SOURCE_DIR}/sdk/include/ddk/wificx/1.2
    ${REACTOS_SOURCE_DIR}/sdk/include/ddk/netcx/kmdf/adapter/2.4
    ${REACTOS_SOURCE_DIR}/sdk/include/ddk/netcx/shared/1.0
    ${REACTOS_SOURCE_DIR}/sdk/include/wdf/kmdf/1.33
    ${REACTOS_SOURCE_DIR}/sdk/lib/drivers/wdf
    ${REACTOS_SOURCE_DIR}/sdk/lib/drivers/wdf/shared/inc/private/common
    ${REACTOS_SOURCE_DIR}/sdk/lib/drivers/wdf/kmdf/inc/private)

add_library(wificx MODULE wificx.rc)
set_module_type(wificx kmdfdriver)
target_link_libraries(wificx wificx_lib ntoskrnl_vista libcntpr ${PSEH_LIB})
add_importlibs(wificx ndis wdfldr ntoskrnl hal)
if(ARCH STREQUAL "i386")
    target_link_libraries(wificx memcmp)
endif()
add_cd_file(TARGET wificx DESTINATION reactos/system32/drivers NO_CAB FOR all)
add_registry_inf(wificx_reg.inf)
