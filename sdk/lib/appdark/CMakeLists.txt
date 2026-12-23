
add_definitions(-DUNICODE -D_UNICODE)
add_library(appdark appdark.c)
add_dependencies(appdark psdk)
