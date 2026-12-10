
spec2def(wudfplatform.dll wudfplatform.spec ADD_IMPORTLIB)

list(APPEND SOURCE
    debug.cpp
    dllmain.cpp
    module.cpp
    platform.cpp
    primitives.cpp
    security.cpp
    stacktracker.cpp
    tracesession.cpp
    lpc/lpccore.cpp
    lpc/lpcinterface.cpp
    lpc/lpcmessage.cpp
    lpc/lpcobject.cpp
    lpc/lpcport.cpp
    lpc/lpctimer.cpp
    platformp.h)

add_library(wudfplatform MODULE
    ${SOURCE}
    guid.cpp
    wudfplatform.rc
    ${CMAKE_CURRENT_BINARY_DIR}/wudfplatform.def)

set_module_type(wudfplatform win32dll UNICODE)

target_compile_definitions(wudfplatform
    PRIVATE _WIN32_WINNT=0xA00 WINVER=0xA00 NTDDI_VERSION=0x0A000008)

target_include_directories(wudfplatform BEFORE
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/lpc
        ${REACTOS_SOURCE_DIR}/sdk/include/reactos/wudf)

target_link_libraries(wudfplatform uuid cpprt)
add_importlibs(wudfplatform advapi32 rpcrt4 version setupapi msvcrt kernel32 ntdll)
add_pch(wudfplatform platformp.h guid.cpp)
add_cd_file(TARGET wudfplatform DESTINATION reactos/system32 FOR all)
