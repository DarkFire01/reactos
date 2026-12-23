remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0xA00 -DWINVER=0xA00)

include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
    ${CMAKE_CURRENT_BINARY_DIR}/../include)

spec2def(wintypes.dll wintypes.spec)

list(APPEND SOURCE
    apiinformation.cpp
    buffer.cpp
    datareader.cpp
    datawriter.cpp
    deferral.cpp
    main.cpp
    memorybuffer.cpp
    metadata.cpp
    propertyset.cpp
    propertyvalue.cpp
    serializer.cpp
    typename.cpp)

add_library(wintypes MODULE
    ${SOURCE}
    wintypes.rc
    ${CMAKE_CURRENT_BINARY_DIR}/wintypes_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/wintypes.def)

set_module_type(wintypes win32dll UNICODE)
reactrtcpp_target(wintypes)
target_link_libraries(wintypes uuid)
add_importlibs(wintypes combase advapi32 msvcrt kernel32 ntdll)
add_dependencies(wintypes psdk reactrt_idl)
add_cd_file(TARGET wintypes DESTINATION reactos/system32 FOR all)
add_registry_inf(wintypes_reg.inf)
