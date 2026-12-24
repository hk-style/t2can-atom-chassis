#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
build_web.py — 从 atom-chassis-webui.html 生成固件用的单页，并 gzip 成 web_ui.h

用法:
    python tools/build_web.py
    输入:  ../atom-chassis-webui.html   (工作区根目录的预览页)
    输出:  web/index.html               (接入真实 API 的固件页)
           web_ui.h                     (gzip 字节数组，PROGMEM)
"""
import gzip
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
SRC = os.path.join(os.path.dirname(ROOT), "atom-chassis-webui.html")
JS = os.path.join(HERE, "web_app.js")
OUT_HTML = os.path.join(ROOT, "web", "index.html")
OUT_H = os.path.join(ROOT, "web_ui.h")


def sub_once(pattern, repl, text, flags=0, name=""):
    new, n = re.subn(pattern, repl, text, count=1, flags=flags)
    if n != 1:
        print(f"[warn] pattern not found: {name or pattern[:40]}")
    return new


def main():
    html = open(SRC, encoding="utf-8").read()
    js = open(JS, encoding="utf-8").read()

    # 1. 换掉整段模拟脚本
    html = sub_once(r"<script>.*?</script>", "<script>\n" + js + "\n</script>", html,
                    flags=re.S, name="script block")

    # 2. 去掉“模拟 AP 激活 / 模拟注入失败”两行（仅预览用）
    for title in ("模拟 AP 激活", "模拟注入失败"):
        html = sub_once(
            r'\s*<div class="row"[^>]*>\s*<div class="rl">\s*<div class="rn">' + title +
            r'.*?</div>\s*</div>\s*<label class="sw">.*?</label>\s*</div>',
            "", html, flags=re.S, name=title)

    # 3. 版本号
    html = sub_once(r"fw 0\.1\.0-chassis", "fw 1.0.0-chassis", html, name="fw version")

    # 4. WiFi 提示：写明 AP 名称与密码
    html = sub_once(
        r'<p class="note" id="wifiNote">.*?</p>',
        '<p class="note" id="wifiNote"><b>上电恢复</b>：注入开关及各项功能开关存在 NVS，上电原样恢复，除非手动改动。'
        'WiFi 不保存、上电恒关；G39 长按 1.5 s 打开，AP 名称 <b>ATOM-CHASSIS</b>，密码 <b>chassis123</b>，'
        '浏览器访问 <b>192.168.4.1</b>；再长按关闭，页面会断开。</p>',
        html, flags=re.S, name="wifiNote")

    # 5. DMS 位方向更正：T2 源码 r79DmsNagLabApplyPure 是 clear bit43
    html = sub_once(r"置 bit43，不依赖 Nag 单独屏蔽驾驶员监控提醒。",
                    "清除 bit43（DMS 使能位），不依赖 Nag 单独关闭驾驶员监控提醒。",
                    html, name="dms text")

    # 6. 页脚：把“预览说明”换成真实固件说明
    html = sub_once(
        r'<b>预览说明</b>：.*',
        '<b>固件</b>：ATOM Lite + Atomic CAN Base（CA-IS3050G）单路 Chassis 500 kbps；'
        '本页由设备 192.168.4.1 提供，数据来自 <span style="font-family:var(--mono)">/api/state</span>，'
        '操作走 <span style="font-family:var(--mono)">/api/set</span> 与 '
        '<span style="font-family:var(--mono)">/api/action</span>。',
        html, name="footer note")

    # 7. 头部提示：默认改写后的初始状态说明改为固件行为
    html = sub_once(r'<span class="hint">与网页开关实时同步</span>',
                    '<span class="hint">网页与固件实时同步（700 ms 轮询）</span>', html, name="keys hint")

    os.makedirs(os.path.dirname(OUT_HTML), exist_ok=True)
    open(OUT_HTML, "w", encoding="utf-8", newline="\n").write(html)

    raw = html.encode("utf-8")
    gz = gzip.compress(raw, compresslevel=9, mtime=0)

    lines = []
    lines.append("// 由 tools/build_web.py 自动生成，请勿手改；改 web/index.html 或 tools/web_app.js 后重新生成")
    lines.append("#pragma once")
    lines.append("#include <Arduino.h>")
    lines.append(f"static const size_t INDEX_HTML_RAW_LEN = {len(raw)};")
    lines.append(f"static const size_t INDEX_HTML_GZ_LEN = {len(gz)};")
    lines.append("static const uint8_t INDEX_HTML_GZ[] PROGMEM = {")
    for i in range(0, len(gz), 16):
        chunk = ", ".join(f"0x{b:02X}" for b in gz[i:i + 16])
        lines.append(f"  {chunk},")
    lines.append("};")
    open(OUT_H, "w", encoding="utf-8", newline="\n").write("\n".join(lines) + "\n")

    print(f"html  {len(raw):6d} B  -> {OUT_HTML}")
    print(f"gzip  {len(gz):6d} B  -> {OUT_H}")


if __name__ == "__main__":
    main()
