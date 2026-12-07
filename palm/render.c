/* render.c - drawing on the Palm in the Palm OS 5.2 style. Included from main.c.
 * Draws into gBits (offscreen, RGB565, byte order gLE), a whole frame, then Present().
 * Screen: blue "TungStat" tab and "Page" popup trigger on top, bars/lists/graphs, page buttons and USB/BT below.
 * Portrait and landscape (rotated with the system button) use the same blocks in different layouts.
 * PC -> Palm  'S' n (id(1) value*10 int32)*n - sensor values (TungStat). */
#include "assets.h"
#include "hot_assets.h"

/* metric ids - same order as METRIC_IDS in the PC program (tungstat.py) */
enum { M_CPU, M_CPUT, M_CLK, M_PWR, M_VCORE, M_SOC, M_IOD, M_DIMM, M_GPU, M_GPUT,
       M_GCLK, M_GPWR, M_RAM, M_FAN, M_NETD, M_NETU,
       M_C0, M_DIET = M_C0 + 8, M_CPWR, M_SPWR, M_FCLK, M_UCLK, M_DRR, M_DRW,
       M_GMJT, M_GMEM, M_GVOLT, M_GFAN, M_VRAM, M_GMCL, M_GVRP,
       M_D1, M_FAN0 = M_D1 + 12, M_FAN1, M_FAN3, M_CHIP, M_COUNT };
static Int32 gVal[M_COUNT];         /* value * 10 (VCORE/SOC/GPU voltage in mV) */
static Boolean gNative;             /* at least one 'S' packet arrived */
static UInt16 gTheme;               /* kept in the prefs for compatibility, unused */

typedef struct { UInt8 h, first, n; const UInt16 *off; const UInt8 *w, *data; const char *chars; } Font;
static Font fBig = {F38_H, 0, 0, F38_off, F38_w, NULL, F38_chars};
static Font fMid = {F22_H, 0, 0, F22_off, F22_w, NULL, F22_chars};
static Font fSmall = {F14_H, F14_FIRST, F14_N, F14_off, F14_w, NULL, NULL};
static Font fB17 = {B17_H, B17_FIRST, B17_N, B17_off, B17_w, NULL, NULL};
static Font fR17 = {R17_H, R17_FIRST, R17_N, R17_off, R17_w, NULL, NULL};
static Font fB24 = {B24_H, B24_FIRST, B24_N, B24_off, B24_w, NULL, NULL};
#define NFONT 6
static MemHandle gFontH[NFONT];

/* glyphs live in 'Font' resources (68k globals are limited to 32 KB); a missing resource just disables that font */
static Boolean FontsInit(void)
{
    static const UInt16 ids[NFONT] = {F38_RES, F22_RES, F14_RES, B17_RES, R17_RES, B24_RES};
    Font *f[NFONT];
    Int16 i;
    f[0] = &fBig; f[1] = &fMid; f[2] = &fSmall; f[3] = &fB17; f[4] = &fR17; f[5] = &fB24;
    for (i = 0; i < NFONT; i++) {
        gFontH[i] = DmGetResource('Font', ids[i]);
        if (gFontH[i]) f[i]->data = (const UInt8 *)MemHandleLock(gFontH[i]);
    }
    return true;
}

static void FontsFree(void)
{
    Int16 i;
    for (i = 0; i < NFONT; i++)
        if (gFontH[i]) { MemHandleUnlock(gFontH[i]); DmReleaseResource(gFontH[i]); gFontH[i] = NULL; }
}

/* ---------- pixels ---------- */
static void Put(UInt8 *p, UInt16 c)
{
    if (gLE) { p[0] = (UInt8)c; p[1] = c >> 8; }
    else     { p[0] = c >> 8; p[1] = (UInt8)c; }
}

static UInt16 Get(const UInt8 *p)
{
    return gLE ? (p[0] | (p[1] << 8)) : ((p[0] << 8) | p[1]);
}

static UInt16 Mix(UInt16 bg, UInt16 fg, UInt16 a /* 0..15 */)
{
    UInt16 r = ((bg >> 11) * (15 - a) + (fg >> 11) * a) / 15;
    UInt16 g = (((bg >> 5) & 63) * (15 - a) + ((fg >> 5) & 63) * a) / 15;
    UInt16 b = ((bg & 31) * (15 - a) + (fg & 31) * a) / 15;
    return (r << 11) | (g << 5) | b;
}

static void Rect(Int16 x, Int16 y, Int16 w, Int16 h, UInt16 c)
{
    Int16 i, j;
    UInt8 hi, lo;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > SCR_W) w = SCR_W - x;
    if (y + h > SCR_H) h = SCR_H - y;
    if (w <= 0 || h <= 0) return;
    hi = gLE ? (UInt8)c : c >> 8;
    lo = gLE ? c >> 8 : (UInt8)c;
    for (j = 0; j < h; j++) {
        UInt8 *p = gBits + (UInt32)(y + j) * gRowBytes + x * 2;
        i = 0;
        if (((UInt32)p & 2) && w) { *p++ = hi; *p++ = lo; i++; }
        {
            UInt32 *q = (UInt32 *)p, v2 = ((UInt32)hi << 24) | ((UInt32)lo << 16) | ((UInt32)hi << 8) | lo;
            for (; i + 1 < w; i += 2) *q++ = v2;
            p = (UInt8 *)q;
        }
        if (i < w) { *p++ = hi; *p++ = lo; }
    }
}

/* rounded rectangle: corners of radius r cut along a circle */
static void RFill(Int16 x, Int16 y, Int16 w, Int16 h, Int16 r, UInt16 c)
{
    Int16 j, d;
    if (r * 2 > h) r = h / 2;
    for (j = 0; j < h; j++) {
        Int16 dy = (j < r) ? r - j : (j >= h - r ? j - (h - r - 1) : 0);
        d = 0;
        if (dy) {   /* d = r - sqrt(r^2 - dy^2) */
            Int16 s = r;
            while (s > 0 && s * s > r * r - dy * dy) s--;
            d = r - s;
        }
        Rect(x + d, y + j, w - 2 * d, 1, c);
    }
}

/* ---------- text ---------- */
static Int16 GlyphIdx(const Font *f, char ch)
{
    Int16 i;
    if (ch == '\xb0') ch = 0x7f;                     /* ° */
    if (!f->chars) return (ch >= f->first && ch < f->first + f->n) ? ch - f->first : -1;
    for (i = 0; f->chars[i]; i++) if (f->chars[i] == ch) return i;
    return -1;
}

static Int16 TextW(const Font *f, const char *s)
{
    Int16 w = 0, g;
    for (; *s; s++) if ((g = GlyphIdx(f, *s)) >= 0) w += f->w[g];
    return w;
}

/* align: 0 - left at x, 1 - centered, 2 - right; returns the width */
static Int16 Text(const Font *f, Int16 x, Int16 y, const char *s, UInt16 c, Int16 align)
{
    Int16 tw = TextW(f, s), g, gx, gy, w, rb;
    if (!f->data) return tw;
    if (align == 1) x -= tw / 2; else if (align == 2) x -= tw;
    for (; *s; s++) {
        if ((g = GlyphIdx(f, *s)) < 0) continue;
        w = f->w[g];
        rb = (w + 1) / 2;
        for (gy = 0; gy < f->h; gy++) {
            const UInt8 *src = f->data + f->off[g] + gy * rb;
            Int16 py = y + gy;
            UInt8 *row;
            if (py < 0 || py >= SCR_H) continue;
            row = gBits + (UInt32)py * gRowBytes;
            for (gx = 0; gx < w; gx++) {
                UInt16 a = (gx & 1) ? (src[gx >> 1] & 15) : (src[gx >> 1] >> 4);
                Int16 px = x + gx;
                if (!a || px < 0 || px >= SCR_W) continue;
                Put(row + px * 2, a == 15 ? c : Mix(Get(row + px * 2), c, a));
            }
        }
        x += w;
    }
    return tw;
}

static void Fmt(char *buf, Int32 v10, Int16 dec)   /* v10 = value*10 */
{
    Int32 a = v10 < 0 ? -v10 : v10;
    if (dec) StrPrintF(buf, "%s%ld.%ld", v10 < 0 ? "-" : "", a / 10, a % 10);
    else StrPrintF(buf, "%s%ld", v10 < 0 ? "-" : "", (a + 5) / 10);
}

static void LaunchApp(UInt32 creator);
static void ToggleTransport(void);

/* ---------- 60 s history for the graphs ---------- */
#define HIST_N 60
enum { H_CPUT, H_GPUT, H_PWR, H_RAM, H_COUNT };
static const UInt8 histId[H_COUNT] = {M_CPUT, M_GPUT, M_PWR, M_RAM};
static Int16 gHist[H_COUNT][HIST_N];
static UInt16 gHistLen, gHistPos;      /* gHistPos - where the next value goes */
static UInt16 gPage;                    /* 0 overview, 1 CPU, 2 GPU, 3 history, 4 disks/fans */
#define PAGES 5
static Boolean gFull = true, gPopup;
static const char *kPageName[PAGES] = {"Overview", "CPU", "GPU", "History", "Disks"};
static const char *kSeg[PAGES] = {"All", "CPU", "GPU", "Hist", "Disk"};

static void HistPush(void)
{
    Int16 i;
    for (i = 0; i < H_COUNT; i++) gHist[i][gHistPos] = (Int16)gVal[histId[i]];
    gHistPos = (gHistPos + 1) % HIST_N;
    if (gHistLen < HIST_N) gHistLen++;
}

static Int16 HistAt(Int16 h, Int16 k)        /* k-th history point, 0 = oldest */
{
    return gHist[h][(gHistPos + HIST_N - gHistLen + k) % HIST_N];
}

/* filled graph: lo/hi in units*10 */
static void Spark(Int16 x0, Int16 y0, Int16 x1, Int16 y1, Int16 h, Int32 lo, Int32 hi, UInt16 col, UInt16 under)
{
    Int16 x, w = x1 - x0, hh = y1 - y0, prev = -1;
    UInt16 shade = Mix(under, col, 4);
    if (gHistLen < 2 || w <= 0) return;
    for (x = 0; x <= w; x++) {
        Int32 pos = (Int32)x * (gHistLen - 1) * 256 / w;     /* interpolated, 1/256 steps */
        Int16 k = (Int16)(pos >> 8), fr = (Int16)(pos & 255);
        Int32 v = HistAt(h, k);
        Int16 y, a, b;
        if (k + 1 < (Int16)gHistLen) v += ((Int32)(HistAt(h, k + 1) - v) * fr) >> 8;
        if (v < lo) v = lo;
        if (v > hi) v = hi;
        y = y1 - (Int16)((v - lo) * hh / (hi - lo));
        Rect(x0 + x, y, 1, y1 - y, shade);
        if (prev < 0) prev = y;
        a = prev < y ? prev : y;
        b = prev < y ? y : prev;
        Rect(x0 + x, a - 1, 1, b - a + 2, col);
        prev = y;
    }
}

/* ---------- Palm OS 5.2-style widgets ---------- */
#define TOP 34
static Int16 gRowH = 26;
static Int16 Bottom(void) { return gDispH - 38; }

static void DownTri(Int16 x, Int16 y, UInt16 c)    /* v 13x7 */
{
    Int16 j;
    for (j = 0; j < 7; j++) Rect(x + j, y + j, 13 - 2 * j, 1, c);
}

static void UpTri(Int16 x, Int16 y, UInt16 c)      /* ^ 13x7 */
{
    Int16 j;
    for (j = 0; j < 7; j++) Rect(x + 6 - j, y + j, 2 * j + 1, 1, c);
}

static Int16 TabW(void) { return TextW(&fB17, "TungStat") + 18; }

static void PHeader(const char *page)
{
    Int16 tw = TabW(), x;
    Rect(0, 0, gDispW, gDispH, H_BG);
    RFill(0, 2, tw, 26, 6, H_BLUE);
    Rect(0, 15, tw, 13, H_BLUE);
    Rect(0, 26, gDispW, 2, H_BLUE);
    Text(&fB17, 8, 15 - B17_H / 2, "TungStat", H_WHITE, 0);
    if (!page) return;
    x = gDispW - 6 - TextW(&fB17, page);
    DownTri(x - 18, 11, H_TXT);
    Text(&fB17, x, 14 - B17_H / 2, page, H_TXT, 0);
}

/* bottom row: page push buttons and the transport (USB/BT) */
static Int16 SegW(void) { return (gDispW - 74) / PAGES; }

static void PFooter(void)
{
    Int16 y = gDispH - 31, i, sw = SegW();
    Rect(0, y - 5, gDispW, 1, H_GRID);
    for (i = 0; i < PAGES; i++) {
        Int16 x = 4 + i * sw;
        Boolean sel = gNative && i == gPage;
        Rect(x, y, sw + 1, 27, H_TXT);
        Rect(x + 1, y + 1, sw - 1, 25, sel ? H_BLUE : H_WHITE);
        Text(&fR17, x + sw / 2, y + 14 - R17_H / 2, kSeg[i], sel ? H_WHITE : H_TXT, 1);
    }
    Text(&fB17, gDispW - 6, y + 14 - B17_H / 2, gUseBt ? "BT" : "USB", gOpen ? H_GRN : H_GRY, 2);
}

static void PDots(Int16 x0, Int16 x1, Int16 y)
{
    for (; x0 < x1; x0 += 4) Rect(x0, y, 2, 1, H_GRY);
}

/* bar like the system gauges: frame, light highlight on top */
static void PBar(Int16 x, Int16 y, Int16 w, Int32 v, Int32 max, UInt16 col)
{
    Int16 h = 14, fw;
    if (w < 20) return;
    if (v < 0) v = 0;
    if (v > max) v = max;
    fw = (Int16)((Int32)w * v / max);
    RFill(x, y, w, h, 7, H_TRKB);
    RFill(x + 1, y + 1, w - 2, h - 2, 6, H_TRK);
    if (fw >= h) {
        RFill(x, y, fw, h, 7, col);
        RFill(x + 3, y + 2, fw - 6, 5, 2, Mix(col, H_WHITE, 7));
    }
}

/* row: bold label, bar, value on the right */
static Int16 PRow(Int16 x, Int16 y, Int16 w, const char *lab, Int32 v, Int32 max, UInt16 col, const char *val)
{
    if (y + gRowH > Bottom()) return y;
    Text(&fB17, x + 6, y + (gRowH - B17_H) / 2, lab, H_TXT, 0);
    PBar(x + 74, y + (gRowH - 14) / 2, w - 74 - 88, v, max, col);
    Text(&fR17, x + w - 4, y + (gRowH - R17_H) / 2, val, H_TXT, 2);
    return y + gRowH;
}

/* list row: "Package:   71.4 W" */
static Int16 PItem(Int16 x, Int16 y, Int16 w, const char *lab, const char *val)
{
    if (y + gRowH > Bottom()) return y;
    Text(&fB17, x + 6, y + (gRowH - B17_H) / 2, lab, H_TXT, 0);
    Text(&fR17, x + w - 4, y + (gRowH - R17_H) / 2, val, H_TXT, 2);
    return y + gRowH;
}

static Int16 PTitle(Int16 x, Int16 y, Int16 w, const char *name, UInt16 col, const char *sub)
{
    if (y + 30 > Bottom()) return y;
    Text(&fB24, x + 6, y, name, col, 0);
    if (sub) Text(&fSmall, x + w - 4, y + 10, sub, H_GRY, 2);
    return y + 32;
}

/* ---------- formatting ---------- */
static char *U(char *b, Int32 v, Int16 dec, const char *unit)
{
    if (dec == 3) StrPrintF(b, "%ld.%03ld", v / 1000, v % 1000);
    else Fmt(b, v, dec);
    StrCat(b, unit);
    return b;
}

static char *Two(char *b, Int32 a, Int32 c, Int16 dec, const char *unit)   /* "61 / 58 °C" */
{
    char t[12];
    Fmt(b, a, dec);
    StrCat(b, " / ");
    Fmt(t, c, dec);
    StrCat(b, t);
    StrCat(b, unit);
    return b;
}

static char *GHz(char *b, Int32 v)               /* MHz*10 -> "5.2 GHz" */
{
    StrPrintF(b, "%ld.%ld GHz", v / 10000, (v / 1000) % 10);
    return b;
}

#define DEG " \xb0" "C"

/* ---------- blocks ---------- */
static Int16 BlockCpu(Int16 x, Int16 y, Int16 w, Boolean small)
{
    char b[20];
    y = PTitle(x, y, w, "CPU", H_CPUB, U(b, gVal[M_CLK], 0, " MHz"));
    y = PRow(x, y, w, "Load", gVal[M_CPU], 1000, H_CPUB, U(b, gVal[M_CPU], 0, " %"));
    y = PRow(x, y, w, "Temp", gVal[M_CPUT], 1000, H_ORG, U(b, gVal[M_CPUT], 0, DEG));
    if (!small) y = PRow(x, y, w, "Clock", gVal[M_CLK], 57000, H_CPUB, GHz(b, gVal[M_CLK]));
    return PRow(x, y, w, "Power", gVal[M_PWR], 1600, H_CPUB, U(b, gVal[M_PWR], 0, " W"));
}

static Int16 BlockGpu(Int16 x, Int16 y, Int16 w, Boolean small)
{
    char b[20];
    y = PTitle(x, y, w, "GPU", H_GPUG, U(b, gVal[M_GCLK], 0, " MHz"));
    y = PRow(x, y, w, "Load", gVal[M_GPU], 1000, H_GPUG, U(b, gVal[M_GPU], 0, " %"));
    y = PRow(x, y, w, "Temp", gVal[M_GPUT], 1000, H_ORG, U(b, gVal[M_GPUT], 0, DEG));
    if (!small) y = PRow(x, y, w, "VRAM", gVal[M_GVRP], 1000, H_GPUG, U(b, gVal[M_VRAM] / 1024, 1, " GB"));
    return PRow(x, y, w, "Power", gVal[M_GPWR], 3000, H_GPUG, U(b, gVal[M_GPWR], 0, " W"));
}

/* network: "Net   down 1234  up 56 KB/s" */
static Int16 NetRow(Int16 x, Int16 y, Int16 w)
{
    char b[12];
    Int16 vx = x + w - 4, ty = y + (gRowH - R17_H) / 2;
    if (y + gRowH > Bottom()) return y;
    Text(&fB17, x + 6, y + (gRowH - B17_H) / 2, "Net", H_TXT, 0);
    vx -= Text(&fR17, vx, ty, U(b, gVal[M_NETU], 0, " KB/s"), H_TXT, 2) + 18;
    UpTri(vx + 2, y + gRowH / 2 - 4, H_CPUB);
    vx -= 12 + Text(&fR17, vx - 6, ty, U(b, gVal[M_NETD], 0, ""), H_TXT, 2);
    DownTri(vx - 12, y + gRowH / 2 - 3, H_GPUG);
    return y + gRowH;
}

static Int16 MiscRows(Int16 x, Int16 y, Int16 w)
{
    char b[16];
    y = PRow(x, y, w, "RAM", gVal[M_RAM], 1000, H_PUR, U(b, gVal[M_RAM], 0, " %"));
    y = NetRow(x, y, w);
    return PItem(x, y, w, "Fan", U(b, gVal[M_FAN], 0, " rpm"));
}

static Int16 CoreRows(Int16 x, Int16 y, Int16 w)
{
    char b[8];
    Int16 i;
    if (y + gRowH > Bottom()) return y;
    Text(&fB17, x + 6, y + 2, "Core", H_TXT, 0);
    Text(&fB17, x + w - 4, y + 2, "Load", H_TXT, 2);
    Rect(x, y + gRowH - 2, w, 1, H_TXT);
    y += gRowH + 2;
    for (i = 0; i < 8; i++) {
        Int16 rh = gRowH - 4;
        if (y + rh > Bottom()) break;
        StrPrintF(b, "%d", i);
        Text(&fR17, x + 14, y + (rh - R17_H) / 2, b, H_TXT, 0);
        PBar(x + 40, y + (rh - 14) / 2, w - 40 - 66, gVal[M_C0 + i], 1000, H_CPUB);
        Text(&fR17, x + w - 4, y + (rh - R17_H) / 2, U(b, gVal[M_C0 + i], 0, "%"), H_TXT, 2);
        y += rh;
    }
    return y;
}

static Int16 CpuList(Int16 x, Int16 y, Int16 w)
{
    char b[24];
    y = PItem(x, y, w, "Tctl / Die:", Two(b, gVal[M_CPUT], gVal[M_DIET], 0, DEG));
    y = PItem(x, y, w, "Package:", U(b, gVal[M_PWR], 1, " W"));
    y = PItem(x, y, w, "Core / SoC:", Two(b, gVal[M_CPWR], gVal[M_SPWR], 1, " W"));
    y = PItem(x, y, w, "Vcore:", U(b, gVal[M_VCORE], 3, " V"));
    y = PItem(x, y, w, "FCLK / UCLK:", Two(b, gVal[M_FCLK], gVal[M_UCLK], 0, ""));
    y = PItem(x, y, w, "DRAM R / W:", Two(b, gVal[M_DRR], gVal[M_DRW], 0, " GB/s"));
    return PItem(x, y, w, "IOD / DIMM:", Two(b, gVal[M_IOD], gVal[M_DIMM], 0, DEG));
}

static Int16 GpuRows(Int16 x, Int16 y, Int16 w)
{
    char b[20];
    y = PTitle(x, y, w, "GPU", H_GPUG, U(b, gVal[M_GCLK], 0, " MHz"));
    y = PRow(x, y, w, "Load", gVal[M_GPU], 1000, H_GPUG, U(b, gVal[M_GPU], 0, " %"));
    y = PRow(x, y, w, "Mem", gVal[M_GMCL], 1000, H_GPUG, U(b, gVal[M_GMCL], 0, " %"));
    return PRow(x, y, w, "VRAM", gVal[M_GVRP], 1000, H_PUR, U(b, gVal[M_VRAM] / 1024, 1, " GB"));
}

static Int16 GpuList(Int16 x, Int16 y, Int16 w)
{
    char b[24];
    y = PItem(x, y, w, "Temp / Mem J:", Two(b, gVal[M_GPUT], gVal[M_GMJT], 0, DEG));
    y = PItem(x, y, w, "Clock / Mem:", Two(b, gVal[M_GCLK], gVal[M_GMEM], 0, ""));
    y = PItem(x, y, w, "Power:", U(b, gVal[M_GPWR], 0, " W"));
    y = PItem(x, y, w, "Voltage:", U(b, gVal[M_GVOLT], 3, " V"));
    return PItem(x, y, w, "Fan:", U(b, gVal[M_GFAN], 0, " rpm"));
}

/* graph: title and current value, white field with a dotted grid */
static void PChart(Int16 x, Int16 y, Int16 w, Int16 h, Int16 k)
{
    static const char *lab[H_COUNT] = {"CPU temp", "GPU temp", "CPU power", "RAM load"};
    static const char *unit[H_COUNT] = {DEG, DEG, " W", " %"};
    static const Int16 lo[H_COUNT] = {300, 200, 0, 0}, hi[H_COUNT] = {950, 900, 1600, 1000};
    UInt16 col = k == 0 ? H_CPUB : k == 1 ? H_GPUG : k == 2 ? H_ORG : H_PUR;
    Int16 t = y + 24, b = y + h - 4, gy;
    char v[16];
    if (h < 60 || b > Bottom() + 4) return;
    Text(&fB17, x + 4, y + 1, lab[k], H_TXT, 0);
    Text(&fB17, x + w - 4, y + 1, U(v, gVal[histId[k]], 0, unit[k]), col, 2);
    Rect(x + 2, t, w - 4, b - t, H_CHT);
    Rect(x + 3, t + 1, w - 6, b - t - 2, H_WHITE);
    for (gy = t + 18; gy < b - 4; gy += 18) PDots(x + 4, x + w - 4, gy);
    Spark(x + 3, t + 4, x + w - 4, b - 2, k, lo[k], hi[k], col, H_WHITE);
}

static Int16 DriveRows(Int16 x, Int16 y, Int16 w)
{
    Int16 i;
    char lab[4], v[32], t[12], r[8], wr[8];
    for (i = 0; i < 3; i++) {
        Int16 b = M_D1 + i * 4;
        Int32 L = gVal[b];
        if (L <= 32 || L > 126) continue;
        lab[0] = (char)L; lab[1] = ':'; lab[2] = 0;
        if (gVal[b + 1] > 0) U(t, gVal[b + 1], 0, DEG); else StrCopy(t, "--");
        Fmt(r, gVal[b + 2], 1);
        Fmt(wr, gVal[b + 3], 1);
        StrPrintF(v, "%s   R %s  W %s", t, r, wr);
        y = PItem(x, y, w, lab, v);
    }
    return y;
}

static Int16 FanRows(Int16 x, Int16 y, Int16 w)
{
    char b[16];
    y = PItem(x, y, w, "Fan 0:", U(b, gVal[M_FAN0], 0, " rpm"));
    y = PItem(x, y, w, "Fan 1:", U(b, gVal[M_FAN1], 0, " rpm"));
    y = PItem(x, y, w, "Fan 3:", U(b, gVal[M_FAN3], 0, " rpm"));
    y = PItem(x, y, w, "GPU fan:", U(b, gVal[M_GFAN], 0, " rpm"));
    y = PItem(x, y, w, "Chipset:", U(b, gVal[M_CHIP], 0, DEG));
    return PItem(x, y, w, "DIMM:", U(b, gVal[M_DIMM], 0, DEG));
}

/* ---------- pages: one column in portrait, two in landscape ---------- */
static void PageOverview(void)
{
    Int16 y, W = gDispW, c = W / 2;
    Boolean small = gDispH < 400 && !gLand;
    if (gLand) {
        char b[12];
        BlockCpu(0, TOP, c - 6, false);
        y = BlockGpu(c + 6, TOP, c - 6, false);
        Rect(c, TOP + 4, 1, y - TOP - 8, H_GRID);
        PDots(0, W, y + 4);
        y += 10;
        PRow(0, y, c - 6, "RAM", gVal[M_RAM], 1000, H_PUR, U(b, gVal[M_RAM], 0, " %"));
        NetRow(c + 6, y, c - 6);
        return;
    }
    y = BlockCpu(0, TOP, W, small);
    PDots(0, W, y + 3);
    y = BlockGpu(0, y + 8, W, small);
    PDots(0, W, y + 3);
    MiscRows(0, y + 8, W);
}

static void PageCpu(void)
{
    Int16 y, c = gDispW / 2;
    if (gLand) {
        CoreRows(0, TOP, c - 6);
        Rect(c, TOP + 4, 1, Bottom() - TOP - 8, H_GRID);
        CpuList(c + 6, TOP, c - 6);
        return;
    }
    y = CoreRows(0, TOP, gDispW);
    PDots(0, gDispW, y + 3);
    CpuList(0, y + 8, gDispW);
}

static void PageGpu(void)
{
    Int16 y, c = gDispW / 2;
    if (gLand) {
        y = GpuRows(0, TOP, c - 6);
        PChart(0, y + 4, c - 6, Bottom() - y - 4, H_GPUT);
        Rect(c, TOP + 4, 1, Bottom() - TOP - 8, H_GRID);
        GpuList(c + 6, TOP + 6, c - 6);
        return;
    }
    y = GpuRows(0, TOP, gDispW);
    PDots(0, gDispW, y + 3);
    y = GpuList(0, y + 8, gDispW);
    PChart(0, y + 4, gDispW, Bottom() - y - 4, H_GPUT);
}

static void PageHistory(void)
{
    Int16 i, n, ch;
    if (gLand) {
        Int16 cw = gDispW / 2, h = (Bottom() - TOP) / 2;
        for (i = 0; i < H_COUNT; i++) PChart((i % 2) * cw, TOP + (i / 2) * h, cw, h, i);
        return;
    }
    n = gDispH >= 400 ? 4 : 2;
    ch = (Bottom() - TOP) / n;
    for (i = 0; i < n; i++) PChart(0, TOP + i * ch, gDispW, ch, i);
}

static void PageDisks(void)
{
    Int16 y, c = gDispW / 2;
    if (gLand) {
        y = DriveRows(0, TOP, c - 6);
        PDots(0, c - 6, y + 3);
        MiscRows(0, y + 8, c - 6);
        Rect(c, TOP + 4, 1, Bottom() - TOP - 8, H_GRID);
        FanRows(c + 6, TOP, c - 6);
        return;
    }
    y = DriveRows(0, TOP, gDispW);
    PDots(0, gDispW, y + 3);
    y = MiscRows(0, y + 8, gDispW);
    PDots(0, gDispW, y + 3);
    FanRows(0, y + 8, gDispW);
}

/* page list under the page popup trigger */
static void PagePopup(void)
{
    Int16 i, w = 170, x = gDispW - w - 2, y = 28, ih = 28;
    Rect(x, y, w, PAGES * ih + 4, H_BLUE);
    Rect(x + 2, y + 2, w - 4, PAGES * ih, H_WHITE);
    for (i = 0; i < PAGES; i++) {
        Boolean sel = i == gPage;
        if (sel) Rect(x + 2, y + 2 + i * ih, w - 4, ih, H_SEL);
        Text(&fB17, x + 12, y + 2 + i * ih + ih / 2 - B17_H / 2, kPageName[i], sel ? H_WHITE : H_TXT, 0);
    }
}

static UInt32 gRenderTicks, gPresentTicks;

static void RenderNative(void)
{
    UInt32 t0 = TimGetTicks(), t1;
    if (!gBits) return;
    gRowH = (gDispH < 400 && !gLand) ? 22 : 26;
    PHeader(kPageName[gPage]);
    switch (gPage) {
    case 0: PageOverview(); break;
    case 1: PageCpu(); break;
    case 2: PageGpu(); break;
    case 3: PageHistory(); break;
    default: PageDisks(); break;
    }
    PFooter();
    if (gPopup) PagePopup();
    t1 = TimGetTicks();
    AddDirty(0, 0, gDispW, gDispH);
    Present();
    gRenderTicks += t1 - t0;
    gFull = false;
    gPresentTicks += TimGetTicks() - t1;
}

static Boolean NativePage(Int16 step)
{
    if (!gNative) return false;
    gPopup = false;
    gPage = (gPage + PAGES + step) % PAGES;
    RenderNative();
    return true;
}

static void ToggleTheme(void) {}

/* tap: tab = TungSign, page name = page list, bottom = page or USB/BT, elsewhere = next page */
static void StatPen(Int16 x, Int16 y)
{
    if (gPopup) {
        Int16 k = (y - 30) / 28;
        gPopup = false;
        if (x >= gDispW - 172 && y >= 30 && k >= 0 && k < PAGES) gPage = k;
        RenderNative();
        return;
    }
    if (y < 30) {
        if (x < TabW()) LaunchApp('PCsg');
        else if (gNative && x > gDispW - 170) { gPopup = true; RenderNative(); }
        return;
    }
    if (y >= gDispH - 34) {
        if (x >= gDispW - 64) ToggleTransport();
        else if (gNative && (x - 4) / SegW() < PAGES) { gPage = (x - 4) / SegW(); RenderNative(); }
        return;
    }
    NativePage(1);
}

/* Packet 'S': n, then n * (id(1), value int32 BE). Draws and shows a frame. */
static void RecvStats(void)
{
    Int16 n = GetB(PKT_TIMEOUT), i, k, c;
    static UInt16 frames;
    if (n < 0) return;
    for (i = 0; i < n; i++) {
        Int16 id = GetB(PKT_TIMEOUT);
        Int32 v = 0;
        if (id < 0) return;
        for (k = 0; k < 4; k++) {
            if ((c = GetB(PKT_TIMEOUT)) < 0) return;
            v = (v << 8) | (UInt8)c;
        }
        if (id < M_COUNT) gVal[id] = v;
    }
    if (!gBits) return;
    gNative = gGotFrame = true;
    HistPush();
    RenderNative();
    EvtResetAutoOffTimer();
    if (++frames % 10 == 0 || frames == 1) {   /* average of the last frames, ms */
        UInt16 m = frames == 1 ? 1 : 10;
        StrPrintF(gDiag, "frame %u: render %lu ms, present %lu ms (avg of %u)", frames,
                  gRenderTicks * 1000 / SysTicksPerSecond() / m,
                  gPresentTicks * 1000 / SysTicksPerSecond() / m, m);
        SendDiag();
        gRenderTicks = gPresentTicks = 0;
    }
}

/* ---------- splash: until the PC sends data ---------- */
static char gSplashMsg[64];
static UInt16 gSplashPhase;
static UInt32 gSplashNext;

static Int16 SplashY(void) { return gDispH / 2 - 70; }

/* HotSync-style bar: frac 0..100, or a bouncing block (ph >= 0) */
static void SplashBar(Int16 frac, Int16 ph)
{
    Int16 w = 220, x = gDispW / 2 - w / 2, y = SplashY() + 50;
    RFill(x - 2, y - 2, w + 4, 18, 4, H_TRKB);
    RFill(x, y, w, 14, 3, H_TRK);
    if (ph < 0) { if (frac > 3) RFill(x, y, (Int16)((Int32)w * frac / 100), 14, 3, H_BLUE); }
    else {
        Int16 bw = w / 4, p = ph % 20, off = (Int16)((Int32)(w - bw) * (p < 10 ? p : 20 - p) / 10);
        RFill(x + off, y, bw, 14, 3, H_BLUE);
    }
    AddDirty(x - 2, y - 2, w + 4, 18);
}

static void RenderSplash(const char *msg)
{
    Int16 y = SplashY();
    if (msg) { StrNCopy(gSplashMsg, msg, 63); gSplashMsg[63] = 0; }
    if (!gBits) return;
    PHeader(NULL);
    Text(&fB24, gDispW / 2, y, "TungStat", H_BLUE, 1);
    Text(&fSmall, gDispW / 2, y + 30, "PC monitor", H_GRY, 1);
    SplashBar(0, gSplashPhase);
    Text(&fR17, gDispW / 2, y + 78, gSplashMsg, H_TXT, 1);
    if (gDispH >= 400 || gLand) {
        Text(&fSmall, gDispW / 2, y + 112, "Tap TungStat: signature pad (TungSign)", H_GRY, 1);
        Text(&fSmall, gDispW / 2, y + 130, "Tap USB / BT: switch connection", H_GRY, 1);
        Text(&fSmall, gDispW / 2, y + 148, "5-way or tap: pages,  rotate: landscape", H_GRY, 1);
    }
    PFooter();
    AddDirty(0, 0, gDispW, gDispH);
    Present();
}

/* intro: the bar fills quickly */
static void SplashIntro(void)
{
    Int16 i;
    if (!gBits) return;
    for (i = 0; i <= 10; i++) { SplashBar(i * 10, -1); Present(); SysTaskDelay(3); }
    SplashBar(0, -1);
    Present();
}

/* waiting block, ~6 frames a second */
static void SplashTick(void)
{
    if (gGotFrame || !gBits || TimGetTicks() < gSplashNext) return;
    gSplashNext = TimGetTicks() + SysTicksPerSecond() / 6;
    SplashBar(0, ++gSplashPhase);
    Present();
}

/* ---------- prefs: page and signature pen kept between launches ---------- */
typedef struct { UInt16 theme, page, penW, ink, line; } TsPrefs;

static void PrefsLoad(void)
{
    TsPrefs p;
    UInt16 sz = sizeof(p);
    p.penW = 1; p.ink = 0; p.line = 1;
    if (PrefGetAppPreferences(prefCreator, 0, &p, &sz, true) != noPreferenceFound && sz >= 4) {
        gTheme = p.theme;
        gPage = p.page < PAGES ? p.page : 0;
        gPenW = p.penW <= 2 ? p.penW : 1;
        gInk = p.ink ? 1 : 0;
        gLine = p.line ? 1 : 0;
    }
}

static void PrefsSave(void)
{
    TsPrefs p;
    p.theme = gTheme;
    p.page = gPage;
    p.penW = gPenW; p.ink = gInk; p.line = gLine;
    PrefSetAppPreferences(prefCreator, 0, 1, &p, sizeof(p), true);
}
