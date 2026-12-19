remove_definitions(-DDXGKDDI_INTERFACE_VERSION=0x1052 -D_WIN32_WINNT=0x502)

list(APPEND SOURCE
    channel.c
    cursor.c
    displib.c
    driver.c
    opm.c
    vidpn.c
    indirectkmd.h)

add_library(indirectkmd MODULE ${SOURCE} indirectkmd.rc)
set_module_type(indirectkmd kernelmodedriver)
target_compile_definitions(indirectkmd PRIVATE _WIN32_WINNT=0x602 NTDDI_VERSION=0x06020000
    PRIVATE DXGKDDI_INTERFACE_VERSION=DXGKDDI_INTERFACE_VERSION_WDDM2_9)
set_target_properties(indirectkmd PROPERTIES OUTPUT_NAME "IndirectKmd" PDB_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(indirectkmd libcntpr ${PSEH_LIB})
add_importlibs(indirectkmd ntoskrnl hal)
add_pch(indirectkmd indirectkmd.h SOURCE)
add_registry_inf(indirectkmd_reg.inf)
