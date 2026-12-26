# program/CMakeLists.txt

add_library(program STATIC 
    bms.c 
    state.c
    supervisor.c
    balancing.c
    ic_diag.c
)

target_include_directories(program PUBLIC .)
target_link_libraries(program PUBLIC adbms elcon PRIVATE thermal segment bms_limits bms_watchdog current soc)


