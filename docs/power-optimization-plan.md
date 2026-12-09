# PaperCrate 墨水屏双设备固件省电优化方案

> **适用范围**：`firmware/`（**reTerminal Sticky**，ESP-IDF `6.0.2`）与 `firmware-read-pico/`（**Read Pico / 小纸 Pico**，ESP-IDF `6.1`）。  
> **隔离原则**：严格遵守仓库双设备隔离约束——独立 SDK、独立引脚/传感器/PMU 驱动；禁止复制 Sticky 引脚到 Read Pico，禁止在 Read Pico 伪造陀螺仪数据，禁止触碰 Read Pico 的 CW32L010 出厂 VCOM 校准或 SY7636A 电压调优，不触碰 Sticky 未经硬件验证的 `GPIO39`（charger EN）。  
> **状态说明**：
> - **reTerminal Sticky**（`firmware/`，ESP-IDF `6.0.2`）：**P0 + P1 + P2 已全部编码落地、通过 Host 单元测试并完成原生编译、烧录与串口启动实测验证**（`PM enabled`、`IMU LP_REST`、`GPIO7`/`GPIO21` 中断、Wi-Fi `listen_interval=5`、Keep-Alive、`e-paper entered deep sleep (EPD_EN=0)` 与 USB-C `GPIO39` 充电均已观测通过；离线长按/拔线 5 分钟自动 Deep Sleep 与 PPK2 续航曲线待物理验收）。
> - **Read Pico**（`firmware-read-pico/`，ESP-IDF `6.1`）：**P0 + P1 + P2 已全部编码落地、通过 4 项 Host C99 单元测试，并已完成 `codecraft lock-project .`、`codecraft build-project .`、烧录至 `/dev/cu.usbmodem2101` 与串口启动实测验证**（已验证 `Factory VCOM loaded from PMU: 1580 mV`、`PM enabled: DFS 80..240 MHz + auto light sleep`、`Auto light sleep -> PAUSED (ext_power=1 usb=1)` 保持 USB-Serial/JTAG 在线、`SC7A20H` 姿态识别、`li: 5`、`STA got IP: 192.168.16.97` 及无 Underrun/Watchdog 的正常刷屏关轨 `sy7636a: rails off`）；拔线电池态交互、手按电源键浅睡与竖屏 5 分钟无操作保留封面自动浅睡/拿起唤醒及实机续航曲线待物理验收。

---

## 1. 现状耗电根因审计（基于当前代码核实）

### 1.1 reTerminal Sticky（750 mAh 锂电池，目前耗电快的主要原因）

通过审计 `firmware/devices/reterminal-sticky/` 现有代码，发现 **7 项叠加的持续高功耗源**：

1. **CPU 全速锁定 240 MHz，未启用 ESP-IDF 电源管理与 Tickless Idle**  
   - `sdkconfig.defaults`（`firmware/devices/reterminal-sticky/targets/examples/epd_hello/sdkconfig.defaults`）设置了 `CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ_240=y`，且未启用 `CONFIG_PM_ENABLE`、`CONFIG_FREERTOS_USE_TICKLESS_IDLE` 与 `CONFIG_ESP_SLEEP_POWER_DOWN_FLASH`。  
   - 导致 ESP32-S3 在两次主循环的空闲等待期间无法降频（DFS）也无法进入自动 Light-Sleep，CPU 与外设时钟持续全速空转。
2. **20 Hz（50 ms）高频主动轮询循环**  
   - `main.c`（`LOOP_PERIOD_MS = 50U`）每 50 ms 依次执行 I2C1 读取 IMU、I2C0 读取触摸、GPIO 按键轮询与状态机更新，持续阻塞系统进入低功耗空闲窗口。
3. **2 秒高频短连接 HTTP `/api/health` 轮询 + Wi-Fi 仅开启 `WIFI_PS_MIN_MODEM`**  
   - `main.c`（`HEALTH_POLL_MS = 2000U`）与 `bridge_client.c` 每 2 秒新建一次 TCP 连接（`esp_http_client_init` → TCP 握手 → HTTP GET → `close`/`cleanup`）。即便在**竖屏静止待机**状态下仍每 2 秒唤醒射频收发数据；`sticky_wifi.c` 仅配置 `WIFI_PS_MIN_MODEM`，Wi-Fi 基带必须按路由器每个 DTIM 信标周期（通常 ~100–300 ms）醒来监听。
4. **SSD1677 电子纸电源使能持续拉高，未进入面板 Deep Sleep**  
   - `bsp_epd.c` 中 `epd_init()` 及每次刷新将 `BSP_PIN_EPD_EN`（`GPIO47`）置为 `1` 后从未拉低，也未在刷新完成后向 SSD1677 发送 Deep Sleep 指令（`0x10`）。面板升压/内部逻辑持续挂电产生静态漏电。
5. **LSM6DS3TR-C 陀螺仪 104 Hz 常开**  
   - `sticky_i2c1.c` 在初始化时写入 `LSM6DS3_REG_CTRL1 = 0x40`（104 Hz 加速度计）和 `LSM6DS3_REG_CTRL2 = 0x40`（104 Hz 陀螺仪），且之后永不关闭。6 轴 IMU 中的陀螺仪单模块在 104 Hz 连续模式下就会额外消耗约 **~0.9–1.3 mA**，而设备绝大多数时间静止放在桌面或吸附在墙面/手机背壳上。
6. **GT911 电容触摸常亮并每 50 ms I2C 轮询**  
   - `sticky_touch.c` 将 `BSP_PIN_TOUCH_PWR`（`GPIO42`）持续置高，且未使用硬件中断引脚 `BSP_PIN_TOUCH_INT`（`GPIO21`），而是每 50 ms 通过 I2C0 读 `0x814E` 状态寄存器，导致 GT911 无法处于低功耗休眠模式，也频繁唤醒主控与 I2C0 总线。
7. **手动 Deep Sleep 流程缺少外设断电序列**  
   - `sticky_power.c` 的 `sticky_enter_deep_sleep()` 仅配置了 `GPIO4`（AI 键）的 `EXT1` 唤醒并调用 `esp_deep_sleep_start()`，未按 `reference/deep-sleep-wake.md` 在休眠前显式关闭 Wi-Fi、IMU、GT911（`GPIO42`）、EPD（`GPIO47`）、麦克风（`GPIO38`）与 microSD（`GPIO10`），容易造成外设背电与睡眠漏电。

### 1.2 Read Pico（小纸 Pico 4.7"，对比现状）

通过审计 `firmware-read-pico/devices/read-pico/` 现有代码：

| 维度 | Read Pico 现状 | 主要省电缺口 |
| :--- | :--- | :--- |
| **电源管理 (`sdkconfig.defaults`)** | `CONFIG_PM_ENABLE=n`，CPU 240 MHz，Flash/PSRAM 120 MHz HPM | 未启用 DFS 与 Tickless Idle 自动 Light-Sleep |
| **EPD 高压/电源轨** | **已优化**：`pico_canvas.c` 刷新后 8 s（`EPD_IDLE_POWEROFF_MS`）自动调用 `bsp_epd_poweroff_rails()` | 保持不变（切勿改动 VCOM/SY7636A 调优） |
| **按键休眠** | **已优化**：`pico_power.c` 支持 PMU 电源键触发 Light-Sleep（停止 Wi-Fi、关 `SC7A20H`、置 `CST836U` 为 `DEEPSLEEP`、仅保留 `IOE_INT=GPIO41` 唤醒，且**不暂停 Mac 播放**） | 仅支持手动按电源键进入，缺少竖屏静置自动休眠 |
| **传感器与触摸轮询** | `main.c` 仍以 50 ms 轮询 `SC7A20H`（仅 3 轴加速度计）+ `CST836U` + `CW32L010` | 未使用已接出的中断引脚 `ACCEL_INT1=GPIO1`、`TP_INT=GPIO43`、`IOE_INT=GPIO41` |
| **Wi-Fi 与 HTTP 轮询** | `pico_wifi.c` 用 `WIFI_PS_MIN_MODEM`，`pico_bridge_client.c` 每 2 s 短连接轮询 `/api/health` | 同 Sticky，静态竖屏下高频短连接 TCP/HTTP 唤醒射频 |

---

## 2. 乐鑫官方 & 行业电子纸低功耗参考架构

结合乐鑫 **ESP-IDF 官方文档（ESP32-S3 Power Management / Wi-Fi Sleep / Tickless Idle）** 与商用电子纸终端（Kindle、TRMNL、墨案/小纸等）的成熟实践，核心原则如下：

1. **Wi-Fi 在线态 ≠ CPU 全速态（Automatic Light-Sleep + `WIFI_PS_MAX_MODEM`）**  
   - 在联网状态下不可直接死循环调用 `esp_light_sleep_start()`（会断开 Wi-Fi），而应启用 **`CONFIG_PM_ENABLE=y` + `CONFIG_FREERTOS_USE_TICKLESS_IDLE=y` + `esp_pm_configure(.light_sleep_enable = true)`**。FreeRTOS 空闲时会自动门控 CPU 与时钟并进入自动 Light-Sleep，由 Wi-Fi 驱动内部电源锁按 AP 信标窗口唤醒。  
   - 同时配合 **`CONFIG_ESP_SLEEP_POWER_DOWN_FLASH=y`** 切断外部 SPI Flash 睡眠供电，避免 ESP32-S3 睡眠漏电被卡在 ~1.5–2.5 mA。  
   - 将电池模式 Wi-Fi 从 `WIFI_PS_MIN_MODEM` 升级为 **`WIFI_PS_MAX_MODEM` + `listen_interval`（如 3–10 个 Beacon，约 307 ms–1.02 s）**；根据 Espressif 与社区实测基准，ESP32-S3 在自动 Light-Sleep + `MAX_MODEM` 下的 Wi-Fi 保活平均电流可降至 **~1.3–6.5 mA**（相对全速轮询约 65–95 mA 下降一个数量级）。
2. **用长连接 / 自适应低频拉取替代 2 秒短连接 TCP 握手**  
   - Mac Bridge（`mac-bridge/src/papercrate/app.py`）已原生提供 **`ws://<host>:8787/ws` WebSocket 推送通道**。设备从「每 2 秒新建 TCP + HTTP 请求」改为「长连接 WebSocket 推送或 HTTP Keep-Alive + 自适应心率（播放中 3–5 s / 竖屏静止 15–30 s）」，可大幅削减射频活跃占比（TX 峰值电流 > 200 mA）。
3. **四级设备电源状态机（商用电子纸标准模型）**  
   - **L0 交互活跃态（Active Interaction）**：切歌、翻阅唱片架、刷屏瞬间，CPU 升频、触摸/IMU 全响应（持续数秒）。  
   - **L1 横置播放联网态（Connected Playing / Auto Light-Sleep）**：Mac 正在播放音乐、电子纸无需频繁刷屏；自动 Light-Sleep + `WIFI_PS_MAX_MODEM` + 长连接待命。  
   - **L2 竖屏静置低功耗态（Portrait Idle）**：屏幕保持静止封面（电子纸零功耗维持画面），关闭陀螺仪、降低轮询/心跳频率，触摸仅中断唤醒。  
   - **L3 深度/浅度休眠态（Standby Sleep）**：长按休眠或竖屏无操作超时自动进入；切断非必要外设电源轨，仅保留物理按键与 IMU 运动中断唤醒。

---

## 3. reTerminal Sticky 专属优化方案（分阶段实施）

### 相关硬件资源与约束（核自 `firmware/devices/reterminal-sticky/AGENTS.md` & `bsp_pins.h`）
- 电源锁存：`HOLD=GPIO45`、`LOCK=GPIO46`（运行与 Deep Sleep 期间按官方要求维持逻辑，休眠外设前先完成刷屏）；`EXT_PWR=GPIO9`；**`CHARGER_EN=GPIO39` 保持不触碰**。
- 外设电源门控：`EPD_EN=GPIO47`、`TOUCH_PWR=GPIO42`、`PDM_EN=GPIO38`、`SD_PWR=GPIO10`。
- 硬件中断源：`KEY_AI=GPIO4`（Active Low，Deep Sleep EXT1 唤醒源）、`IMU_INT=GPIO7`（LSM6DS3TR-C INT，RTC GPIO，可作 Deep Sleep EXT1 唤醒源）、`TOUCH_INT=GPIO21`（GT911 INT）。

### Phase P0：立竿见影（低风险，不改变现有交互体验）
1. **启用 ESP-IDF 自动 Light-Sleep 与 DFS**（`sdkconfig.defaults` + `main.c`）：
   - 开启 `CONFIG_PM_ENABLE=y`、`CONFIG_FREERTOS_USE_TICKLESS_IDLE=y`、`CONFIG_ESP_SLEEP_POWER_DOWN_FLASH=y`。
   - `main.c` 初始化阶段调用 `esp_pm_configure(&pm_cfg)`（`max_freq_mhz = 240` 或 `160`，`min_freq_mhz = 40`/`80`，`light_sleep_enable = true`）。
   - 在 `bsp_epd.c` 刷屏期间通过 `esp_pm_lock_acquire(ESP_PM_NO_LIGHT_SLEEP)` 保护 SPI2 DMA 传输，刷新结束立刻释放。
2. **EPD 面板用完即断电 / Deep Sleep**（`bsp_epd.c`）：
   - `bsp_epd_update` / `bsp_epd_update_gray4` 等待 `BUSY` 空闲结束后，向 SSD1677 发送 Deep Sleep Mode 1 命令 `0x10`（参数 `0x01`），随后延时 2 ms 拉低 `BSP_PIN_EPD_EN`（`GPIO47`）并做好 SPI 引脚隔离，彻底消除面板静止期漏电。下次刷新时先拉高 `GPIO47` 并走硬件 `RST` 复位唤醒（现有 `epd_update` 已在 `s_full_needed || !s_partial_prepared` 时做复位，需确保局部快刷前也先确保上电）。
3. **关闭常驻 104 Hz 陀螺仪 + 降频加速度计**（`sticky_i2c1.c`）：
   - **常态（静止 / 监听姿态）**：将 `LSM6DS3_REG_CTRL2` 设为 `0x00`（陀螺仪 Power-Down），直接省下约 **~1 mA**；`LSM6DS3_REG_CTRL1` 设为低功耗低采样率（如 `26 Hz` Low-Power 模式 `0x20` + `CTRL6_C` 开启 `XL_HM_MODE=1`）。
   - **按需激活陀螺仪**：仅当检测到加速度倾角偏离静止阈值（手拿起设备准备做 Tilt 切专辑动作）时，短暂唤醒陀螺仪（`0x40`）2–3 秒完成倾斜判定，稳定后立即回到 Power-Down。
4. **Wi-Fi 切换 `WIFI_PS_MAX_MODEM` + 自适应轮询 + HTTP Keep-Alive**（`sticky_wifi.c` + `bridge_client.c` + `main.c`）：
   - 电池供电时配置 `sta.listen_interval = 5`（约 512 ms）并启用 `esp_wifi_set_ps(WIFI_PS_MAX_MODEM)`；插电（`batt.ext_power`）时切回 `WIFI_PS_NONE`。
   - `bridge_client.c` 复用持久 `esp_http_client_handle_t`（HTTP Keep-Alive），避免每 2 s 重新 TCP 三次握手。
   - 自适应心跳周期：刚交互后 2 s、横置稳定播放 5 s、竖屏静止待机 15 s（或接入 WebSocket `/ws` 事件推送）。

### Phase P1：事件中断驱动，消灭 50 ms 轮询空转
1. **GT911 中断唤醒 + 空闲自动休眠**（`sticky_touch.c`）：
   - 将 `BSP_PIN_TOUCH_INT`（`GPIO21`）配置为上升/下降沿中断通知主任务；无中断期间不再每 50 ms 读 I2C0。
   - 触摸空闲超过 15–30 s（且处于竖屏静止状态）时，向 GT911 写入 Sleep 命令（`0x8040 = 0x05`）或直接拉低 `BSP_PIN_TOUCH_PWR`（`GPIO42`）彻底断电（仅靠按键/姿态唤醒后再给触摸上电复位）。
2. **主循环改为 `xTaskNotifyWait` 事件驱动**：
   - 将 `main.c` 的固定 `50 ms` `vTaskDelay` 改为阻塞等待通知（按键 GPIO 中断 + `IMU_INT` + `TOUCH_INT` + 软件定时器），静止期主任务可连续睡眠数秒零唤醒，使 FreeRTOS Tickless Idle 真正进入深睡眠窗口。

### Phase P2：竖屏无操作自动 Deep Sleep + 拿起即醒（Wake-on-Motion）
1. **规范化 `sticky_enter_deep_sleep()` 关断序列**（`sticky_power.c` + `main.c`）：
   - 严格按 `reference/deep-sleep-wake.md` 执行：先刷完黑屏/休眠封面 → 停止触摸与拉低 `GPIO42` → 确认 `EPD_EN (GPIO47)`、`PDM_EN (GPIO38)`、`SD_PWR (GPIO10)` 已拉低并用 `gpio_hold_en()` 锁定休眠电平 → 停止 Wi-Fi → 仅保留 `GPIO4`（AI 键）与 `GPIO7`（`IMU_INT`）作 `ESP_EXT1_WAKEUP_ANY_HIGH/LOW` 唤醒源 → 将当前状态与 `frame_ver` 写入 `RTC_NOINIT_ATTR` / `RTC_DATA_ATTR` 后进入 `esp_deep_sleep_start()`（整机功耗可压至数十至百微安级）。
2. **竖屏静止超时自动休眠（例如竖屏无操作 5 分钟后）**：
   - 休眠前配置 LSM6DS3TR-C 进入低功耗 Wake-on-Motion / 6D 姿态变化中断（输出到 `INT1 -> GPIO7`，仅开加速度计 12.5 Hz/26 Hz，功耗 ~20–30 µA）。
   - 用户**拿起 Sticky 或横置放入唱片架**触发 `GPIO7` 唤醒，或按下 AI 键触发 `GPIO4` 唤醒；重启后优先从 RTC 内存恢复上一帧摘要，快速连 Wi-Fi 并同步 Mac 状态。

---

## 4. Read Pico（小纸 Pico 4.7"）专属优化方案

### 相关硬件资源与安全约束（核自 `firmware-read-pico/devices/read-pico/AGENTS.md`）
- 严禁暴露或修改 CW32L010 VCOM 与 SY7636A 电压/波形调优；保留 `read_pico_init()` 与只读 `read_pico_pmu_vcom_get()`。
- 姿态传感器 `SC7A20H` 仅有 3 轴加速度计（无陀螺仪），严禁复用 Sticky 的 6 轴代码。
- 16-bit 并行 LCD + `epdiy` DMA 对系统主频与总线带宽敏感，需保留 `WHOLE_ARCHIVE` 与 Flash/PSRAM HPM 兼容，**不能在刷屏期间降频或睡眠**。

### Phase P0：DFS + 锁保护刷屏 + 网络节能
1. **安全启用 `CONFIG_PM_ENABLE=y` 与 Tickless Idle**（`firmware-read-pico/.../sdkconfig.defaults` + `pico_canvas.c`）：
   - 配置 `esp_pm_configure`：`max_freq_mhz = 240`，`min_freq_mhz = 80`（避免 120 MHz HPM 外设下主频过低引起总线异常），`light_sleep_enable = true`。
   - **关键保护**：在 `pico_canvas_present_gray16()` / `pico_canvas_blit_raw_*()` 整个 `epdiy` 刷屏阶段前获取 `ESP_PM_CPU_FREQ_MAX` 与 `ESP_PM_NO_LIGHT_SLEEP` 电源锁，刷屏完成后 `bsp_epd_poweroff_rails()` 前释放锁——既杜绝 `epdiy` DMA Underrun 花屏，又让静态显示期享受自动 Light-Sleep。
2. **Wi-Fi `WIFI_PS_MAX_MODEM` + Keep-Alive / 自适应轮询**（`pico_wifi.c` + `pico_bridge_client.c`）：
   - 电池供电时启用 `WIFI_PS_MAX_MODEM` + `listen_interval = 5`，复用 HTTP Keep-Alive 连接，竖屏静态时将 `/api/health` 拉长至 15 s（或改用 WebSocket 推送）。

### Phase P1：利用已有硬件中断替代 50 ms 轮询
1. **接入三路硬件中断**（`main.c` + `pico_input.c`）：
   - `READ_PICO_IOE_INT_GPIO (GPIO41)`：监听 CW32L010 PMU 按键事件，取代每 50 ms I2C 轮询 PMU。
   - `TP_INT (GPIO43)`：仅当 `CST836U` 有触摸中断触发时读取触摸坐标；静置无触摸后可切入低功耗检测间隔。
   - `ACCEL_INT1 (GPIO1)`：配置 `SC7A20H` 为低 ODR（如 25 Hz）+ 显著运动/6D 方向中断，平时主循环阻塞等待中断，不周期性轮询 I2C0。

### Phase P2：竖屏静置自动 Light-Sleep（保持不暂停 Mac 播放原则）
1. **自动浅睡眠策略**（`main.c` + `pico_power.c`）：
   - Read Pico 本身在 Mac 播放时不依赖自身一直联网维持播放（`pico_power_enter_light_sleep()` 已验证不向 Mac 发送 `pause`）。
   - 在竖屏模式且无交互超过设定时间（如 5 分钟）后，自动调用扩展后的 `pico_power_enter_light_sleep()`：关闭 Wi-Fi、关闭 EPD 高压轨、置 `CST836U` 为休眠态，但保留 `SC7A20H` 超低功耗加速度中断（`GPIO1`）与 `FCA9555/PMU` 电源键中断（`GPIO41`）双路唤醒。用户拿起设备横置或按下电源键即秒级唤醒重连同步。

---

## 5. 预期功耗与续航对比矩阵（架构估算值，待实机测算验证）

> **注意**：下表为基于 ESP32-S3 数据手册、ESP-IDF 功耗基准与板载外设规格书的**理论估算值**，实际整机待机/工作电流受板载 LDO 静态电流、路由器 DTIM 周期与硬件版本影响，需在实机上通过功耗仪（PPK2 / USB 电流表）与电量计实测校准。

| 设备与模式 | 当前实现估算平均电流 | P0 优化后（DFS + `MAX_MODEM` + 关陀螺仪/EPD 断电） | P1+P2 优化后（中断驱动 + 超时休眠） |
| :--- | :--- | :--- | :--- |
| **reTerminal Sticky**（750 mAh）<br>横置联网播放态 | ~45–75 mA<br>（预计 ~10–16 h） | ~8–18 mA<br>（预计 ~40–90 h） | ~4–10 mA<br>（预计数天级） |
| **reTerminal Sticky**（750 mAh）<br>竖屏静置 / 自动休眠 | ~40–70 mA<br>（持续 2s HTTP + 陀螺仪） | ~5–12 mA<br>（降频轮询 + 关陀螺仪 + 关 EPD） | **< 0.3–1 mA**（Deep Sleep + IMU Wake-on-Motion） |
| **Read Pico**（4.7" 16 阶灰）<br>横置联网播放态 | ~40–70 mA | ~8–16 mA（DFS + 锁保护刷屏 + `MAX_MODEM`） | ~4–9 mA（中断驱动 + Keep-Alive/WS） |
| **Read Pico**（4.7" 16 阶灰）<br>竖屏静置 / 自动休眠 | ~35–60 mA（50 ms 轮询 + 2s HTTP） | ~5–12 mA | **~0.5–2 mA**（自动 Light-Sleep + `GPIO1`/`GPIO41` 唤醒） |

---

## 6. 实机验证与回归验收方案

每阶段实施前先采集基准（Baseline），实施后逐项验证，**严格区分 Host 检查、原生构建、烧录/传输与物理实机验收**：

1. **电流与电量斜率实测**：
   - 使用 Nordic PPK2 / 精密 USB 电流表或连续记录 BQ27220（Sticky `voltage_mv` / `soc_pct`）与 CW32L010（Read Pico `battery_mv` / `soc_permille`）静置 2 小时掉电曲线。
2. **关键回归红线**：
   - **Sticky**：检查 `BSP_PIN_EPD_EN` 拉低后再局部快刷是否发生残影或通信超时；确认 Deep Sleep 唤醒后姿态、Wi-Fi 重连与 Mac Bridge 同步时间 < 3 s；绝不修改 `GPIO39`。
   - **Read Pico**：重点观察 `CONFIG_PM_ENABLE=y` 下连续执行 10 次 GC16/DU 刷屏是否出现 LCD DMA Underrun；验证自动 Light-Sleep 期间 **Mac 音乐播放不被暂停**；验证 CW32L010 VCOM 读取正常，无 SY7636A 异常报错。
3. **回退开关**：
   - 各阶段优化建议通过 `Kconfig` / 宏开关（如 `PAPERCRATE_ENABLE_AUTO_SLEEP`）控制，方便逐项对比功耗收益并在出现异常时一键回退。
