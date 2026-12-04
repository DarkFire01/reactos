
# The schema data is generated from the same table ntdll resolves API sets with
set(APISET_TABLE ${REACTOS_SOURCE_DIR}/sdk/lib/apisets/apisets.table.c)

add_custom_command(
    OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/apisetschema_data.c
    COMMAND native-apisetgen ${APISET_TABLE} ${CMAKE_CURRENT_BINARY_DIR}/apisetschema_data.c
    DEPENDS native-apisetgen ${APISET_TABLE})

add_library(apisetschema MODULE
    apisetschema.rc
    ${CMAKE_CURRENT_BINARY_DIR}/apisetschema_data.c)

set_module_type(apisetschema module)
add_cd_file(TARGET apisetschema DESTINATION reactos/system32 FOR all)
