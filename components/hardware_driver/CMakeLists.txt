# 按 menuconfig 选择的板型编译对应 BSP
set(BSP_BOARD_DIR "")
if(CONFIG_SPARKBOT_BOARD)
    set(BSP_BOARD_DIR "./boards/sparkbot")
else()
    set(BSP_BOARD_DIR "./boards/esp32s3-eye")
endif()
list(APPEND BSP_BOARD_SRC "${BSP_BOARD_DIR}")

# SparkBot 的 bsp_board.c 需要 es8311，直接写进 PRIV_REQUIRES 确保能找到 es8311.h
idf_component_register(
    SRC_DIRS
        ./
        ${BSP_BOARD_SRC}
    INCLUDE_DIRS
        "include"
        "boards/include"
    REQUIRES
        driver
        fatfs
        spiffs
    PRIV_REQUIRES
        espressif__es8311
)

component_compile_options(-w)
