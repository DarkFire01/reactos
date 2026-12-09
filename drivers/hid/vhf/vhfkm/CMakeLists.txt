
# Static library that KMDF source drivers link to talk to vhf.sys
add_library(vhfkm STATIC vhfkm.c)
target_compile_definitions(vhfkm PRIVATE _WIN32_WINNT=0x603 NTDDI_VERSION=0x06030000)
add_dependencies(vhfkm bugcodes xdk)
