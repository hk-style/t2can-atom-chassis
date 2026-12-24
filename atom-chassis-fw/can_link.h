// ─────────────────────────────────────────────────────────────
// can_link.h — TWAI 驱动（单路 Chassis，500 kbps）、统一 TX 门控、自回显过滤
// ─────────────────────────────────────────────────────────────
#pragma once
#include <driver/twai.h>
#include <esp_task_wdt.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/semphr.h>
#include <string.h>
#include "settings.h"
#include "fw_pure.h"

// 由 features.h 提供
static void canHandleFrame(const twai_message_t &f, uint32_t rxMs);
static void nrTick(uint32_t now);

static bool gTwaiReady = false;
static bool gTwaiNormal = false;
static volatile bool gWantNormal = false;
static SemaphoreHandle_t gTxMutex = nullptr;
// 链路代次：重装驱动 / BUS-OFF 恢复时 +1，用于作废跨代重试
static volatile uint32_t gLinkEpoch = 1;

// 1.0.3：上电一律 LISTEN_ONLY 起步，总线稳定后才自动武装
static volatile bool gAutoArmPending = false;
static uint32_t gBusStableSinceMs = 0;
static uint32_t gLastInstallMs = 0;
// 1.0.3：deadman 降级（CAN 任务置标志，loop 侧落配置；此标志同时立即禁止一切发送）
static volatile bool gForceDisarm = false;
static volatile bool gDegradePending = false;

// 1.0.3：TX 门控输入（仅 CAN 任务写）
static uint32_t gOtaMs = 0, gAutoparkMs = 0;
static bool gOtaInstalling = false, gAutoparkActive = false;

// ── 自回显过滤：TWAI 在 NORMAL 模式下会把自己发出的帧也放进 RX 队列 ──
// 每次成功发送登记一条"待吞掉"指纹；收到匹配帧只吞 1 次并作废该条，
// 避免同载荷的原生帧被连续误吞。
struct EchoEntry { uint32_t id; uint8_t dlc; uint8_t d[8]; uint32_t ms; };
static EchoEntry gEcho[6];
static uint8_t gEchoIdx = 0;

static bool echoSeen(uint32_t id, const uint8_t *d, uint8_t dlc, uint32_t now) {
  for (uint8_t i = 0; i < 6; i++) {
    if (gEcho[i].id == id && gEcho[i].ms &&
        (uint32_t)(now - gEcho[i].ms) < ECHO_TTL_MS && gEcho[i].dlc == dlc &&
        memcmp(gEcho[i].d, d, dlc) == 0) {
      gEcho[i].ms = 0;                 // 一次性消费：同一指纹只吞一帧
      gEcho[i].id = 0;
      rt.echoFiltered++;
      return true;
    }
  }
  return false;
}

static void echoRemember(uint32_t id, const uint8_t *d, uint8_t dlc, uint32_t now) {
  EchoEntry &e = gEcho[gEchoIdx];
  e.id = id; e.dlc = dlc; e.ms = now ? now : 1u;
  for (uint8_t i = 0; i < 8; i++) e.d[i] = (i < dlc) ? d[i] : 0;
  gEchoIdx = (uint8_t)((gEchoIdx + 1) % 6);
}

// 总线是否在线：最近 LINK_LIVE_MS 内收到过非自发帧
static inline bool canLinkLive(uint32_t now) {
  return rt.stockRxMs != 0 && (uint32_t)(now - rt.stockRxMs) < LINK_LIVE_MS;
}

// ── 1.0.3：统一 TX 门控快照 ──
static inline FwTxGate txGateMake(uint32_t now) {
  FwTxGate g;
  g.now = now;
  g.frameRxMs = rt.stockRxMs;
  g.otaMs = gOtaMs;
  g.autoparkMs = gAutoparkMs;
  g.driverReady = gTwaiReady;
  g.driverNormal = gTwaiNormal;
  g.otaInstalling = gOtaInstalling && fwFresh(now, gOtaMs, OTA_STALE_MS);
  g.autoparkActive = gAutoparkActive && fwFresh(now, gAutoparkMs, AUTOPARK_STALE_MS);
  return g;
}

static void txBlockCount(FwBlockWhy why) {
  switch (why) {
    case FW_BLOCK_DRIVER:   rt.txBlockDriver++; break;
    case FW_BLOCK_BUS:      rt.txBlockBus++; break;
    case FW_BLOCK_FRESH:    rt.txBlockFresh++; break;
    case FW_BLOCK_OTA:      rt.txBlockOta++; break;
    case FW_BLOCK_AUTOPARK: rt.txBlockAuto++; break;
    default: break;
  }
}

static void twaiEnd() {
  if (!gTwaiReady) return;
  twai_stop();
  twai_driver_uninstall();
  gTwaiReady = false;
  gTwaiNormal = false;
  gLinkEpoch++;
  memset(gEcho, 0, sizeof(gEcho));      // 旧代次的回显指纹全部作废
}

// 返回是否安装/启动成功；失败时不声称自己是 NORMAL，由 canTask 定期重装
static bool twaiBegin(bool normalMode) {
  twai_general_config_t g = TWAI_GENERAL_CONFIG_DEFAULT(
      (gpio_num_t)PIN_CAN_TX, (gpio_num_t)PIN_CAN_RX,
      normalMode ? TWAI_MODE_NORMAL : TWAI_MODE_LISTEN_ONLY);
  g.rx_queue_len = 32;
  g.tx_queue_len = 8;
  g.alerts_enabled = TWAI_ALERT_BUS_OFF | TWAI_ALERT_ERR_PASS;
  twai_timing_config_t t = TWAI_TIMING_CONFIG_500KBITS();
  twai_filter_config_t f = TWAI_FILTER_CONFIG_ACCEPT_ALL();
  const esp_err_t inst = twai_driver_install(&g, &t, &f);
  if (inst == ESP_OK) gTwaiReady = (twai_start() == ESP_OK);
  else gTwaiReady = false;
  gTwaiNormal = gTwaiReady ? normalMode : false;
  gLinkEpoch++;
  memset(gEcho, 0, sizeof(gEcho));
  if (gTwaiReady) return true;
  rt.installFail++;
  logEvent(2, "TWAI 安装/启动失败 err=%d → %lu ms 后重试", (int)inst,
           (unsigned long)TWAI_REINSTALL_MS);
  return false;
}

// ── 1.0.3：所有发送的唯一出口 ──
// ECHO = 收到原帧后 25 ms 内回显；REPLAY = no-reboot 补发（只要求 3 s 内总线在线）
static bool canSend(uint32_t id, const uint8_t *data, uint8_t dlc,
                    FwTxClass cls = FW_TX_ECHO) {
  if (!gTwaiReady || !gTwaiNormal || dlc > 8) { rt.txFail++; return false; }
  if (gForceDisarm) { rt.txFail++; return false; }   // deadman 已触发，立即静默

  const uint32_t now = millis();
  const FwTxGate gate = txGateMake(now);
  const FwBlockWhy why = fwTxBlockReason(&gate, cls, TX_FRESH_MS, LINK_LIVE_MS,
                                        OTA_COOLDOWN_MS, AUTOPARK_COOLDOWN_MS);
  if (why != FW_BLOCK_NONE) {
    txBlockCount(why);
    rt.txFail++;
    return false;
  }

  twai_message_t m = {};
  m.identifier = id;
  m.extd = 0;
  m.rtr = 0;
  m.data_length_code = dlc;
  for (uint8_t i = 0; i < dlc; i++) m.data[i] = data[i];
  if (xSemaphoreTake(gTxMutex, pdMS_TO_TICKS(5)) != pdTRUE) { rt.txFail++; return false; }
  const uint32_t epoch = gLinkEpoch;
  static const uint8_t kWaitMs[CAN_TX_ATTEMPT_WAITS] = {5, 15, 30};   // 有界重试
  esp_err_t e = ESP_FAIL;
  for (uint8_t a = 0; a < CAN_TX_ATTEMPT_WAITS; a++) {
    if (!gTwaiReady || !gTwaiNormal || gLinkEpoch != epoch || gForceDisarm) break;
    e = twai_transmit(&m, pdMS_TO_TICKS(kWaitMs[a]));
    if (e == ESP_OK) break;
    if (a + 1 < CAN_TX_ATTEMPT_WAITS) {
      if (gLinkEpoch != epoch) break;
      twai_clear_transmit_queue();   // 队列堵住：清空后下一档等待再试
      rt.txRetry++;
    }
  }
  if (e == ESP_OK) {
    rt.txOk++;
    echoRemember(id, data, dlc, millis());   // 登记收进 mutex 内，不留在锁外
  }
  xSemaphoreGive(gTxMutex);
  if (e == ESP_OK) return true;
  rt.txRetryFail++;
  rt.txFail++;
  return false;
}

static void runtimeDegrade(const char *why) {
  gForceDisarm = true;
  gDegradePending = true;
  gAutoArmPending = false;
  gWantNormal = false;
  rt.deadmanTrips++;
  logEvent(2, "deadman：%s → 自动退回 LISTEN_ONLY", why);
}

// ── CAN 任务（core 0） ──
static void canTask(void *) {
  if (esp_task_wdt_add(NULL) == ESP_OK) logEvent(0, "任务看门狗已注册（%d s）", WDT_TIMEOUT_S);
  else logEvent(1, "任务看门狗注册失败（可能已由内核注册）");

  uint32_t lastSecMs = millis();
  uint32_t rxAcc = 0, lastTxOk = 0;
  uint32_t lastHealthMs = 0;

  for (;;) {
    esp_task_wdt_reset();
    cfgSync();   // 每轮把 loop 侧 cfg 同步到 CAN 任务快照

    if (gTwaiReady) {
      twai_message_t f;
      if (twai_receive(&f, pdMS_TO_TICKS(2)) == ESP_OK) {
        const uint32_t rxMs = millis();   // 每帧 rx_ms：自出队时刻起算
        if (!f.rtr && !f.extd && f.data_length_code >= 1) {
          rxAcc++;
          rt.lastRxMs = rxMs;
          canHandleFrame(f, rxMs);
        }
      }
    } else {
      vTaskDelay(pdMS_TO_TICKS(10));
    }

    const uint32_t now = millis();

    // 驱动安装失败 → 定期重装（1.0.2 会在此永久卡死）
    if (!gTwaiReady && (uint32_t)(now - gLastInstallMs) >= TWAI_REINSTALL_MS) {
      gLastInstallMs = now;
      if (twaiBegin(gWantNormal)) gDegradePending = false;
    }

    // 上电恢复注入意图：等总线稳定 BOOT_ARM_STABLE_MS 后才转 NORMAL
    if (gAutoArmPending && canLinkLive(now)) {
      if (gBusStableSinceMs == 0) gBusStableSinceMs = now;
      if ((uint32_t)(now - gBootMs) >= CAN_BOOT_SETTLE_MS &&
          (uint32_t)(now - gBusStableSinceMs) >= BOOT_ARM_STABLE_MS) {
        gAutoArmPending = false;
        gWantNormal = true;
        logEvent(1, "总线稳定 %lu s → 自动武装 NORMAL", (unsigned long)(BOOT_ARM_STABLE_MS / 1000));
      }
    } else if (!canLinkLive(now)) {
      gBusStableSinceMs = 0;
    }

    // 模式切换重装：正常要求总线在线；deadman 降级允许离线立即退回
    if (gTwaiReady && gWantNormal != gTwaiNormal && (canLinkLive(now) || gDegradePending)) {
      twaiEnd();
      twaiBegin(gWantNormal);
      gDegradePending = false;
    }

    // 1 s 统计
    if ((uint32_t)(now - lastSecMs) >= 1000u) {
      rt.rxRate = rxAcc;
      const uint32_t total = rt.txOk;
      rt.txRate = (uint32_t)(total - lastTxOk);
      lastTxOk = total;
      rxAcc = 0;
      lastSecMs = now;
    }

    // 健康检查：错误计数 + 队列水位 + BUS-OFF 恢复 + deadman
    if (gTwaiReady && (uint32_t)(now - lastHealthMs) >= 500u) {
      lastHealthMs = now;
      twai_status_info_t st;
      if (twai_get_status_info(&st) == ESP_OK) {
        rt.errCount = (uint32_t)st.rx_error_counter + (uint32_t)st.tx_error_counter;
        if (st.msgs_to_rx >= RX_QUEUE_HIGH_WATER) rt.rxQueueHigh++;
        if (st.state == TWAI_STATE_BUS_OFF) {
          gLinkEpoch++;                        // 作废在途重试与回显指纹
          twai_clear_transmit_queue();
          twai_initiate_recovery();
          memset(gEcho, 0, sizeof(gEcho));
          logEvent(2, "CAN BUS-OFF → 自动恢复");
        } else if (st.state == TWAI_STATE_STOPPED) {
          twai_start();
        }
      }
      if (gCanCfg.inject && gTwaiNormal) {
        const bool idle = rt.stockRxMs == 0 ||
                          (uint32_t)(now - rt.stockRxMs) >= DEADMAN_IDLE_MS;
        if (idle) runtimeDegrade("连续 8 s 无非自发帧");
        else if (rt.errCount > DEADMAN_ERR_LIMIT) runtimeDegrade("错误计数持续超阈值");
      }
    }

    // 补发调度（no-reboot）
    if (gTwaiReady && (now - gBootMs) >= CAN_BOOT_SETTLE_MS) nrTick(now);
  }
}
