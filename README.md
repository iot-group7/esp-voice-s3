# esp-voice-s3 — 语音控制小车发送端

ESP32-S3 端工程：通过**语音**、**MQTT** 或 **TCP** 接收控制指令，识别后向 `devices/car/cmd` 发布 MQTT，由订阅该 topic 的 C6 小车执行动作。

## 目标与架构

- **目标**：用语音或 MQTT/TCP 控制小车（forward / back / left / right / stop）。
- **本仓库**：ESP32-S3（麦克风 + ESP-SR 离线语音 + MQTT 客户端）。
- **下游**：ESP32-C6 订阅 `devices/car/cmd`，解析 JSON，控制电机；`duration_ms` 后自动 stop，新指令先 stop 再执行。

## 命令输入方式（三选一）

| 方式 | 说明 |
|------|------|
| **语音** | 先说唤醒词「Hi ESP」，听到提示后用英文说：forward / back / left / right / stop（约 8 秒内）。 |
| **MQTT** | 向 topic `devices/s3/cmd` 发布纯文本，如 `forward`、`back`、`left`、`right`、`stop`。示例：`mosquitto_pub -h <Broker_IP> -t "devices/s3/cmd" -m "forward"`。 |
| **TCP** | 设备监听 8888 端口，发送一行文本即可。示例：`echo forward \| nc <S3_IP> 8888`（需与 S3 同网且无客户端隔离）。 |

## 功能概览

- **Wi-Fi STA** + **MQTT** 发布到 `devices/car/cmd`，payload 为 JSON：`{"type":"move","action":"forward","speed":0.6,"duration_ms":2000}` 等。
- **ESP-SR 离线语音**：唤醒词（默认 Hi ESP）+ 英文命令词识别，当前使用 **mn6_en** 命令模型，识别后调用 `publish_move()` 发 MQTT。
- **MQTT 订阅** `devices/s3/cmd`：收到文本命令后同样走 `publish_move()`，便于在热点等环境下用 Mac/PC 发令。
- **TCP 服务** 8888：接收一行文本命令，逻辑与 MQTT 文本命令一致。

## 支持的板型

- **ESP-SparkBot / 小智**：ES8311 音频 codec，I2C（SDA=4, SCL=5）+ I2S（LRCK=41, SCLK=39, DIN=40）。menuconfig 中选「ESP-SparkBot / 小智 (ES8311)」。
- **ESP32-S3-EYE**：板载麦克风，menuconfig 中选「ESP32-S3-EYE」。

## 依赖

- **esp-sr**：通过 `idf_component.yml` 拉取 `espressif/esp-sr`（Component Manager），用于唤醒词与命令词识别。
- **es8311**：SparkBot 板型时拉取 `espressif/es8311`，用于麦克风与 I2S。

首次编译需联网，依赖会下载到 `managed_components/`。

## 配置

`idf.py menuconfig` 中：

- **Voice Car S3 (MQTT Sender)**  
  - **WiFi SSID** / **WiFi Password**  
  - **MQTT Broker URI**：如 `mqtt://192.168.1.100:1883`（Broker 所在机器 IP）

- **Audio Media HAL (Voice Car S3)**  
  - **Audio hardware board**：ESP-SparkBot / 小智 或 ESP32-S3-EYE  
  - 若选 SparkBot，可确认 I2C/I2S 引脚（默认 SDA=4, SCL=5；LRCK=41, SCLK=39, DIN=40）

- **ESP Speech Recognition**（若可见）  
  - **English Speech Commands Model**：选 **general english recognition (mn6_en)**，以使用当前推荐的英文命令模型。

分区与 Flash：工程使用自定义分区表（含 `model` 分区约 5MB），Flash 需为 **8MB**；在 menuconfig 中设置 **Serial flasher config → Flash size → 8MB**。

## 编译与烧录

```bash
cd esp-voice-s3
idf.py set-target esp32s3
idf.py menuconfig   # 配置 WiFi、MQTT URI、Audio board、可选 mn6_en
idf.py build
idf.py flash monitor
```

`idf.py flash` 会烧录 bootloader、分区表、应用和 **srmodels.bin**（语音模型写入 model 分区）。无需单独烧录模型。

## 测试

1. 上电后等待串口出现 `Got IP`、`MQTT connected`、`Voice: say "Hi ESP" then forward/back/left/right/stop`。
2. **语音**：说「Hi ESP」→ 出现 `WAKEWORD detected` 和 `Voice listening` 后，说 **forward** / **back** / **left** / **right** / **stop**（英文，约 8 秒内）。
3. **MQTT**：在 PC 上执行  
   `mosquitto_pub -h <Broker_IP> -t "devices/s3/cmd" -m "forward"`  
   串口应看到 `>> forward (from MQTT)` 和 `publish_move(forward, ...)`。
4. **TCP**（与 S3 同网时）：  
   `echo forward | nc <S3_IP> 8888`  
   串口应看到 `>> forward (from TCP)` 和 `publish_move(...)`。

使用 iPhone 热点时，设备间可能无法直连，建议用 **MQTT** 从 Mac 发令到 Broker，S3 订阅 `devices/s3/cmd` 接收。

## 命令与 JSON 对应

| 命令词 / 文本 | action  | duration_ms |
|---------------|---------|-------------|
| forward       | forward | 2000        |
| back          | back    | 2000        |
| left          | left    | 550 (TURN_60_MS) |
| right         | right   | 550 (TURN_60_MS) |
| stop          | stop    | -           |

`DEFAULT_MOVE_MS`、`TURN_60_MS` 在 `main.c` 中定义，可与 C6 端保持一致并标定。

## 相关文档

- 排错与参数整理见项目根目录 **mirkamil.txt**（若存在）。
- C6 小车端与 MQTT/JSON 约定见 **mirkamil.md**（若存在）或同仓库下的说明。
