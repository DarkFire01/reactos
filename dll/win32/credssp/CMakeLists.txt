
spec2def(credssp.dll credssp.spec)

list(APPEND SOURCE
    credssp.c
    ${CMAKE_CURRENT_BINARY_DIR}/credssp.def)

add_library(credssp MODULE ${SOURCE} credssp.rc)
set_module_type(credssp win32dll UNICODE)
target_link_libraries(credssp wine)
add_importlibs(credssp secur32 crypt32 msvcrt kernel32 ntdll)
add_dependencies(credssp psdk)
add_cd_file(TARGET credssp DESTINATION reactos/system32 FOR all)
