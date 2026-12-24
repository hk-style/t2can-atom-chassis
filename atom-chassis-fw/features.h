// ─────────────────────────────────────────────────────────────
// features.h — Chassis CAN 单路上可闭环的全部注入逻辑
//
//   0x331 DAS_autopilotConfig  → TLSSC Restore（低 6 位 → 0x1B）+ no-reboot 补发
//   0x3FD mux0                 → TLSSC 开关位（bit38 + bit39）
//   0x3FD mux1                 → R79（clear bit19 / set bit47）、bit18、bit49 视觉限速、
//                                 bit43 DMS、bit36 ULC Snooze
//   0x3F8                      → ULC 盲区强度（bits 52..53）、bit14 Hands-Off
//   0x370                      → Nag Killer（扭矩回显 + handsOn=1 + 校验和）
//   0x399                      → TSL9 免握（handsOn 字段=1）、ISA 提示音（byte1 bit5）
//   0x257 / 0x129 / 0x118      → 只读遥测（车速 / 转向角 / 档位）
// ─────────────────────────────────────────────────────────────
#pragma once
#include "settings.h"
#include "can_link.h"

// ── 位操作（Tesla 帧内位序：字节内 LSB 为 bit0） ──
static inline bool fxGetBit(const uint8_t *d, int bit) {
  return ((d[bit >> 3] >> (bit & 7)) & 1u) != 0;
}
static inline void fxSetBit(uint8_t *d, int bit, bool v) {
  if (v) d[bit >> 3] |= (uint8_t)(1u << (bit & 7));
  else   d[bit >> 3] &= (uint8_t)~(1u << (bit & 7));
}

static inline bool apActiveNow(uint32_t now) {
  return rt.apState >= 3u && rt.apState <= 6u && rt.apMs != 0 &&
         (uint32_t)(now - rt.apMs) < 1500u;
}

// ═════════════════════════════════════════════════════════════
// 0x331 — TLSSC Restore + no-reboot 缓存
// ═════════════════════════════════════════════════════════════
static portMUX_TYPE gNrMux = portMUX_INITIALIZER_UNLOCKED;
static uint8_t  nrFrame[8] = {};
static uint8_t  nrLen = 0;
static bool     nrValid = false;
static bool     nrDirty = false;       // 待 loop 任务落盘
static uint32_t nrWinStartMs = 0, nrWinEndMs = 0;
static uint32_t nrLastStockMs = 0, nrLastTxMs = 0;
static uint32_t nrBurst = 0;

void nrLoad() {
  Preferences p;
  if (!p.begin("atomch", true)) return;
  String hex = p.getString("c331", "");
  p.end();
  if (hex.length() != 16) return;
  uint8_t buf[8];
  for (uint8_t i = 0; i < 8; i++) {
    char hi = hex[i * 2], lo = hex[i * 2 + 1];
    auto nib = [](char c) -> int {
      if (c >= '0' && c <= '9') return c - '0';
      if (c >= 'a' && c <= 'f') return c - 'a' + 10;
      if (c >= 'A' && c <= 'F') return c - 'A' + 10;
      return -1;
    };
    int a = nib(hi), b = nib(lo);
    if (a < 0 || b < 0) return;
    buf[i] = (uint8_t)((a << 4) | b);
  }
  // 只接受已经是 SELF_DRIVING 形状的缓存（低 6 位 == 0x1B）
  if ((buf[0] & 0x3Fu) != 0x1Bu) return;
  memcpy(nrFrame, buf, 8);
  nrLen = 8;
  nrValid = true;
}

void nrPersistIfDirty() {
  if (!nrDirty || !nrValid) return;
  uint8_t buf[8];
  portENTER_CRITICAL(&gNrMux);
  memcpy(buf, nrFrame, 8);
  portEXIT_CRITICAL(&gNrMux);
  char hex[17];
  for (uint8_t i = 0; i < 8; i++) snprintf(hex + i * 2, 3, "%02X", buf[i]);
  hex[16] = '\0';
  Preferences p;
  if (p.begin("atomch", false)) {
    p.putString("c331", hex);
    p.end();
  }
  nrDirty = false;
}

void nrArmWindow(uint32_t now, uint32_t delayMs) {
  nrWinStartMs = now + delayMs;
  nrWinEndMs = nrWinStartMs + NR_WINDOW_MS;
  nrBurst = 0;
  nrLastTxMs = 0;
  rt.burstAtMs = now;
}

float nrLeftSec(uint32_t now) {
  if (nrWinEndMs == 0) return 0.0f;
  if ((int32_t)(nrWinEndMs - now) <= 0) return 0.0f;
  return (float)(nrWinEndMs - now) / 1000.0f;
}

static void nrTick(uint32_t now) {
  if (!cfg.inject || !cfg.tlssc_restore || !cfg.no_reboot) return;
  if (!nrValid) return;
  if (nrWinEndMs == 0 || (int32_t)(now - nrWinEndMs) >= 0) return;
  if ((int32_t)(now - nrWinStartMs) < 0) return;
  if (nrLastStockMs && (uint32_t)(now - nrLastStockMs) < CAN_STOCK_FRESH_MS) return;  // 车自己在发 → 让位
  if ((uint32_t)(now - nrLastTxMs) < NR_PERIOD_MS) return;
  if (nrBurst >= NR_MAX_FRAMES) return;

  uint8_t buf[8];
  uint8_t n;
  portENTER_CRITICAL(&gNrMux);
  memcpy(buf, nrFrame, 8);
  n = nrLen;
  portEXIT_CRITICAL(&gNrMux);

  nrLastTxMs = now;
  nrBurst++;
  if (canSend(0x331, buf, n)) rt.nrSent++;
}

static void handle331(const twai_message_t &f, uint32_t now) {
  if (f.data_length_code < 1) return;
  const uint8_t n = f.data_length_code > 8 ? 8 : f.data_length_code;
  uint8_t patched[8] = {};
  memcpy(patched, f.data, n);
  const uint8_t p0 = (uint8_t)((f.data[0] & 0xC0u) | 0x1Bu);
  patched[0] = p0;
  rt.c331Raw = f.data[0];

  // 休眠唤醒：0x331 消失 >15 s 后重现 → 车机 MCU 重读配置，重新开窗
  if (nrLastStockMs && (uint32_t)(now - nrLastStockMs) >= NR_WAKE_GAP_MS) {
    if (cfg.inject && cfg.tlssc_restore && cfg.no_reboot) {
      nrArmWindow(now, 0);
      logEvent(1, "0x331 重现（休眠唤醒）→ 重开 60 s 补发窗口");
    }
  }
  nrLastStockMs = now;

  // 缓存补丁后载荷（供 no-reboot 补发）
  bool changed = false;
  portENTER_CRITICAL(&gNrMux);
  if (!nrValid || nrLen != n) changed = true;
  else if (memcmp(nrFrame, patched, n) != 0) changed = true;
  if (changed) {
    memcpy(nrFrame, patched, n);
    nrLen = n;
    nrValid = true;
  }
  portEXIT_CRITICAL(&gNrMux);
  if (changed) nrDirty = true;   // 由 loop 任务写 NVS

  if (!cfg.inject || !cfg.tlssc_restore) return;
  if (p0 == f.data[0]) { rt.c331OkMs = now; return; }
  if (canSend(0x331, patched, n)) {
    rt.c331Cnt++;
    rt.c331OkMs = now;
  }
}

// ═════════════════════════════════════════════════════════════
// 0x3FD — mux0 TLSSC 开关位 / mux1 R79 + 视觉限速 + DMS + Snooze
// ═════════════════════════════════════════════════════════════
static bool gTlsOwned = false;        // 已把 bit38/39 置 1（退出时要补发清零帧）
static uint32_t gSnoozeUntilMs = 0;

static void handle3FD(const twai_message_t &f, uint32_t now) {
  if (f.data_length_code < 8) return;
  const uint8_t mux = f.data[0] & 0x07u;

  if (mux == 0) {
    const bool want = cfg.inject && cfg.tlssc_bit38 && apActiveNow(now);
    uint8_t out[8];
    memcpy(out, f.data, 8);
    if (want) {
      const bool need = !fxGetBit(out, 38) || !fxGetBit(out, 39);
      fxSetBit(out, 38, true);
      fxSetBit(out, 39, true);
      gTlsOwned = true;
      if (need && canSend(0x3FD, out, 8)) rt.c38++;
    } else if (gTlsOwned) {
      if (cfg.inject) {
        fxSetBit(out, 38, false);
        fxSetBit(out, 39, false);
        if (canSend(0x3FD, out, 8)) rt.c38Clr++;
      }
      gTlsOwned = false;
    }
    rt.owned = gTlsOwned;
    return;
  }

  if (mux == 1) {
    uint8_t out[8];
    memcpy(out, f.data, 8);
    if (cfg.inject) {
      if (cfg.r79) {
        if (cfg.r79_bit18_clear) fxSetBit(out, 18, false);  // SmartSummonOnly = 0
        fxSetBit(out, 19, false);                           // UI_applyEceR79 = 0
        fxSetBit(out, 47, true);                            // UI_hardCoreSummon = 1
      }
      if (cfg.dms_off) fxSetBit(out, 43, false);            // DMS enable = 0
      if (cfg.vision_speed && apActiveNow(now)) fxSetBit(out, 49, false);
      if (cfg.ulc_snooze && (int32_t)(now - gSnoozeUntilMs) < 0) fxSetBit(out, 36, true);
    }
    if (memcmp(out, f.data, 8) != 0) {
      if (canSend(0x3FD, out, 8)) rt.c3fd1++;
    }
  }
}

// ═════════════════════════════════════════════════════════════
// 0x3F8 — ULC 盲区（bits 52..53）/ Hands-Off（bit14）
// ═════════════════════════════════════════════════════════════
static void handle3F8(const twai_message_t &f, uint32_t now) {
  if (f.data_length_code < 8) return;
  if (!cfg.inject) return;
  uint8_t out[8];
  memcpy(out, f.data, 8);
  bool ch = false;
  if (apActiveNow(now)) {
    if (cfg.handsoff && !fxGetBit(out, 14)) { fxSetBit(out, 14, true); ch = true; }
    if (cfg.ulc > 0) {
      const uint8_t v = (uint8_t)(cfg.ulc - 1);            // 0 STD / 1 AGGR / 2 MAD MAX
      if (((out[6] >> 4) & 0x03u) != v) {
        out[6] = (uint8_t)((out[6] & ~0x30u) | ((v & 0x03u) << 4));
        ch = true;
      }
    }
  }
  if (ch && canSend(0x3F8, out, 8)) rt.c3f8++;
}

// ═════════════════════════════════════════════════════════════
// 0x399 — TSL9 免握（handsOn 字段）/ ISA 提示音抑制
// ═════════════════════════════════════════════════════════════
static void handle399(const twai_message_t &f, uint32_t now) {
  if (f.data_length_code < 8) return;
  const uint8_t ap = f.data[0] & 0x0Fu;
  rt.apState = ap;
  rt.apMs = now;
  rt.dasHands = (uint8_t)((f.data[5] >> 2) & 0x0Fu);

  if (!cfg.inject) return;
  uint8_t out[8];
  memcpy(out, f.data, 8);
  bool ch = false;
  if (ap >= 3u && ap <= 6u) {
    if (cfg.tsl9) {
      if (((out[5] >> 2) & 0x0Fu) != 1u) {
        out[5] = (uint8_t)((out[5] & ~0x3Cu) | (1u << 2));   // handsOn = HANDS_ON_DETECTED(1)
        ch = true;
      }
    }
    if (cfg.isa && !(out[1] & 0x20u)) {
      out[1] |= 0x20u;                                       // DAS_suppressSpeedWarning
      ch = true;
    }
  }
  if (ch && canSend(0x399, out, 8)) rt.c399++;
}

// ═════════════════════════════════════════════════════════════
// 0x370 — Nag Killer（Mode H 精简版）
//   raw = Nm*100 + 2050；data[2] 低 4 位 = raw>>8；data[3] = raw&0xFF
//   data[4] bits6..7 = EPAS handsOnLevel；data[6] 低 4 位 = 滚动计数 +1
//   data[7] = (sum(data[0..6]) + 0x73) & 0xFF
// ═════════════════════════════════════════════════════════════
static uint32_t gNagNextMs = 0, gNagRefractoryMs = 0;
static int8_t   gNagSign = 1;
static float    gNagCurNm = 0.0f;

void nagReset() {
  gNagNextMs = 0;
  gNagRefractoryMs = 0;
  gNagSign = 1;
  gNagCurNm = 0.0f;
  rt.nagNow = 0;
  rt.nagLvl = 0;
}

static void handle370(const twai_message_t &f, uint32_t now) {
  if (f.data_length_code < 8) return;
  rt.nagStockRaw = (uint16_t)(((f.data[2] & 0x0Fu) << 8) | f.data[3]);
  if (!cfg.inject || !cfg.nag) return;
  if (!apActiveNow(now)) return;
  if ((uint32_t)(now - gBootMs) < 15000u) return;                       // 上电 15 s 暖机
  if (!(rt.speedMs && (uint32_t)(now - rt.speedMs) < 1500u)) return;    // 车速不新鲜
  if (rt.speedKph < 1.0f) return;                                       // 静止不发

  if ((int32_t)(now - gNagNextMs) >= 0 && (int32_t)(now - gNagRefractoryMs) >= 0) {
    gNagSign = (int8_t)(-gNagSign);
    float lo = cfg.nag_torque_min, hi = cfg.nag_torque_max;
    if (hi < lo) { float t = lo; lo = hi; hi = t; }
    gNagCurNm = lo + (hi - lo) * ((float)random(0, 1000) / 1000.0f);
    uint32_t wmin = (uint32_t)(cfg.nag_wait_min * 1000.0f);
    uint32_t wmax = (uint32_t)(cfg.nag_wait_max * 1000.0f);
    if (wmax < wmin) { uint32_t t = wmin; wmin = wmax; wmax = t; }
    if (wmax - wmin > 20000u) wmax = wmin + 20000u;
    gNagNextMs = now + wmin + (uint32_t)random(0, (long)(wmax - wmin + 1));
    gNagRefractoryMs = now + (uint32_t)(cfg.nag_refractory * 1000.0f);
  }
  if (gNagCurNm <= 0.01f) return;

  const float signedNm = (float)gNagSign * gNagCurNm;
  const float rawF = (20.5f + signedNm) * 100.0f;
  if (rawF < 0.0f || rawF > 4095.0f) return;
  const uint16_t raw = (uint16_t)lroundf(rawF);

  uint8_t out[8];
  memcpy(out, f.data, 8);
  out[2] = (uint8_t)((out[2] & 0xF0u) | ((raw >> 8) & 0x0Fu));
  out[3] = (uint8_t)(raw & 0xFFu);
  out[4] = (uint8_t)((out[4] & 0x3Fu) | (1u << 6));                  // handsOnLevel = 1
  out[6] = (uint8_t)((out[6] & 0xF0u) | (((out[6] & 0x0Fu) + 1u) & 0x0Fu));
  const uint16_t sum = (uint16_t)out[0] + out[1] + out[2] + out[3] + out[4] + out[5] + out[6];
  out[7] = (uint8_t)((sum + 0x73u) & 0xFFu);

  if (canSend(0x370, out, 8)) {
    rt.nagEcho++;
    rt.nagNow = signedNm;
    rt.nagLvl = 1;
  } else {
    rt.nagLvl = 0;
  }
}

// ═════════════════════════════════════════════════════════════
// 只读遥测
// ═════════════════════════════════════════════════════════════
static void handle257(const twai_message_t &f) {
  if (f.data_length_code < 3) return;
  const uint16_t raw = (uint16_t)(((f.data[1] >> 4) & 0x0Fu) | ((uint16_t)f.data[2] << 4));
  if (raw == 0x0FFFu) return;
  float k = (float)raw * 0.08f - 40.0f;
  if (k < 0.0f) k = 0.0f;
  rt.speedKph = k;
  rt.speedMs = millis();
}

static void handle129(const twai_message_t &f) {
  if (f.data_length_code < 2) return;
  const int16_t raw = (int16_t)(((uint16_t)f.data[1] << 8) | f.data[0]);
  rt.steerDeg = (float)raw / 10.0f;
  rt.steerMs = millis();
}

static void handle118(const twai_message_t &f) {
  if (f.data_length_code < 3) return;
  static const char kMap[8] = {'?', 'P', 'R', 'N', 'D', '?', '?', 'S'};
  rt.gear = kMap[(f.data[2] >> 5) & 0x07u];
}

// ═════════════════════════════════════════════════════════════
// 分发
// ═════════════════════════════════════════════════════════════
static void canHandleFrame(const twai_message_t &f) {
  const uint32_t now = millis();
  // 上电 1.5 s 内只收不处理：等收发器与总线电平稳定
  if ((uint32_t)(now - gBootMs) < CAN_BOOT_SETTLE_MS) return;
  // 过滤自己刚发出的帧（TWAI NORMAL 模式会自收）
  if (echoSeen(f.identifier, f.data, f.data_length_code, now)) return;

  switch (f.identifier) {
    case 0x331: handle331(f, now); break;
    case 0x3FD: handle3FD(f, now); break;
    case 0x3F8: handle3F8(f, now); break;
    case 0x399: handle399(f, now); break;
    case 0x370: handle370(f, now); break;
    case 0x257: handle257(f); break;
    case 0x129: handle129(f); break;
    case 0x118: handle118(f); break;
    default: break;
  }
}

// ── TLSSC 注入失败判定（用于红 1 Hz 慢闪） ──
// 条件：注入已开 + TLSSC Restore 已开 + 总线活跃（3 s 内有帧）+ 8 s 内没有一次成功回显
static void serviceFailFlag(uint32_t now) {
  const bool armed = cfg.inject && cfg.tlssc_restore;
  const bool busLive = rt.lastRxMs && (uint32_t)(now - rt.lastRxMs) < CAN_STOCK_STALE_MS;
  const uint32_t ref = rt.c331OkMs > gBootMs ? rt.c331OkMs : gBootMs;
  rt.c331Fail = armed && busLive && (uint32_t)(now - ref) > 8000u;
}

// ── ULC Snooze 30 s 自动结束 ──
static bool serviceSnooze(uint32_t now) {
  if (cfg.ulc_snooze && (int32_t)(now - gSnoozeUntilMs) >= 0 && gSnoozeUntilMs != 0) {
    cfg.ulc_snooze = false;
    gSnoozeUntilMs = 0;
    settingsMarkDirty();
    logEvent(0, "ULC Snooze 到时自动结束");
    return true;
  }
  return false;
}

static void snoozeArm(uint32_t now) {
  gSnoozeUntilMs = now + ULC_SNOOZE_MS;
}
