// ─────────────────────────────────────────────────────────────
// atom-chassis-fw.ino
// M5Stack ATOM Lite (ESP32-PICO-D4) + Atomic CAN Base (CA-IS3050G)
// 单路 Chassis CAN（X179 13/14）· 500 kbps
//
// 功能（全部落在 Chassis 单路；对照 T2 v3.30.3 标准 3/Y 路由）：
//   TLSSC Restore 0x331（含 no-reboot 补发）/ TLSSC 开关位 0x3FD mux0 bit38+39（AP 门控）
//   R79 0x3FD mux1 / 视觉限速 bit49 / DMS bit43 / ULC 盲区 0x3F8 bits52-53 / Snooze bit36（AP/NOA 门控）
//   TSL9 0x399 handsOn 2/3/4→1（AP 前 12 s 窗口）+ ISA 0x399 byte1 bit5；改后计数+校验
//   Hands-Off 0x3F8 bit14；遥测 0x118 档位
//   已删除：0x370 扭矩 Nag / 0x257 车速 / 0x129 转向（T2 中属 Party CAN A，不在本路）
//
// 1.0.3 安全层：
//   统一 TX 门控、驱动安装失败自动重装、任务看门狗、deadman 自动退回 LISTEN_ONLY
//   配置快照（loop 写 cfg、CAN 任务读 gCanCfg）、Web CSRF + 仅 POST
// 1.0.4（对照 T2CAN Universal v3.30.3）：
//   门控可配置（总闸 / bus / fresh / brake / admin 五个开关，默认全开，存 NVS）
//   0x145 刹车互锁（250 ms 新鲜度，stale 源 fail-closed）；0x318 降级为"管理性保持"
//   0x39B 纠偏为 Legacy Body DAS_status 路由侦听（不再当 Autopark 解析）
//   no-reboot 补发前 5 s 快速期（1.0.7 起 40 Hz）/ 6 s 休眠唤醒 / epoch 变化重开窗
//   驱动卸载容忍 0x102（v3.26.2）、NVS 写失败保留 dirty 重试（v3.28.2）
// 1.0.5（Web/配网）：
//   默认 热点密码统一 1234578（去掉 1.0.3 起的随机生成）、热点名称可改并存 NVS
//   网页文案统一「热点密码」；密码/SSID 输入做可打印字符校验，防止破坏 stateJson
//   修正 settingsEqual 漏掉门控 5 键导致开关改动不落盘的问题
// 1.0.6（对照 T2 can_runtime.h 的运行时纪律）：
//   RX 带预算批量排空（队列 128 / 每轮上限 32），TWAI alerts 事件驱动取代 500 ms 轮询
//   独立 canSupervisorTask 区分「Tesla 正常休眠」与「CAN 任务僵死」：睡车不降级、僵死才重装
// 1.0.7（开机时序，对照 T2/P4 delay(100) 与 P4 chinaRestoreEcho）：
//   上电静默 1500 → 100 ms，首帧到达即为总线稳定证据；补发窗口从上电立即起算
//   车端 0x331 让位窗口 2000 → 100 ms；快速期 20 → 40 Hz，帧上限 600 → 800
//   武装策略（LISTEN_ONLY + 2 s 稳定观察后重装 NORMAL）不变
// 1.0.8（对照 Tesla-P4CAN-Ultra eap_anti_restart.h / service_settings.h，只搬可单测闭环的）：
//   0x331 byte0 四种覆写策略（0x1B / 0x12 / low3=3 / low3=2）+ NVS 记忆 + 网页可选
//   补发休眠门控：10 s 有界盲发、2.5 s 原厂帧新鲜、休眠后连续 2 帧唤醒确认、gate 遥测
//   RTC_NOINIT 12 次重启黑匣子（纯观测，复位原因 / 上次运行时长 / 空闲堆）
//   未验证的不做：CAN-First 快照、0x3DB 无限召唤、局部唤醒恢复、OTA 自愈、ETag/低堆熔断
//
// 交互：
//   G39 短按  → 切换 CAN 注入（写入 NVS）
//   G39 长按  → 开 / 关 WiFi AP（不保存，上电恒关）
//   侧面键    → 硬件 EN 复位（不可编程）
//   GPIO27    → SK6812：彩虹(AP) > 绿(TLSSC 成功) > 红闪(注入失败) > 蓝(WiFi) > 红常亮(待机)
// ─────────────────────────────────────────────────────────────
#include <Adafruit_NeoPixel.h>
#include "config.h"
#include "settings.h"
#include "can_link.h"
#include "features.h"
#include "web.h"

static Adafruit_NeoPixel gLed(1, PIN_LED, NEO_GRB + NEO_KHZ800);

// ── 按键状态机（G39 仅输入，按下为 LOW） ──
static bool     gBtnStable = false;
static bool     gBtnLastRaw = false;
static uint32_t gBtnRawChangeMs = 0;
static uint32_t gBtnDownMs = 0;
static bool     gBtnLongFired = false;

static void toggleInject() {
  gAutoArmPending = false;   // 用户显式操作即取消上电自动武装意图
  cfg.inject = !cfg.inject;
  cfgSync();
  gWantNormal = cfg.inject;
  if (!cfg.inject) { gTlsOwned = false; rt.owned = false; }
  else if (cfg.tlssc_restore && cfg.no_reboot) nrArmWindow(millis(), 0);
  settingsMarkDirty();
  logEvent(cfg.inject ? 1 : 0, cfg.inject ? "短按：注入 ON → INJECT ARMED" : "短按：注入 OFF → LISTEN ONLY");
}

static void toggleWifi() {
  if (gWifiOn) {
    webStop();
    WiFi.softAPdisconnect(true);
    WiFi.mode(WIFI_OFF);
    gWifiOn = false;
    logEvent(0, "长按：WiFi AP OFF");
  } else {
    WiFi.mode(WIFI_AP);
    WiFi.setSleep(false);
    if (WiFi.softAP(gApSsid, gApPass)) {
      gWifiOn = true;
      webBegin();
      logEvent(0, "长按：WiFi AP ON · 热点 %s", gApSsid);
      logEvent(0, "热点密码 %s", gApPass);
    } else {
      logEvent(2, "WiFi AP 启动失败");
    }
  }
}

static void serviceButton(uint32_t now) {
  const bool raw = (digitalRead(PIN_BUTTON) == LOW);
  if (raw != gBtnLastRaw) {
    gBtnLastRaw = raw;
    gBtnRawChangeMs = now;
  }
  if ((uint32_t)(now - gBtnRawChangeMs) < BTN_DEBOUNCE_MS) return;

  // 边沿：只在稳定电平真正翻转时进入
  if (raw != gBtnStable) {
    gBtnStable = raw;
    if (raw) {
      gBtnDownMs = now;
      gBtnLongFired = false;
      // 上电 3 s 保护期内按下：整段按住都作废（避免误触下载模式/上电抖动）
      if ((uint32_t)(now - gBootMs) < BTN_GUARD_MS) gBtnLongFired = true;
    } else {
      // 松手：没到长按阈值才算短按
      if (!gBtnLongFired && (uint32_t)(now - gBtnDownMs) < BTN_LONG_MS) toggleInject();
    }
  }
  // 按住期间：到 1.5 s 立即触发长按，后续不重复触发
  if (gBtnStable && !gBtnLongFired && (uint32_t)(now - gBtnDownMs) >= BTN_LONG_MS) {
    gBtnLongFired = true;
    toggleWifi();
  }
}

// ── 1.0.3：把 CAN 任务的 deadman 请求落到配置与 NVS ──
static void serviceDeadman() {
  if (!gForceDisarm) return;
  gForceDisarm = false;
  if (cfg.inject) {
    cfg.inject = false;
    cfgSync();
    settingsMarkDirty();
    logEvent(2, "deadman：配置已置为 LISTEN_ONLY（NVS）");
  }
}

// ── 指示灯 ──
static uint8_t gLedMode = 255;
static uint32_t gLedLastMs = 0;
static uint16_t gLedHue = 0;

static uint32_t wheel(uint16_t pos) {
  // 0..767 → R/G/B 三段
  pos = pos % 768;
  uint8_t r, g, b;
  if (pos < 256)      { r = 255 - pos;       g = pos;           b = 0; }
  else if (pos < 512) { r = 0;               g = 255 - (pos-256); b = pos - 256; }
  else                { r = pos - 512;       g = 0;             b = 255 - (pos-512); }
  return gLed.Color(r, g, b);
}

static void serviceLed(uint32_t now) {
  const bool blinkOn = ((now / 500u) & 1u) == 0u;   // 1 Hz（500 ms 亮 / 500 ms 灭）

  uint8_t mode;
  if (apActiveNow(now)) mode = 4;                                        // 彩虹
  else if (cfg.tlssc_restore && cfg.inject && rt.c331Fail) mode = 1;    // 红 1 Hz 闪
  else if (cfg.tlssc_restore && cfg.inject && rt.c331Cnt > 0) mode = 2; // 绿
  else if (gWifiOn) mode = 3;                                           // 蓝
  else mode = 0;                                                        // 红常亮

  if (mode == 4) {
    if ((uint32_t)(now - gLedLastMs) >= 20u) {
      gLedLastMs = now;
      gLedHue = (uint16_t)((gLedHue + 16) % 768);
      gLed.setPixelColor(0, wheel(gLedHue));
      gLed.show();
    }
    gLedMode = 4;
    return;
  }

  // 红闪要把"亮/灭"相位算进状态键，否则不会跟着翻转
  const uint8_t key = (mode == 1) ? (uint8_t)(1 + (blinkOn ? 0 : 0x40)) : mode;
  if (key == gLedMode) return;
  gLedMode = key;

  uint32_t c = gLed.Color(0, 0, 0);
  switch (mode) {
    case 0: c = gLed.Color(255, 0, 0); break;
    case 1: c = blinkOn ? gLed.Color(255, 0, 0) : gLed.Color(0, 0, 0); break;
    case 2: c = gLed.Color(0, 255, 0); break;
    case 3: c = gLed.Color(0, 0, 255); break;
  }
  gLed.setPixelColor(0, c);
  gLed.show();
}

// ── 开机初始化 ──
void setup() {
  Serial.begin(115200);
  pinMode(PIN_BUTTON, INPUT_PULLUP);

  gLed.begin();
  gLed.setBrightness(LED_BRIGHTNESS);
  gLed.setPixelColor(0, gLed.Color(120, 0, 0));
  gLed.show();

  gBootMs = millis();
  bootDiagRecord();   // 1.0.8：先快照上一次退出状态，再开始本次记录
  settingsLoad();
  apPassLoad();
  apSsidLoad();
  nrLoad();
  gTxMutex = xSemaphoreCreateMutex();
  (void)esp_task_wdt_init(WDT_TIMEOUT_S, true);   // 已由内核初始化时返回 INVALID_STATE，忽略

  // 上电 WiFi 恒关；一律先 LISTEN_ONLY，观察总线稳定后才允许自动武装 NORMAL
  WiFi.mode(WIFI_OFF);
  gWantNormal = false;
  gAutoArmPending = cfg.inject;
  twaiBegin(false);
  xTaskCreatePinnedToCore(canTask, "can", 8192, nullptr, 5, nullptr, 0);
  // 1.0.6：独立监督任务（同 core 0、更低优先级），不受 CAN 任务卡顿影响
  xTaskCreatePinnedToCore(canSupervisorTask, "canSup", 4096, nullptr, 3, nullptr, 0);

  // 1.0.7 P0-1：补发窗口从上电立即起算（原 gBootMs+2 s 起点把车机读配置窗口整段错过）。
  // 实际发送仍受统一 TX 门控约束：FW_BLOCK_DRIVER（未武装 LISTEN_ONLY）、
  // FW_BLOCK_BUS（3 s bus-awake）、刹车互锁与管理性保持，不会盲发。
  if (cfg.tlssc_restore && cfg.no_reboot) nrArmWindow(gBootMs, 0);
  if (cfg.ulc_snooze) snoozeArm(gBootMs);

  logEvent(0, "boot %s · Chassis 500k · inject=%d", FW_VERSION, cfg.inject ? 1 : 0);
  logEvent(0, "上电恒 LISTEN_ONLY；%s", gAutoArmPending ? "总线稳定 2 s 后自动武装" : "需短按 G39 / 网页激活注入");
  logEvent(0, "WiFi 恒关；热点 %s", gApSsid);
  logEvent(0, "热点密码 %s（默认 1234578）", gApPass);
}

void loop() {
  const uint32_t now = millis();

  serviceButton(now);
  bootDiagTick(now);     // 1.0.8：1 s 节流刷新黑匣子当前槽
  webLoop();
  logFlush();            // 串口输出从 CAN 任务挪到 loop，每轮最多 2 条
  serviceDeadman();      // deadman 降级请求 → 落配置
  settingsService(now);
  nrPersistIfDirty();
  serviceSnooze(now);
  serviceFailFlag(now);
  serviceLed(now);

  delay(2);
}
