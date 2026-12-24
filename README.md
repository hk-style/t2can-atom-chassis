# atom-chassis-fw

把 [t2can-universal-unlock](https://github.com/06066060606060/t2can-universal-unlock) 的 **Chassis 单路 CAN** 功能 + [t2can-no-reboot](https://github.com/baicyber/t2can-no-reboot) 的 0x331 补发，精简移植到 **M5Stack ATOM Lite (ESP32-PICO-D4) + Atomic CAN Base (CA-IS3050G)**，只接 **X179 的 13/14 脚（Chassis CAN，老款 Model 3/Y SOP6–SOP9）**。

> 仅保留 Chassis 这一路能闭环的功能，Body/Party 侧模块、菜单和网页开关已全部删除。

## 功能

| 功能 | 帧 / 位 | 说明 |
|---|---|---|
| TLSSC Restore + no-reboot | `0x331` | DAS_autopilotConfig 低 6 位 → `0x1B`（高 2 位保留 `0xC0`）。缓存进 NVS，上电 60 s 窗口 @10 Hz 补发，车端有帧就让位；`0x331` 消失 ≥15 s 后再现视为休眠唤醒重开窗 |
| TLSSC 开关位 | `0x3FD` mux0 bit38/39 | 注入 0x331 时同步置位；退出补发时自动清零 |
| EU R79 绕过 | `0x3FD` mux1 bit19 清 | |
| 视觉限速解除 | `0x3FD` mux1 bit49 清 | |
| DMS 清除 | `0x3FD` mux1 bit43 清 | 源码动作是**清 0**，不是置 1 |
| ULC 盲区 + Snooze | `0x3F8` byte6 bit4–5（bits 52–53）、mux1 bit36 置 | 三档盲区 + 30 s Snooze |
| Hands-Off / ISA | `0x3F8` bit14、`0x399` handsOn 置 1、`0x399` ISA `0x20` | 0x399 是否在 Chassis 需实车确认 |
| Nag 扭矩改写 | `0x370` | 15 s 暖机、AP 激活且车速新鲜 (>1 km/h) 才写；`b7=(Σb0..b6+0x73)&0xFF` |
| 遥测 | `0x257` 车速、`0x129` 转向、`0x118` 档位 | 用于网页显示与门控 |

完整逐帧核对表、与 T2 的对应关系及 4 处源码更正见 [docs/firmware-notes.md](docs/firmware-notes.md)。

## 硬件与接线

- **MCU**：M5Stack ATOM Lite（ESP32-PICO-D4，4 MB Flash / 520 KB SRAM）
- **CAN**：Atomic CAN Base（CA-IS3050G 隔离收发器，隔离 DC-DC），引脚固定 **G22=CAN_TX、G19=CAN_RX**，对外只接端子 `CANH / CANL`
- **X179**：`13 → CANH`、`14 → CANL`；`20 → GND`；`1/15 → +12V`（需降压到 5 V 再进 USB-C，切勿直灌）
- **不要另焊 120 Ω**：整车已带终端，13/14 实测约 60 Ω

```
ATOM Lite ──(G22/G19)── Atomic CAN Base ──HT3.96── CANH → X179-13
                                         └─────── CANL → X179-14
```

接线图：[docs/wiring-chassis.svg](docs/wiring-chassis.svg)

> **注意**：13/14 为 Chassis 仅适用于老款 3/Y（SOP6–SOP9）。新款 Y/YL 的 X179 13/14 为空位，Chassis 已移至 X177；上车前先用万用表量 13/14 是否为 ≈60 Ω。

## 构建

- 工具链：Arduino CLI + **esp32:esp32 2.0.17**，FQBN `esp32:esp32:m5stack-atom`
- 依赖：仅 `Adafruit NeoPixel`（1.16.0）
- 源码在 `atom-chassis-fw/`，网页由 `atom-chassis-fw/tools/build_web.py` 生成到 `web/index.html` 并 gzip 进 `web_ui.h`

```bash
arduino-cli compile --fqbn esp32:esp32:m5stack-atom atom-chassis-fw
```

## 烧录

预编译产物在 `firmware/`：

| 文件 | 大小 | 烧录地址 |
|---|---|---|
| `atom-chassis-fw-1.0.0-merged.bin` | 877,728 B | `0x0`（推荐） |
| `atom-chassis-fw-1.0.0.bin` | 812,192 B | `0x10000` |

```bash
esptool.py --chip esp32 --baud 460800 write_flash 0x0 firmware/atom-chassis-fw-1.0.0-merged.bin
```

编译占用：Flash 61%（805,621 B）、RAM 14%（46,332 B）。

## 操作

- 上电：WiFi 关闭，按上次 NVS 配置自动注入（默认注入开）
- **G39 短按**：切换 CAN 注入（写入 NVS 记忆）；**长按 1.5 s**：开/关 WiFi AP（`ATOM-CHASSIS` / `chassis123`，`192.168.4.1`）；上电 3 s 内不响应
- 侧面键为 EN 硬件复位，不可编程
- 灯（G27）：AP 激活彩虹 > 注入失败红闪 > 注入成功绿 > WiFi 开蓝 > 待机红（1 Hz 慢闪）

详细步骤（烧录、台架验证、上车、排错）见 [docs/operation-guide.md](docs/operation-guide.md)。

## 目录结构

```
atom-chassis-fw/        固件源码（Arduino 草图）
  atom-chassis-fw.ino   入口：按键、灯、任务启动
  config.h              引脚与常量
  can_link.h            TWAI 驱动、自发自收过滤、BUS-OFF 恢复
  features.h            逐帧改写逻辑 + no-reboot
  settings.*            NVS 读写与运行统计
  web.h / web_ui.h      Web 配页面与 gzip 资源
  web/index.html        页面（由 tools/build_web.py 生成）
  tools/                页面构建脚本与前端 JS
firmware/               预编译 bin
docs/                   核对说明、操作指南、接线图
```

## 已知限制

- `0x399` 是否出现在本车 Chassis 需 listen-only 抓包确认
- Nag / TSL9 为简化实现，节奏与 T2 原版不完全一致
- 无发送重试、无 OTA、无抓包页、无鉴权
- no-reboot 的真实回显时序与网页加载需台架/实车验证

## 致谢

- [06066060606060/t2can-universal-unlock](https://github.com/06066060606060/t2can-universal-unlock) — 帧逻辑来源
- [baicyber/t2can-no-reboot](https://github.com/baicyber/t2can-no-reboot) — 0x331 补发思路
- [hypery11/flipper-tesla-fsd](https://github.com/hypery11/flipper-tesla-fsd) — 帧参考

## 免责声明

本项目仅供**个人车辆研究、封闭场地测试与学习**使用。修改车辆 CAN 总线可能影响行车安全、保修与法规合规，由此产生的一切后果由使用者自行承担。请勿在公共道路使用。
