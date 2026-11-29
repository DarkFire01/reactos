
spec2def(wpprecorderum.dll wpprecorderum.spec ADD_IMPORTLIB)

list(APPEND SOURCE
    wpprecorderum.c
    ${CMAKE_CURRENT_BINARY_DIR}/wpprecorderum.def)

add_library(wpprecorderum MODULE ${SOURCE} wpprecorderum.rc)
set_module_type(wpprecorderum win32dll ENTRYPOINT 0)
add_importlibs(wpprecorderum advapi32 kernel32 ntdll)
add_cd_file(TARGET wpprecorderum DESTINATION reactos/system32 FOR all)
