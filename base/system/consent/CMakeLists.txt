
remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0x0A00 -DWINVER=0x0A00)

add_executable(consent consent.c consent.rc)
set_module_type(consent win32gui UNICODE)
add_importlibs(consent user32 gdi32 advapi32 shell32 msvcrt kernel32 ntdll)
add_cd_file(TARGET consent DESTINATION reactos/system32 FOR all)
