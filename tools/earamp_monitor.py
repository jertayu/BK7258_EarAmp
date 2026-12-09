import argparse
import asyncio
import csv
from dataclasses import asdict, dataclass
from datetime import datetime, timedelta
from queue import Empty, SimpleQueue
from struct import Struct
from threading import Event, Thread
import tkinter as tk
from tkinter import ttk

from bleak import BleakClient, BleakScanner
from bleak.exc import BleakError


SERVICE_UUID = "54010b60-d2b4-4b35-94f4-b05a3f822000"
STATUS_UUID = "54010b60-d2b4-4b35-94f4-b05a3f822001"
INPUT_UUID = "54010b60-d2b4-4b35-94f4-b05a3f822002"
STATUS_FORMAT = Struct("<I4H8B")
INPUT_FORMAT = Struct("<i6H4B")
BUTTON_NAMES = ("旋钮按压", "SW1 · 配对", "SW2", "SW3", "SW5")
APP_STATES = ("启动中", "就绪", "音频板级初始化失败", "经典蓝牙初始化失败", "A2DP 初始化失败", "按键任务启动失败")
BT_STATES = ("未连接", "等待回连", "回连中", "链路已连接", "音频已连接", "配对密钥缺失")
AUDIO_STATES = (
    "空闲", "启动中", "DAC 与 I²S 就绪", "输出音频", "DAC 配置失败", "I²S 启动失败",
    "DAC 输出启用失败", "PCM 缓冲写满超时", "DAC 音量或静音更新失败", "采样率不支持",
)


@dataclass(frozen=True)
class BoardStatus:
    uptime: int
    sample_rate: int
    battery_mv: int
    underruns: int
    overruns: int
    version: int
    bt_state: int
    flags: int
    volume: int
    battery_percent: int
    dac_model: int
    audio_state: int
    app_state: int


@dataclass(frozen=True)
class InputStatus:
    position: int
    turns: int
    press_counts: tuple
    encoder_ab: int
    pressed: int
    raw_pressed: int


def unpack_status(data):
    if len(data) != STATUS_FORMAT.size:
        raise ValueError(f"板端状态长度为 {len(data)}，预期为 {STATUS_FORMAT.size}")
    status = BoardStatus(*STATUS_FORMAT.unpack(data))
    if status.version != 1:
        raise ValueError(f"板端状态协议版本 {status.version} 不兼容")
    return status


def unpack_inputs(data):
    if len(data) != INPUT_FORMAT.size:
        raise ValueError(f"按键状态长度为 {len(data)}，预期为 {INPUT_FORMAT.size}")
    position, turns, *fields = INPUT_FORMAT.unpack(data)
    *press_counts, encoder_ab, pressed, raw_pressed, version = fields
    if version != 1:
        raise ValueError(f"按键状态协议版本 {version} 不兼容")
    return InputStatus(position, turns, tuple(press_counts), encoder_ab, pressed, raw_pressed)


async def monitor_link(events, stop, address):
    def matches(device, advertisement):
        return SERVICE_UUID in advertisement.service_uuids and (
            address is None or device.address.upper() == address.upper()
        )

    while not stop.is_set():
        events.put(("link", "正在搜索 EarAmp BLE…"))
        try:
            device = await BleakScanner.find_device_by_filter(matches, timeout=6)
            if device is None:
                events.put(("link", "未发现监测固件，6 秒内未收到 EarAmp 广播"))
            elif not stop.is_set():
                events.put(("link", f"正在连接 {device.address}…"))
                async with BleakClient(device, timeout=8, winrt={"use_cached_services": False}) as client:
                    while client.is_connected and not stop.is_set():
                        status = await asyncio.wait_for(client.read_gatt_char(STATUS_UUID, use_cached=False), 4)
                        inputs = await asyncio.wait_for(client.read_gatt_char(INPUT_UUID, use_cached=False), 4)
                        events.put(("sample", (device.address, unpack_status(status), unpack_inputs(inputs))))
                        await asyncio.sleep(0.5)
                events.put(("link", "BLE 连接已断开"))
        except (BleakError, OSError, TimeoutError, ValueError) as exc:
            events.put(("link", f"BLE 读取失败 · {exc or type(exc).__name__}"))
        await asyncio.sleep(2)


def state_label(names, code):
    return names[code] if code < len(names) else f"未知 ({code})"


class MonitorWindow:
    def __init__(self, root, events, csv_file):
        self.root = root
        self.events = events
        self.csv_file = csv_file
        self.csv_writer = None
        self.received = False
        self.updated_at = ""
        self.link = tk.StringVar(value="正在启动监测…")
        self.freshness = tk.StringVar(value="等待首帧")
        self.encoder = tk.StringVar(value="A —    B —    净步数 —    总步数 —")

        root.title("EarAmp 板端监测")
        root.minsize(780, 440)
        root.option_add("*Font", ("Microsoft YaHei UI", 10))
        content = ttk.Frame(root, padding=18)
        content.pack(fill="both", expand=True)
        ttk.Label(content, text="EarAmp 板端监测", font=("Microsoft YaHei UI", 17, "bold")).pack(anchor="w")
        ttk.Label(content, textvariable=self.link).pack(anchor="w", pady=(5, 0))
        ttk.Label(content, textvariable=self.freshness).pack(anchor="w", pady=(0, 12))

        panels = ttk.Frame(content)
        panels.pack(fill="both", expand=True)
        panels.columnconfigure(0, weight=1)
        panels.columnconfigure(1, weight=1)
        board = ttk.LabelFrame(panels, text="板端状态", padding=10)
        board.grid(row=0, column=0, sticky="nsew", padx=(0, 8))
        controls = ttk.LabelFrame(panels, text="旋钮与按键", padding=10)
        controls.grid(row=0, column=1, sticky="nsew", padx=(8, 0))
        labels = ("运行时间", "固件状态", "经典蓝牙", "A2DP 音频流", "板端音量", "最近请求采样率",
                  "DAC", "音频输出", "缓冲不足／写满", "电池／充电", "LCD")
        self.board_values = []
        for index, label in enumerate(labels):
            value = tk.StringVar(value="—")
            self.board_values.append(value)
            ttk.Label(board, text=label).grid(row=index, column=0, sticky="w", padx=(0, 10), pady=2)
            ttk.Label(board, textvariable=value).grid(row=index, column=1, sticky="w", pady=2)

        ttk.Label(controls, textvariable=self.encoder).pack(anchor="w", pady=(0, 10))
        columns = ("key", "raw", "stable", "presses")
        self.buttons = ttk.Treeview(controls, columns=columns, show="headings", height=5, selectmode="none")
        for column, label, width in zip(columns, ("按键", "GPIO 电平", "防抖后", "按下次数"), (95, 74, 66, 68)):
            self.buttons.heading(column, text=label)
            self.buttons.column(column, width=width, anchor="center")
        for index, label in enumerate(BUTTON_NAMES):
            self.buttons.insert("", "end", iid=str(index), values=(label, "—", "—", "—"))
        self.buttons.pack(fill="x")
        ttk.Label(content, text="播放电脑音乐时，在 Windows 声音输出中选择 soundbar_…").pack(anchor="w", pady=(12, 0))
        root.after(100, self.process_events)

    def process_events(self):
        while True:
            try:
                kind, data = self.events.get_nowait()
            except Empty:
                break
            if kind == "sample":
                self.show_sample(*data)
            else:
                self.link.set(data)
                if self.received:
                    self.freshness.set(f"离线 · 上次读到板端数据 {self.updated_at}")
        self.root.after(100, self.process_events)

    def show_sample(self, address, board, inputs):
        now = datetime.now()
        self.received = True
        self.updated_at = now.strftime("%H:%M:%S")
        self.link.set(f"BLE 已连接 · {address}")
        self.freshness.set(f"最近更新 {self.updated_at}")

        flags = board.flags
        dac = {0: "尚未识别", 31: "CS43131", 98: "CS43198", 255: "未知芯片 ID"}.get(board.dac_model, "未知")
        if flags & 2:
            dac += " · 已启用"
        elif flags & 128:
            dac += " · 供电已请求"
        battery = "无有效读数" if board.battery_percent == 255 else f"{board.battery_mv} mV · 约 {board.battery_percent}%"
        usb = "充电中" if flags & 64 else ("USB 已接入" if flags & 32 else "USB 未接入")
        output = state_label(AUDIO_STATES, board.audio_state)
        if flags & 4:
            output += " · 静音" if flags & 8 else " · 功放已启用"
        values = (
            str(timedelta(seconds=board.uptime)), state_label(APP_STATES, board.app_state),
            state_label(BT_STATES, board.bt_state), "流已启动" if flags & 1 else "流未启动",
            f"{(board.volume * 100 + 63) // 127}% ({board.volume}/127)",
            f"{board.sample_rate:,} Hz" if board.sample_rate else "—", dac, output,
            f"{board.underruns} / {board.overruns}", f"{battery} · {usb}",
            "首帧已发送" if flags & 16 else "首帧未就绪",
        )
        for field, value in zip(self.board_values, values):
            field.set(value)

        self.encoder.set(f"A {inputs.encoder_ab >> 1}    B {inputs.encoder_ab & 1}    "
                         f"净步数 {inputs.position:+}    总步数 {inputs.turns}")
        for index, name in enumerate(BUTTON_NAMES):
            bit = 1 << index
            self.buttons.item(str(index), values=(name, "低" if inputs.raw_pressed & bit else "高",
                                                 "按下" if inputs.pressed & bit else "释放",
                                                 inputs.press_counts[index]))

        if self.csv_file:
            counts = {f"press_{key}": count for key, count in zip(("encoder", "sw1", "sw2", "sw3", "sw5"), inputs.press_counts)}
            fields = asdict(inputs)
            del fields["press_counts"]
            row = {"timestamp": now.isoformat(timespec="milliseconds"), "address": address,
                   **asdict(board), **fields, **counts}
            if self.csv_writer is None:
                self.csv_writer = csv.DictWriter(self.csv_file, fieldnames=row.keys())
                if self.csv_file.tell() == 0:
                    self.csv_writer.writeheader()
            self.csv_writer.writerow(row)
            self.csv_file.flush()


def main():
    parser = argparse.ArgumentParser(description="EarAmp BLE 板端监测")
    parser.add_argument("--address", help="指定板端 BLE 地址，有多台样机时使用")
    parser.add_argument("--csv", help="将板端快照追加到 CSV 文件")
    args = parser.parse_args()

    root = tk.Tk()
    events = SimpleQueue()
    stop = Event()
    csv_file = open(args.csv, "a", newline="", encoding="utf-8") if args.csv else None
    MonitorWindow(root, events, csv_file)
    worker = Thread(target=lambda: asyncio.run(monitor_link(events, stop, args.address)), daemon=True)
    worker.start()
    try:
        root.mainloop()
    finally:
        stop.set()
        if csv_file:
            csv_file.close()


if __name__ == "__main__":
    main()
