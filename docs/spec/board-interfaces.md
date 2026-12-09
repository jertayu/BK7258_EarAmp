# BK7258 耳放板级接口和上电时序

引脚基于 2026-12-04 版 [原理图](../../SCH_Schematic1_2026-12-04.pdf) 和 [网表](../../Netlist_Schematic1_2026-12-04.net)。`Pxx` 为 BK7258 的 GPIO 名称。应用行为和验收见 [固件 v1 规格](firmware-v1.md)。

## 音频、供电和调试

| 功能 | GPIO 或接口 | 方向与初始状态 |
| --- | --- | --- |
| UART0 | P10 RX、P11 TX | H1 按 1–4 脚依次是 3.3 V、TX、RX、GND。使用 3.3 V 串口，首板日志从 115200 8N1 开始。板独立供电时接 TX、RX 和 GND。 |
| 模组复位 | SW6、`NRST` | 按下拉低。烧录时配合加载器手动复位。 |
| DAC I²C | P38 SCL、P39 SDA | 首板默认以 GPIO 开漏方式驱动，经 U12 TCA9406 转到 DAC。源码保留 100 kHz 硬件 I²C1 配置用于对照。 |
| DAC 音频时钟 | P40 BCLK、P41 LRCK | BK7258 为 I²S 从机。U2 经 U10 TXU0204 提供两路时钟。 |
| DAC 音频数据 | P43 DOUT | BK7258 经 U10 向 U2 `SDIN1` 发送双声道 PCM。 |
| DAC 接口使能 | P13 | 高电平同时使能 U10 和 U12。初始低。 |
| DAC 复位、IRQ | P26 `RESET#`、P27 `INT#` | P26 直连 DAC 复位，初始低。联调时 R119 不装，P27 保持高阻且无内部上下拉，固件通过 I²C 轮询状态。 |
| ±5 V 原始模拟电源 | P36 | 高使能 U6 TPS65133。初始低。 |
| DAC `3.6V_VP` | P34 | 高使能 U15，输入来自 `+5V_RAW`。初始低。 |
| DAC `1.8V_A`、`1.8V_D` | P53 | 高同时使能 U19/U20。U19 从 `3.6V_VP` 供电，U20 从 `3.3V_D` 供电。初始低。 |
| 耳放 `+3.3V_A`、`-3.3V_A` | P31 | 高同时使能 U13/U14。初始低。 |
| OPA1622 使能 | P12 左、P37 右 | 分别高使能 U3 和 U4。初始低，在音频通路准备完成前保持关闭。 |

H1 串口与模组烧录依据 [立创硬件指南](https://wiki.lckfb.com/zh-hans/bk7258md/bk7258-mod/hardware.html)。I²S2 复用和从机 API 见 [博通 I²S 指南](https://docs.riselink.ai/arminodoc/bk_avdk_smp/ap_doc/bk7258/en/v3.1.1/developer-guide/peripheral/bk_i2s.html)。

本板使用 `bk_i2s_init_without_gpio(I2S_GPIO_GROUP_1, …)`，手动映射 P40/P41/P43 至 `GPIO_DEV_I2S2_*`。P28 留给电池 ADC。[SDK GPIO 初始化源码](https://github.com/bekencorp/bk_avdk_smp/blob/c3b560f3b972db7bf3883edaffa3b49060a865cd/ap/middleware/driver/i2s/i2s_driver.c#L94) · [SDK 无自动复用初始化](https://github.com/bekencorp/bk_avdk_smp/blob/c3b560f3b972db7bf3883edaffa3b49060a865cd/ap/middleware/driver/i2s/i2s_driver.c#L354)

CS43131 40-QFN 装到 U2 时，12/15 脚是接地的 HPINA/B，固件将 HPIN 开关保持关闭。13/17 脚是 HPREFA/B，板上接地作为输出参考。C42/C43 为 15 µF，C41/C49/C50/C51/C71/C72 为 2.2 µF，按手册的内部充电泵接法保留。ADR 接地使用 I²C 地址 `0x30`。[CS43131 手册，表 1-1 和图 2-1](https://statics.cirrus.com/pubs/proDatasheet/CS43131_DS1155F2.pdf#page=10)

## 交互和电池

| 功能 | GPIO 或接口 | 方向与限制 |
| --- | --- | --- |
| 旋钮 SW4 | P44 A、P55 B、P45 按压 | A/B 正交输入调音量，按压低有效，触发播放／暂停。实物核对顺时针加音量。 |
| 四个按键 | SW1 P46、SW2 P54、SW3 P51、SW5 P47 | 板上拉至 `3.3V_D`，按下拉低。SW1 用于进入蓝牙配对。 |
| 耳机插入检测 | CN4 的 `HP35_CONTACT` | 触点没有接到 GPIO，CN2 也没有独立检测信号。 |
| LCD 数据 | P2 SCK、P4 MOSI、P3 CS、P5 D/C、P7 RESET | 采用 SPI1 单向写入 ST7789。SPI1 初始化后将 P3 和 P5 作为 GPIO 输出，写像素期间保持片选有效。 |
| LCD 供电和背光 | P6 电源、P9 背光 | P6 高使能 U18。P9 控制高边 PMOS，低电平点亮，初始保持关闭。R101 是 0 Ω，启用前核对屏幕 LEDA 规格及限流。 |
| 电池采样 | P20 采样使能、P28 ADC4 | P20 高导通 Q6，等待分压滤波稳定后采样。新版 PCB 的 R102/R103 为 33 kΩ／10 kΩ，计入 R106/R111 后，按 `VBAT ≈ 4.673 × VADC` 起算。用万用表校准，采样结束拉低 P20。 |
| 充电状态 | P22 `PGOOD#`、P23 `CHG#` | BQ24074 开漏低有效。`PGOOD#` 用于识别有效输入。`CHG#` 释放表示当前未报告充电，需结合 `PGOOD#` 解释。 |
| 充电控制 | P1 充电电流档、P21 `CE#` 控制、P48 `EN1` 控制、P49 `EN2` | 首板固件保留硬件默认配置。更改电流档前校验电芯和 USB 电源条件。 |

电池图标根据估算电压分档，实装后用万用表校准。使用带保护的 1S 电池包。低电量主动静音和关停属于后续固件功能，门限需要结合带载电压和 TPS65133 输入范围确定。[BQ24074 手册](https://www.ti.com/lit/ds/symlink/bq24074.pdf) · [TPS65133 手册](https://www.ti.com/lit/ds/symlink/tps65133.pdf)

### ST7789 面板

使用 1.47 英寸、原生 172 × 320 的 IPS TFT，横屏绘制 320 × 172 状态页。固件用 SDK SPI1 传输，面板初始化参考 Adafruit ST7789，横屏地址起点为 **(0, 34)**。上电先画首帧再启用背光，状态变化时仅更新对应区域。横屏方向、窗口偏移和反色以实装屏为准。[Adafruit ST7789 初始化和旋转](https://github.com/adafruit/Adafruit-ST7735-Library/blob/master/Adafruit_ST7789.cpp)

## 音频启动和停止

### 受控启动

1. 保持 P12/P37 低、P26 拉低复位、P13 禁用 U10/U12。P40/P41 按 I²S 从机时钟输入使用。
2. 使能 P36，待 ±5 V 原始模拟电源建立。使能 P34，等 `VP` 稳定后使能 P53。板上各电源的等待时间以实际波形确定。
3. 待 `VP` 和 1.8 V 电源稳定后，确认 `RESET#` 低电平持续至少 **1 ms**。使能 P13，释放复位后等待至少 **1.5 ms** 再发起 I²C 访问。U2 的 ADR 直接接地，对应 **7 位地址 `0x30`**。寄存器事务使用 24 位地址指针和手册定义的控制字节。
4. 读取 DAC ID。CS43131 的 20 位 ID 是 `0x43131`，CS43198 是 `0x43198`。选择外部 MCLK 或 PLL 后配置 ASP 主机。CS43131 的 HPIN 开关保持关闭。DMA 先送零，在耳放关闭状态下启用 DAC 输出。
5. 使能 P31。正负耳放电源和数据链路稳定后，使能 P12/P37，从零淡入 PCM。任一步骤失败时记录失败点并关闭已启动的输出。

### 受控停止

1. 普通 A2DP 暂停时，PCM 淡出并补零，保持 DAC、I²S 和耳放上电。断连或音频配置变化要求重开链路时，等待淡出尾部通过 DMA，再关闭 P12/P37。
2. 等待 DAC 的 `PDN_DONE`，关闭 ASP、I²S 和 DMA，拉低 P31 关闭耳放供电。若 `BOARD_KEEP_DAC_RAILS_ON=0`，再拉低 P26、P13 和 P53，按配置等待后关闭 P34，最后关闭 P36。
3. SW7 切断 `VSYS` 时，按硬断电路径验收。分别抓取正负耳放供电和输出瞬态。

DAC 的复位脉宽、I²C 上电等待、时序和寄存器配置见 [CS43131 手册](https://jp.cirrus.com/docs/ds/cs43131-datasheet.pdf) 和 [CS43198 手册](https://statics.cirrus.com/pubs/proDatasheet/CS43198_DS1156F2.pdf)。

## 首板测点

- **电源与控制**。`3.3V_D`、`±5V_RAW`、`3.6V_VP`、`1.8V_A`、`1.8V_D`、`±3.3V_A`、`DAC_RESET` 和 P12/P37。记录首板启动、软件停播、低电关断及 SW7 关机的波形。
- **数字音频**。先确认 X2/R91 上的 24.576 MHz MCLK，再检查 U2 端的 BCLK/LRCK/SDIN 及对应的 BK7258 侧信号。U2 XTO 悬空与手册的外部 MCLK 示例有差异，时钟异常时一并排查。
- **DAC I²C**。SCL 从 R49-1/U12-1 经 U12-4 到 R46-2/U2-1，SDA 从 R48-1/U12-8 经 U12-5 到 R47-2/U2-39。测 DAC 应答时，以 DAC 侧 SCL 的第 9 拍核对两侧 SDA。
- **模拟输出**。3.5 mm 和 4.4 mm 分开测，先空载再使用 32 Ω 电阻负载。4.4 mm 的 `L−`、`R−` 是主动输出，差分测量时用差分探头或两路对板地采样后相减，示波器地夹接板地。
