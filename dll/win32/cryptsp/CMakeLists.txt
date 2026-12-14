
# CryptoAPI provider entry points; advapi32 implements them, as it did before Windows 7

spec2def(cryptsp.dll cryptsp.spec)

list(APPEND SOURCE
    ${CMAKE_CURRENT_BINARY_DIR}/cryptsp_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/cryptsp.def)

add_library(cryptsp MODULE ${SOURCE} cryptsp.rc)
set_module_type(cryptsp win32dll ENTRYPOINT 0)
add_importlibs(cryptsp advapi32 kernel32 ntdll)
add_cd_file(TARGET cryptsp DESTINATION reactos/system32 FOR all)
