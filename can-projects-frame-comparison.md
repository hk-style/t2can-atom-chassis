# flipper-tesla-fsd / P4can / T2can 源码级对比：每条总线读什么、发什么、实现什么

> 依据三个仓库 2026-12 的 main 分支源码逐函数核对（T2 v3.30.3、P4 v3.35.3、flipper-tesla-fsd v2.16 系列）。
> 帧格式以源码里的位操作为准，不引用第三方 DBC。不同项目对同一条总线的命名不同，下文一律先写"物理总线 / 在该项目里的角色"。

---

## 一、三种架构先分清

| 项目 | 物理总线 | 代码里的总线模型 | 核心思路 |
|---|---|---|---|
| **flipper-tesla-fsd** | 单路（T-2CAN 双路构建也只是两路各自独立跑同一套逻辑） | 没有"角色"，只有"当前 tap 的总线"；每个注入都是**收到原帧 → 改写 → 同总线重发** | 单总线读-改-重发；生成帧（0x229 按键、0x082 预热）走可配置/自动选路 |
| **T2can** | 2 路：CAN A=MCP2515，CAN B=TWAI | 逻辑总线 A/B，按车辆 profile 绑定角色 | YL：**A=Party，B=Body/VH**；两路做闭环（Party 拿 AP 状态，VH 发拨杆/改 0x3FD） |
| **P4can** | 3 路原生 TWAI：CAN1/CAN2/CAN3 | 物理 0/1/2；逻辑 A/B/extra | YL：**A=Party(CAN3)，B=VH(CAN1)，extra=BODY(CAN2)**；但核心逻辑仍只用 A/B，extra 只做旁路监听与抓包 + 少量 observe |

关键点：**P4 的第三路不是"多一路注入"，而是多一路观察**。`p4CanDrainExtra()` 里只有预热取样、灯光/FSD 设置/中国区恢复的 observe、抓包、挡位提示；真正的注入全部走 A/B 两条逻辑路由。

---

## 二、总线拓扑映射

### T2can（两路）

| 逻辑 | 物理 | YL profile 角色 | 标准 3/Y（Body+Chassis） | 标准 3/Y（Party+Chassis） |
|---|---|---|---|---|
| CAN A | MCP2515 | **Party** | Body | Party |
| CAN B | TWAI | **Body / VH** | Chassis | Chassis |

### P4can（三路，YL）

| 物理 | 引脚（源码 `pin_config.h`） | YL 角色 | 标准 3/Y 角色 |
|---|---|---|---|
| CAN1 | TX 20 / RX 21 | **VEHICLE（VH）** | BODY |
| CAN2 | TX 50 / RX 49（README 表写的是 22/23，二者不一致） | **BODY（仅观察）** | CHASSIS |
| CAN3 | TX 26 / RX 27 | **PARTY** | PARTY（extra） |

### flipper-tesla-fsd

| 项 | 说明 |
|---|---|
| 接入 | 任意一对 CAN（Party / Body / Chassis 均可），每个注入只作用于承载该原帧的那条总线 |
| 双路构建 | `CAN_DRIVER_T2CAN_DUAL` 下两条总线各自独立跑完整逻辑；**不做跨总线闭环**（所以自动打灯这类需要 Party 触发 + VH 发送的功能它没有） |
| 生成帧 | 0x082 预热走 `PRECONDITION_TX_BUS_INDEX`；0x229 按键走"最近收到过 0x229 的那条总线"（`gear_tx_route.h`） |

---

## 三、flipper-tesla-fsd：单总线逐帧表

### 3.1 读取（tapped bus）

| 帧 | 读到的参数 | 用途 |
|---|---|---|
| 0x398 | GTW_carConfig 硬件版本 | HW1/HW2/HW3/HW4 判定 |
| 0x3FD | mux0 bit54-55 `UI_fsdSelected`、bit38/39 原状态；mux2 bit63 有效位 | 判断 FSD UI 是否选中、作为改写模板 |
| 0x3EE | mux0 bit54-55 | Legacy 车辆同上 |
| 0x39B / 0x399 | byte0 低 4 位 AP 状态、byte3 bits0-2 自动泊车、byte5 bits2-5 handsOnState、lane-change/vision speed | AP 门控、Nag 门控、Soft Engage/Abort Guard、ISA 限速 |
| 0x370 | 12 位扭矩 raw（byte2 低 4 位+byte3）、handsOnLevel（byte4 bits6-7）、counter（byte6 低 4 位） | Nag echo 模板 |
| 0x331 | byte0 低 6 位 tier | TLSSC Restore 模板 |
| 0x3F8 | followDistance（byte5 bits5-7）、bit1、bit40-41 drivingSide | 跟车档位、RHD、导航/免握/遥测改写 |
| 0x313 | trackMode 原帧 | 赛道模式改写模板 |
| 0x334 | UI_pedalMap（byte0 bits1-2）、校验和 | 加速模式改写 + 校验 |
| 0x318 | byte6 bits0-1 安装状态 | OTA 期间暂停注入 |
| 0x25D | 充电口类型 | 只读显示 |
| 0x229 | 档位按键 counter | Continuous AP 按键续接 + 行车档自动关召唤 |
| 0x145 | byte3 bits5-6 刹车状态 | Continuous AP 刹车互锁 |
| 0x257 | 车速 | 泊车释放门控、性能计时 |
| 0x118 | 档位 | 加速模式驻车判断 |
| 0x129 | 转向角 | Soft Engage、Nag 方向 |
| 0x175 / 0x219 | 四轮轮速 / 胎压 | 仪表显示（只读） |
| 0x132 / 0x292 / 0x312 / 0x33A | 电压电流 / SoC / 电池温度 / 屏幕 SoC | BMS 与性能面板（只读） |
| 0x238 | 地图限速 | 只读显示 |
| 0x3C2 | mux1 滚动字段 | ScrollPress AP 方案（HW4、Service 模式） |
| 0x7FF | 8 个 mux 快照、byte5 bits2-4 tier | **GTW Config Replay / Tier Override（仅 Flipper 版）** |

### 3.2 发送（同总线收到即改即发）

| 帧 | 改写的位 | 功能 | 门控 |
|---|---|---|---|
| 0x3FD mux0 | bit46；HW4 另 set bit60，可选 bit59；bit38 TLSSC；bit39 绿灯续行 | FSD 解锁（HW3/HW4）、TLSSC 使能、continue-on-green | `fsd_unlock` + 车辆 UI 已选 FSD + AP 已稳定（AP-First） |
| 0x3FD mux1 | clear bit19；set bit47；clear bit48/50；byte5 bits0-2→apmv3Branch | Nag 抑制、Summon EU 解锁、遥测关闭、AP 分支选择 | 对应开关 + AP 门控 |
| 0x3FD mux2 | byte7 bits4-6 速度档 | HW4 速度档写入 | `fsd_unlock` |
| 0x3EE mux0/mux1 | bit46；速度档 byte6 bits1-2；clear bit19 | Legacy FSD 解锁 + Nag | Legacy 车辆 |
| 0x3F8 | bit14 免握；bit5 dev；bit13/48/49 导航；bit40/41 驾驶侧；clear bit19/42/43/44/55 遥测 | 区域/功能开关 + RHD + 遥测关闭 | 开关 + 门控 |
| 0x331 | byte0 低 6 位→0x1B（高 2 位保留） | TLSSC Restore | 开关 |
| 0x370 | handsOnLevel→1、扭矩随机游走 1.00–2.40 Nm（钳 ±1.8）、偶尔 3.1–3.3 Nm 抓握脉冲、counter+1、校验 byte7=sum+0x70+0x03；1 s 发 1.5 s 停 | Nag Killer（含 EPAS 拟真 / Mode-C） | handsOnState 0/8 不发；AP 已接管；14.x 抖动缓解 |
| 0x399 | byte1 bit5（bit13）置 1 + 校验 | ISA 提示音抑制（HW4） | 开关 |
| 0x313 | byte0 bits0-1=ON、byte1/2 转向/稳定百分比、bit24/25、校验 | Track Mode | 开关（实验） |
| 0x334 | UI_pedalMap 改写 + 校验 | 加速模式 | 静止才锁存，行车中中控改动优先回落 |
| 0x7FF | 重放学到的 8 mux 快照；或 mux2 byte5 bits2-4=3 | GTW Config Replay / Tier Override | **仅 Flipper，ESP32 版未移植** |
| 0x3C2 | mux1 press/scrollTicks 时序（按/上滚/按/上滚） | ScrollPress AP（HW4+Service） | 仅 Flipper 侧完整 |
| 0x229 | 生成 0x229 按键序列（续接车辆 counter） | Continuous AP 双按 | 刹车松开、总线有 0x229 |
| 0x082 | 生成 0x082 预热帧 | 电池预热 | 每 500 ms |
| 0x249 | 生成 CRC+counter 的 left stalk（远光闪/转向/雨刮喷水） | Extras（Flipper，Service 模式） | 对应开关 |

---

## 四、T2can：YL 双总线逐帧表

YL profile：**CAN A = Party（MCP2515）**，**CAN B = Body/VH（TWAI）**。

### 4.1 Party CAN（CAN A）

**读取**

| 帧 | 参数 | 用途 |
|---|---|---|
| 0x399 | byte0 低 4 位 AP 状态（3–6 为激活）、byte5 bits2-5 handsOnState、ALC 允许方向 | 所有 AP 相关门控、自动打灯方向校验、R79/Summon、Nag TSL9 |
| 0x118 / 0x186 | 档位（bits 21-23） | 召唤/变道/踏板的状态机 |
| 0x370 | 扭矩 raw、handsOnLevel、counter | Nag Killer 模板 |
| 0x24A | byte7 bits0-1 `behaviorType`（2=左、3=右） | 触发自动打灯变道请求 |
| 0x331 | DAS autopilot config byte0 | TLSSC Restore 模板 |
| 0x7FF / 0x238 | 国家码、地图区、原始字节 | Country/Map Region 伪装 |
| 0x293 | UI_autoLaneChangeEnable（bits 24-25）、counter | 自动变道使能实验（LAB） |
| 0x129 / 0x257 | 转向角 / 车速 | Nag 方向与速度门控 |
| 0x25D | 红绿灯状态机 | 绿灯续行实验（LAB，0x25D Party） |

**发送**

| 帧 | 位/操作 | 功能 | 门控 |
|---|---|---|---|
| 0x399 | 改写 handsOnState 序列（TSL9 方法），逐帧快照 | Nag TSL9（走 0x399 状态机替代扭矩） | `nagMethod=TSL9` + AP 激活 |
| 0x370 | 12 位扭矩→Mode H 生成；handsOnLevel=1；counter+1；校验 byte7 | Nag Killer（Mode A/B/C/H，LAB 可切人感算法 v1–v4） | AP 激活 + 车辆运动状态 + 等待/不应期 |
| 0x293 | byte3 bits0-1→1（ON）、counter+1、byte7 加和校验（0x293 高/低字节+data0..6） | 自动变道使能实验 | LAB + AP 激活（3–6） |
| 0x331 | byte0 低 6 位→0x1B | TLSSC Restore（仅 YL/S 支持） | 开关 + profile 支持 |
| 0x7FF / 0x238 | 国家码改 840/410/554、地图区、counter、校验 | Country/Map Region | 仅 R79 状态激活时 |
| 0x25D | STOPPING(4)→CONTINUING(6)，可带上继续原因/确认类型 | 绿灯续行因果实验 | LAB+TLSSC+AP+Party+ACTIVE+GREEN，fail-closed |

### 4.2 Body/VH CAN（CAN B）

**读取**

| 帧 | 参数 | 用途 |
|---|---|---|
| 0x3FD mux0 | FSD 选择位、bit38/39 原状态、byte7 bit7 有效位 | TLSSC 模板 + FSD LAB |
| 0x3FD mux1 | 完整 8 字节模板、bit36/43/49 原值 | R79/Summon、DMS、ULC Snooze、视觉限速的模板 |
| 0x3FD mux2 | bits 60-62 速度档 | FSD LAB 速度档 |
| 0x3F8 | followDistance、bit1 stalkConfirm、bit56 ALC、bit15 ULC、bits52-53 blind spot、bit40-41 drivingSide | 自动打灯确认、ULC、盲区、RHD |
| 0x249 | byte1 counter、byte2 turn nibble、byte0 CRC | 拨杆注入模板 |
| 0x334 | bits5-6 pedalMap、byte2 regen、bits52-55 counter、byte7 校验 | Pedal Map / AP Drive Profile |
| 0x3C2 | mux1 byte1 bits4-5 按下/滚动、byte0/1 字段 | TSL9 右滚辅助（1–5 s 周期，可独立页配置） |
| 0x102 | 车门开关 | 打灯变道的"开门取消"动作 |
| 0x082 / 0x212 / 0x241 / 0x252 / 0x2E1 / 0x332 | trip planning、BMS 状态/可用功率/冷却液/加热标志/电芯温度 | 电池预热 |
| 0x7FF / 0x238 | 同 Party | Country/Map Region（VH 上的 0x238） |

**发送**

| 帧 | 位/操作 | 功能 | 门控 |
|---|---|---|---|
| 0x3FD mux0 | set bit38 + bit39（bit38 是 TLSSC，bit39 是绿灯续行）；关闭时 clear 38/39 并重发清干净 | TLSSC 使能 / 开关 | 开关 + AP 激活 + 非 NOA（可配）+ 高速门控（LAB 0x238 实验） |
| 0x3FD mux0 | LAB：byte5 bit6（bit46） | FSD 可视化实验（仅 LAB 且 AP 阻断时） | `labMenuEnabled` |
| 0x3FD mux1 | clear bit19（R79 限制）；可选 clear bit18（SmartSummonOnly，默认 STOCK）；set bit47（hardCoreSummon）；set bit43（DMS 单独关闭）；set bit36（ULC Snooze）；clear bit49（视觉限速控制） | **EU R79 绕过 + 召唤**；DMS；ULC 请求；Vision Speed Control | 收到本帧即回显；AP 激活或召唤确认；+2 ms 等待、150 ms 静默窗、340 ms 硬截止、重试/紧急 flush |
| 0x3FD mux2 | LAB：byte7 bits4-6 速度档 | FSD LAB 速度档 | LAB |
| 0x3F8 | clear bit1（拨杆确认免确认）；set bit56（ALC Off-Highway）；set bit15（ULC）；bits52-53（盲区四档）；可选 bit14 / 遥测 bits | ALC Off-Highway、ULC 盲区、免确认等 | AP 激活/DAS 状态门控 |
| 0x249 | byte1 低 4 位 counter+1、byte2 低 4 位转向（1/2 左、3/4 右）、byte0 SCCM CRC | **自动打灯变道**（左/右由 `autoBlinkerALCAllowsDirection` 校验） | AP 激活 + 0x399 ALC 方向允许 + 0x24A 行为触发 + NOA 稳定窗 |
| 0x334 | writeBitsLE(bits5,2)=目标 raw（STANDARD 20 / REDUCED 10 / MINIMAL 1）；AP Drive Profile 另写 byte2 regen；counter+1；校验 | Pedal Map / AP Drive Profile | 手动驾驶才允许改踏板；AP 状态下只允许 Drive Profile |
| 0x3C2 | mux1 按下/滚动序列（±1 或 2/3/4→1 序列） | 右滚辅助（Nag 子模块 / 独立设置页） | 警告态或周期，物理滚轮优先 |
| 0x339 | byte5 = 0x80（进入维修模式） | Service Mode | Body 总线路由 + LAB |
| 0x082 / 0x347 | 原帧重发（预热） | 电池预热 | Vehicle/Body 总线存在（YL= CAN B） |
| 0x7FF / 0x238 | 国家/地图伪造 | Country/Map Region | 同 Party |

### 4.3 T2can 的功能到"跨总线闭环"关系

| 功能 | 读 | 写 | 缺任一路的后果 |
|---|---|---|---|
| 自动打灯变道 | Party: 0x399/0x24A；VH: 0x3F8/0x249 | VH: 0x249 | 单 Party 发不出拨杆；单 VH 拿不到触发和方向 |
| TLSSC | VH: 0x3FD mux0；Party: 0x399 AP 状态 | VH: 0x3FD；Party: 0x331 | 单 VH 无 AP 门控（注入被拒/误触发） |
| Summon / R79 | VH: 0x3FD mux1；Party: 0x399、0x118 | VH: 0x3FD mux1 | 单 VH 无召唤/AP 门槛 |
| Nag（扭矩） | Party: 0x370、0x399、0x129、0x257 | Party: 0x370 | 单 VH 完全无效 |
| Nag（TSL9） | Party: 0x399 | Party: 0x399 | 同上 |
| Pedal Map | VH: 0x334；Party: 0x399 | VH: 0x334 | 单 Party 无 0x334 |
| 右滚 | VH: 0x3C2、Party: 0x399 | VH: 0x3C2 | 单 Party 无效 |
| 预热 | VH: 0x082 + BMS/冷却帧 | VH: 0x082/0x347 | 单 Party 无效 |

---

## 五、P4can：与 T2can 同源，但多一路和三块功能

P4 的 A/B 逻辑与上面 T2can 的 YL 表**逐帧一致**（同一作者 fork）。差异集中在第三路和新增模块。

### 5.1 第三路（YL 下为物理 CAN2 / BODY）

`p4CanDrainExtra()` 对 CAN2 只做：

- 预热取样 `preheatRuntimeIngestPhysical(bus, ...)`（读取 0x082/0x212 等，不在这里发）；
- `lightingObserve`（读 0x3F5/0x3F6 大灯报告、0x145/0x39D，不在这里发）；
- `fsdSettingsExtra`（物理 CHASSIS 上的 0x3FD 才会触发）；
- `gearHintDisplayObserveRaw`（读档位提示相关帧）；
- USB/研究抓包、driver monitor 抓包。

发送一律回 A/B 路由，`P4_BODY` 常量 = 物理 CAN1；YL 上 CAN1 是 VH，所以灯光/换挡发出的帧实际落在 VH 总线上。

### 5.2 P4 独有模块

| 模块 | 读 | 写 | 功能 |
|---|---|---|---|
| **Lighting** | 0x3F5 / 0x3F6 大灯状态回报、0x145/0x39D、0x3E3、0x3C2/0x249/0x3E9 原帧、0x118 档位、车速 | 0x249（byte1 bits4-5 PULL 强制远光，counter+CRC）；0x3E9（byte6 counter、byte7 校验，动态刹车灯/强制远光）；0x3C2（byte5 bit7 闪烁请求）；0x273（后雾灯）；0x339（鉴权） | AP 强制远光、轻/重踩刹车爆闪、后雾灯、大灯自检回读 |
| **automatic_shift** | 0x118 档位、0x145 刹车、0x20E/0x22E 方向盘角、0x257 车速、0x129 转角、0x102/0x103、0x3C2、0x255/0x12B | 生成 0x229（或 0x678）档位按键，物理 CAN1 | 刹车+方向盘确认的自动换挡；最高车速/硬截止/冷却时间 |
| **fsd_settings** | 物理 CHASSIS 上的 0x3FD mux0（byte7 bit7 有效、byte5 bit6 原值） | 0x3FD mux0 byte5 bit6（bit46）置位 | 仅改写 UI_enableFullSelfDriving；YL 上物理 CHASSIS=CAN2=BODY，实际几乎不生效 |
| **service_settings / chinaRestore** | 物理 CHASSIS 上的 0x331（DLC 6） | 0x331 byte0→(b0&0xC0)|0x1B；0x339 byte5=0x80（物理 CAN1） | 中国区 DAS tier 恢复、Service Mode |
| **r79_timing_capture** | 0x3FD mux1 收发时间戳 | 记录/出图；不新增帧 | R79 时序抓取与调参工具链 |
| **CAN GPIO** | — | — | 三路 TX/RX 引脚运行时重映射（0–54，重启生效） |

---

## 六、三项目功能矩阵（帧 + 位 + 总线）

| 功能 | flipper-tesla-fsd | T2can | P4can |
|---|---|---|---|
| FSD 区域解锁 | ✅ 0x3FD mux0 bit46；HW4 +bit60；0x3EE legacy | ⚠️ 仅 LAB bit46 可视化 + mux2 速度档 | ⚠️ 同 T2；另有 fsd_settings 仅限 CHASSIS 上的 0x3FD |
| Summon EU / R79 | ✅ 0x3FD mux1 clear19 + set47 | ✅ 同，YL 在 CAN B | ✅ 同 T2 |
| TLSSC Restore | ✅ 0x331 byte0→0x1B | ✅（YL/S 支持） | ✅ + 中国区 0x331（CHASSIS） |
| TLSSC 开关 | ✅ mux0 bit38（+bit39 绿灯续行） | ✅ mux0 bit38+39，带 AP/NOA/高速门控 | ✅ 同 T2 |
| Nag 扭矩 | ✅ 0x370 echo（拟真扭矩 + 抓握脉冲） | ✅ Mode A/B/C/H + LAB 算法库 | ✅ 同 T2；R79 时序工具 |
| Nag TSL9 | ❌ | ✅ 改写 0x399 | ✅ 同 T2 |
| 自动打灯变道 | ❌（单总线无法闭环） | ✅ 0x24A+0x399→改 0x249 | ✅ 同 T2 |
| GTW 0x7FF replay / tier | ✅ 仅 Flipper 版；ESP32 未移植 | ❌ | ❌ |
| Country/Map Region | ❌ | ✅ 0x7FF + 0x238 | ✅ 同 T2 |
| ULC / 盲区四档 | ❌ | ✅ 0x3F8 | ✅ 同 T2 |
| Pedal Map / 加速模式 | ✅ 0x334（实验，驻车锁存） | ✅ 0x334（YL 在 VH） | ✅ 同 T2 |
| 右滚辅助 | ⚠️ ScrollPress 0x3C2 mux1（HW4、Service 模式） | ✅ 0x3C2 mux1（1–5 s 周期） | ✅ 同 T2 |
| Continuous AP | ✅ 生成 0x229 按键序列 | ✅ 读 0x229 续接，读 0x145 刹车 | ✅ 同 T2 |
| 电池预热 | ✅ 0x082 | ✅ 0x082/0x347（VH） | ✅ 同 T2 |
| Track Mode / 加速模式 | ✅ 0x313 / 0x334 | ❌ 0x313 | ❌ 0x313 |
| BMS + 性能面板 | ✅ 0x132/0x292/0x312/0x33A 等只读 | ❌（仅预热用 BMS 帧） | ❌ |
| 灯光（远光/刹车爆闪/雾灯） | ❌ | ❌ | ✅ 0x249/0x3E9/0x3C2/0x273/0x339 |
| 自动换挡 | ❌ | ❌ | ✅ 0x229/0x678（CAN1） |
| S3XY 按键 | ❌ | ✅ | ✅ |
| 抓包 | ✅ SD 卡 + 回放 | ✅ RX 抓包 + USB | ✅ 同 T2 + 研究抓取 |
| 默认安全姿态 | Listen-Only（MCP2515 硬件只收） | fail-closed（未存 profile 不发帧） | 同 T2 |

---

## 七、源码里值得注意的差异与坑

1. **0x3FD 的归属按项目不同**：T2/P4 的 YL 模型把 0x3FD mux0/1/2 放在 CAN B（VH），Party 只放 0x399/0x24A/0x370/0x331/0x118；flipper 则"哪条总线收到就在哪条改"。
2. **P4 引脚文档与源码打架**：README 表写 CAN2 CHASSIS = GPIO22/23，`pin_config.h` 实际是 TX 50 / RX 49。打板/飞线前必须按自己芯片版本的 datasheet 和源码核对。
3. **P4 三路不等于三路功能**：第三路在 YL 上只做 observe/抓包，灯光与换挡虽在模块里用 `P4_BODY` 常量，但该常量是物理 CAN1（YL = VH），真正用到第三路注入的路径基本没有。
4. **T2/P4 的 FSD 位是 LAB 级**：`fsdLabComposeLocked` 只对 mux0 bit46 和 mux2 bits60-62 生效，且 LAB 关闭/AP 阻断时不发；与 flipper 的 HW4 bit60、0x3EE legacy、速度档完整解锁不是一回事。
5. **flipper 的 ESP32 版少了三样**：GTW 0x7FF replay/tier、ScrollPress（完整时序在 Flipper 应用）、Flipper Extras（0x249 远光/转向/雨刮、hazard、wiper off）；README 自己写明了"not ported"。
6. **T2/P4 的 0x3F8 与 0x3FD 都是"收到原帧立刻回显"**：时序敏感（2 ms 等待、150 ms 静默、340 ms 硬截止），漏帧或总线拥塞时会走重试/紧急 flush；这解释了为什么 BUS-OFF 恢复与 TX barrier 在 T2/P4 里代码量远大于 flipper。
7. **风险一致**：三者都只改 CAN 层状态位，不生成权益；2026.14+ 有预检，EU R79/TLSSC/FSD 类改动在多数地区属违规改装，且可能触发 VIN 级封禁。
