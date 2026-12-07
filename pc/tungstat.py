"""TungStat for Windows - sends PC sensor readings to the TungStat app on a Palm OS 5 handheld.

The Palm draws everything itself; the PC only sends numbers once a second:
  PC -> Palm  'S' n (id(1) value*10 int32 BE)*n      ids = METRIC_IDS order (palm/render.c enum)

  TungStat.exe              tray icon (right-click: status, log, settings, start with Windows, quit)
  TungStat.exe --console    no tray, log to the console
  TungStat.exe --list       print every sensor found and which value it feeds
Settings (%APPDATA%\\TungStat\\config.json): interval, source (auto/hwinfo/lhm/psutil), lhm_url, bt_port.
"""
import struct
import sys
import time

import palmlink
from sensors import Sensors

# order = enum in palm/render.c
METRIC_IDS = ("CPU", "CPU T", "CLK", "PWR", "VCORE", "SOC", "IOD", "DIMM", "GPU", "GPU T",
              "G CLK", "G PWR", "RAM", "FAN", "NET D", "NET U",
              "C0", "C1", "C2", "C3", "C4", "C5", "C6", "C7",
              "DIE T", "C PWR", "S PWR", "FCLK", "UCLK", "DRAM R", "DRAM W",
              "G MJT", "G MEM", "G VOLT", "G FAN", "VRAM", "G MCL", "G VRP",
              "D1 L", "D1 T", "D1 R", "D1 W", "D2 L", "D2 T", "D2 R", "D2 W", "D3 L", "D3 T", "D3 R", "D3 W",
              "FAN0", "FAN1", "FAN3", "CHIPS")
SCALE = {"VCORE": 1000, "SOC": 1000, "G VOLT": 1000}        # volts are sent in mV, the rest *10
DEFAULTS = {"interval": 1.0, "source": "auto", "lhm_url": "http://localhost:8085/data.json", "bt_port": ""}


def stats_packet(v):
    body = b"".join(struct.pack(">Bi", i, max(-2**31, min(2**31 - 1, round(v.get(k, 0.0) * SCALE.get(k, 10)))))
                    for i, k in enumerate(METRIC_IDS))
    return palmlink.SYNC + b"S" + bytes([len(METRIC_IDS)]) + body


class TungStat:
    NAME, CREATOR, VER_MASK, VER_VAL = "TungStat", "PCdb", 0xC0, 0x00

    def __init__(self):
        self.log = palmlink.Log(self.NAME)
        self.cfg, self.cfg_path = palmlink.load_config(self.NAME, DEFAULTS)
        self.sensors = Sensors(self.cfg["source"], self.cfg["lhm_url"])
        self.next_t = 0.0
        self.src = None

    def on_connect(self, link):
        self.next_t = 0.0

    def on_packet(self, link, typ, body):
        if typ == "H":
            self.next_t = 0.0                # screen rotated: send fresh values right away

    def on_tick(self, link):
        now = time.monotonic()
        if now < self.next_t:
            return
        self.next_t = now + max(0.2, float(self.cfg["interval"]))
        v = self.sensors.values()
        if self.sensors.info != self.src:
            self.src = self.sensors.info
            self.log(f"sensors: {self.src}" + ("" if "hwinfo" in self.src or "lhm" in self.src
                                               else " (no HWiNFO/LibreHardwareMonitor: temperatures stay 0)"))
        link.write(stats_packet(v))


if __name__ == "__main__":
    if "--list" in sys.argv:
        palmlink.console()
        print(Sensors().listing())
    else:
        palmlink.run(TungStat())
