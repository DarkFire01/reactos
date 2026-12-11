
include_directories(${REACTOS_SOURCE_DIR}/sdk/include/reactos/wudf ${REACTOS_SOURCE_DIR}/base/system/services)

list(APPEND SOURCE
    guid.cpp
    wudfdm.cpp
    ${REACTOS_SOURCE_DIR}/base/system/services/wudfdmpolicy.cpp
    wudfhost.cpp
    wudflpc.cpp
    wudfpnp.cpp
    wudfplatform.cpp
    wudfx02000.cpp
    testlist.c)

set_source_files_properties(wudfpnp.cpp PROPERTIES INCLUDE_DIRECTORIES ${REACTOS_SOURCE_DIR}/sdk/include/wdf/umdf/2.33)
add_executable(wudf_apitest ${SOURCE})
target_link_libraries(wudf_apitest wine uuid cpprt)
set_module_type(wudf_apitest win32cui)
add_importlibs(wudf_apitest advapi32 ole32 user32 msvcrt kernel32 ntdll)
add_rostests_file(TARGET wudf_apitest)
