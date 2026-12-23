remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0xA00 -DWINVER=0xA00)

spec2def(kernel.appcore.dll kernel.appcore.spec ADD_IMPORTLIB)

list(APPEND SOURCE
    advertisingid.cpp
    appx.cpp
    capability.cpp
    context.cpp
    dependency.cpp
    extension.cpp
    identity.cpp
    main.cpp
    packageinfo.cpp
    policy.cpp
    procthread.cpp
    psm.cpp
    statecontainer.cpp
    statefolder.cpp
    status.cpp
    store.cpp
    token.cpp)

add_library(kernel.appcore MODULE
    ${SOURCE}
    kernel.appcore.rc
    ${CMAKE_CURRENT_BINARY_DIR}/kernel.appcore_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/kernel.appcore.def)

set_module_type(kernel.appcore win32dll UNICODE)
add_importlibs(kernel.appcore advapi32 msvcrt kernel32 ntdll)
add_dependencies(kernel.appcore psdk)
add_cd_file(TARGET kernel.appcore DESTINATION reactos/system32 FOR all)
