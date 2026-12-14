
remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0x601 -DWINVER=0x601)

spec2def(mi.dll mi.spec ADD_IMPORTLIB)

list(APPEND SOURCE
    class.c
    decl.c
    error.c
    instance.c
    main.c
    operation.c
    options.c
    serial.c
    session.c
    value.c
    wmi.c
    precomp.h)

list(APPEND PCH_SKIP_SOURCE
    guid.c)

add_library(mi MODULE
    ${SOURCE}
    ${PCH_SKIP_SOURCE}
    mi.rc
    ${CMAKE_CURRENT_BINARY_DIR}/mi.def)

set_module_type(mi win32dll UNICODE)
target_link_libraries(mi wine uuid)
add_importlibs(mi ole32 oleaut32 advapi32 msvcrt kernel32 ntdll)
add_dependencies(mi psdk)
add_pch(mi precomp.h "${PCH_SKIP_SOURCE}")
add_cd_file(TARGET mi DESTINATION reactos/system32 FOR all)
