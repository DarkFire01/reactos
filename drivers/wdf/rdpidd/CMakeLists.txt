
remove_definitions(-DDXGKDDI_INTERFACE_VERSION=0x1052)

spec2def(RdpIdd.dll rdpidd.spec)

list(APPEND SOURCE
    adapter.cpp
    driver.cpp
    layout.cpp
    monitor.cpp
    swapchain.cpp
    rdpiddp.h)

add_library(rdpidd MODULE
    ${SOURCE}
    ${CMAKE_CURRENT_BINARY_DIR}/RdpIdd.def)

set_module_type(rdpidd win32dll UNICODE)
set_target_properties(rdpidd PROPERTIES OUTPUT_NAME "RdpIdd")

target_compile_definitions(rdpidd
    PRIVATE _WIN32_WINNT=0xA00 WINVER=0xA00 NTDDI_VERSION=0x0A000008
    PRIVATE IDDCX_VERSION_MAJOR=1 IDDCX_VERSION_MINOR=11)

target_include_directories(rdpidd BEFORE
    PRIVATE
        ${REACTOS_SOURCE_DIR}/sdk/include/wdf/umdf/2.33
        ${REACTOS_SOURCE_DIR}/sdk/include/reactos/wudf
        ${REACTOS_SOURCE_DIR}/sdk/include/iddcx/1.11
        ${REACTOS_SOURCE_DIR}/sdk/include/reactos)

target_link_libraries(rdpidd iddcxstub wdfdriverstubum uuid)
add_importlibs(rdpidd advapi32 ole32 msvcrt kernel32 ntdll)
add_dependencies(rdpidd psdk)
