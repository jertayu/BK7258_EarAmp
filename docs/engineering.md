# EarAmp 工程说明

| 基线 | 内容 |
| --- | --- |
| 硬件 | PCB2，原理图与网表导出版本为 2026-12-04 |
| 固件 | 当前源码包含 5 ms PCM 淡入淡出和连接期间的暂停保持 |
| SDK | Beken Armino SMP `release/v3.1.1.9`，构建验证提交 `c3b560f3b972db7bf3883edaffa3b49060a865cd` |
| 样机状态 | 已完成 UART、DAC 通信及本地测试音流程联调，整机性能和新版爆音表现待测 |

EarAmp 的第一阶段目标是把手机或电脑的蓝牙媒体流稳定送到耳机，并让每个环节都能独立排查。本地测试音验证音频输出，UART 用来定位板级时序和传输故障，BLE 用来在播放时观察状态。

## 系统架构

~~~mermaid
flowchart LR
    Host["手机 / 电脑"] -->|"经典蓝牙 A2DP · SBC"| CP["BK7258 CP · 蓝牙控制器"]
    CP -->|"AP–CP IPC"| Rx["AP · A2DP 接收与 SBC 帧队列"]
    Rx --> Decode["播放任务 · SBC 解码"]
    Decode --> PCM["PCM 写入与淡入淡出"]
    Tone["UART 本地测试音"] --> PCM
    PCM --> DMA["SDK I²S2 从机与 DMA 环形缓冲"]
    DMA -->|"P43 · SDIN1"| U10["U10 · TXU0204"]
    U10 --> DAC["U2 · CS43198"]
    DAC -.->|"BCLK / LRCK"| U10
    U10 -.->|"P40 / P41"| DMA
    DAC --> Amp["U3 / U4 · OPA1622"]
    Amp --> Jack["3.5 mm 单端 / 4.4 mm 平衡"]
    Control["AP · 旋钮、按键和板级控制"] -->|"GPIO 开漏 I²C · U12"| DAC
    Control -->|"电源 / 使能"| Amp
    Control <-->|"AVRCP / 配对"| Rx
    Control --> LCD["SPI1 · ST7789 横屏"]
    Rx --> Monitor["BLE GATT 只读快照"]
    Control --> Monitor
    Monitor --> PC["Windows 监测工具"]
~~~

本地测试音与无线播放共用 PCM 输出、淡入淡出和 DMA 路径。CP 入口沿用 SDK 耳机示例，AP 保留上游配对、存储和 SBC 解码能力，并接入 PCB2 的外置音频链路。

## 硬件

### 主要器件和信号

| 位号 | 器件 | 职责 |
| --- | --- | --- |
| U1 | LC-OPEN-BK7258-MOD | 蓝牙、SBC 解码、I²S、显示和状态采集。固件分区面向 8 MiB Flash、16 MiB PSRAM 布局。 |
| U2、X2 | CS43198-CNZR、24.576 MHz 有源振荡器 | U2 提供 I²S 时钟并将 PCM 转为伪差分模拟信号。X2 接 `XTI/MCLK`。 |
| U10 | TXU0204 | 跨接 BK7258 的 3.3 V 逻辑和 DAC 的 1.8 V 逻辑。BCLK/LRCK 从 DAC 流向 BK7258，SDIN1 从 BK7258 流向 DAC。 |
| U12 | TCA9406DCUR | 双向 I²C 电平转换。P38 为 SCL，P39 为 SDA。P13 同时控制 U10 和 U12 的使能。 |
| U3、U4 | OPA1622 | 组成左、右耳放，分别由 P12、P37 使能，供电为 ±3.3 V。 |
| CN4、CN2 | 3.5 mm、4.4 mm 耳机座 | CN4 使用 `L+`、`R+` 和地。CN2 使用四路主动输出 `L+`、`L−`、`R+`、`R−`。 |
| FPC1 | ST7789 面板接口 | 1.47 英寸 IPS TFT，SPI1 单向写屏。 |
| H1、SW6、SW7 | UART0、模组复位、电源开关 | 串口烧录和日志、手动模组复位、硬件切断 VSYS。 |

CS43198 是 PCB2 的装配基线。驱动也识别 CS43131 的 20 位 ID，后者的新版模拟输出仍需实测。使用 CS43131 时，固件保持 HPIN 开关关闭，装配时按[板级接口](spec/board-interfaces.md)核对内部充电泵和参考网络。两类耳机口分别验收。测平衡输出时，用差分探头或两路探头对板地采样后相减，示波器地夹接板地。[原理图第 2 页](../SCH_Schematic1_2026-12-04.pdf#page=2) · [PCB 图纸](../PCB_PCB2_2026-12-04.pdf) · [网表](../Netlist_Schematic1_2026-12-04.net)

### 电源树与控制

| 电源级 | 来源及去向 | 控制 |
| --- | --- | --- |
| USB-C、单节锂电池、VSYS | U8 BQ24074 管理 USB 输入与单节电池，系统输出经 SW7 进入 VSYS。 | SW7 为硬件断电。P22/P23 读取 `PGOOD#`／`CHG#`。 |
| 3.3 V 数字电源 | U9 TPS63070 从 VSYS 生成 `3.3V_D`，供模组和数字侧器件。 | 随 VSYS 建立。 |
| ±5 V 原始模拟电源 | U6 TPS65133 从 VSYS 生成 `+5V_RAW`、`−5V_RAW`。 | P36。 |
| DAC 供电 | U15 从 `+5V_RAW` 生成 3.6 V VP，U19 从 VP 生成 1.8 V 模拟电源，U20 从 `3.3V_D` 生成 1.8 V 数字电源。 | P34 控制 VP，P53 控制两路 1.8 V。P26 控制 DAC 复位。 |
| OPA1622 供电 | U13 TPS7A2033 与 U14 TPS72301 从 ±5 V 生成 ±3.3 V。 | P31 启动两路稳压，P12/P37 控制耳放输出级。 |
| LCD 供电与背光 | P6 经 U18 使能面板电源，P9 低电平点亮背光。 | 首帧发送后点亮。装配前按实装屏规格核对 LEDA 和 R101 限流。 |

软件冷启动按原始模拟电源、VP、两路 1.8 V 的顺序使能，板级等待分别为 20、10 和 10 ms。使能 U10/U12 后，DAC 继续保持复位低电平 2 ms，释放后等待 20 ms 再访问 I²C。BLE 的「供电已请求」来自固件控制状态，实际电压以测点为准。`BOARD_KEEP_DAC_RAILS_ON=1` 用于首板联调，关闭音频链路后仍保留 DAC 电源请求。各电源轨的建立和关断波形需要上板测量。[原理图第 3 页](../SCH_Schematic1_2026-12-04.pdf#page=3) · [板级配置](../firmware/ap/board_config.h) · [CS43198 上电与控制口](https://statics.cirrus.com/pubs/proDatasheet/CS43198_DS1156F2.pdf) · [OPA1622 电源瞬态](https://www.ti.com/lit/ds/symlink/opa1622.pdf#page=18)

### I²C 地址和测点

PCB2 将 U2 的 ADR 直接接地，地址为 7 位 `0x30`。线上写地址为 `0x60`，读地址为 `0x61`。寄存器读写使用 24 位 MAP。读取 ID 时，先发送三字节 MAP 和控制字节 `0x01`，发 STOP 后发起独立的读事务，连续读出三个字节。CS43198 的预期内容是 `43 19 80`。

| 信号 | BK7258 侧 | DAC 侧 |
| --- | --- | --- |
| SCL | P38 / R49-1 / U12-1 | U12-4 / R46-2 / U2-1 |
| SDA | P39 / R48-1 / U12-8 | U12-5 / R47-2 / U2-39 |
| U12 OE | P13 / R51-1 | R51-2 / U12-6，高电平使能 |
| DAC 复位 | P26 | R121-2 / U2-28，低电平复位 |
| U12 参考电源 | U12-7，约 3.3 V | U12-3，约 1.8 V |

U12 的通道名与板级网名交叉，SCL 实际经过 U12 的 `SDA_B`→`SDA_A`。调试默认使用 GPIO 开漏方式，SCL/SDA 的高电平由上拉提供。若第一次发送 `0x60` 就 NACK，先在 DAC 侧同时核对 START、SCL 和第 9 拍 SDA，再查复位和供电。第 9 拍 DAC 侧 SDA 已拉低但 BK 侧缺少低脉冲时，可沿 U12 的 SDA 通道排查回传。R119 按样机状态留空，固件通过 I²C 轮询 DAC 状态。[PCB2 网表](../Netlist_Schematic1_2026-12-04.net) · [TCA9406 管脚](https://www.ti.com/lit/ds/symlink/tca9406.pdf#page=5)

## 固件实现

### 模块分工

| 入口 | 职责 |
| --- | --- |
| [app_main.c](../firmware/ap/app_main.c) | 初始化板端任务、按键与旋钮、配对入口、UART 命令。 |
| [a2dp_sink_demo.c](../firmware/ap/a2dp_sink_demo.c) | A2DP 事件、SBC 帧队列、解码、AVRCP 和音频链路生命周期。 |
| [headphone_audio.c](../firmware/ap/headphone_audio.c) | GPIO 电源和使能、I²S2 DMA、PCM 数据格式、淡入淡出、音量和本地测试音。 |
| [cs43198.c](../firmware/ap/cs43198.c) | DAC ID、I²C 寄存器访问、PLL、ASP、音量与输出启停。 |
| [status_screen.c](../firmware/ap/status_screen.c) | ST7789 单页、画面局部更新、采样电池电压和读取充电状态。 |
| [board_monitor.c](../firmware/ap/board_monitor.c) | BLE 广播、GATT 和版本化的只读板端快照。 |
| [cp/CMakeLists.txt](../firmware/cp/CMakeLists.txt) | 引用 Beken 耳机示例的 CP 入口。 |

### 音频时钟、缓冲和启停

| 项目 | 44.1 kHz | 48 kHz |
| --- | --- | --- |
| DAC 参考 MCLK | X2 固定 24.576 MHz | X2 固定 24.576 MHz |
| DAC 内部时钟 | PLL 生成 22.5792 MHz | 直用外部 24.576 MHz |
| 预期 LRCK | 44.1 kHz | 48 kHz |
| 预期 BCLK | 2.8224 MHz | 3.072 MHz |

ASP 使用双声道 I²S，每个声道 32 位槽，每帧 64 个 BCLK。SBC 解码输出为有符号 16 位 PCM，填入各自 32 位槽的高 16 位。P40/P41/P43 手动映射到 I²S2，P28 留给电池 ADC。SBC 帧队列负责接收和解码交接，PCM 写入 SDK 的 16 KiB DMA 环形缓冲。该容量对应约 42.7 ms（48 kHz）或 46.4 ms（44.1 kHz）的 PCM，实际排队深度随播放进度变化。

| 操作 | 处理 |
| --- | --- |
| 打开输出 | 读取 DAC ID，配置时钟与 ASP，DMA 先送零。CS43198 执行手册规定的启用序列，等耳放双电源稳定后使能 OPA1622，从零淡入首段 PCM。 |
| 普通暂停 | 丢弃待解码的旧 SBC 帧，把已经写入 DMA 的 PCM 尾部平滑过渡到零。保持 I²S 时钟和模拟供电，空闲时续送零。 |
| 兼容的恢复播放 | 采样率相同且现有 SBC 缓冲仍可使用时，复用当前链路，第一段 PCM 从零淡入。 |
| 短时来包中断或音量归零 | PCM 尾部应用同样的淡出，之后补零。播放器恢复数据或音量后再淡入。 |
| 断开连接或重新配置音频 | 排空 PCM 淡出与零尾部，关闭 OPA1622 使能，等待 DAC 的 `PDN_DONE`，再关闭 ASP、I²S 和耳放电源。DAC 电源是否一起关闭由板级配置决定。 |

当前淡入淡出为 5 ms。CS43198 的 PCM 自动静音关闭，音量变化保留 DAC 软斜坡。输出级采用固定高压档，避免自适应电源档在静音和出声之间切换。长时间暂停期间保留音频链路会增加待机功耗。机械开关 SW7 属于硬断电，耳机口瞬态要独立测量。[PCM 与耳放启停](../firmware/ap/headphone_audio.c) · [DAC 寄存器配置](../firmware/ap/cs43198.c) · [CS43198 软斜坡及自动静音](https://statics.cirrus.com/pubs/proDatasheet/CS43198_DS1156F2.pdf#page=112)

### 操作、显示和 BLE

- **旋钮和按键**。SW4 的 A/B 为 P44/P55，按压为 P45。经典蓝牙音频已连接时，转动发送 AVRCP 音量控制，按压发送播放或暂停。SW1 接 P46，用于进入配对。SW2/P54、SW3/P51、SW5/P47 当前提供按键状态监测。控制任务约每 2 ms 采样，用防抖结果累计按下次数。
- **音量恢复**。配对对象的音量由蓝牙存储模块管理。启动读取最近配对记录，恢复值受 `BOARD_START_MIN_ATTENUATION` 对应的上限约束。旋钮调整后以 750 ms 为保存等待。DAC 衰减码每步 0.5 dB，监测端 0–127 是 AVRCP 音量，实际声压取决于音源、负载和耳机灵敏度。
- **屏幕**。ST7789 采用 SPI1 单向写入，当前 10 MHz。横屏绘制 320 × 172，窗口起点 `(0, 34)`，反色和偏移按实装面板核对。画面显示蓝牙音源、连接、音量和电量，状态改变时局部刷新。
- **电池和充电**。P20 使能采样分压，P28/ADC4 读取。当前每 5 秒采样，板级比例从 `VBAT ≈ 4.673 × VADC` 起算。界面用 3.3–4.2 V 做电量估算，测量值需要结合实物校准。USB 有效输入状态来自 BQ24074 的 `PGOOD#`，充电状态还结合 `CHG#`。
- **BLE 监测**。设备广播名 `EarAmp`。电脑端每轮读取两份小端、20 字节的 v1 快照，状态格式 `<I4H8B`，旋钮与按键格式 `<i6H4B`。音频状态表示应用阶段，LCD 首帧字段表示已发送 SPI 数据，按键计数由板端累加。Windows 的声音输出单独走经典蓝牙。[协议、UUID 和字段](spec/board-monitor.md)

### 常用板级配置

| 配置 | 当前值和用途 |
| --- | --- |
| `BOARD_DAC_GPIO_I2C` | `1`，P38/P39 GPIO 开漏访问，提供波形命令。 |
| `BOARD_KEEP_DAC_RAILS_ON` | `1`，联调保留 DAC 电源。需要测正常关断和低待机功耗时可重编为 `0`。 |
| `BOARD_DEFAULT_ATTENUATION` / `BOARD_START_MIN_ATTENUATION` / `BOARD_MIN_ATTENUATION` | `80`、`60`、`24`，对应默认 −40 dB、恢复音量上限约 −30 dB、运行衰减下限 −12 dB。 |
| `BOARD_PCM_FADE_MS` | `5`，暂停、恢复、音量归零和缓冲不足时使用的 PCM 斜坡时长。 |
| `BOARD_LCD_SPI_HZ` / `BOARD_LCD_X_OFFSET` / `BOARD_LCD_Y_OFFSET` | `10000000` / `0` / `34`，对应当前横屏面板配置。 |
| `BOARD_BATTERY_SCALE_X1000` | `4673`，电压换算起点。电量标记阈值和 ADC 有效范围也集中配置。 |

[完整配置及电源等待值](../firmware/ap/board_config.h)

## 构建

需要 Linux 或 WSL、Beken Armino SMP、Arm GNU Toolchain `10.3-2021.10`，以及 SDK 所需的 CMake、Ninja 和 Python 依赖。先按立创的环境指南准备 `BK7258` 目标。将 SDK 放在本工程旁边的 `bk_avdk_smp` 目录，或在 `make` 时提供实际绝对路径。[立创工具链与 SDK 环境](https://wiki.lckfb.com/zh-hans/bk7258md/basic/programming-environment-setup.html)

在 EarAmp 工程根目录执行以下命令。已有 SDK 时，可直接核对 SDK 提交并使用实际路径构建。工具链路径指向含 `arm-none-eabi-gcc` 的 `bin` 目录。

~~~sh
git clone --branch release/v3.1.1.9 \
    https://github.com/bekencorp/bk_avdk_smp.git ../bk_avdk_smp
git -C ../bk_avdk_smp checkout c3b560f3b972db7bf3883edaffa3b49060a865cd

sdk_dir="$(cd ../bk_avdk_smp && pwd)"
make -C firmware bk7258 SDK_DIR="$sdk_dir" \
    COMPILER_TOOLCHAIN_PATH=/path/to/gcc-arm-none-eabi-10.3-2021.10/bin
~~~

整包产物为 `firmware/build/bk7258/firmware/package/all-app.bin`，包含启动加载器和 AP、CP 镜像。Flash 分区与 RAM 布局以所用模组为准，当前分别采用 8 MiB Flash 和 16 MiB PSRAM 对应布局。`firmware/build/` 由本地构建生成，公开发布的二进制可随发布版本提供。[分区与 RAM 配置](../firmware/partitions/bk7258) · [Beken SDK 构建基线](https://github.com/bekencorp/bk_avdk_smp/commit/c3b560f3b972db7bf3883edaffa3b49060a865cd)

## 烧录和首板启动

### UART 烧录

| H1 | 板上信号 | USB 转 UART |
| --- | --- | --- |
| 1 | 3.3 V | 样机独立供电时留空 |
| 2 | UART0 TX / P11 | RX |
| 3 | UART0 RX / P10 | TX |
| 4 | GND | GND |

使用 3.3 V UART 电平。关闭占用串口的应用后，选择 USB 转串口实际枚举的端口。样机使用 BKFIL `2.1.12.2` 的 `bk_loader.exe`。以下命令从项目根目录执行，示例端口为 COM8，镜像写入偏移 `0x0`。路径按工具的实际解压位置修改。加载器等待握手时，可短按 SW6 或重新给板供电。[立创固件烧录指南](https://wiki.lckfb.com/zh-hans/bk7258md/basic/burn.html)

~~~powershell
$loader = 'C:\Tools\BKFIL\bk_loader.exe'
$image = (Resolve-Path '.\firmware\build\bk7258\firmware\package\all-app.bin').Path
& $loader download -p 8 -b 115200 -s 0x0 -i $image
~~~

烧录完成后复位，以 `115200 8N1` 打开串口。应用启动日志包含 `earamp PCB2 ready`，BLE 广播启动后会打印 `EarAmp BLE monitor advertising`。下载速率和运行日志速率是独立参数，工程的命令示例都选用 115200。

### 板端命令

| UART 命令 | 用途 |
| --- | --- |
| `ap_cmd earamp_dac_id` | 读取默认地址的 DAC ID。 |
| `ap_cmd earamp_dac_id scan` | 重新复位 DAC，扫描 `0x30`–`0x33`。地址接地的单 DAC 样机应只在 `0x30` 应答。 |
| `ap_cmd earamp_i2c_wave off` | 关闭 U12，重复发送写地址脉冲，先核对 BK 侧。结束后恢复原 OE 状态。 |
| `ap_cmd earamp_i2c_wave on` | 使能 U12，观察 R49-1/R46-2 和 R48-1/R47-2 两侧的波形。 |
| `ap_cmd earamp_dac_sda` | 分别驱动 SCL、SDA，输出 OE、复位和电平回读，便于检查拉低能力。 |
| `ap_cmd earamp_tone` | 48 kHz 本地测试音，1 kHz，左、右各约 0.5 秒。 |

DAC 与波形命令会占用音频链路，先断开经典蓝牙音频或在首次播放前执行。同采样率暂停会保留播放链路，暂停后仍可能返回音频被占用。I²C 专用波形命令在 GPIO I²C 配置下提供。

### 连接与播放

1. 按 SW1 进入配对，在手机或 Windows 中选中 `soundbar_…`，将它设为媒体输出。
2. 先试本地测试音，再用设备在低音量下播放连续音乐。检查左右声道、旋钮、暂停恢复和断开回连。
3. 在支持 BLE 的 Windows 电脑安装带 Tk 的 Python 后，从项目根目录运行 `.\tools\start_earamp_monitor.cmd`。首次启动创建独立虚拟环境并安装项目指定的 Bleak 依赖。监测窗口与 Windows 音频输出可以并行使用。

~~~powershell
.\tools\start_earamp_monitor.cmd --csv earamp-session.csv
~~~

附近有多台板时用 `--address` 指定 BLE 地址。诊断记录可附 DAC ID、采样率、音频输出阶段以及补零和写满计数。[详细使用步骤与字段说明](spec/board-monitor.md)

## 验证状态与复测

### 联调日志判读

| 现象 | 先检查 |
| --- | --- |
| `GPIO I2C byte 0x60: NACK` | 在 DAC 侧确认 SCL 和 SDA 是否形成完整地址帧。DAC 侧 SCL 恒高时，比较 U12 的 1、4 脚。若第 9 拍 SDA 仍高，则复查实际地址、复位、电源和 U2 焊点。 |
| `DAC scan 0x30: ID bytes 43 19 80` 后出现其他地址 NACK | 扫描已识别 CS43198，PCB2 的 ADR 接地，其他探测地址预期无应答。 |
| `CS43198 detected` 后出现 `audio start failed at stage` | 根据音频状态和第一条错误判断失败发生在 DAC 配置、I²S 启动还是 DAC 输出启用阶段。 |
| `i2s:E … bit_ratio_b: 0` | Beken SDK 使用错误级别输出分频参数。结合有无 `cannot support sample rate` 及测试音退出日志判断配置是否通过。 |
| `stopped, underrun 0, full 0` | 应用关闭了音频链路，本次输出期间的两个缓冲计数为零。用耳机口波形或负载测试确认实际出声。 |

### 已记录的样机结果

| 检查项 | 结果 |
| --- | --- |
| UART 烧录与运行 | 样机通过 H1 烧录，串口 CLI 和日志可用。 |
| DAC 控制通路 | CS43198 在 `0x30` 返回 `43 19 80`，其余候选地址 NACK。早期测到过 U12 的 BK 侧有 SCL、DAC 侧无 SCL，后续恢复了通信。 |
| 48 kHz 本地测试音 | 样机日志记录 DAC 配置、I²S 初始化和测试结束，停止时缓冲不足／写满计数为 `0/0`。两个耳机口的负载、声道和幅值还需测量。 |
| 蓝牙与监测 | Windows 联调时观察到经典蓝牙音频连接、BLE 监测更新、旋钮步数和按键计数。早期固件在播放测试中曾出现可闻爆音。 |
| 最新 PCM 淡入淡出 | AP/CP 整包构建通过。主机侧模拟覆盖了 44.1／48 kHz 淡入淡出、音量归零、补零、暂停、采样率切换和关断流程。新版固件的耳机口爆音结果待复测。 |

### 整机复测项目

| 项目 | 测量与记录 |
| --- | --- |
| 时钟和输出 | 用示波器记录 U2 侧 MCLK、BCLK、LRCK、SDIN1，按 44.1 和 48 kHz 分别记录频率、左右声道、直流偏置和波形。 |
| 负载 | 3.5 mm 与 4.4 mm 分别测试。先测空载，再用 32 Ω 假负载作为一组测试条件。4.4 mm 按差分方式测量。 |
| 爆音 | 连续播放后分别短暂停、长暂停再恢复，另测音量从零恢复、断开和重连、采样率切换及 SW7 硬关机。对照 `audio paused`、`audio resumed`、`stopped` 的时间戳，用 P12/P37 或 P31 触发记录耳机口瞬态。 |
| 长播和兼容性 | 验证手机与 Windows 的配对、回连、媒体路由和不同采样率。连续播放至少 30 分钟，记录缓冲计数、掉线及异常重启。 |
| 电池、显示、充电 | 对照实测电池电压校准 ADC，测试电池供电、USB 插拔、边充边播、待机电流和面板 LEDA 电流。 |
| 音频指标 | 记录负载、电平、频率和测试仪器后再发布输出功率、底噪、THD+N 或续航数值。 |

问题报告宜包含 PCB 版本、DAC 型号、固件提交、音源系统、采样率和供电条件。串口片段优先保留开始、第一条错误及停播统计。爆音报告同时记录发生在暂停、恢复、持续播放还是断电。

## 功能边界

- 当前音频入口是经典蓝牙 SBC 与 UART 触发的本地测试音。USB DAC、TF 播放、Wi-Fi 串流和扩展蓝牙编解码属于后续功能。
- BLE 应用提供只读监测，音乐路由由主机系统管理。当前电量来自估算，低电量主动关停属于产品规格阶段的功能。
- PCB2 资料目前由原理图 PDF、PCB PDF 和网表组成。生产复刻需要配合对应版本的可编辑 EDA 工程、制造文件和物料清单。

## 上游和参考

- Beken Armino SMP 的蓝牙耳机例程提供 AP／CP 框架、配对、回连与 SBC 路径。本工程保留上游的 Apache 2.0 文本。[固定 SDK 提交](https://github.com/bekencorp/bk_avdk_smp/tree/c3b560f3b972db7bf3883edaffa3b49060a865cd) · [上游许可副本](../firmware/LICENSE-BEKEN)
- DAC 启停和控制口按 Cirrus Logic 手册实现，联调阶段对照了 MWT6433 的 USB 音频工程。该参考板使用 CH32V307、CPLD 与双 CS43131。[CS43198 手册](https://statics.cirrus.com/pubs/proDatasheet/CS43198_DS1156F2.pdf) · [参考工程 v1.1.0](https://github.com/MWT6433/USBAudioToI2S/releases/tag/v1.1.0)
- ST7789 寻址和旋转配置参考 Adafruit 驱动。Windows 端使用 Bleak 访问 GATT。[Adafruit ST7789 实现](https://github.com/adafruit/Adafruit-ST7735-Library/blob/master/Adafruit_ST7789.cpp) · [Bleak Windows 后端](https://bleak.readthedocs.io/en/stable/backends/windows.html)
- 自研硬件、固件新增部分和电脑端工具的发布许可证待项目维护者指定。
