remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0xA00 -DWINVER=0xA00)

include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
    ${CMAKE_CURRENT_BINARY_DIR}/../include)

spec2def(twinui.pcshell.dll twinui.pcshell.spec)

list(APPEND SOURCE
    builder.cpp
    launcher.cpp
    main.cpp
    multitaskingview.cpp
    search.cpp
    startmenu.cpp
    switcherhosts.cpp
    switcherview.cpp
    switchwindows.cpp)

add_library(twinui.pcshell MODULE
    ${SOURCE}
    twinui.pcshell.rc
    ${CMAKE_CURRENT_BINARY_DIR}/twinui.pcshell_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/twinui.pcshell.def)

set_module_type(twinui.pcshell win32dll UNICODE)
reactrtcpp_target(twinui.pcshell)
target_link_libraries(twinui.pcshell uuid)
add_importlibs(twinui.pcshell dwmapi shlwapi user32 gdi32 ole32 combase advapi32 msvcrt kernel32 ntdll)
add_dependencies(twinui.pcshell psdk reactrt_idl)
add_cd_file(TARGET twinui.pcshell DESTINATION reactos/system32 FOR all)
add_registry_inf(twinui.pcshell_reg.inf)
