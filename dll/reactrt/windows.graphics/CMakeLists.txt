remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0xA00 -DWINVER=0xA00)

include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
    ${CMAKE_CURRENT_BINARY_DIR}/../include
    ${CMAKE_CURRENT_BINARY_DIR})

# Windows.Graphics.Display has no shared header, so the module builds its own
set(IDL_FLAGS ${IDL_FLAGS} --winrt)
add_idl_headers(windows_graphics_display_idl windows.graphics.display.idl)
add_dependencies(windows_graphics_display_idl reactrt_idl)

spec2def(windows.graphics.dll windows.graphics.spec)

list(APPEND SOURCE
    main.cpp
    advancedcolor.cpp
    colorprofile.cpp
    displayinformation.cpp
    displayproperties.cpp
    displayservices.cpp
    monitor.cpp
    watcher.cpp)

add_library(windows.graphics MODULE
    ${SOURCE}
    windows.graphics.rc
    ${CMAKE_CURRENT_BINARY_DIR}/windows.graphics_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/windows.graphics.def)

set_module_type(windows.graphics win32dll UNICODE)
reactrtcpp_target(windows.graphics)
target_link_libraries(windows.graphics uuid)
add_importlibs(windows.graphics combase user32 shcore advapi32 msvcrt kernel32 ntdll)
add_delay_importlibs(windows.graphics dxgi)
add_dependencies(windows.graphics psdk reactrt_idl windows_graphics_display_idl)
add_cd_file(TARGET windows.graphics DESTINATION reactos/system32 FOR all)
add_registry_inf(windows.graphics_reg.inf)
