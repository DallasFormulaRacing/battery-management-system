# Auto-generated CMake for Flat Module: current
add_library(current STATIC)

file(GLOB SRC_FILES "*.c")
target_sources(current PRIVATE ${SRC_FILES})

target_include_directories(current PUBLIC .)
target_link_libraries(current PUBLIC soc PRIVATE cab freertos)
