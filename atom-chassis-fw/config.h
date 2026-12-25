// ─────────────────────────────────────────────────────────────
// config.h — ATOM Lite (ESP32-PICO-D4) + Atomic CAN Base (CA-IS3050G)
// Chassis CAN 单路固件：X179 13/14（老款 Model 3/Y，SOP6–SOP9）
// ─────────────────────────────────────────────────────────────
#pragma once

#define FW_VERSION "1.0.8-chassis"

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
// 1.0.7 P0-1：1500 ms 固定静默是软件凭空加的、无硬件依据（CA-IS3050G 上电稳定是 µs/ms 级）。
// 对齐 T2/P4 的 delay(100)「CAN startup is not held here」，只保留 100 ms 覆盖收发器上电；
// 真正的总线稳定证据是「首帧到达」，而不是固定延时。
#define CAN_BOOT_SETTLE_MS 100UL    // 上电后仅等收发器电平稳定，不阻塞 CAN 启动
// 1.0.7 P0-3：0x331 约 1 Hz，原 2000 ms 让位窗口等于「只要车在发就永远不补发」，方向反了。
// 对齐 P4 service_settings.h chinaRestoreEcho 的 (millis()-ms)<=100u，只避让车端帧本身。
#define CAN_STOCK_FRESH_MS 100UL    // 车端 0x331 后 100 ms 内避让，之后立即允许补发
#define CAN_STOCK_STALE_MS 3000UL   // 判定总线"安静"的超时

// ── 1.0.3 统一 TX 门控 / 1.0.4 可配置开关与语义纠偏 ──
#define TX_FRESH_MS 25UL             // ECHO 类发送：本帧 rx_ms 必须在此窗口内
#define ADMIN_HOLD_COOLDOWN_MS 3000UL // 0x318 状态清零后仍静默 3 s
#define ADMIN_HOLD_STALE_MS 30000UL  // 0x318 帧消失 30 s 后自动释放（防止永久停发）
#define BRAKE_FRESH_MS 250UL         // 0x145 / 0x39D 刹车新鲜度（v3.29.1）
#define BRAKE_STALE_MS 1500UL        // 刹车源诊断显示用的过期阈值
#define ECHO_TTL_MS 250UL           // 自回显指纹寿命，覆盖 RX_QUEUE_LEN=128 的最坏排队延迟

// ── 1.0.6：RX 批量排空 / TWAI alerts 事件驱动 / 独立 CAN 任务监督 ──
// TWAI 不提供入队时间戳，故同批帧共用「排空批次起点」作为保守 rx_ms；
// 队列长度 × 帧间隔决定最坏排队延迟，由 RX_DRAIN_BUDGET 与 TX_FRESH_MS 共同约束。
#define RX_QUEUE_LEN 128U           // TWAI RX 队列（1.0.5 为 32）
#define RX_DRAIN_BUDGET 32U        // 每轮最多排空帧数：有界，防止独占 CAN 任务
#define RX_QUEUE_HIGH_WATER 96U    // 128 队列的 75% 水位
#define ALERT_DRAIN_BUDGET 16U     // 每轮最多读取的告警条数
#define SUP_TICK_MS 100UL          // 独立监督任务周期
#define SUP_HEARTBEAT_TIMEOUT_MS 3000UL  // CAN 任务心跳超时（对齐 T2 RECOVERY_TASK_HEARTBEAT_TIMEOUT_MS）
#define SUP_SLEEP_QUIET_MS 5000UL        // 见过会话后总线安静这么久判为 Tesla sleep（对齐 T2 RECOVERY_SLEEP_QUIET_MS）

// ── 1.0.3：可用性与自恢复 ──
#define BOOT_ARM_STABLE_MS 2000UL   // 上电自动恢复注入前，要求总线稳定观察 2 s
#define TWAI_REINSTALL_MS 1000UL    // 驱动安装失败后的重装间隔
// 1.0.6 起不再以「无帧时长」直接降级：车正常休眠与任务僵死由独立监督任务区分
#define DEADMAN_ERR_LIMIT 96UL      // 错误计数持续超此值 → 退回 LISTEN_ONLY
#define WDT_TIMEOUT_S 5             // 任务看门狗超时（秒）
#define LOG_FLUSH_MAX 2             // 每轮 loop 最多输出的串口日志条数

// ── 按键 ──
#define BTN_GUARD_MS 3000UL         // 上电 3 s 内不响应（避开下载模式/抖动）
#define BTN_LONG_MS 1500UL          // 长按阈值
#define BTN_DEBOUNCE_MS 25UL

// ── 1.0.5 WiFi AP（上电恒关；默认密码/热点名称存 NVS，可在网页修改） ──
#define WIFI_SSID_DEFAULT "ATOM-CHASSIS"
#define AP_PASS_DEFAULT   "1234578"
#define WIFI_SSID_MAX 32             // ESP32 softAP SSID 上限（字节）
#define AP_PASS_MIN 8
#define AP_PASS_MAX 32

// ── no-reboot 补发（1.0.4 对齐 tlssc_replay.h） ──
#define NR_WINDOW_MS 60000UL
#define NR_PERIOD_MS 100UL          // 稳定期 10 Hz
#define NR_FAST_MS 5000UL           // 开窗后前 5 s 快速补发
// 1.0.7 P0-3：20 Hz → 40 Hz，让补丁帧在车机读配置的瞬间更可能已在总线上；
// 5 s × 40 Hz = 200 帧 + 55 s × 10 Hz = 550 帧 = 750 帧，故上限同步 600 → 800，
// 否则 60 s 窗口尾段会被 nrBurst 提前截断。
#define NR_FAST_PERIOD_MS 25UL      // 快速期 40 Hz
#define NR_MAX_FRAMES 800UL
#define NR_WAKE_GAP_MS 6000UL       // 0x331 消失 >6 s 重现（休眠唤醒）→ 重开窗
#define NR_BUS_GAP_MS 6000UL        // 任意 CAN B 帧静默 >6 s 后恢复 → 重开窗

// ── 1.0.8：0x331 补发门控（对照 Tesla-P4CAN-Ultra eap_anti_restart.h / service_settings.h） ──
// 全部为纯逻辑，可在 host 单测里闭环验证；不引入任何需要实车抓包确认的新帧。
#define TLSSC_MODE_COUNT 4U         // 0x1B / 0x12 / low3=3 / low3=2（Ultra ChinaRestoreMode）
#define NR_BOOT_BLIND_MS 10000UL    // 未见过原厂 0x331 前的盲发上限（Ultra EAP_NR_BOOT_BLIND_MS）
#define NR_STOCK_FRESH_MS 2500UL    // 原厂 0x331 新鲜窗口（Ultra EAP_NR_STOCK_FRESH_MS）
#define NR_WAKE_CONFIRM_MS 2500UL   // 休眠后连续确认帧的时间窗
#define NR_WAKE_CONFIRM_FRAMES 2U   // 需连续 2 帧原厂 0x331 才认定车辆真正唤醒

// ── 1.0.8：重启黑匣子（纯观测，RTC_NOINIT，不影响任何 TX 路径） ──
#define BOOT_DIAG_CAP 12U
#define BOOT_DIAG_MAGIC 0x41433138u   // "AC18"

// ── 定时类功能 ──
#define AP_FRESH_MS 1500UL           // 0x399 AP 状态有效窗口
#define TSL9_WINDOW_MS 12000UL       // T2 默认：AP 激活后前 12 s 内 downgrade handsOn 2/3/4→1
#define ULC_SNOOZE_MS 30000UL
#define LED_BRIGHTNESS 48
