
add_library(iddcxstub STATIC iddcxstub.cpp)
add_dependencies(iddcxstub psdk)

target_compile_definitions(iddcxstub
    PRIVATE _WIN32_WINNT=0xA00 WINVER=0xA00 NTDDI_VERSION=0x0A000008
    PRIVATE IDDCX_VERSION_MAJOR=1 IDDCX_VERSION_MINOR=11)

target_include_directories(iddcxstub BEFORE
    PRIVATE
        ${REACTOS_SOURCE_DIR}/sdk/include/wdf/umdf/2.33
        ${REACTOS_SOURCE_DIR}/sdk/include/reactos/wudf
        ${REACTOS_SOURCE_DIR}/sdk/include/iddcx/1.11)
