// ─────────────────────────────────────────────────────────────
// can_link.h — TWAI 驱动（单路 Chassis，500 kbps）、发送封装、自回显过滤
// ─────────────────────────────────────────────────────────────
#pragma once
#include <driver/twai.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/semphr.h>
#include "settings.h"

// 由 features.h 提供
static void canHandleFrame(const twai_message_t &f);
static void nrTick(uint32_t now);

static bool gTwaiReady = false;
static bool gTwaiNormal = false;
static volatile bool gWantNormal = false;
static SemaphoreHandle_t gTxMutex = nullptr;

// ── 自回显过滤：TWAI 在 NORMAL 模式下会把自己发出的帧也放进 RX 队列 ──
struct EchoEntry { uint32_t id; uint8_t dlc; uint8_t d[8]; uint32_t ms; };
static EchoEntry gEcho[6];
static uint8_t gEchoIdx = 0;

static bool echoSeen(uint32_t id, const uint8_t *d, uint8_t dlc, uint32_t now) {
  for (uint8_t i = 0; i < 6; i++) {
    if (gEcho[i].id == id && gEcho[i].ms &&
        (uint32_t)(now - gEcho[i].ms) < 80u && gEcho[i].dlc == dlc &&
        memcmp(gEcho[i].d, d, dlc) == 0) return true;
  }
  return false;
}

static void echoRemember(uint32_t id, const uint8_t *d, uint8_t dlc, uint32_t now) {
  EchoEntry &e = gEcho[gEchoIdx];
  e.id = id; e.dlc = dlc; e.ms = now;
  for (uint8_t i = 0; i < 8; i++) e.d[i] = (i < dlc) ? d[i] : 0;
  gEchoIdx = (uint8_t)((gEchoIdx + 1) % 6);
}

static void twaiEnd() {
  if (!gTwaiReady) return;
  twai_stop();
  twai_driver_uninstall();
  gTwaiReady = false;
}

static void twaiBegin(bool normalMode) {
  twai_general_config_t g = TWAI_GENERAL_CONFIG_DEFAULT(
      (gpio_num_t)PIN_CAN_TX, (gpio_num_t)PIN_CAN_RX,
      normalMode ? TWAI_MODE_NORMAL : TWAI_MODE_LISTEN_ONLY);
  g.rx_queue_len = 32;
  g.tx_queue_len = 8;
  g.alerts_enabled = TWAI_ALERT_BUS_OFF | TWAI_ALERT_ERR_PASS;
  twai_timing_config_t t = TWAI_TIMING_CONFIG_500KBITS();
  twai_filter_config_t f = TWAI_FILTER_CONFIG_ACCEPT_ALL();
  if (twai_driver_install(&g, &t, &f) == ESP_OK) {
    gTwaiReady = (twai_start() == ESP_OK);
  }
  gTwaiNormal = normalMode;
}

static bool canSend(uint32_t id, const uint8_t *data, uint8_t dlc) {
  if (!gTwaiReady || !gTwaiNormal || dlc > 8) { rt.txFail++; return false; }
  twai_message_t m = {};
  m.identifier = id;
  m.extd = 0;
  m.rtr = 0;
  m.data_length_code = dlc;
  for (uint8_t i = 0; i < dlc; i++) m.data[i] = data[i];
  if (xSemaphoreTake(gTxMutex, pdMS_TO_TICKS(5)) != pdTRUE) { rt.txFail++; return false; }
  esp_err_t e = twai_transmit(&m, pdMS_TO_TICKS(3));
  xSemaphoreGive(gTxMutex);
  if (e == ESP_OK) {
    rt.txOk++;
    echoRemember(id, data, dlc, millis());
    return true;
  }
  rt.txFail++;
  return false;
}

// ── CAN 任务（core 0） ──
static void canTask(void *) {
  uint32_t lastSecMs = millis();
  uint32_t rxAcc = 0, lastTxOk = 0;
  uint32_t lastHealthMs = 0;

  for (;;) {
    if (gTwaiReady) {
      twai_message_t f;
      if (twai_receive(&f, pdMS_TO_TICKS(2)) == ESP_OK) {
        if (!f.rtr && !f.extd && f.data_length_code >= 1) {
          rxAcc++;
          rt.lastRxMs = millis();
          canHandleFrame(f);
        }
      }
    } else {
      vTaskDelay(pdMS_TO_TICKS(10));
    }

    const uint32_t now = millis();

    // 注入开关变化 → 切换 LISTEN_ONLY / NORMAL（仅在本任务内重装驱动）
    if (gTwaiReady && gWantNormal != gTwaiNormal) {
      twaiEnd();
      twaiBegin(gWantNormal);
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

    // 健康检查：错误计数 + BUS-OFF 恢复
    if (gTwaiReady && (uint32_t)(now - lastHealthMs) >= 500u) {
      lastHealthMs = now;
      twai_status_info_t st;
      if (twai_get_status_info(&st) == ESP_OK) {
        rt.errCount = (uint32_t)st.rx_error_counter + (uint32_t)st.tx_error_counter;
        if (st.state == TWAI_STATE_BUS_OFF) {
          twai_initiate_recovery();
          logEvent(2, "CAN BUS-OFF → 自动恢复");
        } else if (st.state == TWAI_STATE_STOPPED) {
          twai_start();
        }
      }
    }

    // 补发调度（no-reboot）
    if (gTwaiReady && (now - gBootMs) >= CAN_BOOT_SETTLE_MS) nrTick(now);
  }
}
