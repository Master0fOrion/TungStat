"""Sensor sources for TungStat, in order of preference:
  1. HWiNFO shared memory (HWiNFO -> Settings -> "Shared Memory Support")
  2. LibreHardwareMonitor web server (Options -> Remote Web Server -> Run, port 8085)
  3. psutil: CPU load, RAM, network (always added)

Each sensor is (path, kind, value, unit); a Metric picks the first (or max) sensor whose path matches its regex.
Run `TungStat --list` to see every sensor path and which metric it feeds.
"""
import json
import mmap
import os
import re
import struct
import time
import urllib.request
from dataclasses import dataclass, field

try:
    import psutil
except ImportError:
    psutil = None


@dataclass
class Metric:
    label: str
    kind: str               # temp/volt/fan/power/clock/load/data/rate/other
    rx: str                 # regex over the sensor path, case-insensitive
    agg: str = "first"      # first / max
    _re: re.Pattern = field(default=None, repr=False)

    def __post_init__(self):
        self._re = re.compile(self.rx, re.I)


METRICS = [
    Metric("CPU",    "load",  r"total cpu usage|/cpu total$|^psutil/cpu total"),
    Metric("CPU T",  "temp",  r"tctl/tdie|cpu package$|cpu \(tctl"),
    Metric("CLK",    "clock", r"\bcore ?#?\d+\b(?!.*effective)", "max"),
    Metric("PWR",    "power", r"cpu package power|cpu ppt$|/package$|cpu package$"),
    Metric("VCORE",  "volt",  r"vcore|cpu core voltage|vddcr_vdd voltage|core \(svi|/cpu core$"),
    Metric("SOC",    "volt",  r"vddcr_soc voltage|/soc$"),
    Metric("IOD",    "temp",  r"iod hotspot"),
    Metric("DIMM",   "temp",  r"dimm.*/.*temperature", "max"),
    Metric("GPU",    "load",  r"gpu core( load)?$|gpu utilization"),
    Metric("GPU T",  "temp",  r"gpu temperature$|/gpu core$"),
    Metric("G CLK",  "clock", r"gpu clock$|/gpu core$"),
    Metric("G PWR",  "power", r"gpu power$|gpu package$|gpu ppt$|total board power"),
    Metric("RAM",    "load",  r"physical memory load|/load/memory$|^psutil/memory load"),
    Metric("FAN",    "fan",   r"cpu( opt)? fan|/cpu$|fan ?#?1$"),
    Metric("NET D",  "rate",  r"^psutil/net down"),
    Metric("NET U",  "rate",  r"^psutil/net up"),
    *[Metric(f"C{i}", "load", rf"/core {i} t0 usage$|/cpu core #{i + 1}$") for i in range(8)],
    Metric("DIE T",  "temp",  r"cpu die \(average\)"),
    Metric("C PWR",  "power", r"cpu core power"),
    Metric("S PWR",  "power", r"cpu soc power"),
    Metric("FCLK",   "clock", r"\(fclk\)"),
    Metric("UCLK",   "clock", r"\(uclk\)"),
    Metric("DRAM R", "other", r"dram read bandwidth"),
    Metric("DRAM W", "other", r"dram write bandwidth"),
    Metric("G MJT",  "temp",  r"gpu memory junction temperature"),
    Metric("G MEM",  "clock", r"gpu memory clock$|/gpu memory$"),
    Metric("G VOLT", "volt",  r"gpu core voltage"),
    Metric("G FAN",  "fan",   r"gpu fan ?1?$"),
    Metric("VRAM",   "data",  r"gpu memory allocated$|gpu memory used$"),
    Metric("G MCL",  "load",  r"gpu memory controller load"),
    Metric("G VRP",  "load",  r"gpu memory usage$"),
    Metric("CHIPS",  "temp",  r"/chipset"),
]

UNIT_KIND = {"C": "temp", "V": "volt", "RPM": "fan", "W": "power", "MHz": "clock", "GHz": "clock", "%": "load",
             "A": "current", "KB/s": "rate", "MB/s": "rate", "B/s": "rate", "MB": "data", "GB": "data"}


def _unit(u):
    return u.replace("°", "").replace("Â", "").strip()


# ---------- HWiNFO shared memory ----------
HWI_NAME = "Global\\HWiNFO_SENS_SM2"
HWI_SIG = 0x53695748                 # "HWiS"; "DEAD" when HWiNFO is closed
HWI_HDR = "<IIIqIIIIII"
HWI_SENSOR = "<II128s128s"
HWI_READING = "<III128s128s16sdddd"
HWI_KIND = {1: "temp", 2: "volt", 3: "fan", 4: "current", 5: "power", 6: "clock", 7: "load"}


def _cstr(b):
    return b.split(b"\0", 1)[0].decode("cp1252", "replace").strip()


def read_hwinfo():
    try:
        m = mmap.mmap(-1, struct.calcsize(HWI_HDR), tagname=HWI_NAME, access=mmap.ACCESS_READ)
    except OSError:
        return None
    try:
        sig, _v, _r, _t, s_off, s_size, s_num, r_off, r_size, r_num = struct.unpack_from(HWI_HDR, m, 0)
    finally:
        m.close()
    if sig != HWI_SIG or not r_num:
        return None
    try:
        m = mmap.mmap(-1, max(s_off + s_size * s_num, r_off + r_size * r_num), tagname=HWI_NAME,
                      access=mmap.ACCESS_READ)
    except OSError:
        return None
    out = []
    try:
        names = []
        for i in range(s_num):
            _id, _inst, n_orig, n_user = struct.unpack_from(HWI_SENSOR, m, s_off + i * s_size)
            names.append(_cstr(n_user) or _cstr(n_orig))
        for i in range(r_num):
            typ, sidx, _rid, l_orig, l_user, unit, val, _mn, _mx, _avg = \
                struct.unpack_from(HWI_READING, m, r_off + i * r_size)
            u = _unit(_cstr(unit))
            out.append((f"{names[sidx] if sidx < len(names) else '?'}/{_cstr(l_user) or _cstr(l_orig)}",
                        HWI_KIND.get(typ) or UNIT_KIND.get(u, "other"), val, u))
    finally:
        m.close()
    return out


# ---------- LibreHardwareMonitor ----------
LHM_TYPE = {"Temperature": "temp", "Voltage": "volt", "Fan": "fan", "Power": "power", "Clock": "clock",
            "Load": "load", "Data": "data", "SmallData": "data", "Throughput": "rate", "Current": "current"}
_NUM = re.compile(r"^\s*(-?[\d\s .,]*\d)\s*(.*)$")


def read_lhm(url):
    try:
        with urllib.request.urlopen(url, timeout=0.8) as r:
            root = json.load(r)
    except Exception:          # noqa: BLE001 - not running
        return None
    out = []

    def walk(node, path):
        p = path + [node.get("Text", "")]
        kids = node.get("Children") or []
        mt = _NUM.match(str(node.get("Value", ""))) if not kids else None
        if mt:
            s = mt.group(1).replace(" ", "").replace(" ", "")
            if "," in s and "." in s:
                s = s.replace(",", "")
            try:
                u = _unit(mt.group(2))
                out.append(("/".join(p[2:]), LHM_TYPE.get(node.get("Type")) or UNIT_KIND.get(u, "other"),
                            float(s.replace(",", ".")), u))
            except ValueError:
                pass
        for k in kids:
            walk(k, p)

    walk(root, [])
    return out or None


# ---------- psutil ----------
class PsutilSource:
    def __init__(self):
        self.last_net = None
        if psutil:
            psutil.cpu_percent(None)

    def read(self):
        if not psutil:
            return []
        vm = psutil.virtual_memory()
        out = [("psutil/CPU Total", "load", psutil.cpu_percent(None), "%"),
               ("psutil/Memory Load", "load", vm.percent, "%")]
        n = psutil.net_io_counters()
        t = time.monotonic()
        if self.last_net:
            t0, rx0, tx0 = self.last_net
            dt = max(t - t0, 1e-3)
            out.append(("psutil/Net Down", "rate", (n.bytes_recv - rx0) / dt / 1024, "KB/s"))
            out.append(("psutil/Net Up", "rate", (n.bytes_sent - tx0) / dt / 1024, "KB/s"))
        self.last_net = (t, n.bytes_recv, n.bytes_sent)
        return out


_DRV = re.compile(r"\[(\w):\]/(read rate|write rate|drive temperature)", re.I)
_GPU = re.compile(r"gpu|nvidia|radeon|geforce", re.I)


class Sensors:
    def __init__(self, source="auto", lhm_url="http://localhost:8085/data.json"):
        self.source, self.lhm_url = source, lhm_url
        self.ps = PsutilSource()
        self.info = ""

    def collect(self):
        sensors, src = [], []
        if self.source in ("auto", "hwinfo"):
            hw = read_hwinfo()
            if hw:
                sensors += hw
                src.append("hwinfo")
        if self.source == "lhm" or (self.source == "auto" and not sensors):
            lhm = read_lhm(self.lhm_url)
            if lhm:
                sensors += lhm
                src.append("lhm")
        sensors += self.ps.read()
        src.append("psutil")
        self.info = "+".join(src)
        return sensors

    def values(self):
        """{label: value} for every Metric that matched, plus drives D1..D3 and case fans FAN0/1/3."""
        sensors = self.collect()
        v = {}
        for m in METRICS:
            vals = [x for p, k, x, _u in sensors if k == m.kind and m._re.search(p)]
            if vals:
                v[m.label] = max(vals) if m.agg == "max" else vals[0]
        fans = [x for p, k, x, _u in sensors if k == "fan" and not _GPU.search(p)]
        for lab, x in zip(("FAN0", "FAN1", "FAN3"), fans):
            v[lab] = x
        drv = {}
        for p, _k, x, _u in sensors:
            r = _DRV.search(p)
            if r:
                d = drv.setdefault(r[1].upper(), {"T": 0.0, "R": 0.0, "W": 0.0})
                key = r[2][0].upper()                 # R(ead), W(rite), D(rive temperature)
                if key == "D":
                    d["T"] = max(d["T"], x)
                else:
                    d[key] = x
        for i, (letter, d) in enumerate(list(drv.items())[:3], 1):
            v[f"D{i} L"] = ord(letter) / 10          # sent *10 -> the drive letter's char code
            v[f"D{i} T"], v[f"D{i} R"], v[f"D{i} W"] = d["T"], d["R"], d["W"]
        return v

    def listing(self):
        """Text table of all sensors, marking the ones TungStat uses."""
        self.ps.read()
        time.sleep(0.5)
        lines = []
        sensors = self.collect()
        lines.append(f"# source: {self.info}, sensors: {len(sensors)}")
        for p, k, x, u in sensors:
            hit = [m.label for m in METRICS if m.kind == k and m._re.search(p)]
            lines.append(f"{k:<7} {x:>10.3f} {u:<5} {p}" + (f"   <- {','.join(hit)}" if hit else ""))
        return "\n".join(lines)


if __name__ == "__main__":
    import sys
    print(Sensors(sys.argv[1] if len(sys.argv) > 1 else "auto").listing())
    os._exit(0)
