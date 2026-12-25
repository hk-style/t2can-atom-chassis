// ─────────────────────────────────────────────────────────────
// settings.h — 配置结构、NVS 持久化、运行期状态、事件日志
// 仅 loop 任务写 cfg / NVS；CAN 任务只读 cfg 的快照 gCanCfg
// ─────────────────────────────────────────────────────────────
#pragma once
#include <Arduino.h>
#include <Preferences.h>
#include "config.h"

struct Settings {
  bool inject           = false;  // 总注入：默认 LISTEN_ONLY，需短按 G39 或网页显式激活
  bool tlssc_restore    = false;  // 0x331 低 6 位 → 0x1B
  bool no_reboot        = false;  // NVS 缓存 + 上电 60 s @10Hz 补发
  uint8_t tlssc_mode    = 0;      // 1.0.8：0x331 byte0 覆写策略 0..3（默认 0x1B）
  bool tlssc_bit38      = false;  // 0x3FD mux0 bit38 + bit39
  bool r79              = false;  // 0x3FD mux1 clear bit19 / set bit47
  bool r79_bit18_clear  = false;  // clear bit18 (SmartSummonOnly)
  bool vision_speed     = false;  // clear bit49 (0x3FD mux1)
  bool dms_off          = false;  // clear bit43 (DMS enable)
  bool tsl9             = false;  // 0x399 handsOn 2/3/4→1（前 12 s 窗口 / 可切 V8.2）
  bool tsl9_12s         = true;   // TSL9 只在 AP 激活后前 12 s 窗口内改写（T2 默认）
  bool tsl9_v82         = false;  // false=Extended 2/3/4→1；true=V8.2 仅 4→1
  bool isa              = false;  // 0x399 byte1 bit5
  bool handsoff         = false;  // 0x3F8 bit14
  uint8_t ulc           = 0;      // 0 STOCK / 1 STD / 2 AGGR / 3 MAD MAX
  bool ulc_snooze       = false;  // 0x3FD mux1 bit36（NOA 门控，30 s 自动结束）
  // 1.0.4：门控开关（默认全开；driver 闸是硬件底线，不提供开关）
  bool gate_enable      = true;   // 总闸：false → 全线静默（仍可收帧）
  bool gate_bus         = true;   // 3 s bus-awake
  bool gate_fresh       = true;   // ECHO 帧 25 ms 新鲜度
  bool gate_brake       = true;   // 0x145 / 0x39D 刹车互锁
  bool gate_admin       = true;   // 0x318 管理性保持
};

struct EventLog {
  uint32_t ms;
  uint8_t sev;       // 0 info / 1 warn / 2 bad
  char msg[64];
};

struct Runtime {
  volatile uint32_t rxRate = 0, txRate = 0;
  volatile uint32_t errCount = 0;
  volatile uint32_t txOk = 0, txFail = 0;
  volatile uint32_t apState = 0, apMs = 0;
  volatile uint8_t dasHands = 0;
  volatile char gear = '?';
  volatile uint32_t c331Cnt = 0, c331Raw = 0, c331OkMs = 0;
  volatile bool c331Fail = false;
  volatile uint32_t c38 = 0, c38Clr = 0;
  volatile bool owned = false;
  volatile uint32_t c399 = 0, c399Rx = 0, c399Ho = 0, c399Isa = 0;
  volatile uint32_t c3f8 = 0, c3fd1 = 0;
  volatile uint32_t txRetry = 0, txRetryFail = 0, echoFiltered = 0;
  volatile uint32_t stockRxMs = 0;    // 最近一次"非自发"帧时间（总线在线判定）
  // 能力侦听：各 ID 累计收到的非自发帧数（只增计数，不参与逻辑）
  volatile uint32_t seen331 = 0, seen399 = 0, seen3fd = 0, seen3f8 = 0, seen118 = 0;
  volatile uint32_t seen370 = 0, seen39b = 0, seen257 = 0, seen129 = 0, seen318 = 0;
  volatile uint32_t seen145 = 0, seen39d = 0;   // 1.0.4 刹车源能力侦听
  volatile uint32_t nrWrites = 0;     // 0x331 缓存落盘次数（每上电最多 1 次）
  volatile uint32_t lastRxMs = 0;
  volatile uint32_t nrSent = 0;
  volatile uint32_t burstAtMs = 0;   // 最近一次手动/自动开窗时间
  // 1.0.3：TX 门控拦截原因、链路健康；1.0.4 改语义 + 增刹车/总闸
  volatile uint32_t txBlockDriver = 0, txBlockBus = 0, txBlockFresh = 0;
  volatile uint32_t txBlockBrake = 0, txBlockAdmin = 0, txBlockDisabled = 0;
  volatile uint32_t rxQueueHigh = 0, installFail = 0, deadmanTrips = 0;
  volatile bool adminHold = false;        // 0x318 管理性保持（原 otaInstalling）
  volatile bool brakeBlocking = false;    // 任一已观察刹车源 applied / invalid / stale
  volatile uint8_t brakeSource = 0;       // 0 无 / 1 0x145 / 2 0x39D
  // 1.0.6：批量排空 / alerts 事件驱动 / 独立 CAN 任务监督
  volatile uint32_t rxDrainMax = 0;      // 单轮最大排空帧数（可观测）
  volatile uint32_t rxQueueFull = 0;     // TWAI_ALERT_RX_QUEUE_FULL 次数
  volatile uint32_t txAlertFail = 0;     // TWAI_ALERT_TX_FAILED 次数
  volatile uint32_t busErrAlerts = 0;    // TWAI_ALERT_BUS_ERROR 次数
  volatile uint32_t busOffRecover = 0;   // alerts 驱动的 BUS-OFF 恢复次数
  volatile uint32_t supHbTimeouts = 0;   // 监督任务判定的 CAN 任务僵死次数
  volatile uint32_t sleepEpisodes = 0;   // 判为 Tesla sleep 的次数
  volatile uint8_t supState = 0;         // FwSupState: 0 ACTIVE / 1 SLEEP / 2 WEDGED
  // 1.0.8：0x331 补发门控 / 策略 / 重启黑匣子
  volatile uint8_t nrGate = 0;           // FwNrGate: 0 off / 1 stock / 2 boot_prime / 3 sleep_blocked
  volatile bool nrWakePending = false;   // 休眠后等待连续原厂帧确认
  volatile uint32_t bootCount = 0;       // RTC_NOINIT 记录的累计启动次数
  volatile uint8_t lastResetReason = 0;  // 上一次退出时的复位原因
  volatile uint32_t lastUptimeMs = 0;    // 上一次运行了多久
  volatile uint32_t lastFreeHeap = 0;    // 上一次退出时的空闲堆
};

extern Settings cfg;        // 仅 loop 任务写
extern Settings gCanCfg;    // 1.0.3：CAN 任务专用快照，只在 cfgSync() 内被写
extern Runtime rt;
extern portMUX_TYPE gCfgMux;
extern uint32_t gBootMs;
extern bool gWifiOn;
extern bool gPersistDirty;
extern uint32_t gPersistDueMs;
extern char gApPass[AP_PASS_MAX + 1];
extern char gApSsid[WIFI_SSID_MAX + 1];   // 1.0.5：可改热点名称

// ── 事件日志（最多 8 条，环形） ──
#define LOG_CAP 8
extern EventLog gLogs[LOG_CAP];
extern portMUX_TYPE gLogMux;
extern uint8_t gLogHead;
extern uint8_t gLogCount;

void logEvent(uint8_t sev, const char *fmt, ...);
void logFlush();   // 只在 loop 任务里调用：每轮最多 LOG_FLUSH_MAX 条，避免 115200 阻塞

// ── NVS ──
void settingsLoad();
void settingsSaveNow();
void settingsApplyDefaults();
void settingsFactoryReset();
void settingsMarkDirty();
void settingsService(uint32_t now);
void cfgSync();          // 在 gCfgMux 下把 cfg 原子拷贝到 gCanCfg
void apPassLoad();       // 1.0.5：读 NVS apkey；无有效值/旧版随机值 → 默认 1234578 并落盘
bool apPassSet(const char *pass);
void apSsidLoad();       // 1.0.5：读 NVS apssid；无有效值 → 默认 ATOM-CHASSIS 并落盘
bool apSsidSet(const char *ssid);

// ── 1.0.8：重启黑匣子（RTC_NOINIT，纯观测；不影响任何 TX 路径） ──
void bootDiagRecord();     // setup 里调用一次：记录本次复位原因，快照上一条供网页显示
uint32_t bootDiagCount();  // 累计启动次数（magic 不匹配时从 0 起）
void bootDiagTick(uint32_t now);  // loop 里 1 s 节流，刷新当前槽的运行时长 / 空闲堆
