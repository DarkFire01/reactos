remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0xA00 -DWINVER=0xA00)

include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
    ${CMAKE_CURRENT_BINARY_DIR}/../include)

spec2def(windows.applicationmodel.dll windows.applicationmodel.spec)

list(APPEND SOURCE
    designmode.cpp
    folder.cpp
    main.cpp
    manifest.cpp
    package.cpp
    packageid.cpp)

add_library(windows.applicationmodel MODULE
    ${SOURCE}
    windows.applicationmodel.rc
    ${CMAKE_CURRENT_BINARY_DIR}/windows.applicationmodel_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/windows.applicationmodel.def)

set_module_type(windows.applicationmodel win32dll UNICODE)
reactrtcpp_target(windows.applicationmodel)
target_link_libraries(windows.applicationmodel uuid)
add_importlibs(windows.applicationmodel kernel.appcore combase ole32 shlwapi xmllite advapi32 msvcrt kernel32 ntdll)
add_delay_importlibs(windows.applicationmodel shell32)
add_dependencies(windows.applicationmodel psdk reactrt_idl)
add_cd_file(TARGET windows.applicationmodel DESTINATION reactos/system32 FOR all)
add_registry_inf(windows.applicationmodel_reg.inf)
