idf_component_register(
    SRCS "main.c" "link.c" "ui.c" "clawd.c" "clawd_art.c" "clawd_sprites.c"
         "xiao_c6_display.c" "xiao_c6_touch.c"
         "fonts/montserrat_ext_12.c" "fonts/montserrat_ext_14.c"
         "fonts/montserrat_ext_16.c" "fonts/montserrat_ext_18.c"
         "fonts/montserrat_ext_20.c"
    INCLUDE_DIRS "."
    PRIV_REQUIRES driver esp_lcd nvs_flash json esp_timer esp_driver_usb_serial_jtag
)

target_compile_definitions(${COMPONENT_LIB} PRIVATE LV_LVGL_H_INCLUDE_SIMPLE)
