remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0xA00 -DWINVER=0xA00)

include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
    ${CMAKE_CURRENT_BINARY_DIR}/../include)

spec2def(twinui.dll twinui.spec)

list(APPEND SOURCE
    dispatcher.cpp
    experiences.cpp
    hotkeys.cpp
    internalexperiences.cpp
    main.cpp
    monitors.cpp
    shellhook.cpp
    windowmessages.cpp)

add_library(twinui MODULE
    ${SOURCE}
    twinui.rc
    ${CMAKE_CURRENT_BINARY_DIR}/twinui_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/twinui.def)

set_module_type(twinui win32dll UNICODE)
reactrtcpp_target(twinui)
target_link_libraries(twinui uuid)
add_importlibs(twinui dwmapi shcore shlwapi shell32 advapi32 user32 ole32 combase msvcrt kernel32 ntdll)
add_dependencies(twinui psdk reactrt_idl)
add_cd_file(TARGET twinui DESTINATION reactos/system32 FOR all)
add_registry_inf(twinui_reg.inf)
