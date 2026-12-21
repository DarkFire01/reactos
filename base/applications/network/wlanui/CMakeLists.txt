
remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0x601 -DWINVER=0x601)

list(APPEND SOURCE
    flyout.c
    wifi.c
    wlanui.c
    resource.h)

add_executable(wlanui ${SOURCE} wlanui.rc)
set_module_type(wlanui win32gui UNICODE)
add_importlibs(wlanui wlanapi shell32 dwmapi user32 gdi32 comctl32 advapi32 msvcrt kernel32)
add_cd_file(TARGET wlanui DESTINATION reactos/system32 FOR all)
