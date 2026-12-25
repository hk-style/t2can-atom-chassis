# 固件调整说明（1.0.8-chassis）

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
| 补发节流按成功计 | `nrTick()` 先占“尝试节流”`nrLastTryMs`（失败不推进 `nrBurst` / `nrLastTxMs`）；只有 `canSend` 成功才消耗一个 25/100 ms 周期与 800 帧额度（1.0.7 起）；`nrArmWindow/nrLeftSec/nrTick` 的窗口字段统一在 `gNrMux` 临界区内读写 |
| bus-awake 门控 | `LINK_LIVE_MS` 由 2 s 提到 **3 s**；`nrTick()` 要求 3 s 内有非自发帧，否则不盲发（冷车/断线不会把 TWAI 推到 BUS-OFF） |
| 能力侦听 | 新增 `rt.seen331/399/3fd/3f8/118/370/39b/257/129`：上电 100 ms 后收到的非自发帧按 ID 累计；网页新增「总线能力侦听」卡片，绿色=本次上电见过；缺帧功能自然 fail-closed（没有原帧就不会动作） |
| 串口不再阻塞 CAN | `logEvent()` 只写环形日志 + 一个 12 条串口队列（临界区）；新增 `logFlush()` 仅在 `loop()` 里真正 `Serial.printf`，CAN 任务不再直接碰 115200 串口 |
| Web 同源校验 | `/api/set`、`/api/action` 检查 `Origin`：必须缺省（非浏览器）或等于 `http://192.168.4.1` / `http://<Host>`，否则 403 |
| Hands-Off 默认关 | `handsoff` 仍为默认关，网页标注“Chassis 副本未经实车确认，默认关” |

**本轮明确没做（留作后续 / 需额外硬件或抓包）**
- HW4 的 `0x399` 仅 ISA/`0x39B` 分流：T2 v3.30.3 中没有这条分支（标准 profile 的 `0x399` 在 Chassis B 直接当 DAS_status，`0x39B` 是 Legacy Body 路由），本固件目标又是 SOP6–SOP9 老款 3/Y，故未引入未经证实的 HW4 分流。
- `0x370` 扭矩 Nag：要恢复需改接 Party（2/3）并做完整 Mode H/门控；本路（13/14 Chassis）保持删除。
- `0x334` 加速模式、`0x3F8` bit40/41/遥测位、FSD 主开关 bit46/60、`0x318` OTA、`0x39B` Autopark 解析、WebSocket/blackbox/OTA 回滚、host 纯函数单测：未实现，属 P2。


## 零之三、1.0.3 对第三轮评审（安全性 / 稳定性）的处理

### 已落地的 P0 六项

| 项 | 处理 |
|---|---|
| **统一 TX 准入** | 新增 `fw_pure.h` 纯函数头，`fwTxBlockReason()` 按 fail-closed 顺序判定：驱动就绪 → 3 s bus-awake → ECHO 帧 25 ms 新鲜度 → `0x318` OTA 安装 + 3 s 冷却 → `0x39B` 自动泊车 + 2 s 冷却。`canSend()` 成为唯一发送出口，带 `FwTxClass`（ECHO / REPLAY）；`nrTick()` 补发走 REPLAY 类，不受 25 ms 新鲜度限制但仍受其余门控。每帧由 `canTask` 在 `twai_receive` 出队时打 `rx_ms`，传给 `canHandleFrame(f, rxMs)`；拦截原因计入 `tx_block_*` 并在网页「安全门控」卡片显示 |
| **驱动安装失败不再永久卡死** | `twaiBegin()` 返回 bool，失败时不声称 NORMAL、记 `install_fail` 并打 ERR 日志；`canTask` 每 1 s 重装一次。健康检查读 `msgs_to_rx`，达 `RX_QUEUE_HIGH_WATER` 记 `rx_queue_high` |
| **任务看门狗 + deadman** | `esp_task_wdt_init(5, true)` + `esp_task_wdt_add(NULL)` + 每轮 `esp_task_wdt_reset()`；1.0.3–1.0.5 为「连续 8 s 无非自发帧或错误计数持续 >96 时 `runtimeDegrade()`」，**1.0.6 起无帧降级改由独立监督任务区分睡车/僵死**（见 §零之六），此处只保留错误计数 >96 一条；`runtimeDegrade()` 立即静默并离线重装为 LISTEN_ONLY，由 loop 的 `serviceDeadman()` 把 `inject=false` 落到 NVS |
| **Web 写口收紧** | `/api/set` 只保留 POST；`originOk()` 要求 `Origin` 必须存在且匹配；新增每次开 AP 随机生成的 CSRF token（`csrfMake()`），写操作必须回带 `t`；`/api/action` 的 reboot/factory 还需 `confirm` 二次回带 token；AP 密码首次上电随机生成（`apkey`，**1.0.5 起改为统一默认 `1234578`**，见 §零之五）并可在网页「设备操作」修改 |
| **配置快照** | `cfg` 仅 loop 写，`cfgSync()` 在 `gCfgMux` 下拷到 `gCanCfg`，CAN 任务每轮同步且只读快照；`gTlsOwned` / `gSnoozeUntilMs` 改 `volatile`；`serviceFailFlag` / `serviceSnooze` 保持在 loop 侧读 `cfg` |
| **临界区缩小** | `stateJson()` 在 `gLogMux` 内只做一次 `memcpy` 到栈上 `EventLog snap[8]`，`String` 拼接与 `snprintf` 全部移到锁外 |

### 同时落地的 P1 打磨

`echoRemember()` 收进 `gTxMutex` 内；自回显指纹寿命 80→250 ms（覆盖 `rx_queue_len=32` 最坏排队延迟）；`logFlush()` 每轮最多 2 条；`settingsWrite()` 只写值变化的键且无变化时丢弃 dirty；**每次上电一律以 LISTEN_ONLY 起步**，若 NVS 存了 `inject=true` 则等总线稳定观察 2 s 后才自动武装 NORMAL（`gAutoArmPending` / `BOOT_ARM_STABLE_MS`）；`0x331` 与 `0x399` 的变换改用 `fw_pure.h` 纯函数，固件与 host 单测共用同一份规格。

### 与 T2can / P4can / flipper 的安全机制对比

| 维度 | T2can | P4can | flipper | 本固件 1.0.3 |
|---|---|---|---|---|
| 默认姿态 | fail-closed（无有效 profile 不发帧） | 同 T2 | MCP2515 硬件 Listen-Only | 每次上电 LISTEN_ONLY，稳定 2 s 后才按上次配置武装 |
| TX 准入 | 模板新鲜度 / AP 门控 / `txBarrier` / OTA 前 owner park | 同 T2 + 第三路 observe | `0x318` OTA 暂停、`0x145` 刹车互锁 | 统一 `fwTxBlockReason()` + 每帧 `rx_ms` 25 ms 新鲜度 + `0x318` / `0x39B` + 3 s bus-awake |
| 发送时序 | 2 ms 等待 / 150 ms 静默 / 340 ms 硬截止 / 紧急 flush | 同 T2 | 收到即改即发 | 5 / 15 / 30 ms 有界重试 + epoch 作废跨代（仍无 T2 的多段时序屏障） |
| 看门狗 / 自恢复 | `[BEAT]` 心跳 + 20 s 无 RX 守护 | 同 T2 | 应用层状态机 | TWDT + deadman 自动降级 + 驱动失败重装 + BUS-OFF 恢复 |
| 帧完整性 | 0x334/0x249/0x293/0x399/0x370 均 counter+CRC/加和 | 同 T2 | 同 | 仅 `0x399` 经 `fwDasTransform()` 重算 counter+校验；0x3FD/0x3F8/0x331 未做（未经抓包确认） |
| 双核状态 | `t2can_core_state.h` 原子/快照 | 同 T2 | 双路独立 | `gCfgMux` + `gCanCfg` 快照 + volatile 单字段 |
| 抓包 / 可观测 | USB 抓包 + 溢出计数 + `VALIDATION.md` / `test/` | 同 T2 + 研究抓取 | SD 卡抓包回放 | 8 条环形日志 + 能力侦听 + 门控拦截计数 + `rx_queue_high` |
| 单测 | host 侧 70 Python / 38 C++ / 22 JS 套件 | 同 T2 | — | `tests/test_fw_pure.py`（1.0.3 时 32 用例 → 1.0.4 扩到 43 用例 → 1.0.5 扩到 50 用例 → 1.0.6 扩到 66 用例 → 1.0.7 扩到 80 用例 → 1.0.8 扩到 102 用例） |

> 注：评审建议的 `canTransmitAllowed()` 是**目标接口名**，T2 v3.30.3 源码里没有这个确切函数，对应的是散在各处的门控；本固件用 `fwTxBlockReason()` 统一实现等价判定。

### host 单测

`tests/test_fw_pure.py`（`python tests/test_fw_pure.py`）共 **102 用例**（1.0.5 新增 7 个配网契约用例，1.0.6 新增 16 个运行时纪律行为/契约用例，1.0.7 新增 14 个开机时序行为/契约用例）：新增 1.0.8 的 22 个行为/契约用例：四种覆写策略逐位一致性与越界回落、跨模式缓存形状拒绝、门控四级状态与 10 s/2.5 s 边界、休眠后连续 2 帧确认与超时重置、黑匣子环形槽，以及「策略与门控真的接进固件、未验证功能真的没进固件」的源码契约检查。原有 80 用例覆盖校验和/计数器（含回绕、低 4 位保留）、`fwDasTransform` 的序列/窗口/ISA 独立/只加一次 counter、新鲜度 24/25/26 ms 与 uint32 时钟回绕、AP/NOA 门控、能力 fail-closed、TX 门控的 ECHO/REPLAY 分类与冷却期、fail-closed 判定顺序、以及 C 头契约检查（常量、纯函数存在、`fwDasTransform` 先 counter 后 checksum、`fwTxBlockReason` 拦截顺序）、1.0.4 新增的门控开关独立性与刹车新鲜度、1.0.5 新增的配网契约检查、1.0.6 新增的排空预算边界/心跳超时/睡车与僵死判定的边界与 uint32 回绕行为、1.0.7 新增的开机静默与让位窗口边界/1 Hz 车端帧不再永久让位的回归/补发周期与帧预算，以及「固件真的用上批量排空 / alerts / 独立监督任务 / 新开机时序」的源码契约检查）。本机无 host C++ 编译器，故采用「Python 参考实现 + 头文件源码契约」双保险；C 头语法由 arduino-cli 编译覆盖。

### 1.0.3 时的未做项（1.0.4 处理情况见 §零之四）

- ~~`0x318` OTA 安装状态、`0x39B` 自动泊车的位布局按 flipper/T2 字段定义解析~~ → **1.0.4 已语义纠偏**：0x39B 不再解析，0x318 降级为管理性保持。
- `0x3FD` / `0x3F8` / `0x331` 是否带 counter/CRC 未经抓包确认（0x399 那个坑可能重演）。
- T2 的 2 ms 等待 / 150 ms 静默 / 340 ms 硬截止多段时序屏障、TX barrier 与紧急 flush 未移植。
- P2：`0x334` 加速模式、`0x3F8` bit40/41 RHD、FSD bit46/60 主开关、HW4 `0x398` 分流、WebSocket / blackbox / loop_health / OTA 回滚。
- 0x370 扭矩 Nag 保持删除（属 Party 总线）；要恢复需改接 Party 2/3 并做完整 Mode H 门控。

---

## 零之四、1.0.4 对照 T2CAN Universal 架构的同步

上游基准：`06066060606060/t2can-universal-unlock` v3.30.3（`7463e08`，GPL-3.0）及其 `prerealease` v3.30.5。核对来源为 `/tmp/t2repo`（v3.30.3 源码 + 174 KB `CHANGELOG.md`）与上游 README/CHANGELOG。**结论：不需要架构级重构**，1.0.3 已与 Universal 的 Pure/Runtime 分离、fail-closed 起步、3 s stock freshness、TX barrier/epoch、ISA/DMS/Visual 独立化、有界队列日志对齐；真正需要动的是语义错位与几处可低成本借过来的门控。

### 已落地的四类

| 项 | 处理 | 上游依据 |
|---|---|---|
| **语义纠偏（最关键）** | `0x39B` 从「Autopark 状态」改为 **Legacy Body CAN A 上 DAS_status 的网关翻译路由侦听**（只计数、不解析、不参与门控）；`0x318` 从「车端 OTA 安装」降级为**通用管理性保持**输入并标注「字段来自 flipper，Universal 无对应解析」；`fwOtaInstallState`/`fwAutoparkState` 改为 `fwAdminHoldState`，`FW_BLOCK_OTA`/`FW_BLOCK_AUTOPARK` 改为 `FW_BLOCK_BRAKE`/`FW_BLOCK_ADMIN` | `can_core.h:1715` `expectedId = legacyBody39BRoute ? 0x39B : 0x399`；`vehicle_profile.h:167`；v3.27.0「ISA uses Chassis CAN B 0x399 on every valid Standard topology」；v3.28.3 的 OTA 指**固件自身**升级 |
| **0x145 刹车互锁** | `ESP_status 0x145` byte3 bits5..6 解 `driverBrakeApply`（1=released / 2=applied / 0,3=invalid），**250 ms 新鲜度**；`gBrakeSrc[2]` 双源独立记录，一个源的 applied/invalid 不能被另一源清掉，只能自己报松开或随 `linkEpochBump()` 重置；`st==0` 保留给「从未观察到此源」，避免单路缺帧误杀；applied / invalid / stale 一律 fail-closed。`0x39D` IBST_status 位布局未确认 → 只能力侦听，不参与阻塞 | v3.29.1「Continuous AP brake reception compatibility」；v3.29.0 / v3.28.1 的刹车新鲜度与 cancellation |
| **门控可配置开关** | `FwGateMask` + 5 个 NVS 键：`gen` 总闸、`gbus` 3 s bus-awake、`gfr` 25 ms 新鲜度、`gbrk` 刹车互锁、`gadm` 管理性保持；**默认全开**，网页「门控设置」卡片可逐闸开关，`cfgSync()` 立即同步到 CAN 任务快照；`FW_BLOCK_DISABLED` 为最高优先级；拦截原因 `tx_block_*` 在「安全门控」卡显示 | 本固件自有（Universal 无逐闸开关）；`fwTxBlockReason()` 顺序即 fail-closed 优先级 |
| **补发参数与 hotfix** | 开窗后前 5 s **40 Hz**（`NR_FAST_MS/NR_FAST_PERIOD_MS`，1.0.7 起）、之后 10 Hz；`0x331` 消失 >6 s 重现、任意 CAN B 帧静默 >6 s 恢复、链路代次变化 → 重开窗；`twaiEnd()` 容忍 `ESP_ERR_INVALID_ARG(0x102)`；NVS 写失败保留 `gSaved` 与 dirty 下轮重试 | `tlssc_replay.h` / `NO_REBOOT.md`；v3.26.2「Factory-reset profile commit hotfix」；v3.28.2「NVS persistence hotfix」 |

### 门控判定顺序（1.0.4）

`FW_BLOCK_DISABLED`（总闸）→ `FW_BLOCK_DRIVER`（硬件底线，**无开关**）→ `FW_BLOCK_BUS` → `FW_BLOCK_FRESH`（仅 ECHO 类）→ `FW_BLOCK_BRAKE` → `FW_BLOCK_ADMIN` → `NONE`。REPLAY 补发跳过 25 ms 新鲜度闸，其余全查。关掉 driver 闸没有意义：`twai_driver_install` 未成功时 `twai_transmit` 物理上也发不出去，所以不给这个假开关。

### 明确不照搬的

- 双路 `CAN_TX_FRESH_BOTH` 屏障：`NO_REBOOT.md` 明确写「旧版要求 CAN A 也新鲜，冷启动时 CAN A 晚到会让整个补发窗口被拒」，本固件单路天然只要求一路新鲜，照搬反而退化。
- vehicle profile 热切换、灯光模块（v3.30.5 `lighting/`）、Continuous AP、EU Unlock、S3XY 蓝牙按键：均依赖 Body/Party 或双 CAN，Chassis 单路硬件上做不了。
- HW4 按 `0x398`/`0x39B` 分流 0x399：Universal 中 0x39B 的分流是 profile 驱动的 DAS_status 路由，不是 HW4 分源；本固件固定 Chassis 单路，等价于「标准 3/Y → Chassis CAN B 0x399」，无需分流。

### host 单测

`tests/test_fw_pure.py` 扩到 **43 用例全通过**：新增 `0x145` 位解码、刹车源 0/1/2/3 与 250 ms 边界、时钟回绕、门控 5 个开关的独立性与总闸优先级、driver 闸无开关、刹车优先于管理性保持、以及 C 头契约检查（新常量、枚举顺序、无旧 `fwOtaInstallState`/`fwAutoparkState`、`FwGateMask` 不含 driver 字段）。

### 1.0.4 仍未做 / 未验证

- `0x318` 管理性保持、`0x145` 刹车位、`0x39D` IBST_status 位布局**未经实车抓包确认**；0x39D 仅计数不阻塞。缺帧时对应门控不误触发。
- `0x3FD` / `0x3F8` / `0x331` 是否带 counter/CRC 未经抓包确认（0x399 那个坑可能重演）。
- T2 的 2 ms / 150 ms / 340 ms 多段时序屏障、administrative hold 的完整维护态、功能级 cancellation generation 未移植（本固件用 `gLinkEpoch` + `gTxMutex` 覆盖大部分）。
- v3.24 的 512 帧 USB 全帧抓包 / PASSIVE 硬件只听，是 P2 blackbox 的现成蓝本，未做。
- P2：`0x334` 加速模式、`0x3F8` bit40/41 RHD、FSD bit46/60 主开关、WebSocket / loop_health / OTA 回滚；0x370 扭矩 Nag 保持删除。

---

## 零之五、1.0.5 配网统一与门控落盘修正

需求：默认 热点密码统一、密码可网页修改保存、页面文案改为「热点密码」、热点名称可改、版本号顺延。

| 项 | 处理 |
|---|---|
| **统一默认密码** | 去掉 1.0.3 起的 `apPassRandom()` 随机生成；`config.h` 新增 `AP_PASS_DEFAULT "1234578"`、`WIFI_SSID_DEFAULT "ATOM-CHASSIS"`、`WIFI_SSID_MAX 32`；`apPassLoad()` 读不到有效 `apkey` 就落默认值 |
| **旧版升级迁移** | 新增 NVS 标记 `apv`（uchar，值 5）。`apPassLoad()` 只在 `apv>=5` 时认可 `apkey`，因此从 1.0.3/1.0.4 升级首次上电会把旧随机密码重置为 `1234578`；用户后来自己改过的密码带 `apv=5`，不会被覆盖。恢复默认清 NVS 后同样回到默认 |
| **热点名称可改** | 新增 `gApSsid` 与 `apSsidLoad()/apSsidSet()`，NVS 键 `apssid`（string，1–32 字符）；`toggleWifi()` 改用 `WiFi.softAP(gApSsid, gApPass)`；网页「设备操作」新增一行输入框 + 「修改」按钮，`/api/set` 新增 `k=ap_ssid`，`stateJson()` 新增 `ap_ssid` 字段 |
| **网页文案** | 「AP 密码」统一改为「热点密码」（页面显示当前值、默认值、8–32 字符说明）；「设备操作」里按 **热点名称 → 热点密码** 顺序排列；「安全门控」卡片 hint 改为 `1.0.3 起 · 1.0.4 可配置`，消除同页版本号歧义 |
| **保存可靠性** | 前端 `setKey()` 现在返回 `/api/set` 的结果，密码/热点名称保存成功或失败都有明确提示；`apPassSet()/apSsidSet()` 先校验再写 NVS，`putString` 返回 0 视为失败并拒绝更新内存值 |
| **输入校验** | `apTextValid()` 只允许可打印 ASCII（0x20–0x7E）且排除 `"` 与 `\`：这两个字符会破坏 `stateJson()` 拼接，控制字符会污染串口日志；前端 `textValid()` 与固件一致。`stateJson()` 的 `ap_pass`/`ap_ssid` 也统一走 `jsonEsc()` |
| **顺手修的落盘 bug** | 1.0.4 的 `settingsEqual()` 漏了 `gate_enable/gate_bus/gate_fresh/gate_brake/gate_admin`，只改门控开关时 `settingsService()` 会误判「值没变化」而丢弃 dirty，开关不会落盘；1.0.5 补齐 5 个字段 |

**生效时机**：密码与热点名称都立即写 NVS，但 ESP32 的 `WiFi.softAP()` 已在 AP 期间绑定参数，所以**下次长按开 AP 才生效**，改完需重新连 WiFi。串口启动日志分两条打印当前热点名称与 热点密码。

**单测**：`tests/test_fw_pure.py` 从 43 扩到 **50 用例**，新增 `TestWifiConfig105` 覆盖默认值、无随机生成、字符校验、`settingsEqual` 门控字段、`.ino` 运行时 SSID、`stateJson`/`applySetting` 的 `ap_ssid`、网页文案与输入控件。

---

## 零之六、1.0.6 运行时纪律（对照 T2 `can_runtime.h`）

上游基准仍是 `06066060606060/t2can-universal-unlock` v3.30.3 的 `can_runtime.h` / `can_core.h`。本轮不新增任何帧功能，只补 **P0 三项运行时纪律差距**：RX 排空、告警事件驱动、独立监督。保留 1.0.3 起「唯一 TX 出口 + 纯函数门控」的收敛优势，不引入 profile 机 / 三路驱动 / BLE / LAB。

| 项 | 1.0.5 现状 | 1.0.6 处理 | 上游依据 |
|---|---|---|---|
| **RX 批量排空** | `rx_queue_len=32`，`canTask` 每轮只 `twai_receive(2ms)` 收一帧；`RX_QUEUE_HIGH_WATER=24` 只记数 | `RX_QUEUE_LEN=128`；每轮先阻塞 2 ms 拿首帧，再 `twai_receive(&f, 0)` 非阻塞连排，`fwDrainAllowed(drained, RX_DRAIN_BUDGET=32)` 有界；**同批帧共用「批次起点」`batchRxMs`** 作保守 `rx_ms`；`rt.rxDrainMax` 记录单轮峰值 | T2 `can_runtime.h:627` `while (rxBudget < TWAI_RX_DRAIN_BUDGET ...)`，`vehicle_logic.h:1401` `TWAI_RX_DRAIN_BUDGET=64`；T2 `rx_queue_len=256` |
| **alerts 事件驱动** | `alerts_enabled` 只开 BUS_OFF/ERR_PASS，全代码无 `twai_read_alerts()`；靠 500 ms 一次 `twai_get_status_info()` 轮询做 BUS-OFF 恢复 | 每轮**先** `twaiHandleAlerts()` 再收帧；告警集合 `TX_FAILED / ERR_PASS / BUS_ERROR / BUS_OFF / RX_DATA / RX_QUEUE_FULL`（对齐 T2 `can_runtime.h` 的 `alerts_to_enable`），每轮最多读 `ALERT_DRAIN_BUDGET=16` 条；BUS-OFF 立即 `clear_transmit_queue` + `initiate_recovery` + `linkEpochBump()`；`rt.rxQueueFull / txAlertFail / busErrAlerts / busOffRecover` 计数 | T2 `[CAN B] TWAI alerts configured` 与 `canTwaiHandleAlerts()`「Drain completion/error alerts before the potentially busy RX batch」 |
| **独立监督任务** | deadman 以「连续 8 s 无非自发帧」直接降级，Tesla 正常休眠被误判为故障；无独立任务心跳 | 新增 `canSupervisorTask`（core 0，优先级 3，栈 4096，周期 `SUP_TICK_MS=100`）；`canTask` 每轮打 `gCanHeartbeatMs`；纯函数 `fwSupervisorState()` 用 `fwFresh(now, rt.stockRxMs, LINK_LIVE_MS)` + **`SUP_HEARTBEAT_TIMEOUT_MS=3000`** + **`SUP_SLEEP_QUIET_MS=5000`** 分出 `ACTIVE / SLEEP / WEDGED`；睡车只记 `sleepEpisodes` 并被动等待，僵死才 `gSupRestartReq` 请求重装 + `runtimeDegrade()`；真僵死由 TWDT 5 s 兜底复位 | T2 `canSupervisorTask`（`can_runtime.h:1276`）、`RECOVERY_TASK_HEARTBEAT_TIMEOUT_MS=3000`、`RECOVERY_BUS_FRESH_MS=3000`、`RECOVERY_SLEEP_QUIET_MS=5000`（`can_core.h:760`） |

### 判定顺序与时序

`fwSupervisorState()` 的优先级即 fail-safe 优先级：**心跳超时 → WEDGED**（即使总线有帧）→ 总线新鲜 → ACTIVE（唤醒）→ 从未建立有效会话 → ACTIVE（不误判睡车）→ 已睡 → SLEEP → 安静超过 quietMs → SLEEP → 否则 ACTIVE。`fwHeartbeatTimedOut()` 与 `fwSupervisorState()` 全部走 uint32 回绕安全减法，单测覆盖边界与回绕。

`canTask` 每轮顺序：`esp_task_wdt_reset()` → 打心跳 → `cfgSync()` → `twaiHandleAlerts()` → RX 批量排空（每帧 `canHandleFrame(f, batchRxMs)` 仍过 `fwTxBlockReason()`）→ 驱动重装 / `gSupRestartReq` / 模式切换 → 1 s 统计 → 500 ms 错误计数降级 → `nrTick()`。原 500 ms 健康检查里的 BUS-OFF / STOPPED / 队列水位全部移到 alerts 路径。

### 时间戳的诚实边界

TWAI API 不提供「入队时刻」时间戳，1.0.5 的 `rxMs = millis()` 是**出队时刻**，队列积压时无法反映真实排队延迟。1.0.6 让同批帧共用批次起点作保守估计，并用 `RX_DRAIN_BUDGET=32` 把批量处理压在一轮内；`RX_QUEUE_LEN=128` × 帧间隔决定最坏排队延迟，仍由 `TX_FRESH_MS=25` 与 `ECHO_TTL_MS=250` 约束。**若要严格拒绝排队过期帧，需硬件时间戳或 RX 队列入队打点，本版未做。**

### 可观测与单测

`stateJson()` 新增 `sup_state / rx_drain_max / rx_queue_full / tx_alert_fail / bus_err_alerts / bus_off_recover / sup_hb_timeouts / sleep_episodes`；网页「安全门控」卡片新增「链路监督 / 排空峰值 / 告警」三个 chip（悬停看休眠次数、心跳超时、BUS-OFF 恢复、RX 满 / TX 失败 / 总线错明细）。

`tests/test_fw_pure.py` 从 50 扩到 **66 用例**：`TestRuntime106Behaviour`（9 个：排空预算边界与任意预算有界性、心跳 2999/3000 ms、`hb_ms=0` 与 uint32 回绕、僵死最高优先级、总线唤醒、未建会话不判睡车、安静阈值边界、睡车粘滞）与 `TestRuntime106Contract`（7 个：纯函数优先顺序、无 `DEADMAN_IDLE_MS`、批量排空取代单帧、alerts 事件驱动、独立监督任务、`stateJson` 字段、网页 chip 与版本文案）。

### 1.0.6 仍未做

- T2 的 2 ms 等待 / 150 ms 静默 / 340 ms 硬截止多段时序屏障、`canTxBarrier` 的 freshMask / epoch 语义与紧急 flush（本版 `canSend()` 仍是 5/15/30 ms 有界重试 + `gLinkEpoch` 作废）。
- 硬件入队时间戳 / 真正的 stale-drain 拒绝；blackbox、`loop_health` 阶段打点、抓包流、OTA 回滚确认。
- `0x3FD` / `0x3F8` / `0x331` 的 counter/CRC、`0x318` / `0x145` / `0x39D` 位布局仍未经实车抓包确认——这项不消掉，多段屏障的调参就是盲调。

---

## 零之七、1.0.7 开机时序（P0-1 / P0-3，对照 T2/P4 `delay(100)` 与 P4 `chinaRestoreEcho`）

**问题**：1.0.6 从 ATOM 上电到首帧补丁 `0x331` 上总线要约 3.6 s（乐观）～6 s（悲观），而 no-reboot 的语义是车机 MCU 在上电/唤醒极早期读 `DAS_autopilotConfig`，必须让补丁帧**在那个窗口就在总线上**。错过就得等下次唤醒，后续 60 s 补发救不回首次读取。

上游对照（源码核对）：

| 项目 | 开机门槛 | 0x331 补丁路径 |
|---|---|---|
| T2 / P4 | `.ino` 仅 `delay(100)`，注释明写 "CAN startup is not held here"；驱动在 setup 装好、CAN 任务立刻起 | `case 0x331 → doInjectTlsscRestore(f)` 同步改即发；P4 `chinaRestoreEcho` 要求帧到达后 `<=100u` ms 发出 |
| flipper ESP32 版 | 驱动一次装成 NORMAL（NVS 存 Active 就不进 ListenOnly），不靠重装切模式 | `process_frame` 内 `fsd_handle_tlssc_restore` 直接 `send_on_bus`，只过 25 ms 新鲜闸 |
| 本项目 1.0.6 | `CAN_BOOT_SETTLE_MS=1500` 内 RX 全丢 + `BOOT_ARM_STABLE_MS=2000` 稳定观察 + 重装驱动 | `nrArmWindow(gBootMs, 2000)` 窗口起点晚于车机读配置窗口 |

> 别误读：T2 的 `NAG_INJECTION_DELAY_MS=15000` 与 P4 的 `PREHEAT_BOOT_DELAY_MS=15000` 只管 Nag / 预热，不拦 0x331，上游 CAN 路径没有秒级开机门槛。

**本版改动**：

| 项 | 1.0.6 | 1.0.7 | 依据 |
|---|---|---|---|
| `CAN_BOOT_SETTLE_MS` | 1500 ms（RX 全丢） | **100 ms** | CA-IS3050G 上电稳定是 µs/ms 级，1.5 s 无硬件依据；对齐上游 `delay(100)`，首帧到达即视为稳定证据 |
| 补发窗口起点 | `gBootMs + 2000` | **`gBootMs + 0`** | 实际准入交给 `fwTxBlockReason()`（`FW_BLOCK_DRIVER` / `FW_BLOCK_BUS` / 刹车 / 管理性保持），不靠固定延时 |
| `CAN_STOCK_FRESH_MS` | 2000 ms | **100 ms** | `0x331` 约 1 Hz，2 s 让位等于「车在发就永远不补发」，方向反了；对齐 P4 `<=100u` |
| `NR_FAST_PERIOD_MS` | 50 ms（20 Hz） | **25 ms（40 Hz）** | 让补丁帧在车机读配置瞬间更可能已在总线上 |
| `NR_MAX_FRAMES` | 600 | **800** | 5 s×40 Hz + 55 s×10 Hz = 750 帧，原 600 会提前截断 60 s 窗口尾段 |

**回归验证**：`tests/test_fw_pure.py` 从 66 扩到 **80 用例**，`TestBootTiming107Behaviour`（8 个：静默期与让位窗口 99/100/101 ms 边界、uint32 回绕、1 Hz 车端帧下旧窗口 0 次可发 / 新窗口 36 次可发、快速期切换边界、750 帧预算覆盖 60 s 全窗口）与 `TestBootTiming107Contract`（6 个：常量精确值、窗口起点归零、静默闸仍在但短、让位仍用具名常量、**P0-2 武装策略保持不变**、网页版本与文案无残留）。

**诚实边界**：本版**未做 P0-2**。上电仍先 LISTEN_ONLY，等总线稳定观察 2 s 后重装 NORMAL，故首帧补丁约 **2.2 s**（静默缩短让 `gBusStableSinceMs` 从 ~0.1 s 起算，比 1.0.6 的 3.6 s 提前），**仍非上游的百毫秒级**。删掉 1.5 s 静默后，上电抖动只靠 `TWAI_ALERT_BUS_ERROR` + BUS-OFF 恢复（1.0.6 事件驱动）兜底；`FW_BLOCK_BUS` 对 REPLAY 仍用 3 s `LINK_LIVE_MS`，是上电期唯一的总线门槛。车机读配置窗口的实际长度仍缺实车抓包确认，这项不落地就无法把参数定死。

---

## 零之八、1.0.8 补发纪律（对照 Tesla-P4CAN-Ultra，只搬可闭环验证的）

**来源与筛选原则**：`lipanlp/Tesla-P4CAN-Ultra v3.48.7-Ultra` 是上游 `P4can-universal-unlock v3.35.3` 的源码副本式增强分支（251 个同路径文件中 197 个字节级一致）。本版只搬**在同一条 Chassis 总线上、且有上游源码逐位依据、且能用 host 单测闭环验证**的部分；凡需要实车抓包/实车时序才能确认收益的，一律不进固件。

**搬入的三块**：

| 块 | 实现 | 上游依据 | 验证方式 |
|---|---|---|---|
| `0x331` 四种 byte0 覆写策略 | `fwTlsscRestoreByteEx()` + `fwNrCacheShapeValid()`；`Settings.tlssc_mode` 存 NVS `c331m`，网页下拉可选；`nrModeChanged()` 使旧缓存形状失效并复位落盘标记 | `service_settings.h` 的 `ChinaRestoreMode` / `chinaRestorePatchByte0`（`0x1B` / `0x12` / `low3=3` / `low3=2`），逐位一致 | 256 个 b0 × 4 策略的位保持、越界回落、跨模式缓存拒绝单测；源码契约检查 |
| no-reboot 补发休眠门控 | `fwNrGate()` / `fwNrWakeConfirmed()` / `fwNrConfirmAdvance()` / `fwNrReplayAllowed()`；`rt.nrGate` + `/api/state` 的 `nr_gate` / `nr_gate_name` / `nr_wake_pending` | `eap_anti_restart.h`：`EAP_NR_BOOT_BLIND_MS 10 s`、`EAP_NR_STOCK_FRESH_MS 2.5 s`、休眠断流 ≥6 s 后需 2.5 s 内 ≥2 帧原厂 `0x331` 才恢复 20/10 Hz 补发，首帧仍由 `chinaRestoreEcho()` 即时回显 | 门控四级状态、10 s/2.5 s 边界、确认帧数与超时重置、uint32 回绕共 22 个新增用例；契约检查确认 `nrTick()` 真的调用 |
| RTC_NOINIT 12 次重启黑匣子 | `bootDiagRecord()` / `bootDiagTick()` + `fwBootDiagSlot()`；记录复位原因 / 上次运行时长 / 空闲堆，纯观测 | Ultra 的 `RTC_NOINIT_ATTR` 12 次重启记录 | 环形槽边界单测 + 编译/链接验证；不写 NVS、不新增任务、不碰 TX 路径 |

**门控状态语义**：`off`（功能未开）/ `stock`（原厂 `0x331` 在 2.5 s 内新鲜，允许补发）/ `boot_prime`（上电 10 s 内、尚未见过原厂帧的有界盲发）/ `sleep_blocked`（睡车、待唤醒确认或新鲜度过期，静默）。发送仍须依次通过 `canLinkLive()` 与 `fwTxBlockReason()`，`canSend()` 仍是唯一出口——门控是**新增一道准入**，不是绕过既有五闸。

**与 1.0.7 快速补发的关系**：40 Hz 前 5 s、10 Hz 之后、800 帧上限与 `gBootMs+0` 窗口起点全部未动。车醒着时原厂 `0x331` 约 1 Hz，2.5 s 新鲜窗口几乎总能满足；新增门控只在真正休眠/线束无帧时把补发刹住，避免模块自己的补发把车机从休眠里唤醒。`0x331` 到达后的 100 ms 让位窗（`CAN_STOCK_FRESH_MS`）与本版的 2.5 s 新鲜窗（`NR_STOCK_FRESH_MS`）用途不同，勿混淆。

**明确未纳入（未验证的不做）**：

| 项 | 不做的理由 |
|---|---|
| CAN-First 冷启动快照 | 本固件 setup 里 `twaiBegin(false)` 本就在读 NVS 后立即执行；Ultra 的快照是为三路 TWAI + profile/GPIO/USB 复杂初始化设计，单路的加速收益没有实车时序数据支撑 |
| `0x309 → 0x3DB` 无限距离召唤 | `0x309` 是否在 X179 13/14 这条 Chassis 单路上未抓包确认；Ultra 的 `P4_CHASSIS` 是三路模型里的另一套映射 |
| 局部唤醒有界恢复 / OTA 失败自愈 / 中文抓包 CSV / 片内温度 / ETag 304 + 低堆熔断 | 前四者依赖实车或平台行为验证；ETag 与现有 `Cache-Control: no-store`（页面含 CSRF token）冲突；本页 gzip 仅 13.2 KB，低堆风险低 |
| 离车自动泊入 / Kickdown / 远光爆闪 / BLE 氛围灯 / HUD / SoH 面板 / Nag 自动变道暂停 | 依赖 PARTY/BODY 闭环或额外外设，单路 Chassis 上做了也是空跑 |

**NVS 迁移**：只新增 `c331m` 一键，缺省 0（= 1.0.7 的 `0x1B` 行为），越界回落 0；`settingsLoadRaw` / `settingsWrite` / `settingsEqual` 三处同步覆盖，避免"改了开关不落盘"的 1.0.4 老问题。`c331` 缓存按当前策略形状校验，形状不符直接不加载。

**单测**：`tests/test_fw_pure.py` 从 80 扩到 **102 用例**，其中 `TestUltra108Contract.test_unverified_features_not_in_firmware` 直接把上面那张"未纳入清单"变成源码级断言（`UltraFastBootBlob`、`sruTransmitChassisDirect`、`0x3DBu`、`ultraAwayParkObserve`、`If-None-Match`、`temperatureRead`、`otaFailsafeRebootTick` 均不得出现）。

**诚实边界**：四种策略除 `0x1B` 外的三种、以及 2.5 s/10 s/2 帧这些数值，都是**照抄上游源码并经 host 逻辑验证**，不是在本车型的实车上标定过的；`0x331` 在不同车机版本上的 tier 语义差异仍需实车抓包确认。黑匣子依赖 RTC slow memory，掉电即丢，只作当次上电周期的排障线索。

---

## 一、按源码核对后的帧与位

| 功能 | 帧 | 读 / 写 | T2 源码依据 | 本固件 |
|---|---|---|---|---|
| TLSSC Restore | `0x331` | 保留 byte0 高 2 位，低 6 位 → `0x1B`，同帧回显 | `vehicle_logic.h:4105 doInjectTlsscRestore()`；CAN B `can_runtime.h:712` | `handle331()` |
| no-reboot 补发 | `0x331` | 缓存补丁载荷；窗口 60 s、**前 5 s 40 Hz / 之后 10 Hz**、最多 800 帧（1.0.7 起）；车端帧后仅避让 100 ms；`0x331` 消失 >6 s 重现、任意帧静默 >6 s 恢复、链路代次变化 → 重开窗；**仅统一 TX 门控放行且总线在线时发** | `t2can-no-reboot` 的 `tlssc_replay.h` | `nrLoad()/nrTick()/nrArmWindow()/nrPersistIfDirty()` |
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
| `config.h` | 引脚、窗口阈值、版本号（`1.0.8-chassis`）、默认 热点密码/热点名称、1.0.6 RX/alert/监督常量、1.0.7 开机时序常量 |
| `can_link.h` | TWAI 500 kbps、LISTEN_ONLY/NORMAL 切换、发送封装（重试/清队列/链路代次）、一次性回显过滤、总线在线判定、BUS-OFF 恢复 |
| `features.h` | 0x331/0x3FD/0x3F8/0x399/0x118 处理、AP/NOA 门控、失败标志、Snooze |
| `settings.cpp/.h` | 配置结构、NVS、运行统计、事件日志（8 条环形） |
| `web.h` + `web_ui.h` | WebServer：`/`、`/api/state`、`/api/set`、`/api/action`；页面 gzip 后约 13.2 KB 存 PROGMEM（1.0.8） |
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

**上电顺序**：读 NVS → 读 `c331` 缓存 → 按 `inject` 决定 TWAI 初始模式（一律 LISTEN_ONLY）→ 起 CAN 任务与监督任务 → 若 `tlssc_restore && no_reboot` 开 60 s 补发窗口（**1.0.7 起 `gBootMs+0` 立即起算**，实际发送仍过统一 TX 门控）。**上电 100 ms 内的帧不处理**（1.0.7 前是 1.5 s）；首帧到达即视为总线稳定证据。1.0.8 起 `setup()` 先 `bootDiagRecord()` 快照上次退出状态，`nrTick()` 先算 `fwNrGate()` 再决定是否补发，`canSend()` 仍是唯一出口。

**总线在线判定**：`rt.stockRxMs` 只在收到**非自发**帧时刷新；`canLinkLive(now)` = **3 s** 内有非自发帧。`nrTick()`、TX 门控与失败灯判定都用它，避免休眠/线束未接时盲发把错误计数堆到 BUS-OFF。

**发送层**：`canSend()` 是所有发送的唯一出口，先过 `fwTxBlockReason()` 统一门控（见 §零之三 / §零之四），再以 5 / 15 / 30 ms 三档有界重试；每次超时先 `twai_clear_transmit_queue()`；`linkEpochBump()` 在重装驱动 / BUS-OFF 恢复时递增代次并作废在途重试、回显指纹与刹车源；deadman 降级立即静默。

**自回显过滤**：每次 TX 成功在 `gTxMutex` 内登记 `(id, dlc, 8 字节, 250 ms)`，RX 命中即吞掉并**作废该指纹**（一次性）；寿命覆盖 `rx_queue_len=32` 的最坏排队延迟；`rx_queue_high` 统计队列高水位。

**AP / NOA 门控**：`apActiveNow()` = `0x399` 的 state 3–6 且 1.5 s 内收到；`apNoaNow()` = state 5 且新鲜。TLSSC 开关位、R79、DMS、视觉限速、0x3F8、TSL9、ISA 全部以 AP 为前置；ULC Snooze 额外要求 NOA。**`0x331` TLSSC Restore 与 no-reboot 不依赖 0x399。**

**TSL9 窗口**：首次进入 AP 激活（inactive→active，或 `0x399` 中断超过 1.5 s 后重新激活）记为该次 AP 会话起点；默认只在之后 12 s 内把 handsOn 2/3/4 改为 1；可在网页关闭窗口（AP 全程改写）或切 V8.2（仅 4→1）。ISA 不受窗口影响。

**0x399 改写**：counter 在 `data[6]` 高 4 位 +1；checksum 重算覆盖整帧 `data[0..6]`；每次只发一帧合并后的副本（handsOn 与 ISA 同帧完成）。

**BUS-OFF**：每 500 ms 查状态；`BUS_OFF` → 代次 +1、清发送队列、清回显指纹、`twai_initiate_recovery()`；`STOPPED` → `twai_start()`。

**NVS 键（命名空间 `atomch`）**

| 键 | 类型 | 默认 | 含义 |
|---|---|---|---|
| `inject` | bool | false | 总注入（G39 短按）；上电一律先 LISTEN_ONLY，稳定后才自动武装 |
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

> **1.0.3 新增键**：`apkey`（string，8–32 字符）——热点密码。1.0.3/1.0.4 为首次上电随机生成；**1.0.5 起统一默认 `1234578`**，可在网页「设备操作」里修改并存 NVS；恢复默认清 NVS 后回到默认值。
>
> **1.0.4 新增门控键**（bool，缺省 `true`，旧 NVS 无键即默认全开）：`gen` 总闸、`gbus` 3 s bus-awake、`gfr` ECHO 25 ms 新鲜度、`gbrk` 0x145 刹车互锁、`gadm` 0x318 管理性保持。驱动就绪闸是硬件底线，不提供开关。
>
> **1.0.5 新增键**：`apssid`（string，1–32 字符）——热点名称，默认 `ATOM-CHASSIS`；`apv`（uchar，值 5）——配网迁移标记，用于识别并重置旧版随机 `apkey`。两者都在「恢复默认设置」清 NVS 后按默认值重新写入。

> 1.0.0 遗留键 `nag`/`nmin`/`nmax`/`wmin`/`wmax`/`nref` 不再读取，留在 NVS 无害；“恢复默认设置”会整区清空。

**写 flash 策略**：网页开关/滑块改动经 500 ms 防抖，只对**值发生变化的键**写 NVS（仅 loop 任务）；`settingsWrite()` 返回是否全部写成功，失败时保留 `gSaved` 与 dirty 由下一轮重试（v3.28.2）；`c331` 每上电最多写 1 次；CAN 任务从不碰 flash。

**失败判定（红 1 Hz 慢闪）**：`inject && tlssc_restore` 且 3 s 内有非自发帧、但 8 s 内无一次成功 `0x331` 回显。

---

## 四、编译信息（1.0.8）

| 项 | 值 |
|---|---|
| 工具链 | Arduino-ESP32 core **2.0.17** + arduino-cli 1.6.1，FQBN `esp32:esp32:m5stack-atom`，`--warnings all` 零警告 |
| 依赖库 | Adafruit NeoPixel 1.16.0（仅此一项） |
| 程序空间 | 816 105 B（**62%**，较 1.0.7 +3 000 B） |
| 全局 RAM | 47 408 B（**14%**，+32 B；RTC_NOINIT 黑匣子不计入 DRAM） |
| 任务 | `canTask`（core 0，优先级 5，栈 8192）+ `canSupervisorTask`（core 0，优先级 3，栈 4096）；loop / Web 在 core 1（1.0.8 未新增任务） |
| 应用 bin | `firmware/atom-chassis-fw-1.0.8.bin`，822 688 B，烧 `0x10000` |
| 合并 bin | `firmware/atom-chassis-fw-1.0.8-merged.bin`，888 224 B，烧 `0x0`（推荐） |
| SHA-256 | app `595c738c1be9dcedcfbd5956ef5a35edddef0de77550b034f321f50ba816de8b`<br>merged `dd4bbe205dd9aeb88b7e9fc6a3b0a94437a04e7d3ac7732f9711ff5b1c939ea4` |

---

## 五、已知限制 / 上车前验证

1. **只适用于老款 3/Y（SOP6–SOP9）X179 13/14（Chassis）**；新款 Y/YL 的 13/14 为空位（Chassis 在 X177）。
2. **0x399 在 Chassis B 是 T2 源码结论，但仍建议上车前 listen-only 确认**：看网页“0x399 收帧”是否增长；若为 0，所有 AP 门控功能（TLSSC 开关位/R79/DMS/视觉/0x3F8/TSL9/ISA）都不会动作，仅 `0x331` TLSSC Restore + no-reboot 独立可用。
3. TSL9 语义按 T2 默认（Extended 2/3/4→1 + 前 12 s），但本固件是整帧克隆而非 T2 的收改发多级队列，实车交互需台架验证。
4. R79 未做 T2 的手动驾驶/Summon 暂停与多段重试；ULC Snooze 是 30 s 定时保持。
5. 没有 OTA 升级、抓包/blackbox；升级只能 USB 重烧。
6. 网页无登录，AP 开启时同网段设备都能改开关；但 1.0.3 起写操作必须 POST + `Origin` 同源 + CSRF token，重启/重置还需确认 token。1.0.5 起 热点密码默认固定 `1234578`（安全性低于随机密码，仅适用于自有车辆/台架），可在网页修改并存 NVS；默认热点名称与默认密码请以串口日志为准。
9. `0x318` 管理性保持、`0x145` 刹车位与 `0x39D` IBST_status 的位布局未经实车抓包确认；`0x39D` 只做能力侦听，不参与阻塞，避免错误解析造成假拦截。
10. T2 的 2 ms 等待 / 150 ms 静默 / 340 ms 硬截止多段时序屏障、TX barrier 与紧急 flush 仍未移植；本固件的 TX barrier 等价物是 `gLinkEpoch` + `gTxMutex`。
7. 统一 TX 门控依据的是「本帧出队时刻」的 `rx_ms`，并非总线上的真实到达时间戳；RX 队列严重积压时由 25 ms 新鲜度闸直接丢弃，配合 `rx_queue_high` 观测。该闸可用 `gate_fresh` 关闭（仅台架对照实验）。
8. **1.0.4 起已语义纠偏**：`0x39B` 只做 Legacy Body DAS_status 路由侦听（不解析、不是 Autopark），`0x318` 只作通用「管理性保持」输入（字段来自 flipper）；两者的位布局均未经实车抓包确认，若该帧不存在则对应门控不会误触发（fail-closed）。
