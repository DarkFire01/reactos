set(HOST_DIR ${REACTOS_SOURCE_DIR}/base/applications/mstsc/client)
add_executable(mstscax_test host.cpp)
add_dependencies(mstscax_test mstsax_headers)
target_include_directories(mstscax_test PRIVATE ${HOST_DIR} ${REACTOS_BINARY_DIR}/dll/win32/mstscax)
set_module_type(mstscax_test win32cui UNICODE)
target_link_libraries(mstscax_test uuid cpprt)
add_importlibs(mstscax_test ole32 oleaut32 user32 msvcrt kernel32 ntdll)

set(CLIENT_DIR ${REACTOS_SOURCE_DIR}/dll/win32/mstscax)
add_executable(mstscax_protocol protocol.cpp ${CLIENT_DIR}/wire.cpp)
target_include_directories(mstscax_protocol PRIVATE ${CLIENT_DIR})
set_module_type(mstscax_protocol win32cui)
add_importlibs(mstscax_protocol msvcrt kernel32 ntdll)

add_executable(mstscax_media media.cpp
    ${CLIENT_DIR}/wire.cpp
    ${CLIENT_DIR}/avc.cpp
    ${CLIENT_DIR}/license.cpp)
target_include_directories(mstscax_media PRIVATE ${CLIENT_DIR})
set_module_type(mstscax_media win32cui UNICODE)
target_link_libraries(mstscax_media mfuuid uuid cpprt)
add_importlibs(mstscax_media mfplat bcrypt crypt32 ole32 advapi32 msvcrt kernel32 ntdll)

add_executable(mstsc_settings settings.cpp ${HOST_DIR}/settings.cpp ${HOST_DIR}/files.cpp)
target_include_directories(mstsc_settings PRIVATE ${HOST_DIR})
set_module_type(mstsc_settings win32cui UNICODE)
add_importlibs(mstsc_settings msvcrt kernel32 ntdll)
