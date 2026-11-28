
spec2def(kd_8003_5143.dll kd_8003_5143.spec ADD_IMPORTLIB)

list(APPEND SOURCE
    dwc3.c
    kdext.c
    power.c
    usbfn.c
    ../kddwc/platform.c
    ../kddwc/rpmh.c
    ../kddwc/spmi.c
    ../kddwc/soc/msm8994.c
    ../kddwc/soc/msm8998.c
    ../kddwc/soc/sc7180.c
    ../kddwc/soc/sc7280.c
    ../kddwc/soc/sc8180x.c
    ../kddwc/soc/sc8280xp.c
    ../kddwc/soc/sdm845.c
    ../kddwc/soc/sm8150.c
    ../kddwc/soc/sm8350.c
    ../kddwc/soc/x1e80100.c
    kd5143.h)

add_library(kd_8003_5143 MODULE
    ${SOURCE}
    kd_8003_5143.rc
    ${CMAKE_CURRENT_BINARY_DIR}/kd_8003_5143.def)

set_module_type(kd_8003_5143 kerneldll ENTRYPOINT 0)
set_subsystem(kd_8003_5143 native)
add_importlibs(kd_8003_5143 ntoskrnl hal)
add_dependencies(kd_8003_5143 psdk bugcodes)
add_cd_file(TARGET kd_8003_5143 DESTINATION reactos/system32 NO_CAB FOR all)
