
spec2def(ncryptsslp.dll ncryptsslp.spec)

list(APPEND SOURCE
    env.c
    hash.c
    info.c
    keys.c
    main.c
    record.c
    suites.c
    ticket.c
    tls12.c
    tls13.c
    ncryptsslp.h)

add_library(ncryptsslp MODULE
    ${SOURCE}
    version.rc
    ${CMAKE_CURRENT_BINARY_DIR}/ncryptsslp_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/ncryptsslp.def)

set_module_type(ncryptsslp win32dll)
target_link_libraries(ncryptsslp symcrypt)
add_importlibs(ncryptsslp ncrypt bcrypt crypt32 advapi32 msvcrt kernel32 ntdll)
add_cd_file(TARGET ncryptsslp DESTINATION reactos/system32 FOR all)
