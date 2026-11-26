spec2def(webauthn.dll webauthn.spec ADD_IMPORTLIB)

list(APPEND SOURCE
    webauthn.c
    ${CMAKE_CURRENT_BINARY_DIR}/webauthn_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/webauthn.def)

add_library(webauthn MODULE ${SOURCE} webauthn.rc)
set_module_type(webauthn win32dll ENTRYPOINT 0)
add_importlibs(webauthn rpcrt4 kernel32 ntdll)
add_cd_file(TARGET webauthn DESTINATION reactos/system32 FOR all)
