// ─────────────────────────────────────────────────────────────
// fw_pure.h — 与硬件无关的纯函数（固件与 host 单测共用同一套规格）
//
//   仅依赖 <stdint.h> / <string.h>，不依赖 Arduino / FreeRTOS / TWAI。
//   所有门控、校验和、计数器、能力判定的判定逻辑集中在这里，
//   避免"固件一套逻辑、测试另一套逻辑"造成漂移。
//   host 侧契约与行为单测见 tests/test_fw_pure.py。
// ─────────────────────────────────────────────────────────────
#pragma once
#include <stdint.h>
#include <string.h>

#define FW_DAS_STATUS_ID       0x399u
#define FW_TLSSC_CONFIG_ID     0x331u
#define FW_OTA_STATUS_ID       0x318u
#define FW_AUTOPARK_STATUS_ID  0x39Bu

// ── 时间新鲜度：uint32_t millis() 天然回绕安全 ──
static inline bool fwFresh(uint32_t now, uint32_t ms, uint32_t window) {
  return ms != 0u && (uint32_t)(now - ms) < window;
}

// ── 加法和校验：ID 高/低字节 + data[0..6]，结果放 data[7] ──
static inline uint8_t fwAdditiveChecksum(uint16_t id, const uint8_t *d) {
  uint16_t s = (uint16_t)(((id >> 8) & 0xFFu) + (id & 0xFFu));
  for (uint8_t i = 0; i < 7u; i++) s = (uint16_t)(s + d[i]);
  return (uint8_t)(s & 0xFFu);
}

// 4 位滚动计数在 data[6] 高 4 位；低 4 位保留
static inline uint8_t fwBumpCounter(uint8_t b6) {
  return (uint8_t)((b6 & 0x0Fu) | ((((b6 >> 4) + 1u) & 0x0Fu) << 4));
}

// ── AP / NOA 门控 ──
static inline bool fwApActive(uint8_t state, uint32_t ms, uint32_t now, uint32_t fresh) {
  return state >= 3u && state <= 6u && fwFresh(now, ms, fresh);
}
static inline bool fwApNoa(uint8_t state, uint32_t ms, uint32_t now, uint32_t fresh) {
  return state == 5u && fwFresh(now, ms, fresh);
}

// ── 窗口与序列 ──
static inline bool fwInWindow(uint32_t now, uint32_t since, uint32_t window) {
  return (uint32_t)(now - since) < window;
}
static inline bool fwHandsOnTarget(uint8_t ho, bool v82) {
  return v82 ? (ho == 4u) : (ho >= 2u && ho <= 4u);
}

// ── 0x331 TLSSC Restore：保留 byte0 高 2 位，低 6 位 → 0x1B ──
static inline uint8_t fwTlsscRestoreByte(uint8_t b0) {
  return (uint8_t)((b0 & 0xC0u) | 0x1Bu);
}

// ── 0x399 DAS_status 变换 ──
// 返回 bit0=handsOn 已改、bit1=ISA 已改；有任一改动才 counter+1 并重算校验。
static inline uint8_t fwDasTransform(uint8_t *out, bool doTsl9, bool inWindow,
                                     bool v82, bool doIsa) {
  uint8_t mod = 0u;
  const uint8_t ho = (uint8_t)((out[5] >> 2) & 0x0Fu);
  if (doTsl9 && inWindow && fwHandsOnTarget(ho, v82)) {
    out[5] = (uint8_t)((out[5] & ~0x3Cu) | (1u << 2));
    mod |= 1u;
  }
  if (doIsa && !(out[1] & 0x20u)) {
    out[1] |= 0x20u;
    mod |= 2u;
  }
  if (mod) {
    out[6] = fwBumpCounter(out[6]);
    out[7] = fwAdditiveChecksum(FW_DAS_STATUS_ID, out);
  }
  return mod;
}

// ── 统一 TX 门控 ──
enum FwTxClass { FW_TX_ECHO = 0, FW_TX_REPLAY = 1 };
enum FwBlockWhy {
  FW_BLOCK_NONE = 0, FW_BLOCK_DRIVER, FW_BLOCK_BUS,
  FW_BLOCK_FRESH, FW_BLOCK_OTA, FW_BLOCK_AUTOPARK
};

struct FwTxGate {
  uint32_t now;            // 判定时刻（millis）
  uint32_t frameRxMs;      // 本帧/最近真实外部帧的 rx_ms
  uint32_t otaMs;          // 最近一次观察到 OTA 安装中的时刻
  uint32_t autoparkMs;     // 最近一次观察到自动泊车激活的时刻
  bool driverReady;
  bool driverNormal;
  bool otaInstalling;      // 0x318 当前安装状态非零
  bool autoparkActive;     // 0x39B 当前自动泊车状态非零
};

// 判定顺序即 fail-closed 优先级；返回第一个拦截原因，NONE 表示放行。
// ECHO（收到原帧即回显）额外要求 freshMs 内的每帧新鲜度；
// REPLAY（no-reboot 补发）只要求 busLiveMs 内的"总线还醒着"。
static inline FwBlockWhy fwTxBlockReason(const FwTxGate *g, FwTxClass cls,
                                         uint32_t freshMs, uint32_t busLiveMs,
                                         uint32_t otaCooldownMs,
                                         uint32_t apCooldownMs) {
  if (!g->driverReady || !g->driverNormal) return FW_BLOCK_DRIVER;
  if (!fwFresh(g->now, g->frameRxMs, busLiveMs)) return FW_BLOCK_BUS;
  if (cls == FW_TX_ECHO && !fwFresh(g->now, g->frameRxMs, freshMs)) return FW_BLOCK_FRESH;
  if (g->otaInstalling || fwFresh(g->now, g->otaMs, otaCooldownMs)) return FW_BLOCK_OTA;
  if (g->autoparkActive || fwFresh(g->now, g->autoparkMs, apCooldownMs)) return FW_BLOCK_AUTOPARK;
  return FW_BLOCK_NONE;
}
static inline bool fwCanTransmitAllowed(const FwTxGate *g, FwTxClass cls,
                                        uint32_t freshMs, uint32_t busLiveMs,
                                        uint32_t otaCooldownMs,
                                        uint32_t apCooldownMs) {
  return fwTxBlockReason(g, cls, freshMs, busLiveMs, otaCooldownMs, apCooldownMs) == FW_BLOCK_NONE;
}

// ── 总线能力：见过至少一帧才认为此 tap 上该帧可用 ──
static inline bool fwCapabilityAvailable(uint32_t count) { return count != 0u; }

// ── 状态解析 ──
static inline uint8_t fwOtaInstallState(uint8_t b6) { return (uint8_t)(b6 & 0x03u); }
static inline uint8_t fwAutoparkState(uint8_t b3)   { return (uint8_t)(b3 & 0x07u); }
