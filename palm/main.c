/*
 * Shared core of TungStat, TungSign and HotTap for Palm OS 5 (developed on a Tungsten T3, 320x480).
 *
 * Opens the cradle's USB port through the Serial Manager with function = the app's creator, so the PC
 * program sees it (byte-reversed) in the Palm USB vendor request 0x04 and claims only its own app.
 * Bluetooth: a virtual serial (SPP) server named after the app.
 * Everything is drawn into a 16-bit offscreen window (render.c) and copied to the screen.
 *
 * Packets start with A5 5A <type>; numbers are big-endian.
 *   PC -> Palm  'P'                          - request: the Palm answers with 'H'
 *   Palm -> PC  'H' ver le w(2) h(2)         - app ready: ver = app type, le = 1 if the framebuffer is
 *                                              little-endian, w/h = visible native area
 *               'D' len text                 - debug text for the PC log
 * App-specific packets are described in render.c (TungStat), sign.c (TungSign) and hottap.c (HotTap).
 */
#include <PalmOS.h>
#include <SerialMgr.h>
#include <PenInputMgr.h>
#include <VFSMgr.h>
#include <BtCommVdrv.h>
#include <PceNativeCall.h>
#include <DLServer.h>


#ifndef vchrNavChange
#define vchrNavChange   0x0309      /* palmOne 5-way */
#endif

#define appCreator      'PCdb'
#define APP_NAME        "TungStat"
#define APP_VER         0x01
#define MainForm        1000
#define SignForm        1100
#define SCR_W           gScrW       /* offscreen: 320x480, landscape 480x320 */
#define SCR_H           gScrH
#define prefCreator     appCreator
#define RX_BUF_SIZE     16384
#define PKT_TIMEOUT     50          /* ticks to wait for a byte inside a packet */

static Int16      gScrW = 320, gScrH = 480, gDispW = 320;   /* offscreen and visible part (native) */
static Boolean    gLand;               /* landscape */
static UInt16     gPort;
static Boolean    gOpen;
static UInt32     gNextTry;
static WinHandle  gOff;
static UInt8     *gBits;
static UInt16     gRowBytes;
static Boolean    gLE;
static Boolean    gPins;
static UInt8     *gSrmBuf;
static RectangleType gDirty;
static Boolean    gHasDirty;
static Err        gLastErr;
static UInt16     gStatW = 320, gStatH = 480, gStatDepth;
static UInt32     gScrDepth;
static UInt16     gDispH = 480;      /* visible height (native), without the status bar */
static Boolean    gSigning;            /* the signature form is open: do not draw stats frames */
static UInt16     gPenW = 1, gInk, gLine = 1;   /* signature pen: width 0-2, ink 0-1, guide line */

static void SendDiag(void);
static char gDiag[160];

/* ---------- receive ---------- */
static UInt8  rb[2048];
static UInt16 rbPos, rbLen;

static Boolean Fill(Int32 timeout)
{
    UInt32 avail = 0, n;
    Err e;

    SrmReceiveCheck(gPort, &avail);
    if (avail == 0) {
        if (timeout == 0) return false;
        e = SrmReceiveWait(gPort, 1, timeout);
        if (e) {
            if (e == serErrLineErr) SrmClearErr(gPort);
            return false;
        }
        SrmReceiveCheck(gPort, &avail);
        if (avail == 0) return false;
    }
    if (avail > sizeof(rb)) avail = sizeof(rb);
    n = SrmReceive(gPort, rb, avail, 0, &e);
    if (e == serErrLineErr) SrmClearErr(gPort);
    rbPos = 0;
    rbLen = (UInt16)n;
    return n > 0;
}

/* -1 on timeout */
static Int16 GetB(Int32 timeout)
{
    if (rbPos >= rbLen && !Fill(timeout)) return -1;
    return rb[rbPos++];
}

static Boolean GetW(UInt16 *w)
{
    Int16 a = GetB(PKT_TIMEOUT), b;
    if (a < 0) return false;
    b = GetB(PKT_TIMEOUT);
    if (b < 0) return false;
    *w = ((UInt16)a << 8) | (UInt16)b;
    return true;
}

/* ---------- send ---------- */
static void Send(const UInt8 *p, UInt16 n)
{
    Err e;
    if (!gOpen) return;
    SrmSend(gPort, (void *)p, n, &e);
    if (e) SrmClearErr(gPort);
}

static void SendHello(void)
{
    UInt8 p[9];
    p[0] = 0xA5; p[1] = 0x5A; p[2] = 'H'; p[3] = APP_VER; p[4] = gLE ? 1 : 0;
    p[5] = gDispW >> 8; p[6] = gDispW & 0xFF; p[7] = gDispH >> 8; p[8] = gDispH & 0xFF;
    Send(p, 9);
}

/* ---------- screen ---------- */
static void StatusText(const char *s)
{
    RectangleType r;
    UInt16 old;
    if (gSigning) return;
    old = WinSetCoordinateSystem(kCoordinatesStandard);
    RctSetRectangle(&r, 0, 0, 160, 24);
    WinEraseRectangle(&r, 0);
    WinDrawChars(APP_NAME, StrLen(APP_NAME), 2, 1);
    WinDrawChars(s, StrLen(s), 2, 12);
    WinSetCoordinateSystem(old);
}

static Boolean gGotFrame;

static void RenderSplash(const char *msg);
static Boolean gUseBt;

static void ShowState(void)
{
    char buf[64];
    const char *tr = gUseBt ? "Bluetooth" : "USB";
    if (gGotFrame) return;
    if (gOff == NULL) {
        StrPrintF(buf, "no offscreen %ux%ux%u scr %lu err %x", gStatW, gStatH, gStatDepth, gScrDepth, gLastErr);
        StatusText(buf);
        return;
    }
    if (gOpen) StrPrintF(buf, "%s: waiting for PC", tr);
    else StrPrintF(buf, "%s: not connected (err %x), retrying", tr, gLastErr);
    RenderSplash(buf);
}

static void AddDirty(Int16 x, Int16 y, Int16 w, Int16 h)
{
    if (!gHasDirty) {
        RctSetRectangle(&gDirty, x, y, w, h);
        gHasDirty = true;
    } else {
        Int16 x2 = gDirty.topLeft.x + gDirty.extent.x, y2 = gDirty.topLeft.y + gDirty.extent.y;
        if (x < gDirty.topLeft.x) gDirty.topLeft.x = x;
        if (y < gDirty.topLeft.y) gDirty.topLeft.y = y;
        if (x + w > x2) x2 = x + w;
        if (y + h > y2) y2 = y + h;
        gDirty.extent.x = x2 - gDirty.topLeft.x;
        gDirty.extent.y = y2 - gDirty.topLeft.y;
    }
}

static void Present(void)
{
    UInt16 old;
    if (!gHasDirty || gOff == NULL || gSigning) return;
    old = WinSetCoordinateSystem(kCoordinatesNative);
    WinCopyRectangle(gOff, WinGetDisplayWindow(), &gDirty,
                     gDirty.topLeft.x, gDirty.topLeft.y, winPaint);
    WinSetCoordinateSystem(old);
    gHasDirty = false;
}

#include "render.c"

/* Handle everything received; at most ~0.3 s so the UI stays responsive. */
static void PumpSerial(void)
{
    UInt32 until = TimGetTicks() + 30;
    Int16 c;

    if (!gOpen) return;
    while (TimGetTicks() < until) {
        c = GetB(0);
        if (c < 0) break;
        if (c != 0xA5) continue;
        c = GetB(PKT_TIMEOUT);
        if (c != 0x5A) continue;
        c = GetB(PKT_TIMEOUT);
        switch (c) {
        case 'P':
            SendHello();
            SendDiag();
            break;
        case 'S':
            RecvStats();
            break;
        default:
            break;
        }
    }
}

/* ---------- USB ---------- */
static void OpenPort(void)
{
    SrmOpenConfigType cfg;
    Err e;

    MemSet(&cfg, sizeof(cfg), 0);
    if (gUseBt) {
        /* SPP server: wait for the PC to connect (the Palm shows its own waiting dialog with Cancel) */
        BtVdOpenParams bp;
        MemSet(&bp, sizeof(bp), 0);
        bp.role = btVdServer;
        bp.u.server.uuid.size = btLibUuidSize16;
        bp.u.server.uuid.UUID[0] = 0x11;
        bp.u.server.uuid.UUID[1] = 0x01;
        bp.u.server.name = APP_NAME;
        cfg.drvrDataP = (MemPtr)&bp;
        cfg.drvrDataSize = sizeof(bp);
        e = SrmExtOpen(sysFileCVirtRfComm, &cfg, sizeof(cfg), &gPort);
    } else {
        cfg.function = appCreator;
        e = SrmExtOpen(serPortCradleUSBPort, &cfg, sizeof(cfg), &gPort);
    }
    gLastErr = e;
    if (e == errNone) {
        gOpen = true;
        if (gSrmBuf) SrmSetReceiveBuffer(gPort, gSrmBuf, RX_BUF_SIZE);
        rbPos = rbLen = 0;
        SendHello();
    }
    ShowState();
}

static void ClosePort(void)
{
    if (!gOpen) return;
    SrmSetReceiveBuffer(gPort, NULL, 0);
    SrmClose(gPort);
    gOpen = false;
}

static void ToggleTransport(void)
{
    ClosePort();
    gUseBt = !gUseBt;
    gNextTry = 0;
    gFull = true;
    if (gNative) RenderNative();
}

/* ---------- offscreen 320x480 ---------- */
static void CreateOffscreen(void)
{
    Err e;
    BitmapType *bmp;
    Coord w, h;
    UInt16 old;
    RGBColorType rgb;

    /* 16-bit screen: the offscreen format follows the screen depth */
    gScrDepth = 16;
    WinScreenMode(winScreenModeSet, NULL, NULL, &gScrDepth, NULL);
    WinScreenMode(winScreenModeGet, NULL, NULL, &gScrDepth, NULL);

    old = WinSetCoordinateSystem(kCoordinatesNative);
    gOff = WinCreateOffscreenWindow(SCR_W, SCR_H, nativeFormat, &e);
    gLastErr = e;
    if (gOff) {
        bmp = WinGetBitmap(gOff);
        BmpGetDimensions(bmp, &w, &h, &gRowBytes);
        gStatW = w; gStatH = h; gStatDepth = BmpGetBitDepth(bmp);
        if (w != SCR_W || h != SCR_H || BmpGetBitDepth(bmp) != 16) {
            WinDeleteWindow(gOff, false);
            gOff = NULL;
        } else {
            WinHandle prev;
            gBits = (UInt8 *)BmpGetBits(bmp);
            /* byte order: write 0xF800 (red if big-endian) and read the colour back */
            gBits[0] = 0xF8; gBits[1] = 0x00;
            prev = WinSetDrawWindow(gOff);
            WinGetPixelRGB(0, 0, &rgb);
            WinSetDrawWindow(prev);
            gLE = (rgb.r < 128);
            gBits[0] = gBits[1] = 0;
        }
    }
    WinSetCoordinateSystem(old);
}

/* ---------- DIA ---------- */

/* palmOne PinLib (Active Input Area, T3), from PalmOne/Incs/68k/system/PalmPin.h */
#define pinLibCreatorP1     'pinM'
#define pinP1AreaShow       1
#define pinP1AreaHide       2
#define pinP1AreaFullScreen 4
Err    PinLibOpen(UInt16 refnum)  SYS_TRAP(sysLibTrapOpen);
Err    PinLibClose(UInt16 refnum) SYS_TRAP(sysLibTrapClose);
UInt16 PinGetInputAreaState(UInt16 refnum) SYS_TRAP(sysLibTrapCustom + 17);
Err    PinSetInputAreaState(UInt16 refnum, UInt16 state) SYS_TRAP(sysLibTrapCustom + 18);

static UInt16  gPinRef = sysInvalidRefNum;

/* Visible area from the window size (standard coordinates). Wider than tall = the screen was rotated
 * with the system button: recreate the offscreen as 480x320 (and back to 320x480). */
static void ApplyExtent(Coord w, Coord h)
{
    Boolean land = w > h;
    if (land != gLand || gOff == NULL) {
        gLand = land;
        gScrW = land ? 480 : 320;
        gScrH = land ? 320 : 480;
        if (gOff) { WinDeleteWindow(gOff, false); gOff = NULL; gBits = NULL; }
        CreateOffscreen();
    }
    gDispW = w * 2 > gScrW ? gScrW : w * 2;
    gDispH = h * 2 > gScrH ? gScrH : h * 2;
}
static Boolean gPinLoaded;

static void SetupDIA(FormType *frm)
{
    UInt32 ver = 0;
    Err e1 = 0xFFFF, e2 = 0xFFFF, e3 = 0xFFFF, e4 = 0xFFFF, e5 = 0xFFFF;
    Err lf = 0xFFFF, lo = 0xFFFF, lh = 0xFFFF;
    UInt16 st0 = 0xFFFF, st1 = 0xFFFF;
    Coord w, h;
    Err fe = FtrGet(pinCreator, pinFtrAPIVersion, &ver);

    if (!gPins && gPinRef != sysInvalidRefNum) {          /* the form is opened again */
        PinSetInputAreaState(gPinRef, pinP1AreaFullScreen);
    } else if (gPins) {
        e1 = FrmSetDIAPolicyAttr(frm, frmDIAPolicyCustom);
        e2 = PINSetInputTriggerState(pinInputTriggerDisabled);
        e3 = WinSetConstraintsSize(FrmGetWindowHandle(frm), 160, 240, 240, 160, 160, 160);
        e4 = PINSetInputAreaState(pinInputAreaClosed);
        e5 = StatHide();
    } else {
        lf = SysLibFind("PinLib", &gPinRef);
        if (lf != errNone) {
            lf = SysLibLoad(sysFileTLibrary, pinLibCreatorP1, &gPinRef);
            if (lf == errNone) gPinLoaded = true;
        }
        if (lf == errNone) {
            lo = PinLibOpen(gPinRef);
            if (lo == errNone) {
                st0 = PinGetInputAreaState(gPinRef);
                lh = PinSetInputAreaState(gPinRef, pinP1AreaFullScreen);
                if (lh != errNone)
                    lh = PinSetInputAreaState(gPinRef, pinP1AreaHide);
                st1 = PinGetInputAreaState(gPinRef);
            }
        }
    }
    WinGetDisplayExtent(&w, &h);
    ApplyExtent(w, h);
    StrPrintF(gDiag, "pins fe=%x v=%lx %x %x %x %x %x | pinlib f=%x o=%x set=%x st %u>%u ext=%dx%d",
              fe, ver, e1, e2, e3, e4, e5, lf, lo, lh, st0, st1, w, h);
}

static void ReleaseDIA(void)
{
    if (gPinRef == sysInvalidRefNum) return;
    PinSetInputAreaState(gPinRef, pinP1AreaShow);
    PinLibClose(gPinRef);
    if (gPinLoaded) SysLibRemove(gPinRef);
    gPinRef = sysInvalidRefNum;
}
static void SendDiag(void)
{
    UInt8 p[4];
    UInt16 n = StrLen(gDiag);
    p[0] = 0xA5; p[1] = 0x5A; p[2] = 'D'; p[3] = (UInt8)n;
    Send(p, 4);
    Send((UInt8 *)gDiag, n);
}
static void ResizeForm(FormType *frm);

/* T3 slider: closed shows 320x320, open 320x448. When the height changes, hide the input area again
 * (it comes back when the slider opens), relayout and tell the PC. */
/* 0 - slider open, 1 - closed, else no slider/error (ARMlet from the palmOne StatusBar sample) */
static Int32 SliderState(void)
{
    MemHandle h = DmGetResource('ARMC', 1);
    UInt32 *act;
    Int32 r = -1;
    if (!h) return -1;
    act = MemPtrNew(sizeof(UInt32));
    if (act) {
        *act = 0x04000000UL;          /* Swap32(4): action 4 = slider position */
        r = (Int32)PceNativeCall((NativeFuncType *)MemHandleLock(h), act);
        MemHandleUnlock(h);
        MemPtrFree(act);
    }
    DmReleaseResource(h);
    return r;
}

static void CheckDisplay(void)
{
    static UInt32 nextSlider;
    static Int32 lastSl = -2;
    static UInt16 lastSt = 0xFFFF;
    Coord w, h;
    UInt16 nh;
    FormType *frm;
    /* every 0.3 s: the slider is open but the input area is shown - hide it */
    if (gPinRef != sysInvalidRefNum && TimGetTicks() >= nextSlider) {
        Int32 sl = SliderState();
        UInt16 st = PinGetInputAreaState(gPinRef);
        nextSlider = TimGetTicks() + SysTicksPerSecond() * 3 / 10;
        if (sl == 0 && st != pinP1AreaFullScreen) {
            PinSetInputAreaState(gPinRef, pinP1AreaFullScreen);
            st = PinGetInputAreaState(gPinRef);
        }
        if (sl != lastSl || st != lastSt) {
            Coord dw, dh;
            WinGetDisplayExtent(&dw, &dh);
            StrPrintF(gDiag, "slider %ld, input area %u, ext %dx%d", sl, st, dw, dh);
            SendDiag();
            lastSl = sl;
            lastSt = st;
        }
    }
    WinGetDisplayExtent(&w, &h);
    if (w * 2 == gDispW && h * 2 == gDispH) return;
    if (h * 2 > 320 && gPinRef != sysInvalidRefNum) {
        PinSetInputAreaState(gPinRef, pinP1AreaFullScreen);
        WinGetDisplayExtent(&w, &h);
    }
    nh = gLand;
    ApplyExtent(w, h);
    StrPrintF(gDiag, "display %dx%d %s", gDispW, gDispH, gLand ? "landscape" : "portrait");
    SendDiag();
    frm = FrmGetActiveForm();
    if (frm) ResizeForm(frm);
    gFull = true;
    if (gSigning) { if (frm) FrmUpdateForm(SignForm, frmRedrawUpdateCode); }
    else if (gNative) RenderNative();
    else if (frm) FrmUpdateForm(MainForm, frmRedrawUpdateCode);
    if (gOpen) SendHello();
}

static void ResizeForm(FormType *frm)
{
    RectangleType r;
    Coord w, h;
    WinGetDisplayExtent(&w, &h);
    RctSetRectangle(&r, 0, 0, w, h);
    WinSetBounds(FrmGetWindowHandle(frm), &r);
}

/* launch a sister app (TungSign) by creator */
static void LaunchApp(UInt32 creator)
{
    DmSearchStateType st;
    UInt16 card;
    LocalID id;
    if (DmGetNextDatabaseByTypeCreator(true, &st, sysFileTApplication, creator, true, &card, &id) == errNone && id)
        SysUIAppSwitch(card, id, sysAppLaunchCmdNormalLaunch, NULL);
}

static void Redraw(FormType *frm)
{
    UInt16 old;
    RectangleType r;
    ResizeForm(frm);
    FrmDrawForm(frm);
    if (gOff) {
        old = WinSetCoordinateSystem(kCoordinatesNative);
        RctSetRectangle(&r, 0, 0, SCR_W, SCR_H);
        WinCopyRectangle(gOff, WinGetDisplayWindow(), &r, 0, 0, winPaint);
        WinSetCoordinateSystem(old);
    }
    ShowState();
}

static Boolean MainHandler(EventType *e)
{
    FormType *frm = FrmGetActiveForm();
    switch (e->eType) {
    case frmOpenEvent:
        SetupDIA(frm);
        Redraw(frm);
        if (!gNative) SplashIntro();
        return true;
    case frmUpdateEvent:
        Redraw(frm);
        return true;
    case winDisplayChangedEvent:
        CheckDisplay();
        Redraw(frm);
        return true;
    case penDownEvent: {
        Int16 x = e->screenX * 2, y = e->screenY * 2;   /* standard -> native */
        StatPen(x, y);
        return true;
    }
    default:
        return false;
    }
}

static Boolean AppHandleEvent(EventType *e)
{
    if (e->eType == frmLoadEvent) {
        UInt16 id = e->data.frmLoad.formID;
        FormType *frm = FrmInitForm(id);
        FrmSetActiveForm(frm);
        FrmSetEventHandler(frm, MainHandler);
        return true;
    }
    return false;
}

/* the T3 5-way sends 0x0503 (the SDK's vchrNavChange is 0x0309); keyCode low byte: 04 left, 08 right, 10 center */
#define IS_NAV(c) ((c) == vchrNavChange || (c) == 0x0503)

/* Keys handled by the app */
static Boolean HandleKey(EventType *e)
{
    WChar c;
    if (e->eType != keyDownEvent) return false;
    c = e->data.keyDown.chr;
    /* application buttons are left to the system (they launch the assigned apps, e.g. TungSign) */
    if (c == vchrPageUp || c == vchrPageDown ||
        IS_NAV(c) || c == vchrRockerUp || c == vchrRockerDown ||
        c == vchrRockerLeft || c == vchrRockerRight || c == vchrRockerCenter ||
        c == chrLeftArrow || c == chrRightArrow || c == chrLineFeed || c == chrCarriageReturn) {
        UInt16 kc = e->data.keyDown.keyCode;
        /* 5-way: left/up = previous page, right/down = next page */
        if (!(e->data.keyDown.modifiers & autoRepeatKeyMask)) {
            if (c == vchrPageUp || c == vchrRockerUp || c == vchrRockerLeft || c == chrLeftArrow ||
                (IS_NAV(c) && (kc & 0x0004)))
                NativePage(-1);
            else if (c == vchrPageDown || c == vchrRockerDown || c == vchrRockerRight || c == chrRightArrow ||
                     (IS_NAV(c) && (kc & 0x0008)))
                NativePage(1);
            else if (c == vchrRockerCenter || c == chrLineFeed || c == chrCarriageReturn ||
                     (IS_NAV(c) && (kc & 0x0010)))
                ToggleTheme();
        }
        return true;
    }
    return false;
}

static void EventLoop(void)
{
    EventType e;
    Err err;
    do {
        EvtGetEvent(&e, 2);
        if (e.eType == nilEvent) {
            if (!gOpen && TimGetTicks() >= gNextTry) {
                OpenPort();
                gNextTry = TimGetTicks() + (gUseBt ? 15 : 2) * SysTicksPerSecond();
            }
            CheckDisplay();
            SplashTick();
            PumpSerial();
            continue;
        }
        if (HandleKey(&e)) continue;
        if (SysHandleEvent(&e)) continue;
        if (MenuHandleEvent(0, &e, &err)) continue;
        if (AppHandleEvent(&e)) continue;
        FrmDispatchEvent(&e);
        PumpSerial();
    } while (e.eType != appStopEvent);
}

static Err AppStart(void)
{
    UInt32 ver;
    gPins = (FtrGet(pinCreator, pinFtrAPIVersion, &ver) == errNone);
    if (FtrGet(sysFtrCreator, sysFtrNumWinVersion, &ver) != errNone || ver < 4)
        return 1;
    gSrmBuf = MemPtrNew(RX_BUF_SIZE + 32);
    CreateOffscreen();
    FontsInit();
    PrefsLoad();
    gNextTry = 0;
    return errNone;
}

static void AppStop(void)
{
    FrmCloseAllForms();
    ClosePort();
    if (gOff) WinDeleteWindow(gOff, false);
    WinScreenMode(winScreenModeSetToDefaults, NULL, NULL, NULL, NULL);
    if (gSrmBuf) MemPtrFree(gSrmBuf);
    ReleaseDIA();
    FontsFree();
    PrefsSave();
    if (gPins) {
        PINSetInputTriggerState(pinInputTriggerEnabled);
        PINSetInputAreaState(pinInputAreaUser);
    }
}

UInt32 PilotMain(UInt16 cmd, MemPtr cmdPBP, UInt16 launchFlags)
{
    if (cmd == sysAppLaunchCmdNormalLaunch) {
        if (AppStart() != errNone) {
            FrmAlert(1001);
            return 0;
        }
        FrmGotoForm(MainForm);
        EventLoop();
        AppStop();
    }
    return 0;
}
