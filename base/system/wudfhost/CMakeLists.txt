list(APPEND SOURCE
    cmdline.cpp
    devstack.cpp
    globals.cpp
    hoststack.cpp
    io.cpp
    irp.cpp
    loader.cpp
    lpcserver.cpp
    main.cpp
    pnp.cpp
    settings.cpp
    waiter.cpp
    hostirp.h
    hostp.h)

add_executable(wudfhost ${SOURCE} guid.cpp wudfhost.rc)
set_module_type(wudfhost win32gui UNICODE ENTRYPOINT wmainCRTStartup)

target_compile_definitions(wudfhost
    PRIVATE _WIN32_WINNT=0xA00 WINVER=0xA00 NTDDI_VERSION=0x0A000008)

target_include_directories(wudfhost BEFORE
    PRIVATE
        ${REACTOS_SOURCE_DIR}/sdk/include/wdf/umdf/2.33
        ${REACTOS_SOURCE_DIR}/sdk/include/reactos/wudf)

target_link_libraries(wudfhost uuid cpprt)
add_importlibs(wudfhost wudfplatform setupapi ole32 rpcrt4 advapi32 msvcrt kernel32 ntdll)
add_pch(wudfhost hostp.h guid.cpp)
add_cd_file(TARGET wudfhost DESTINATION reactos/system32 FOR all)
