
remove_definitions(-DDXGKDDI_INTERFACE_VERSION=0x1052)

spec2def(IddCx.dll iddcx.spec)

list(APPEND SOURCE
    adapter.cpp
    device.cpp
    driver.cpp
    monitor.cpp
    sizes.cpp
    iddcxp.h)

add_library(iddcx MODULE
    ${SOURCE}
    ${CMAKE_CURRENT_BINARY_DIR}/IddCx.def)

set_module_type(iddcx win32dll UNICODE)
set_target_properties(iddcx PROPERTIES OUTPUT_NAME "IddCx")

target_compile_definitions(iddcx
    PRIVATE _WIN32_WINNT=0xA00 WINVER=0xA00 NTDDI_VERSION=0x0A000008
    PRIVATE DXGKDDI_INTERFACE_VERSION=DXGKDDI_INTERFACE_VERSION_WDDM2_4)

target_include_directories(iddcx BEFORE
    PRIVATE
        ${REACTOS_SOURCE_DIR}/sdk/include/wdf/umdf/2.33
        ${REACTOS_SOURCE_DIR}/sdk/include/reactos/wudf
        ${REACTOS_SOURCE_DIR}/sdk/include/iddcx/1.11
        ${REACTOS_SOURCE_DIR}/sdk/include/reactos)

target_link_libraries(iddcx wdfdriverstubum uuid)
add_importlibs(iddcx gdi32 advapi32 msvcrt kernel32 ntdll)
add_dependencies(iddcx psdk)
