# EarAmp · BK7258 无线耳放

立创开源网址：https://oshwhub.com/abeo2069/project_eqszkdfk?jspm=hub.zy.zp.gc1___hub.hm.zp&jlc_vid=QVFbU1MCEwUMAlcDElNbVwZfT1ZXU1QFQQILAgcFTgcxVlNfQVlWVFFeRVlWUTtWKAkaExQVTU5BCwcDEwBABApZHQxTCwcDEwBADwk%3D

EarAmp 是基于立创 BK7258 模组的双声道蓝牙耳放原型。手机或电脑通过经典蓝牙发送音频，BK7258 解码 SBC，经 I²S2 送入 Cirrus Logic CS43198，再由两颗 OPA1622 驱动 3.5 mm 单端和 4.4 mm 平衡耳机输出。板上的横屏显示音量、蓝牙和电源状态，电脑可通过独立的 BLE 服务读取调试信息。

当前硬件基线是 **2026-12-04 PCB2**。样机已完成 UART 烧录、CS43198 识别和 48 kHz 本地测试音流程。两种耳机口的负载测试、44.1 kHz 实测波形、长时间蓝牙播放及最新固件的爆音复测见[验证状态](docs/engineering.md#验证状态与复测)。

## 功能

| 项目 | 当前实现 |
| --- | --- |
| 无线音频 | 经典蓝牙 A2DP Sink，SBC，44.1／48 kHz 双声道 |
| 耳机输出 | CS43198 DAC，两颗 OPA1622，3.5 mm 单端、4.4 mm 平衡 |
| 操作 | SW1 进入配对，旋钮发出 AVRCP 音量及播放／暂停命令 |
| 显示 | 1.47 英寸 ST7789 IPS TFT，原生 172 × 320，横屏显示 320 × 172 |
| 电脑端调试 | 只读 BLE GATT，查看 DAC、音频流、缓冲、编码器、按键、电池和充电，支持 CSV |
| 板端调试 | UART0 烧录和日志，支持读 DAC ID、I²C 波形测试和左右声道测试音 |

USB-C 提供供电和充电。USB DAC、TF 播放和 Wi-Fi 音频的支持情况见[功能边界](docs/engineering.md#功能边界)。

## 工程资料

| 资料 | 内容 |
| --- | --- |
| [详细工程说明](docs/engineering.md) | 系统架构、硬件选型、软件流程、板级配置、构建烧录和验收 |
| [PCB2 原理图](SCH_Schematic1_2026-12-04.pdf) · [PCB 图纸](PCB_PCB2_2026-12-04.pdf) · [网表](Netlist_Schematic1_2026-12-04.net) | 电路、器件位置和连接关系 |
| [板级接口](docs/spec/board-interfaces.md) | GPIO、电源时序、测点和连接器 |
| [固件规格](docs/spec/firmware-v1.md) · [固件构建](firmware/README.md) | 软件范围和工具链 |
| [电脑端监测](docs/spec/board-monitor.md) | BLE 字段、Windows 播放、监测工具和 CSV |

## 快速上手

1. 在 Linux 或 WSL 中使用 Beken Armino SMP `release/v3.1.1.9` 和 Arm GNU Toolchain `10.3-2021.10` 构建，生成 `firmware/build/bk7258/firmware/package/all-app.bin`。[构建命令](docs/engineering.md#构建)
2. 板独立供电，通过 H1 接 3.3 V USB 转串口。板端 TX（H1-2）接转接器 RX，板端 RX（H1-3）接转接器 TX，H1-4 接地。按需配合 SW6 复位。[烧录步骤](docs/engineering.md#烧录和首板启动)
3. 用 `115200 8N1` 打开串口，执行 `ap_cmd earamp_dac_id`。PCB2 的 CS43198 应在地址 `0x30` 返回 `43 19 80`。
4. 在经典蓝牙音频断开时执行 `ap_cmd earamp_tone`，先左后右输出约半秒的 1 kHz 测试音。首测可用假负载，4.4 mm 的 `L−` 和 `R−` 都是主动输出。
5. 按 SW1，配对 `soundbar_…` 并选择它作为媒体输出。在 Windows 下可同时启动 [EarAmp 监测工具](tools/start_earamp_monitor.cmd)，连接名为 `EarAmp` 的 BLE 服务。

## 上游与许可

固件基于 Beken Armino SMP 的蓝牙耳机示例。本目录保留了上游许可文本 [LICENSE-BEKEN](firmware/LICENSE-BEKEN)。自研硬件、固件新增部分和电脑端工具的发布许可证待项目维护者指定。[上游 SDK](https://github.com/bekencorp/bk_avdk_smp/tree/c3b560f3b972db7bf3883edaffa3b49060a865cd)
