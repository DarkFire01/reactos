
add_message_headers(UNICODE mtconfig_msg.mc)

add_library(mtconfig MODULE mtconfig.c mtconfig.rc)
set_module_type(mtconfig kernelmodedriver)
add_dependencies(mtconfig mtconfig_msg)
add_importlibs(mtconfig ntoskrnl hal)
add_cd_file(TARGET mtconfig DESTINATION reactos/system32/drivers NO_CAB FOR all)
add_driver_inf(mtconfig mtconfig.inf)
add_registry_inf(mtconfig_reg.inf)
