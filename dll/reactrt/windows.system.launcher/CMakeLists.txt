remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0xA00 -DWINVER=0xA00)

include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
    ${CMAKE_CURRENT_BINARY_DIR}/../include)

spec2def(windows.system.launcher.dll windows.system.launcher.spec)

list(APPEND SOURCE
    launcher.cpp
    main.cpp
    options.cpp
    shell.cpp)

add_library(windows.system.launcher MODULE
    ${SOURCE}
    windows.system.launcher.rc
    ${CMAKE_CURRENT_BINARY_DIR}/windows.system.launcher_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/windows.system.launcher.def)

set_module_type(windows.system.launcher win32dll UNICODE)
reactrtcpp_target(windows.system.launcher)
target_link_libraries(windows.system.launcher uuid)
add_importlibs(windows.system.launcher combase ole32 shell32 shlwapi user32 advapi32 msvcrt kernel32 ntdll)
add_dependencies(windows.system.launcher psdk reactrt_idl)
add_cd_file(TARGET windows.system.launcher DESTINATION reactos/system32 FOR all)
add_registry_inf(windows.system.launcher_reg.inf)
