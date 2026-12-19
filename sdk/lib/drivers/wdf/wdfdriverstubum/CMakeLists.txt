
add_library(wdfdriverstubum STATIC wdfdriverstubum.c)
add_dependencies(wdfdriverstubum psdk)

target_compile_definitions(wdfdriverstubum
    PRIVATE _WIN32_WINNT=0xA00 WINVER=0xA00 NTDDI_VERSION=0x0A000008 WDF_STUB
    PRIVATE __WUDF_MAJOR_VERSION=2 __WUDF_MINOR_VERSION=33)

target_include_directories(wdfdriverstubum BEFORE
    PRIVATE
        ${REACTOS_SOURCE_DIR}/sdk/include/wdf/umdf/2.33
        ${REACTOS_SOURCE_DIR}/sdk/include/reactos/wudf)
