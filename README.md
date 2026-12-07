# TungStat

**Your old Palm becomes a PC hardware monitor.** TungStat shows CPU, GPU, RAM, network, drives and fans
of your Windows PC on a Palm OS 5 handheld (made for the Tungsten T3) sitting in its cradle,
drawn in the Palm OS 5.2 look: bars, lists and 60-second history graphs.

<table><tr><td align="center"><img src="docs/overview.jpg" width="140" alt="Overview"><br><sub>Overview</sub></td><td align="center"><img src="docs/cpu.jpg" width="140" alt="CPU"><br><sub>CPU</sub></td><td align="center"><img src="docs/gpu.jpg" width="140" alt="GPU"><br><sub>GPU</sub></td><td align="center"><img src="docs/history.jpg" width="140" alt="History"><br><sub>History</sub></td><td align="center"><img src="docs/disks.jpg" width="140" alt="Disks & fans"><br><sub>Disks & fans</sub></td><td align="center"><img src="docs/landscape.jpg" width="140" alt="Landscape"><br><sub>Landscape</sub></td></tr></table>

* Pages: **Overview, CPU** (per-core load, clocks, power, voltages), **GPU**, **History**, **Disks & fans**
* Portrait, landscape (the T3's rotate button) and the slider (320x320 / 320x448) layouts
* 5-way or tap to switch pages, tap the page name for a list, tap **USB/BT** to switch the link
* Tap the **TungStat** tab to start TungSign (if installed)
* USB cradle or Bluetooth

## Sensors
The PC program reads, in this order:
1. **[HWiNFO](https://www.hwinfo.com/)** with *Settings -> Shared Memory Support* on (best: all temperatures,
   clocks, power, fans; note that the free version turns shared memory off after 12 hours). To have it always
   running, also tick *Auto Start* and *Minimize Main Window / Sensors on Startup*:

   <img src="docs/hwinfo_settings.png" width="600" alt="HWiNFO settings">

2. **[LibreHardwareMonitor](https://github.com/LibreHardwareMonitor/LibreHardwareMonitor)** with
   *Options -> Remote Web Server -> Run* (port 8085);
3. **psutil** for CPU load, RAM and network (always).

`TungStat.exe --list` prints every sensor found and which value it feeds. Sensor names are matched by regular
expressions in `pc/sensors.py` (written for AMD Ryzen + NVIDIA with HWiNFO; adjust them for other hardware).
`config.json`: `interval` (seconds), `source` (`auto`, `hwinfo`, `lhm`, `psutil`), `lhm_url`, `bt_port`.

## What you need

* A **high-density Palm OS 5** handheld. Developed and tested on a **Tungsten T3**
  (portrait, landscape and the slider are supported); other 320x320 / 320x480 Palm OS 5 devices should work.
* The **USB cradle or HotSync cable** (or **Bluetooth**, see below).
* **Windows 10 or 11** (64-bit).

## Install

### 1. The Palm app
Copy `TungStat.prc` to the Palm (SD card -> `PALM\Launcher`, then copy it to the handheld with the
Launcher's *Copy* menu, or install it with HotSync **before** step 2).

### 2. The USB driver (once per PC)
Palm OS 5 handhelds use the Palm USB protocol; TungStat.exe talks to it through **WinUSB**.
1. Start TungStat on the Palm and put it in the cradle, so Windows sees the device (USB ID `0830:xxxx`).
2. Run [Zadig](https://zadig.akeo.ie/), *Options -> List All Devices*, pick the Palm handheld,
   choose **WinUSB** and press *Replace Driver* / *Install Driver*.

Note: with WinUSB the Palm Desktop HotSync conduit no longer sees the handheld over USB.
To go back, uninstall the device in Device Manager (tick *delete the driver*) and reinstall Palm Desktop.

### 3. The Windows program
Run `TungStat.exe` (from the Releases page, or build it - see below). It sits in the tray:
right-click for the status, the log, the settings file and **Start with Windows**.
Start TungStat on the Palm and it connects within a couple of seconds.

`TungStat.exe --console` runs without the tray and prints the log.

### Bluetooth (experimental, not yet tested on hardware)
On the Palm, tap **USB** in the app's footer to switch it to Bluetooth (it becomes a serial-port server).
Pair the Palm with the PC, add an *outgoing* COM port for it (Bluetooth settings -> More Bluetooth options ->
COM Ports) and put that port into `config.json` as `"bt_port": "COM5"`.

## Files on the PC
* Settings: `%APPDATA%\TungStat\config.json` (tray menu -> *Settings*)
* Log: `%LOCALAPPDATA%\TungStat\tungstat.log`

## Build from source

**Palm app** (Linux or WSL): needs [prc-tools-remix](https://github.com/jichu4n/prc-tools-remix),
`pilrc` and the Palm OS SDK 5r4 (`palm-os-sdk`).
```
cd palm
make SDK=/path/to/palm-os-sdk/sdk-5r4/include
```
The fonts and icons in `palm/` are pre-rendered 4-bit bitmaps (`font_*.dat`, `*_assets.h`).

**Windows program** (Python 3.9+):
```
cd pc
pip install -r requirements.txt
python tungstat.py --console        # run from source
build_exe.bat                       # -> pc\dist\TungStat.exe
```

## How it works
The Palm app opens the cradle's USB port with the Serial Manager, using its creator code (`PCdb`)
as the port's function, so the PC program finds its own app among the Palm's USB ports
(`GetExtConnectionInfo`) and claims it with libusb. Packets are `A5 5A <type> <body>`;
see the top of `pc/tungstat.py` and `pc/palmlink.py`. The Palm draws everything itself into a 16-bit offscreen
window and copies it to the screen.

Sister projects: [**TungStat**](https://github.com/Master0fOrion/TungStat) (PC monitor), [**TungSign**](https://github.com/Master0fOrion/TungSign) (signature pad), [**HotTap**](https://github.com/Master0fOrion/HotTap) (macro pad).
Each runs on its own; they can be installed side by side.

## License
MIT - see `LICENSE`. Palm, Tungsten and HotSync are trademarks of their respective owners;
this project is not affiliated with them. `slider_armlet.dat` is built from palmOne's SDK sample code.
