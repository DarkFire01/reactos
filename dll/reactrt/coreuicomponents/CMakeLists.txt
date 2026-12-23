remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0xA00 -DWINVER=0xA00)

include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
    ${CMAKE_CURRENT_BINARY_DIR}/../include)

spec2def(coreuicomponents.dll coreuicomponents.spec)

list(APPEND SOURCE
    exports.cpp
    hardwarebuttons.cpp
    main.cpp
    navigationclient.cpp
    navigationserver.cpp
    splashscreen.cpp
    statusbar.cpp
    systemnavigation.cpp)

add_library(coreuicomponents MODULE
    ${SOURCE}
    coreuicomponents.rc
    ${CMAKE_CURRENT_BINARY_DIR}/coreuicomponents_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/coreuicomponents.def)

set_module_type(coreuicomponents win32dll UNICODE)
reactrtcpp_target(coreuicomponents)
target_link_libraries(coreuicomponents uuid)
add_importlibs(coreuicomponents coremessaging combase advapi32 user32 msvcrt kernel32 ntdll)
add_dependencies(coreuicomponents psdk reactrt_idl)
add_cd_file(TARGET coreuicomponents DESTINATION reactos/system32 FOR all)
add_registry_inf(coreuicomponents_reg.inf)
