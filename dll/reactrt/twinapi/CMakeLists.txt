remove_definitions(-D_WIN32_WINNT=0x502 -DWINVER=0x502)
add_definitions(-D_WIN32_WINNT=0xA00 -DWINVER=0xA00)

include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
    ${CMAKE_CURRENT_BINARY_DIR}/../include)

spec2def(twinapi.dll twinapi.spec)
generate_import_lib(libapi-ms-win-security-capability-l1-1-0 api-ms-win-security-capability-l1-1-0.dll capability.spec "" "")

list(APPEND SOURCE
    comclasses.cpp
    exports.cpp
    inputpane.cpp
    main.cpp
    search.cpp
    settingspane.cpp
    util.cpp)

add_library(twinapi MODULE
    ${SOURCE}
    twinapi.rc
    ${CMAKE_CURRENT_BINARY_DIR}/twinapi_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/twinapi.def)

set_module_type(twinapi win32dll UNICODE)
reactrtcpp_target(twinapi)
target_link_libraries(twinapi uuid)
add_importlibs(twinapi combase ole32 shcore user32 msvcrt kernel32 ntdll)
add_delay_importlibs(twinapi api-ms-win-security-capability-l1-1-0)
add_dependencies(twinapi psdk reactrt_idl)
add_cd_file(TARGET twinapi DESTINATION reactos/system32 FOR all)
add_registry_inf(twinapi_reg.inf)
