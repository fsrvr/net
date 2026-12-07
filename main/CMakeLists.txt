idf_component_register(SRCS "main.c"
                        INCLUDE_DIRS ".")
idf_build_set_property(COMPILE_OPTIONS "-Wno-error=format-truncation" APPEND)
