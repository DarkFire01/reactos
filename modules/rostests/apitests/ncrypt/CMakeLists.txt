
list(APPEND SOURCE
    NCryptKeyStorage.c
    testlist.c)

add_executable(ncrypt_apitest ${SOURCE})
target_link_libraries(ncrypt_apitest wine ${PSEH_LIB})
set_module_type(ncrypt_apitest win32cui)
add_importlibs(ncrypt_apitest ncrypt msvcrt kernel32 ntdll)
add_rostests_file(TARGET ncrypt_apitest)
