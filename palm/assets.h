/* ??????? tools/gen_assets.py ? ?? ??????? ?????? */
#ifndef ASSETS_H
#define ASSETS_H
#define C_BG 0x3A4D
#define C_PANEL 0x7454
#define C_TRACK 0x5332
#define C_DIM 0xCE9B
#define C_TXT 0xF7BF
#define C_CPU_C 0xFE60
#define C_GPU_C 0xA737
#define C_RAM_C 0xB67F
#define C_PWR_C 0xFF10
#define C_WARN 0xFC10
#define L_BG 0xF79E
#define L_PANEL 0xFFFF
#define L_TRACK 0xE75D
#define L_DIM 0xA557
#define L_TXT 0x10C5
#define L_CPU_C 0xF5C0
#define L_GPU_C 0x1E70
#define L_RAM_C 0x3D3E
#define L_PWR_C 0xEE20
#define L_WARN 0xF1C7
static const UInt16 heat565[101] = {0x9f54,0x9f54,0x9f54,0x9f54,0x9f54,0x9f54,0x9f54,0x9f54,0x9f54,0x9f54,0x9f54,0x9f54,0x9f54,0x9f54,0x9f54,0x9f54,0x9f54,0x9f54,0x9f54,0x9f54,0x9f54,0x9f54,0x9f54,0x9f54,0x9f54,0x9f54,0x9f54,0x9f54,0x9f54,0x9f54,0x9f54,0xa754,0xa754,0xaf54,0xaf54,0xb754,0xb754,0xbf54,0xbf54,0xc754,0xc754,0xcf54,0xcf54,0xcf54,0xd754,0xd754,0xdf54,0xdf54,0xdf54,0xe754,0xe754,0xe754,0xef54,0xef54,0xf754,0xf754,0xf754,0xf754,0xff54,0xff54,0xff50,0xff50,0xff30,0xff30,0xff10,0xfef0,0xfef0,0xfed0,0xfeb0,0xfeb0,0xfe90,0xfe70,0xfe70,0xfe50,0xfe30,0xfe30,0xfe10,0xfdf0,0xfdd0,0xfdb0,0xfd90,0xfd90,0xfd70,0xfd50,0xfd30,0xfd10,0xfcf0,0xfc90,0xfc10,0xfbb0,0xfb50,0xfb50,0xfb50,0xfb50,0xfb50,0xfb50,0xfb50,0xfb50,0xfb50,0xfb50,0xfb50};
/* F38: bahnschrift 38px, ?????? 39, ??????? '0123456789.-%:' */
#define F38_H 39
static const char F38_chars[] = "0123456789.-%:";
static const UInt16 F38_off[] = {0,429,702,1092,1482,1911,2340,2730,3120,3549,3939,4134,4485,4992};
static const UInt8 F38_w[] = {21,13,20,20,22,21,20,19,21,20,9,18,26,9};
#define F38_RES 38   /* ?????? 'Font' 38, 5187 ???? */
/* F22: bahnschrift 22px, ?????? 23, ??????? '0123456789.-%: ABCDEFGHIJKLMNOPQRSTUVWXYZ' */
#define F22_H 23
static const char F22_chars[] = "0123456789.-%: ABCDEFGHIJKLMNOPQRSTUVWXYZ";
static const UInt16 F22_off[] = {0,138,230,368,506,667,805,943,1081,1219,1357,1426,1564,1748,1817,1886,2047,2208,2369,2530,2691,2829,2990,3174,3243,3381,3542,3703,3910,4094,4255,4416,4577,4738,4899,5037,5198,5359,5589,5727,5865};
static const UInt8 F22_w[] = {12,7,11,12,13,12,11,11,12,11,5,11,15,5,6,14,14,14,14,13,12,14,15,6,11,14,13,17,15,14,14,14,14,14,11,14,13,19,12,11,12};
#define F22_RES 22   /* ?????? 'Font' 22, 6003 ???? */
/* F14: bahnschrift 14px, ?????? 15, ??????? ' !"#$%&\'()*+,-./0123456789:;<=>?@ABCDEFGHIJKLMNOPQRSTUVWXYZ[\\]^_`abcdefghijklmnopqrstuvwxyz{|}~\x7f' */
#define F14_H 15
#define F14_FIRST 32
#define F14_N 96
static const UInt16 F14_off[] = {0,30,60,105,180,240,315,390,405,450,495,540,600,630,690,720,765,825,870,930,990,1050,1110,1170,1230,1290,1350,1380,1410,1455,1500,1545,1590,1680,1755,1830,1905,1980,2040,2100,2175,2250,2280,2340,2415,2475,2565,2640,2715,2790,2865,2940,3015,3075,3150,3210,3300,3360,3420,3480,3510,3555,3585,3645,3690,3720,3780,3840,3900,3960,4020,4050,4110,4170,4200,4230,4290,4320,4410,4470,4530,4590,4650,4695,4755,4800,4860,4920,5010,5070,5130,5190,5235,5265,5310,5370};
static const UInt8 F14_w[] = {4,4,5,9,8,10,9,2,5,5,6,7,3,7,3,5,8,5,7,7,8,8,7,7,8,7,3,3,6,6,6,6,12,9,9,9,9,8,8,9,10,4,7,9,8,11,10,9,9,9,9,9,7,9,8,12,8,7,8,4,5,4,7,6,4,7,8,7,8,8,4,8,8,4,4,7,4,12,8,8,8,8,6,7,5,8,7,11,7,7,7,5,4,5,7,5};
#define F14_RES 14   /* ?????? 'Font' 14, 5415 ???? */
#endif
