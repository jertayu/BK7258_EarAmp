# BK7258 耳放固件

适配 2026-12-04 版 PCB2 的首板联调固件。包含 SBC A2DP、44.1／48 kHz 双声道输出、旋钮、SW1、48 kHz 左右声道测试音和上电点亮的 ST7789 横屏状态页。CS43198 是样机装配基线，驱动也支持识别 CS43131。系统说明和验证记录见[详细工程说明](../docs/engineering.md)，产品目标见 [v1 规格](../docs/spec/firmware-v1.md)。

## 构建

使用 Linux 或 WSL、博通 Armino SMP `release/v3.1.1.9` 和 Arm GNU Toolchain `10.3-2021.10`。耳放工程通过 `SDK_DIR` 直接引用 SDK 的 CP 入口、蓝牙连接管理、配对存储和 SBC 帧缓冲。本地 `ap/a2dp_sink_demo.c` 基于同一版本的例程，改动集中在 PCM 输出和启停。

在本目录执行以下命令。若使用 SDK 安装脚本的默认工具链位置，可以省略 `COMPILER_TOOLCHAIN_PATH`。

```sh
make bk7258 SDK_DIR=/path/to/bk_avdk_smp \
    COMPILER_TOOLCHAIN_PATH=/path/to/gcc-arm-none-eabi-10.3-2021.10/bin
```

烧录整包位于 `build/bk7258/firmware/package/all-app.bin`。工程采用 8 MiB Flash、16 MiB PSRAM 的立创模组布局，分区配置位于 `partitions/bk7258/`。[博通 SDK](https://gitee.com/bekencorp/bk_avdk_smp/tree/release/v3.1.1.9) · [立创工具链和环境](https://wiki.lckfb.com/zh-hans/bk7258md/basic/programming-environment-setup.html) · [模组 PSRAM](https://wiki.lckfb.com/zh-hans/bk7258md/advanced-guide/ram-regions.html)

## 首板验证

1. 样机 R119 不装，从 H1 用 UART0 烧录。串口日志使用 115200 8N1。引脚与电源时序见 [板级接口](../docs/spec/board-interfaces.md)。
2. 连接假负载并断开经典蓝牙音频，输入 `ap_cmd earamp_tone`。应依次输出左、右声道 1 kHz。串口会报告识别到的 CS43131 或 CS43198、采样率和停播时的 DMA 缓冲统计。
3. 按 SW1 进入蓝牙配对，手机搜索 `soundbar_` 开头的设备。试播并检查旋钮的方向、音量和播放／暂停。供电等待与音量参数位于 `ap/board_config.h`，当前数值是首板试用配置。
4. 确认背光限流后接入 ST7789，重新上电。检查 320 × 172 横屏状态页、连接和音量更新。用万用表对照电池采样，插拔 USB 检查 `USB`／`CHG` 标记。面板方向、偏移、反色与电池换算系数在 `ap/board_config.h` 调整。
5. 调试版可在电脑端用 BLE 读取运行状态、旋钮与按键计数，同时通过 Windows 蓝牙声音输出播放音乐。启动操作和验收见 [电脑端监测](../docs/spec/board-monitor.md)。
6. 排查 DAC 时使用 `BOARD_KEEP_DAC_RAILS_ON=1`，上电即使能 `±5V_RAW`、`3.6V_VP`、`1.8V_A/D` 和 U12，识别失败后仍保持供电。UART `ap_cmd earamp_dac_id` 读取芯片 ID，执行前释放音频链路。将该配置改为 `0` 并重新编译，可验证完整关停时的 DAC 电源时序。

耳机负载、开关机瞬态、配对回连和连续播放都需在焊接完成的板上实测。
