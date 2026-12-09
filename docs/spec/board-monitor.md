# EarAmp 电脑端监测与播放

## 使用方法

1. 刷入当前源码构建的 `firmware/build/bk7258/firmware/package/all-app.bin`，重新上电。UART 115200 8N1 应报告 `EarAmp BLE monitor advertising`。[构建和烧录](../engineering.md#构建)
2. 双击 [start_earamp_monitor.cmd](../../tools/start_earamp_monitor.cmd)。启动脚本用本机 Python 和 Tk，首次启动会在 `firmware/build/monitor-venv` 安装 Bleak。窗口扫描并连接 `EarAmp` 只读监测服务，持续刷新数据。
3. 要播放电脑音乐，打开 Windows 蓝牙配对页面，按板上 SW1，选择 `soundbar_…`，再在 Windows 声音设置中选它作为输出设备。电脑用平时的播放器播放，监测窗口保持打开。
4. 要保留记录，可在 PowerShell 运行 `.\tools\start_earamp_monitor.cmd --csv earamp-session.csv`。同目录下的 CSV 会追加每次收到的板端快照。只有一台样机时窗口自动选择，附近有多台时用 `--address` 指定板端 BLE 地址。

## 监测字段

| 区域 | 字段 |
| --- | --- |
| 通信 | BLE 在线和最后更新，板端运行时间，应用启动状态，经典蓝牙连接状态，A2DP 流状态 |
| 音频 | 板端音量、最近请求采样率、最近读取的 DAC 型号、DAC／功放使能、静音、音频链路阶段、PCM 补零和写满次数 |
| 电源和屏幕 | 最近一次有效电池估算电压与电量、USB 有效输入、充电状态、LCD 首帧发送状态 |
| 旋钮和按键 | P44/P55 的 A/B 电平，净步数、总步数，旋钮按压和 SW1/SW2/SW3/SW5 的原始电平、防抖状态、按下次数 |

按键次数记录有效按下事件，因此短按在电脑两次刷新之间发生也能看见。A/B 电平是采样快照，用逻辑分析仪观察边沿时序。音量为板端 AVRCP 值，缓冲不足计数反映播放期间的补零转换，正常暂停期间连续发送零不会累加。LCD 状态表示 SPI 已发送首帧，屏幕是否实际点亮以目视为准。

## 板端接口

沿用博通 SDK 的 A2DP Sink 和 `dm_gatts` GATT 服务注册方式。经典蓝牙承载音频，电脑的监测窗口用 BLE 每轮读取两个 20 字节快照，读请求不触发 I²C 或 ADC 转换。电池由板端每 5 秒采样。 [SDK GATT 服务端示例](https://github.com/bekencorp/bk_avdk_smp/blob/c3b560f3b972db7bf3883edaffa3b49060a865cd/ap/components/bk_bluetooth/api/bk_at_gatt/dm_gatts.c) · [Bleak Windows 后端](https://bleak.readthedocs.io/en/stable/backends/windows.html)

| UUID | 内容 |
| --- | --- |
| `54010b60-d2b4-4b35-94f4-b05a3f822000` | 广播并注册的监测服务 |
| `54010b60-d2b4-4b35-94f4-b05a3f822001` | 状态。小端 `<I4H8B`，字段见 [固件状态定义](../../firmware/ap/board_monitor.c) |
| `54010b60-d2b4-4b35-94f4-b05a3f822002` | 旋钮与按键。小端 `<i6H4B`，字段见 [输入状态定义](../../firmware/ap/board_monitor.h) |

## 上板验收

- 启动监测窗口后，检查运行时间持续增加。转动旋钮和逐个按键，确认原始电平、防抖状态和计数对应实物。确认连接时旋钮和板端音量同步更新。
- 在保持监测连接的情况下让 Windows 播放、暂停和恢复音乐，检查经典蓝牙、音频流、请求采样率、DAC 和输出状态。听左右声道并观察缓冲计数。
- 插拔 USB 观察充电状态，短按 SW6 验证 BLE 自动回连和运行时间归零。用万用表对照电池估算毫伏值。
