(function(){
  "use strict";
  const $ = function(id){ return document.getElementById(id); };
  const qsa = function(sel){ return Array.prototype.slice.call(document.querySelectorAll(sel)); };
  let S = {};

  function esc(s){
    return String(s).replace(/&/g,"&amp;").replace(/</g,"&lt;").replace(/>/g,"&gt;");
  }

  function post(path, params){
    const p = Object.assign({}, params);
    if(S.csrf) p.t = S.csrf;          // 1.0.3：所有写操作自动回带 CSRF token
    const body = Object.keys(p).map(function(k){
      return encodeURIComponent(k) + "=" + encodeURIComponent(p[k]);
    }).join("&");
    return fetch(path, {
      method: "POST",
      headers: {"Content-Type": "application/x-www-form-urlencoded"},
      body: body
    }).then(function(r){ return r.json(); }).catch(function(){ return null; });
  }

  function setKey(k, v){
    return post("/api/set", {k:k, v:String(v)}).then(function(r){ poll(); return r; });
  }

  /* ── 开关（wifi 只能由 G39 长按切换，网页只读） ── */
  qsa("input[type=checkbox][data-key]").forEach(function(inp){
    inp.addEventListener("change", function(){
      const k = inp.dataset.key;
      if(k === "wifi"){ inp.checked = !inp.checked; return; }
      setKey(k, inp.checked ? "1" : "0");
    });
  });

  /* ── 1.0.8：0x331 byte0 覆写策略 ── */
  $("selTlsscMode").addEventListener("change", function(){
    setKey("tlssc_mode", $("selTlsscMode").value);
  });

  /* ── ULC 四档 ── */
  qsa("#segUlc button").forEach(function(b){
    b.addEventListener("click", function(){ setKey("ulc", b.dataset.ulc); });
  });

  /* ── 立即补发 ── */
  $("btnBurst").addEventListener("click", function(){
    post("/api/action", {do:"burst"}).then(poll);
  });

  /* ── 设备操作：两步确认 ── */
  function armConfirm(btn, label, action){
    let armed = false, t = null;
    btn.addEventListener("click", function(){
      if(!armed){
        armed = true;
        btn.textContent = "再点一次确认";
        btn.style.color = "#ef5b5b";
        t = setTimeout(function(){
          armed = false; btn.textContent = label; btn.style.color = "";
        }, 3000);
        return;
      }
      clearTimeout(t); armed = false;
      btn.textContent = label; btn.style.color = "";
      action();
    });
  }
  armConfirm($("btnReboot"), "重启", function(){
    $("opsNote").textContent = "设备软重启中… 约 3 秒后自动恢复，页面会短暂断开。";
    post("/api/action", {do:"reboot", confirm:S.csrf});
  });
  armConfirm($("btnFactory"), "重置", function(){
    $("opsNote").textContent = "NVS 已清空，设备重启中… 之后回到出厂值（WiFi 关、注入关/LISTEN_ONLY、其余关）。";
    post("/api/action", {do:"factory", confirm:S.csrf});
  });

  /* ── 1.0.5：热点密码 / 热点名称修改（存 NVS，下次开 AP 生效） ── */
  const TXT_OK = /^[\x20-\x7E]+$/;   // 与固件 apTextValid 一致：可打印 ASCII，排除 " 与 \
  function textValid(v){ return TXT_OK.test(v) && v.indexOf('"') < 0 && v.indexOf("\\") < 0; }

  $("btnApPass").addEventListener("click", function(){
    const v = $("apPassInput").value.trim();
    if(v.length < 8 || v.length > 32 || !textValid(v)){
      $("apPassNote").textContent = "热点密码需 8–32 个可打印字符（不含引号/反斜杠）"; return;
    }
    setKey("ap_pass", v).then(function(r){
      $("apPassNote").textContent = (r && r.ok) ? "已保存到 NVS，下次长按开 AP 生效，需重新连 WiFi"
                                               : "保存失败：请检查输入或稍后重试";
    });
  });
  $("btnApSsid").addEventListener("click", function(){
    const v = $("apSsidInput").value.trim();
    if(v.length < 1 || v.length > 32 || !textValid(v)){
      $("apPassNote").textContent = "热点名称需 1–32 个可打印字符（不含引号/反斜杠）"; return;
    }
    setKey("ap_ssid", v).then(function(r){
      $("apPassNote").textContent = (r && r.ok) ? "热点名称已保存到 NVS，下次长按开 AP 生效"
                                               : "保存失败：请检查输入或稍后重试";
    });
  });

  const LED_TXT = {
    rainbow:["彩虹跑马灯 · AP 运行中","0x399 报告 AP 激活，最高优先级。"],
    green:["绿色 · TLSSC 注入成功","TLSSC Restore 已启用，0x331 改写回显成功。"],
    "red-blink":["红 1 Hz 慢闪 · 注入失败","TLSSC 已启用但 0x331 未成功回显 / 总线异常。"],
    blue:["蓝色 · WiFi AP","配网页在线；关闭 WiFi 后回落为待机红常亮。"],
    red:["红色常亮 · 上电待机","未注入或未启用 TLSSC / WiFi。"]
  };

  let lastLogSig = "";

  function render(){
    if(!S || typeof S.fw === "undefined") return;

    qsa("input[type=checkbox][data-key]").forEach(function(inp){
      const k = inp.dataset.key;
      inp.checked = !!S[k];
      inp.disabled = (k === "wifi");
    });

    $("subline").textContent = "X179 13/14 · " + S.bus + " · " + S.bitrate + " kbps · fw " + S.fw;
    $("pillMode").textContent = S.inject ? "INJECT ARMED" : "LISTEN ONLY";
    $("pillMode").className = "pill" + (S.inject ? " armed" : "");

    $("vRx").textContent = S.rx;
    $("vTx").textContent = S.tx;
    $("vErr").textContent = S.err;
    $("vAp").textContent = S.ap;
    $("cellTx").className = "cell" + (S.inject ? " warn" : "");
    $("vAp").parentElement.className = "cell" + (S.ap !== "OFF" ? " ok" : "");

    let ledKey = "red";
    if(S.ap !== "OFF") ledKey = "rainbow";
    else if(S.tlssc_restore && S.inject && S.c331_fail) ledKey = "red-blink";
    else if(S.tlssc_restore && S.inject && (S.c331_cnt > 0 || S.c331_ok)) ledKey = "green";
    else if(S.wifi) ledKey = "blue";
    $("led").className = "led " + ledKey;
    $("ledState").textContent = LED_TXT[ledKey][0];
    $("ledHint").textContent = LED_TXT[ledKey][1];

    $("c331Raw").textContent = S.c331_raw;
    $("c331Cnt").textContent = S.c331_cnt;
    const win = $("cNrWin");
    if(S.no_reboot && S.tlssc_restore && S.nr_left > 0){
      win.className = "chip warn";
      win.innerHTML = "补发窗口 <b>" + Number(S.nr_left).toFixed(1) + "s</b>";
    } else {
      win.className = "chip";
      win.innerHTML = "补发窗口 <b>—</b>";
    }
    $("btnBurst").disabled = !(S.tlssc_restore && S.inject);

    /* 1.0.8：覆写策略 / 补发门控 / 重启黑匣子 */
    const MODE_TXT = ["0x1B", "0x12", "low3=3", "low3=2"];
    const mode = typeof S.tlssc_mode === "number" ? S.tlssc_mode : 0;
    $("selTlsscMode").value = String(mode);
    $("c331Patch").textContent = MODE_TXT[mode] || MODE_TXT[0];
    const gate = S.nr_gate || 0;
    const gateTxt = gate === 1 ? "原厂帧新鲜" : gate === 2 ? "上电盲发" :
                    gate === 3 ? "休眠阻塞" : "未启用";
    $("cNrGate").className = "chip" + (gate === 1 ? " good" : gate === 3 ? " warn" : "");
    $("cNrGate").innerHTML = "补发门控 <b>" + gateTxt + "</b>";
    $("cNrGate").title = "状态=" + (S.nr_gate_name || "off") +
      " · 待唤醒确认=" + (S.nr_wake_pending ? "是" : "否") +
      " · 10 s 有界盲发 / 2.5 s 新鲜 / 连续 2 帧确认";
    $("cBootDiag").innerHTML = "启动 <b>#" + (S.boot_count || 0) + "</b>";
    $("cBootDiag").title = "上次复位原因=" + (S.last_reset_reason || 0) +
      " · 运行时长=" + Math.round((S.last_uptime_ms || 0) / 1000) + " s" +
      " · 空闲堆=" + (S.last_free_heap || 0) + " B（RTC_NOINIT，掉电丢失）";

    $("cOwn").className = "chip" + (S.owned ? " good" : "");
    $("cOwn").innerHTML = "归属 <b>" + (S.owned ? "OWNED" : "STOCK") + "</b>";
    $("c38Cnt").textContent = S.c38;
    $("c38Clr").textContent = S.c38_clr;

    $("c399Rx").textContent = S.c399_rx;
    $("c399Ho").textContent = S.c399_ho;
    $("c399Isa").textContent = S.c399_isa;
    $("cDasHands").textContent = S.das_hands;

    qsa("#segUlc button").forEach(function(b){
      b.className = (b.dataset.ulc === S.ulc) ? "on" : "";
    });

    $("tGear").textContent = (S.gear && S.gear !== "?") ? S.gear : "—";
    $("tDas").textContent = S.das;

    /* 1.0.3：安全门控 */
    $("secArmed").className = "chip" + (S.armed ? " warn" : " good");
    $("secArmed").innerHTML = "驱动 <b>" + (S.armed ? "NORMAL" : "LISTEN_ONLY") + "</b>";
    $("secAdmin").className = "chip" + (S.admin_hold ? " warn" : "");
    $("secAdmin").innerHTML = "管理性保持 <b>" + (S.admin_hold ? "保持中" : "空闲") + "</b>";
    $("secBrake").className = "chip" + (S.brake_blocking ? " warn" : " good");
    $("secBrake").innerHTML = "刹车互锁 <b>" + (S.brake_blocking ? "阻塞" : "放行") + "</b>";
    $("secBrake").title = "源=" + (S.brake_source === 1 ? "0x145" : S.brake_source === 2 ? "0x39D" : "无") + " · 0x39D 仅侦听";
    const bd = S.tx_block_driver || 0, bb = S.tx_block_bus || 0, bf = S.tx_block_fresh || 0,
          bk = S.tx_block_brake || 0, ba = S.tx_block_admin || 0, bx = S.tx_block_disabled || 0;
    const blocks = bd + bb + bf + bk + ba + bx;
    $("secBlocks").className = "chip" + (blocks > 0 ? " warn" : "");
    $("secBlocks").innerHTML = "拦截 <b>" + blocks + "</b>";
    $("secBlocks").title = "driver=" + bd + " bus=" + bb + " fresh=" + bf +
      " brake=" + bk + " admin=" + ba + " disabled=" + bx;
    $("secQueue").innerHTML = "RX 积压 <b>" + (S.rx_queue_high || 0) + "</b>";
    $("secFail").innerHTML = "安装失败 <b>" + (S.install_fail || 0) + "</b>";
    $("secDead").className = "chip" + ((S.deadman_trips || 0) > 0 ? " warn" : "");
    $("secDead").innerHTML = "deadman <b>" + (S.deadman_trips || 0) + "</b>";
    /* 1.0.6：链路监督 / 批量排空 / alerts 事件驱动 */
    const sup = S.sup_state || 0;
    const supTxt = sup === 1 ? "休眠等待" : sup === 2 ? "僵死重装" : "活跃";
    $("secSup").className = "chip" + (sup === 2 ? " warn" : sup === 1 ? "" : " good");
    $("secSup").innerHTML = "链路监督 <b>" + supTxt + "</b>";
    $("secSup").title = "休眠次数=" + (S.sleep_episodes || 0) +
      " · 心跳超时=" + (S.sup_hb_timeouts || 0) +
      " · BUS-OFF 恢复=" + (S.bus_off_recover || 0);
    $("secDrain").innerHTML = "排空峰值 <b>" + (S.rx_drain_max || 0) + "</b>";
    $("secDrain").title = "每轮上限 32 帧 · RX 队列 128 · 同批共用保守 rx_ms";
    const alerts = (S.rx_queue_full || 0) + (S.tx_alert_fail || 0) +
                   (S.bus_err_alerts || 0) + (S.bus_off_recover || 0);
    $("secAlerts").className = "chip" + (alerts > 0 ? " warn" : "");
    $("secAlerts").innerHTML = "告警 <b>" + alerts + "</b>";
    $("secAlerts").title = "RX 满=" + (S.rx_queue_full || 0) +
      " · TX 失败=" + (S.tx_alert_fail || 0) + " · 总线错=" + (S.bus_err_alerts || 0) +
      " · BUS-OFF=" + (S.bus_off_recover || 0);
    $("apPassTxt").textContent = S.ap_pass || "—";
    $("apSsidTxt").textContent = S.ap_ssid || "—";

    [["cap331","seen331","0x331"],["cap399","seen399","0x399"],["cap3fd","seen3fd","0x3FD"],
     ["cap3f8","seen3f8","0x3F8"],["cap118","seen118","0x118"],["cap145","seen145","0x145"],
     ["cap318","seen318","0x318"],["cap39d","seen39d","0x39D"],
     ["cap370","seen370","0x370"],["cap39b","seen39b","0x39B"],["cap257","seen257","0x257"],
     ["cap129","seen129","0x129"]
    ].forEach(function(cap){
      const el = $(cap[0]); const n = S[cap[1]] || 0;
      el.className = "chip" + (n > 0 ? " good" : "");
      el.innerHTML = cap[2] + " <b>" + n + "</b>";
    });

    /* 事件日志（固件侧环形缓冲，最新在前） */
    const logs = S.logs || [];
    const sig = logs.map(function(l){ return l.t + l.m; }).join("|");
    if(sig !== lastLogSig){
      lastLogSig = sig;
      const logEl = $("log");
      logEl.innerHTML = "";
      logs.forEach(function(l){
        const li = document.createElement("li");
        li.innerHTML = "<time>" + esc(l.t) + "</time>" + esc(l.m);
        if(l.c === "warn") li.style.color = "#f0a63a";
        if(l.c === "bad")  li.style.color = "#ef5b5b";
        logEl.appendChild(li);
      });
    }
    $("dot").style.background = "#2fe08a";
  }

  function poll(){
    fetch("/api/state", {cache:"no-store"})
      .then(function(r){ return r.json(); })
      .then(function(j){ S = j; render(); })
      .catch(function(){ $("dot").style.background = "#ef5b5b"; });
  }

  poll();
  setInterval(poll, 700);
})();
