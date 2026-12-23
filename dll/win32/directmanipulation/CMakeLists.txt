spec2def(directmanipulation.dll directmanipulation.spec)
add_idl_headers(directmanipulation_headers directmanipulation.idl)
generate_idl_iids(directmanipulation.idl)

add_library(directmanipulation MODULE
    manager.cpp
    version.rc
    ${CMAKE_CURRENT_BINARY_DIR}/directmanipulation_i.c
    ${CMAKE_CURRENT_BINARY_DIR}/directmanipulation.def)
add_dependencies(directmanipulation directmanipulation_headers)
add_idl_reg_scripts(directmanipulation registry directmanipulation.idl)
set_module_type(directmanipulation win32dll UNICODE)
target_link_libraries(directmanipulation uuid cpprt wine_dll_register wine)
add_importlibs(directmanipulation user32 advapi32 ole32 msvcrt kernel32 ntdll)
add_cd_file(TARGET directmanipulation DESTINATION reactos/system32 FOR all)
