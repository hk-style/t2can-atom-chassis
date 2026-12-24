#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
build_web.py — 把页面骨架与前端脚本合成固件单页，并 gzip 成 web_ui.h

用法:
    python tools/build_web.py
    输入:  web/shell.html    (HTML + CSS 骨架，含 <!--APP_SCRIPT--> 占位)
           tools/web_app.js  (真实 /api/state /api/set /api/action 前端)
    输出:  web/index.html    (合成后的固件页)
           web_ui.h          (gzip 字节数组，PROGMEM)
"""
import gzip
import os

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
SHELL = os.path.join(ROOT, "web", "shell.html")
JS = os.path.join(HERE, "web_app.js")
OUT_HTML = os.path.join(ROOT, "web", "index.html")
OUT_H = os.path.join(ROOT, "web_ui.h")
PLACEHOLDER = "<!--APP_SCRIPT-->"


def main():
    shell = open(SHELL, encoding="utf-8").read()
    js = open(JS, encoding="utf-8").read()
    if shell.count(PLACEHOLDER) != 1:
        raise SystemExit(f"shell.html 必须恰好包含 1 个 {PLACEHOLDER}")
    html = shell.replace(PLACEHOLDER, "<script>\n" + js + "\n</script>")

    open(OUT_HTML, "w", encoding="utf-8", newline="\n").write(html)

    raw = html.encode("utf-8")
    gz = gzip.compress(raw, compresslevel=9, mtime=0)

    lines = []
    lines.append("// 由 tools/build_web.py 自动生成，请勿手改；改 web/shell.html 或 tools/web_app.js 后重新生成")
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
