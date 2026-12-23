remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0xA00 -DWINVER=0xA00)

include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
    ${CMAKE_CURRENT_BINARY_DIR}/../include)

spec2def(windows.gaming.input.dll windows.gaming.input.spec)

list(APPEND SOURCE
    controllers.cpp
    custom.cpp
    devices.cpp
    effects.cpp
    hid.cpp
    main.cpp
    statics.cpp
    views.cpp
    xinput.cpp)

add_library(windows.gaming.input MODULE
    ${SOURCE}
    windows.gaming.input.rc
    ${CMAKE_CURRENT_BINARY_DIR}/windows.gaming.input_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/windows.gaming.input.def)

set_module_type(windows.gaming.input win32dll UNICODE)
reactrtcpp_target(windows.gaming.input)
target_link_libraries(windows.gaming.input uuid)
add_importlibs(windows.gaming.input combase user32 advapi32 setupapi hid msvcrt kernel32 ntdll)
add_dependencies(windows.gaming.input psdk reactrt_idl)
add_cd_file(TARGET windows.gaming.input DESTINATION reactos/system32 FOR all)
add_registry_inf(windows.gaming.input_reg.inf)
