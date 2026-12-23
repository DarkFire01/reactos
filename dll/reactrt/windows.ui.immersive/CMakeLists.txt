remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0xA00 -DWINVER=0xA00)

include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
    ${CMAKE_CURRENT_BINARY_DIR}/../include)

spec2def(windows.ui.immersive.dll windows.ui.immersive.spec)

list(APPEND SOURCE
    command.cpp
    main.cpp
    messagedialog.cpp
    popupmenu.cpp)

add_library(windows.ui.immersive MODULE
    ${SOURCE}
    windows.ui.immersive.rc
    ${CMAKE_CURRENT_BINARY_DIR}/windows.ui.immersive_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/windows.ui.immersive.def)

set_module_type(windows.ui.immersive win32dll UNICODE)
reactrtcpp_target(windows.ui.immersive)
target_link_libraries(windows.ui.immersive uuid appdark)
add_importlibs(windows.ui.immersive combase user32 gdi32 msvcrt kernel32 ntdll)
add_dependencies(windows.ui.immersive psdk reactrt_idl)
add_cd_file(TARGET windows.ui.immersive DESTINATION reactos/system32 FOR all)
add_registry_inf(windows.ui.immersive_reg.inf)
