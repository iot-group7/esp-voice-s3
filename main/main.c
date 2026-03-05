/**
 * ESP32-S3-EYE 语音控制小车 - 发送端
 *
 * 功能：WiFi STA + MQTT 发布控制指令到 devices/car/cmd
 * 输入：1) 麦克风语音识别（唤醒词 "hello" 或分区内首选 + 命令 forward/back/left/right/stop）
 *       2) TCP/UART/MQTT 文本命令（同上）
 */

#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <ctype.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>

#include "esp_log.h"
#include "esp_err.h"
#include "nvs_flash.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "mqtt_client.h"
#include "cJSON.h"
#include "driver/uart.h"
#include "lwip/err.h"
#include "lwip/sockets.h"
#include "lwip/sys.h"
#include "esp_heap_caps.h"

/* ESP-SR 语音识别（麦克风 -> 唤醒词 + 命令词） */
#include "esp_wn_iface.h"
#include "esp_wn_models.h"
#include "esp_afe_config.h"
#include "esp_afe_sr_iface.h"
#include "esp_afe_sr_models.h"
#include "esp_mn_iface.h"
#include "esp_mn_models.h"
#include "esp_mn_speech_commands.h"
#include "esp_board_init.h"

static const char *TAG = "voice_car";

/* 当前使用的唤醒词名称，用于日志提示；优先 "hello"，若分区无则用默认 */
static const char *s_wake_word = "Hi ESP";

/* 命令输入：UART1 或 TCP；无第二根串口线时用 TCP： echo forward | nc <S3_IP> 8888 */
#define CMD_UART_NUM UART_NUM_1
#define CMD_UART_TX 17
#define CMD_UART_RX 18
#define CMD_UART_BPS 115200
#define CMD_UART_BUF 256
#define CMD_TCP_PORT 8888
static bool s_use_uart_cmd = false;

// -------------------- Wi-Fi 配置 --------------------
#define WIFI_SSID CONFIG_WIFI_SSID
#define WIFI_PASS CONFIG_WIFI_PASS

// -------------------- MQTT 配置 --------------------
// 非 TLS：broker 地址与端口（如本地或内网 broker）
#define MQTT_BROKER_URI CONFIG_MQTT_BROKER_URI
#define MQTT_TOPIC_CMD "devices/car/cmd"
/* S3 订阅此 topic 收命令（Mac 用 mosquitto_pub 发），绕过热点「客户端隔离」导致 nc 连不上 S3 */
#define MQTT_TOPIC_S3_CMD "devices/s3/cmd"

// 若使用 TLS 8883：在 menuconfig 或 sdkconfig 中设 MQTT_BROKER_URI 为 mqtts://host:8883
// 并配置证书：CONFIG_MQTT_TRANSPORT_SSL=y，证书路径等见 ESP-IDF MQTT SSL 例程

// -------------------- 动作时长常量（与 C6 端一致）--------------------
#define DEFAULT_MOVE_MS 2000 // forward/back 默认走 2 秒
#define TURN_60_MS 550       // 转向约 60 度，实测后可改

// -------------------- 串口命令（调试用，从 monitor  stdin 读）--------------------
#define CMD_LINE_MAX 64

static esp_mqtt_client_handle_t s_mqtt = NULL;
static SemaphoreHandle_t s_mqtt_ready = NULL;
static bool s_mqtt_started = false;

static void mqtt_start(void);
void publish_move(const char *action, float speed, int duration_ms);

static void wifi_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START)
    {
        esp_wifi_connect();
        return;
    }
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED)
    {
        ESP_LOGW(TAG, "WiFi disconnected, retry...");
        esp_wifi_connect();
        return;
    }
    if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP)
    {
        ip_event_got_ip_t *e = (ip_event_got_ip_t *)data;
        ESP_LOGI(TAG, "Got IP: " IPSTR, IP2STR(&e->ip_info.ip));
        /* 拿到 IP 后再启动 MQTT，避免 "Host is unreachable" */
        if (!s_mqtt_started)
        {
            mqtt_start();
            s_mqtt_started = true;
        }
    }
}

static void wifi_init_sta(void)
{
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL, NULL));

    wifi_config_t wc = {0};
    strncpy((char *)wc.sta.ssid, WIFI_SSID, sizeof(wc.sta.ssid) - 1);
    strncpy((char *)wc.sta.password, WIFI_PASS, sizeof(wc.sta.password) - 1);

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wc));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_LOGI(TAG, "WiFi STA started, SSID=%s", WIFI_SSID);
}

static void handle_serial_command(const char *cmd);

/* ---------- 语音识别：识别到命令后调用 publish_move ---------- */
static void voice_command_action(int command_id)
{
    switch (command_id)
    {
    case 0:
        publish_move("forward", 0.6f, DEFAULT_MOVE_MS);
        break;
    case 1:
        publish_move("back", 0.6f, DEFAULT_MOVE_MS);
        break;
    case 2:
        publish_move("left", 0.5f, TURN_60_MS);
        break;
    case 3:
        publish_move("right", 0.5f, TURN_60_MS);
        break;
    case 4:
        publish_move("stop", 0.0f, 0);
        break;
    default:
        ESP_LOGW(TAG, "voice cmd id %d unknown", command_id);
        break;
    }
}

static void voice_feed_task(void *arg);
static void voice_detect_task(void *arg);

/* 语音任务用：AFE 句柄与数据、任务运行标志、模型列表 */
static const esp_afe_sr_iface_t *s_afe_handle;
static esp_afe_sr_data_t *s_afe_data;
static volatile int s_voice_task_run;
static srmodel_list_t *s_sr_models;
/* 是否打印麦克风电平（peak），用于调试。唤醒后暂停打印，超时或执行完命令再恢复。 */
static volatile bool s_mic_debug_enabled = true;

static void voice_feed_task(void *arg)
{
    esp_afe_sr_data_t *afe_data = (esp_afe_sr_data_t *)arg;
    int chunk_size = s_afe_handle->get_feed_chunksize(afe_data);
    int nch = s_afe_handle->get_feed_channel_num(afe_data);
    int feed_ch = esp_get_feed_channel();
    if (nch != feed_ch)
    {
        ESP_LOGE(TAG, "afe channel %d != feed %d", nch, feed_ch);
        vTaskDelete(NULL);
        return;
    }
    int16_t *i2s_buf = heap_caps_malloc((size_t)chunk_size * sizeof(int16_t) * feed_ch, MALLOC_CAP_INTERNAL);
    if (!i2s_buf)
    {
        ESP_LOGE(TAG, "voice feed: no mem");
        vTaskDelete(NULL);
        return;
    }
    int total_samples = chunk_size * feed_ch;
    uint32_t feed_count = 0;
    ESP_LOGI(TAG, "voice_feed: started (mic level every ~1s)");
    while (s_voice_task_run)
    {
        esp_get_feed_data(true, i2s_buf, chunk_size * (int)sizeof(int16_t) * feed_ch);
        feed_count++;
        int32_t max_abs = 0;
        for (int i = 0; i < total_samples; i++)
        {
            int32_t v = i2s_buf[i] < 0 ? -(int32_t)i2s_buf[i] : (int32_t)i2s_buf[i];
            if (v > max_abs)
                max_abs = v;
        }
        /* 第 1 帧打一次，之后每 50 帧（约 1 秒）打一次；唤醒后可关闭调试日志避免干扰。 */
        if (s_mic_debug_enabled && (feed_count == 1 || feed_count % 50 == 0))
        {
            ESP_LOGI(TAG, "mic level: peak=%ld (chunk#%lu)", (long)max_abs, (unsigned long)feed_count);
        }
        s_afe_handle->feed(afe_data, i2s_buf);
    }
    heap_caps_free(i2s_buf);
    vTaskDelete(NULL);
}

static void voice_detect_task(void *arg)
{
    esp_afe_sr_data_t *afe_data = (esp_afe_sr_data_t *)arg;
    int afe_chunk = s_afe_handle->get_fetch_chunksize(afe_data);
    const char *mn_name = esp_srmodel_filter(s_sr_models, ESP_MN_PREFIX, ESP_MN_ENGLISH);
    if (!mn_name)
    {
        ESP_LOGE(TAG, "no MultiNet model");
        vTaskDelete(NULL);
        return;
    }
    ESP_LOGI(TAG, "multinet: %s", mn_name);
    esp_mn_iface_t *multinet = esp_mn_handle_from_name((char *)mn_name);
    /* 监听时长 ms：唤醒后说命令的时间，适当延长便于说完 left/back 等 */
    model_iface_data_t *model_data = multinet->create(mn_name, 8000);
    if (!model_data)
    {
        ESP_LOGE(TAG, "multinet create fail");
        vTaskDelete(NULL);
        return;
    }
    int mu_chunk = multinet->get_samp_chunksize(model_data);
    if (mu_chunk != afe_chunk)
    {
        ESP_LOGE(TAG, "afe chunk %d != mn %d", afe_chunk, mu_chunk);
        multinet->destroy(model_data);
        vTaskDelete(NULL);
        return;
    }
    /* 仅识别小车命令：forward / back / left / right / stop */
    esp_mn_commands_clear();
    esp_mn_commands_add(0, "forward");
    esp_mn_commands_add(1, "back");
    esp_mn_commands_add(2, "left");
    esp_mn_commands_add(3, "right");
    esp_mn_commands_add(4, "stop");
    esp_mn_commands_update();
    multinet->print_active_speech_commands(model_data);
    /* 命令识别阈值 0.3（范围 0~0.9999，越小越敏感），便于 left/back 等触发 */
    if (multinet->set_det_threshold) {
        multinet->set_det_threshold(model_data, 0.3f);
        ESP_LOGI(TAG, "multinet det_threshold set to 0.3 for easier command trigger");
    }

    int wakeup = 0;
    static int s_cmd_fetch_count = 0;  /* 听令阶段 fetch 计数，用于调试 */
    ESP_LOGI(TAG, "voice: say \"%s\" then forward/back/left/right/stop", s_wake_word);
    ESP_LOGI(TAG, "单独测唤醒: 只说 \"%s\"，若识别成功会打印 >>> 已识别 <<< 和 Voice listening", s_wake_word);

    while (s_voice_task_run)
    {
        afe_fetch_result_t *res = s_afe_handle->fetch(afe_data);
        if (!res || res->ret_value == ESP_FAIL)
        {
            ESP_LOGE(TAG, "afe fetch err");
            break;
        }
        if (res->wakeup_state == WAKENET_DETECTED)
        {
            ESP_LOGI(TAG, "WAKEWORD detected");
            multinet->clean(model_data);
            s_cmd_fetch_count = 0;
        }
        /* 单麦板子多为 raw_data_channels==1 且 WAKENET_DETECTED；双通道为 CHANNEL_VERIFIED。为兼容两种都接受 */
        if (res->wakeup_state == WAKENET_DETECTED || res->wakeup_state == WAKENET_CHANNEL_VERIFIED)
        {
            if (!wakeup)
            {
                ESP_LOGI(TAG, ">>> %s 已识别，进入听令 <<<", s_wake_word);
                ESP_LOGI(TAG, "Voice listening: 用英文说 forward / back / left / right / stop（约 8 秒内）");
                /* 进入监听阶段后暂停打印 peak，避免干扰你听提示与说命令 */
                s_mic_debug_enabled = false;
            }
            wakeup = 1;
        }

        if (wakeup)
        {
            if (!res->data || res->data_size <= 0)
            {
                if (s_cmd_fetch_count == 1)
                    ESP_LOGW(TAG, "cmd_phase: res->data null or empty");
                continue;
            }
            s_cmd_fetch_count++;
            /* 听令阶段对 res->data 做 3 倍增益再送 multinet（AFE 输出偏小，需放大便于模型识别） */
            {
                int n = res->data_size / (int)sizeof(int16_t);
                if (n > afe_chunk) n = afe_chunk;
                for (int i = 0; i < n; i++)
                {
                    int32_t v = (int32_t)res->data[i] * 3;
                    if (v > 32767) v = 32767;
                    if (v < -32768) v = -32768;
                    res->data[i] = (int16_t)v;
                }
            }
            esp_mn_state_t st = multinet->detect(model_data, res->data);
            if (st == ESP_MN_STATE_DETECTING)
            {
                continue;
            }
            if (st == ESP_MN_STATE_DETECTED)
            {
                esp_mn_results_t *mr = multinet->get_results(model_data);
                if (mr && mr->num > 0)
                {
                    int cid = mr->command_id[0];
                    ESP_LOGI(TAG, "voice cmd: id=%d str=%s", cid, mr->string);
                    voice_command_action(cid);
                }
                s_mic_debug_enabled = true;
                wakeup = 0;
                s_cmd_fetch_count = 0;
            }
            if (st == ESP_MN_STATE_TIMEOUT)
            {
                ESP_LOGI(TAG, "Voice timeout, say \"%s\" again (或 TCP: echo forward | nc <板子IP> 8888)", s_wake_word);
                s_afe_handle->enable_wakenet(afe_data);
                s_mic_debug_enabled = true;
                wakeup = 0;
                s_cmd_fetch_count = 0;
            }
        }
    }
    multinet->destroy(model_data);
    vTaskDelete(NULL);
}

static void mqtt_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    esp_mqtt_event_handle_t ev = (esp_mqtt_event_handle_t)data;
    (void)arg;
    (void)base;

    switch ((esp_mqtt_event_id_t)id)
    {
    case MQTT_EVENT_CONNECTED:
        ESP_LOGI(TAG, "MQTT connected");
        esp_mqtt_client_subscribe_single(ev->client, MQTT_TOPIC_S3_CMD, 1);
        if (s_mqtt_ready)
        {
            xSemaphoreGive(s_mqtt_ready);
        }
        break;
    case MQTT_EVENT_DATA:
    {
        int topic_len = ev->topic_len;
        if (topic_len <= 0 || ev->data_len <= 0)
            break;
        if (topic_len == (int)strlen(MQTT_TOPIC_S3_CMD) &&
            memcmp(ev->topic, MQTT_TOPIC_S3_CMD, (size_t)topic_len) == 0)
        {
            char cmd[CMD_LINE_MAX];
            size_t copy_len = (size_t)ev->data_len >= sizeof(cmd) - 1 ? sizeof(cmd) - 1 : (size_t)ev->data_len;
            memcpy(cmd, ev->data, copy_len);
            cmd[copy_len] = '\0';
            printf(">> %s (from MQTT)\n", cmd);
            handle_serial_command(cmd);
        }
        break;
    }
    case MQTT_EVENT_DISCONNECTED:
        ESP_LOGW(TAG, "MQTT disconnected");
        break;
    case MQTT_EVENT_ERROR:
        ESP_LOGE(TAG, "MQTT error");
        break;
    default:
        break;
    }
}

static void mqtt_start(void)
{
    if (s_mqtt != NULL)
        return;
    esp_mqtt_client_config_t mqtt_cfg = {
        .broker.address.uri = MQTT_BROKER_URI,
    };
    s_mqtt = esp_mqtt_client_init(&mqtt_cfg);
    esp_mqtt_client_register_event(s_mqtt, ESP_EVENT_ANY_ID, mqtt_event_handler, NULL);
    esp_mqtt_client_start(s_mqtt);
}

/**
 * 发布一条 move 指令到 devices/car/cmd
 * action: "forward" | "back" | "left" | "right" | "stop"
 * speed: 0.0~1.0，当前 C6 可先忽略，固定 PWM
 * duration_ms: 动作持续毫秒，stop 可传 0
 */
void publish_move(const char *action, float speed, int duration_ms)
{
    if (!s_mqtt)
    {
        ESP_LOGW(TAG, "MQTT not ready, skip publish");
        return;
    }

    cJSON *root = cJSON_CreateObject();
    if (!root)
        return;
    cJSON_AddStringToObject(root, "type", "move");
    cJSON_AddStringToObject(root, "action", action);
    if (strcmp(action, "stop") != 0)
    {
        cJSON_AddNumberToObject(root, "speed", (double)speed);
        cJSON_AddNumberToObject(root, "duration_ms", duration_ms);
    }

    char *payload = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!payload)
        return;

    int msg_id = esp_mqtt_client_publish(s_mqtt, MQTT_TOPIC_CMD, payload, 0, 1, 0);
    free(payload);
    ESP_LOGI(TAG, "publish_move(%s, %.2f, %d) -> msg_id=%d", action, (double)speed, duration_ms, msg_id);
}

/**
 * 初始化 UART1 用于命令输入（GPIO17=TX, 18=RX）。
 * 需用 USB 转串口：适配器 RX->板子 GPIO17, 适配器 TX->板子 GPIO18, GND 共地；
 * 在电脑上另开终端：screen /dev/cu.usbserial-xxx 115200，在该终端输入 forward 等。
 */
static void init_cmd_uart(void)
{
    uart_config_t uart_cfg = {
        .baud_rate = CMD_UART_BPS,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    esp_err_t e = uart_param_config(CMD_UART_NUM, &uart_cfg);
    if (e != ESP_OK)
    {
        ESP_LOGW(TAG, "uart_param_config: %s", esp_err_to_name(e));
        return;
    }
    e = uart_set_pin(CMD_UART_NUM, CMD_UART_TX, CMD_UART_RX, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    if (e != ESP_OK)
    {
        ESP_LOGW(TAG, "uart_set_pin: %s", esp_err_to_name(e));
        return;
    }
    e = uart_driver_install(CMD_UART_NUM, CMD_UART_BUF * 2, 0, 0, NULL, 0);
    if (e != ESP_OK)
    {
        ESP_LOGW(TAG, "uart_driver_install: %s", esp_err_to_name(e));
        return;
    }
    s_use_uart_cmd = true;
    ESP_LOGI(TAG, "cmd input: UART1 (GPIO17/18). Or type in monitor if stdin works.");
}

/**
 * 读一行：优先 UART0，否则 stdin；收到后回显 ">> 内容"
 */
static int console_read_line(char *line, int line_max)
{
    int len = 0;
    line[0] = '\0';

    if (s_use_uart_cmd)
    {
        /* 从 UART0 读，非阻塞 */
        while (len < line_max - 1)
        {
            uint8_t c;
            int n = uart_read_bytes(CMD_UART_NUM, &c, 1, pdMS_TO_TICKS(30));
            if (n == 1)
            {
                if (c == '\n' || c == '\r')
                {
                    line[len] = '\0';
                    break;
                }
                line[len++] = (char)c;
            }
            else if (n == 0)
            {
                if (len > 0)
                {
                    continue;
                }
                return 0;
            }
        }
    }
    else
    {
        /* stdin 非阻塞 */
        static bool fd_nonblock_done = false;
        int fd = STDIN_FILENO;
        if (!fd_nonblock_done)
        {
            int flags = fcntl(fd, F_GETFL, 0);
            if (flags >= 0)
            {
                fcntl(fd, F_SETFL, flags | O_NONBLOCK);
                fd_nonblock_done = true;
            }
        }
        while (len < line_max - 1)
        {
            char c;
            int n = read(fd, &c, 1);
            if (n == 1)
            {
                if (c == '\n' || c == '\r')
                {
                    line[len] = '\0';
                    break;
                }
                line[len++] = c;
                continue;
            }
            if (n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK))
            {
                return 0;
            }
            vTaskDelay(pdMS_TO_TICKS(20));
        }
    }

    if (len == 0 && line[0] == '\0')
    {
        return 0;
    }
    line[len] = '\0';
    while (len > 0 && (line[len - 1] == ' ' || line[len - 1] == '\t'))
    {
        line[--len] = '\0';
    }
    int start = 0;
    while (line[start] == ' ' || line[start] == '\t')
    {
        start++;
    }
    if (start > 0 && len > start)
    {
        memmove(line, line + start, (size_t)(len - start) + 1);
        len -= start;
    }
    printf(">> %s\n", line);
    return len;
}

/* TCP 命令服务：监听 8888，收到一行就当命令执行；电脑上： echo forward | nc <S3_IP> 8888 */
static void tcp_cmd_task(void *arg)
{
    (void)arg;
    int listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (listen_fd < 0)
    {
        ESP_LOGE(TAG, "tcp_cmd socket: %d", errno);
        return;
    }
    int opt = 1;
    setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(CMD_TCP_PORT);
    if (bind(listen_fd, (struct sockaddr *)&addr, sizeof(addr)) != 0)
    {
        ESP_LOGE(TAG, "tcp_cmd bind: %d", errno);
        close(listen_fd);
        return;
    }
    if (listen(listen_fd, 1) != 0)
    {
        close(listen_fd);
        return;
    }
    ESP_LOGI(TAG, "TCP cmd: echo forward | nc <this_device_ip> %d", CMD_TCP_PORT);

    char line[CMD_LINE_MAX];
    while (1)
    {
        int client_fd = accept(listen_fd, NULL, NULL);
        if (client_fd < 0)
            continue;
        ESP_LOGI(TAG, "TCP client connected");
        int len = 0;
        line[0] = '\0';
        while (len < CMD_LINE_MAX - 1)
        {
            char c;
            int n = recv(client_fd, &c, 1, 0);
            if (n == 1)
            {
                if (c == '\n' || c == '\r')
                    break;
                line[len++] = c;
            }
            else if (n <= 0)
            {
                /* 连接关闭时也处理已收到的内容（macOS nc 可能不发换行就关） */
                break;
            }
        }
        line[len] = '\0';
        while (len > 0 && (line[len - 1] == ' ' || line[len - 1] == '\r' || line[len - 1] == '\t'))
            len--;
        line[len] = '\0';
        int start = 0;
        while (line[start] == ' ' || line[start] == '\t')
            start++;
        if (start < len)
        {
            printf(">> %s (from TCP)\n", line + start);
            handle_serial_command(line + start);
        }
        send(client_fd, "ok\n", 3, 0);
        close(client_fd);
    }
}

/** 是否像可读文本（多为可打印 ASCII），否则视为串口乱码不打印 unknown cmd */
static bool cmd_looks_printable(const char *s)
{
    if (!s)
        return false;
    int printable = 0, n = 0;
    for (; *s && n < 128; s++, n++)
    {
        if ((unsigned char)*s >= 0x20 && (unsigned char)*s < 0x7f)
            printable++;
    }
    return (n > 0 && (printable * 100 / n) >= 80);
}

/** 串口命令 -> publish_move；支持 forward/move, back/backward, left/turn left, right/turn right, stop */
static void handle_serial_command(const char *cmd)
{
    if (!cmd || !cmd[0])
        return;

    // 转小写便于匹配
    char buf[CMD_LINE_MAX];
    size_t i = 0;
    for (; cmd[i] && i < sizeof(buf) - 1; i++)
    {
        buf[i] = (char)tolower((unsigned char)cmd[i]);
    }
    buf[i] = '\0';

    if (strcmp(buf, "forward") == 0 || strcmp(buf, "move") == 0)
    {
        publish_move("forward", 0.6f, DEFAULT_MOVE_MS);
    }
    else if (strcmp(buf, "back") == 0 || strcmp(buf, "backward") == 0)
    {
        publish_move("back", 0.6f, DEFAULT_MOVE_MS);
    }
    else if (strcmp(buf, "left") == 0 || strcmp(buf, "turn left") == 0)
    {
        publish_move("left", 0.5f, TURN_60_MS);
    }
    else if (strcmp(buf, "right") == 0 || strcmp(buf, "turn right") == 0)
    {
        publish_move("right", 0.5f, TURN_60_MS);
    }
    else if (strcmp(buf, "stop") == 0)
    {
        publish_move("stop", 0.0f, 0);
    }
    else if (cmd_looks_printable(cmd))
    {
        ESP_LOGW(TAG, "unknown cmd: %s (try: forward, back, left, right, stop)", cmd);
    }
    /* 明显乱码不再打印，避免串口监视器刷屏 */
}

void app_main(void)
{
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND)
    {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    s_mqtt_ready = xSemaphoreCreateBinary();

    wifi_init_sta();
    /* MQTT 在拿到 IP 后由 wifi_event_handler 里启动 */

    if (xSemaphoreTake(s_mqtt_ready, pdMS_TO_TICKS(20000)) != pdTRUE)
    {
        ESP_LOGW(TAG, "MQTT not connected in 20s, serial commands will publish when connected");
    }

    init_cmd_uart();
    xTaskCreate(tcp_cmd_task, "tcp_cmd", 4096, NULL, 5, NULL);

    /* 语音识别：麦克风 -> 唤醒词优先 "hello"，若无则用分区默认 + 命令 forward/back/left/right/stop */
    s_sr_models = esp_srmodel_init("model");
    if (s_sr_models)
    {
        if (esp_board_init(16000, 2, 16) == ESP_OK)
        {
            afe_config_t *afe_cfg = afe_config_init(esp_get_input_format(), s_sr_models, AFE_TYPE_SR, AFE_MODE_LOW_COST);
            if (afe_cfg)
            {
                /* 若分区内有 "hello" 唤醒模型则使用，否则保持默认（如 Hi ESP） */
                char *wn_hello = esp_srmodel_filter(s_sr_models, ESP_WN_PREFIX, "hello");
                if (wn_hello)
                {
                    afe_cfg->wakenet_model_name = wn_hello;
                    s_wake_word = "hello";
                    ESP_LOGI(TAG, "Wake word: hello");
                }
                else
                {
                    ESP_LOGW(TAG, "Wake word 'hello' not in partition, using default (say \"Hi ESP\" or selected in menuconfig)");
                }
                /* 提高送入 WakeNet 的电平：peak 约 700 时 4x 仍远低于削波 */
                afe_cfg->afe_linear_gain = 4.0f;
                /* 放宽 VAD：缩短最小语音与首帧延迟，避免 "Hi ESP" 开头被裁掉 */
                afe_cfg->vad_min_speech_ms = 64;
                afe_cfg->vad_delay_ms = 64;
                s_afe_handle = esp_afe_handle_from_config(afe_cfg);
                s_afe_data = s_afe_handle->create_from_config(afe_cfg);
                afe_config_free(afe_cfg);
                if (s_afe_data)
                {
                    /* 降低唤醒词阈值，使 "Hi ESP" 更容易被识别（0.4~0.9999，越小越敏感） */
                    if (s_afe_handle->set_wakenet_threshold(s_afe_data, 1, 0.4f) != -1)
                    {
                        ESP_LOGI(TAG, "WakeNet threshold set to 0.4 (min) for easier Hi ESP trigger");
                    }
                    s_voice_task_run = 1;
                    xTaskCreatePinnedToCore(voice_feed_task, "voice_feed", 4096, s_afe_data, 5, NULL, 0);
                    xTaskCreatePinnedToCore(voice_detect_task, "voice_detect", 8192, s_afe_data, 5, NULL, 1);
                    ESP_LOGI(TAG, "Voice: wake \"%s\" then say forward/back/left/right/stop", s_wake_word);
                }
            }
        }
    }
    else
    {
        ESP_LOGW(TAG, "No model partition: voice disabled. Use TCP/MQTT cmd.");
    }

    char line[CMD_LINE_MAX];
    ESP_LOGI(TAG, "Cmd: 1) Voice  2) TCP: echo forward | nc <S3_IP> %d  3) UART1  4) stdin", CMD_TCP_PORT);

    /* 主任务里读 stdin 或 UART1 */
    while (1)
    {
        int n = console_read_line(line, sizeof(line));
        if (n > 0)
        {
            handle_serial_command(line);
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}
