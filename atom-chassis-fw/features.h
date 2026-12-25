// ─────────────────────────────────────────────────────────────
// features.h — Chassis CAN 单路（老款 3/Y SOP6–SOP9，X179 13/14）可闭环的注入逻辑
//
//   0x331 DAS_autopilotConfig  → TLSSC Restore（保留高 2 位，低 6 位→0x1B）+ no-reboot 补发
//   0x3FD mux0                 → TLSSC 开关位（bit38 + bit39），AP 激活门控
//   0x3FD mux1                 → R79（清 bit19 / 置 bit47 / 可选清 bit18）、视觉限速 bit49、
//                                DMS bit43（均 AP 激活门控）、ULC Snooze bit36（NOA state=5 门控）
//   0x3F8                      → ULC 盲区强度（bits 52..53）、Hands-Off bit14，AP 激活门控
//   0x399                      → TSL9 免握（AP 前 12 s 窗口内 handsOn 2/3/4→1，可切 V8.2 仅 4→1）
//                                + ISA（byte1 bit5=1，独立于 handsOn），两者都更新计数器 + 校验
//   0x118                      → 只读档位
//
// 说明（对照 T2 v3.30.3 源码）：
//   - 标准 3/Y profile 的 0x3FD / 0x3F8 / 0x399 / 0x331 都在 Chassis CAN B；
//     0x370 / 0x257 / 0x129 属 Party CAN A，本单路固件不实现（扭矩 Nag 已删，
//     免握改走本路 0x399 的 TSL9，与 T2 的 Body+Chassis 路径一致）。
//   - 0x399 报文带 4 位滚动计数（data[6] 高 4 位）与加法和校验 data[7]，
//     任何改写后必须 counter+1 并重算 data[7] = (0x03 + 0x99 + Σdata[0..6]) & 0xFF。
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

// 0x399 的 AP 状态有效窗口（3..6 为激活；超过 AP_FRESH_MS 没收到视为失效）
static inline bool apActiveNow(uint32_t now) {
  return fwApActive((uint8_t)rt.apState, rt.apMs, now, AP_FRESH_MS);
}
// NOA（state == 5）：ULC Snooze 的 T2 门控
static inline bool apNoaNow(uint32_t now) {
  return fwApNoa((uint8_t)rt.apState, rt.apMs, now, AP_FRESH_MS);
}

// ═════════════════════════════════════════════════════════════
// 0x331 — TLSSC Restore + no-reboot 缓存
// ═════════════════════════════════════════════════════════════
static portMUX_TYPE gNrMux = portMUX_INITIALIZER_UNLOCKED;
static uint8_t  nrFrame[8] = {};
static uint8_t  nrLen = 0;
static bool     nrValid = false;
static volatile bool nrDirty = false;  // 待 loop 任务落盘
static bool     gNrPersistDone = false; // 每次上电最多落盘一次（保护 flash）
static uint32_t nrWinStartMs = 0, nrWinEndMs = 0;
static uint32_t nrLastStockMs = 0, nrLastTxMs = 0;
static uint32_t nrBurst = 0;
// 1.0.8：休眠唤醒确认（只由 CAN 任务在 handle331 / nrTick 内触碰）
static bool     nrEverStock = false;
static bool     nrWakePending = false;
static uint32_t nrWakeFirstMs = 0;
static uint8_t  nrWakeFrames = 0;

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
  // 1.0.8：只接受与当前覆写策略形状一致的缓存（mode 0 等价旧的低 6 位 == 0x1B）
  if (!fwNrCacheShapeValid(buf[0], gCanCfg.tlssc_mode)) return;
  memcpy(nrFrame, buf, 8);
  nrLen = 8;
  nrValid = true;
}

// 每个上电周期最多写 1 次 NVS：只缓存“本次上电首次见到的 0x331 补丁载荷”，
// 之后同一上电内载荷再变化也不再擦写 flash（避免频繁刷写/双核停顿）。
void nrPersistIfDirty() {
  if (!nrDirty || !nrValid) return;
  if (gNrPersistDone) { nrDirty = false; return; }  // 本次上电已落盘，后续变化不刷 flash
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
    gNrPersistDone = true;
    nrDirty = false;
    rt.nrWrites++;
  }
}

void nrArmWindow(uint32_t now, uint32_t delayMs) {
  portENTER_CRITICAL(&gNrMux);
  nrWinStartMs = now + delayMs;
  nrWinEndMs = nrWinStartMs + NR_WINDOW_MS;
  nrBurst = 0;
  nrLastTxMs = 0;
  portEXIT_CRITICAL(&gNrMux);
  rt.burstAtMs = now;
}

// 1.0.8：策略切换（loop 侧调用）。旧缓存形状不再可信，作废后等下一帧原厂 0x331 重建；
// 绝不拿旧载荷改一半就发。gNrPersistDone 复位让新形状能在本上电周期落盘一次。
void nrModeChanged(uint8_t mode) {
  const uint8_t m = fwTlsscModeSanitize(mode);
  portENTER_CRITICAL(&gNrMux);
  nrValid = false;
  nrLen = 0;
  portEXIT_CRITICAL(&gNrMux);
  gNrPersistDone = false;
  nrArmWindow(millis(), 0);
  logEvent(1, "0x331 策略 → %u；旧缓存作废，等待原厂帧重建", (unsigned)m);
}

float nrLeftSec(uint32_t now) {
  portENTER_CRITICAL(&gNrMux);
  const uint32_t end = nrWinEndMs;
  portEXIT_CRITICAL(&gNrMux);
  if (end == 0) return 0.0f;
  if ((int32_t)(end - now) <= 0) return 0.0f;
  return (float)(end - now) / 1000.0f;
}

static uint32_t nrLastTryMs = 0;   // 只受 gNrMux 保护：失败后按节流再试
static uint32_t nrLastEpoch = 0;   // 1.0.4：链路代次变化 → 重开窗

static void nrTick(uint32_t now) {
  // 1.0.8：先算休眠/唤醒门控并暴露给网页；功能关闭时也要给出真实的 OFF 状态
  FwNrWake w;
  w.enabled = gCanCfg.inject && gCanCfg.tlssc_restore && gCanCfg.no_reboot;
  w.everStock = nrEverStock;
  w.wakePending = nrWakePending;
  w.stockMs = nrLastStockMs;
  w.bootMs = gBootMs;
  w.wakeFirstMs = nrWakeFirstMs;
  w.confirmFrames = nrWakeFrames;
  const FwNrGate gate = fwNrGate(&w, now, NR_BOOT_BLIND_MS, NR_STOCK_FRESH_MS,
                                 NR_WAKE_CONFIRM_MS, (uint8_t)NR_WAKE_CONFIRM_FRAMES);
  rt.nrGate = (uint8_t)gate;
  if (!w.enabled || !fwNrReplayAllowed(gate)) return;
  if (!nrValid) return;
  // 双保险：策略已切但缓存尚未重建时，宁可不发也不发错形状
  if (!fwNrCacheShapeValid(nrFrame[0], gCanCfg.tlssc_mode)) return;
  // 1.0.4（tlssc_replay.h）：CAR 侧 TX epoch / 恢复计数变化 → 重新开窗
  if (nrLastEpoch == 0 || nrLastEpoch != gLinkEpoch) {
    nrLastEpoch = gLinkEpoch;
    nrArmWindow(now, 0);
    logEvent(1, "链路代次 %lu → 重开 60 s 补发窗口", (unsigned long)gLinkEpoch);
  }
  // 总线不在线（休眠 / 线束未接 / 无其它节点）绝不盲发，避免错误计数堆到 BUS-OFF
  if (!canLinkLive(now)) return;
  // 1.0.7 P0-3：只在车端帧后 100 ms 内避让（原 2000 ms 对 1 Hz 的 0x331 等于永久让位）
  if (nrLastStockMs && (uint32_t)(now - nrLastStockMs) < CAN_STOCK_FRESH_MS) return;

  uint8_t buf[8];
  uint8_t n;
  bool go = false;
  portENTER_CRITICAL(&gNrMux);
  // 1.0.4 开窗后前 5 s 快速补发；1.0.7 由 20 Hz 提到 40 Hz，保证车机读配置时总线上已有帧
  const uint32_t period = (uint32_t)(now - nrWinStartMs) < NR_FAST_MS
                              ? NR_FAST_PERIOD_MS : NR_PERIOD_MS;
  if (nrWinEndMs != 0 && (int32_t)(now - nrWinEndMs) < 0 &&
      (int32_t)(now - nrWinStartMs) >= 0 &&
      nrBurst < NR_MAX_FRAMES &&
      (uint32_t)(now - nrLastTxMs) >= period &&
      (uint32_t)(now - nrLastTryMs) >= period) {
    memcpy(buf, nrFrame, 8);
    n = nrLen;
    nrLastTryMs = now;      // 先占“尝试节流”，失败不推进 nrLastTxMs / nrBurst
    go = true;
  }
  portEXIT_CRITICAL(&gNrMux);
  if (!go) return;

  // REPLAY 类：不要求 25 ms 帧新鲜度，但仍要过统一 TX 门控（刹车 / 管理性保持 / bus-awake）
  if (canSend(0x331, buf, n, FW_TX_REPLAY)) {
    portENTER_CRITICAL(&gNrMux);
    nrLastTxMs = now;       // 只有发送成功才算一个周期
    nrBurst++;
    portEXIT_CRITICAL(&gNrMux);
    rt.nrSent++;
  }
}

static void handle331(const twai_message_t &f, uint32_t now) {
  if (f.data_length_code < 1) return;
  const uint8_t n = f.data_length_code > 8 ? 8 : f.data_length_code;
  uint8_t patched[8] = {};
  memcpy(patched, f.data, n);
  // 1.0.8：按可配置策略覆写 byte0（默认 mode 0 与 1.0.7 完全一致）
  const uint8_t p0 = fwTlsscRestoreByteEx(f.data[0], gCanCfg.tlssc_mode);
  patched[0] = p0;
  rt.c331Raw = f.data[0];

  // 1.0.4：休眠唤醒 —— 0x331 消失 >6 s 后重现 → 车机 MCU 重读配置，重新开窗
  // 1.0.8：同时挂起补发，等连续 2 帧确认车辆真醒，避免休眠体检单帧触发唤醒循环；
  //        本帧的即时回显（下方 canSend）不受门控影响。
  if (nrLastStockMs && (uint32_t)(now - nrLastStockMs) >= NR_WAKE_GAP_MS) {
    if (gCanCfg.inject && gCanCfg.tlssc_restore && gCanCfg.no_reboot) {
      nrArmWindow(now, 0);
      nrWakePending = true;
      nrWakeFirstMs = 0;
      nrWakeFrames = 0;
      rt.nrWakePending = true;
      logEvent(1, "0x331 重现（休眠唤醒）→ 重开窗，等待连续原厂帧确认");
    }
  }
  nrLastStockMs = now;
  nrEverStock = true;

  // 1.0.8：唤醒确认推进（纯函数 fwNrConfirmAdvance / fwNrWakeConfirmed，host 单测可闭环）
  if (nrWakePending) {
    if (nrWakeFirstMs == 0u || (uint32_t)(now - nrWakeFirstMs) >= NR_WAKE_CONFIRM_MS) {
      nrWakeFirstMs = now;
      nrWakeFrames = 1u;
    } else {
      nrWakeFrames = fwNrConfirmAdvance(nrWakeFrames, now, nrWakeFirstMs, NR_WAKE_CONFIRM_MS);
    }
    if (fwNrWakeConfirmed(true, now, nrWakeFirstMs, nrWakeFrames,
                          NR_WAKE_CONFIRM_MS, (uint8_t)NR_WAKE_CONFIRM_FRAMES)) {
      nrWakePending = false;
      nrWakeFirstMs = 0;
      nrWakeFrames = 0;
      rt.nrWakePending = false;
      logEvent(1, "连续 %u 帧原厂 0x331 → 唤醒确认，恢复补发",
               (unsigned)NR_WAKE_CONFIRM_FRAMES);
    }
  }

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
  if (changed) nrDirty = true;   // 由 loop 任务写 NVS（每上电最多 1 次）

  if (!gCanCfg.inject || !gCanCfg.tlssc_restore) return;
  if (p0 == f.data[0]) { rt.c331OkMs = now; return; }
  if (canSend(0x331, patched, n)) {
    rt.c331Cnt++;
    rt.c331OkMs = now;
  }
}

// ═════════════════════════════════════════════════════════════
// 0x3FD — mux0 TLSSC 开关位 / mux1 R79 + 视觉限速 + DMS + Snooze
// ═════════════════════════════════════════════════════════════
// 这两个变量被 loop 侧（toggleInject / snoozeArm / serviceSnooze）与 CAN 任务同时触碰，
// 单字节/单字原子读写，用 volatile 保证跨核可见性（不做撕裂的多字段结构）。
static volatile bool gTlsOwned = false;   // 已把 bit38/39 置 1（退出时要补发清零帧）
static volatile uint32_t gSnoozeUntilMs = 0;

static void handle3FD(const twai_message_t &f, uint32_t now) {
  if (f.data_length_code < 8) return;
  const uint8_t mux = f.data[0] & 0x07u;
  const bool ap = apActiveNow(now);

  if (mux == 0) {
    const bool want = gCanCfg.inject && gCanCfg.tlssc_bit38 && ap;
    uint8_t out[8];
    memcpy(out, f.data, 8);
    if (want) {
      const bool need = !fxGetBit(out, 38) || !fxGetBit(out, 39);
      fxSetBit(out, 38, true);
      fxSetBit(out, 39, true);
      gTlsOwned = true;
      if (need && canSend(0x3FD, out, 8)) rt.c38++;
    } else if (gTlsOwned) {
      if (gCanCfg.inject) {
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
    if (!gCanCfg.inject) return;
    uint8_t out[8];
    memcpy(out, f.data, 8);
    if (ap) {
      if (gCanCfg.r79) {
        if (gCanCfg.r79_bit18_clear) fxSetBit(out, 18, false);  // SmartSummonOnly = 0
        fxSetBit(out, 19, false);                           // UI_applyEceR79 = 0
        fxSetBit(out, 47, true);                            // UI_hardCoreSummon = 1
      }
      if (gCanCfg.dms_off) fxSetBit(out, 43, false);            // DMS enable = 0（仅 AP 激活时写）
      if (gCanCfg.vision_speed) fxSetBit(out, 49, false);       // 视觉限速响应（仅 AP 激活时写）
    }
    // ULC Snooze：T2 用 NOA（0x399 state=5）门控，不是仅计时
    if (gCanCfg.ulc_snooze && apNoaNow(now) && (int32_t)(now - gSnoozeUntilMs) < 0) {
      fxSetBit(out, 36, true);
    }
    if (memcmp(out, f.data, 8) != 0) {
      if (canSend(0x3FD, out, 8)) rt.c3fd1++;
    }
  }
}

// ═════════════════════════════════════════════════════════════
// 0x3F8 — ULC 盲区（bits 52..53）/ Hands-Off（bit14），AP 激活门控
// ═════════════════════════════════════════════════════════════
static void handle3F8(const twai_message_t &f, uint32_t now) {
  if (f.data_length_code < 8) return;
  if (!gCanCfg.inject) return;
  if (!apActiveNow(now)) return;
  uint8_t out[8];
  memcpy(out, f.data, 8);
  bool ch = false;
  if (gCanCfg.handsoff && !fxGetBit(out, 14)) { fxSetBit(out, 14, true); ch = true; }
  if (gCanCfg.ulc > 0) {
    const uint8_t v = (uint8_t)(gCanCfg.ulc - 1);            // 0 STD / 1 AGGR / 2 MAD MAX
    if (((out[6] >> 4) & 0x03u) != v) {
      out[6] = (uint8_t)((out[6] & ~0x30u) | ((v & 0x03u) << 4));
      ch = true;
    }
  }
  if (ch && canSend(0x3F8, out, 8)) rt.c3f8++;
}

// ═════════════════════════════════════════════════════════════
// 0x399 — TSL9 免握（handsOn 2/3/4→1）/ ISA 提示音抑制
//   byte0 低 4 位 = AP 状态（3..6 激活）
//   byte1 bit5 (bit13) = DAS_suppressSpeedWarning（ISA）
//   byte5 bits2..5 = handsOnState；1=检测到握盘
//   byte6 高 4 位 = 滚动计数；byte7 = 加法和校验 (0x03+0x99+Σb0..b6)&0xFF
// ═════════════════════════════════════════════════════════════
static bool     gTsl9PrevAp = false;
static uint32_t gTsl9ApSinceMs = 0;
static uint32_t gTsl9LastMs = 0;

static void handle399(const twai_message_t &f, uint32_t now) {
  if (f.data_length_code < 8) return;
  const uint8_t ap = f.data[0] & 0x0Fu;
  const bool activeNow = (ap >= 3u && ap <= 6u);
  const bool gap = (gTsl9LastMs == 0) ||
                   (uint32_t)(now - gTsl9LastMs) > AP_FRESH_MS;
  gTsl9LastMs = now;
  rt.c399Rx++;
  rt.apState = ap;
  rt.apMs = now;
  rt.dasHands = (uint8_t)((f.data[5] >> 2) & 0x0Fu);

  // 记录本次 AP 会话的起点：inactive→active，或 0x399 中断超过 AP 新鲜窗后重新激活
  if (activeNow && (!gTsl9PrevAp || gap)) gTsl9ApSinceMs = now;
  gTsl9PrevAp = activeNow;

  if (!gCanCfg.inject || !activeNow) return;

  uint8_t out[8];
  memcpy(out, f.data, 8);
  const bool inWindow = !gCanCfg.tsl9_12s ||
                        fwInWindow(now, gTsl9ApSinceMs, TSL9_WINDOW_MS);
  // 变换集中在 fw_pure.h：handsOn / ISA 判定 + counter+1 + 加法和校验，
  // host 单测与固件调用的是同一份规格，避免逻辑漂移。
  const uint8_t mod = fwDasTransform(out, gCanCfg.tsl9, inWindow,
                                     gCanCfg.tsl9_v82, gCanCfg.isa);
  if (!mod) return;
  if (canSend(0x399, out, 8)) {
    rt.c399++;
    if (mod & 1u) { rt.c399Ho++; rt.dasHands = 1; }
    if (mod & 2u) rt.c399Isa++;
  }
}

// ═════════════════════════════════════════════════════════════
// 只读遥测：0x118 档位（T2 在 Chassis B 上解码 280=0x118）
// ═════════════════════════════════════════════════════════════
static void handle118(const twai_message_t &f) {
  if (f.data_length_code < 3) return;
  static const char kMap[8] = {'?', 'P', 'R', 'N', 'D', '?', '?', 'S'};
  rt.gear = kMap[(f.data[2] >> 5) & 0x07u];
}

// ═════════════════════════════════════════════════════════════
// 分发
// ═════════════════════════════════════════════════════════════
// 1.0.4（v3.29.1）：0x145 ESP_status 的 driverBrakeApply，byte3 bits5..6，
// 只解 8 字节标准帧；1=released / 2=applied / 0,3=invalid（归一为 3）。
// st==0 保留给"从未观察到此源"，这样单路/缺帧时不会被误杀；
// 一旦观察过，applied / invalid / stale 都保持 fail-closed。
static void brakeObserve145(const twai_message_t &f, uint32_t now) {
  if (f.data_length_code != 8) return;
  const uint8_t st = fwBrakeState(f.data[3]);
  gBrakeSrc[0].st = (uint8_t)(st == 0u ? 3u : st);
  gBrakeSrc[0].ms = now;
}

static void canHandleFrame(const twai_message_t &f, uint32_t rxMs) {
  const uint32_t now = rxMs;          // 每帧 rx_ms：由 canTask 在出队时打上
  // 1.0.7 P0-1：上电仅 100 ms 不处理帧（覆盖收发器电平稳定）；
  // 首帧到达即视为总线已稳，后续稳定性交给门控与 alerts，不再靠固定延时。
  if ((uint32_t)(now - gBootMs) < CAN_BOOT_SETTLE_MS) return;
  // 过滤自己刚发出的帧（TWAI NORMAL 模式会自收；每个 TX 指纹只吞一次）
  if (echoSeen(f.identifier, f.data, f.data_length_code, now)) return;

  // 1.0.4（tlssc_replay.h）：任意 CAN B 帧静默 >6 s 后恢复（整车唤醒）→ 重开窗
  if (rt.stockRxMs != 0 && (uint32_t)(now - rt.stockRxMs) >= NR_BUS_GAP_MS &&
      gCanCfg.inject && gCanCfg.tlssc_restore && gCanCfg.no_reboot) {
    nrArmWindow(now, 0);
    logEvent(1, "总线静默 %lu s 后恢复 → 重开 60 s 补发窗口",
             (unsigned long)(NR_BUS_GAP_MS / 1000UL));
  }
  rt.stockRxMs = now;                 // 真实外部帧 → 总线在线 / TX 门控输入

  switch (f.identifier) {
    case 0x331: rt.seen331++; handle331(f, now); break;
    case 0x3FD: rt.seen3fd++; handle3FD(f, now); break;
    case 0x3F8: rt.seen3f8++; handle3F8(f, now); break;
    case 0x399: rt.seen399++; handle399(f, now); break;
    case 0x118: rt.seen118++; handle118(f); break;
    // 1.0.4 语义纠偏：0x318 只作通用"管理性保持"输入（字段来自 flipper，
    // T2CAN Universal 中没有车端 OTA 安装状态解析），不再声称 OTA 安装检测。
    case 0x318: {
      rt.seen318++;
      if (f.data_length_code >= 7) {
        if (fwAdminHoldState(f.data[6])) { gAdminHold = true; gAdminMs = now; }
        else gAdminHold = false;
        rt.adminHold = gAdminHold;
      }
      break;
    }
    // 1.0.4 语义纠偏：0x39B 在 Universal 中是 Legacy Body CAN A 上
    // DAS_status 的网关翻译路由（按车型 profile 选择），不是 Autopark 状态。
    // 本单路固件只做能力侦听，不解析其位、不参与 TX 门控。
    case 0x39B: rt.seen39b++; break;
    // 1.0.4：刹车互锁（v3.29.1）
    case 0x145: rt.seen145++; brakeObserve145(f, now); break;
    // 0x39D IBST_status 位布局未经实车确认 → 只侦听计数，不作为阻塞源，
    // 避免错误解析造成假拦截；抓包确认后再填 gBrakeSrc[1]。
    case 0x39D: rt.seen39d++; break;
    // 能力侦听：本路不处理的帧也统计“是否出现”，供网页判断此 tap 可用性
    case 0x370: rt.seen370++; break;
    case 0x257: rt.seen257++; break;
    case 0x129: rt.seen129++; break;
    default: break;
  }
}

// ── TLSSC 注入失败判定（用于红 1 Hz 慢闪） ──
// 条件：注入已开 + TLSSC Restore 已开 + 总线活跃（3 s 内有非自发帧）+ 8 s 内没有一次成功回显
static void serviceFailFlag(uint32_t now) {
  const bool armed = cfg.inject && cfg.tlssc_restore;
  const bool busLive = rt.stockRxMs != 0 &&
                       (uint32_t)(now - rt.stockRxMs) < CAN_STOCK_STALE_MS;
  const uint32_t ref = rt.c331OkMs > gBootMs ? rt.c331OkMs : gBootMs;
  rt.c331Fail = armed && busLive && (uint32_t)(now - ref) > 8000u;
}

// ── ULC Snooze 30 s 自动结束 ──
static bool serviceSnooze(uint32_t now) {
  if (cfg.ulc_snooze && (int32_t)(now - gSnoozeUntilMs) >= 0 && gSnoozeUntilMs != 0) {
    cfg.ulc_snooze = false;
    cfgSync();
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
