# Proxy/stubs for the interfaces the UWP activation path marshals; Windows keeps most of them in OneCoreUAPCommonProxyStub
add_definitions(-DPROXY_DELEGATION -DPROXY_CLSID=CLSID_OneCoreUAPCommonProxyStub)
set(IDL_FLAGS ${IDL_FLAGS} --winrt)

include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
    ${CMAKE_CURRENT_BINARY_DIR}/../include)

spec2def(onecoreuapcommonproxystub.dll onecoreuapcommonproxystub.spec)

generate_idl_iids(
    onecoreuapcommonproxystub_inspectable.idl
    onecoreuapcommonproxystub_activationinterfaces.idl
    onecoreuapcommonproxystub_winrt.idl
    onecoreuapcommonproxystub_windowmanagement.idl)

add_rpcproxy_files(
    onecoreuapcommonproxystub_inspectable.idl
    onecoreuapcommonproxystub_activationinterfaces.idl
    onecoreuapcommonproxystub_winrt.idl
    onecoreuapcommonproxystub_windowmanagement.idl)

list(APPEND SOURCE
    onecoreuapcommonproxystub.c
    ${CMAKE_CURRENT_BINARY_DIR}/onecoreuapcommonproxystub_inspectable_i.c
    ${CMAKE_CURRENT_BINARY_DIR}/onecoreuapcommonproxystub_activationinterfaces_i.c
    ${CMAKE_CURRENT_BINARY_DIR}/onecoreuapcommonproxystub_winrt_i.c
    ${CMAKE_CURRENT_BINARY_DIR}/onecoreuapcommonproxystub_windowmanagement_i.c
    ${CMAKE_CURRENT_BINARY_DIR}/onecoreuapcommonproxystub_inspectable_p.c
    ${CMAKE_CURRENT_BINARY_DIR}/onecoreuapcommonproxystub_activationinterfaces_p.c
    ${CMAKE_CURRENT_BINARY_DIR}/onecoreuapcommonproxystub_winrt_p.c
    ${CMAKE_CURRENT_BINARY_DIR}/onecoreuapcommonproxystub_windowmanagement_p.c
    ${CMAKE_CURRENT_BINARY_DIR}/proxy.dlldata.c)

add_library(onecoreuapcommonproxystub MODULE
    ${SOURCE}
    onecoreuapcommonproxystub.rc
    ${CMAKE_CURRENT_BINARY_DIR}/onecoreuapcommonproxystub.def)

set_module_type(onecoreuapcommonproxystub win32dll)
target_link_libraries(onecoreuapcommonproxystub uuid ${PSEH_LIB})
add_importlibs(onecoreuapcommonproxystub rpcrt4 combase msvcrt kernel32 ntdll)
add_dependencies(onecoreuapcommonproxystub psdk reactrt_idl)
add_cd_file(TARGET onecoreuapcommonproxystub DESTINATION reactos/system32 FOR all)
add_registry_inf(onecoreuapcommonproxystub_reg.inf)
