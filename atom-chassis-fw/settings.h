// ─────────────────────────────────────────────────────────────
// settings.h — 配置结构、NVS 持久化、运行期状态、事件日志
// 仅 loop 任务写 NVS（CAN 任务只读 cfg 并置 dirty 标志）
// ─────────────────────────────────────────────────────────────
#pragma once
#include <Arduino.h>
#include <Preferences.h>
#include "config.h"

struct Settings {
  bool inject           = true;   // 总注入（LISTEN ONLY / INJECT ARMED）
  bool tlssc_restore    = false;  // 0x331 低 6 位 → 0x1B
  bool no_reboot        = false;  // NVS 缓存 + 上电 60 s @10Hz 补发
  bool tlssc_bit38      = false;  // 0x3FD mux0 bit38 + bit39
  bool r79              = false;  // 0x3FD mux1 clear bit19 / set bit47
  bool r79_bit18_clear  = false;  // clear bit18 (SmartSummonOnly)
  bool vision_speed     = false;  // clear bit49 (0x3FD mux1)
  bool dms_off          = false;  // clear bit43 (DMS enable)
  bool nag              = false;  // 0x370 扭矩回显
  bool tsl9             = false;  // 0x399 handsOn 字段 → 1
  bool isa              = false;  // 0x399 byte1 bit5
  bool handsoff         = false;  // 0x3F8 bit14
  uint8_t ulc           = 0;      // 0 STOCK / 1 STD / 2 AGGR / 3 MAD MAX
  bool ulc_snooze       = false;  // 0x3FD mux1 bit36（30 s 自动结束）
  float nag_torque_min  = 1.80f;
  float nag_torque_max  = 2.60f;
  float nag_wait_min    = 0.90f;
  float nag_wait_max    = 3.00f;
  float nag_refractory  = 0.60f;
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
  volatile float speedKph = 0, steerDeg = 0;
  volatile uint32_t speedMs = 0, steerMs = 0;
  volatile char gear = '?';
  volatile uint32_t c331Cnt = 0, c331Raw = 0, c331OkMs = 0;
  volatile bool c331Fail = false;
  volatile uint32_t c38 = 0, c38Clr = 0;
  volatile bool owned = false;
  volatile uint32_t c399 = 0, c3f8 = 0, c3fd1 = 0;
  volatile uint32_t nagEcho = 0;
  volatile float nagNow = 0;
  volatile uint8_t nagLvl = 0;
  volatile uint16_t nagStockRaw = 2050;
  volatile uint32_t lastRxMs = 0;
  volatile uint32_t nrSent = 0;
  volatile uint32_t burstAtMs = 0;   // 最近一次手动/自动开窗时间
};

extern Settings cfg;
extern Runtime rt;
extern uint32_t gBootMs;
extern bool gWifiOn;
extern bool gPersistDirty;
extern uint32_t gPersistDueMs;

// ── 事件日志（最多 8 条，环形） ──
#define LOG_CAP 8
extern EventLog gLogs[LOG_CAP];
extern portMUX_TYPE gLogMux;
extern uint8_t gLogHead;
extern uint8_t gLogCount;

void logEvent(uint8_t sev, const char *fmt, ...);

// ── NVS ──
void settingsLoad();
void settingsSaveNow();
void settingsApplyDefaults();
void settingsFactoryReset();
void settingsMarkDirty();
void settingsService(uint32_t now);
