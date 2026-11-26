
remove_definitions(-D_WIN32_WINNT=0x502)

set(NETADAPTERCXSTUB_DIR ${CMAKE_CURRENT_SOURCE_DIR} CACHE INTERNAL "")

# The class is bound at the version the client targets, so each client links a stub built for it.
# Call this from a directory that has dropped the global _WIN32_WINNT=0x502 as well.
function(add_netadaptercx_stub _target _minor)
    add_library(${_target} STATIC ${NETADAPTERCXSTUB_DIR}/netadaptercxstub.c)
    add_dependencies(${_target} xdk)

    target_compile_definitions(${_target}
        PRIVATE NET_VERSION_MAJOR=2 NET_VERSION_MINOR=${_minor}
        NDIS_MINIPORT_DRIVER=1 NDIS689_MINIPORT=1
        WDF_DEVICE_NO_WDMSEC_H _WIN32_WINNT=0x0A00 NTDDI_VERSION=0x0A000010)

    target_include_directories(${_target}
        PRIVATE ${REACTOS_SOURCE_DIR}/sdk/include/ddk/netcx/kmdf/adapter/2.4
        ${REACTOS_SOURCE_DIR}/sdk/include/ddk/netcx/shared/1.0
        ${REACTOS_SOURCE_DIR}/sdk/include/wdf/kmdf/1.33
        ${REACTOS_SOURCE_DIR}/sdk/lib/drivers/wdf/kmdf/inc/private)
endfunction()

add_netadaptercx_stub(netadaptercxstub 4)
