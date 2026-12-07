"""palmlink - PC <-> Palm OS 5 app link over the USB cradle (WinUSB + libusb) or Bluetooth (SPP COM port).

Shared by TungStat, TungSign and HotTap:
  * USB: the Palm app opens the cradle port with its creator as the port "function", so each PC program
    finds and claims only its own app;
  * Bluetooth: an outgoing Windows COM port to the SPP server on the Palm;
  * packet framing  A5 5A <type> <body>;
  * log file, config file, tray icon, start with Windows.

Palm -> PC, common:  'H' ver(1) le(1) w(2) h(2) - app ready;  'D' len(1) text - debug text.
PC -> Palm:  'P' - ask for 'H'.
"""
import json
import os
import struct
import sys
import threading
import time

import importlib.util

import usb.backend.libusb1
import usb.core
import usb.util

try:
    import serial                      # pyserial: Bluetooth COM port
except ImportError:
    serial = None

PALM_VID = 0x0830
SYNC = b"\xa5\x5a"


def _libusb_dll():
    """libusb-1.0.dll: next to the exe, else from the `libusb` pip package (not imported: only its DLL is needed)."""
    p = os.path.join(getattr(sys, "_MEIPASS", os.path.dirname(os.path.abspath(sys.argv[0]))), "libusb-1.0.dll")
    if os.path.exists(p):
        return p
    spec = importlib.util.find_spec("libusb")
    for d in (spec.submodule_search_locations or []) if spec else []:
        p = os.path.join(d, "_platform", "windows", "x86_64", "libusb-1.0.dll")
        if os.path.exists(p):
            return p
    return None


_DLL = _libusb_dll()
BACKEND = usb.backend.libusb1.get_backend(find_library=lambda _: _DLL) if _DLL else usb.backend.libusb1.get_backend()


# ---------- folders, log, config ----------
def app_dir(app, roaming=True):
    base = os.environ.get("APPDATA" if roaming else "LOCALAPPDATA") or os.path.expanduser("~")
    d = os.path.join(base, app)
    os.makedirs(d, exist_ok=True)
    return d


class Log:
    """Log to %LOCALAPPDATA%\\<app>\\<app>.log (restarted after 1 MB) and to the console if there is one."""

    def __init__(self, app):
        self.path = os.path.join(app_dir(app, roaming=False), app.lower() + ".log")
        self.lock = threading.Lock()

    def __call__(self, msg):
        line = time.strftime("[%Y-%m-%d %H:%M:%S] ") + msg
        with self.lock:
            try:
                big = os.path.exists(self.path) and os.path.getsize(self.path) > 1 << 20
                with open(self.path, "w" if big else "a", encoding="utf-8") as f:
                    f.write(line + "\n")
            except OSError:
                pass
        if sys.stderr is not None:
            try:
                print(line, file=sys.stderr, flush=True)
            except (OSError, ValueError):
                pass


def load_config(app, defaults):
    """%APPDATA%\\<app>\\config.json; missing keys come from defaults. Returns (config, path)."""
    path = os.path.join(app_dir(app), "config.json")
    cfg = json.loads(json.dumps(defaults))
    try:
        with open(path, encoding="utf-8") as f:
            cfg.update(json.load(f))
    except (OSError, ValueError):
        pass
    if not os.path.exists(path):
        with open(path, "w", encoding="utf-8") as f:
            json.dump(cfg, f, ensure_ascii=False, indent=1)
    return cfg, path


# ---------- link ----------
class LinkError(Exception):
    pass


class Link:
    """One connection to the Palm. creator - the app creator ('PCdb'); ver_mask/ver_val check the 'H' version byte."""

    SIZES = {"H": 6, "X": 2}           # fixed-size packets; 'D' and 'G' are variable

    def __init__(self, creator, ver_mask, ver_val, log):
        self.port_id = creator.encode("ascii")[::-1]          # the Palm reports the creator byte-reversed
        self.ver_mask, self.ver_val, self.log = ver_mask, ver_val, log
        self.dev = self.ser = None
        self.ep_in = self.ep_out = None
        self.le, self.w, self.h = True, 320, 480
        self.rx = b""
        self._buf = bytearray()
        self._lock = threading.Lock()
        self._event = threading.Event()
        self._stop = threading.Event()
        self._thread = None
        self._err = None

    @property
    def open(self):
        return self.dev is not None

    def connect_usb(self):
        """True if our app runs on the Palm and answered; False if no Palm or another app runs."""
        if BACKEND is None:
            return False
        try:
            dev = usb.core.find(idVendor=PALM_VID, backend=BACKEND)
        except usb.core.USBError:
            return False
        if dev is None:
            return False
        found = None
        try:
            info = bytes(dev.ctrl_transfer(0xC2, 0x04, 0, 0, 20, timeout=1000))   # GetExtConnectionInfo
            for i in range(min(info[0], (len(info) - 4) // 8)):
                c = info[4 + i * 8:12 + i * 8]
                if c[0:4] == self.port_id:
                    epi = c[5]
                    found = (0x80 | (epi >> 4), epi & 0x0F) if info[1] else (0x80 | c[4], c[4])
            if found:
                usb.util.claim_interface(dev, 0)
        except (usb.core.USBError, IndexError):        # claimed by another program, or re-enumerating
            found = None
        if found is None:
            usb.util.dispose_resources(dev)
            return False
        self.dev, (self.ep_in, self.ep_out) = dev, found
        return self._start("USB")

    def connect_bt(self, port):
        if serial is None or not port:
            return False
        try:
            self.ser = self.dev = serial.Serial(port, 115200, timeout=0.1, write_timeout=5)
        except (serial.SerialException, OSError):
            self.ser = self.dev = None
            return False
        return self._start(f"Bluetooth {port}", wait=5)

    def _start(self, how, wait=2.0):
        self.rx = b""
        self._buf.clear()
        self._err = None
        self._stop.clear()
        # the Palm blocks in SrmSend until the PC reads, so a thread reads IN all the time
        self._thread = threading.Thread(target=self._read_loop, daemon=True)
        self._thread.start()
        try:
            self.write(SYNC + b"P")
            t = time.monotonic()
            while time.monotonic() - t < wait:
                for typ, body in self.packets(timeout=100):
                    if typ == "H":
                        if not self.hello(body):
                            self.close()
                            return False
                        self.log(f"Palm connected ({how}), screen {self.w}x{self.h}")
                        return True
        except LinkError:
            pass
        self.close()
        return False

    def hello(self, body):
        """Packet 'H'. False - not our app (possible over Bluetooth: one COM port serves all apps)."""
        ver, le, self.w, self.h = struct.unpack(">BBHH", body)
        self.le = bool(le)
        return (ver & self.ver_mask) == self.ver_val

    def _read_loop(self):
        while not self._stop.is_set():
            try:
                if self.ser is not None:
                    data = self.ser.read(512)
                    if not data:
                        continue
                else:
                    data = self.dev.read(self.ep_in, 512, timeout=100)
            except usb.core.USBTimeoutError:
                continue
            except Exception as e:      # noqa: BLE001 - handed to the main thread
                self._err = e
                self._event.set()
                return
            with self._lock:
                self._buf += bytes(data)
            self._event.set()

    def close(self):
        self._stop.set()
        if self._thread is not None and self._thread is not threading.current_thread():
            self._thread.join(1)
        self._thread = None
        if self.ser is not None:
            try:
                self.ser.close()
            except Exception:           # noqa: BLE001
                pass
            self.ser = self.dev = None
        if self.dev is not None:
            try:
                usb.util.release_interface(self.dev, 0)
                usb.util.dispose_resources(self.dev)
            except Exception:           # noqa: BLE001
                pass
        self.dev = None

    def write(self, data):
        try:
            if self.ser is not None:
                self.ser.write(data)
            elif self.dev is not None:
                self.dev.write(self.ep_out, data, timeout=5000)
        except Exception as e:          # noqa: BLE001
            raise LinkError(f"send: {e}") from e

    def packets(self, timeout=20):
        """Data from the Palm -> [(type, body)]; 'D' goes straight to the log."""
        self._event.wait(timeout / 1000)
        with self._lock:
            self.rx += bytes(self._buf)
            self._buf.clear()
            self._event.clear()
        if self._err is not None:
            raise LinkError(f"receive: {self._err}")
        out = []
        while True:
            k = self.rx.find(SYNC)
            if k < 0 or len(self.rx) < k + 3:
                self.rx = self.rx[k:] if k >= 0 else self.rx[-1:]
                return out
            typ = chr(self.rx[k + 2])
            if typ == "D":                        # A5 5A 'D' len text
                n = self.rx[k + 3] if len(self.rx) > k + 3 else -1
                if n < 0 or len(self.rx) < k + 4 + n:
                    self.rx = self.rx[k:]
                    return out
                self.log("Palm: " + self.rx[k + 4:k + 4 + n].decode("latin-1"))
                self.rx = self.rx[k + 4 + n:]
                continue
            if typ == "G":                        # signature: w h pen ink n(2) + 4n bytes of points
                if len(self.rx) < k + 11:
                    self.rx = self.rx[k:]
                    return out
                n = 8 + 4 * struct.unpack(">H", self.rx[k + 9:k + 11])[0]
            else:
                n = self.SIZES.get(typ)
                if n is None:                     # not a packet: look for the next SYNC
                    self.rx = self.rx[k + 2:]
                    continue
            if len(self.rx) < k + 3 + n:
                self.rx = self.rx[k:]
                return out
            out.append((typ, self.rx[k + 3:k + 3 + n]))
            self.rx = self.rx[k + 3 + n:]


def serve(app, stop, status):
    """Main loop: wait for the Palm, keep the link, reconnect.
    app: .NAME .CREATOR .VER_MASK .VER_VAL .log .cfg and on_connect(link), on_packet(link, typ, body), on_tick(link)
    (on_tick is called often; the app keeps its own interval)."""
    if BACKEND is None:
        app.log("libusb-1.0.dll not found: USB is off (pip install libusb, or put the DLL next to the program)")
    link = Link(app.CREATOR, app.VER_MASK, app.VER_VAL, app.log)
    waiting = False
    while not stop.is_set():
        if not link.open:
            if link.connect_usb() or link.connect_bt(app.cfg.get("bt_port")):
                waiting = False
                status(f"connected ({'Bluetooth' if link.ser else 'USB'})")
                try:
                    app.on_connect(link)
                except LinkError as e:
                    app.log(f"link lost: {e}")
                    link.close()
                continue
            if not waiting:
                app.log(f"waiting for the Palm: start {app.NAME} on it (cradle or Bluetooth)")
                status(f"waiting for {app.NAME} on the Palm")
                waiting = True
            stop.wait(2)
            continue
        try:
            for typ, body in link.packets(timeout=50):
                if typ == "H":
                    link.hello(body)
                    app.log(f"Palm: screen {link.w}x{link.h}")
                app.on_packet(link, typ, body)
            app.on_tick(link)
        except LinkError as e:
            app.log(f"link lost: {e}")
            status("link lost")
            link.close()
            stop.wait(1)
    link.close()


# ---------- autostart and tray ----------
RUN_KEY = r"Software\Microsoft\Windows\CurrentVersion\Run"


def _launch_cmd():
    if getattr(sys, "frozen", False):
        return f'"{sys.executable}"'
    pyw = os.path.join(os.path.dirname(sys.executable), "pythonw.exe")
    return f'"{pyw if os.path.exists(pyw) else sys.executable}" "{os.path.abspath(sys.argv[0])}"'


def autostart(app, enable=None):
    """No argument: is autostart on? Otherwise turn it on/off (HKCU, no admin rights needed)."""
    import winreg
    with winreg.OpenKey(winreg.HKEY_CURRENT_USER, RUN_KEY, 0, winreg.KEY_READ | winreg.KEY_SET_VALUE) as k:
        if enable is None:
            try:
                winreg.QueryValueEx(k, app)
                return True
            except OSError:
                return False
        if enable:
            winreg.SetValueEx(k, app, 0, winreg.REG_SZ, _launch_cmd())
        else:
            try:
                winreg.DeleteValue(k, app)
            except OSError:
                pass
        return enable


def resource(name):
    """A file next to the program (or inside the PyInstaller exe)."""
    base = getattr(sys, "_MEIPASS", os.path.dirname(os.path.abspath(sys.argv[0])))
    return os.path.join(base, name)


def single_instance(app):
    """Do not start a second copy (Windows mutex). The handle is kept for the life of the process."""
    import ctypes
    k32 = ctypes.windll.kernel32
    single_instance.handle = k32.CreateMutexW(None, False, f"Local\\{app}-palmlink")
    return k32.GetLastError() != 183                              # ERROR_ALREADY_EXISTS


def console():
    """A windowed exe has no console: attach to the one it was started from (for --console / --list)."""
    if sys.stdout is None or sys.stderr is None:
        import ctypes
        if ctypes.windll.kernel32.AttachConsole(-1) or ctypes.windll.kernel32.AllocConsole():
            sys.stdout = sys.stderr = open("CONOUT$", "w", encoding="utf-8", buffering=1)


def run(app, extra_menu=()):
    """Tray icon by default; --console: no tray, log to the console."""
    if not single_instance(app.NAME):
        return
    stop = threading.Event()
    state = {"text": "starting"}
    icon = None

    def status(t):
        state["text"] = t
        if icon is not None:
            icon.title = f"{app.NAME}: {t}"
            icon.update_menu()

    if "--console" in sys.argv:
        console()
        try:
            serve(app, stop, status)
        except KeyboardInterrupt:
            pass
        return

    import pystray
    from PIL import Image

    def toggle_auto(_icon, _item):
        autostart(app.NAME, not autostart(app.NAME))

    def quit_(_icon, _item):
        stop.set()
        _icon.stop()

    items = [pystray.MenuItem(lambda _i: state["text"], None, enabled=False),
             pystray.Menu.SEPARATOR,
             *extra_menu,
             pystray.MenuItem("Open log", lambda: os.startfile(app.log.path)),
             pystray.MenuItem("Settings (config.json)", lambda: os.startfile(app.cfg_path)),
             pystray.MenuItem("Start with Windows", toggle_auto, checked=lambda _i: autostart(app.NAME)),
             pystray.Menu.SEPARATOR,
             pystray.MenuItem("Quit", quit_)]
    icon = pystray.Icon(app.NAME, Image.open(resource("icon.ico")), app.NAME, pystray.Menu(*items))
    def work():
        try:
            serve(app, stop, status)
        except Exception:               # noqa: BLE001 - the tray stays; the reason goes to the log
            import traceback
            app.log("crashed:\n" + traceback.format_exc())
            status("error - see the log")

    worker = threading.Thread(target=work, daemon=True)
    worker.start()
    icon.run()
    stop.set()
    worker.join(3)
