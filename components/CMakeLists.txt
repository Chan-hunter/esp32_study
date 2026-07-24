set(src_dirs
            MYBLE
            LED
            WS2812_RGB_LED)

set(include_dirs
            MYBLE
            LED
            WS2812_RGB_LED)

set(requires
            bt
            driver)

idf_component_register(SRC_DIRS ${src_dirs} INCLUDE_DIRS ${include_dirs} REQUIRES ${requires})

component_compile_options(-ffast-math -O3 -Wno-error=format -Wno-format)