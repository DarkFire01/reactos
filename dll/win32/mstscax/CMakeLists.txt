spec2def(mstscax.dll mstscax.spec)
add_idl_headers(mstsax_headers mstsax.idl)
generate_idl_iids(mstsax.idl)
add_typelib(control.idl)
add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/control.tlb APPEND
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/mstsax.idl)
set_source_files_properties(control.rc PROPERTIES OBJECT_DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/control.tlb)
add_library(mstscax MODULE control.cpp server.cpp wire.cpp transport.cpp avc.cpp license.cpp control.rc
    ${CMAKE_CURRENT_BINARY_DIR}/mstsax_i.c
    ${CMAKE_CURRENT_BINARY_DIR}/mstscax.def)
add_dependencies(mstscax mstsax_headers)
set_module_type(mstscax win32dll UNICODE)
target_link_libraries(mstscax mfuuid uuid cpprt)
add_importlibs(mstscax mfplat bcrypt ws2_32 credui secur32 crypt32 cryptui ole32 oleaut32 advapi32 user32 gdi32 msvcrt kernel32 ntdll)
add_cd_file(TARGET mstscax DESTINATION reactos/system32 FOR all)
