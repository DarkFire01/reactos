remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0xA00 -DWINVER=0xA00)

include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
    ${CMAKE_CURRENT_BINARY_DIR}/../include)

spec2def(mrmcorer.dll mrmcorer.spec)

list(APPEND SOURCE
    context.cpp
    loader.cpp
    main.cpp
    mrtmanager.cpp
    mrtobjects.cpp
    prifile.cpp
    qualifier.cpp
    reference.cpp
    resources.cpp)

add_library(mrmcorer MODULE
    ${SOURCE}
    mrmcorer.rc
    ${CMAKE_CURRENT_BINARY_DIR}/mrmcorer_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/mrmcorer.def)

set_module_type(mrmcorer win32dll UNICODE)
reactrtcpp_target(mrmcorer)
target_link_libraries(mrmcorer uuid)
add_importlibs(mrmcorer combase ole32 oleaut32 shlwapi user32 gdi32 advapi32 msvcrt kernel32 ntdll)
add_dependencies(mrmcorer psdk reactrt_idl)
add_cd_file(TARGET mrmcorer DESTINATION reactos/system32 FOR all)
add_registry_inf(mrmcorer_reg.inf)
