// settings.cpp — 配置持久化、日志、默认值
#include "settings.h"
#include <stdarg.h>

static const char *NS = "atomch";

Settings cfg;
Runtime rt;
uint32_t gBootMs = 0;
bool gWifiOn = false;
bool gPersistDirty = false;
uint32_t gPersistDueMs = 0;

EventLog gLogs[LOG_CAP];
uint8_t gLogHead = 0;
uint8_t gLogCount = 0;

// 串口日志缓冲：logEvent 可能从 CAN 任务调用，这里只入队；由 loop 的 logFlush() 输出
struct SerialLogItem { uint32_t ms; uint8_t sev; char msg[64]; };
static SerialLogItem gSerQ[12];
static uint8_t gSerHead = 0, gSerTail = 0, gSerCount = 0;

portMUX_TYPE gLogMux = portMUX_INITIALIZER_UNLOCKED;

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
  for (;;) {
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
  if (cfg.ulc > 3) cfg.ulc = 0;
}

void settingsLoad() {
  Preferences p;
  if (!p.begin(NS, true)) return;
  settingsLoadRaw(p);
  p.end();
}

static void settingsWrite(Preferences &p) {
  p.putBool("inject",  cfg.inject);
  p.putBool("t331",    cfg.tlssc_restore);
  p.putBool("noreb",   cfg.no_reboot);
  p.putBool("b38",     cfg.tlssc_bit38);
  p.putBool("r79",     cfg.r79);
  p.putBool("b18",     cfg.r79_bit18_clear);
  p.putBool("vis",     cfg.vision_speed);
  p.putBool("dms",     cfg.dms_off);
  p.putBool("tsl9",    cfg.tsl9);
  p.putBool("tsl9w",   cfg.tsl9_12s);
  p.putBool("tsl9v",   cfg.tsl9_v82);
  p.putBool("isa",     cfg.isa);
  p.putBool("ho",      cfg.handsoff);
  p.putUChar("ulc",    cfg.ulc);
  p.putBool("snooze",  cfg.ulc_snooze);
}

void settingsSaveNow() {
  Preferences p;
  if (!p.begin(NS, false)) return;
  settingsWrite(p);
  p.end();
  gPersistDirty = false;
}

void settingsMarkDirty() {
  gPersistDirty = true;
  gPersistDueMs = millis() + 500;   // 500 ms 防抖，避免滑块连写 flash
}

void settingsService(uint32_t now) {
  if (gPersistDirty && (int32_t)(now - gPersistDueMs) >= 0) {
    settingsSaveNow();
  }
}

void settingsApplyDefaults() {
  cfg = Settings();   // 结构体默认值：注入开、其余关
}

void settingsFactoryReset() {
  Preferences p;
  if (p.begin(NS, false)) {
    p.clear();
    p.end();
  }
  settingsApplyDefaults();
}
