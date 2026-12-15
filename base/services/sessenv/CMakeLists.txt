
remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0x0A00 -DWINVER=0x0A00)

spec2def(sessenv.dll sessenv.spec ADD_IMPORTLIB)

list(APPEND SOURCE
    certmgr.c
    sessenv.c
    sessenv.h)

add_library(sessenv MODULE
    ${SOURCE}
    sessenv.rc
    ${CMAKE_CURRENT_BINARY_DIR}/sessenv.def)

set_module_type(sessenv win32dll UNICODE)
add_importlibs(sessenv crypt32 advapi32 msvcrt kernel32 ntdll)
add_cd_file(TARGET sessenv DESTINATION reactos/system32 FOR all)
