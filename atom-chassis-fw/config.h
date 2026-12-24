// ─────────────────────────────────────────────────────────────
// config.h — ATOM Lite (ESP32-PICO-D4) + Atomic CAN Base (CA-IS3050G)
// Chassis CAN 单路固件：X179 13/14（老款 Model 3/Y，SOP6–SOP9）
// ─────────────────────────────────────────────────────────────
#pragma once

#define FW_VERSION "1.0.3-chassis"

// ── 硬件引脚（ATOM Lite 固定，不可改） ──
// Atomic CAN Base 走 Atomic Bus：G22 = CAN_TX → 收发器 TXD
//                               G19 = CAN_RX ← 收发器 RXD
// 底座板外为 HT3.96-4P 端子：CANH / CANL（隔离侧）。
#define PIN_CAN_RX 19
#define PIN_CAN_TX 22
#define PIN_LED    27   // SK6812 单颗
#define PIN_BUTTON 39   // 正面键（仅输入，外部上拉，按下为 LOW）
// 侧面键直接接 EN，硬件复位，软件不可见

// ── CAN ──
#define CAN_BITRATE_HZ 500000UL
#define LINK_LIVE_MS 3000UL          // 只有最近 3 s 收到过"非自发"帧才认为总线在线
#define CAN_TX_ATTEMPT_WAITS 3       // canSend 有界重试次数：5 / 15 / 30 ms
#define CAN_BOOT_SETTLE_MS 1500UL   // 上电后等总线电平稳定再处理帧
#define CAN_STOCK_FRESH_MS 2000UL   // 0x331 车端新鲜窗口
#define CAN_STOCK_STALE_MS 3000UL   // 判定总线"安静"的超时

// ── 1.0.3：统一 TX 门控 ──
#define TX_FRESH_MS 25UL             // ECHO 类发送：本帧 rx_ms 必须在此窗口内
#define OTA_COOLDOWN_MS 3000UL      // 0x318 安装状态清零后仍静默 3 s
#define AUTOPARK_COOLDOWN_MS 2000UL // 0x39B 自动泊车退出后仍静默 2 s
#define OTA_STALE_MS 30000UL        // 安装状态帧消失 30 s 后自动释放（防止永久停发）
#define AUTOPARK_STALE_MS 10000UL   // 自动泊车状态帧消失 10 s 后自动释放
#define ECHO_TTL_MS 250UL           // 自回显指纹寿命，覆盖 rx_queue_len=32 的最坏排队延迟
#define RX_QUEUE_HIGH_WATER 24U     // rx_queue_len=32，达到该值记为积压告警

// ── 1.0.3：可用性与自恢复 ──
#define BOOT_ARM_STABLE_MS 2000UL   // 上电自动恢复注入前，要求总线稳定观察 2 s
#define TWAI_REINSTALL_MS 1000UL    // 驱动安装失败后的重装间隔
#define DEADMAN_IDLE_MS 8000UL      // NORMAL 下连续 8 s 无非自发帧 → 退回 LISTEN_ONLY
#define DEADMAN_ERR_LIMIT 96UL      // 错误计数持续超此值 → 退回 LISTEN_ONLY
#define WDT_TIMEOUT_S 5             // 任务看门狗超时（秒）
#define LOG_FLUSH_MAX 2             // 每轮 loop 最多输出的串口日志条数

// ── 按键 ──
#define BTN_GUARD_MS 3000UL         // 上电 3 s 内不响应（避开下载模式/抖动）
#define BTN_LONG_MS 1500UL          // 长按阈值
#define BTN_DEBOUNCE_MS 25UL

// ── WiFi AP（不保存，上电恒关；密码首次上电随机生成并存入 NVS） ──
#define WIFI_SSID "ATOM-CHASSIS"
#define AP_PASS_MIN 8
#define AP_PASS_MAX 32

// ── no-reboot 补发 ──
#define NR_WINDOW_MS 60000UL
#define NR_PERIOD_MS 100UL
#define NR_MAX_FRAMES 600UL
#define NR_WAKE_GAP_MS 15000UL

// ── 定时类功能 ──
#define AP_FRESH_MS 1500UL           // 0x399 AP 状态有效窗口
#define TSL9_WINDOW_MS 12000UL       // T2 默认：AP 激活后前 12 s 内 downgrade handsOn 2/3/4→1
#define ULC_SNOOZE_MS 30000UL
#define LED_BRIGHTNESS 48
