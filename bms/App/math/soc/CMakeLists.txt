# SOC: charge counting (coulomb.c) and one EKF per parallel group (bms_soc.c,
# ev27_bms.c). RAM only.
add_library(soc STATIC coulomb.c bms_soc.c ev27_bms.c)

target_include_directories(soc PUBLIC .)
target_link_libraries(soc PUBLIC m PRIVATE adbms freertos)

# The EKF runs for every cell on every measurement pass: -O2 in every preset.
set_source_files_properties(ev27_bms.c PROPERTIES COMPILE_OPTIONS "-O2")

# Cell tables: not in git, see bms_soc.h.
set(BMS_SOC_TABLES_DIR "${CMAKE_CURRENT_LIST_DIR}/private" CACHE PATH
    "Folder with ev27_bms_tables.c and .h (from licensed data, never commit them)")
if(EXISTS "${BMS_SOC_TABLES_DIR}/ev27_bms_tables.c")
  target_sources(soc PRIVATE "${BMS_SOC_TABLES_DIR}/ev27_bms_tables.c")
  target_include_directories(soc PRIVATE "${BMS_SOC_TABLES_DIR}")
  target_compile_definitions(soc PRIVATE BMS_SOC_HAVE_TABLES=1)
else()
  message(WARNING
    "No SOC cell tables in ${BMS_SOC_TABLES_DIR}: this build counts Ah but has no "
    "SOC estimate. App/math/soc/bms_soc.h says how to make them.")
endif()
