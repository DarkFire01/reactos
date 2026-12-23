remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0xA00 -DWINVER=0xA00)

include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
    ${CMAKE_CURRENT_BINARY_DIR}/../include)

spec2def(cryptowinrt.dll cryptowinrt.spec)

list(APPEND SOURCE
    algorithms.cpp
    buffer.cpp
    cryptographicbuffer.cpp
    engine.cpp
    hash.cpp
    keyderivation.cpp
    mac.cpp
    main.cpp
    symmetric.cpp)

add_library(cryptowinrt MODULE
    ${SOURCE}
    cryptowinrt.rc
    ${CMAKE_CURRENT_BINARY_DIR}/cryptowinrt_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/cryptowinrt.def)

set_module_type(cryptowinrt win32dll UNICODE)
reactrtcpp_target(cryptowinrt)
target_link_libraries(cryptowinrt uuid)
add_importlibs(cryptowinrt bcrypt combase ole32 msvcrt kernel32 ntdll)
add_dependencies(cryptowinrt psdk reactrt_idl)
add_cd_file(TARGET cryptowinrt DESTINATION reactos/system32 FOR all)
add_registry_inf(cryptowinrt_reg.inf)
