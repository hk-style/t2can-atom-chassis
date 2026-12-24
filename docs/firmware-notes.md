# 固件调整说明（1.0.2-chassis）

适用硬件：**M5Stack ATOM Lite（ESP32-PICO-D4）+ Atomic CAN Base（CA-IS3050G）**，只接一路 **Chassis CAN（X179 13/14，老款 Model 3/Y SOP6–SOP9）**，500 kbps。
来源工程：`06066060606060/t2can-universal-unlock` v3.30.3（下称 T2）的 `can_runtime.h` / `vehicle_logic.h` / `can_core.h` / `*_pure.h`；`baicyber/t2can-no-reboot` 的补发思路；`hypery11/flipper-tesla-fsd` 仅作对照。

---

## 零、1.0.1 对评审意见的逐条核实与处理

| # | 评审意见 | 核对 T2 源码结论 | 1.0.1 处理 |
|---|---|---|---|
| 1 | `0x399` 漏计数器与校验；TSL9 无条件永久置 1，缺 12 s 窗口 | 属实。`tsl9_hands_on_0x399_pure.h` 改完 handsOn/ISA 后 `data[6]` 高 4 位 +1，`data[7] = checksum(0x399,data)`；默认 `FIRST_12S` 窗口、`EXTENDED` 序列（2/3/4→1），V8.2 为仅 4→1 | 重写 `handle399()`：AP 会话起点 + 12 s 窗口（可关）、Extended/V8.2 序列可选、ISA 独立于 handsOn、两者修改后统一 counter+1 并重算 `data[7]=(0x03+0x99+Σb0..b6)&0xFF` |
| 2 | AP 门控全押 `0x399`，文档却说 TLSSC/R79 不依赖它 | 门控属实，但 **T2 标准 3/Y profile 的 `0x399` 就在 Chassis CAN B**：`can_runtime.h` 的 CAN B 分支 `case 921` 调 `nagProcessTsl9Twai399()`，且 `nagProcessTsl9Twai399()` 明确要求 `activeCanBIsChassis()`；`0x39B` 只是 Legacy 的 Body 备用路由。此前文档“0x399 是否在 Chassis 待确认 / R79 不依赖 0x399”两处说法都不对 | 文档更正为 T2 路由事实；网页新增 `0x399 收帧` 计数便于上车一眼确认；R79/DMS/视觉限速改为 AP 激活门控，ULC Snooze 改为 NOA（state=5）门控，与 T2 一致。`0x399` 若真的为 0，页面与灯态可直接看出，不会“静默失效” |
| 3 | 扭矩 Nag 拓扑前提不对：T2 `vehicleProfileNagTorqueSupported()` 要求 CAN A=Party；`0x257`/`0x370` 属 Party | 属实。`vehicle_profile.h:151` 要求 `CanAIsParty`；`0x257` 注释为 Party CAN；标准 3/Y Body+Chassis 的免握走 Chassis `0x399` 的 TSL9 | **删除扭矩 Nag（0x370）与 Party 遥测（0x257/0x129）**；免握统一走本路 `0x399` TSL9；只保留 Chassis 上的 `0x118` 档位遥测 |
| 4 | 发送层无 epoch/新鲜度屏障、无重试与队列清理；补发不等总线；回显指纹可能误吞 | 属实（简化版风险） | ① 补发增加“总线在线”门控：最近 2 s 内必须收到过**非自发**帧（`rt.stockRxMs`）；② `canSend` 超时后 `twai_clear_transmit_queue()` + 同链路代次内重试一次，跨代（重装/BUS-OFF）放弃；③ `gLinkEpoch` 在重装/BUS-OFF 时 +1 并清空回显指纹；④ 回显指纹改**一次性消费**（每个 TX 指纹只吞一帧） |
| 5 | NVS 写入更激进：0x331 载荷一变就写 flash | 属实 | `nrPersistIfDirty()` 改为**每次上电最多落盘 1 次**（缓存首个 0x331 补丁载荷），之后不再擦写 flash |


## 零之二、1.0.2 对第二轮评审（P0/P1）的处理

| 项 | 处理 |
|---|---|
| 默认 `LISTEN_ONLY` | `Settings::inject` 出厂默认改 `false`，`settingsLoad()` 缺省也读 `false`；新设备/恢复默认后必须短按 G39 或网页显式开启才重装为 NORMAL。已有 NVS 里保存的 `inject=true` 仍按“保留上次配置”恢复 |
| 发送层有界重试 | `canSend()` 改为 3 次尝试，等待 **5 / 15 / 30 ms**；每次超时先 `twai_clear_transmit_queue()`，链路代次变化或离线立即放弃；累计 `tx_retry` / `tx_retry_fail` |
| 补发节流按成功计 | `nrTick()` 先占“尝试节流”`nrLastTryMs`（失败不推进 `nrBurst` / `nrLastTxMs`）；只有 `canSend` 成功才消耗一个 100 ms 周期与 600 帧额度；`nrArmWindow/nrLeftSec/nrTick` 的窗口字段统一在 `gNrMux` 临界区内读写 |
| bus-awake 门控 | `LINK_LIVE_MS` 由 2 s 提到 **3 s**；`nrTick()` 要求 3 s 内有非自发帧，否则不盲发（冷车/断线不会把 TWAI 推到 BUS-OFF） |
| 能力侦听 | 新增 `rt.seen331/399/3fd/3f8/118/370/39b/257/129`：上电 1.5 s 后收到的非自发帧按 ID 累计；网页新增「总线能力侦听」卡片，绿色=本次上电见过；缺帧功能自然 fail-closed（没有原帧就不会动作） |
| 串口不再阻塞 CAN | `logEvent()` 只写环形日志 + 一个 12 条串口队列（临界区）；新增 `logFlush()` 仅在 `loop()` 里真正 `Serial.printf`，CAN 任务不再直接碰 115200 串口 |
| Web 同源校验 | `/api/set`、`/api/action` 检查 `Origin`：必须缺省（非浏览器）或等于 `http://192.168.4.1` / `http://<Host>`，否则 403 |
| Hands-Off 默认关 | `handsoff` 仍为默认关，网页标注“Chassis 副本未经实车确认，默认关” |

**本轮明确没做（留作后续 / 需额外硬件或抓包）**
- HW4 的 `0x399` 仅 ISA/`0x39B` 分流：T2 v3.30.3 中没有这条分支（标准 profile 的 `0x399` 在 Chassis B 直接当 DAS_status，`0x39B` 是 Legacy Body 路由），本固件目标又是 SOP6–SOP9 老款 3/Y，故未引入未经证实的 HW4 分流。
- `0x370` 扭矩 Nag：要恢复需改接 Party（2/3）并做完整 Mode H/门控；本路（13/14 Chassis）保持删除。
- `0x334` 加速模式、`0x3F8` bit40/41/遥测位、FSD 主开关 bit46/60、`0x318` OTA、`0x39B` Autopark 解析、WebSocket/blackbox/OTA 回滚、host 纯函数单测：未实现，属 P2。

---

## 一、按源码核对后的帧与位

| 功能 | 帧 | 读 / 写 | T2 源码依据 | 本固件 |
|---|---|---|---|---|
| TLSSC Restore | `0x331` | 保留 byte0 高 2 位，低 6 位 → `0x1B`，同帧回显 | `vehicle_logic.h:4105 doInjectTlsscRestore()`；CAN B `can_runtime.h:712` | `handle331()` |
| no-reboot 补发 | `0x331` | 缓存补丁载荷；窗口 60 s、10 Hz、最多 600 帧；车端 2 s 内有帧让位；`0x331` 消失 ≥15 s 后重现 → 重开窗；**仅总线在线时发** | `t2can-no-reboot` 的 `tlssc_replay.h` | `nrLoad()/nrTick()/nrArmWindow()/nrPersistIfDirty()` |
| TLSSC 开关位 | `0x3FD` mux0 | `bit38`、`bit39` 置 1；退出/AP 结束补发一帧 38/39=0；**AP 激活门控** | `vehicle_logic.h:5058 injectTLSSC()` | `handle3FD()` mux0 |
| EU R79 / Summon | `0x3FD` mux1 | `bit19`→0、`bit47`→1，可选 `bit18`→0；**AP 激活门控**（T2 `r79FastReactiveGateOpen()` 内含 AP 门控） | `r79_fixed_policy_pure.h:61`、`vehicle_logic.h:4284` | `handle3FD()` mux1 |
| 视觉限速响应 | `0x3FD` mux1 | 清 `bit49`（byte6 bit1）；**AP 3–6 且新鲜** | `vision_speed_control_pure.h:16 visionControlGatePure()` | 同上，与 R79 合并 |
| DMS 单独关闭 | `0x3FD` mux1 | **清 `bit43`**（byte5 bit3）；AP 激活门控 | `r79_dms_nag_lab_pure.h:10` | 同上 |
| ULC Snooze | `0x3FD` mux1 | 置 `bit36`；**NOA 门控**（`autoBlinkerNOAGateOpen` 要求 state==5）+ 30 s 定时 | `vehicle_logic.h:4069 injectUlcSnooze3fdMux1()` | `apNoaNow()` + 30 s 计时 |
| ULC 盲区强度 | `0x3F8` | `bit52–53`（byte6 bit4–5）= 0/1/2 档；AP 激活门控 | `ulc_compositor_pure.h`、`vehicle_logic.h:3948` | `handle3F8()` |
| Hands-Off | `0x3F8` | 置 `bit14`；AP 激活门控 | `hypery11` 0x3F8 覆盖 | 同上 |
| TSL9 免握 | `0x399` | AP 激活后前 12 s 窗口内，`handsOn=(byte5>>2)&0x0F` 为 2/3/4 → 1（V8.2 仅 4→1）；`byte6` 高 4 位 counter+1；`byte7=(0x03+0x99+Σbyte0..6)&0xFF` | `tsl9_hands_on_0x399_pure.h:133–181`；CAN B `can_runtime.h:716` | `handle399()` |
| ISA 抑制 | `0x399` | AP 激活期间 `byte1 |= 0x20`（bit13）；与 handsOn 独立；同样 counter+1 + 校验 | `isa_suppression_pure.h:7` | 同上 |
| AP 状态 | `0x399` | `byte0 & 0x0F`，3–6 激活；1.5 s 新鲜窗口 | `das_status_pure.h` | `apActiveNow()` / `apNoaNow()` |
| 档位遥测 | `0x118` | `(byte2>>5)&0x07`：1=P 2=R 3=N 4=D | `can_runtime.h:702 case 280`（Chassis B） | `handle118()` |

### 已删除（T2 中属 Party CAN A，本单路不收不发）
`0x370` 扭矩 Nag、`0x257` 车速、`0x129` 转向角；连同对应 NVS 键、网页卡片、滑块与 JSON 字段一并删除。

### 1.0.0 时已核对、本次保持的 4 处更正
1. **DMS 是清 `bit43`**（`r79DmsNagLabApplyPure` 做 `data[5] &= ~(1<<3)`），不是置位。
2. **ULC 盲区位是 bits 52–53 = byte6 bit4–5（掩码 `0x30`）**，不是 50–51。
3. **`0x331` 是保留高 2 位再写低 6 位 `0x1B`**：`(b0 & 0xC0) | 0x1B`。
4. **`0x399` 的校验是加法和**：`(0x03 + 0x99 + Σdata[0..6]) & 0xFF`，**不是** `0x370` 的 `+0x73` 形式。

---

## 二、固件结构

| 文件 | 作用 |
|---|---|
| `atom-chassis-fw.ino` | setup/loop、G39 按键状态机、SK6812 灯效、WiFi AP 开关、NVS 落盘调度 |
| `config.h` | 引脚、窗口阈值、版本号（`1.0.1-chassis`） |
| `can_link.h` | TWAI 500 kbps、LISTEN_ONLY/NORMAL 切换、发送封装（重试/清队列/链路代次）、一次性回显过滤、总线在线判定、BUS-OFF 恢复 |
| `features.h` | 0x331/0x3FD/0x3F8/0x399/0x118 处理、AP/NOA 门控、失败标志、Snooze |
| `settings.cpp/.h` | 配置结构、NVS、运行统计、事件日志（8 条环形） |
| `web.h` + `web_ui.h` | WebServer：`/`、`/api/state`、`/api/set`、`/api/action`；页面 gzip 后约 8.9 KB 存 PROGMEM |
| `web/shell.html` + `tools/web_app.js` + `tools/build_web.py` | 页面骨架、真实前端 JS、合成并 gzip 成 `web/index.html` 与 `web_ui.h` |

### 保留的简化（与 T2 不完全一致，属有意裁减）
| T2 行为 | 本固件 | 影响 |
|---|---|---|
| R79 的模板新鲜度、手动驾驶/Summon 暂停、模式代次与 2 ms/150 ms/340 ms 重试序列 | 只要 AP 激活且功能开启就对 mux1 生效，帧到即回显 | 手动挡/停车期间不写（因 AP 门控）；无 T2 的多段重试时序 |
| TLSSC 的高速门控 / NOA 暂停 | 只要求 AP 激活 | 高速与 NOA 下也保持置位 |
| ULC Snooze 为一次性请求 + 完成握手 | 网页开启后 30 s 内（且 NOA）持续置 bit36 | 行为近似而非 1:1 |
| Summon 模板捕获、双路仲裁、车型 profile 表 | 写死单路 Chassis | 接错总线不生效 |
| 0x3FD/0x3F8/0x399 的 TX epoch 精确屏障 | 简化代次 + 总线在线 + 一次性回显 + 单次重试 | 见 §零-4 |

---

## 三、固件行为细节

**上电顺序**：读 NVS → 读 `c331` 缓存 → 按 `inject` 决定 TWAI 初始模式 → 起 CAN 任务 → 若 `tlssc_restore && no_reboot` 开 60 s 补发窗口（`gBootMs+2 s` 起，且总线在线才发）。**上电 1.5 s 内的帧只收不处理**。

**总线在线判定**：`rt.stockRxMs` 只在收到**非自发**帧时刷新；`canLinkLive(now)` = 2 s 内有非自发帧。`nrTick()` 与失败灯判定都用它，避免休眠/线束未接时盲发把错误计数堆到 BUS-OFF。

**发送层**：`canSend()` 在 `tx_queue_len=8` 上以 2 ms 超时发送；`ESP_ERR_TIMEOUT` 且链路代次未变时 `twai_clear_transmit_queue()` 后重试一次；重装驱动或 BUS-OFF 恢复时代次 +1（作废跨代重试与回显指纹）。

**自回显过滤**：每次 TX 成功登记 `(id, dlc, 8 字节, 80 ms)`，RX 命中即吞掉并**作废该指纹**（一次性）；同一指纹的原生帧不会被连续误吞。

**AP / NOA 门控**：`apActiveNow()` = `0x399` 的 state 3–6 且 1.5 s 内收到；`apNoaNow()` = state 5 且新鲜。TLSSC 开关位、R79、DMS、视觉限速、0x3F8、TSL9、ISA 全部以 AP 为前置；ULC Snooze 额外要求 NOA。**`0x331` TLSSC Restore 与 no-reboot 不依赖 0x399。**

**TSL9 窗口**：首次进入 AP 激活（inactive→active，或 `0x399` 中断超过 1.5 s 后重新激活）记为该次 AP 会话起点；默认只在之后 12 s 内把 handsOn 2/3/4 改为 1；可在网页关闭窗口（AP 全程改写）或切 V8.2（仅 4→1）。ISA 不受窗口影响。

**0x399 改写**：counter 在 `data[6]` 高 4 位 +1；checksum 重算覆盖整帧 `data[0..6]`；每次只发一帧合并后的副本（handsOn 与 ISA 同帧完成）。

**BUS-OFF**：每 500 ms 查状态；`BUS_OFF` → 代次 +1、清发送队列、清回显指纹、`twai_initiate_recovery()`；`STOPPED` → `twai_start()`。

**NVS 键（命名空间 `atomch`）**

| 键 | 类型 | 默认 | 含义 |
|---|---|---|---|
| `inject` | bool | true | 总注入（G39 短按） |
| `t331` | bool | false | TLSSC Restore |
| `noreb` | bool | false | no-reboot 补发 |
| `b38` | bool | false | TLSSC 开关位 |
| `r79` / `b18` | bool | false | R79 绕过 / 清 bit18 |
| `vis` / `dms` | bool | false | 视觉限速 / DMS 关闭 |
| `tsl9` | bool | false | TSL9 免握 |
| `tsl9w` | bool | true | TSL9 仅前 12 s 窗口 |
| `tsl9v` | bool | false | TSL9 V8.2 序列（仅 4→1） |
| `isa` / `ho` | bool | false | ISA 抑制 / Hands-Off |
| `ulc` | uchar | 0 | 0 STOCK / 1 STD / 2 AGGR / 3 MAD MAX |
| `snooze` | bool | false | ULC Snooze（30 s） |
| `c331` | string | — | 16 位 hex，补丁后 `0x331` 载荷（每上电最多写 1 次） |

> 1.0.0 遗留键 `nag`/`nmin`/`nmax`/`wmin`/`wmax`/`nref` 不再读取，留在 NVS 无害；“恢复默认设置”会整区清空。

**写 flash 策略**：网页开关/滑块改动经 500 ms 防抖写 NVS（仅 loop 任务）；`c331` 每上电最多写 1 次；CAN 任务从不碰 flash。

**失败判定（红 1 Hz 慢闪）**：`inject && tlssc_restore` 且 3 s 内有非自发帧、但 8 s 内无一次成功 `0x331` 回显。

---

## 四、编译信息（1.0.2）

| 项 | 值 |
|---|---|
| 工具链 | Arduino-ESP32 core **2.0.17** + arduino-cli 1.6.1，FQBN `esp32:esp32:m5stack-atom`，`--warnings all` 零警告 |
| 依赖库 | Adafruit NeoPixel 1.16.0（仅此一项） |
| 程序空间 | 800 077 B（**61%**） |
| 全局 RAM | 47 088 B（**14%**） |
| 应用 bin | `firmware/atom-chassis-fw-1.0.2.bin`，806 656 B，烧 `0x10000` |
| 合并 bin | `firmware/atom-chassis-fw-1.0.2-merged.bin`，872 192 B，烧 `0x0`（推荐） |
| SHA-256 | app `4767265f6764df6c3bb5214c2ee96c93ba150beac239e065893650b426fc4eca`<br>merged `a71c4e41052c1c41f0bbd50555e9081f971953d4dc3b6715d25a4779162f3f19` |

---

## 五、已知限制 / 上车前验证

1. **只适用于老款 3/Y（SOP6–SOP9）X179 13/14（Chassis）**；新款 Y/YL 的 13/14 为空位（Chassis 在 X177）。
2. **0x399 在 Chassis B 是 T2 源码结论，但仍建议上车前 listen-only 确认**：看网页“0x399 收帧”是否增长；若为 0，所有 AP 门控功能（TLSSC 开关位/R79/DMS/视觉/0x3F8/TSL9/ISA）都不会动作，仅 `0x331` TLSSC Restore + no-reboot 独立可用。
3. TSL9 语义按 T2 默认（Extended 2/3/4→1 + 前 12 s），但本固件是整帧克隆而非 T2 的收改发多级队列，实车交互需台架验证。
4. R79 未做 T2 的手动驾驶/Summon 暂停与多段重试；ULC Snooze 是 30 s 定时保持。
5. 没有 OTA、抓包、鉴权（AP 有 WPA2 密码）；升级只能 USB 重烧。
6. 网页无登录，AP 开启时同网段设备都能改开关。
