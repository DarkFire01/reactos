
spec2def(ncrypt.dll ncrypt.spec ADD_IMPORTLIB)

list(APPEND SOURCE
    loader.c
    main.c
    protect.c
    router.c
    sslif.c
    translate.c
    ncryptp.h)

add_library(ncrypt_new MODULE
    ${SOURCE}
    version.rc
    ${CMAKE_CURRENT_BINARY_DIR}/ncrypt_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/ncrypt.def)

set_module_type(ncrypt_new win32dll)
set_target_properties(ncrypt_new PROPERTIES OUTPUT_NAME "ncrypt" PDB_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(ncrypt_new wine)
add_importlibs(ncrypt_new bcrypt advapi32 msvcrt kernel32 ntdll)
add_cd_file(TARGET ncrypt_new DESTINATION reactos/system32 FOR all)
