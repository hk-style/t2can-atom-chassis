// settings.cpp — 配置持久化、日志、默认值
#include "settings.h"
#include "fw_pure.h"
#include <stdarg.h>
#include <esp_attr.h>

static const char *NS = "atomch";

Settings cfg;
Settings gCanCfg;            // 1.0.3：CAN 任务专用快照
static Settings gSaved;      // 上次落盘的镜像，用于"值变了才写"
Runtime rt;
uint32_t gBootMs = 0;
bool gWifiOn = false;
bool gPersistDirty = false;
uint32_t gPersistDueMs = 0;
char gApPass[AP_PASS_MAX + 1] = {0};
char gApSsid[WIFI_SSID_MAX + 1] = {0};   // 1.0.5：可改热点名称

EventLog gLogs[LOG_CAP];
uint8_t gLogHead = 0;
uint8_t gLogCount = 0;

portMUX_TYPE gLogMux = portMUX_INITIALIZER_UNLOCKED;
portMUX_TYPE gCfgMux = portMUX_INITIALIZER_UNLOCKED;

// 串口日志缓冲：logEvent 可能从 CAN 任务调用，这里只入队；由 loop 的 logFlush() 输出
struct SerialLogItem { uint32_t ms; uint8_t sev; char msg[64]; };
static SerialLogItem gSerQ[12];
static uint8_t gSerHead = 0, gSerTail = 0, gSerCount = 0;

void logEvent(uint8_t sev, const char *fmt, ...) {
  char buf[64];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);

  const uint32_t now = millis();
  portENTER_CRITICAL(&gLogMux);
  EventLog &e = gLogs[gLogHead];
  e.ms = now;
  e.sev = sev;
  strncpy(e.msg, buf, sizeof(e.msg) - 1);
  e.msg[sizeof(e.msg) - 1] = '\0';
  gLogHead = (uint8_t)((gLogHead + 1) % LOG_CAP);
  if (gLogCount < LOG_CAP) gLogCount++;
  if (gSerCount < 12) {
    SerialLogItem &it = gSerQ[gSerHead];
    it.ms = now; it.sev = sev;
    strncpy(it.msg, buf, sizeof(it.msg) - 1);
    it.msg[sizeof(it.msg) - 1] = '\0';
    gSerHead = (uint8_t)((gSerHead + 1) % 12);
    gSerCount++;
  }
  portEXIT_CRITICAL(&gLogMux);
}

void logFlush() {
  if (!Serial) return;
  // 每轮最多 LOG_FLUSH_MAX 条：避免 12 条一次性 ~80 ms 阻塞按键 / Web / 灯效
  for (uint8_t n = 0; n < LOG_FLUSH_MAX; n++) {
    SerialLogItem it;
    bool have = false;
    portENTER_CRITICAL(&gLogMux);
    if (gSerCount > 0) {
      it = gSerQ[gSerTail];
      gSerTail = (uint8_t)((gSerTail + 1) % 12);
      gSerCount--;
      have = true;
    }
    portEXIT_CRITICAL(&gLogMux);
    if (!have) break;
    Serial.printf("[%7lu][%s] %s\n", (unsigned long)(it.ms - gBootMs),
                  it.sev == 2 ? "ERR " : it.sev == 1 ? "WARN" : "INFO", it.msg);
  }
}

// ── NVS key 表（<= 15 字符） ──
static void settingsLoadRaw(Preferences &p) {
  cfg.inject          = p.getBool("inject",  false);
  cfg.tlssc_restore   = p.getBool("t331",    false);
  cfg.no_reboot       = p.getBool("noreb",   false);
  // 1.0.8：0x331 覆写策略；旧 NVS 无此键 → 0（=1.0.7 的 0x1B 行为），越界回落 0
  cfg.tlssc_mode      = p.getUChar("c331m",  0);
  cfg.tlssc_bit38     = p.getBool("b38",     false);
  cfg.r79             = p.getBool("r79",     false);
  cfg.r79_bit18_clear = p.getBool("b18",     false);
  cfg.vision_speed    = p.getBool("vis",     false);
  cfg.dms_off         = p.getBool("dms",     false);
  cfg.tsl9            = p.getBool("tsl9",    false);
  cfg.tsl9_12s        = p.getBool("tsl9w",   true);
  cfg.tsl9_v82        = p.getBool("tsl9v",   false);
  cfg.isa             = p.getBool("isa",     false);
  cfg.handsoff        = p.getBool("ho",      false);
  cfg.ulc             = p.getUChar("ulc",    0);
  cfg.ulc_snooze      = p.getBool("snooze",  false);
  // 1.0.4 门控开关：缺省值一律 true（新键在旧 NVS 上不存在时也保持全开）
  cfg.gate_enable     = p.getBool("gen",     true);
  cfg.gate_bus        = p.getBool("gbus",    true);
  cfg.gate_fresh      = p.getBool("gfr",     true);
  cfg.gate_brake      = p.getBool("gbrk",    true);
  cfg.gate_admin      = p.getBool("gadm",    true);
  if (cfg.ulc > 3) cfg.ulc = 0;
  if (cfg.tlssc_mode >= TLSSC_MODE_COUNT) cfg.tlssc_mode = 0;
}

void settingsLoad() {
  Preferences p;
  if (!p.begin(NS, true)) return;
  settingsLoadRaw(p);
  p.end();
  gSaved = cfg;
  cfgSync();
}

// 1.0.3：只写发生变化的键，避免整表擦写；同时刷新落盘镜像
// 1.0.4（对齐 v3.28.2）：返回是否全部写成功；有失败则保留 gSaved 与 dirty，
// 由 settingsService 下一轮重试，避免"界面显示已保存但 NVS 静默失败"。
static bool settingsWrite(Preferences &p) {
  bool ok = true;
#define PUT_BOOL(key, cur, saved) \
  if ((saved) != (cur)) { if (p.putBool(key, cur) == 0) ok = false; }
  PUT_BOOL("inject", cfg.inject, gSaved.inject);
  PUT_BOOL("t331", cfg.tlssc_restore, gSaved.tlssc_restore);
  PUT_BOOL("noreb", cfg.no_reboot, gSaved.no_reboot);
  if (gSaved.tlssc_mode != cfg.tlssc_mode) {
    if (p.putUChar("c331m", cfg.tlssc_mode) == 0) ok = false;
  }
  PUT_BOOL("b38", cfg.tlssc_bit38, gSaved.tlssc_bit38);
  PUT_BOOL("r79", cfg.r79, gSaved.r79);
  PUT_BOOL("b18", cfg.r79_bit18_clear, gSaved.r79_bit18_clear);
  PUT_BOOL("vis", cfg.vision_speed, gSaved.vision_speed);
  PUT_BOOL("dms", cfg.dms_off, gSaved.dms_off);
  PUT_BOOL("tsl9", cfg.tsl9, gSaved.tsl9);
  PUT_BOOL("tsl9w", cfg.tsl9_12s, gSaved.tsl9_12s);
  PUT_BOOL("tsl9v", cfg.tsl9_v82, gSaved.tsl9_v82);
  PUT_BOOL("isa", cfg.isa, gSaved.isa);
  PUT_BOOL("ho", cfg.handsoff, gSaved.handsoff);
  if (gSaved.ulc != cfg.ulc) { if (p.putUChar("ulc", cfg.ulc) == 0) ok = false; }
  PUT_BOOL("snooze", cfg.ulc_snooze, gSaved.ulc_snooze);
  PUT_BOOL("gen", cfg.gate_enable, gSaved.gate_enable);
  PUT_BOOL("gbus", cfg.gate_bus, gSaved.gate_bus);
  PUT_BOOL("gfr", cfg.gate_fresh, gSaved.gate_fresh);
  PUT_BOOL("gbrk", cfg.gate_brake, gSaved.gate_brake);
  PUT_BOOL("gadm", cfg.gate_admin, gSaved.gate_admin);
  if (ok) gSaved = cfg;   // 只有全部写成功才推进镜像
  return ok;
}
#undef PUT_BOOL

void settingsSaveNow() {
  Preferences p;
  if (!p.begin(NS, false)) return;
  const bool ok = settingsWrite(p);
  p.end();
  if (ok) gPersistDirty = false;   // 写失败保留 dirty，下一轮重试
}

void settingsMarkDirty() {
  gPersistDirty = true;
  gPersistDueMs = millis() + 500;   // 500 ms 防抖，避免滑块连写 flash
}

// 逐成员比较：结构体可能有 padding，不能用 memcmp
static bool settingsEqual(const Settings &a, const Settings &b) {
  return a.inject == b.inject && a.tlssc_restore == b.tlssc_restore &&
         a.no_reboot == b.no_reboot && a.tlssc_mode == b.tlssc_mode &&
         a.tlssc_bit38 == b.tlssc_bit38 &&
         a.r79 == b.r79 && a.r79_bit18_clear == b.r79_bit18_clear &&
         a.vision_speed == b.vision_speed && a.dms_off == b.dms_off &&
         a.tsl9 == b.tsl9 && a.tsl9_12s == b.tsl9_12s &&
         a.tsl9_v82 == b.tsl9_v82 && a.isa == b.isa &&
         a.handsoff == b.handsoff && a.ulc == b.ulc &&
         a.ulc_snooze == b.ulc_snooze &&
         // 1.0.5 修正：1.0.4 漏了门控 5 键，只改开关时 dirty 会被误判为"没变化"而丢弃
         a.gate_enable == b.gate_enable && a.gate_bus == b.gate_bus &&
         a.gate_fresh == b.gate_fresh && a.gate_brake == b.gate_brake &&
         a.gate_admin == b.gate_admin;
}

void settingsService(uint32_t now) {
  if (gPersistDirty && (int32_t)(now - gPersistDueMs) >= 0) {
    // 没变化就丢弃本次 dirty，不碰 flash
    if (settingsEqual(gSaved, cfg)) { gPersistDirty = false; return; }
    settingsSaveNow();
  }
}

void settingsApplyDefaults() {
  cfg = Settings();   // 结构体默认值：inject=false（LISTEN_ONLY），其余关
  cfgSync();
}

void settingsFactoryReset() {
  Preferences p;
  if (p.begin(NS, false)) {
    p.clear();
    p.end();
  }
  settingsApplyDefaults();
  // 1.0.5：NVS 已整区清空，内存里的 热点密码/热点名称也要同步回默认，
  // 否则重启前那 200 ms 网页仍会显示旧值（重启后 apPassLoad 也会写回默认）。
  strncpy(gApPass, AP_PASS_DEFAULT, AP_PASS_MAX);   gApPass[AP_PASS_MAX] = '\0';
  strncpy(gApSsid, WIFI_SSID_DEFAULT, WIFI_SSID_MAX); gApSsid[WIFI_SSID_MAX] = '\0';
  if (p.begin(NS, false)) {
    p.putString("apkey", gApPass);
    p.putUChar("apv", 5);
    p.putString("apssid", gApSsid);
    p.end();
  }
  gSaved = cfg;       // NVS 已清空，无需再写一遍默认表
  gPersistDirty = false;
}

// ── 1.0.3：配置快照（loop 写 cfg，CAN 任务读 gCanCfg） ──
void cfgSync() {
  portENTER_CRITICAL(&gCfgMux);
  gCanCfg = cfg;
  portEXIT_CRITICAL(&gCfgMux);
}

// ── 1.0.5：热点密码 / 热点名称（统一默认，之后可在网页修改并存 NVS） ──
// 只允许可打印 ASCII 且不含 " 与 \：这两个字符会破坏 stateJson 的 JSON 拼接，
// 控制字符则会污染串口日志。SSID 与密码用同一套校验。
static bool apTextValid(const char *s, size_t minLen, size_t maxLen) {
  if (!s) return false;
  const size_t len = strlen(s);
  if (len < minLen || len > maxLen) return false;
  for (size_t i = 0; i < len; i++) {
    const uint8_t c = (uint8_t)s[i];
    if (c < 0x20 || c > 0x7E || c == '"' || c == '\\') return false;
  }
  return true;
}

static void apCopy(char *dst, size_t cap, const char *src) {
  strncpy(dst, src, cap);
  dst[cap] = '\0';
}

void apPassLoad() {
  Preferences p;
  String s;
  if (p.begin(NS, true)) {
    // 1.0.5 迁移标记：旧版（1.0.3/1.0.4）的 apkey 是首次上电随机生成的 10 位，
    // 升级后不认它，统一回到默认 1234578；用户后来自己改的密码带 apv>=5，不会被动。
    if (p.getUChar("apv", 0) >= 5) s = p.getString("apkey", "");
    p.end();
  }
  if (apTextValid(s.c_str(), AP_PASS_MIN, AP_PASS_MAX)) {
    apCopy(gApPass, AP_PASS_MAX, s.c_str());
    return;
  }
  apCopy(gApPass, AP_PASS_MAX, AP_PASS_DEFAULT);
  if (p.begin(NS, false)) {
    p.putString("apkey", gApPass);
    p.putUChar("apv", 5);
    p.end();
  }
}

bool apPassSet(const char *pass) {
  if (!apTextValid(pass, AP_PASS_MIN, AP_PASS_MAX)) return false;
  Preferences p;
  if (!p.begin(NS, false)) return false;
  const size_t n = p.putString("apkey", pass);
  if (n) p.putUChar("apv", 5);
  p.end();
  if (!n) return false;
  apCopy(gApPass, AP_PASS_MAX, pass);
  return true;
}

void apSsidLoad() {
  Preferences p;
  String s;
  if (p.begin(NS, true)) { s = p.getString("apssid", ""); p.end(); }
  if (apTextValid(s.c_str(), 1, WIFI_SSID_MAX)) {
    apCopy(gApSsid, WIFI_SSID_MAX, s.c_str());
    return;
  }
  apCopy(gApSsid, WIFI_SSID_MAX, WIFI_SSID_DEFAULT);
  if (p.begin(NS, false)) { p.putString("apssid", gApSsid); p.end(); }
}

bool apSsidSet(const char *ssid) {
  if (!apTextValid(ssid, 1, WIFI_SSID_MAX)) return false;
  Preferences p;
  if (!p.begin(NS, false)) return false;
  const size_t n = p.putString("apssid", ssid);
  p.end();
  if (!n) return false;
  apCopy(gApSsid, WIFI_SSID_MAX, ssid);
  return true;
}

// ── 1.0.8：重启黑匣子（对照 Ultra 的 RTC_NOINIT 12 次重启记录，砍成纯观测） ──
// 只记录复位原因 / 上次运行时长 / 空闲堆，不参与任何门控、不写 NVS、不新增帧。
// RTC slow memory 在软件复位 / 深睡唤醒后保留，掉电丢失，属于"有界诊断"而非持久化承诺。
struct BootDiagRecord {
  uint32_t uptimeMs;
  uint32_t freeHeap;
  uint8_t  resetReason;
  uint8_t  reserved[3];
};
struct BootDiagState {
  uint32_t magic;
  uint32_t count;
  BootDiagRecord rec[BOOT_DIAG_CAP];
};
static RTC_NOINIT_ATTR BootDiagState gBootDiag;
static uint32_t gBootDiagLastTickMs = 0;

uint32_t bootDiagCount() {
  return gBootDiag.magic == BOOT_DIAG_MAGIC ? gBootDiag.count : 0;
}

void bootDiagRecord() {
  if (gBootDiag.magic != BOOT_DIAG_MAGIC) {
    memset(&gBootDiag, 0, sizeof(gBootDiag));
    gBootDiag.magic = BOOT_DIAG_MAGIC;
    gBootDiag.count = 0;
  }
  // 上一条槽保存的是"上一次运行"的最后状态，先快照到 Runtime 再覆盖环形槽
  if (gBootDiag.count > 0) {
    const uint8_t prev = fwBootDiagSlot(gBootDiag.count, (uint8_t)BOOT_DIAG_CAP);
    const BootDiagRecord &r = gBootDiag.rec[prev];
    rt.lastResetReason = r.resetReason;
    rt.lastUptimeMs = r.uptimeMs;
    rt.lastFreeHeap = r.freeHeap;
  }
  gBootDiag.count++;
  const uint8_t slot = fwBootDiagSlot(gBootDiag.count, (uint8_t)BOOT_DIAG_CAP);
  gBootDiag.rec[slot].uptimeMs = 0;
  gBootDiag.rec[slot].freeHeap = ESP.getFreeHeap();
  gBootDiag.rec[slot].resetReason = (uint8_t)esp_reset_reason();
  gBootDiag.rec[slot].reserved[0] = gBootDiag.rec[slot].reserved[1] = gBootDiag.rec[slot].reserved[2] = 0;
  rt.bootCount = gBootDiag.count;
  gBootDiagLastTickMs = 0;
}

void bootDiagTick(uint32_t now) {
  if (gBootDiag.magic != BOOT_DIAG_MAGIC || gBootDiag.count == 0) return;
  if ((uint32_t)(now - gBootDiagLastTickMs) < 1000u) return;
  gBootDiagLastTickMs = now;
  const uint8_t slot = fwBootDiagSlot(gBootDiag.count, (uint8_t)BOOT_DIAG_CAP);
  gBootDiag.rec[slot].uptimeMs = now;
  gBootDiag.rec[slot].freeHeap = ESP.getFreeHeap();
}
