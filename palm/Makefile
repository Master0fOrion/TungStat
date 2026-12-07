# TungStat for Palm OS 5. Needs prc-tools (m68k-palmos-gcc), pilrc and the Palm OS SDK 5r4.
# Linux / WSL:  make            (SDK path: make SDK=/path/to/sdk-5r4/include)
SDK    ?= /opt/palmdev/palm-os-sdk/sdk-5r4/include
INCS   = -I$(SDK) -I$(SDK)/Core -I$(SDK)/Core/System -I$(SDK)/Core/UI -I$(SDK)/Core/Hardware \
         -I$(SDK)/Dynamic -I$(SDK)/Libraries -I$(SDK)/Libraries/PalmOSGlue -I$(SDK)/Extensions \
         -I$(SDK)/Extensions/ExpansionMgr -I$(SDK)/Extensions/Bluetooth
CC     = m68k-palmos-gcc
CFLAGS = -O2 -Wall $(INCS)

tungstat.prc: tungstat res.stamp
	build-prc -n TungStat -c PCdb -o $@ tungstat res/*.bin

tungstat: main.c render.c assets.h hot_assets.h
	$(CC) $(CFLAGS) -o $@ main.c

res.stamp: tungstat.rcp slider_armlet.dat font_F14.dat font_B17.dat font_R17.dat font_B24.dat icon.bmp
	rm -rf res && mkdir res
	pilrc -q -I . tungstat.rcp res
	touch $@

clean:
	rm -rf tungstat tungstat.prc res res.stamp
