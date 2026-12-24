// ─────────────────────────────────────────────────────────────
// web.h — 最小 Web 服务（STA 不需要，只做 AP 上的 192.168.4.1）
//   GET  /                → gzip 后的单页仪表板
//   GET  /api/state       → 全量 JSON（字段名与页面 S 对象一致）
//   POST /api/set  k=&v=  → 单个开关/滑块
//   POST /api/action do=  → burst | reboot | factory
// ─────────────────────────────────────────────────────────────
#pragma once
#include <WiFi.h>
#include <WebServer.h>
#include "settings.h"
#include "features.h"
#include "web_ui.h"

static WebServer gServer(80);
static bool gServerStarted = false;

// ── JSON 转义 ──
static String jsonEsc(const char *s) {
  String o;
  for (; *s; ++s) {
    char c = *s;
    if (c == '"' || c == '\\') { o += '\\'; o += c; }
    else if ((uint8_t)c >= 0x20) o += c;
  }
  return o;
}

static const char *ulcName(uint8_t v) {
  switch (v) {
    case 1: return "STANDARD";
    case 2: return "AGGRESSIVE";
    case 3: return "MADMAX";
    default: return "STOCK";
  }
}

static String stateJson() {
  const uint32_t now = millis();
  char num[128];
  String s;
  s.reserve(1100);
  s += '{';
  s += "\"fw\":\"" FW_VERSION "\",";
  s += "\"bus\":\"Chassis\",\"bitrate\":500,";
  s += "\"wifi\":"; s += (gWifiOn ? "true" : "false"); s += ',';
  s += "\"inject\":"; s += (cfg.inject ? "true" : "false"); s += ',';
  s += "\"rx\":"; s += String((unsigned long)rt.rxRate); s += ',';
  s += "\"tx\":"; s += String((unsigned long)rt.txRate); s += ',';
  s += "\"err\":"; s += String((unsigned long)rt.errCount); s += ',';
  s += "\"ap\":\""; s += (apActiveNow(now) ? "ACTIVE" : "OFF"); s += "\",";

  s += "\"tlssc_restore\":"; s += (cfg.tlssc_restore ? "true" : "false"); s += ',';
  s += "\"no_reboot\":"; s += (cfg.no_reboot ? "true" : "false"); s += ',';
  snprintf(num, sizeof(num), "\"0x%02X\"", (unsigned)(rt.c331Raw & 0xFFu));
  s += "\"c331_raw\":"; s += num; s += ',';
  s += "\"c331_cnt\":"; s += String((unsigned long)rt.c331Cnt); s += ',';
  s += "\"c331_ok\":"; s += (rt.c331OkMs != 0 ? "true" : "false"); s += ',';
  s += "\"c331_fail\":"; s += (rt.c331Fail ? "true" : "false"); s += ',';
  s += "\"nr_left\":"; s += String(nrLeftSec(now), 1); s += ',';
  s += "\"nr_sent\":"; s += String((unsigned long)rt.nrSent); s += ',';

  s += "\"tlssc_bit38\":"; s += (cfg.tlssc_bit38 ? "true" : "false"); s += ',';
  s += "\"owned\":"; s += (rt.owned ? "true" : "false"); s += ',';
  s += "\"c38\":"; s += String((unsigned long)rt.c38); s += ',';
  s += "\"c38_clr\":"; s += String((unsigned long)rt.c38Clr); s += ',';

  s += "\"r79\":"; s += (cfg.r79 ? "true" : "false"); s += ',';
  s += "\"r79_bit18_clear\":"; s += (cfg.r79_bit18_clear ? "true" : "false"); s += ',';
  s += "\"vision_speed\":"; s += (cfg.vision_speed ? "true" : "false"); s += ',';
  s += "\"dms_off\":"; s += (cfg.dms_off ? "true" : "false"); s += ',';

  s += "\"tsl9\":"; s += (cfg.tsl9 ? "true" : "false"); s += ',';
  s += "\"tsl9_12s\":"; s += (cfg.tsl9_12s ? "true" : "false"); s += ',';
  s += "\"tsl9_v82\":"; s += (cfg.tsl9_v82 ? "true" : "false"); s += ',';
  s += "\"isa\":"; s += (cfg.isa ? "true" : "false"); s += ',';
  s += "\"handsoff\":"; s += (cfg.handsoff ? "true" : "false"); s += ',';
  s += "\"ulc\":\""; s += ulcName(cfg.ulc); s += "\",";
  s += "\"ulc_snooze\":"; s += (cfg.ulc_snooze ? "true" : "false"); s += ',';
  s += "\"c399_rx\":"; s += String((unsigned long)rt.c399Rx); s += ',';
  s += "\"c399_ho\":"; s += String((unsigned long)rt.c399Ho); s += ',';
  s += "\"c399_isa\":"; s += String((unsigned long)rt.c399Isa); s += ',';
  s += "\"das_hands\":"; s += String((unsigned)rt.dasHands); s += ',';

  s += "\"tx_retry\":"; s += String((unsigned long)rt.txRetry); s += ',';
  s += "\"tx_retry_fail\":"; s += String((unsigned long)rt.txRetryFail); s += ',';
  s += "\"echo_filtered\":"; s += String((unsigned long)rt.echoFiltered); s += ',';
  s += "\"nr_writes\":"; s += String((unsigned long)rt.nrWrites); s += ',';
  s += "\"seen331\":"; s += String((unsigned long)rt.seen331); s += ',';
  s += "\"seen399\":"; s += String((unsigned long)rt.seen399); s += ',';
  s += "\"seen3fd\":"; s += String((unsigned long)rt.seen3fd); s += ',';
  s += "\"seen3f8\":"; s += String((unsigned long)rt.seen3f8); s += ',';
  s += "\"seen118\":"; s += String((unsigned long)rt.seen118); s += ',';
  s += "\"seen370\":"; s += String((unsigned long)rt.seen370); s += ',';
  s += "\"seen39b\":"; s += String((unsigned long)rt.seen39b); s += ',';
  s += "\"seen257\":"; s += String((unsigned long)rt.seen257); s += ',';
  s += "\"seen129\":"; s += String((unsigned long)rt.seen129); s += ',';
  s += "\"gear\":\""; s += (char)rt.gear; s += "\",";
  s += "\"das\":"; s += String((unsigned long)rt.apState);

  // 事件日志（最新在前）
  s += ",\"logs\":[";
  portENTER_CRITICAL(&gLogMux);
  uint8_t cnt = gLogCount;
  uint8_t head = gLogHead;
  for (uint8_t i = 0; i < cnt; i++) {
    const uint8_t idx = (uint8_t)((head + LOG_CAP - 1 - i) % LOG_CAP);
    const EventLog &e = gLogs[idx];
    const uint32_t sec = e.ms / 1000u;
    snprintf(num, sizeof(num), "{\"t\":\"%02lu:%02lu\",\"m\":\"", (unsigned long)(sec / 60u), (unsigned long)(sec % 60u));
    if (i) s += ',';
    s += num;
    s += jsonEsc(e.msg);
    s += "\",\"c\":\"";
    s += (e.sev == 2 ? "bad" : e.sev == 1 ? "warn" : "");
    s += "\"}";
  }
  portEXIT_CRITICAL(&gLogMux);
  s += "]}";
  return s;
}

// ── 参数应用 ──
static bool applySetting(const String &k, const String &v) {
  const bool b = (v == "1" || v == "true" || v == "on");

  if (k == "inject") {
    if (cfg.inject != b) {
      cfg.inject = b;
      gWantNormal = b;
      if (!b) { gTlsOwned = false; rt.owned = false; }
      else if (cfg.tlssc_restore && cfg.no_reboot) nrArmWindow(millis(), 0);
      logEvent(b ? 1 : 0, b ? "注入 ON → INJECT ARMED（NVS）" : "注入 OFF → LISTEN ONLY（NVS）");
    }
  } else if (k == "tlssc_restore") {
    if (cfg.tlssc_restore != b) {
      cfg.tlssc_restore = b;
      logEvent(0, "TLSSC Restore %s · 0x331 低6位→0x1B", b ? "ON" : "OFF");
      if (b && cfg.no_reboot) nrArmWindow(millis(), 0);
    }
  } else if (k == "no_reboot") {
    if (cfg.no_reboot != b) {
      cfg.no_reboot = b;
      logEvent(0, "no-reboot 补发 %s", b ? "ON（60 s @10Hz）" : "OFF");
      if (b && cfg.tlssc_restore) nrArmWindow(millis(), 0);
    }
  } else if (k == "tlssc_bit38") {
    if (cfg.tlssc_bit38 != b) {
      cfg.tlssc_bit38 = b;
      logEvent(b ? 1 : 0, b ? "TLSSC 开关位 ON · 0x3FD mux0 bit38+39" : "TLSSC 开关位 OFF · 下一帧补发 38/39=0");
    }
  } else if (k == "r79") {
    if (cfg.r79 != b) { cfg.r79 = b; logEvent(b ? 1 : 0, "R79 绕过 %s", b ? "ON · clear bit19 / set bit47" : "OFF"); }
  } else if (k == "r79_bit18_clear") {
    cfg.r79_bit18_clear = b; logEvent(0, "清除 bit18 %s", b ? "ON" : "OFF");
  } else if (k == "vision_speed") {
    cfg.vision_speed = b; logEvent(0, "视觉限速响应 %s", b ? "ON" : "OFF");
  } else if (k == "dms_off") {
    cfg.dms_off = b; logEvent(b ? 1 : 0, "DMS 关闭（clear bit43）%s", b ? "ON" : "OFF");
  } else if (k == "tsl9") {
    cfg.tsl9 = b; logEvent(b ? 1 : 0, "TSL9 免握（0x399 handsOn→1）%s", b ? "ON" : "OFF");
  } else if (k == "tsl9_12s") {
    cfg.tsl9_12s = b; logEvent(0, "TSL9 窗口：%s", b ? "AP 前 12 s" : "AP 全程");
  } else if (k == "tsl9_v82") {
    cfg.tsl9_v82 = b; logEvent(0, "TSL9 序列：%s", b ? "V8.2（仅 4→1）" : "Extended（2/3/4→1）");
  } else if (k == "isa") {
    cfg.isa = b; logEvent(0, "ISA 抑制 %s", b ? "ON" : "OFF");
  } else if (k == "handsoff") {
    cfg.handsoff = b; logEvent(b ? 1 : 0, "Hands-Off 0x3F8 bit14 %s", b ? "ON" : "OFF");
  } else if (k == "ulc") {
    uint8_t nv = 0;
    if (v == "STANDARD") nv = 1;
    else if (v == "AGGRESSIVE") nv = 2;
    else if (v == "MADMAX") nv = 3;
    if (cfg.ulc != nv) { cfg.ulc = nv; logEvent(1, "ULC 盲区 → %s", ulcName(nv)); }
  } else if (k == "ulc_snooze") {
    cfg.ulc_snooze = b;
    if (b) { snoozeArm(millis()); logEvent(1, "ULC Snooze ON（%lu s，需 AP state=5）", (unsigned long)(ULC_SNOOZE_MS / 1000)); }
    else { gSnoozeUntilMs = 0; logEvent(0, "ULC Snooze OFF"); }
  } else {
    return false;
  }
  settingsMarkDirty();
  return true;
}

// ── 同源校验：POST 带 Origin 时必须来自本 AP 地址，挡住跨站表单/脚本 ──
static bool originOk() {
  if (!gServer.hasHeader("Origin")) return true;   // 非浏览器 / 同源 GET 表单未带 Origin
  const String o = gServer.header("Origin");
  if (o == "http://192.168.4.1") return true;
  if (gServer.hasHeader("Host") && o == "http://" + gServer.header("Host")) return true;
  return false;
}

// ── HTTP 处理 ──
static void handleRoot() {
  gServer.sendHeader("Content-Encoding", "gzip");
  gServer.sendHeader("Cache-Control", "no-store");
  gServer.send_P(200, "text/html", (PGM_P)INDEX_HTML_GZ, INDEX_HTML_GZ_LEN);
}

static void handleState() {
  gServer.sendHeader("Cache-Control", "no-store");
  gServer.send(200, "application/json", stateJson());
}

static void handleSet() {
  if (!originOk()) {
    gServer.send(403, "application/json", "{\"ok\":false,\"why\":\"origin\"}");
    return;
  }
  if (!gServer.hasArg("k") || !gServer.hasArg("v")) {
    gServer.send(400, "application/json", "{\"ok\":false}");
    return;
  }
  const bool ok = applySetting(gServer.arg("k"), gServer.arg("v"));
  gServer.send(ok ? 200 : 400, "application/json", ok ? "{\"ok\":true}" : "{\"ok\":false}");
}

static void handleAction() {
  if (!originOk()) {
    gServer.send(403, "application/json", "{\"ok\":false,\"why\":\"origin\"}");
    return;
  }
  const String a = gServer.arg("do");
  if (a == "burst") {
    if (!cfg.tlssc_restore || !cfg.inject) {
      gServer.send(409, "application/json", "{\"ok\":false,\"why\":\"need tlssc_restore+inject\"}");
      return;
    }
    nrArmWindow(millis(), 0);
    logEvent(1, "手动补发：60 s @10Hz");
    gServer.send(200, "application/json", "{\"ok\":true}");
  } else if (a == "reboot") {
    logEvent(1, "软重启（NVS 保留）");
    gServer.send(200, "application/json", "{\"ok\":true}");
    delay(200);
    ESP.restart();
  } else if (a == "factory") {
    settingsFactoryReset();
    logEvent(2, "恢复默认设置：NVS 已清空，即将重启");
    gServer.send(200, "application/json", "{\"ok\":true}");
    delay(200);
    ESP.restart();
  } else {
    gServer.send(400, "application/json", "{\"ok\":false}");
  }
}

static void webBegin() {
  if (gServerStarted) return;
  gServer.on("/", HTTP_GET, handleRoot);
  gServer.on("/api/state", HTTP_GET, handleState);
  gServer.on("/api/set", HTTP_POST, handleSet);
  gServer.on("/api/set", HTTP_GET, handleSet);
  gServer.on("/api/action", HTTP_POST, handleAction);
  gServer.onNotFound([]() { gServer.send(404, "text/plain", "not found"); });
  gServer.begin();
  gServerStarted = true;
}

static void webStop() {
  if (!gServerStarted) return;
  gServer.stop();
  gServerStarted = false;
}

static void webLoop() {
  if (gWifiOn && gServerStarted) gServer.handleClient();
}
