// ─────────────────────────────────────────────────────────────
// fw_pure.h — 与硬件无关的纯函数（固件与 host 单测共用同一套规格）
//
//   仅依赖 <stdint.h> / <string.h>，不依赖 Arduino / FreeRTOS / TWAI。
//   所有门控、校验和、计数器、能力判定的判定逻辑集中在这里，
//   避免"固件一套逻辑、测试另一套逻辑"造成漂移。
//   host 侧契约与行为单测见 tests/test_fw_pure.py。
//
//   1.0.4 语义纠偏（对照 T2CAN Universal v3.30.3）：
//   - 0x39B 在 Universal 中是 Legacy Body CAN A 上的 DAS_status 网关翻译路由
//     （can_core.h:1715 `expectedId = legacyBody39BRoute ? 0x39B : 0x399`），
//     按车型 profile 选择，既不是 HW4 分源也不是 Autopark 状态 → 只侦听不解析。
//   - 0x318 在 Universal 中**没有**"车端 OTA 安装状态"解析（v3.28.3 的 OTA
//     指固件自身升级）。本固件保留该帧作为通用 administrative hold 输入，
//     字段定义来自 flipper，未经实车确认。
//   - 0x145 / 0x39D 刹车互锁按 v3.29.1：任一已观察源 applied / invalid / stale
//     都保持 fail-closed，只能由该源自己报松开或随 CAN epoch 重置。
// ─────────────────────────────────────────────────────────────
#pragma once
#include <stdint.h>
#include <string.h>

#define FW_DAS_STATUS_ID       0x399u
#define FW_TLSSC_CONFIG_ID     0x331u
#define FW_ADMIN_HOLD_ID       0x318u   // 通用管理性保持输入（字段定义来自 flipper）
#define FW_LEGACY_BODY_DAS_ID  0x39Bu   // Legacy Body DAS_status 网关翻译路由，仅能力侦听
#define FW_BRAKE_STATUS_ID     0x145u   // ESP_status: driverBrakeApply
#define FW_IBST_STATUS_ID      0x39Du   // IBST_status: Chassis 侧独立刹车源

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
  FW_BLOCK_NONE = 0, FW_BLOCK_DISABLED, FW_BLOCK_DRIVER, FW_BLOCK_BUS,
  FW_BLOCK_FRESH, FW_BLOCK_BRAKE, FW_BLOCK_ADMIN
};

// 1.0.4：每道闸的可配置开关（默认全开）。
// driver 闸是硬件底线，不提供开关：驱动未装好时 twai_transmit 物理上也发不出去，
// 给个假开关只会误导。其余闸均可在网页「门控设置」里独立关闭。
struct FwGateMask {
  bool enable;   // 总闸：false → 全线静默（仍可收帧）
  bool bus;      // 3 s bus-awake
  bool fresh;    // ECHO 帧 25 ms 新鲜度
  bool brake;    // 0x145 / 0x39D 刹车互锁
  bool admin;    // 0x318 管理性保持
};

// 0x145 ESP_status / 0x39D IBST_status 的 driverBrakeApply：byte3 bits5..6
// 1=released，2=applied，0/3=invalid（v3.29.1）
static inline uint8_t fwBrakeState(uint8_t b3) {
  return (uint8_t)((b3 >> 5) & 0x03u);
}

// 单个刹车源是否阻塞发送：
//   st==0 表示"从未观察到此源"（单路/缺帧 → 不阻塞，避免误杀）
//   只有新鲜且明确 released(1) 才放行；applied / invalid / stale 一律 fail-closed
static inline bool fwBrakeSourceBlocking(uint8_t st, uint32_t now, uint32_t ms,
                                         uint32_t freshMs) {
  if (st == 0u) return false;
  if (st == 1u && fwFresh(now, ms, freshMs)) return false;
  return true;
}

// 0x318 管理性保持输入（byte6 bits0-1）；非零表示"外部要求静默"
static inline uint8_t fwAdminHoldState(uint8_t b6) {
  return (uint8_t)(b6 & 0x03u);
}

struct FwTxGate {
  uint32_t now;            // 判定时刻（millis）
  uint32_t frameRxMs;      // 本帧/最近真实外部帧的 rx_ms
  uint32_t adminMs;        // 最近一次观察到管理性保持的时刻
  bool driverReady;
  bool driverNormal;
  bool adminHold;          // 0x318 当前状态非零
  bool brakeBlocking;      // 任一已观察刹车源 applied / invalid / stale
};

// 判定顺序即 fail-closed 优先级；返回第一个拦截原因，NONE 表示放行。
// ECHO（收到原帧即回显）额外要求 freshMs 内的每帧新鲜度；
// REPLAY（no-reboot 补发）只要求 busLiveMs 内的"总线还醒着"。
static inline FwBlockWhy fwTxBlockReason(const FwTxGate *g, const FwGateMask *m,
                                         FwTxClass cls, uint32_t freshMs,
                                         uint32_t busLiveMs, uint32_t adminCooldownMs) {
  if (!m->enable) return FW_BLOCK_DISABLED;         // 总闸优先于一切
  if (!g->driverReady || !g->driverNormal) return FW_BLOCK_DRIVER;  // 硬件底线，不可关
  if (m->bus && !fwFresh(g->now, g->frameRxMs, busLiveMs)) return FW_BLOCK_BUS;
  if (m->fresh && cls == FW_TX_ECHO &&
      !fwFresh(g->now, g->frameRxMs, freshMs)) return FW_BLOCK_FRESH;
  if (m->brake && g->brakeBlocking) return FW_BLOCK_BRAKE;
  if (m->admin && (g->adminHold || fwFresh(g->now, g->adminMs, adminCooldownMs)))
    return FW_BLOCK_ADMIN;
  return FW_BLOCK_NONE;
}
static inline bool fwCanTransmitAllowed(const FwTxGate *g, const FwGateMask *m,
                                        FwTxClass cls, uint32_t freshMs,
                                        uint32_t busLiveMs, uint32_t adminCooldownMs) {
  return fwTxBlockReason(g, m, cls, freshMs, busLiveMs, adminCooldownMs) == FW_BLOCK_NONE;
}

// ── 总线能力：见过至少一帧才认为此 tap 上该帧可用 ──
static inline bool fwCapabilityAvailable(uint32_t count) { return count != 0u; }

// ── 1.0.6：RX 批量排空预算（有界，防止单批独占 CAN 任务） ──
static inline bool fwDrainAllowed(uint32_t drained, uint32_t budget) {
  return drained < budget;
}

// ── 1.0.6：CAN 任务存活监督（对照 T2 canSupervisorTask 的睡车/僵死区分） ──
enum FwSupState {
  FW_SUP_ACTIVE = 0,   // 总线有帧 / 尚未建立过有效会话
  FW_SUP_SLEEP  = 1,   // 会话后总线安静超过阈值：正常 Tesla sleep，被动等待
  FW_SUP_WEDGED = 2    // 任务心跳超时：僵死，需重启 CAN 子系统并降级
};

static inline bool fwHeartbeatTimedOut(uint32_t now, uint32_t hbMs, uint32_t timeoutMs) {
  return hbMs != 0u && (uint32_t)(now - hbMs) >= timeoutMs;
}

// 判定优先级：僵死 > 唤醒 > 未建立会话 > 已睡 > 新进入睡车 > 活跃。
// busFresh 由「最近非自发帧」与 3 s 新鲜窗口推出；quietMs 从上次双活时刻起算。
static inline FwSupState fwSupervisorState(bool heartbeatTimedOut, bool busFresh,
                                           bool everActive, bool sleeping,
                                           uint32_t now, uint32_t lastActiveMs,
                                           uint32_t quietMs) {
  if (heartbeatTimedOut) return FW_SUP_WEDGED;
  if (busFresh) return FW_SUP_ACTIVE;
  if (!everActive) return FW_SUP_ACTIVE;   // 上电还没见过有效会话，不误判为睡车
  if (sleeping) return FW_SUP_SLEEP;
  if (lastActiveMs != 0u && (uint32_t)(now - lastActiveMs) >= quietMs) return FW_SUP_SLEEP;
  return FW_SUP_ACTIVE;
}
