# 固件调整说明（1.0.0-chassis）

适用硬件：**M5Stack ATOM Lite（ESP32-PICO-D4）+ Atomic CAN Base（CA-IS3050G）**，只接一路 **Chassis CAN（X179 13/14）**，500 kbps。
来源工程：`06066060606060/t2can-universal-unlock` v3.30.3（下称 T2）的 `vehicle_logic.h` / `can_core.h` / 纯函数头文件；`baicyber/t2can-no-reboot` 的 `tlssc_replay.h`；`hypery11/flipper-tesla-fsd` 的 `m5stack-atom` 构建（只作对照，未采用其代码）。

---

## 一、按源码重新核对的帧与位（逐条对过）

| 功能 | 帧 | 读 / 写 | 源码依据 | 固件实现 |
|---|---|---|---|---|
| TLSSC Restore | `0x331` | 保留 byte0 高 2 位，低 6 位 → `0x1B`，同帧回显 | `vehicle_logic.h:4105 doInjectTlsscRestore()` | `handle331()` |
| no-reboot 补发 | `0x331` | 缓存补丁后载荷；窗口 60 s、10 Hz、最多 600 帧；车端 2 s 内有帧就让位；`0x331` 消失 ≥15 s 后重现 → 重开窗 | `tlssc_replay.h` 的 `TLS_NR_*` 常量与 `tlsNrTick()` | `nrLoad()/nrTick()/nrArmWindow()`，缓存写入 NVS 键 `c331` |
| TLSSC 开关位 | `0x3FD` mux0 | `bit38`、`bit39` 同时置 1；退出时补发一帧 38/39=0 | `vehicle_logic.h:5058 injectTLSSC()` | `handle3FD()` mux0 分支（`gTlsOwned` 记录归属，退出清零） |
| EU R79 / Summon | `0x3FD` mux1 | `bit19`→0（`UI_applyEceR79`）、`bit47`→1（`UI_hardCoreSummon`），可选 `bit18`→0 | `r79_fixed_policy_pure.h:61 r79FixedApplyBitsPure()` | `handle3FD()` mux1 分支 |
| 视觉限速响应 | `0x3FD` mux1 | 清 `bit49`（= byte6 bit1），AP 3–6 才做 | `vision_speed_control_pure.h:24 visionControlApplyPure()` | 同上，与 R79 合并在同一帧 |
| DMS 单独关闭 | `0x3FD` mux1 | **清 `bit43`**（byte5 bit3） | `r79_dms_nag_lab_pure.h:10 r79DmsNagLabApplyPure()` | 同上 |
| ULC Snooze | `0x3FD` mux1 | 置 `bit36` | `vehicle_logic.h:4069 injectUlcSnooze3fdMux1()` | 同上，限时 30 s |
| ULC 盲区强度 | `0x3F8` | `bit52–53`（byte6 bit4–5）= 0 STD / 1 AGGR / 2 MAD MAX；AP 激活才做 | `ulc_compositor_pure.h:75 ulcCompose3f8Pure()` | `handle3F8()` |
| Hands-Off | `0x3F8` | 置 `bit14` | `hypery11` `fsd_handler.cpp` 的 0x3F8 覆盖 | 同上 |
| Nag Killer | `0x370` | 扭矩 `raw=((byte2&0x0F)<<8)|byte3`，`Nm = raw*0.01 − 20.5`；`byte4` bits6–7 = handsOnLevel（置 1）；`byte6` 低 4 位计数 +1；`byte7 = (Σbyte0..6 + 0x73) & 0xFF` | `can_core.h:1998–2010`；暖机 15 s `can_core.h:785` | `handle370()` |
| TSL9 免握 | `0x399` | `handsOn = (byte5 >> 2) & 0x0F` 强制 1；AP 3–6 | `das_status_pure.h:23` | `handle399()` |
| ISA 抑制 | `0x399` | `byte1 |= 0x20`；AP 3–6 且原来为 0 才写 | `isa_suppression_pure.h:7` | 同上 |
| AP 状态 | `0x399` | `byte0 & 0x0F`，3–6 视为 AP 激活（1.5 s 新鲜窗口） | `das_status_pure.h` | `handle399()` → `apActiveNow()` |
| 遥测 | `0x257` / `0x129` / `0x118` | 车速 `raw*0.08−40`（raw=`((b1>>4)&0x0F)|b2<<4`）；转向 `(int16)(b1<<8|b0)/10`；档位 `(b2>>5)&0x07`（1P/2R/3N/4D） | `runtime_gate_pure.h:82`、`can_core.h:1607`、`vehicle_logic.h:3137` | `handle257/129/118()` |

### 核对后更正的 4 处（与之前口头结论不同，以源码为准）

1. **DMS 是“清 bit43”，不是“置 bit43”**。T2 的 `r79DmsNagLabApplyPure()` 做的是 `data[5] &= ~(1<<3)`。网页文案已改为“清除 bit43”。
2. **ULC 盲区位是 `52–53`（byte6 bit4–5）**，不是 50–51；50–51 是 Model S 的 `0x3E8` 布局。另：`bit15` 是 ULC Off-Highway、`bit56` 是 Off-Highway ALC、`bit1` 是 Confirm-Free，本固件只做盲区那两位。
3. **`0x370` 的校验不是通用加法校验**，而是 `(Σ byte0..6 + 0x73) & 0xFF`；`teslaAdditiveChecksumPure()`（只加 ID 两字节）不适用于它，用错会被车端丢帧。
4. **`0x331` 低 6 位是 `0x1B`，不是整字节替换**：高 2 位必须保留（`(b0 & 0xC0) | 0x1B`），否则其它配置位被清掉。

### 与之前说法一致、本次确认无误的

- `0x3FD` mux 取 `data[0] & 0x07`；mux0 = TLSSC 开关位、mux1 = R79/Summon/视觉/DMS。
- `0x3F8` 的 bit 号与 byte 对应：bit52–53 → byte6 的高 4 位里的 bit4–5（`0x30` 掩码）。
- `0x399` 的 byte0 低 4 位是 AP 状态、byte5 的 bit2–5 是 handsOn。
- Nag 模式下转速/AP 门槛：AP 3–6、上电 ≥15 s、车速新鲜（<1.5 s）且 >1 km/h 才发。

---

## 二、固件结构（与 T2 的对应关系）

| 文件 | 作用 | 对应 T2 |
|---|---|---|
| `atom-chassis-fw.ino` | setup/loop、G39 按键状态机、SK6812 灯效、WiFi AP 开关、NVS 落盘调度 | `T2CAN-Universal-*.ino` 的主循环 |
| `can_link.h` | TWAI 500 kbps、LISTEN_ONLY/NORMAL 运行时切换、发送封装、自回显过滤、1 s 统计、BUS-OFF 自动恢复、CAN 任务（core 0） | `can_runtime.h` 的单路简化 |
| `features.h` | 8 个帧处理函数 + 分发 + 失败标志 + Snooze 计时 | `vehicle_logic.h` / `can_core.h` 的相关函数 |
| `settings.cpp/.h` | 配置结构、NVS、事件日志（8 条环形） | T2 的 `Preferences` + 诊断计数 |
| `web.h` + `web_ui.h` | WebServer：`/`、`/api/state`、`/api/set`、`/api/action`；页面 gzip 后 9 KB 存 PROGMEM | `web_api.h` + `index_html.h` |

### 保留并原样照搬的逻辑
- 所有位操作的目标位、方向与帧号（见上表）。
- no-reboot 的窗口参数（60 s / 100 ms / 600 帧 / 2 s 让位 / 15 s 唤醒）。
- 0x331 缓存只在载荷变化时写 NVS，且由 loop 任务落盘（CAN 任务不碰 flash）。

### 改写/简化的逻辑（重要，别当成 1:1 移植）
| T2 原逻辑 | 本固件 | 影响 |
|---|---|---|
| Mode H Rev.4 事件引擎（ramp-in/interact/ramp-out、不应期、双阈值、反向载波、停止载体帧） | **精简随机游走**：每 `[wait_min,wait_max]` 换一次目标扭矩（符号每次翻转），幅度在 `[torque_min,torque_max]` 均匀随机，之后每帧回显该值 + handsOn=1 | 参数语义保留，但波形不是 T2 的多段斜坡；不发送“停止载体帧” |
| TSL9 多帧序列握手（v8.2 / extended、12 s 降级窗口、课题路由） | AP 激活期间把 `0x399` handsOn 字段置 1 | 不等同 T2 的 TSL9，仅“免握”效果近似 |
| 0x3FD/0x3F8 的静默窗口、重试、epoch 屏障、模板捕获 | 收到原帧立即回显，失败只计数 | 总线拥塞时没有重试；依赖 CAN 硬件队列（tx_queue_len=8） |
| ULC Snooze 为门/取消触发的一次性请求 | 网页开关 + 30 s 自动过期 | 行为是“持续 30 s 置 bit36” |
| TLSSC 开关位有高速门控与 NOA 暂停 | 只要求 AP 激活（3–6） | 高速上也会保持置位 |
| DMS 的 Nag 组合策略、R79 的手动挡暂停、模板新鲜度 | 未做；R79 只要开启就对 mux1 生效 | 停车/手动挡期间也会改写 mux1 |
| 车型 profile 表（6 种）、双路仲裁 | 写死单路 Chassis | 不可切车型；接错总线全部不生效 |
| Web 仪表板的 LAB/抓包/BLE/S3XY/日志上传/DS 相机 | 全部删除 | Flash 从 1.58 MB 降到 0.79 MB |

### 已删除的模块（不在 Chassis 上或本固件不需要）
自动打灯变道（`0x24A`/`0x249`/`0x3F8` 方向校验，跨 Body+VH）、Pedal Map / AP Drive Profile（`0x334`，Body）、电池预热（`0x082` 等，Body）、AP Right Scroll（`0x3C2`，Body）、Service Mode（`0x339`，Body）、Country/Map 伪装（`0x7FF`/`0x238`，Party）、自动变道使能 `0x293`、绿灯续行 `0x25D`、Continuous AP（T2 自己就排除了 YL 且要双路）、S3XY BLE、抓包与 LAB、所有模拟/教学性代码。

---

## 三、固件行为细节

**上电顺序**：读 NVS → 按 `inject` 决定 TWAI 初始模式（开=NORMAL，关=LISTEN_ONLY）→ 起 CAN 任务 → 若 `tlssc_restore && no_reboot` 则 2 s 后开补发窗口。**上电 1.5 s 内收到的帧一律不处理**（等收发器与总线电平稳定）。

**自回显过滤**：TWAI 在 NORMAL 模式下会把自己发出的帧也收进 RX 队列；固件对最近 6 条 TX 做 `(id, dlc, 8 字节, 80 ms)` 指纹比对，命中即跳过，避免“回显→再回显”死循环。

**模式切换**：`inject` 变化时不原地改寄存器，而是 `twai_stop → uninstall → 按新模式重装 → start`（在 CAN 任务内完成），切换期间丢帧属正常。

**BUS-OFF**：每 500 ms 查 `twai_get_status_info()`，`BUS_OFF` 调 `twai_initiate_recovery()`，`STOPPED` 重新 `twai_start()`，并记一条 `ERR` 日志。

**NVS 键（命名空间 `atomch`）**

| 键 | 类型 | 默认 | 含义 |
|---|---|---|---|
| `inject` | bool | true | 总注入（短按 G39 改） |
| `t331` | bool | false | TLSSC Restore |
| `noreb` | bool | false | no-reboot 补发 |
| `b38` | bool | false | TLSSC 开关位 |
| `r79` / `b18` | bool | false | R79 / 清 bit18 |
| `vis` / `dms` | bool | false | 视觉限速 / DMS 关闭 |
| `nag` | bool | false | Nag Killer |
| `nmin` `nmax` `wmin` `wmax` `nref` | float | 1.80/2.60/0.90/3.00/0.60 | Nag 参数 |
| `tsl9` / `isa` / `ho` | bool | false | 免握 / ISA / Hands-Off |
| `ulc` | uchar | 0 | 0 STOCK / 1 STD / 2 AGGR / 3 MAD MAX |
| `snooze` | bool | false | ULC Snooze |
| `c331` | string | — | 16 位 hex，缓存的补丁后 `0x331` 载荷 |

**写 flash 策略**：所有开关/滑块改动只置 `dirty`，由 loop 任务 500 ms 防抖后落盘；`c331` 只在载荷变化时写一次。“恢复默认设置”直接 `p.clear()` 后重启。

**失败判定（红 1 Hz 慢闪）**：`inject && tlssc_restore` 且 3 s 内有帧（总线活着）但 8 s 内没有任何一次成功的 `0x331` 回显。

---

## 四、编译信息

| 项 | 值 |
|---|---|
| 工具链 | Arduino-ESP32 core **2.0.17** + arduino-cli 1.6.1，FQBN `esp32:esp32:m5stack-atom` |
| 依赖库 | Adafruit NeoPixel 1.16.0（仅这一项） |
| 程序空间 | 805 621 B / 1 310 720 B（**61%**） |
| 全局 RAM | 46 332 B / 327 680 B（**14%**） |
| 产物 | `firmware/atom-chassis-fw-1.0.0.bin`（应用，0x10000）<br>`firmware/atom-chassis-fw-1.0.0-merged.bin`（含 bootloader/分区表/OTA data，烧 0x0） |
| sha256 | `4b82c542…f57df`（app） / `76bb2041…86135`（merged） |

分部烧录布局（想单独替换 app 时用）：`0x1000` bootloader、`0x8000` partitions、`0xe000` boot_app0、`0x10000` app。

---

## 五、已知限制 / 上车前待验证

1. **只在老款 3/Y 的 13/14（Chassis）上成立**。新款 Y / YL 的 13/14 是空脚（Chassis 搬去 X177），本固件在那些车上什么都收不到。
2. **`0x399` 是否在 Chassis 上要看线束**：T2 的标准拓扑把 `0x370` 与 `0x399` 都放在 CAN B(Chassis)，但社区在部分 2025/2026 线束上发现 `0x399` 只在 Party。上车前先 listen-only 确认 `0x399` 是否出现；不出现时 Nag/TSL9/ISA 以及所有 AP 门控都不工作（TLSSC 与 R79 不受影响，它们不依赖 0x399）。
3. **Nag / TSL9 是简化实现**，不要拿 T2 的实车表现去预期本固件的波形。
4. **`0x3FD`/`0x3F8` 是即时回显**，没有静默窗口与重试；总线负载高或接线不良时表现为“计数不涨”。
5. **没有 OTA、没有抓包**；升级只能 USB 重烧，抓包请用另一路工具。
6. **网页没有登录鉴权**（AP 有 WPA2 密码），AP 开着时同网段设备都能改开关。
