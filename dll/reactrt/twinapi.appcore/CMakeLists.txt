remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0xA00 -DWINVER=0xA00)

include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
    ${CMAKE_CURRENT_BINARY_DIR}/../include)

spec2def(twinapi.appcore.dll twinapi.appcore.spec)

list(APPEND SOURCE
    activation.cpp
    advertising.cpp
    analyticsinfo.cpp
    application.cpp
    appstate.cpp
    appview.cpp
    easclientinfo.cpp
    launchargs.cpp
    lifecycle.cpp
    main.cpp
    material.cpp
    radialmenu.cpp
    util.cpp
    view.cpp
    viewsettings.cpp
    windowservice.cpp)

add_library(twinapi.appcore MODULE
    ${SOURCE}
    twinapi.appcore.rc
    ${CMAKE_CURRENT_BINARY_DIR}/twinapi.appcore_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/twinapi.appcore.def)

set_module_type(twinapi.appcore win32dll UNICODE)
reactrtcpp_target(twinapi.appcore)
target_link_libraries(twinapi.appcore uuid)
add_importlibs(twinapi.appcore combase ole32 oleaut32 shell32 shlwapi comctl32 user32 gdi32 advapi32 bcrypt msvcrt kernel32 ntdll)
add_dependencies(twinapi.appcore psdk reactrt_idl)
add_cd_file(TARGET twinapi.appcore DESTINATION reactos/system32 FOR all)
add_registry_inf(twinapi.appcore_reg.inf)
