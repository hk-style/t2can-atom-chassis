# t2can-atom-chassis

把 [t2can-universal-unlock](https://github.com/06066060606060/t2can-universal-unlock) 的 **Chassis 单路 CAN** 功能 + [t2can-no-reboot](https://github.com/baicyber/t2can-no-reboot) 的 0x331 补发，精简移植到 **M5Stack ATOM Lite (ESP32-PICO-D4) + Atomic CAN Base (CA-IS3050G)**，只接 **X179 的 13/14 脚（Chassis CAN，老款 Model 3/Y SOP6–SOP9）**。

> 当前版本 **1.0.2-chassis**：1.0.1 修正了 0x399 TSL9/ISA 计数+校验+12 s 窗口、AP/NOA 门控并删除 Party-only 帧；1.0.2 追加默认 `LISTEN_ONLY`、发送 5/15/30 ms 有界重试、补发 bus-awake(3 s) 与按成功节流、能力侦听卡片、串口异步输出、Web Origin 校验。变更明细见 [docs/firmware-notes.md](docs/firmware-notes.md)。

## 功能（全部在 Chassis 单路内闭环）

| 功能 | 帧 / 位 | 说明 |
|---|---|---|
| TLSSC Restore + no-reboot | `0x331` | 保留高 2 位，低 6 位 → `0x1B`。缓存进 NVS（每上电最多写 1 次），60 s 窗口 @10 Hz 补发；仅总线在线（2 s 内有非自发帧）时发，车端有帧就让位；`0x331` 消失 ≥15 s 后再现视为休眠唤醒重开窗 |
| TLSSC 开关位 | `0x3FD` mux0 bit38/39 | AP 激活时置位；退出/AP 结束后补发清零帧 |
| EU R79 绕过 | `0x3FD` mux1 bit19 清 | 另：bit47 置 1、可选 bit18 清；AP 门控 |
| 视觉限速解除 | `0x3FD` mux1 bit49 清 | AP 门控 |
| DMS 清除 | `0x3FD` mux1 bit43 清 | 源码动作是**清 0**；AP 门控 |
| ULC 盲区 + Snooze | `0x3F8` byte6 bit4–5（bits 52–53）、`0x3FD` mux1 bit36 置 | 盲区 AP 门控；Snooze 30 s 且需 NOA（0x399 state=5） |
| Hands-Off | `0x3F8` bit14 置 | AP 门控 |
| TSL9 免握 | `0x399` handsOn 2/3/4 → 1 | **AP 前 12 s 窗口**内改写（可关窗口），Extended / V8.2（仅 4→1）可选；改写后 counter+1 并重算 `byte7` |
| ISA 抑制 | `0x399` byte1 bit5 → 1 | AP 激活期间独立于 handsOn；同样 counter+1 + 校验 |
| 档位遥测 | `0x118` | 只读 |
| Web / 按键 / 灯 | — | 见操作指南 |

所有 AP 门控读 `0x399`（3–6 且 1.5 s 新鲜）；T2 标准 3/Y 路由中 `0x399` 在 Chassis CAN B。若“0x399 收帧”为 0，仅 TLSSC Restore 独立可用。

## 硬件与接线

- **MCU**：M5Stack ATOM Lite（ESP32-PICO-D4，4 MB Flash / 520 KB SRAM）
- **CAN**：Atomic CAN Base（CA-IS3050G 隔离收发器，隔离 DC-DC）；`G22=CAN_TX`、`G19=CAN_RX`，对外只接端子 `CANH / CANL`
- **X179**：`13 → CANH`、`14 → CANL`；`20 → GND`；`1/15 → +12V`（经 12V→5V 2A 模块再进 USB-C，切勿直灌）
- **不要另焊 120 Ω**：整车已带终端，13/14 实测约 60 Ω

接线图：[docs/wiring-chassis.svg](docs/wiring-chassis.svg)（预览：[docs/_wiring_preview.html](docs/_wiring_preview.html)）

> **注意**：13/14 为 Chassis 仅适用于老款 3/Y（SOP6–SOP9）。新款 Y/YL 的 X179 13/14 为空位，Chassis 已移至 X177。

## 构建

- 工具链：Arduino CLI + **esp32:esp32 2.0.17**，FQBN `esp32:esp32:m5stack-atom`，`--warnings all` 零警告
- 依赖：仅 `Adafruit NeoPixel` 1.16.0
- 源码在 `atom-chassis-fw/`；网页骨架 `web/shell.html` + `tools/web_app.js` 由 `tools/build_web.py` 合成 `web/index.html` 并 gzip 进 `web_ui.h`

```bash
python atom-chassis-fw/tools/build_web.py
arduino-cli compile --fqbn esp32:esp32:m5stack-atom --warnings all atom-chassis-fw
```

## 烧录

| 文件 | 大小 | 烧录地址 |
|---|---|---|
| `firmware/atom-chassis-fw-1.0.2-merged.bin` | 872,192 B | `0x0`（推荐） |
| `firmware/atom-chassis-fw-1.0.2.bin` | 806,656 B | `0x10000` |

```bash
esptool.py --chip esp32 --baud 460800 write_flash 0x0 firmware/atom-chassis-fw-1.0.2-merged.bin
```

占用：Flash 61%（800,077 B）、RAM 14%（47,088 B）。

## 操作

- 上电：出厂/恢复默认 **LISTEN_ONLY（不注入）**，需短按 G39 或网页显式开启后才是 `INJECT ARMED`；已有 NVS 按上次配置恢复；WiFi 上电恒关；1.5 s 内不处理帧，3 s 内不响应按键
- **G39 短按**：切 CAN 注入（写 NVS）；**长按 1.5 s**：开/关 WiFi AP（`ATOM-CHASSIS` / `chassis123`，`192.168.4.1`）
- 灯（G27）：AP 彩虹 > TLSSC 绿 > 注入失败红 1 Hz 闪 > WiFi 蓝 > 待机红常亮

详细步骤（烧录、台架、上车、排错）见 [docs/operation-guide.md](docs/operation-guide.md)。

## 目录结构

```
atom-chassis-fw/        固件源码（Arduino 草图）
  atom-chassis-fw.ino   入口：按键、灯、任务启动
  config.h              引脚、窗口与版本
  can_link.h            TWAI 驱动、重试/清队列、一次性回显过滤、BUS-OFF 恢复
  features.h            逐帧改写/门控 + no-reboot
  settings.*            NVS 读写与运行统计
  web.h / web_ui.h      Web 服务与 gzip 页面
  web/shell.html        页面骨架
  web/index.html        合成后的页面
  tools/                build_web.py 与 web_app.js
firmware/               预编译 bin（1.0.0 与 1.0.1）
docs/                   核对说明、操作指南、接线图
atom-chassis-webui.html 1.0.0 时期的网页原型（mock 数据，已过时）
```

## 已知限制

- 0x399 在 Chassis B 是 T2 源码路由结论，仍建议上车前 listen-only 确认（网页“0x399 收帧”）
- TSL9 是整帧克隆实现，未含 T2 的多级 TX 队列；R79 未做手动驾驶/Summon 暂停与多段重试
- ULC Snooze 为 30 s 定时保持；TLSSC 未做高速/NOA 门控
- 发送为单次 3 档有界重试（5/15/30 ms），非 T2 多段调度；无 OTA、无抓包页、无登录鉴权（仅 Origin 校验 + AP WPA2）

## 致谢

- [06066060606060/t2can-universal-unlock](https://github.com/06066060606060/t2can-universal-unlock) — 帧逻辑来源
- [baicyber/t2can-no-reboot](https://github.com/baicyber/t2can-no-reboot) — 0x331 补发思路
- [hypery11/flipper-tesla-fsd](https://github.com/hypery11/flipper-tesla-fsd) — 帧参考

## 免责声明

本项目仅供**个人车辆研究、封闭场地测试与学习**使用。修改车辆 CAN 总线可能影响行车安全、保修与法规合规，由此产生的一切后果由使用者自行承担。请勿在公共道路使用。
