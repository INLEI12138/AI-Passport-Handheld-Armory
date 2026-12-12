# 武器模拟器应用。main/generated/ 由 tools/weapon_import.py 生成（武器素材与中文字体子集）。
# 基线硬件测试页 demo_*.c 不再编入固件，仅保留给 host tests 使用。
idf_component_register(
    SRCS "main.c"
         "app_ui.c"
         "weapon_model.c"
         "sfx.c"
         "sfx_mix.c"
         "generated/weapon_data.c"
         "generated/app_font_cn12.c"
         "generated/app_font_cn16.c"
         "generated/app_font_cn24.c"
         "generated/app_font_num48.c"
    INCLUDE_DIRS "."
    REQUIRES bsp esp_timer esp_hw_support nvs_flash
)
