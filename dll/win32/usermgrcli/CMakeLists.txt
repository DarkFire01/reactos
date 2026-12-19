
remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0xA00 -DWINVER=0xA00)

spec2def(usermgrcli.dll usermgrcli.spec ADD_IMPORTLIB)

list(APPEND SOURCE
    usermgrcli.c
    users.c
    usermgrcli.h)

add_library(usermgrcli MODULE
    ${SOURCE}
    usermgrcli.rc
    ${CMAKE_CURRENT_BINARY_DIR}/usermgrcli_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/usermgrcli.def)

set_module_type(usermgrcli win32dll UNICODE)
add_importlibs(usermgrcli advapi32 user32 msvcrt kernelbase kernel32 ntdll)
add_cd_file(TARGET usermgrcli DESTINATION reactos/system32 FOR all)
