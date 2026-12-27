"""
PC Stats Monitor - sender (runs on your PC)
-------------------------------------------
Once a second it reads your PC's stats and sends one line over USB to the ESP32:
    CPU:43,GPU:68,RAM:61,CT:62,GT:61,RU:195,RT:311,DN:187,UP:24,HH:13,MM:41,WD:5,MO:12,DY:12

Install once (in PowerShell):
    pip install pyserial psutil nvidia-ml-py

Where each number comes from:
    CPU %, RAM, network           -> psutil
    GPU % and GPU temp            -> nvidia-ml-py (asks the NVIDIA driver directly)
    CPU temp                      -> LibreHardwareMonitor's web server on this PC
                                     (Options > Remote Web Server > Run, port 8085)
If something is missing, that field is left out and the screen shows "--".

Run:
    py pc_stats_sender.py
Close the Arduino IDE Serial Monitor first, only one program can use the port.
"""

import json
import re
import time
import urllib.request
from datetime import datetime

import psutil
import serial
from serial.tools import list_ports

try:
    import pynvml  # from the nvidia-ml-py package
except ImportError:
    pynvml = None  # no GPU numbers, everything else still works

# ---- Settings ----
SERIAL_PORT = None   # None = find the ESP32 by itself. Or type it, like "COM5".
BAUD_RATE = 115200   # must match Serial.begin() in the sketch
SEND_EVERY = 1.0     # seconds
LHM_URL = "http://127.0.0.1:8085/data.json"

# CPU temperature sensor names in LibreHardwareMonitor, best first
CPU_TEMP_NAMES = ("Core (Tctl/Tdie)", "CPU Package", "Package", "Core (Tctl)", "Tdie", "CPU")

USB_CHIP_HINTS = ("CP210", "CH340", "CH910", "USB-SERIAL", "10C4:EA60", "1A86:")
NO_PROXY = urllib.request.build_opener(urllib.request.ProxyHandler({}))  # talk to this PC directly


def is_our_board(port):
    """Asks the board who it is. Only the PC stats sketch answers PCSTATS."""
    try:
        board = open_board(port)
    except (serial.SerialException, OSError):
        return False  # another program is using this port
    try:
        board.timeout = 0.3
        for _ in range(10):  # up to 3 s, in case the board is still starting
            board.write(b"ID?\n")
            if b"PCSTATS" in board.readline():
                return True
        return False
    except (serial.SerialException, OSError):
        return False
    finally:
        board.close()


def find_port():
    """Finds the stats display, even with another ESP32 (like the desk robot) plugged in."""
    ports = []
    for p in list_ports.comports():
        text = f"{p.description} {p.manufacturer} {p.hwid}".upper()
        if any(hint in text for hint in USB_CHIP_HINTS):
            ports.append(p.device)
    for port in ports:
        if is_our_board(port):
            return port
    if ports:
        print(f"Found {ports}, but none answered as the stats display. "
              "Upload the newest sketch, or set SERIAL_PORT.")
    return None


class GpuStats:
    """Reads GPU % and temp straight from the NVIDIA driver (NVML). Retries every 10 s if missing."""

    def __init__(self):
        self.handle = None
        self.retry_at = 0.0

    def read(self):
        """Returns (gpu %, gpu temp C), or (None, None) if there is no reading."""
        if pynvml is None or time.time() < self.retry_at:
            return None, None
        try:
            if self.handle is None:
                pynvml.nvmlInit()
                self.handle = pynvml.nvmlDeviceGetHandleByIndex(0)
            usage = pynvml.nvmlDeviceGetUtilizationRates(self.handle).gpu
            temp = pynvml.nvmlDeviceGetTemperature(self.handle, pynvml.NVML_TEMPERATURE_GPU)
            return max(0, min(100, int(usage))), int(temp)
        except pynvml.NVMLError:
            self.handle = None
            self.retry_at = time.time() + 10
            return None, None


def _number(text):
    """'62.4 °C' or '62,4 °C' -> 62.4"""
    match = re.search(r"-?\d+(?:[.,]\d+)?", text or "")
    return float(match.group().replace(",", ".")) if match else None


def _walk(node):
    yield node
    for child in node.get("Children", []):
        yield from _walk(child)


class CpuTemp:
    """Reads CPU temp from LibreHardwareMonitor. If it is not running, tries again every 10 s."""

    def __init__(self):
        self.retry_at = 0.0
        self.warned = False

    def read(self):
        if time.time() < self.retry_at:
            return None
        try:
            with NO_PROXY.open(LHM_URL, timeout=0.5) as response:
                tree = json.load(response)
            found = {}
            for node in _walk(tree):
                value = node.get("Value", "")
                if "°C" in value and node.get("Text") in CPU_TEMP_NAMES:
                    sensor_id = node.get("SensorId", "")
                    if not sensor_id or "cpu" in sensor_id.lower():
                        found.setdefault(node["Text"], _number(value))
            for name in CPU_TEMP_NAMES:
                if found.get(name) is not None:
                    return int(round(found[name]))
            return None
        except Exception:
            if not self.warned:
                print("CPU temp: LibreHardwareMonitor web server not found on port 8085. Showing --.")
                self.warned = True
            self.retry_at = time.time() + 10
            return None


class NetSpeed:
    """Download and upload speed in MB/s since the last reading."""

    def __init__(self):
        c = psutil.net_io_counters()
        self.last = (time.time(), c.bytes_recv, c.bytes_sent)

    def read(self):
        now = time.time()
        c = psutil.net_io_counters()
        t0, r0, s0 = self.last
        self.last = (now, c.bytes_recv, c.bytes_sent)
        dt = max(now - t0, 0.001)
        return max(0, (c.bytes_recv - r0) / dt / 1e6), max(0, (c.bytes_sent - s0) / dt / 1e6)


def make_message(cpu_temp, gpu_stats, net):
    cpu = int(round(psutil.cpu_percent(interval=None)))
    gpu, gpu_temp = gpu_stats.read()
    mem = psutil.virtual_memory()
    down, up = net.read()
    now = datetime.now()

    fields = [
        f"CPU:{cpu}", f"RAM:{int(round(mem.percent))}",
        f"RU:{int(round(mem.used / 2**30 * 10))}", f"RT:{int(round(mem.total / 2**30 * 10))}",
        f"DN:{int(round(down * 10))}", f"UP:{int(round(up * 10))}",
        f"HH:{now.hour}", f"MM:{now.minute}", f"WD:{now.weekday()}", f"MO:{now.month}", f"DY:{now.day}",
    ]
    ct = cpu_temp.read()
    if ct is not None:
        fields.append(f"CT:{ct}")
    if gpu is not None:
        fields.append(f"GPU:{gpu}")
        fields.append(f"GT:{gpu_temp}")
    return ",".join(fields) + "\n"


def open_board(port):
    """Opens the port without pressing the ESP32's reset line."""
    board = serial.Serial()
    board.port = port
    board.baudrate = BAUD_RATE
    board.timeout = 1
    board.dtr = False
    board.rts = False
    board.open()
    return board


def main():
    psutil.cpu_percent(interval=None)  # first reading is always 0, so throw it away
    cpu_temp = CpuTemp()
    gpu_stats = GpuStats()
    net = NetSpeed()
    board = None

    while True:
        try:
            if board is None:
                port = SERIAL_PORT or find_port()
                if port is None:
                    print("Board not found. Is it plugged in? Trying again in 3 s...")
                    time.sleep(3)
                    continue
                board = open_board(port)
                print(f"Connected on {port}. Sending stats. Press Ctrl+C to stop.")
                time.sleep(1)

            message = make_message(cpu_temp, gpu_stats, net)
            board.write(message.encode())
            print("Sent ->", message.strip())
            time.sleep(SEND_EVERY)

        except KeyboardInterrupt:
            print("\nStopped.")
            break
        except (serial.SerialException, OSError) as error:
            print(f"Lost the board ({error}). Reconnecting in 3 s...")
            if board is not None:
                try:
                    board.close()
                except Exception:
                    pass
            board = None
            time.sleep(3)

    if board is not None:
        board.close()


if __name__ == "__main__":
    main()
