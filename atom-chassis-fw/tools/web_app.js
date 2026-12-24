(function(){
  "use strict";
  const $ = function(id){ return document.getElementById(id); };
  const qsa = function(sel){ return Array.prototype.slice.call(document.querySelectorAll(sel)); };
  const SLIDER_LABEL = {
    nag_torque_min:"vTmin", nag_torque_max:"vTmax",
    nag_wait_min:"vWmin", nag_wait_max:"vWmax", nag_refractory:"vRef"
  };
  let S = {};

  function esc(s){
    return String(s).replace(/&/g,"&amp;").replace(/</g,"&lt;").replace(/>/g,"&gt;");
  }

  function post(path, params){
    const body = Object.keys(params).map(function(k){
      return encodeURIComponent(k) + "=" + encodeURIComponent(params[k]);
    }).join("&");
    return fetch(path, {
      method: "POST",
      headers: {"Content-Type": "application/x-www-form-urlencoded"},
      body: body
    }).then(function(r){ return r.json(); }).catch(function(){ return null; });
  }

  function setKey(k, v){
    return post("/api/set", {k:k, v:String(v)}).then(poll);
  }

  /* ── 开关（wifi 只能由 G39 长按切换，网页只读） ── */
  qsa("input[type=checkbox][data-key]").forEach(function(inp){
    inp.addEventListener("change", function(){
      const k = inp.dataset.key;
      if(k === "wifi"){ inp.checked = !inp.checked; return; }
      setKey(k, inp.checked ? "1" : "0");
    });
  });

  /* ── ULC 四档 ── */
  qsa("#segUlc button").forEach(function(b){
    b.addEventListener("click", function(){ setKey("ulc", b.dataset.ulc); });
  });

  /* ── 滑块（250 ms 防抖，避免连写 NVS） ── */
  const sliderTimers = {};
  qsa("input[type=range][data-num]").forEach(function(r){
    r.addEventListener("input", function(){
      const k = r.dataset.num;
      const lab = SLIDER_LABEL[k];
      if(lab) $(lab).textContent = parseFloat(r.value).toFixed(2);
      clearTimeout(sliderTimers[k]);
      sliderTimers[k] = setTimeout(function(){ setKey(k, r.value); }, 250);
    });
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
    post("/api/action", {do:"reboot"});
  });
  armConfirm($("btnFactory"), "重置", function(){
    $("opsNote").textContent = "NVS 已清空，设备重启中… 之后回到出厂值（WiFi 关、注入开、其余关）。";
    post("/api/action", {do:"factory"});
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

    $("cOwn").className = "chip" + (S.owned ? " good" : "");
    $("cOwn").innerHTML = "归属 <b>" + (S.owned ? "OWNED" : "STOCK") + "</b>";
    $("c38Cnt").textContent = S.c38;
    $("c38Clr").textContent = S.c38_clr;

    $("cNagNow").textContent = (S.nag_now === null) ? "— Nm" : Number(S.nag_now).toFixed(2) + " Nm";
    $("cNagLvl").textContent = S.nag_lvl;
    $("cNagEcho").textContent = S.nag_echo;
    $("cNagDas").textContent = S.das_hands;

    qsa("input[type=range][data-num]").forEach(function(r){
      const k = r.dataset.num;
      const lab = SLIDER_LABEL[k];
      if(lab) $(lab).textContent = Number(S[k]).toFixed(2);
      if(document.activeElement !== r) r.value = S[k];
    });

    qsa("#segUlc button").forEach(function(b){
      b.className = (b.dataset.ulc === S.ulc) ? "on" : "";
    });

    $("tSpd").innerHTML = Math.round(S.speed) + "<small>kph</small>";
    $("tSteer").innerHTML = Number(S.steer).toFixed(1) + "<small>°</small>";
    $("tGear").textContent = S.gear;
    $("tDas").textContent = S.das;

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
