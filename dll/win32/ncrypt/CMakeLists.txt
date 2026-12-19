
# dll/win32/ncrypt_new provides ncrypt.dll and its import library when present
if(EXISTS ${REACTOS_SOURCE_DIR}/dll/win32/ncrypt_new/CMakeLists.txt)
    spec2def(ncrypt.dll ncrypt.spec NO_PRIVATE_WARNINGS)
else()
    spec2def(ncrypt.dll ncrypt.spec ADD_IMPORTLIB NO_PRIVATE_WARNINGS)
endif()

add_library(ncrypt MODULE
   main.c
    ${CMAKE_CURRENT_BINARY_DIR}/ncrypt.def
    ${CMAKE_CURRENT_BINARY_DIR}/ncrypt_stubs.c)

set_module_type(ncrypt win32dll)
target_link_libraries(ncrypt wine symcrypt oldnames)
add_importlibs(ncrypt bcrypt msvcrt advapi32 kernelbase ntdll)
if(NOT EXISTS ${REACTOS_SOURCE_DIR}/dll/win32/ncrypt_new/CMakeLists.txt)
    add_cd_file(TARGET ncrypt DESTINATION reactos/system32 FOR all)
endif()
set_wine_module(ncrypt)
