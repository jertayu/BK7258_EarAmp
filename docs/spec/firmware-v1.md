# BK7258 无线耳放固件 v1 规格

本文定义第一版的功能目标、固件架构和验收条件。硬件基线为 2026-12-04 版 PCB2。现行实现和实测进展见[详细工程说明](../engineering.md)，硬件引脚见[板级接口和上电时序](board-interfaces.md)。

## 功能范围

| 功能 | v1 行为 |
| --- | --- |
| 蓝牙播放 | 经典蓝牙 A2DP Sink，SBC 双声道，覆盖 44.1 和 48 kHz。首次开机可配对，有配对记录时尝试回连最近使用的设备，回连失败后允许重新配对。一次接收一台手机的媒体流。 |
| 播放控制 | 配对连接后，旋钮转动发送 AVRCP 音量，按压发送播放／暂停。独立按键 SW1（P46）进入蓝牙配对。 |
| 音量 | DAC 执行双声道联动衰减，暂停和音量归零使用 PCM 淡出。旋钮停止转动后保存音量。开机恢复上次音量，超过启动上限时取上限，无保存值时用配置默认值。 |
| 状态屏 | 1.47 英寸 ST7789 IPS TFT，原生 172 × 320，界面横屏 320 × 172。单页显示音源、蓝牙状态、音量、估算电量和充电标记。 |
| 电源 | 按板级时序启停 DAC 和耳放。低电量主动关停为后续目标。SW7 直接切断 `VSYS`，机械关机的输出瞬态纳入硬件实测。 |
| 调试 | UART 提供连接及流状态日志、DAC ID、音频缓冲统计和本地双声道测试音。BLE 提供电池电压估算及板端状态快照。 |

后续版本候选功能包括 USB DAC、TF 播放、Wi-Fi 串流、扩展蓝牙编解码和升级界面。

## 源码基线和固件架构

使用博通 Armino SMP `release/v3.1.1.9` 的 `projects/bluetooth/headset` 作为代码基线。已检查标签对应的提交 `c3b560f3b972db7bf3883edaffa3b49060a865cd`。上游 `bt_manager` 管理配对和回连，`a2dp_sink_demo.c` 缓存压缩的 SBC 帧，`speaker_task()` 解码成 PCM 后调用 `audio_play_write_data()`。SDK 的 `audio_play_create()` 在该版本选择 `AUDIO_PLAY_ONBOARD_SPEAKER`；本板在 `speaker_task()` 的 PCM 输出位置接入 I²S2，从机发送复用 SDK 已有的 DMA 环形缓冲。完整构建仍使用 `make bk7258`，生成 AP/CP 的 `all-app.bin`。[博通 A2DP 源码](https://github.com/bekencorp/bk_avdk_smp/blob/c3b560f3b972db7bf3883edaffa3b49060a865cd/projects/bluetooth/headset/ap/a2dp_sink/a2dp_sink_demo.c#L1493) · [SDK 播放实现](https://github.com/bekencorp/bk_avdk_smp/blob/c3b560f3b972db7bf3883edaffa3b49060a865cd/ap/components/audio_play/src/audio_play.c#L32) · [SDK I²S 驱动](https://github.com/bekencorp/bk_avdk_smp/blob/c3b560f3b972db7bf3883edaffa3b49060a865cd/ap/middleware/driver/i2s/i2s_driver.c#L1511)

Espressif 的 A2DP Sink 示例也把协商格式交给 I²S 配置，由接收缓冲和播放任务承接音频。本板沿用这条直接路径，SBC 帧队列和 I²S DMA 缓冲各承担一次交接。DAC 提供 I²S 时钟，采样率切换时配置 DAC 主机和 BK7258 从机。[Espressif A2DP 事件处理](https://github.com/espressif/esp-idf/blob/v5.4.1/examples/bluetooth/bluedroid/classic_bt/a2dp_sink/main/bt_app_av.c#L322) · [Espressif 缓冲和 I²S 写入](https://github.com/espressif/esp-idf/blob/v5.4.1/examples/bluetooth/bluedroid/classic_bt/a2dp_sink/main/bt_app_core.c#L119)

```mermaid
flowchart TB
    Phone["手机"] -->|"A2DP 媒体流"| CP["CP · 蓝牙控制器"]
    Input["旋钮 / SW1 / 电池和充电状态"] --> App

    subgraph AP["AP · 应用固件"]
        BT["上游 bt_manager / A2DP Sink / AVRCP"]
        Decode["上游 SBC 帧缓冲 / 播放线程解码"]
        Audio["本板 PCM 输出 · SDK I²S2 从机 / DMA"]
        App["板级应用 · 按键 / 音量 / 电源"]
        UI["ST7789 横屏状态页"]

        BT --> Decode --> Audio
        BT <-->|"连接和媒体状态 / 遥控"| App
        App --> UI
        App --> Audio
    end

    CP -->|"AP–CP IPC"| BT
    Audio -->|"P43 · PCM"| DAC["CS43131 / CS43198"]
    DAC -.->|"P40 / P41 · BCLK / LRCK"| Audio
    App -->|"I²C / 复位 / 供电"| DAC
    App -->|"功放使能"| Amp["OPA1622"]
    DAC --> Amp --> Out["3.5 mm / 4.4 mm"]
```

板级代码调用 SDK GPIO、I²S、ADC 和存储接口，联调默认使用 GPIO 开漏 I²C。按键和 LCD 读取上游连接／播放状态。应用写入 SDK 管理的 DMA 环形缓冲，DAC 配置、LCD 刷新和保存音量在任务上下文执行。显示只更新有变化的区域。

### 音频启停

1. 沿用上游流启动事件和 SBC 帧队列。按板级顺序配置采样率，I²S DMA 先送零，开启耳放后淡入 PCM。
2. 播放线程把解码后的 PCM 写入 SDK DMA 环形缓冲。本地测试音走同一输出入口。缓冲不足时淡出并补零，停播日志汇总缓冲不足／写满次数。
3. 暂停保持 DAC、I²S 和耳放运行，清除旧的待解码 SBC，并将已排队 PCM 淡出到零。配置兼容时恢复后淡入。断连或配置变化时执行受控关停，启动失败记录失败点并释放已启动的输出。

48 kHz 本地测试使用板载 24.576 MHz MCLK。44.1 kHz 使用 DAC 的 PLL 生成 22.5792 MHz 内部时钟。长期缓冲漂移用首板实测判断是否需要处理。[CS43131 手册，表 4-5](https://jp.cirrus.com/docs/ds/cs43131-datasheet.pdf)

### 板级配置

| 配置项 | 用途 |
| --- | --- |
| 默认音量、启动音量上限 | 加载一次已保存音量或默认值，在启动时按一个上限取值。数值用假负载测定。 |
| 电池估算和低电门限 | 当前配置用于估算电量。主动关停的带载门限和恢复门限待实测后确定。 |
| 模拟各电源等待时间 | 首板测量后填写，与 DAC 数据手册给定的最低等待时间共同用于板级时序。 |
| 屏幕横屏方向、地址偏移 | 驱动按固定 320 × 172 布局绘制。旋转方向、偏移和反色以实装屏点亮结果为准。 |

配置值集中在一处，运行时保存的产品设置为音量。蓝牙配对记录由 SDK 管理。

## 里程碑与验收

| 阶段 | 完成条件 |
| --- | --- |
| 1. 工具链和最小固件 | 记录 SDK、示例、编译器和构建命令。成功生成 AP/CP 整包。首板可经 H1 烧录，UART 能输出版本和启动日志。 |
| 2. 本地音频 | 读出 DAC 芯片 ID。逻辑分析仪确认 48 kHz 的 LRCK、BCLK、P43 数据方向和左右声道。3.5 mm、4.4 mm 分别接单组 32 Ω 假负载，记录直流偏置、启停和 SW7 硬关机瞬态。 |
| 3. 蓝牙音频 | Android 和 iPhone 各验证一次首次配对、暂停／恢复、断开／回连。测试记录以串口显示的协商结果确认 44.1 和 48 kHz 两档。稳定连接下连续播放至少 30 分钟，无可闻卡顿、异常重启或缓冲水位持续失控。 |
| 4. 整机交互 | 旋钮按压播放／暂停，SW1 进入配对，横屏状态页更新正确。验证重启音量恢复及上限、低电量静音、USB 插拔、边充边播和重复开关机。播放期间确认 P28 仍能采样、P22/P23 仍能读取充电状态。 |

## 待确认的板级参数

- 实装 LCD 的 FPC 方向、背光规格和横屏地址偏移。本地音频和蓝牙联调可先行。
- 实装模组的 Flash 和 PSRAM 容量用于确定分区。电池 ADC 校准和低电阈值用所选电芯与首板带载数据确定。
- 模拟供电建立时间、最低可用电压、启动音量上限及允许的开关机瞬态。记录首板的实测值后更新板级配置。
