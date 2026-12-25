# t2can-atom-chassis

把 [t2can-universal-unlock](https://github.com/06066060606060/t2can-universal-unlock) 的 **Chassis 单路 CAN** 功能 + [t2can-no-reboot](https://github.com/baicyber/t2can-no-reboot) 的 0x331 补发，精简移植到 **M5Stack ATOM Lite (ESP32-PICO-D4) + Atomic CAN Base (CA-IS3050G)**，只接 **X179 的 13/14 脚（Chassis CAN，老款 Model 3/Y SOP6–SOP9）**。

> 当前版本 **1.0.8-chassis**：1.0.1 修正 0x399 TSL9/ISA 计数+校验+12 s 窗口；1.0.2 加默认 `LISTEN_ONLY`、有界重试、bus-awake、能力侦听、串口异步；1.0.3 补统一 TX 门控、驱动失败重装、看门狗 + deadman、配置快照、Web CSRF；1.0.4 对照 T2CAN Universal v3.30.3 做语义纠偏、加 0x145 刹车互锁与门控开关（总闸/bus/fresh/brake/admin，默认全开，存 NVS）、对齐 `tlssc_replay` 补发参数；1.0.5 统一默认 热点密码 `1234578`、热点名称可改，两者存 NVS 并可在网页保存；1.0.6 对照 T2 `can_runtime.h` 补运行时纪律：RX 带预算批量排空、TWAI alerts 事件驱动、独立监督任务区分车辆休眠与 CAN 任务僵死；1.0.7 收缩开机时序：上电静默 1.5 s → 100 ms、补发窗口从上电立即起算、车端 0x331 让位 2 s → 100 ms、快速期 20 → 40 Hz；**1.0.8 对照 Tesla-P4CAN-Ultra 搬入可闭环验证的 0x331 补发纪律：四种 byte0 覆写策略、10 s 有界盲发 / 2.5 s 原厂帧新鲜 / 休眠后连续 2 帧唤醒确认、门控遥测与 RTC_NOINIT 12 次重启黑匣子；未实车验证的功能一律未纳入**。变更明细见 [docs/firmware-notes.md](docs/firmware-notes.md)。

## 功能（全部在 Chassis 单路内闭环）

| 功能 | 帧 / 位 | 说明 |
|---|---|---|
| TLSSC Restore + no-reboot | `0x331` | 保留高 2 位，低 6 位 → `0x1B`。缓存进 NVS（每上电最多写 1 次），60 s 窗口补发（**前 5 s 40 Hz、之后 10 Hz**，最多 800 帧）；仅在统一 TX 门控放行且总线在线（3 s 内有非自发帧）时发，车端帧后仅避让 100 ms；`0x331` 消失 >6 s 重现、任意帧静默 >6 s 恢复、或链路代次变化时重开窗 |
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

## 安全性与稳定性（1.0.8）

- 所有发送收敛到 `canSend()`，先过 `fw_pure.h` 的 `fwTxBlockReason()`：总闸 → 驱动就绪（硬件底线）→ 3 s bus-awake → ECHO 帧 25 ms 新鲜度 → `0x145` 刹车互锁（250 ms）→ `0x318` 管理性保持与 3 s 冷却；拦截原因在网页「安全门控」卡片可见
- **门控可配置**：网页「门控设置」卡片提供 `gate_enable`/`gate_bus`/`gate_fresh`/`gate_brake`/`gate_admin` 五个开关，默认全开并存 NVS；驱动就绪闸不提供开关（关了物理上也发不出去）
- **1.0.4 语义纠偏**：`0x39B` 在 T2 Universal 中是 Legacy Body 上的 DAS_status 网关翻译路由（按车型 profile 选择），**不是 Autopark**，本固件只侦听不解析；`0x318` 只作通用「管理性保持」输入（字段来自 flipper，Universal 无车端 OTA 安装解析）
- 每次上电一律 LISTEN_ONLY，若上次保存了注入开，等总线稳定观察 2 s 后才自动武装 NORMAL
- 驱动安装失败每 1 s 重装；`esp_task_wdt` 任务看门狗；错误计数持续 >96 → deadman 自动退回 LISTEN_ONLY
- **1.0.6 运行时纪律**：RX 队列 128 + 每轮最多排空 32 帧（`fwDrainAllowed` 有界，同批共用保守 `rx_ms`）；`twai_read_alerts` 事件驱动取代 500 ms 轮询，BUS-OFF 下一轮即恢复并作废在途 epoch；独立 `canSupervisorTask` 用 3 s 任务心跳区分「Tesla 正常休眠」（只被动等待、不降级）与「CAN 任务僵死」（重装驱动 + 降级，TWDT 5 s 兜底），网页「安全门控」卡可见监督状态、排空峰值与告警计数
- **1.0.7 开机时序**：上电静默 1500 → 100 ms（首帧到达即视为总线稳定）、补发窗口从上电立即起算、车端 `0x331` 让位 2000 → 100 ms、快速期 20 → 40 Hz 且帧上限 600 → 800；**武装策略未动**（仍 LISTEN_ONLY + 2 s 稳定观察后重装 NORMAL）
- `cfg` 快照化（loop 写、CAN 任务读 `gCanCfg`）；Web 仅 POST + Origin + CSRF token，重启/重置需确认 token；1.0.5 起 热点密码统一默认 `1234578`、热点名称可改
- 1.0.5 顺手修：`settingsEqual()` 补上门控 5 键，避免只改开关时 dirty 被误判为"没变化"而不落盘；密码/SSID 输入限可打印 ASCII 且排除 `"` 与 `\`，防止破坏 `stateJson`
- **1.0.8 补发纪律**：`0x331` 四种 byte0 覆写策略（`0x1B` / `0x12` / `low3=3` / `low3=2`，网页可选、存 NVS、切换即作废旧缓存）；补发门控 `off / stock / boot_prime / sleep_blocked`：10 s 有界盲发、2.5 s 原厂帧新鲜、休眠 ≥6 s 后需 2.5 s 内连续 2 帧原厂 `0x331` 才恢复补发（首帧即时回显不受影响）；RTC_NOINIT 12 次重启黑匣子为纯观测。依据 Ultra `eap_anti_restart.h` / `service_settings.h`，全部纯逻辑经 host 单测闭环
- host 侧纯函数单测：`python tests/test_fw_pure.py`（**102 用例**，含 C 头契约、1.0.5 配网契约、1.0.6 运行时纪律、1.0.7 开机时序与 1.0.8 补发纪律的行为/契约检查）

## WiFi 配网（1.0.5）

- 默认热点 `ATOM-CHASSIS`、默认 **热点密码 `1234578`**（不再随机生成）；上电 WiFi 恒关，长按 G39 1.5 s 开启
- 网页「设备操作」里按 **热点名称 → 热点密码** 顺序排列，可分别修改（名称 1–32 字符、密码 8–32 字符），点「修改」即写 NVS，掉电不丢，**下次开 AP 生效**；改完需重新连 WiFi
- 新增 NVS 键：`apssid`（string，热点名称）、`apv`（uchar，1.0.5 迁移标记）；旧版随机 `apkey` 在升级后首次上电会被重置为默认密码，用户自己改过的密码带 `apv>=5` 不受影响
- 串口启动日志会打印当前热点名称与 热点密码；「恢复默认设置」清 NVS 后两者回到默认值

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
| `firmware/atom-chassis-fw-1.0.8-merged.bin` | 888,224 B | `0x0`（推荐） |
| `firmware/atom-chassis-fw-1.0.8.bin` | 822,688 B | `0x10000` |

```bash
esptool.py --chip esp32 --baud 460800 write_flash 0x0 firmware/atom-chassis-fw-1.0.8-merged.bin
```

占用：Flash 62%（813,105 B）、RAM 14%（47,376 B），零警告。SHA-256：app `f3e52b61…ee6b7c9`、merged `5260ed45…d7ace6e9`。

## 操作

- 上电：**一律先 LISTEN_ONLY**；出厂/恢复默认需短按 G39 或网页显式开启，已有 NVS 存了注入开则等总线稳定 2 s 后自动武装；WiFi 上电恒关；上电 100 ms 内不处理帧（1.0.7 前是 1.5 s），3 s 内不响应按键
- **G39 短按**：切 CAN 注入（写 NVS）；**长按 1.5 s**：开/关 WiFi AP（默认 `ATOM-CHASSIS` / 密码 `1234578`，串口日志可见，热点名称与密码都可在网页「设备操作」修改并存 NVS；`192.168.4.1`）
- 灯（G27）：AP 彩虹 > TLSSC 绿 > 注入失败红 1 Hz 闪 > WiFi 蓝 > 待机红常亮

详细步骤（烧录、台架、上车、排错）见 [docs/operation-guide.md](docs/operation-guide.md)。

## 目录结构

```
atom-chassis-fw/        固件源码（Arduino 草图）
  atom-chassis-fw.ino   入口：按键、灯、任务启动
  config.h              引脚、窗口与版本
  can_link.h            TWAI 驱动、统一 TX 门控 + 可配置开关、刹车源、重试/清队列、回显过滤、看门狗、deadman
  fw_pure.h             纯函数（校验和/计数器/新鲜度/门控/刹车/能力），固件与 host 单测共用
  features.h            逐帧改写/门控 + no-reboot
  settings.*            NVS 读写、配置快照、运行统计
  web.h / web_ui.h      Web 服务与 gzip 页面
  web/shell.html        页面骨架
  web/index.html        合成后的页面
  tools/                build_web.py 与 web_app.js
firmware/               预编译 bin（1.0.0 / 1.0.1 / 1.0.2 / 1.0.3 / 1.0.4 / 1.0.5 / 1.0.6 / 1.0.7 / 1.0.8）
tests/                  host 纯函数单测（test_fw_pure.py，102 用例）
docs/                   核对说明、操作指南、接线图
atom-chassis-webui.html 1.0.0 时期的网页原型（mock 数据，已过时）
```

## 已知限制

- 0x399 在 Chassis B 是 T2 源码路由结论，仍建议上车前 listen-only 确认（网页“0x399 收帧”）
- TSL9 是整帧克隆实现，未含 T2 的多级 TX 队列；R79 未做手动驾驶/Summon 暂停与多段重试
- ULC Snooze 为 30 s 定时保持；TLSSC 未做高速/NOA 门控
- **1.0.7 未做 P0-2**：上电仍先 LISTEN_ONLY、等总线稳定 2 s 后重装 NORMAL，故首帧补丁约在 2.2 s（1.0.6 约 3.6 s），**仍非上游的百毫秒级**；删掉 1.5 s 静默后，上电抖动靠 `TWAI_ALERT_BUS_ERROR` 与 BUS-OFF 恢复兜底。车机读配置窗口的实际长度仍缺实车抓包确认；1.0.8 新增的 0x331 策略与休眠门控同样只做源码级 + host 逻辑验证，除 `0x1B` 外的策略与 2.5 s / 10 s / 2 帧参数未经本车型实车标定，见 [docs/firmware-notes.md](docs/firmware-notes.md) 零之八。
- 发送为 3 档有界重试（5/15/30 ms），非 T2 的 2 ms/150 ms/340 ms 多段时序屏障与 `canTxBarrier` 的 freshMask/epoch 语义；无 OTA 升级、无抓包/blackbox、无登录鉴权（POST + Origin + CSRF + AP WPA2）
- **1.0.6**：TWAI 不提供入队时间戳，同批帧共用「排空批次起点」作保守 `rx_ms`，最坏排队延迟由 `RX_DRAIN_BUDGET=32` 与 `TX_FRESH_MS=25` 共同约束；独立监督任务只观测与请求重装，不主动销毁/重建 CAN 任务，真僵死由 TWDT 5 s 兜底
- `0x318` 管理性保持、`0x145` 刹车位布局与 `0x39D` IBST_status 均未经实车抓包确认（0x39D 只计数不参与阻塞）；`0x3FD` / `0x3F8` / `0x331` 是否有 counter/CRC 亦未确认；缺帧时对应门控不误触发（fail-closed）

## 致谢

- [06066060606060/t2can-universal-unlock](https://github.com/06066060606060/t2can-universal-unlock) — 帧逻辑来源
- [baicyber/t2can-no-reboot](https://github.com/baicyber/t2can-no-reboot) — 0x331 补发思路
- [hypery11/flipper-tesla-fsd](https://github.com/hypery11/flipper-tesla-fsd) — 帧参考

## 免责声明

本项目仅供**个人车辆研究、封闭场地测试与学习**使用。修改车辆 CAN 总线可能影响行车安全、保修与法规合规，由此产生的一切后果由使用者自行承担。请勿在公共道路使用。
