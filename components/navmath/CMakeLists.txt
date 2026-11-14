idf_component_register(
    SRCS "src/nm_angle.c" "src/nm_geo.c" "src/nm_wind.c" "src/nm_cpa.c"
         "src/nm_units.c" "src/nm_wmm.c" "src/wmm2025_cof.c"
    INCLUDE_DIRS "include"
    REQUIRES common)
