# 语音识别：hardware_driver(S3-EYE 麦克风) + esp-sr(Component Registry 下载到 managed_components)
# 组件名以 managed_components 下实际目录名为准，常见为 esp-sr 或 espressif__esp-sr
idf_component_register(
    SRCS "main.c"
    INCLUDE_DIRS "."
    REQUIRES nvs_flash esp_wifi esp_event esp_netif mqtt json esp_driver_uart
             hardware_driver esp-sr
)
