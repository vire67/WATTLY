// NITE GEAR 0.0.4 - universal mouse management, Native C/Win32, one EXE.
// Evolution of WATTLY/NAQRA: same tested discovery/protocol engine,
// capability-based adapters, honest support levels, no fake controls.
// No account, no ads, no telemetry. Local data only (registry + AppData).
#define WIN32_LEAN_AND_MEAN
#define UNICODE
#define _UNICODE
#include <windows.h>
#include <shellapi.h>
#include <setupapi.h>
#include <devpropdef.h>
#include <string.h>
#include <wchar.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <wininet.h>
#include <psapi.h>
#include <commdlg.h>
#include "decoders.h"
#include "update_logic.h"

#define NG_VERSION L"0.0.4"
#define NG_REPO L"vire67/WATTLY"
#define MAX_DEVICES 32
#define WM_TRAYICON (WM_APP + 1)
#define WM_SCAN_DONE (WM_APP + 11)
#define WM_MOUSE_DONE (WM_APP + 12)
#define WM_UPDATE_DONE (WM_APP + 13)
#define ID_TIMER 2
#define ID_ANIM 3

enum { PROTO_NONE = 0, PROTO_RAZER = 1, PROTO_LOGITECH = 2,
       PROTO_STEELSERIES = 3, PROTO_COMPX = 4, PROTO_ENDGAME = 5,
       PROTO_HYPERX = 6, PROTO_SINOWEALTH = 7, PROTO_KEYCHRON = 8,
       PROTO_HID_BATTERY = 9, PROTO_BLUETOOTH = 10 };
enum { SEC_OVERVIEW, SEC_SENS, SEC_BUTTONS, SEC_LIGHT, SEC_PERF,
       SEC_BATTERY, SEC_PROFILES, SEC_INFO, SEC_SETTINGS, SEC_COUNT };

typedef struct {
    WCHAR name[128], brand[40], pid[8];
    int vid, percent, charging, connected, source; // source: 0 BT 1 BLE 4 USB 5 wired 6 2.4G
    int protocol, devIndex, controlState; // 0 detected 1 battery 2 read 3 write-verified
    int dpi, polling, idleSec, lowThr;
    int stages[5], stageCount, activeStage, stagesFromMouse;
    int hasBackup, bakDpi, bakPolling, bakIdle, bakLowThr, bakStages[5], bakActive;
    int notifiedWarn, notifiedCrit, prevCharging, prevConnected;
    int hasRgb; // known model exposes RGB (control still needs verified protocol)
} Device;

static Device g_dev[MAX_DEVICES];
static int g_count = 0, g_sel = 0, g_section = 0;
static HWND g_hwnd = NULL;
static HINSTANCE g_inst = NULL;
static NOTIFYICONDATAW g_nid;
static HICON g_trayIcon = NULL;
static UINT g_taskbarCreated = 0;
static float g_scale = 1.0f;
static int g_langAr = 1, g_langSetting = 0; // 0 auto 1 ar 2 en
static int g_notify = 1, g_warnThr = 20, g_critThr = 10, g_quietFs = 1;
static int g_refreshSec = 60, g_minTray = 1, g_startMin = 0;
static int g_autoUpdate = 1; // check GitHub at startup (download needs consent)
static int g_reduceMotion = 0, g_preview = 0, g_scanning = 0;
static WCHAR g_status[200] = L"";
static volatile LONG g_scanBusy = 0, g_mouseBusy = 0;
static Device g_fresh[MAX_DEVICES];
static int g_freshN = 0;
static int g_diagHid = 0, g_diagVendor = 0, g_diagBt = 0;
static DWORD g_lastScanTick = 0;

static const WCHAR *tr(const WCHAR *ar, const WCHAR *en) { return g_langAr ? ar : en; }
static int S(int v) { return (int)(v * g_scale + 0.5f); }
static void copyW(WCHAR *dst, size_t cap, const WCHAR *src) {
    if (!src) src = L"";
    wcsncpy(dst, src, cap - 1); dst[cap - 1] = 0;
}
static int containsI(const WCHAR *hay, const WCHAR *needle) {
    size_t hn = wcslen(hay), nn = wcslen(needle);
    if (!nn || nn > hn) return 0;
    for (size_t i = 0; i + nn <= hn; i++)
        if (_wcsnicmp(hay + i, needle, nn) == 0) return 1;
    return 0;
}
static void logEvent(const WCHAR *text);
static void saveSettings(void);
static void saveDeviceState(Device *d);
static Device *selDev(void) {
    return (g_sel >= 0 && g_sel < g_count) ? &g_dev[g_sel] : NULL;
}

// ---------- brand / model database (facts, honest levels) ----------
typedef struct { int vid; const WCHAR *brand; } BrandVid;
static const BrandVid BRAND_VIDS[] = {
    {0x1532,L"Razer"},{0x046D,L"Logitech"},{0x1038,L"SteelSeries"},
    {0x1B1C,L"Corsair"},{0x03F0,L"HyperX"},{0x0951,L"HyperX"},
    {0x0B05,L"ASUS ROG"},{0x1462,L"MSI"},{0x258A,L"Glorious"},
    {0x361D,L"Finalmouse"},{0x3710,L"Pulsar"},{0x3367,L"Endgame Gear"},
    {0x04A5,L"Zowie / BenQ"},{0x2516,L"Cooler Master"},{0x1E7D,L"Roccat"},
    {0x3434,L"Keychron"},{0x24AE,L"Rapoo"},{0x373B,L"ATK / VXE"},
    {0x260D,L"Dareu"},{0x3151,L"MonsGeek / Akko / Ajazz"},
    {0x320F,L"AULA / MCHOSE / VGN"},{0x3554,L"VXE / Ajazz / MCHOSE"},
    {0x248A,L"Ajazz"},{0x249A,L"Ajazz"},{0x363C,L"Ajazz"},{0xA8A5,L"Ajazz"},
    {0x1A2C,L"Attack Shark / Ajazz"},{0x1D57,L"AULA / Attack Shark"},
    {0x04D9,L"Redragon / Holtek"},{0x373E,L"Attack Shark / LAMZU"},
    {0x1915,L"Darmoshark / Ninjutso"},{0x36A7,L"WLmouse"},{0x33E4,L"G-Wolves"},
    {0x3057,L"VAXEE"},{0x5253,L"MCHOSE"},{0x391D,L"VGN"},{0x379A,L"HATOR"},
    {0x3770,L"Hitscan"},{0x093A,L"Ninjutso"},{0x05AC,L"Apple"},
    {0x25A7,L"Compx OEM (Redragon/Ajazz/AULA)"},{0x362D,L"Lemokey / Keychron"},
    {0x2FE5,L"VXE / ATK"},{0x395A,L"ATK"},{0x372E,L"VXE"},{0x3734,L"VXE / ATK"},
    {0x3556,L"ATK / VXE"},{0x3F39,L"ATK"},{0x37B0,L"Zaopin / WLmouse"},
    {0x3730,L"Lamzu"},{0x374A,L"Lamzu"},{0x372F,L"Ninjutso"},{0x391E,L"VGN"},
    {0x3954,L"MCHOSE"},{0x3A60,L"MCHOSE"},{0x0C45,L"Attack Shark / AULA / Delux OEM"},
    {0x1B3F,L"Delux"},{0x249A,L"Delux / Ajazz"},{0x25A2,L"Redragon"},
    {0x320E,L"Redragon / Fantech"},{0x30FA,L"Fantech"},{0x0D8C,L"Fantech / Havit OEM"},
    {0x2A7A,L"Havit"},{0x2583,L"Havit"},{0x1A81,L"Rapoo / Holtek"},
    {0x24A9,L"Rapoo"},{0x320F,L"AULA / MCHOSE / VGN"},{0x2E3C,L"AULA"},
    {0x28DA,L"Machenike"},{0x1A2D,L"Machenike OEM"},{0x3150,L"Akko"},
    {0x3555,L"Akko / MonsGeek"},{0x3837,L"Epomaker"},{0x19F5,L"NuPhy"},
    {0x05AC,L"Apple"},{0x045E,L"Microsoft"},{0x04F2,L"Chicony OEM"},
    {0x17EF,L"Lenovo"},{0x413C,L"Dell"},{0x03F0,L"HP / HyperX"},
    {0x1E71,L"Turtle Beach"},{0x10F5,L"Turtle Beach / Roccat"},
    {0x3537,L"GameSir"},{0x2DC8,L"8BitDo"},{0x2E8A,L"8BitDo"},
    {0x256C,L"Huion / XP-Pen"},{0x27B8,L"Wacom"},{0x056A,L"Wacom"},
    {0x0461,L"Primax OEM"},{0x1C4F,L"SiGma OEM"},{0x04D9,L"Holtek OEM"},
    {0x093A,L"PixArt OEM"},{0x192F,L"Avago OEM"},{0x1BCF,L"Sunplus OEM"},
    {0x1B3F,L"Generalplus OEM"},{0x30B5,L"Keychron OEM"},
    {0,NULL}
};
static const WCHAR *brandFromVid(int vid) {
    for (int i = 0; BRAND_VIDS[i].brand; i++)
        if (BRAND_VIDS[i].vid == vid) return BRAND_VIDS[i].brand;
    return NULL;
}
static const WCHAR *brandFromName(const WCHAR *name) {
    static const struct { const WCHAR *k, *b; } map[] = {
        {L"attack shark",L"Attack Shark"},{L"ajazz",L"Ajazz"},{L"aula",L"AULA"},
        {L"darmoshark",L"Darmoshark"},{L"lamzu",L"Lamzu"},{L"ninjutso",L"Ninjutso"},
        {L"zaopin",L"Zaopin"},{L"mchose",L"MCHOSE"},{L"delux",L"Delux"},
        {L"fantech",L"Fantech"},{L"redragon",L"Redragon"},{L"havit",L"Havit"},
        {L"rapoo",L"Rapoo"},{L"dareu",L"Dareu"},{L"machenike",L"Machenike"},
        {L"keychron",L"Keychron"},{L"steelseries",L"SteelSeries"},
        {L"logitech",L"Logitech"},{L"razer",L"Razer"},{L"corsair",L"Corsair"},
        {L"hyperx",L"HyperX"},{L"glorious",L"Glorious"},{L"finalmouse",L"Finalmouse"},
        {L"pulsar",L"Pulsar"},{L"endgame",L"Endgame Gear"},{L"zowie",L"Zowie / BenQ"},
        {L"cooler master",L"Cooler Master"},{L"roccat",L"Roccat"},
        {L"vgn",L"VGN"},{L"vxe",L"VXE"},{L"atk",L"ATK"},
        {L"akko",L"Akko"},{L"monsgeek",L"MonsGeek"},{L"epomaker",L"Epomaker"},
        {L"nuphy",L"NuPhy"},{L"lemokey",L"Lemokey"},{L"turtle beach",L"Turtle Beach"},
        {L"gamesir",L"GameSir"},{L"8bitdo",L"8BitDo"},{L"g-wolves",L"G-Wolves"},
        {L"vaxee",L"VAXEE"},{L"wlmouse",L"WLmouse"},{L"hator",L"HATOR"},
        {L"microsoft",L"Microsoft"},{L"lenovo",L"Lenovo"},{L"apple",L"Apple"},
        {L"asus",L"ASUS ROG"},{L"msi",L"MSI"},{NULL,NULL}};
    for (int i = 0; map[i].k; i++) if (containsI(name, map[i].k)) return map[i].b;
    return NULL;
}
typedef struct { int vid, pid; const WCHAR *name, *brand; int proto, rgb; } ModelInfo;
static const ModelInfo MODELS[] = {
    {0x1532,0x00DE,L"Razer Viper V3 Pro SE",L"Razer",1,0},
    {0x1532,0x00DF,L"Razer Viper V3 Pro SE",L"Razer",1,0},
    {0x1532,0x00C0,L"Razer Viper V3 Pro",L"Razer",1,0},
    {0x1532,0x00C1,L"Razer Viper V3 Pro",L"Razer",1,0},
    {0x1532,0x00B8,L"Razer Viper V3 HyperSpeed",L"Razer",1,0},
    {0x1532,0x00A5,L"Razer Viper V2 Pro",L"Razer",1,0},
    {0x1532,0x00A6,L"Razer Viper V2 Pro",L"Razer",1,0},
    {0x1532,0x009C,L"Razer DeathAdder V3 Pro",L"Razer",1,0},
    {0x1532,0x009D,L"Razer DeathAdder V3 Pro",L"Razer",1,0},
    {0x1532,0x00B6,L"Razer Basilisk V3 Pro",L"Razer",1,1},
    {0x1532,0x00B7,L"Razer Basilisk V3 Pro",L"Razer",1,1},
    {0x1532,0x00B2,L"Razer Cobra Pro",L"Razer",1,1},
    {0x1532,0x00B3,L"Razer Cobra Pro",L"Razer",1,1},
    {0x1038,0x1838,L"SteelSeries Aerox 3 Wireless",L"SteelSeries",3,1},
    {0x1038,0x183A,L"SteelSeries Aerox 3 Wireless",L"SteelSeries",3,1},
    {0x1038,0x1852,L"SteelSeries Aerox 5 Wireless",L"SteelSeries",3,1},
    {0x1038,0x1854,L"SteelSeries Aerox 5 Wireless",L"SteelSeries",3,1},
    {0x1038,0x1858,L"SteelSeries Aerox 9 Wireless",L"SteelSeries",3,1},
    {0x1038,0x1860,L"SteelSeries Prime Wireless",L"SteelSeries",3,0},
    {0x1038,0x1862,L"SteelSeries Prime Wireless",L"SteelSeries",3,0},
    {0x1038,0x1874,L"SteelSeries Prime Mini Wireless",L"SteelSeries",3,0},
    {0x1B1C,0x2B2A,L"Corsair Sabre v2 Pro",L"Corsair",4,0},
    {0x1B1C,0x2B34,L"Corsair Sabre v2 Pro MG",L"Corsair",4,0},
    {0x03F0,0x028E,L"HyperX Pulsefire Haste Wireless",L"HyperX",6,0},
    {0x03F0,0x048E,L"HyperX Pulsefire Haste Wireless",L"HyperX",6,0},
    {0x03F0,0x0D97,L"HyperX Pulsefire Haste 2 Wireless",L"HyperX",0,0},
    {0x258A,0x2022,L"Glorious Model O Wireless",L"Glorious",7,1},
    {0x258A,0x2023,L"Glorious Model D Wireless",L"Glorious",7,1},
    {0x3554,0xF507,L"Pulsar X2 V2",L"Pulsar",4,0},
    {0x3554,0xF509,L"Pulsar Xlite V3",L"Pulsar",4,0},
    {0x3554,0xF58A,L"VXE Dragonfly R1 Pro",L"VXE",4,0},
    {0x3554,0xF58E,L"VXE R1 Pro Max",L"VXE",4,0},
    {0x373B,0x1272,L"ATK X1 Pro",L"ATK",4,0},
    {0x373B,0x1273,L"ATK X1 Ultimate",L"ATK",4,0},
    {0x3554,0xF50D,L"LAMZU Atlantis V2",L"LAMZU",4,0},
    {0x3554,0xF505,L"VGN Dragonfly 4K",L"VGN",4,0},
    {0x3554,0xF503,L"VGN Dragonfly F1",L"VGN",4,0},
    {0x3554,0xF5D5,L"Redragon M991",L"Redragon",4,1},
    {0x3554,0xF55D,L"Redragon M916 Pro",L"Redragon",4,1},
    {0x3554,0xF527,L"Zaopin Z2 4K",L"Zaopin",4,0},
    {0x3554,0xF567,L"AJAZZ AJ199 4K",L"Ajazz",4,0},
    {0x3554,0xFB44,L"Attack Shark R11 Ultra",L"Attack Shark",4,0},
    {0x3554,0xFB43,L"Attack Shark R11 Ultra",L"Attack Shark",4,0},
    {0x260D,0x1074,L"DAREU A950",L"Dareu",4,1},
    {0x1D57,0xFA60,L"Attack Shark X11 / X3 / X6",L"Attack Shark",0,1},
    {0x1D57,0xFA55,L"Attack Shark X11",L"Attack Shark",0,1},
    {0x3151,0x402D,L"AJAZZ AJ159 Pro / AJ179 Pro",L"Ajazz",0,0},
    {0x3151,0x5007,L"AJAZZ AJ159 APEX",L"Ajazz",0,0},
    {0x1915,0x0723,L"Darmoshark N5 / M3 PRO",L"Darmoshark",0,0},
    {0x3367,0x1961,L"Endgame Gear XM2we",L"Endgame Gear",0,0},
    {0x3367,0x1970,L"Endgame Gear XM2w 4K",L"Endgame Gear",5,0},
    {0x3367,0x1982,L"Endgame Gear XM2w 4K",L"Endgame Gear",5,0},
    {0x361D,0x0100,L"Finalmouse UltralightX",L"Finalmouse",0,0},
    {0x3434,0xD048,L"Keychron M5",L"Keychron",8,0},
    {0x2516,0x0169,L"Cooler Master MM731",L"Cooler Master",0,0},
    {0x0B05,0x1A72,L"ASUS ROG Gladius III Wireless",L"ASUS ROG",0,1},
    {0x0B05,0x1A94,L"ASUS ROG Harpe Ace Aim Lab",L"ASUS ROG",0,0},
    {0x3434,0xD049,L"Keychron M6 8K",L"Keychron",8,0},
    {0x3434,0xD06D,L"Keychron G4",L"Keychron",8,0},
    {0x3434,0xD028,L"Keychron Ultra-Link 8K",L"Keychron",8,0},
    {0x373E,0x001E,L"LAMZU Maya X",L"Lamzu",7,0},
    {0x373E,0x001C,L"LAMZU Maya X",L"Lamzu",7,0},
    {0x25A7,0xFA7C,L"Redragon M913",L"Redragon",4,1},
    {0x25A7,0xFA70,L"AJAZZ AJ199",L"Ajazz",4,0},
    {0x046D,0xC547,L"Logitech G Pro X Superlight 2",L"Logitech",2,0},
    {0x046D,0xC09B,L"Logitech G Pro Wireless",L"Logitech",2,0},
    {0x046D,0x4079,L"Logitech G Pro X Superlight",L"Logitech",2,0},
    {0x046D,0xC539,L"Logitech G502 X Plus",L"Logitech",2,1},
    {0x046D,0xC08B,L"Logitech G502 HERO",L"Logitech",2,1},
    {0x046D,0xC53F,L"Logitech G305",L"Logitech",2,0},
    {0x046D,0x4069,L"Logitech MX Master 3S",L"Logitech",2,0},
    {0x046D,0xB034,L"Logitech MX Master 3S",L"Logitech",2,0},
    {0x1532,0x009A,L"Razer DeathAdder V3 HyperSpeed",L"Razer",1,0},
    {0x1532,0x00B9,L"Razer Basilisk V3 X HyperSpeed",L"Razer",1,1},
    {0x1532,0x0084,L"Razer Naga Pro",L"Razer",1,1},
    {0x1532,0x007B,L"Razer Viper Ultimate",L"Razer",1,1},
    {0x1532,0x007C,L"Razer Viper Ultimate",L"Razer",1,1},
    {0x1B1C,0x1BA8,L"Corsair M65 RGB Ultra Wireless",L"Corsair",0,1},
    {0x1B1C,0x1B83,L"Corsair Dark Core RGB Pro",L"Corsair",0,1},
    {0x0B05,0x1A18,L"ASUS ROG Keris Wireless",L"ASUS ROG",0,1},
    {0x0B05,0x1B0A,L"ASUS ROG Harpe Ace Extreme",L"ASUS ROG",0,0},
    {0x1462,0x1603,L"MSI Clutch GM41 Lightweight Wireless",L"MSI",0,1},
    {0x2516,0x0168,L"Cooler Master MM731",L"Cooler Master",0,0},
    {0x1E7D,0x2E4B,L"Roccat Kone Pro Air",L"Roccat",0,1},
    {0x1E7D,0x2E4E,L"Roccat Kone XP Air",L"Roccat",0,1},
    {0x361D,0x0101,L"Finalmouse UltralightX",L"Finalmouse",0,0},
    {0x3367,0x1964,L"Endgame Gear OP1we",L"Endgame Gear",0,0},
    {0,0,NULL,NULL,0,0}
};
static const ModelInfo *modelInfo(int vid, int pid) {
    for (int i = 0; MODELS[i].name; i++)
        if (MODELS[i].vid == vid && MODELS[i].pid == pid) return &MODELS[i];
    return NULL;
}
static int looksMouse(const WCHAR *name) {
    static const WCHAR *const w[] = {
        L"mouse",L"viper",L"basilisk",L"deathadder",L"cobra",L"naga",
        L"orochi",L"g pro",L"superlight",L"mx master",L"mx anywhere",
        L"g305",L"g502",L"g703",L"g903",L"aerox",L"rival",L"harpe",
        L"keris",L"chakram",L"gladius",L"pulsefire",L"haste",L"model o",
        L"model d",L"ultralight",L"xlite",L"atlantis",L"sora",L"xm1",
        L"xm2",L"mm731",L"kone",L"aj159",L"aj179",L"aj139",L"aj199",
        L"attack shark x",L"darmoshark",L"dragonfly",L"zaopin",L"delux",
        L"fantech",L"havit",L"lamzu",L"ninjutso",L"pulsar",L"finalmouse",
        L"glorious",L"endgame",L"zowie",L"mchose a",L"mchose l7",NULL};
    for (int i = 0; w[i]; i++) if (containsI(name, w[i])) return 1;
    return 0;
}
static int meaningfulName(const WCHAR *n) {
    if (!n[0] || wcslen(n) < 3) return 0;
    static const WCHAR *const bad[] = {
        L"HID-compliant",L"USB Input Device",L"HID Keyboard Device",
        L"Bluetooth HID",L"Generic",NULL};
    for (int i = 0; bad[i]; i++) if (containsI(n, bad[i])) return 0;
    return 1;
}
static Device *addDevice(Device *list, int *count, const WCHAR *name) {
    for (int i = 0; i < *count; i++)
        if (_wcsicmp(list[i].name, name) == 0) return &list[i];
    if (*count >= MAX_DEVICES) return NULL;
    Device *d = &list[(*count)++];
    memset(d, 0, sizeof(*d));
    d->percent = -1; d->charging = -1; d->connected = 1; d->lowThr = -1;
    d->prevCharging = -1; d->prevConnected = -1;
    static const int def[5] = {400,800,1600,3200,6400};
    for (int i = 0; i < 5; i++) d->stages[i] = def[i];
    d->stageCount = 5; d->activeStage = 2;
    copyW(d->name, 128, name[0] ? name : tr(L"ماوس", L"Mouse"));
    const WCHAR *br = brandFromName(d->name);
    if (br) copyW(d->brand, 40, br);
    return d;
}

// ---------- device engine: detection + protocol adapters ----------
// Adapters are capability-based. Battery reads are read-only queries.
// Writes happen only through documented protocols (Razer class commands,
// Logitech HID++ 0x2201) on devices that answered, verified by read-back.
// Unknown devices stay read-only. No firmware, no blind HID writes.
static const GUID HID_GUID =
    {0x4D1E55B2,0xF16F,0x11CF,{0x88,0xCB,0x00,0x11,0x11,0x00,0x00,0x30}};
static const DEVPROPKEY KEY_BATTERY =
    {{0x104EA319,0x6EE2,0x4701,{0xBD,0x47,0x8D,0xDB,0xF4,0x25,0xBB,0xE5}}, 2};
static const DEVPROPKEY KEY_FRIENDLY =
    {{0xA45C254E,0xDF1C,0x4EFD,{0x80,0x20,0x67,0xD1,0x46,0xA8,0x50,0xE0}}, 14};
static const DEVPROPKEY KEY_CONNECTED =
    {{0x83DA6326,0x97A6,0x4088,{0x94,0x53,0xA1,0x92,0x3F,0x57,0x3B,0x29}}, 15};

typedef BOOLEAN (WINAPI *PFN_HidFeature)(HANDLE, PVOID, ULONG);
typedef BOOLEAN (WINAPI *PFN_HidStr)(HANDLE, PVOID, ULONG);
typedef BOOLEAN (WINAPI *PFN_HidPreparsed)(HANDLE, void **);
typedef BOOLEAN (WINAPI *PFN_HidFreePreparsed)(void *);
typedef LONG (WINAPI *PFN_HidCaps)(void *, void *);

static int getPropString(HDEVINFO set, SP_DEVINFO_DATA *data,
                         const DEVPROPKEY *key, WCHAR *out, DWORD cap) {
    DEVPROPTYPE type = 0; DWORD need = 0;
    if (!SetupDiGetDevicePropertyW(set, data, key, &type, (PBYTE)out,
                                   cap * sizeof(WCHAR), &need, 0)) return 0;
    if (type != DEVPROP_TYPE_STRING) return 0;
    out[cap - 1] = 0;
    return out[0] != 0;
}
static int parseVidPid(const WCHAR *path, int *vid, int *pid) {
    const WCHAR *v = NULL, *q = NULL;
    for (const WCHAR *t = path; *t; t++) {
        if (_wcsnicmp(t, L"vid_", 4) == 0) v = t + 4;
        if (_wcsnicmp(t, L"pid_", 4) == 0) q = t + 4;
    }
    if (!v || !q) return 0;
    *vid = (int)wcstoul(v, NULL, 16);
    *pid = (int)wcstoul(q, NULL, 16);
    return *vid != 0;
}
typedef struct { USHORT usage, usagePage, inLen, outLen, featLen; BYTE rest[56]; } HidCaps2;
static int hidCaps2(HMODULE hid, HANDLE h, HidCaps2 *out) {
    PFN_HidPreparsed getP = (PFN_HidPreparsed)GetProcAddress(hid, "HidD_GetPreparsedData");
    PFN_HidFreePreparsed freeP = (PFN_HidFreePreparsed)GetProcAddress(hid, "HidD_FreePreparsedData");
    PFN_HidCaps getCaps = (PFN_HidCaps)GetProcAddress(hid, "HidP_GetCaps");
    if (!getP || !freeP || !getCaps) return 0;
    void *pre = NULL;
    if (!getP(h, &pre) || !pre) return 0;
    memset(out, 0, sizeof(*out));
    LONG st = getCaps(pre, out);
    freeP(pre);
    return st == 0x110000;
}
static int hidExchange(HANDLE h, const BYTE *out, int outLen,
                       BYTE *in, int inCap, int timeoutMs, BYTE want0, int want1) {
    OVERLAPPED ov; memset(&ov, 0, sizeof(ov));
    ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!ov.hEvent) return 0;
    DWORD written = 0;
    if (!WriteFile(h, out, outLen, &written, &ov)) {
        if (GetLastError() != ERROR_IO_PENDING ||
            WaitForSingleObject(ov.hEvent, timeoutMs) != WAIT_OBJECT_0) {
            CancelIo(h); CloseHandle(ov.hEvent); return 0;
        }
        GetOverlappedResult(h, &ov, &written, FALSE);
    }
    DWORD deadline = GetTickCount() + timeoutMs;
    int got = 0;
    while ((int)(deadline - GetTickCount()) > 0) {
        ResetEvent(ov.hEvent);
        DWORD read = 0;
        memset(in, 0, inCap);
        BOOL ok = ReadFile(h, in, inCap, &read, &ov);
        if (!ok && GetLastError() == ERROR_IO_PENDING) {
            if (WaitForSingleObject(ov.hEvent, deadline - GetTickCount()) != WAIT_OBJECT_0) {
                CancelIo(h); break;
            }
            ok = GetOverlappedResult(h, &ov, &read, FALSE);
        }
        if (!ok || read == 0) break;
        if (in[0] == want0 && (want1 < 0 || (read > 1 && in[1] == (BYTE)want1))) {
            got = (int)read; break;
        }
    }
    CloseHandle(ov.hEvent);
    return got;
}
// enumerate HID interfaces; cb returns 1 to stop
typedef int (*HidCb)(const WCHAR *path, HDEVINFO set, SP_DEVINFO_DATA *dev, void *ctx);
static void enumHid(HidCb cb, void *ctx) {
    HDEVINFO set = SetupDiGetClassDevsW(&HID_GUID, NULL, NULL,
                                        DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE) return;
    SP_DEVICE_INTERFACE_DATA iface; iface.cbSize = sizeof(iface);
    for (DWORD i = 0; SetupDiEnumDeviceInterfaces(set, NULL, &HID_GUID, i, &iface); i++) {
        DWORD need = 0;
        SetupDiGetDeviceInterfaceDetailW(set, &iface, NULL, 0, &need, NULL);
        if (need == 0 || need > 8192) continue;
        SP_DEVICE_INTERFACE_DETAIL_DATA_W *detail =
            (SP_DEVICE_INTERFACE_DETAIL_DATA_W *)malloc(need);
        if (!detail) continue;
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        SP_DEVINFO_DATA dev; dev.cbSize = sizeof(dev);
        int stop = 0;
        if (SetupDiGetDeviceInterfaceDetailW(set, &iface, detail, need, NULL, &dev))
            stop = cb(detail->DevicePath, set, &dev, ctx);
        free(detail);
        if (stop) break;
    }
    SetupDiDestroyDeviceInfoList(set);
}

// Bluetooth PnP battery (what Windows Settings shows), mice only
static void scanBluetooth(Device *list, int *count) {
    HDEVINFO set = SetupDiGetClassDevsW(NULL, L"BTHENUM", NULL,
                                        DIGCF_PRESENT | DIGCF_ALLCLASSES);
    if (set == INVALID_HANDLE_VALUE) return;
    SP_DEVINFO_DATA data; data.cbSize = sizeof(data);
    for (DWORD i = 0; SetupDiEnumDeviceInfo(set, i, &data); i++) {
        WCHAR name[128] = L"";
        if (!getPropString(set, &data, &KEY_FRIENDLY, name, 128)) continue;
        if (!looksMouse(name)) continue;
        int percent = -1;
        DEVPROPTYPE type = 0; DWORD need = 0; BYTE buf[8] = {0};
        if (SetupDiGetDevicePropertyW(set, &data, &KEY_BATTERY, &type,
                                      buf, sizeof(buf), &need, 0)) {
            if (type == DEVPROP_TYPE_BYTE) percent = buf[0];
            else if (type == DEVPROP_TYPE_UINT32) percent = (int)*(DWORD *)buf;
            else if (type == DEVPROP_TYPE_INT32) percent = *(int *)buf;
            if (percent > 100) percent = -1;
        }
        int connected = -1;
        DEVPROPTYPE ct = 0; BYTE cb[4] = {0}; DWORD cn = 0;
        if (SetupDiGetDevicePropertyW(set, &data, &KEY_CONNECTED, &ct,
                                      cb, sizeof(cb), &cn, 0) &&
            ct == DEVPROP_TYPE_BOOLEAN)
            connected = cb[0] ? 1 : 0;
        if (percent < 0 && connected != 1) continue;
        Device *d = addDevice(list, count, name);
        if (!d) continue;
        if (percent >= 0) { d->percent = percent; if (d->controlState < 1) d->controlState = 1; }
        d->connected = connected;
        d->source = 0;
        g_diagBt++;
    }
    SetupDiDestroyDeviceInfoList(set);
}

// ----- Razer adapter (OpenRazer-documented 90-byte feature reports) -----
static int razerCmd(HANDLE h, PFN_HidFeature setF, PFN_HidFeature getF,
                    BYTE cls, BYTE id, BYTE dataSize, const BYTE *args, BYTE *respArgs) {
    for (int attempt = 0; attempt < 2; attempt++) {
        BYTE buf[91]; memset(buf, 0, sizeof(buf));
        buf[2] = 0x1f; buf[6] = dataSize; buf[7] = cls; buf[8] = id;
        if (args && dataSize) memcpy(buf + 9, args, dataSize);
        BYTE crc = 0;
        for (int i = 3; i <= 88; i++) crc ^= buf[i];
        buf[89] = crc;
        if (!setF(h, buf, sizeof(buf))) return 0;
        Sleep(150);
        BYTE resp[91]; memset(resp, 0, sizeof(resp));
        if (!getF(h, resp, sizeof(resp))) return 0;
        if (resp[1] == 0x01) { Sleep(150); continue; } // busy
        if (resp[1] != 0x02) return 0;
        if (resp[7] != cls || resp[8] != id) return 0;
        if (respArgs) memcpy(respArgs, resp + 9, 80);
        return 1;
    }
    return 0;
}
typedef struct { HANDLE h; HMODULE hid; PFN_HidFeature setF, getF; } RazerConn;
typedef struct { const WCHAR *pid; RazerConn *c; int found; } RazerOpenCtx;
static int razerOpenCb(const WCHAR *path, HDEVINFO set, SP_DEVINFO_DATA *dev, void *ctx_) {
    (void)set; (void)dev;
    RazerOpenCtx *ctx = (RazerOpenCtx *)ctx_;
    WCHAR needle[32];
    _snwprintf(needle, 32, L"vid_1532&pid_%s", ctx->pid);
    if (!containsI(path, needle)) return 0;
    HANDLE h = CreateFileW(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE)
        h = CreateFileW(path, GENERIC_READ | GENERIC_WRITE,
                        FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    BYTE a[80];
    if (razerCmd(h, ctx->c->setF, ctx->c->getF, 0x07, 0x80, 2, NULL, a)) {
        ctx->c->h = h; ctx->found = 1; return 1;
    }
    CloseHandle(h);
    return 0;
}
static int razerOpen(const WCHAR *pid, RazerConn *c) {
    memset(c, 0, sizeof(*c));
    c->hid = LoadLibraryW(L"hid.dll");
    if (!c->hid) return 0;
    c->setF = (PFN_HidFeature)GetProcAddress(c->hid, "HidD_SetFeature");
    c->getF = (PFN_HidFeature)GetProcAddress(c->hid, "HidD_GetFeature");
    if (!c->setF || !c->getF) { FreeLibrary(c->hid); return 0; }
    RazerOpenCtx ctx = { pid, c, 0 };
    enumHid(razerOpenCb, &ctx);
    if (!ctx.found) FreeLibrary(c->hid);
    return ctx.found;
}
static void razerClose(RazerConn *c) {
    if (c->h) CloseHandle(c->h);
    if (c->hid) FreeLibrary(c->hid);
    memset(c, 0, sizeof(*c));
}
typedef struct { Device *list; int *count; HMODULE hid; PFN_HidFeature setF, getF; } ScanCtx;
static int razerScanCb(const WCHAR *path, HDEVINFO set, SP_DEVINFO_DATA *dev, void *ctx_) {
    ScanCtx *ctx = (ScanCtx *)ctx_;
    int vid = 0, pid = 0;
    if (!parseVidPid(path, &vid, &pid) || vid != 0x1532) return 0;
    const ModelInfo *mi = modelInfo(vid, pid);
    WCHAR friendly[128] = L"Razer Mouse";
    getPropString(set, dev, &KEY_FRIENDLY, friendly, 128);
    const WCHAR *name = mi ? mi->name : friendly;
    if (!mi && !looksMouse(friendly)) return 0;
    HANDLE h = CreateFileW(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE)
        h = CreateFileW(path, GENERIC_READ | GENERIC_WRITE,
                        FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    BYTE a[80];
    int ok = razerCmd(h, ctx->setF, ctx->getF, 0x07, 0x80, 2, NULL, a);
    if (ok) {
        int percent = (a[1] * 100 + 127) / 255;
        Device *d = addDevice(ctx->list, ctx->count, name);
        if (d) {
            d->vid = vid; _snwprintf(d->pid, 8, L"%04x", pid);
            copyW(d->brand, 40, L"Razer");
            d->protocol = PROTO_RAZER; d->percent = percent; d->connected = 1;
            d->hasRgb = mi ? mi->rgb : 0;
            d->source = (pid == 0x00DE || pid == 0x00C0 || pid == 0x00A5 ||
                         pid == 0x009C || pid == 0x00B6 || pid == 0x00B2) ? 5 : 6;
            if (d->controlState < 1) d->controlState = 1;
            if (razerCmd(h, ctx->setF, ctx->getF, 0x07, 0x84, 2, NULL, a))
                d->charging = a[1] ? 1 : 0;
            g_diagVendor++;
        }
    }
    CloseHandle(h);
    return 0;
}
static void scanRazer(Device *list, int *count) {
    HMODULE hid = LoadLibraryW(L"hid.dll");
    if (!hid) return;
    ScanCtx ctx; ctx.list = list; ctx.count = count; ctx.hid = hid;
    ctx.setF = (PFN_HidFeature)GetProcAddress(hid, "HidD_SetFeature");
    ctx.getF = (PFN_HidFeature)GetProcAddress(hid, "HidD_GetFeature");
    if (ctx.setF && ctx.getF) enumHid(razerScanCb, &ctx);
    FreeLibrary(hid);
}

// ----- vendor adapters: Logitech HID++, SteelSeries, Compx, Endgame -----





static int logiRequest(HANDLE h, BYTE devIdx, BYTE featIdx, BYTE func,
                       const BYTE *params, int nParams, BYTE *reply) {
    BYTE out[20]; memset(out, 0, sizeof(out));
    out[0] = 0x11; out[1] = devIdx; out[2] = featIdx;
    out[3] = (BYTE)((func << 4) | 0x0A);
    if (params && nParams) memcpy(out + 4, params, nParams > 16 ? 16 : nParams);
    BYTE in[20];
    int n = hidExchange(h, out, 20, in, sizeof(in), 600, 0x11, devIdx);
    if (n < 4 || in[2] == 0xFF || in[2] != featIdx ||
        (in[3] & 0xF0) != (BYTE)(func << 4)) return 0;
    if (reply) memcpy(reply, in + 4, 16);
    return 1;
}
static int logiFeatureIndex(HANDLE h, BYTE devIdx, int feature) {
    BYTE params[2] = {(BYTE)(feature >> 8), (BYTE)feature};
    BYTE reply[16] = {0};
    if (!logiRequest(h, devIdx, 0x00, 0, params, 2, reply)) return -1;
    return reply[0];
}
static int logiBattery(HANDLE h, BYTE devIdx, int *charging) {
    static const int feats[3] = {0x1004, 0x1000, 0x1001};
    for (int i = 0; i < 3; i++) {
        int idx = logiFeatureIndex(h, devIdx, feats[i]);
        if (idx <= 0) continue;
        BYTE reply[16] = {0};
        if (!logiRequest(h, devIdx, (BYTE)idx, 0, NULL, 0, reply)) continue;
        int pct = decodeLogiBattery(feats[i], reply, charging);
        if (pct >= 0) return pct;
    }
    return -1;
}
static int logiName(HANDLE h, BYTE devIdx, WCHAR *out, int cap) {
    int idx = logiFeatureIndex(h, devIdx, 0x0005);
    if (idx <= 0) return 0;
    BYTE reply[16] = {0};
    if (!logiRequest(h, devIdx, (BYTE)idx, 0, NULL, 0, reply)) return 0;
    int len = reply[0];
    if (len <= 0 || len > 60) return 0;
    int o = 0;
    for (int off = 0; off < len && o < cap - 1; off += 15) {
        BYTE p = (BYTE)off;
        if (!logiRequest(h, devIdx, (BYTE)idx, 1, &p, 1, reply)) break;
        for (int k = 0; k < 15 && off + k < len && o < cap - 1; k++)
            out[o++] = reply[k] ? reply[k] : L' ';
    }
    out[o] = 0;
    return o > 2;
}
static int logiReadDpi(HANDLE h, BYTE devIdx, int featIdx) {
    BYTE sensor = 0, reply[16] = {0};
    if (!logiRequest(h, devIdx, (BYTE)featIdx, 2, &sensor, 1, reply)) return 0;
    return (reply[1] << 8) | reply[2];
}
typedef struct { int vid, pid, page1, page2; HANDLE h; HMODULE hid; } OpenVendorCtx;
static int openVendorCb(const WCHAR *path, HDEVINFO set, SP_DEVINFO_DATA *dev, void *ctx_) {
    (void)set; (void)dev;
    OpenVendorCtx *ctx = (OpenVendorCtx *)ctx_;
    int v = 0, p = 0;
    if (!parseVidPid(path, &v, &p) || v != ctx->vid || p != ctx->pid) return 0;
    HANDLE h = CreateFileW(path, GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    HidCaps2 caps;
    if (hidCaps2(ctx->hid, h, &caps) &&
        (caps.usagePage == ctx->page1 || caps.usagePage == ctx->page2)) {
        ctx->h = h; return 1;
    }
    CloseHandle(h);
    return 0;
}
static HANDLE openVendor(int vid, int pid, int page1, int page2, HMODULE *hidOut) {
    *hidOut = LoadLibraryW(L"hid.dll");
    if (!*hidOut) return INVALID_HANDLE_VALUE;
    OpenVendorCtx ctx = { vid, pid, page1, page2, INVALID_HANDLE_VALUE, *hidOut };
    enumHid(openVendorCb, &ctx);
    if (ctx.h == INVALID_HANDLE_VALUE) FreeLibrary(*hidOut);
    return ctx.h;
}

typedef struct { Device *list; int *count; HMODULE hid; int seenVid[64], seenPid[64], seenIdx[64], nSeen; } VendorCtx;
static int seenBefore(VendorCtx *ctx, int vid, int pid, int idx) {
    for (int i = 0; i < ctx->nSeen; i++)
        if (ctx->seenVid[i] == vid && ctx->seenPid[i] == pid && ctx->seenIdx[i] == idx) return 1;
    if (ctx->nSeen < 64) {
        ctx->seenVid[ctx->nSeen] = vid; ctx->seenPid[ctx->nSeen] = pid;
        ctx->seenIdx[ctx->nSeen] = idx; ctx->nSeen++;
    }
    return 0;
}
static Device *addVendor(VendorCtx *ctx, const WCHAR *name, const WCHAR *brand,
                         int vid, int pid, int pct, int charging, int proto, int devIdx) {
    Device *d = addDevice(ctx->list, ctx->count, name);
    if (!d) return NULL;
    d->vid = vid; _snwprintf(d->pid, 8, L"%04x", pid);
    if (brand) copyW(d->brand, 40, brand);
    d->protocol = proto; d->devIndex = devIdx; d->connected = 1;
    if (pct >= 0) { d->percent = pct; if (d->controlState < 1) d->controlState = 1; }
    if (charging >= 0) d->charging = charging;
    d->source = (proto == PROTO_ENDGAME && pid == 0x1982) ||
                (proto == PROTO_LOGITECH && devIdx == 0xFF) ? 5 : 6;
    const ModelInfo *mi = modelInfo(vid, pid);
    if (mi) d->hasRgb = mi->rgb;
    g_diagVendor++;
    return d;
}

// Read input reports until one matches want0/want1 (or timeout).
static int readInputMatching(HANDLE h, BYTE *in, int inCap, int timeoutMs,
                             int want0, int want1) {
    OVERLAPPED ov; memset(&ov, 0, sizeof(ov));
    ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!ov.hEvent) return 0;
    DWORD deadline = GetTickCount() + timeoutMs;
    int got = 0;
    while ((int)(deadline - GetTickCount()) > 0) {
        ResetEvent(ov.hEvent);
        DWORD read = 0;
        if (!ReadFile(h, in, inCap, &read, &ov)) {
            if (GetLastError() != ERROR_IO_PENDING) break;
            DWORD wait = deadline - GetTickCount();
            if (WaitForSingleObject(ov.hEvent, wait) != WAIT_OBJECT_0) {
                CancelIo(h); break;
            }
            if (!GetOverlappedResult(h, &ov, &read, FALSE)) break;
        }
        if (read >= 2 && in[0] == want0 && (want1 < 0 || in[1] == want1)) {
            got = (int)read; break;
        }
    }
    CloseHandle(ov.hEvent);
    return got;
}
// Compx v2: feature request 0x08, input reply 0x09 (25A7 receivers).
static int compxFeatureQuery(HMODULE hid, HANDLE h, BYTE cmd, BYTE *in, int inCap) {
    PFN_HidFeature setF = (PFN_HidFeature)GetProcAddress(hid, "HidD_SetFeature");
    if (!setF) return 0;
    BYTE out[17]; memset(out, 0, sizeof(out));
    out[0] = 0x08; out[1] = cmd; out[16] = compxChecksum(out, 17);
    if (!setF(h, out, sizeof(out))) return 0;
    return readInputMatching(h, in, inCap, 600, 0x09, cmd);
}
// Sinowealth family battery: feature ..02 02 00 83, poll for A1/A2 reply.
static int sinowealthBattery(HMODULE hid, HANDLE h, int *charging) {
    PFN_HidFeature setF = (PFN_HidFeature)GetProcAddress(hid, "HidD_SetFeature");
    PFN_HidFeature getF = (PFN_HidFeature)GetProcAddress(hid, "HidD_GetFeature");
    if (!setF || !getF) return -1;
    BYTE req[65]; memset(req, 0, sizeof(req));
    req[3] = 0x02; req[4] = 0x02; req[6] = 0x83;
    if (!setF(h, req, sizeof(req))) return -1;
    for (int i = 0; i < 6; i++) {
        Sleep(60);
        BYTE buf[65]; memset(buf, 0, sizeof(buf));
        if (!getF(h, buf, sizeof(buf))) return -1;
        int pct = -1, chg = -1;
        if (decodeSinowealthBattery(buf, sizeof(buf), &pct, &chg)) {
            *charging = chg; return pct;
        }
    }
    return -1;
}
static int vidInList(int vid, const int *list) {
    for (int i = 0; list[i]; i++) if (list[i] == vid) return 1;
    return 0;
}
static int vendorScanCb(const WCHAR *path, HDEVINFO set, SP_DEVINFO_DATA *dev, void *ctx_) {
    VendorCtx *ctx = (VendorCtx *)ctx_;
    int vid = 0, pid = 0;
    if (!parseVidPid(path, &vid, &pid)) return 0;
    const ModelInfo *mi = modelInfo(vid, pid);
    int isLogi = vid == 0x046D;
    int isSteel = vid == 0x1038 && mi && mi->proto == PROTO_STEELSERIES;
    static const int compxVids[] = {0x3554,0x373B,0x3710,0x391D,0x379A,0x25A7,
        0x320F,0x260D,0x1A2C,0x0C45,0x248A,0x249A,0x363C,0xA8A5,0x2FE5,0x395A,
        0x372E,0x3734,0x3556,0x3F39,0x3954,0x3A60,0x391E,0x25A2,0x320E,0x30FA,
        0x2E3C,0x1D57,0x5253,0};
    int isCompx = (mi && mi->proto == PROTO_COMPX) ||
        (vidInList(vid, compxVids) && pid != 0xFA09);
    int isEndgame = vid == 0x3367 && mi && mi->proto == PROTO_ENDGAME;
    int isHyperX = vid == 0x03F0 && (pid == 0x028E || pid == 0x048E);
    static const int sinoVids[] = {0x258A,0x36A7,0x33E4,0x3770,0x373E,0x37B0,
        0x3730,0x374A,0};
    int isSino = (mi && mi->proto == PROTO_SINOWEALTH) || vidInList(vid, sinoVids);
    int isKeychron = vid == 0x3434 || vid == 0x362D;
    if (!isLogi && !isSteel && !isCompx && !isEndgame && !isHyperX &&
        !isSino && !isKeychron) return 0;
    HANDLE h = CreateFileW(path, GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    WCHAR friendly[128] = L"";
    getPropString(set, dev, &KEY_FRIENDLY, friendly, 128);
    HidCaps2 caps;
    if (!hidCaps2(ctx->hid, h, &caps)) { CloseHandle(h); return 0; }
    if (isLogi && (caps.usagePage == 0xFF00 || caps.usagePage == 0xFF43)) {
        static const int receivers[] = {0xC52B,0xC532,0xC52F,0xC534,0xC531,
            0xC539,0xC53A,0xC53D,0xC53F,0xC541,0xC545,0xC547,0xC54D,0xC548,0xC54F,0};
        int isReceiver = 0;
        for (int r = 0; receivers[r]; r++) if (receivers[r] == pid) isReceiver = 1;
        int slots[7], nSlots = 0;
        if (!isReceiver) slots[nSlots++] = 0xFF;
        for (int s = 1; s <= 6; s++) slots[nSlots++] = s;
        for (int s = 0; s < nSlots; s++) {
            int devIdx = slots[s];
            if (seenBefore(ctx, vid, pid, devIdx)) continue;
            int charging = -1;
            int pct = logiBattery(h, (BYTE)devIdx, &charging);
            int dpiIdx = logiFeatureIndex(h, (BYTE)devIdx, 0x2201);
            if (pct < 0 && dpiIdx <= 0) continue;
            WCHAR name[128] = L"";
            if (!logiName(h, (BYTE)devIdx, name, 128))
                copyW(name, 128, meaningfulName(friendly) ? friendly : L"Logitech Mouse");
            addVendor(ctx, name, L"Logitech", vid, pid, pct, charging,
                      PROTO_LOGITECH, devIdx);
        }
    } else if (isSteel && caps.usagePage == 0xFFC0 && !seenBefore(ctx, vid, pid, 0)) {
        static const BYTE cmds[2] = {0xD2, 0x92};
        for (int c = 0; c < 2; c++) {
            BYTE out[65]; memset(out, 0, sizeof(out)); out[1] = cmds[c];
            BYTE in[65];
            int n = hidExchange(h, out, 65, in, sizeof(in), 500, cmds[c], -1);
            int charging = -1;
            int pct = n >= 2 ? decodeSteelBattery(in, n, &charging) : -1;
            if (pct >= 0) {
                addVendor(ctx, mi->name, mi->brand, vid, pid, pct, charging,
                          PROTO_STEELSERIES, 0);
                break;
            }
        }
    } else if (isCompx && caps.usagePage == 0xFF02 && caps.usage == 0x0002 &&
               !seenBefore(ctx, vid, pid, 0)) {
        BYTE out[17], in[17];
        memset(out, 0, sizeof(out)); out[0] = 0x08; out[1] = 0x03;
        out[16] = compxChecksum(out, 17);
        int n = hidExchange(h, out, 17, in, sizeof(in), 500, 0x08, 0x03);
        int online = n >= 3 && in[2] == 1;
        memset(out, 0, sizeof(out)); out[0] = 0x08; out[1] = 0x04;
        out[16] = compxChecksum(out, 17);
        n = hidExchange(h, out, 17, in, sizeof(in), 500, 0x08, 0x04);
        int charging = -1;
        int pct = decodeCompxBattery(in, n, &charging);
        if (pct < 0) { // Compx v2 feature/input variant (25A7 receivers)
            BYTE in2[17];
            int n2 = compxFeatureQuery(ctx->hid, h, 0x03, in2, sizeof(in2));
            int on2 = 0;
            if (n2) decodeCompxOnlineV2(in2, n2, &on2);
            n2 = compxFeatureQuery(ctx->hid, h, 0x04, in2, sizeof(in2));
            int pct2 = -1, chg2 = -1;
            if (n2 && decodeCompxBatteryV2(in2, n2, &pct2, &chg2) &&
                (on2 || pct2 > 0)) { pct = pct2; charging = chg2; online = 1; }
        }
        if (pct >= 0 && (online || pct > 0)) {
            WCHAR name[128];
            if (mi) copyW(name, 128, mi->name);
            else if (meaningfulName(friendly)) copyW(name, 128, friendly);
            else {
                const WCHAR *b = brandFromVid(vid);
                _snwprintf(name, 128, L"%s Mouse", b ? b : L"Compx");
            }
            addVendor(ctx, name, mi ? mi->brand : brandFromVid(vid),
                      vid, pid, pct, charging, PROTO_COMPX, 0);
        }
    } else if (isEndgame && caps.usagePage == 0xFF01 && caps.usage == 0x0002 &&
               !seenBefore(ctx, vid, pid, 0)) {
        PFN_HidFeature setF = (PFN_HidFeature)GetProcAddress(ctx->hid, "HidD_SetFeature");
        PFN_HidFeature getF = (PFN_HidFeature)GetProcAddress(ctx->hid, "HidD_GetFeature");
        int pct = -1;
        if (setF && getF) {
            for (int attempt = 0; attempt < 3 && pct < 0; attempt++) {
                BYTE buf[64]; memset(buf, 0, sizeof(buf));
                buf[0] = 0xA1; buf[1] = 0xB4;
                if (!setF(h, buf, sizeof(buf))) break;
                Sleep(350);
                memset(buf, 0, sizeof(buf)); buf[0] = 0xA1;
                if (!getF(h, buf, sizeof(buf))) break;
                if (buf[1] == 0x03) continue;
                pct = decodeEndgameBattery(buf, sizeof(buf));
            }
        }
        addVendor(ctx, mi->name, mi->brand, vid, pid, pct,
                  pid == 0x1982 ? 1 : -1, PROTO_ENDGAME, 0);
    } else if (isHyperX && caps.usagePage == 0xFF00 && caps.usage == 0x0001 &&
               !seenBefore(ctx, vid, pid, 0)) {
        BYTE out[65]; memset(out, 0, sizeof(out)); out[1] = 0x51;
        BYTE in[65];
        int n = hidExchange(h, out, 65, in, sizeof(in), 600, 0x51, -1);
        if (!n) n = hidExchange(h, out, 65, in, sizeof(in), 600, 0x00, 0x51);
        int pct = -1, charging = -1;
        if (n && decodeHyperXBattery(in, n, &pct, &charging))
            addVendor(ctx, mi ? mi->name : L"HyperX Pulsefire Haste Wireless",
                      L"HyperX", vid, pid, pct, charging, PROTO_HYPERX, 0);
    } else if (isSino && caps.usagePage == 0xFFFF &&
               !seenBefore(ctx, vid, pid, 0)) {
        int charging = -1;
        int pct = sinowealthBattery(ctx->hid, h, &charging);
        if (pct >= 0) {
            WCHAR name[128];
            if (mi) copyW(name, 128, mi->name);
            else if (meaningfulName(friendly)) copyW(name, 128, friendly);
            else {
                const WCHAR *b = brandFromVid(vid);
                _snwprintf(name, 128, L"%s Mouse", b ? b : L"Sinowealth");
            }
            addVendor(ctx, name, mi ? mi->brand : brandFromVid(vid),
                      vid, pid, pct, charging, PROTO_SINOWEALTH, 0);
        }
    } else if (isKeychron && caps.usagePage == 0xFFC1 && caps.usage == 0x0001 &&
               !seenBefore(ctx, vid, pid, 0)) {
        BYTE out[64]; memset(out, 0, sizeof(out));
        out[0] = 0xB3; out[1] = 0x06;
        BYTE in[64];
        int n = hidExchange(h, out, 64, in, sizeof(in), 600, 0xB4, 0x06);
        int pct = -1, charging = -1;
        if (n && decodeKeychronBattery(in, n, &pct, &charging)) {
            WCHAR name[128];
            if (mi) copyW(name, 128, mi->name);
            else if (meaningfulName(friendly)) copyW(name, 128, friendly);
            else copyW(name, 128, L"Keychron Mouse");
            addVendor(ctx, name, mi ? mi->brand : brandFromVid(vid),
                      vid, pid, pct, charging, PROTO_KEYCHRON, 0);
        }
    }
    CloseHandle(h);
    return 0;
}
static void scanVendor(Device *list, int *count) {
    HMODULE hid = LoadLibraryW(L"hid.dll");
    if (!hid) return;
    VendorCtx ctx; memset(&ctx, 0, sizeof(ctx));
    ctx.list = list; ctx.count = count; ctx.hid = hid;
    enumHid(vendorScanCb, &ctx);
    FreeLibrary(hid);
}

// generic HID mice: every connected mouse appears, battery or not
typedef struct { Device *list; int *count; HMODULE hid; } GenericCtx;
static int genericScanCb(const WCHAR *path, HDEVINFO set, SP_DEVINFO_DATA *dev, void *ctx_) {
    GenericCtx *ctx = (GenericCtx *)ctx_;
    int vid = 0, pid = 0;
    if (!parseVidPid(path, &vid, &pid)) return 0;
    if (vid == 0x048D) return 0; // motherboard LED controller
    WCHAR friendly[128] = L"";
    getPropString(set, dev, &KEY_FRIENDLY, friendly, 128);
    if (containsI(friendly, L"Display") || containsI(friendly, L"LED Controller") ||
        containsI(friendly, L"RGB Controller")) return 0;
    PFN_HidStr getProduct = (PFN_HidStr)GetProcAddress(ctx->hid, "HidD_GetProductString");
    PFN_HidStr getMfr = (PFN_HidStr)GetProcAddress(ctx->hid, "HidD_GetManufacturerString");
    WCHAR product[128] = L"", mfr[128] = L"";
    int isMouse = 0;
    HANDLE h = CreateFileW(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           NULL, OPEN_EXISTING, 0, NULL);
    if (h != INVALID_HANDLE_VALUE) {
        if (getProduct) getProduct(h, product, sizeof(product));
        if (getMfr) getMfr(h, mfr, sizeof(mfr));
        HidCaps2 caps;
        if (hidCaps2(ctx->hid, h, &caps) &&
            caps.usagePage == 0x01 && caps.usage == 0x02) isMouse = 1;
        CloseHandle(h);
    }
    const ModelInfo *mi = modelInfo(vid, pid);
    if (!isMouse && !mi && !looksMouse(product[0] ? product : friendly)) return 0;
    for (int j = 0; j < *ctx->count; j++) {
        int ep = (int)wcstoul(ctx->list[j].pid, NULL, 16);
        if (ctx->list[j].vid == vid && ep == pid) return 0;
    }
    WCHAR disp[128];
    if (mi) copyW(disp, 128, mi->name);
    else if (meaningfulName(product)) copyW(disp, 128, product);
    else if (meaningfulName(friendly)) copyW(disp, 128, friendly);
    else {
        const WCHAR *b = brandFromVid(vid);
        if (b) _snwprintf(disp, 128, L"%s %s", b, tr(L"ماوس", L"Mouse"));
        else _snwprintf(disp, 128, L"%s %04X:%04X", tr(L"ماوس", L"Mouse"), vid, pid);
    }
    Device *d = addDevice(ctx->list, ctx->count, disp);
    if (!d) return 0;
    d->vid = vid; _snwprintf(d->pid, 8, L"%04x", pid);
    const WCHAR *brand = mi ? mi->brand : brandFromVid(vid);
    if (!brand) brand = brandFromName(mfr);
    if (brand) copyW(d->brand, 40, brand);
    d->source = 4; d->connected = 1;
    if (mi) { d->protocol = mi->proto; d->hasRgb = mi->rgb; }
    g_diagHid++;
    return 0;
}
static void scanGeneric(Device *list, int *count) {
    HMODULE hid = LoadLibraryW(L"hid.dll");
    if (!hid) return;
    GenericCtx ctx = { list, count, hid };
    enumHid(genericScanCb, &ctx);
    FreeLibrary(hid);
}

// Standard HID battery (Battery Strength 0x06:0x20 / Battery System 0x85):
// read-only GET_REPORT through HidP_GetUsageValue. Only for devices that
// look like mice (known brand/model or mouse name); never UPS/digitizers.
typedef LONG (WINAPI *PFN_HidUsageValue)(int, USHORT, USHORT, USHORT,
                                         ULONG *, void *, char *, ULONG);
static int hidBatteryCb(const WCHAR *path, HDEVINFO set, SP_DEVINFO_DATA *dev,
                        void *ctx_) {
    GenericCtx *ctx = (GenericCtx *)ctx_;
    int vid = 0, pid = 0;
    if (!parseVidPid(path, &vid, &pid)) return 0;
    for (int j = 0; j < *ctx->count; j++) {
        int ep = (int)wcstoul(ctx->list[j].pid, NULL, 16);
        if (ctx->list[j].vid == vid && ep == pid &&
            ctx->list[j].percent >= 0) return 0; // vendor read already won
    }
    HANDLE h = CreateFileW(path, GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    HidCaps2 caps;
    int pct = -1;
    WCHAR friendly[128] = L"", product[128] = L"";
    getPropString(set, dev, &KEY_FRIENDLY, friendly, 128);
    PFN_HidStr getProduct = (PFN_HidStr)GetProcAddress(ctx->hid, "HidD_GetProductString");
    if (getProduct) getProduct(h, product, sizeof(product));
    const ModelInfo *mi = modelInfo(vid, pid);
    int mouseLike = mi || brandFromVid(vid) ||
        looksMouse(product[0] ? product : friendly);
    if (mouseLike && hidCaps2(ctx->hid, h, &caps) &&
        (caps.usagePage == 0x85 ||
         (caps.usagePage == 0x06 && caps.usage == 0x20))) {
        PFN_HidPreparsed getP = (PFN_HidPreparsed)GetProcAddress(ctx->hid, "HidD_GetPreparsedData");
        PFN_HidFreePreparsed freeP = (PFN_HidFreePreparsed)GetProcAddress(ctx->hid, "HidD_FreePreparsedData");
        PFN_HidUsageValue getVal = (PFN_HidUsageValue)GetProcAddress(ctx->hid, "HidP_GetUsageValue");
        PFN_HidFeature getF = (PFN_HidFeature)GetProcAddress(ctx->hid, "HidD_GetFeature");
        PFN_HidFeature getI = (PFN_HidFeature)GetProcAddress(ctx->hid, "HidD_GetInputReport");
        void *pre = NULL;
        if (getP && freeP && getVal && getP(h, &pre) && pre) {
            static const USHORT pages[2] = {0x06, 0x85};
            for (int t = 0; t < 2 && pct < 0; t++) {
                int len = t == 0 ? caps.featLen : caps.inLen;
                PFN_HidFeature getter = t == 0 ? getF : getI;
                if (!getter || len <= 0 || len > 256) continue;
                BYTE buf[256]; memset(buf, 0, sizeof(buf));
                if (!getter(h, buf, len)) continue;
                for (int pg = 0; pg < 2 && pct < 0; pg++) {
                    ULONG val = 0;
                    LONG st = getVal(t == 0 ? 2 : 0, pages[pg], 0, 0x20,
                                     &val, pre, (char *)buf, len);
                    if (st == 0x110000 && val <= 100) pct = (int)val;
                }
            }
            freeP(pre);
        }
    }
    CloseHandle(h);
    if (pct < 0) return 0;
    WCHAR disp[128];
    if (mi) copyW(disp, 128, mi->name);
    else if (meaningfulName(product)) copyW(disp, 128, product);
    else if (meaningfulName(friendly)) copyW(disp, 128, friendly);
    else {
        const WCHAR *b = brandFromVid(vid);
        _snwprintf(disp, 128, L"%s %s", b ? b : L"HID", tr(L"ماوس", L"Mouse"));
    }
    Device *d = addDevice(ctx->list, ctx->count, disp);
    if (!d) return 0;
    d->vid = vid; _snwprintf(d->pid, 8, L"%04x", pid);
    const WCHAR *brand = mi ? mi->brand : brandFromVid(vid);
    if (brand) copyW(d->brand, 40, brand);
    d->percent = pct; d->source = 4; d->connected = 1;
    if (!d->protocol) d->protocol = PROTO_HID_BATTERY;
    if (d->controlState < 1) d->controlState = 1;
    g_diagVendor++;
    return 0;
}
static void scanHidBattery(Device *list, int *count) {
    HMODULE hid = LoadLibraryW(L"hid.dll");
    if (!hid) return;
    GenericCtx ctx = { list, count, hid };
    enumHid(hidBatteryCb, &ctx);
    FreeLibrary(hid);
}
static void scanAll(Device *fresh, int *n) {
    *n = 0;
    g_diagHid = g_diagVendor = g_diagBt = 0;
    scanBluetooth(fresh, n);
    scanRazer(fresh, n);
    scanVendor(fresh, n);
    scanHidBattery(fresh, n);
    scanGeneric(fresh, n);
    g_lastScanTick = GetTickCount();
}

// ---------- settings, device state, profiles (local only) ----------
static DWORD regDword(HKEY k, const WCHAR *name, DWORD def) {
    DWORD v = def, sz = sizeof(v);
    if (RegQueryValueExW(k, name, NULL, NULL, (BYTE *)&v, &sz) == ERROR_SUCCESS)
        return v;
    return def;
}
static void regSetDword(HKEY k, const WCHAR *name, DWORD v) {
    RegSetValueExW(k, name, 0, REG_DWORD, (BYTE *)&v, sizeof(v));
}
static void loadSettings(void) {
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\NITE\\Gear", 0, KEY_READ, &k) != ERROR_SUCCESS &&
        RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\WirelessBatteryMonitor", 0, KEY_READ, &k) != ERROR_SUCCESS)
        return;
    g_notify = regDword(k, L"NotifyLow", 1) ? 1 : 0;
    g_warnThr = (int)regDword(k, L"WarnThr", regDword(k, L"Threshold", 20));
    g_critThr = (int)regDword(k, L"CritThr", 10);
    if (g_warnThr < 5 || g_warnThr > 50) g_warnThr = 20;
    if (g_critThr < 1 || g_critThr >= g_warnThr) g_critThr = 10;
    g_quietFs = regDword(k, L"QuietFullscreen", 1) ? 1 : 0;
    g_refreshSec = (int)regDword(k, L"RefreshSec", 60);
    if (g_refreshSec != 30 && g_refreshSec != 60 && g_refreshSec != 120 && g_refreshSec != 300)
        g_refreshSec = 60;
    g_langSetting = (int)regDword(k, L"Language", 0) % 3;
    g_minTray = regDword(k, L"MinimizeTray", 1) ? 1 : 0;
    g_startMin = regDword(k, L"StartMinimized", 0) ? 1 : 0;
    g_autoUpdate = regDword(k, L"AutoUpdateCheck", 1) ? 1 : 0;
    RegCloseKey(k);
}
static void saveSettings(void) {
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\NITE\\Gear", 0, NULL, 0,
                        KEY_WRITE, NULL, &k, NULL) != ERROR_SUCCESS) return;
    regSetDword(k, L"NotifyLow", g_notify);
    regSetDword(k, L"WarnThr", g_warnThr);
    regSetDword(k, L"CritThr", g_critThr);
    regSetDword(k, L"QuietFullscreen", g_quietFs);
    regSetDword(k, L"RefreshSec", g_refreshSec);
    regSetDword(k, L"Language", g_langSetting);
    regSetDword(k, L"MinimizeTray", g_minTray);
    regSetDword(k, L"StartMinimized", g_startMin);
    regSetDword(k, L"AutoUpdateCheck", g_autoUpdate);
    RegCloseKey(k);
}
static void deviceKeyPath(Device *d, WCHAR *out, size_t cap) {
    _snwprintf(out, cap, L"Software\\NITE\\Gear\\Devices\\%04x-%s", d->vid, d->pid);
}
static void loadDeviceState(Device *d) {
    WCHAR path[160]; deviceKeyPath(d, path, 160);
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, path, 0, KEY_READ, &k) != ERROR_SUCCESS) return;
    int cs = (int)regDword(k, L"ControlState", 0);
    if (cs > d->controlState) d->controlState = cs;
    d->hasBackup = regDword(k, L"HasBackup", 0) ? 1 : 0;
    d->bakDpi = (int)regDword(k, L"BakDpi", 0);
    d->bakPolling = (int)regDword(k, L"BakPolling", 0);
    d->bakIdle = (int)regDword(k, L"BakIdle", 0);
    d->bakLowThr = (int)regDword(k, L"BakLowThr", (DWORD)-1);
    d->bakActive = (int)regDword(k, L"BakActive", 2);
    for (int i = 0; i < 5; i++) {
        WCHAR n[16]; _snwprintf(n, 16, L"BakStage%d", i);
        d->bakStages[i] = (int)regDword(k, n, 0);
    }
    RegCloseKey(k);
}
static void saveDeviceState(Device *d) {
    WCHAR path[160]; deviceKeyPath(d, path, 160);
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, path, 0, NULL, 0,
                        KEY_WRITE, NULL, &k, NULL) != ERROR_SUCCESS) return;
    regSetDword(k, L"ControlState", d->controlState);
    regSetDword(k, L"HasBackup", d->hasBackup);
    regSetDword(k, L"BakDpi", d->bakDpi);
    regSetDword(k, L"BakPolling", d->bakPolling);
    regSetDword(k, L"BakIdle", d->bakIdle);
    regSetDword(k, L"BakLowThr", (DWORD)d->bakLowThr);
    regSetDword(k, L"BakActive", d->bakActive);
    for (int i = 0; i < 5; i++) {
        WCHAR n[16]; _snwprintf(n, 16, L"BakStage%d", i);
        regSetDword(k, n, d->bakStages[i]);
    }
    RegCloseKey(k);
}
static int autostartEnabled(void) {
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_READ, &k) != ERROR_SUCCESS)
        return 0;
    int ok = RegQueryValueExW(k, L"NITE GEAR", NULL, NULL, NULL, NULL) == ERROR_SUCCESS;
    RegCloseKey(k);
    return ok;
}
static void setAutostart(int on) {
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, NULL, 0,
        KEY_WRITE, NULL, &k, NULL) != ERROR_SUCCESS) return;
    if (on) {
        WCHAR path[MAX_PATH], cmd[MAX_PATH + 16];
        GetModuleFileNameW(NULL, path, MAX_PATH);
        _snwprintf(cmd, MAX_PATH + 16, L"\"%s\" /tray", path);
        RegSetValueExW(k, L"NITE GEAR", 0, REG_SZ,
                       (BYTE *)cmd, (DWORD)((wcslen(cmd) + 1) * sizeof(WCHAR)));
    } else RegDeleteValueW(k, L"NITE GEAR");
    RegCloseKey(k);
}
static void appDataDir(WCHAR *out, size_t cap) {
    WCHAR base[MAX_PATH] = L"";
    GetEnvironmentVariableW(L"APPDATA", base, MAX_PATH);
    _snwprintf(out, cap, L"%s\\NITE Gear", base);
    CreateDirectoryW(out, NULL);
}
// event log + battery history (local files)
static WCHAR g_log[40][180];
static int g_logCount = 0;
static void logEvent(const WCHAR *text) {
    if (g_logCount < 40) copyW(g_log[g_logCount++], 180, text);
    else {
        memmove(g_log, g_log + 1, sizeof(g_log[0]) * 39);
        copyW(g_log[39], 180, text);
    }
}
static void recordHistory(void) {
    WCHAR dir[MAX_PATH], path[MAX_PATH];
    appDataDir(dir, MAX_PATH);
    _snwprintf(path, MAX_PATH, L"%s\\history.csv", dir);
    HANDLE f = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ, NULL,
                           OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    SYSTEMTIME st; GetLocalTime(&st);
    for (int i = 0; i < g_count; i++) {
        if (g_dev[i].percent < 0) continue;
        char line[320];
        char name[160];
        WideCharToMultiByte(CP_UTF8, 0, g_dev[i].name, -1, name, sizeof(name), NULL, NULL);
        int len = snprintf(line, sizeof(line),
            "%04d-%02d-%02d %02d:%02d,%s,%d,%d\n",
            st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute,
            name, g_dev[i].percent, g_dev[i].charging);
        DWORD w; WriteFile(f, line, len, &w, NULL);
    }
    CloseHandle(f);
}
// profiles: name, dpi, polling, button actions; stored in registry
#define MAX_PROFILES 12
typedef struct { WCHAR name[48]; int dpi, polling, btn[3]; } Profile;
static Profile g_profiles[MAX_PROFILES];
static int g_profileCount = 0, g_profileSel = 0;
// button remap (software level, this PC only): 0 middle 1 back 2 forward
// actions: 0 default 1 back 2 forward 3 middle 4 copy 5 paste 6 mute
//          7 play/pause 8 disabled 9 macro copy+paste
static int g_btnAction[3] = {0, 0, 0};
static int g_btnEnabled = 0, g_macroDelayMs = 120;
static HHOOK g_mouseHook = NULL;
static void saveButtons(void) {
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\NITE\\Gear\\Buttons",
                        0, NULL, 0, KEY_WRITE, NULL, &k, NULL) != ERROR_SUCCESS) return;
    regSetDword(k, L"Enabled", g_btnEnabled);
    regSetDword(k, L"Delay", g_macroDelayMs);
    for (int i = 0; i < 3; i++) {
        WCHAR n[16]; _snwprintf(n, 16, L"Btn%d", i);
        regSetDword(k, n, g_btnAction[i]);
    }
    RegCloseKey(k);
}
static void loadButtons(void) {
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\NITE\\Gear\\Buttons",
                      0, KEY_READ, &k) != ERROR_SUCCESS) return;
    g_btnEnabled = regDword(k, L"Enabled", 0) ? 1 : 0;
    g_macroDelayMs = (int)regDword(k, L"Delay", 120);
    if (g_macroDelayMs < 0 || g_macroDelayMs > 2000) g_macroDelayMs = 120;
    for (int i = 0; i < 3; i++) {
        WCHAR n[16]; _snwprintf(n, 16, L"Btn%d", i);
        g_btnAction[i] = (int)regDword(k, n, 0) % 10;
    }
    RegCloseKey(k);
}
static void sendKeyCombo(WORD vk1, WORD vk2) {
    INPUT in[4]; memset(in, 0, sizeof(in));
    in[0].type = INPUT_KEYBOARD; in[0].ki.wVk = vk1;
    in[1].type = INPUT_KEYBOARD; in[1].ki.wVk = vk2;
    in[2].type = INPUT_KEYBOARD; in[2].ki.wVk = vk2; in[2].ki.dwFlags = KEYEVENTF_KEYUP;
    in[3].type = INPUT_KEYBOARD; in[3].ki.wVk = vk1; in[3].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(4, in, sizeof(INPUT));
}
static void sendMedia(WORD vk) {
    INPUT in[2]; memset(in, 0, sizeof(in));
    in[0].type = INPUT_KEYBOARD; in[0].ki.wVk = vk;
    in[1].type = INPUT_KEYBOARD; in[1].ki.wVk = vk; in[1].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(2, in, sizeof(INPUT));
}
static void sendMouseBtn(DWORD downFlag, DWORD upFlag, DWORD data) {
    INPUT in[2]; memset(in, 0, sizeof(in));
    in[0].type = INPUT_MOUSE; in[0].mi.dwFlags = downFlag; in[0].mi.mouseData = data;
    in[1].type = INPUT_MOUSE; in[1].mi.dwFlags = upFlag; in[1].mi.mouseData = data;
    SendInput(2, in, sizeof(INPUT));
}
static DWORD WINAPI macroThread(LPVOID arg) {
    (void)arg;
    sendKeyCombo(VK_CONTROL, 'C');
    Sleep(g_macroDelayMs);
    sendKeyCombo(VK_CONTROL, 'V');
    return 0;
}
static void runButtonAction(int action) {
    switch (action) {
    case 1: sendMouseBtn(MOUSEEVENTF_XDOWN, MOUSEEVENTF_XUP, XBUTTON1); break;
    case 2: sendMouseBtn(MOUSEEVENTF_XDOWN, MOUSEEVENTF_XUP, XBUTTON2); break;
    case 3: sendMouseBtn(MOUSEEVENTF_MIDDLEDOWN, MOUSEEVENTF_MIDDLEUP, 0); break;
    case 4: sendKeyCombo(VK_CONTROL, 'C'); break;
    case 5: sendKeyCombo(VK_CONTROL, 'V'); break;
    case 6: sendMedia(VK_VOLUME_MUTE); break;
    case 7: sendMedia(VK_MEDIA_PLAY_PAUSE); break;
    case 9: { HANDLE t = CreateThread(NULL, 0, macroThread, NULL, 0, NULL);
              if (t) CloseHandle(t); } break;
    default: break; // 8 disabled: swallow
    }
}
static int g_injectedGuard = 0;
static LRESULT CALLBACK mouseHookProc(int code, WPARAM wp, LPARAM lp) {
    if (code == HC_ACTION && g_btnEnabled && !g_injectedGuard) {
        MSLLHOOKSTRUCT *ms = (MSLLHOOKSTRUCT *)lp;
        if (!(ms->flags & LLMHF_INJECTED)) {
            int btn = -1;
            if (wp == WM_MBUTTONDOWN || wp == WM_MBUTTONUP) btn = 0;
            else if (wp == WM_XBUTTONDOWN || wp == WM_XBUTTONUP)
                btn = (HIWORD(ms->mouseData) == XBUTTON1) ? 1 : 2;
            if (btn >= 0 && g_btnAction[btn] != 0) {
                if (wp == WM_MBUTTONDOWN || wp == WM_XBUTTONDOWN) {
                    g_injectedGuard = 1;
                    runButtonAction(g_btnAction[btn]);
                    g_injectedGuard = 0;
                }
                return 1; // swallow original down+up
            }
        }
    }
    return CallNextHookEx(g_mouseHook, code, wp, lp);
}
static void applyButtonHook(void) {
    if (g_btnEnabled && !g_mouseHook)
        g_mouseHook = SetWindowsHookExW(WH_MOUSE_LL, mouseHookProc, g_inst, 0);
    else if (!g_btnEnabled && g_mouseHook) {
        UnhookWindowsHookEx(g_mouseHook);
        g_mouseHook = NULL;
    }
}
static void loadProfiles(void) {
    g_profileCount = 0;
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\NITE\\Gear\\Profiles",
                      0, KEY_READ, &k) != ERROR_SUCCESS) return;
    for (int i = 0; i < MAX_PROFILES; i++) {
        WCHAR sub[16]; _snwprintf(sub, 16, L"P%d", i);
        HKEY pk;
        if (RegOpenKeyExW(k, sub, 0, KEY_READ, &pk) != ERROR_SUCCESS) continue;
        Profile *p = &g_profiles[g_profileCount];
        memset(p, 0, sizeof(*p));
        DWORD sz = sizeof(p->name);
        if (RegQueryValueExW(pk, L"Name", NULL, NULL, (BYTE *)p->name, &sz) != ERROR_SUCCESS)
            _snwprintf(p->name, 48, L"Profile %d", i + 1);
        p->dpi = (int)regDword(pk, L"Dpi", 1600);
        p->polling = (int)regDword(pk, L"Polling", 1000);
        for (int b = 0; b < 3; b++) {
            WCHAR n[16]; _snwprintf(n, 16, L"Btn%d", b);
            p->btn[b] = (int)regDword(pk, n, 0) % 10;
        }
        RegCloseKey(pk);
        g_profileCount++;
    }
    RegCloseKey(k);
}
static void saveProfiles(void) {
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\NITE\\Gear\\Profiles");
    for (int i = 0; i < g_profileCount; i++) {
        WCHAR path[160];
        _snwprintf(path, 160, L"Software\\NITE\\Gear\\Profiles\\P%d", i);
        HKEY k;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, path, 0, NULL, 0,
                            KEY_WRITE, NULL, &k, NULL) != ERROR_SUCCESS) continue;
        Profile *p = &g_profiles[i];
        RegSetValueExW(k, L"Name", 0, REG_SZ, (BYTE *)p->name,
                       (DWORD)((wcslen(p->name) + 1) * sizeof(WCHAR)));
        regSetDword(k, L"Dpi", p->dpi);
        regSetDword(k, L"Polling", p->polling);
        for (int b = 0; b < 3; b++) {
            WCHAR n[16]; _snwprintf(n, 16, L"Btn%d", b);
            regSetDword(k, n, p->btn[b]);
        }
        RegCloseKey(k);
    }
}

// ---------- mouse control operations (verified writes) ----------
static void captureBackup(Device *d) {
    if (d->dpi <= 0) return;
    d->bakDpi = d->dpi; d->bakPolling = d->polling;
    d->bakIdle = d->idleSec; d->bakLowThr = d->lowThr;
    d->bakActive = d->activeStage;
    for (int i = 0; i < 5; i++) d->bakStages[i] = d->stages[i];
    d->hasBackup = 1;
    saveDeviceState(d);
}
static void mouseReadAll(Device *d) {
    if (d->protocol == PROTO_LOGITECH) {
        int pid = (int)wcstoul(d->pid, NULL, 16);
        HMODULE hid = NULL;
        HANDLE h = openVendor(0x046D, pid, 0xFF00, 0xFF43, &hid);
        if (h == INVALID_HANDLE_VALUE) {
            copyW(g_status, 200, tr(L"ما رد الماوس، حرّكه وأغلق G HUB ثم جرّب",
                                    L"Mouse did not answer; move it, close G HUB, retry"));
            return;
        }
        int idx = logiFeatureIndex(h, (BYTE)d->devIndex, 0x2201);
        if (idx > 0) d->dpi = logiReadDpi(h, (BYTE)d->devIndex, idx);
        CloseHandle(h); FreeLibrary(hid);
        if (d->dpi > 0) {
            if (d->controlState < 2) { d->controlState = 2; saveDeviceState(d); }
            copyW(g_status, 200, tr(L"انقرأ DPI من الماوس نفسه (Logitech HID++)",
                                    L"DPI read from the mouse itself (Logitech HID++)"));
        } else copyW(g_status, 200, tr(L"الماوس ما عرض ميزة DPI، يحتاج اختبار عتاد",
                                       L"Mouse did not expose DPI; needs hardware test"));
        return;
    }
    if (d->protocol != PROTO_RAZER) {
        copyW(g_status, 200, tr(L"التحكم غير متاح لهذا الماوس بعد، القراءة فقط",
                                L"Control not available for this mouse yet; read-only"));
        return;
    }
    RazerConn c;
    if (!razerOpen(d->pid, &c)) {
        copyW(g_status, 200, tr(L"ما رد الماوس، حرّكه وأغلق Synapse ثم جرّب",
                                L"Mouse did not answer; move it, close Synapse, retry"));
        return;
    }
    BYTE a[80];
    if (razerCmd(c.h, c.setF, c.getF, 0x04, 0x85, 7, NULL, a))
        d->dpi = (a[1] << 8) | a[2];
    if (razerCmd(c.h, c.setF, c.getF, 0x00, 0x85, 1, NULL, a))
        d->polling = a[0] == 0x01 ? 1000 : a[0] == 0x02 ? 500 : a[0] == 0x08 ? 125 : 0;
    if (razerCmd(c.h, c.setF, c.getF, 0x07, 0x83, 2, NULL, a))
        d->idleSec = (a[0] << 8) | a[1];
    if (razerCmd(c.h, c.setF, c.getF, 0x07, 0x81, 1, NULL, a))
        d->lowThr = (a[0] * 100 + 127) / 255;
    if (razerCmd(c.h, c.setF, c.getF, 0x04, 0x86, 0x50, NULL, a)) {
        int active = a[1], vals[5] = {0}, plausible = 1;
        for (int i = 0; i < 5; i++) {
            const BYTE *st = a + 2 + i * 7;
            int x = (st[1] << 8) | st[2], y = (st[3] << 8) | st[4];
            if (st[0] != i + 1 || x < 100 || x > 35000 || y < 100 || y > 35000) {
                plausible = 0; break;
            }
            vals[i] = x;
        }
        if (plausible && active >= 1 && active <= 5) {
            for (int i = 0; i < 5; i++) d->stages[i] = vals[i];
            d->stageCount = 5; d->activeStage = active - 1; d->stagesFromMouse = 1;
        }
    }
    razerClose(&c);
    if (d->dpi > 0 && d->controlState < 2) { d->controlState = 2; saveDeviceState(d); }
    copyW(g_status, 200, tr(L"انقرأت القيم من الماوس نفسه",
                            L"Values read from the mouse itself"));
}
static int razerWriteStages(Device *d, RazerConn *c) {
    BYTE args[37]; memset(args, 0, sizeof(args));
    args[0] = 1; args[1] = (BYTE)(d->activeStage + 1);
    for (int i = 0; i < 5; i++) {
        BYTE *st = args + 2 + i * 7;
        st[0] = (BYTE)(i + 1);
        st[1] = (BYTE)(d->stages[i] >> 8); st[2] = (BYTE)d->stages[i];
        st[3] = (BYTE)(d->stages[i] >> 8); st[4] = (BYTE)d->stages[i];
    }
    BYTE a[80];
    return razerCmd(c->h, c->setF, c->getF, 0x04, 0x06, 37, args, a);
}
// verifyKind: 0 dpi 1 polling 2 idle 3 lowThr 4 stages 5 restore 6 backup
static void mouseWrite(Device *d, BYTE cls, BYTE id, BYTE dataSize,
                       const BYTE *args, const WCHAR *what,
                       int verifyKind, int verifyValue) {
    if (d->protocol == PROTO_LOGITECH) {
        if (verifyKind != 0) {
            copyW(g_status, 200, tr(L"Logitech: التحكم الحالي DPI فقط",
                                    L"Logitech: DPI control only for now"));
            return;
        }
        int pid = (int)wcstoul(d->pid, NULL, 16);
        HMODULE hid = NULL;
        HANDLE h = openVendor(0x046D, pid, 0xFF00, 0xFF43, &hid);
        if (h == INVALID_HANDLE_VALUE) {
            copyW(g_status, 200, tr(L"ما رد الماوس، حرّكه وأغلق G HUB ثم جرّب",
                                    L"Mouse did not answer; move it, close G HUB, retry"));
            return;
        }
        int idx = logiFeatureIndex(h, (BYTE)d->devIndex, 0x2201);
        int ok = 0;
        if (idx > 0) {
            BYTE params[3] = {0, (BYTE)(verifyValue >> 8), (BYTE)verifyValue};
            BYTE reply[16] = {0};
            ok = logiRequest(h, (BYTE)d->devIndex, (BYTE)idx, 3, params, 3, reply) &&
                 logiReadDpi(h, (BYTE)d->devIndex, idx) == verifyValue;
            d->dpi = logiReadDpi(h, (BYTE)d->devIndex, idx);
        }
        CloseHandle(h); FreeLibrary(hid);
        if (ok) {
            if (d->controlState < 3) { d->controlState = 3; saveDeviceState(d); }
            copyW(g_status, 200, tr(L"تأكد DPI بإعادة القراءة من الماوس",
                                    L"DPI verified by reading back from the mouse"));
        } else _snwprintf(g_status, 200,
                          tr(L"أُرسل DPI لكن إعادة القراءة أعطت %d، غير مؤكد",
                             L"DPI sent but read-back gave %d, unverified"), d->dpi);
        logEvent(g_status);
        return;
    }
    if (d->protocol != PROTO_RAZER) {
        copyW(g_status, 200, tr(L"التحكم غير متاح لهذا الماوس بعد، القراءة فقط",
                                L"Control not available for this mouse yet; read-only"));
        return;
    }
    if (!d->hasBackup) { mouseReadAll(d); captureBackup(d); }
    if (verifyKind == 6) {
        mouseReadAll(d); captureBackup(d);
        copyW(g_status, 200, tr(L"انحفظت نسخة احتياطية من إعدادات ماوسك",
                                L"Backup of your mouse settings saved"));
        return;
    }
    RazerConn c;
    if (!razerOpen(d->pid, &c)) {
        copyW(g_status, 200, tr(L"ما رد الماوس، حرّكه وأغلق Synapse ثم جرّب",
                                L"Mouse did not answer; move it, close Synapse, retry"));
        return;
    }
    BYTE a[80];
    int ok;
    if (verifyKind == 4) ok = razerWriteStages(d, &c);
    else if (verifyKind == 5) {
        if (!d->hasBackup) ok = 0;
        else {
            BYTE da[7] = {0,(BYTE)(d->bakDpi>>8),(BYTE)d->bakDpi,
                          (BYTE)(d->bakDpi>>8),(BYTE)d->bakDpi,0,0};
            ok = razerCmd(c.h, c.setF, c.getF, 0x04, 0x05, 7, da, a);
            if (d->bakPolling > 0) {
                BYTE pc = d->bakPolling == 1000 ? 0x01 : d->bakPolling == 500 ? 0x02 : 0x08;
                ok = razerCmd(c.h, c.setF, c.getF, 0x00, 0x05, 1, &pc, a) && ok;
            }
            if (d->bakIdle > 0) {
                BYTE ia[2] = {(BYTE)(d->bakIdle >> 8), (BYTE)d->bakIdle};
                ok = razerCmd(c.h, c.setF, c.getF, 0x07, 0x03, 2, ia, a) && ok;
            }
            if (d->bakLowThr >= 0) {
                BYTE lc = (BYTE)((d->bakLowThr * 255 + 50) / 100);
                ok = razerCmd(c.h, c.setF, c.getF, 0x07, 0x01, 1, &lc, a) && ok;
            }
            for (int i = 0; i < 5; i++) d->stages[i] = d->bakStages[i];
            d->activeStage = d->bakActive;
            if (d->stagesFromMouse) ok = razerWriteStages(d, &c) && ok;
        }
    } else ok = razerCmd(c.h, c.setF, c.getF, cls, id, dataSize, args, a);
    razerClose(&c);
    if (ok) {
        mouseReadAll(d);
        int actual = verifyKind == 0 ? d->dpi : verifyKind == 1 ? d->polling
                   : verifyKind == 2 ? d->idleSec
                   : verifyKind == 4 ? d->stages[d->activeStage]
                   : verifyKind == 5 ? d->dpi : d->lowThr;
        if (actual == verifyValue) {
            if (d->controlState < 3) { d->controlState = 3; saveDeviceState(d); }
            _snwprintf(g_status, 200, tr(L"تأكد %s بإعادة القراءة من الماوس",
                                         L"%s verified by reading back"), what);
        } else _snwprintf(g_status, 200,
                          tr(L"أُرسل %s لكن إعادة القراءة أعطت %d، غير مؤكد",
                             L"%s sent but read-back gave %d, unverified"), what, actual);
        logEvent(g_status);
    } else _snwprintf(g_status, 200, tr(L"رفض الماوس كتابة %s",
                                        L"Mouse rejected %s"), what);
}
typedef struct {
    int idx, isWrite, verifyKind, verifyValue;
    BYTE cls, id, dataSize, args[80];
    WCHAR what[64];
} MouseOp;
static DWORD WINAPI mouseThread(LPVOID arg) {
    MouseOp *op = (MouseOp *)arg;
    if (op->idx >= 0 && op->idx < g_count) {
        Device *d = &g_dev[op->idx];
        if (op->isWrite)
            mouseWrite(d, op->cls, op->id, op->dataSize, op->args, op->what,
                       op->verifyKind, op->verifyValue);
        else mouseReadAll(d);
    }
    free(op);
    InterlockedExchange(&g_mouseBusy, 0);
    if (g_hwnd) PostMessageW(g_hwnd, WM_MOUSE_DONE, 0, 0);
    return 0;
}
static void mouseAsync(int idx, int isWrite, BYTE cls, BYTE id, BYTE dataSize,
                       const BYTE *args, const WCHAR *what,
                       int verifyKind, int verifyValue) {
    if (g_preview) {
        copyW(g_status, 200, tr(L"وضع معاينة: ما انكتب شيء على عتاد",
                                L"Preview mode: nothing written to hardware"));
        if (g_hwnd) InvalidateRect(g_hwnd, NULL, FALSE);
        return;
    }
    if (InterlockedCompareExchange(&g_mouseBusy, 1, 0) != 0) return;
    MouseOp *op = (MouseOp *)calloc(1, sizeof(MouseOp));
    if (!op) { InterlockedExchange(&g_mouseBusy, 0); return; }
    op->idx = idx; op->isWrite = isWrite; op->cls = cls; op->id = id;
    op->dataSize = dataSize;
    if (args && dataSize) memcpy(op->args, args, dataSize);
    copyW(op->what, 64, what ? what : L"");
    op->verifyKind = verifyKind; op->verifyValue = verifyValue;
    copyW(g_status, 200, tr(L"جارٍ التواصل مع الماوس...", L"Talking to the mouse..."));
    HANDLE t = CreateThread(NULL, 0, mouseThread, op, 0, NULL);
    if (t) CloseHandle(t);
    else { free(op); InterlockedExchange(&g_mouseBusy, 0); }
    if (g_hwnd) InvalidateRect(g_hwnd, NULL, FALSE);
}
static void writeDpi(int dpi) {
    Device *d = selDev(); if (!d) return;
    if (dpi < 100) dpi = 100; if (dpi > 35000) dpi = 35000;
    BYTE args[7] = {0,(BYTE)(dpi>>8),(BYTE)dpi,(BYTE)(dpi>>8),(BYTE)dpi,0,0};
    mouseAsync(g_sel, 1, 0x04, 0x05, 7, args, L"DPI", 0, dpi);
}
static void writePolling(int hz) {
    BYTE pc = hz == 1000 ? 0x01 : hz == 500 ? 0x02 : 0x08;
    mouseAsync(g_sel, 1, 0x00, 0x05, 1, &pc,
               tr(L"معدل الاستجابة", L"Polling rate"), 1, hz);
}
// ---------- auto-update (GitHub Releases, verified, consent-based) ----------
// Flow: check at startup (if enabled) or by button -> user taps download ->
// download with progress -> SHA256 verified against published SHA256SUMS.txt
// -> user confirms install -> self-replace with rollback -> restart.
// No silent download, no execution without a matching checksum.
enum { UPD_IDLE, UPD_CHECKING, UPD_AVAILABLE, UPD_DOWNLOADING, UPD_READY,
       UPD_LATEST, UPD_ERROR };
static WCHAR g_updateMsg[240] = L"";
static volatile LONG g_updBusy = 0;
static int g_updState = UPD_IDLE, g_updProgress = 0, g_updPrompted = 0;
static WCHAR g_updTag[64] = L"", g_updPath[MAX_PATH] = L"";
static char g_updExeUrl[1024] = "", g_updSumsUrl[1024] = "";
static void updNotify(void) {
    if (g_hwnd) PostMessageW(g_hwnd, WM_UPDATE_DONE, 0, 0);
}
static char *httpGet(const WCHAR *url, DWORD *outLen) {
    HINTERNET net = InternetOpenW(L"NITE GEAR", INTERNET_OPEN_TYPE_PRECONFIG,
                                  NULL, NULL, 0);
    if (!net) return NULL;
    HINTERNET req = InternetOpenUrlW(net, url, NULL, 0,
        INTERNET_FLAG_RELOAD | INTERNET_FLAG_SECURE, 0);
    if (!req) { InternetCloseHandle(net); return NULL; }
    DWORD cap = 524288, len = 0;
    char *buf = (char *)malloc(cap);
    if (!buf) { InternetCloseHandle(req); InternetCloseHandle(net); return NULL; }
    DWORD read = 0;
    while (len < cap - 1 && InternetReadFile(req, buf + len, cap - 1 - len, &read) && read)
        len += read;
    buf[len] = 0;
    InternetCloseHandle(req); InternetCloseHandle(net);
    if (outLen) *outLen = len;
    return buf;
}
static DWORD WINAPI updateCheckThread(LPVOID arg) {
    (void)arg;
    WCHAR url[256];
    _snwprintf(url, 256, L"https://api.github.com/repos/%s/releases/latest", NG_REPO);
    char *json = httpGet(url, NULL);
    if (!json) {
        g_updState = UPD_ERROR;
        copyW(g_updateMsg, 240, tr(L"ما قدر يتحقق من التحديث، شيّك اتصالك",
                                   L"Could not check for updates; check connection"));
    } else {
        char tag[64] = "", cur[32] = "";
        WideCharToMultiByte(CP_UTF8, 0, NG_VERSION, -1, cur, sizeof(cur), NULL, NULL);
        ngJsonString(json, "tag_name", tag, sizeof(tag));
        if (tag[0] && ngVersionNewer(tag, cur)) {
            MultiByteToWideChar(CP_UTF8, 0, tag, -1, g_updTag, 64);
            int okExe = ngAssetUrl(json, "NITE-GEAR.exe", g_updExeUrl, sizeof(g_updExeUrl));
            int okSums = ngAssetUrl(json, "SHA256SUMS.txt", g_updSumsUrl, sizeof(g_updSumsUrl));
            if (okExe && okSums) {
                g_updState = UPD_AVAILABLE;
                _snwprintf(g_updateMsg, 240,
                    tr(L"تحديث %s جاهز، اضغط للتنزيل والتحقق",
                       L"Update %s ready; tap to download & verify"), g_updTag);
            } else {
                g_updState = UPD_ERROR;
                _snwprintf(g_updateMsg, 240,
                    tr(L"تحديث %s موجود لكن أصوله ناقصة، افتح صفحة الإصدارات",
                       L"Update %s exists but assets missing; open releases"), g_updTag);
            }
        } else {
            g_updState = UPD_LATEST;
            copyW(g_updateMsg, 240, tr(L"أنت على أحدث نسخة",
                                       L"You are on the latest version"));
        }
        free(json);
    }
    InterlockedExchange(&g_updBusy, 0);
    updNotify();
    return 0;
}
static void checkUpdate(void) {
    if (InterlockedCompareExchange(&g_updBusy, 1, 0) != 0) return;
    g_updState = UPD_CHECKING;
    copyW(g_updateMsg, 240, tr(L"جارٍ التحقق من التحديث...",
                               L"Checking for updates..."));
    HANDLE t = CreateThread(NULL, 0, updateCheckThread, NULL, 0, NULL);
    if (t) CloseHandle(t);
    else { InterlockedExchange(&g_updBusy, 0); g_updState = UPD_ERROR; }
    if (g_hwnd) InvalidateRect(g_hwnd, NULL, FALSE);
}
static int hashFileSha256(const WCHAR *path, char outHex[65]) {
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL,
                           OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return 0;
    NgSha256 sha; ngShaInit(&sha);
    BYTE buf[65536]; DWORD read = 0;
    while (ReadFile(f, buf, sizeof(buf), &read, NULL) && read)
        ngShaUpdate(&sha, buf, read);
    CloseHandle(f);
    ngShaFinalHex(&sha, outHex);
    return 1;
}
static DWORD WINAPI updateDownloadThread(LPVOID arg) {
    (void)arg;
    g_updState = UPD_DOWNLOADING; g_updProgress = 0; g_updPrompted = 0;
    WCHAR tmpDir[MAX_PATH];
    GetTempPathW(MAX_PATH, tmpDir);
    _snwprintf(g_updPath, MAX_PATH, L"%sNITE-GEAR-update-%s.exe", tmpDir, g_updTag);
    WCHAR wurl[1024];
    MultiByteToWideChar(CP_UTF8, 0, g_updExeUrl, -1, wurl, 1024);
    HINTERNET net = InternetOpenW(L"NITE GEAR", INTERNET_OPEN_TYPE_PRECONFIG,
                                  NULL, NULL, 0);
    HINTERNET req = net ? InternetOpenUrlW(net, wurl, NULL, 0,
        INTERNET_FLAG_RELOAD | INTERNET_FLAG_SECURE, 0) : NULL;
    HANDLE f = req ? CreateFileW(g_updPath, GENERIC_WRITE, 0, NULL,
                                 CREATE_ALWAYS, 0, NULL) : INVALID_HANDLE_VALUE;
    int ok = 0;
    if (req && f != INVALID_HANDLE_VALUE) {
        DWORD total = 0, sz = sizeof(total), done = 0, read = 0;
        HttpQueryInfoW(req, HTTP_QUERY_CONTENT_LENGTH | HTTP_QUERY_FLAG_NUMBER,
                       &total, &sz, NULL);
        BYTE buf[65536];
        ok = 1;
        while (InternetReadFile(req, buf, sizeof(buf), &read) && read) {
            DWORD written = 0;
            if (!WriteFile(f, buf, read, &written, NULL) || written != read) {
                ok = 0; break;
            }
            done += read;
            if (total) {
                int pct = (int)((unsigned long long)done * 100 / total);
                if (pct != g_updProgress) { g_updProgress = pct; updNotify(); }
            }
        }
        if (total && done != total) ok = 0;
    }
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    if (req) InternetCloseHandle(req);
    if (net) InternetCloseHandle(net);
    if (!ok) {
        DeleteFileW(g_updPath);
        g_updState = UPD_ERROR;
        copyW(g_updateMsg, 240, tr(L"فشل تنزيل التحديث، جرّب مرة ثانية",
                                   L"Update download failed; try again"));
        InterlockedExchange(&g_updBusy, 0); updNotify(); return 0;
    }
    // verify against published checksums before offering install
    WCHAR wsums[1024];
    MultiByteToWideChar(CP_UTF8, 0, g_updSumsUrl, -1, wsums, 1024);
    char *sums = httpGet(wsums, NULL);
    char want[65] = "", got[65] = "";
    int verified = sums && ngSumsLookup(sums, "NITE-GEAR.exe", want) &&
                   hashFileSha256(g_updPath, got) && strcmp(want, got) == 0;
    if (sums) free(sums);
    if (!verified) {
        DeleteFileW(g_updPath);
        g_updState = UPD_ERROR;
        copyW(g_updateMsg, 240,
            tr(L"بصمة التحديث ما تطابقت، انحذف الملف وما تنفذ شيء",
               L"Checksum mismatch; file deleted, nothing executed"));
        InterlockedExchange(&g_updBusy, 0); updNotify(); return 0;
    }
    g_updProgress = 100;
    g_updState = UPD_READY;
    _snwprintf(g_updateMsg, 240,
        tr(L"تحديث %s اننزل وتحققت بصمته، جاهز للتثبيت",
           L"Update %s downloaded and checksum-verified"), g_updTag);
    InterlockedExchange(&g_updBusy, 0);
    updNotify();
    return 0;
}
static void downloadUpdate(void) {
    if (g_updState != UPD_AVAILABLE) return;
    if (InterlockedCompareExchange(&g_updBusy, 1, 0) != 0) return;
    HANDLE t = CreateThread(NULL, 0, updateDownloadThread, NULL, 0, NULL);
    if (t) CloseHandle(t);
    else InterlockedExchange(&g_updBusy, 0);
    if (g_hwnd) InvalidateRect(g_hwnd, NULL, FALSE);
}
// Self-replace with rollback: current -> .old, verified file -> current,
// launch new build, exit. Any failure restores the old executable.
static void installUpdate(void) {
    if (g_updState != UPD_READY) return;
    WCHAR exe[MAX_PATH], old[MAX_PATH];
    GetModuleFileNameW(NULL, exe, MAX_PATH);
    _snwprintf(old, MAX_PATH, L"%s.old", exe);
    DeleteFileW(old);
    if (!MoveFileExW(exe, old, MOVEFILE_REPLACE_EXISTING)) {
        _snwprintf(g_updateMsg, 240,
            tr(L"ما قدر يستبدل الملف الحالي، الملف المتحقق منه في: %s",
               L"Could not replace current file; verified file at: %s"), g_updPath);
        g_updState = UPD_ERROR;
        if (g_hwnd) InvalidateRect(g_hwnd, NULL, FALSE);
        return;
    }
    if (!CopyFileW(g_updPath, exe, FALSE)) {
        MoveFileExW(old, exe, MOVEFILE_REPLACE_EXISTING); // rollback
        copyW(g_updateMsg, 240,
            tr(L"فشل التثبيت ورجعنا للنسخة الحالية",
               L"Install failed; rolled back to current version"));
        g_updState = UPD_ERROR;
        if (g_hwnd) InvalidateRect(g_hwnd, NULL, FALSE);
        return;
    }
    DeleteFileW(g_updPath);
    ShellExecuteW(NULL, L"open", exe, L"--updated", NULL, SW_SHOWNORMAL);
    PostQuitMessage(0);
}
static void cleanupOldBuild(void) {
    WCHAR exe[MAX_PATH], old[MAX_PATH];
    GetModuleFileNameW(NULL, exe, MAX_PATH);
    _snwprintf(old, MAX_PATH, L"%s.old", exe);
    DeleteFileW(old); // best effort; previous build may still be exiting
}

// ---------- UI: NITE GEAR identity, GDI, capability-based ----------
#define C_BG      RGB(0x11,0x13,0x18)
#define C_SIDEBAR RGB(0x15,0x18,0x1E)
#define C_SURFACE RGB(0x1C,0x20,0x27)
#define C_ELEV    RGB(0x25,0x2A,0x32)
#define C_BORDER  RGB(0x30,0x36,0x40)
#define C_TEXT    RGB(0xEC,0xEE,0xE9)
#define C_TEXT2   RGB(0x9B,0xA2,0xAC)
#define C_MUTED   RGB(0x72,0x7A,0x85)
#define C_ACCENT  RGB(0xC5,0xDC,0x9B)
#define C_ACCENT_H RGB(0xD5,0xE7,0xB7)
#define C_ACCENT_D RGB(0x35,0x45,0x2C)
#define C_OK      RGB(0x9B,0xC8,0x78)
#define C_WARN    RGB(0xE6,0xB6,0x6A)
#define C_ERR     RGB(0xDF,0x77,0x77)
#define C_INFO    RGB(0x86,0xAF,0xCB)

#define MAX_HITS 160
typedef struct { RECT r; int id, arg, enabled; } Hit;
static Hit g_hits[MAX_HITS];
static int g_hitCount = 0, g_hoverId = -1, g_hoverArg = -1;
static int g_scroll = 0, g_contentH = 0, g_clientH = 0;
static int g_dragSlider = -1; // hit id being dragged
static float g_fade = 1.0f;
enum {
    HIT_NAV = 1, HIT_DEVICE_CYCLE, HIT_REFRESH, HIT_QUICK, HIT_DPI_PRESET,
    HIT_DPI_SLIDER, HIT_STAGE, HIT_STAGE_DEC, HIT_STAGE_INC, HIT_APPLY_STAGES,
    HIT_POLLING, HIT_WIN_SPEED, HIT_WIN_ACCEL, HIT_READ_MOUSE, HIT_BACKUP,
    HIT_RESTORE, HIT_BTN_ACTION, HIT_BTN_ENABLE, HIT_BTN_RESET, HIT_MACRO_DELAY,
    HIT_IDLE, HIT_LOWTHR, HIT_WARN_THR, HIT_CRIT_THR, HIT_NOTIFY_TOGGLE,
    HIT_PROFILE_SEL, HIT_PROFILE_NEW, HIT_PROFILE_DUP, HIT_PROFILE_DEL,
    HIT_PROFILE_APPLY, HIT_PROFILE_EXPORT, HIT_PROFILE_IMPORT, HIT_PROFILE_RENAME,
    HIT_COPY_REPORT, HIT_LANG, HIT_AUTOSTART, HIT_MIN_TRAY, HIT_START_MIN,
    HIT_QUIET_FS, HIT_REFRESH_SEC, HIT_UPDATE, HIT_OPEN_RELEASES,
    HIT_EXPORT_LOG, HIT_RESET_SETTINGS, HIT_EXPORT_HISTORY, HIT_AUTO_UPDATE
};
static void addHit(RECT r, int id, int arg, int enabled) {
    if (g_hitCount >= MAX_HITS) return;
    g_hits[g_hitCount].r = r; g_hits[g_hitCount].id = id;
    g_hits[g_hitCount].arg = arg; g_hits[g_hitCount].enabled = enabled;
    g_hitCount++;
}
static HFONT makeFont(int px, int bold) {
    return CreateFontW(-S(px), 0, 0, 0, bold ? FW_SEMIBOLD : FW_NORMAL,
                       0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY,
                       DEFAULT_PITCH, L"Segoe UI");
}
static void fillRectC(HDC dc, RECT r, COLORREF c) {
    HBRUSH b = CreateSolidBrush(c);
    FillRect(dc, &r, b);
    DeleteObject(b);
}
static void roundRectC(HDC dc, RECT r, int rad, COLORREF fill, COLORREF border) {
    HBRUSH b = CreateSolidBrush(fill);
    HPEN p = CreatePen(PS_SOLID, 1, border);
    HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, p);
    RoundRect(dc, r.left, r.top, r.right, r.bottom, S(rad), S(rad));
    SelectObject(dc, ob); SelectObject(dc, op);
    DeleteObject(b); DeleteObject(p);
}
static void textIn(HDC dc, const WCHAR *s, RECT r, COLORREF c, int px,
                   int bold, UINT fmt) {
    HFONT f = makeFont(px, bold);
    HGDIOBJ of = SelectObject(dc, f);
    SetTextColor(dc, c);
    SetBkMode(dc, TRANSPARENT);
    fmt |= DT_NOPREFIX;
    if (g_langAr && !(fmt & DT_CENTER)) fmt |= DT_RTLREADING;
    DrawTextW(dc, s, -1, &r, fmt);
    SelectObject(dc, of); DeleteObject(f);
}
static int textW(HDC dc, const WCHAR *s, int px, int bold) {
    HFONT f = makeFont(px, bold);
    HGDIOBJ of = SelectObject(dc, f);
    SIZE sz; GetTextExtentPoint32W(dc, s, (int)wcslen(s), &sz);
    SelectObject(dc, of); DeleteObject(f);
    return sz.cx;
}
// line icons, one stroke weight, drawn in a 20x20 box at (x,y)
static void drawIcon(HDC dc, int icon, int x, int y, COLORREF c) {
    HPEN p = CreatePen(PS_SOLID, S(2) > 1 ? S(2) : 1, c);
    HGDIOBJ op = SelectObject(dc, p);
    HGDIOBJ ob = SelectObject(dc, GetStockObject(NULL_BRUSH));
    int u = S(20);
    #define IX(v) (x + (v) * u / 20)
    #define IY(v) (y + (v) * u / 20)
    switch (icon) {
    case 0: // overview: grid
        Rectangle(dc, IX(3), IY(3), IX(9), IY(9));
        Rectangle(dc, IX(11), IY(3), IX(17), IY(9));
        Rectangle(dc, IX(3), IY(11), IX(9), IY(17));
        Rectangle(dc, IX(11), IY(11), IX(17), IY(17)); break;
    case 1: // sensitivity: gauge
        Arc(dc, IX(3), IY(4), IX(17), IY(18), IX(17), IY(11), IX(3), IY(11));
        MoveToEx(dc, IX(10), IY(11), NULL); LineTo(dc, IX(14), IY(7));
        Ellipse(dc, IX(9), IY(10), IX(11), IY(12)); break;
    case 2: // buttons: mouse
        RoundRect(dc, IX(6), IY(2), IX(14), IY(18), S(7), S(7));
        MoveToEx(dc, IX(10), IY(2), NULL); LineTo(dc, IX(10), IY(8)); break;
    case 3: // lighting: bulb
        Ellipse(dc, IX(5), IY(3), IX(15), IY(13));
        MoveToEx(dc, IX(8), IY(16), NULL); LineTo(dc, IX(12), IY(16));
        MoveToEx(dc, IX(8), IY(18), NULL); LineTo(dc, IX(12), IY(18)); break;
    case 4: // performance: bolt
        MoveToEx(dc, IX(11), IY(2), NULL); LineTo(dc, IX(5), IY(11));
        LineTo(dc, IX(10), IY(11)); LineTo(dc, IX(9), IY(18));
        LineTo(dc, IX(15), IY(9)); LineTo(dc, IX(10), IY(9));
        LineTo(dc, IX(11), IY(2)); break;
    case 5: // battery
        RoundRect(dc, IX(2), IY(6), IX(16), IY(14), S(3), S(3));
        MoveToEx(dc, IX(18), IY(9), NULL); LineTo(dc, IX(18), IY(11));
        { RECT r = {IX(4), IY(8), IX(11), IY(12)}; fillRectC(dc, r, c); } break;
    case 6: // profiles: layers
        MoveToEx(dc, IX(10), IY(3), NULL); LineTo(dc, IX(17), IY(7));
        LineTo(dc, IX(10), IY(11)); LineTo(dc, IX(3), IY(7));
        LineTo(dc, IX(10), IY(3));
        MoveToEx(dc, IX(3), IY(11), NULL); LineTo(dc, IX(10), IY(15));
        LineTo(dc, IX(17), IY(11)); break;
    case 7: // info
        Ellipse(dc, IX(3), IY(3), IX(17), IY(17));
        MoveToEx(dc, IX(10), IY(9), NULL); LineTo(dc, IX(10), IY(14));
        Ellipse(dc, IX(9), IY(6), IX(11), IY(8)); break;
    default: // settings: sliders
        MoveToEx(dc, IX(3), IY(6), NULL); LineTo(dc, IX(17), IY(6));
        Ellipse(dc, IX(12), IY(4), IX(16), IY(8));
        MoveToEx(dc, IX(3), IY(14), NULL); LineTo(dc, IX(17), IY(14));
        Ellipse(dc, IX(4), IY(12), IX(8), IY(16)); break;
    }
    #undef IX
    #undef IY
    SelectObject(dc, ob); SelectObject(dc, op); DeleteObject(p);
}
// neutral mouse illustration (vector, no fake product image)
static void drawMouseArt(HDC dc, RECT box, COLORREF accent) {
    int cx = (box.left + box.right) / 2, cy = (box.top + box.bottom) / 2;
    int w = S(74), h = S(118);
    RECT body = {cx - w/2, cy - h/2, cx + w/2, cy + h/2};
    roundRectC(dc, body, 36, C_ELEV, C_BORDER);
    HPEN p = CreatePen(PS_SOLID, 1, C_BORDER);
    HGDIOBJ op = SelectObject(dc, p);
    MoveToEx(dc, cx, body.top + S(6), NULL);
    LineTo(dc, cx, body.top + S(44));
    MoveToEx(dc, body.left + S(8), body.top + S(44), NULL);
    LineTo(dc, body.right - S(8), body.top + S(44));
    SelectObject(dc, op); DeleteObject(p);
    RECT wheel = {cx - S(4), body.top + S(14), cx + S(4), body.top + S(34)};
    roundRectC(dc, wheel, 4, accent, accent);
    RECT side1 = {body.left + S(5), cy - S(6), body.left + S(11), cy + S(16)};
    roundRectC(dc, side1, 3, C_BORDER, C_BORDER);
    RECT side2 = {body.left + S(5), cy + S(20), body.left + S(11), cy + S(38)};
    roundRectC(dc, side2, 3, C_BORDER, C_BORDER);
}
static const WCHAR *sectionName(int s) {
    switch (s) {
    case SEC_OVERVIEW: return tr(L"نظرة عامة", L"Overview");
    case SEC_SENS: return tr(L"الحساسية", L"Sensitivity");
    case SEC_BUTTONS: return tr(L"الأزرار", L"Buttons");
    case SEC_LIGHT: return tr(L"الإضاءة", L"Lighting");
    case SEC_PERF: return tr(L"الأداء", L"Performance");
    case SEC_BATTERY: return tr(L"البطارية والطاقة", L"Battery & Power");
    case SEC_PROFILES: return tr(L"الملفات الشخصية", L"Profiles");
    case SEC_INFO: return tr(L"معلومات الجهاز", L"Device Information");
    default: return tr(L"الإعدادات", L"Settings");
    }
}
static const WCHAR *supportText(Device *d) {
    if (!d) return tr(L"لا جهاز", L"No device");
    if (d->controlState >= 3) return tr(L"مستوى 3: تحكم مؤكد بالكتابة وإعادة القراءة",
                                        L"Level 3: write-verified control");
    if (d->controlState == 2) return tr(L"مستوى 2: تحكم مقروء من الجهاز",
                                        L"Level 2: control read from device");
    if (d->controlState == 1)
        return d->protocol == PROTO_RAZER
            ? tr(L"مستوى 1: بطارية ومراقبة", L"Level 1: battery & monitoring")
            : tr(L"مستوى 1: بطارية (بانتظار اختبار عتاد)",
                 L"Level 1: battery (awaiting hardware test)");
    return tr(L"مستوى 1: تعرّف واتصال فقط", L"Level 1: detection only");
}
static const WCHAR *connText(Device *d) {
    if (!d) return L"";
    switch (d->source) {
    case 0: return tr(L"بلوتوث", L"Bluetooth");
    case 1: return tr(L"بلوتوث LE", L"Bluetooth LE");
    case 5: return tr(L"USB سلكي", L"USB wired");
    case 6: return tr(L"مستقبل 2.4GHz", L"2.4GHz receiver");
    default: return L"USB";
    }
}
static const WCHAR *protoText(Device *d) {
    if (!d) return L"";
    switch (d->protocol) {
    case PROTO_RAZER: return L"Razer HID";
    case PROTO_LOGITECH: return L"Logitech HID++";
    case PROTO_STEELSERIES: return L"SteelSeries";
    case PROTO_COMPX: return tr(L"عائلة Compx الصينية", L"Compx family");
    case PROTO_ENDGAME: return L"Endgame Gear";
    case PROTO_HYPERX: return L"HyperX";
    case PROTO_SINOWEALTH: return tr(L"عائلة Sinowealth", L"Sinowealth family");
    case PROTO_KEYCHRON: return L"Keychron";
    case PROTO_HID_BATTERY: return tr(L"بطارية HID قياسية", L"Standard HID battery");
    case PROTO_BLUETOOTH: return L"Bluetooth";
    default: return tr(L"HID عام (قراءة فقط)", L"Generic HID (read-only)");
    }
}
static int canControlDpi(Device *d) {
    return d && (d->protocol == PROTO_RAZER || d->protocol == PROTO_LOGITECH);
}
static int canControlPolling(Device *d) {
    return d && d->protocol == PROTO_RAZER;
}
// generic controls
static void drawButton(HDC dc, RECT r, const WCHAR *label, int id, int arg,
                       int enabled, int primary) {
    int hover = enabled && g_hoverId == id && g_hoverArg == arg;
    COLORREF fill = !enabled ? C_SURFACE
                  : primary ? (hover ? C_ACCENT_H : C_ACCENT)
                  : hover ? C_ELEV : C_SURFACE;
    COLORREF tc = !enabled ? C_MUTED : primary ? RGB(0x17,0x1B,0x17) : C_TEXT;
    roundRectC(dc, r, 8, fill, primary ? fill : C_BORDER);
    textIn(dc, label, r, tc, 13, primary, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    addHit(r, id, arg, enabled);
}
static void drawToggle(HDC dc, RECT r, const WCHAR *label, int on, int id, int enabled) {
    textIn(dc, label, r, enabled ? C_TEXT : C_MUTED, 13, 0,
           (g_langAr ? DT_RIGHT : DT_LEFT) | DT_VCENTER | DT_SINGLELINE);
    int tw = S(44), th = S(24);
    RECT track = g_langAr ? (RECT){r.left, r.top + (r.bottom - r.top - th)/2,
                                   r.left + tw, r.top + (r.bottom - r.top + th)/2}
                          : (RECT){r.right - tw, r.top + (r.bottom - r.top - th)/2,
                                   r.right, r.top + (r.bottom - r.top + th)/2};
    roundRectC(dc, track, 12, on ? C_ACCENT_D : C_ELEV, C_BORDER);
    int knob = S(18);
    int kx = on ? (g_langAr ? track.left + S(3) : track.right - knob - S(3))
                : (g_langAr ? track.right - knob - S(3) : track.left + S(3));
    RECT kr = {kx, track.top + S(3), kx + knob, track.top + S(3) + knob};
    roundRectC(dc, kr, 9, on ? C_ACCENT : C_TEXT2, on ? C_ACCENT : C_TEXT2);
    addHit(r, id, 0, enabled);
}
static void drawSlider(HDC dc, RECT r, int value, int minV, int maxV,
                       int id, int enabled) {
    int cy = (r.top + r.bottom) / 2;
    RECT track = {r.left, cy - S(3), r.right, cy + S(3)};
    roundRectC(dc, track, 3, C_ELEV, C_ELEV);
    float frac = maxV > minV ? (float)(value - minV) / (maxV - minV) : 0;
    if (frac < 0) frac = 0; if (frac > 1) frac = 1;
    int fillW = (int)((r.right - r.left) * frac);
    RECT fill = g_langAr ? (RECT){r.right - fillW, track.top, r.right, track.bottom}
                         : (RECT){r.left, track.top, r.left + fillW, track.bottom};
    if (fillW > 0) roundRectC(dc, fill, 3, enabled ? C_ACCENT : C_MUTED,
                              enabled ? C_ACCENT : C_MUTED);
    int kx = g_langAr ? r.right - fillW : r.left + fillW;
    RECT knob = {kx - S(9), cy - S(9), kx + S(9), cy + S(9)};
    roundRectC(dc, knob, 9, enabled ? C_TEXT : C_MUTED, C_BORDER);
    addHit(r, id, 0, enabled);
}
static void drawCard(HDC dc, RECT r) { roundRectC(dc, r, 12, C_SURFACE, C_BORDER); }
static void drawUnsupported(HDC dc, RECT r, const WCHAR *title, const WCHAR *body) {
    drawCard(dc, r);
    RECT t = {r.left + S(20), r.top + S(16), r.right - S(20), r.top + S(42)};
    textIn(dc, title, t, C_WARN, 15, 1,
           (g_langAr ? DT_RIGHT : DT_LEFT) | DT_SINGLELINE);
    RECT b = {r.left + S(20), r.top + S(46), r.right - S(20), r.bottom - S(12)};
    textIn(dc, body, b, C_TEXT2, 13, 0,
           (g_langAr ? DT_RIGHT : DT_LEFT) | DT_WORDBREAK);
}

// ---------- section painting ----------
static int g_winSpeed = 10, g_winAccel = 1;
static void readWindowsPointer(void) {
    int speed = 10;
    if (SystemParametersInfoW(SPI_GETMOUSESPEED, 0, &speed, 0)) g_winSpeed = speed;
    int accel[3] = {0,0,0};
    if (SystemParametersInfoW(SPI_GETMOUSE, 0, accel, 0)) g_winAccel = accel[2] ? 1 : 0;
}
static void applyWindowsPointer(void) {
    SystemParametersInfoW(SPI_SETMOUSESPEED, 0, (PVOID)(INT_PTR)g_winSpeed,
                         SPIF_SENDCHANGE);
    int accel[3] = {0, 0, g_winAccel ? 1 : 0};
    SystemParametersInfoW(SPI_SETMOUSE, 0, accel, SPIF_SENDCHANGE);
}
typedef struct { HDC dc; int x, w, y; } Layout;
static RECT rowRect(Layout *L, int h) {
    RECT r = {L->x, L->y, L->x + L->w, L->y + S(h)};
    L->y += S(h);
    return r;
}
static void gap(Layout *L, int h) { L->y += S(h); }
static void sectionTitle(Layout *L, const WCHAR *t, const WCHAR *sub) {
    RECT r = rowRect(L, 34);
    textIn(L->dc, t, r, C_TEXT, 24, 1, (g_langAr ? DT_RIGHT : DT_LEFT) | DT_SINGLELINE);
    if (sub) {
        RECT s = rowRect(L, 22);
        textIn(L->dc, sub, s, C_TEXT2, 13, 0, (g_langAr ? DT_RIGHT : DT_LEFT) | DT_SINGLELINE);
    }
    gap(L, 10);
}
static void statCard(HDC dc, RECT r, const WCHAR *label, const WCHAR *value,
                     COLORREF vc) {
    drawCard(dc, r);
    RECT l = {r.left + S(16), r.top + S(12), r.right - S(16), r.top + S(32)};
    textIn(dc, label, l, C_MUTED, 11, 1, (g_langAr ? DT_RIGHT : DT_LEFT) | DT_SINGLELINE);
    RECT v = {r.left + S(16), r.top + S(34), r.right - S(16), r.bottom - S(8)};
    textIn(dc, value, v, vc, 22, 1, (g_langAr ? DT_RIGHT : DT_LEFT) | DT_SINGLELINE);
}
static void paintOverview(Layout *L) {
    Device *d = selDev();
    sectionTitle(L, sectionName(SEC_OVERVIEW),
                 tr(L"كل شيء تحت السيطرة.", L"Everything under control."));
    if (!d) {
        RECT r = rowRect(L, 150);
        drawUnsupported(L->dc, r, tr(L"لا ماوس ظاهر", L"No mouse found"),
            g_scanning ? tr(L"جارٍ البحث عن الماوسات المتصلة...",
                            L"Searching for connected mice...")
                       : tr(L"وصّل ماوسك بسلك أو مستقبل أو بلوتوث ثم اضغط تحديث. الماوس المجهول يظهر هنا باسمه حتى لو بطاريته غير معروضة.",
                            L"Connect your mouse by cable, receiver or Bluetooth, then refresh. Unknown mice still appear here by name."));
        return;
    }
    RECT card = rowRect(L, 190);
    drawCard(L->dc, card);
    int artW = S(190);
    RECT art = g_langAr ? (RECT){card.left, card.top, card.left + artW, card.bottom}
                        : (RECT){card.right - artW, card.top, card.right, card.bottom};
    drawMouseArt(L->dc, art, C_ACCENT);
    int tx0 = g_langAr ? card.left + artW + S(8) : card.left + S(24);
    int tx1 = g_langAr ? card.right - S(24) : card.right - artW - S(8);
    RECT eyebrow = {tx0, card.top + S(22), tx1, card.top + S(42)};
    textIn(L->dc, tr(L"الجهاز المتصل", L"CONNECTED DEVICE"), eyebrow, C_MUTED, 11, 1,
           (g_langAr ? DT_RIGHT : DT_LEFT) | DT_SINGLELINE);
    RECT nm = {tx0, card.top + S(44), tx1, card.top + S(80)};
    textIn(L->dc, d->name, nm, C_TEXT, 24, 1,
           (g_langAr ? DT_RIGHT : DT_LEFT) | DT_SINGLELINE | DT_END_ELLIPSIS);
    WCHAR sub[200];
    _snwprintf(sub, 200, L"%s • %s • %s", d->brand[0] ? d->brand : tr(L"شركة غير معروفة", L"Unknown brand"),
               connText(d), supportText(d));
    RECT sr = {tx0, card.top + S(84), tx1, card.top + S(108)};
    textIn(L->dc, sub, sr, C_TEXT2, 13, 0,
           (g_langAr ? DT_RIGHT : DT_LEFT) | DT_SINGLELINE | DT_END_ELLIPSIS);
    WCHAR tag[80];
    _snwprintf(tag, 80, L"%s  %04X:%s", protoText(d), d->vid,
               d->pid[0] ? d->pid : L"----");
    int tw = textW(L->dc, tag, 11, 0) + S(20);
    RECT trr = g_langAr ? (RECT){tx1 - tw, card.top + S(120), tx1, card.top + S(146)}
                        : (RECT){tx0, card.top + S(120), tx0 + tw, card.top + S(146)};
    roundRectC(L->dc, trr, 6, C_ELEV, C_BORDER);
    textIn(L->dc, tag, trr, C_TEXT2, 11, 0, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    gap(L, 14);
    RECT stats = rowRect(L, 92);
    int sw = (L->w - S(24)) / 3;
    WCHAR v1[32], v2[32], v3[32];
    if (d->dpi > 0) _snwprintf(v1, 32, L"%d", d->dpi); else copyW(v1, 32, L"—");
    if (d->polling > 0) _snwprintf(v2, 32, L"%d Hz", d->polling); else copyW(v2, 32, L"—");
    if (d->percent >= 0) _snwprintf(v3, 32, L"%d%%%s", d->percent,
                                   d->charging == 1 ? tr(L" يشحن", L" charging") : L"");
    else copyW(v3, 32, tr(L"غير معروضة", L"Not exposed"));
    for (int i = 0; i < 3; i++) {
        int idx = g_langAr ? 2 - i : i;
        RECT r = {L->x + idx * (sw + S(12)), stats.top,
                  L->x + idx * (sw + S(12)) + sw, stats.bottom};
        statCard(L->dc, r,
                 i == 0 ? L"DPI" : i == 1 ? tr(L"معدل الاستجابة", L"Polling rate")
                                          : tr(L"البطارية", L"Battery"),
                 i == 0 ? v1 : i == 1 ? v2 : v3,
                 i == 2 && d->percent >= 0 && d->percent <= g_critThr ? C_ERR
                 : i == 2 && d->percent >= 0 && d->percent <= g_warnThr ? C_WARN
                 : C_TEXT);
    }
    gap(L, 18);
    RECT h = rowRect(L, 26);
    textIn(L->dc, tr(L"إعدادات سريعة", L"Quick settings"), h, C_TEXT, 15, 1,
           (g_langAr ? DT_RIGHT : DT_LEFT) | DT_SINGLELINE);
    gap(L, 6);
    static const int quickSecs[6] = {SEC_SENS, SEC_BUTTONS, SEC_LIGHT,
                                     SEC_PERF, SEC_BATTERY, SEC_PROFILES};
    int qw = (L->w - S(24)) / 3;
    for (int row = 0; row < 2; row++) {
        RECT qr = rowRect(L, 92);
        for (int col = 0; col < 3; col++) {
            int i = row * 3 + col;
            int sec = quickSecs[i];
            int idx = g_langAr ? 2 - col : col;
            RECT r = {L->x + idx * (qw + S(12)), qr.top,
                      L->x + idx * (qw + S(12)) + qw, qr.bottom};
            int hover = g_hoverId == HIT_QUICK && g_hoverArg == sec;
            roundRectC(L->dc, r, 11, hover ? C_ELEV : C_SURFACE,
                       hover ? C_ACCENT_D : C_BORDER);
            int ix = g_langAr ? r.right - S(40) : r.left + S(18);
            drawIcon(L->dc, sec, ix, r.top + S(16), C_ACCENT);
            RECT t = {r.left + S(16), r.top + S(46), r.right - S(16), r.top + S(68)};
            textIn(L->dc, sectionName(sec), t, C_TEXT, 14, 1,
                   (g_langAr ? DT_RIGHT : DT_LEFT) | DT_SINGLELINE);
            RECT s2 = {r.left + S(16), r.top + S(66), r.right - S(16), r.bottom - S(6)};
            textIn(L->dc, tr(L"اضبط الإعدادات", L"Configure settings"), s2,
                   C_MUTED, 11, 0, (g_langAr ? DT_RIGHT : DT_LEFT) | DT_SINGLELINE);
            addHit(r, HIT_QUICK, sec, 1);
        }
        gap(L, 12);
    }
}
static void paintSensitivity(Layout *L) {
    Device *d = selDev();
    sectionTitle(L, sectionName(SEC_SENS),
                 tr(L"DPI العتاد منفصل تمامًا عن سرعة مؤشر ويندوز.",
                    L"Hardware DPI is separate from Windows pointer speed."));
    if (!d) { RECT r = rowRect(L, 110);
        drawUnsupported(L->dc, r, tr(L"لا ماوس", L"No mouse"),
            tr(L"وصّل ماوسًا أولًا.", L"Connect a mouse first.")); return; }
    int canDpi = canControlDpi(d);
    RECT card = rowRect(L, canDpi ? 210 : 150);
    drawCard(L->dc, card);
    RECT t = {card.left + S(20), card.top + S(16), card.right - S(20), card.top + S(42)};
    WCHAR title[128];
    _snwprintf(title, 128, L"%s — DPI %s", tr(L"حساسية العتاد", L"Hardware sensitivity"),
               d->dpi > 0 ? L"" : tr(L"(غير مقروء بعد)", L"(not read yet)"));
    textIn(L->dc, title, t, C_TEXT, 15, 1, (g_langAr ? DT_RIGHT : DT_LEFT) | DT_SINGLELINE);
    if (!canDpi) {
        RECT b = {card.left + S(20), card.top + S(50), card.right - S(20), card.bottom - S(14)};
        textIn(L->dc, tr(L"هذا الماوس لا يعرض بروتوكول DPI موثقًا عندنا بعد، فما فيه سلايدر شكلي. جرّب زر DPI على الماوس نفسه، أو اضبط سرعة مؤشر ويندوز تحت. التحكم يتوسع شركة شركة باختبار جهاز حقيقي.",
                         L"This mouse does not expose a documented DPI protocol we can verify yet, so there is no fake slider. Use its DPI button, or Windows pointer speed below. Control expands brand by brand with real hardware tests."),
               b, C_TEXT2, 13, 0, (g_langAr ? DT_RIGHT : DT_LEFT) | DT_WORDBREAK);
    } else {
        WCHAR val[32]; _snwprintf(val, 32, L"%d DPI", d->dpi > 0 ? d->dpi : 1600);
        RECT v = {card.left + S(20), card.top + S(44), card.right - S(20), card.top + S(76)};
        textIn(L->dc, val, v, C_ACCENT, 24, 1, (g_langAr ? DT_RIGHT : DT_LEFT) | DT_SINGLELINE);
        RECT sl = {card.left + S(24), card.top + S(84), card.right - S(24), card.top + S(116)};
        drawSlider(L->dc, sl, d->dpi > 0 ? d->dpi : 1600, 400, 6400, HIT_DPI_SLIDER, 1);
        static const int presets[8] = {400,800,1200,1600,2400,3200,4800,6400};
        int bw = (L->w - S(40) - S(7 * 8)) / 8;
        for (int i = 0; i < 8; i++) {
            int idx = g_langAr ? 7 - i : i;
            RECT r = {card.left + S(20) + idx * (bw + S(8)), card.top + S(128),
                      card.left + S(20) + idx * (bw + S(8)) + bw, card.top + S(164)};
            WCHAR lbl[16]; _snwprintf(lbl, 16, L"%d", presets[i]);
            drawButton(L->dc, r, lbl, HIT_DPI_PRESET, presets[i], 1,
                       d->dpi == presets[i]);
        }
        RECT rb = g_langAr ? (RECT){card.left + S(20), card.top + S(172), card.left + S(190), card.bottom - S(10)}
                           : (RECT){card.right - S(190), card.top + S(172), card.right - S(20), card.bottom - S(10)};
        drawButton(L->dc, rb, tr(L"اقرأ من الماوس", L"Read from mouse"),
                   HIT_READ_MOUSE, 0, 1, 0);
    }
    gap(L, 14);
    if (d->protocol == PROTO_RAZER) {
        RECT sc = rowRect(L, 190);
        drawCard(L->dc, sc);
        RECT st = {sc.left + S(20), sc.top + S(16), sc.right - S(20), sc.top + S(42)};
        textIn(L->dc, tr(L"مراحل DPI على ذاكرة الماوس (زر التبديل)",
                         L"DPI stages on mouse memory (stage button)"),
               st, C_TEXT, 15, 1, (g_langAr ? DT_RIGHT : DT_LEFT) | DT_SINGLELINE);
        int bw = (L->w - S(40) - S(4 * 10)) / 5;
        for (int i = 0; i < 5; i++) {
            int idx = g_langAr ? 4 - i : i;
            RECT r = {sc.left + S(20) + idx * (bw + S(10)), sc.top + S(54),
                      sc.left + S(20) + idx * (bw + S(10)) + bw, sc.top + S(104)};
            int active = d->activeStage == i;
            roundRectC(L->dc, r, 10, active ? C_ACCENT_D : C_ELEV,
                       active ? C_ACCENT : C_BORDER);
            WCHAR lbl[32]; _snwprintf(lbl, 32, L"%d", d->stages[i]);
            RECT lr = {r.left, r.top + S(8), r.right, r.top + S(34)};
            textIn(L->dc, lbl, lr, active ? C_ACCENT_H : C_TEXT, 17, 1,
                   DT_CENTER | DT_SINGLELINE);
            RECT sr2 = {r.left, r.top + S(32), r.right, r.bottom - S(4)};
            WCHAR sl2[32]; _snwprintf(sl2, 32, L"%s %d", tr(L"مرحلة", L"Stage"), i + 1);
            textIn(L->dc, sl2, sr2, C_MUTED, 11, 0, DT_CENTER | DT_SINGLELINE);
            addHit(r, HIT_STAGE, i, 1);
        }
        RECT dec = {sc.left + S(20), sc.top + S(118), sc.left + S(120), sc.top + S(154)};
        RECT inc = {sc.left + S(130), sc.top + S(118), sc.left + S(230), sc.top + S(154)};
        if (g_langAr) { dec = (RECT){sc.right - S(120), sc.top + S(118), sc.right - S(20), sc.top + S(154)};
                        inc = (RECT){sc.right - S(230), sc.top + S(118), sc.right - S(130), sc.top + S(154)}; }
        drawButton(L->dc, dec, L"− 100", HIT_STAGE_DEC, 0, 1, 0);
        drawButton(L->dc, inc, L"+ 100", HIT_STAGE_INC, 0, 1, 0);
        RECT ap = g_langAr ? (RECT){sc.left + S(20), sc.top + S(118), sc.left + S(250), sc.top + S(154)}
                           : (RECT){sc.right - S(250), sc.top + S(118), sc.right - S(20), sc.top + S(154)};
        drawButton(L->dc, ap, tr(L"اكتب المراحل على الماوس", L"Write stages to mouse"),
                   HIT_APPLY_STAGES, 0, 1, 1);
        RECT note = {sc.left + S(20), sc.top + S(160), sc.right - S(20), sc.bottom - S(6)};
        textIn(L->dc, d->stagesFromMouse
               ? tr(L"المراحل مقروءة من الماوس. عدّل ثم اكتب، وتتأكد بإعادة القراءة.",
                    L"Stages read from the mouse. Edit, write, verified by read-back.")
               : tr(L"اضغط «اقرأ من الماوس» فوق لجلب المراحل الحالية قبل الكتابة.",
                    L"Press Read from mouse above to fetch current stages before writing."),
               note, C_MUTED, 11, 0, (g_langAr ? DT_RIGHT : DT_LEFT) | DT_SINGLELINE);
        gap(L, 14);
    }
    RECT wc = rowRect(L, 190);
    drawCard(L->dc, wc);
    RECT wt = {wc.left + S(20), wc.top + S(16), wc.right - S(20), wc.top + S(42)};
    textIn(L->dc, tr(L"إعدادات ويندوز (ليست DPI عتاد)", L"Windows settings (not hardware DPI)"),
           wt, C_INFO, 15, 1, (g_langAr ? DT_RIGHT : DT_LEFT) | DT_SINGLELINE);
    WCHAR wv[64];
    _snwprintf(wv, 64, L"%s: %d / 20", tr(L"سرعة المؤشر", L"Pointer speed"), g_winSpeed);
    RECT wvr = {wc.left + S(20), wc.top + S(48), wc.right - S(20), wc.top + S(74)};
    textIn(L->dc, wv, wvr, C_TEXT, 14, 0, (g_langAr ? DT_RIGHT : DT_LEFT) | DT_SINGLELINE);
    RECT wsl = {wc.left + S(24), wc.top + S(78), wc.right - S(24), wc.top + S(110)};
    drawSlider(L->dc, wsl, g_winSpeed, 1, 20, HIT_WIN_SPEED, 1);
    RECT tg = {wc.left + S(20), wc.top + S(122), wc.right - S(20), wc.top + S(158)};
    drawToggle(L->dc, tg, tr(L"تحسين دقة المؤشر (تسارع ويندوز)",
                             L"Enhance pointer precision (Windows acceleration)"),
               g_winAccel, HIT_WIN_ACCEL, 1);
}
static const WCHAR *btnActionName(int a) {
    switch (a) {
    case 1: return tr(L"رجوع", L"Back");
    case 2: return tr(L"تقدم", L"Forward");
    case 3: return tr(L"نقرة وسطى", L"Middle click");
    case 4: return tr(L"نسخ Ctrl+C", L"Copy Ctrl+C");
    case 5: return tr(L"لصق Ctrl+V", L"Paste Ctrl+V");
    case 6: return tr(L"كتم الصوت", L"Mute");
    case 7: return tr(L"تشغيل/إيقاف", L"Play/Pause");
    case 8: return tr(L"معطّل", L"Disabled");
    case 9: return tr(L"ماكرو نسخ+لصق", L"Macro copy+paste");
    default: return tr(L"افتراضي", L"Default");
    }
}
static void paintButtons(Layout *L) {
    sectionTitle(L, sectionName(SEC_BUTTONS),
                 tr(L"إعادة تعيين برمجية على هذا الكمبيوتر. النقرتان الأساسيتان محميتان دائمًا.",
                    L"Software remapping on this PC. Primary clicks are always protected."));
    RECT card = rowRect(L, 330);
    drawCard(L->dc, card);
    int artW = S(170);
    RECT art = g_langAr ? (RECT){card.left, card.top, card.left + artW, card.bottom}
                        : (RECT){card.right - artW, card.top, card.right, card.bottom};
    drawMouseArt(L->dc, art, C_ACCENT);
    int tx0 = g_langAr ? card.left + artW + S(8) : card.left + S(20);
    int tx1 = g_langAr ? card.right - S(20) : card.right - artW - S(8);
    RECT tg = {tx0, card.top + S(16), tx1, card.top + S(54)};
    drawToggle(L->dc, tg, tr(L"تفعيل إعادة التعيين", L"Enable remapping"),
               g_btnEnabled, HIT_BTN_ENABLE, 1);
    static const WCHAR *btnNamesAr[3] = {L"الزر الأوسط (العجلة)", L"الزر الجانبي الخلفي", L"الزر الجانبي الأمامي"};
    static const WCHAR *btnNamesEn[3] = {L"Middle button (wheel)", L"Side back button", L"Side forward button"};
    for (int i = 0; i < 3; i++) {
        int y = card.top + S(70 + i * 62);
        RECT lr = {tx0, y, tx1, y + S(26)};
        textIn(L->dc, g_langAr ? btnNamesAr[i] : btnNamesEn[i], lr, C_TEXT, 14, 1,
               (g_langAr ? DT_RIGHT : DT_LEFT) | DT_SINGLELINE);
        RECT br = {tx0, y + S(28), tx1, y + S(58)};
        WCHAR lbl[96];
        _snwprintf(lbl, 96, L"%s  ‹ ›", btnActionName(g_btnAction[i]));
        drawButton(L->dc, br, lbl, HIT_BTN_ACTION, i, g_btnEnabled, 0);
    }
    RECT dr = {tx0, card.top + S(262), tx1, card.top + S(292)};
    WCHAR dl[96];
    _snwprintf(dl, 96, L"%s: %d ms  ‹ ›", tr(L"تأخير الماكرو", L"Macro delay"), g_macroDelayMs);
    drawButton(L->dc, dr, dl, HIT_MACRO_DELAY, 0, g_btnEnabled, 0);
    gap(L, 14);
    RECT note = rowRect(L, 96);
    drawUnsupported(L->dc, note, tr(L"حدود صريحة", L"Honest limits"),
        tr(L"إعادة التعيين تعمل ما دام NITE GEAR شغالًا، وما تنكتب على ذاكرة الماوس. ما فيه حقن ألعاب ولا تلاعب ذاكرة ولا تجاوز حماية. اضغط الزر لتغيير فعله، و«إعادة الافتراضي» يرجع كل شيء.",
           L"Remapping works while NITE GEAR runs; nothing is written to mouse memory. No game injection, memory manipulation, or anti-cheat bypass. Click a button to cycle its action."));
    gap(L, 12);
    RECT rb = rowRect(L, 44);
    drawButton(L->dc, rb, tr(L"إعادة الافتراضي", L"Reset to default"),
               HIT_BTN_RESET, 0, 1, 0);
}
static void paintLighting(Layout *L) {
    Device *d = selDev();
    sectionTitle(L, sectionName(SEC_LIGHT),
                 tr(L"إضاءة فقط حيث يدعمها العتاد فعلًا.",
                    L"Lighting only where hardware truly supports it."));
    RECT r = rowRect(L, 170);
    if (!d) drawUnsupported(L->dc, r, tr(L"لا ماوس", L"No mouse"),
                            tr(L"وصّل ماوسًا أولًا.", L"Connect a mouse first."));
    else if (!d->hasRgb) {
        WCHAR body[320];
        _snwprintf(body, 320,
            tr(L"%s ما فيه إضاءة RGB معروفة، فما فيه أزرار ألوان شكلية. إذا ماوسك يضيء فعلًا وما ظهر هنا، ذا حدّ تعرّفنا الحالي ويتوسع باختبار عتاد.",
               L"%s has no known RGB lighting, so there are no fake color controls. If your mouse does light up, that is a current recognition limit, expanded with hardware tests."),
            d->name);
        drawUnsupported(L->dc, r, tr(L"لا إضاءة في هذا الماوس", L"No lighting on this mouse"), body);
    } else {
        WCHAR body[320];
        _snwprintf(body, 320,
            tr(L"%s فيه RGB، لكن بروتوكول كتابة الإضاءة له ما تأكد عندنا على عتاد حقيقي بعد، فما نرسل أوامر عمياء. استعمل زر الإضاءة على الماوس أو تطبيق الشركة مؤقتًا، وذا القسم يفتح أول ما يتوثق البروتوكول ويُختبر.",
               L"%s has RGB, but its lighting write protocol is not verified on real hardware yet, so we send no blind commands. Use the mouse button or vendor app for now; this section opens once verified."),
            d->name);
        drawUnsupported(L->dc, r, tr(L"RGB موجود، التحكم غير مؤكد بعد",
                                     L"RGB present, control not verified yet"), body);
    }
}

static void paintPerformance(Layout *L) {
    Device *d = selDev();
    sectionTitle(L, sectionName(SEC_PERF),
                 tr(L"معدل استجابة وطاقة، بلا وعود FPS.",
                    L"Polling and power, no FPS promises."));
    if (!d) { RECT r = rowRect(L, 110);
        drawUnsupported(L->dc, r, tr(L"لا ماوس", L"No mouse"),
            tr(L"وصّل ماوسًا أولًا.", L"Connect a mouse first.")); return; }
    RECT card = rowRect(L, 300);
    drawCard(L->dc, card);
    RECT t = {card.left + S(20), card.top + S(16), card.right - S(20), card.top + S(42)};
    WCHAR title[128];
    _snwprintf(title, 128, L"%s%s", tr(L"معدل الاستجابة", L"Polling rate"),
               d->polling > 0 ? L"" : tr(L" (غير مقروء بعد)", L" (not read yet)"));
    textIn(L->dc, title, t, C_TEXT, 15, 1, (g_langAr ? DT_RIGHT : DT_LEFT) | DT_SINGLELINE);
    if (!canControlPolling(d)) {
        RECT b = {card.left + S(20), card.top + S(50), card.right - S(20), card.top + S(120)};
        textIn(L->dc, tr(L"تغيير معدل الاستجابة متاح حاليًا لماوسات Razer المؤكدة فقط. ماوسك يبقى على معدله الحالي، وذا ما يأثر على القراءة والبطارية.",
                         L"Polling changes are currently available for verified Razer mice only. Your mouse keeps its current rate; monitoring still works."),
               b, C_TEXT2, 13, 0, (g_langAr ? DT_RIGHT : DT_LEFT) | DT_WORDBREAK);
    } else {
        static const int rates[3] = {125, 500, 1000};
        int bw = (L->w - S(40) - S(20)) / 3;
        for (int i = 0; i < 3; i++) {
            int idx = g_langAr ? 2 - i : i;
            RECT r = {card.left + S(20) + idx * (bw + S(10)), card.top + S(54),
                      card.left + S(20) + idx * (bw + S(10)) + bw, card.top + S(100)};
            WCHAR lbl[24]; _snwprintf(lbl, 24, L"%d Hz", rates[i]);
            drawButton(L->dc, r, lbl, HIT_POLLING, rates[i], 1, d->polling == rates[i]);
        }
        WCHAR idle[96], low[96];
        _snwprintf(idle, 96, L"%s: %s  ‹ ›", tr(L"نوم الخمول", L"Idle sleep"),
                   d->idleSec > 0 ? L"" : tr(L"غير مقروء", L"not read"));
        if (d->idleSec > 0) _snwprintf(idle, 96, L"%s: %d %s  ‹ ›",
            tr(L"نوم الخمول", L"Idle sleep"), d->idleSec / 60, tr(L"دقيقة", L"min"));
        RECT ir = {card.left + S(20), card.top + S(118), card.right - S(20), card.top + S(158)};
        drawButton(L->dc, ir, idle, HIT_IDLE, 0, 1, 0);
        if (d->lowThr >= 0) _snwprintf(low, 96, L"%s: %d%%  ‹ ›",
            tr(L"حد توفير الطاقة بالماوس", L"Mouse low-power threshold"), d->lowThr);
        else _snwprintf(low, 96, L"%s: %s  ‹ ›",
            tr(L"حد توفير الطاقة بالماوس", L"Mouse low-power threshold"),
            tr(L"غير مقروء", L"not read"));
        RECT lr = {card.left + S(20), card.top + S(168), card.right - S(20), card.top + S(208)};
        drawButton(L->dc, lr, low, HIT_LOWTHR, 0, 1, 0);
    }
    RECT rb = {card.left + S(20), card.bottom - S(62),
               card.left + S(20) + (L->w - S(52)) / 2, card.bottom - S(16)};
    RECT rs = {rb.right + S(12), card.bottom - S(62), card.right - S(20), card.bottom - S(16)};
    drawButton(L->dc, rb, tr(L"نسخة احتياطية", L"Backup settings"), HIT_BACKUP, 0,
               d->protocol == PROTO_RAZER, 0);
    drawButton(L->dc, rs, tr(L"استرجاع النسخة", L"Restore backup"), HIT_RESTORE, 0,
               d->protocol == PROTO_RAZER && d->hasBackup, 0);
    gap(L, 14);
    RECT rc = rowRect(L, 120);
    drawCard(L->dc, rc);
    PROCESS_MEMORY_COUNTERS pmc; memset(&pmc, 0, sizeof(pmc));
    pmc.cb = sizeof(pmc);
    GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc));
    WCHAR body[256];
    _snwprintf(body, 256,
        tr(L"استهلاك NITE GEAR الآن: ذاكرة %.1f MB، فحص كل %d ثانية على خيط خلفي، بلا خدمات خلفية. ما ندّعي صفر تأثير؛ ذا قياس فعلي من ويندوز.",
           L"NITE GEAR now: %.1f MB memory, scan every %ds on a background thread, no background services. Measured by Windows, not a zero-impact claim."),
        pmc.WorkingSetSize / 1048576.0, g_refreshSec);
    RECT bt = {rc.left + S(20), rc.top + S(16), rc.right - S(20), rc.top + S(42)};
    textIn(L->dc, tr(L"استهلاك البرنامج", L"App resource use"), bt, C_TEXT, 15, 1,
           (g_langAr ? DT_RIGHT : DT_LEFT) | DT_SINGLELINE);
    RECT bb = {rc.left + S(20), rc.top + S(48), rc.right - S(20), rc.bottom - S(12)};
    textIn(L->dc, body, bb, C_TEXT2, 13, 0, (g_langAr ? DT_RIGHT : DT_LEFT) | DT_WORDBREAK);
}
static void paintBattery(Layout *L) {
    Device *d = selDev();
    sectionTitle(L, sectionName(SEC_BATTERY),
                 tr(L"تنبيه هادئ قبل ما تخلص البطارية.",
                    L"A quiet warning before the battery runs out."));
    if (!d) { RECT r = rowRect(L, 110);
        drawUnsupported(L->dc, r, tr(L"لا ماوس", L"No mouse"),
            tr(L"وصّل ماوسًا أولًا.", L"Connect a mouse first.")); return; }
    RECT card = rowRect(L, 210);
    drawCard(L->dc, card);
    if (d->percent >= 0) {
        WCHAR v[32]; _snwprintf(v, 32, L"%d%%", d->percent);
        RECT vr = {card.left + S(20), card.top + S(18), card.right - S(20), card.top + S(82)};
        COLORREF vc = d->percent <= g_critThr ? C_ERR
                    : d->percent <= g_warnThr ? C_WARN : C_OK;
        textIn(L->dc, v, vr, vc, 44, 1, (g_langAr ? DT_RIGHT : DT_LEFT) | DT_SINGLELINE);
        RECT bar = {card.left + S(24), card.top + S(96), card.right - S(24), card.top + S(112)};
        roundRectC(L->dc, bar, 8, C_ELEV, C_ELEV);
        int fw = (bar.right - bar.left) * d->percent / 100;
        RECT fill = g_langAr ? (RECT){bar.right - fw, bar.top, bar.right, bar.bottom}
                             : (RECT){bar.left, bar.top, bar.left + fw, bar.bottom};
        if (fw > 0) roundRectC(L->dc, fill, 8, vc, vc);
        WCHAR st[128];
        _snwprintf(st, 128, L"%s • %s", d->name,
                   d->charging == 1 ? tr(L"يشحن الآن", L"Charging")
                   : d->charging == 0 ? tr(L"ما يشحن", L"Not charging")
                   : tr(L"حالة الشحن غير معروضة", L"Charging state not exposed"));
        RECT sr = {card.left + S(20), card.top + S(126), card.right - S(20), card.top + S(154)};
        textIn(L->dc, st, sr, C_TEXT2, 13, 0, (g_langAr ? DT_RIGHT : DT_LEFT) | DT_SINGLELINE);
    } else {
        RECT b = {card.left + S(20), card.top + S(20), card.right - S(20), card.bottom - S(16)};
        WCHAR body[320];
        _snwprintf(body, 320,
            tr(L"%s ما يعرض نسبة بطارية لويندوز ولا لبروتوكول موثق عندنا، فما نخترع رقمًا. إذا هو سلكي فما فيه بطارية أصلًا، وإذا لاسلكي جرّب مستقبله الأصلي أو بلوتوث.",
               L"%s does not expose a battery level to Windows or a verified protocol, so we invent no number. Wired mice have no battery; wireless ones may need their original receiver or Bluetooth."),
            d->name);
        textIn(L->dc, body, b, C_TEXT2, 14, 0, (g_langAr ? DT_RIGHT : DT_LEFT) | DT_WORDBREAK);
    }
    RECT eh = {card.left + S(20), card.bottom - S(58), card.right - S(20), card.bottom - S(14)};
    drawButton(L->dc, eh, tr(L"تصدير سجل البطارية CSV", L"Export battery history CSV"),
               HIT_EXPORT_HISTORY, 0, 1, 0);
    gap(L, 14);
    RECT nc = rowRect(L, 240);
    drawCard(L->dc, nc);
    RECT nt = {nc.left + S(20), nc.top + S(16), nc.right - S(20), nc.top + S(42)};
    textIn(L->dc, tr(L"التنبيهات", L"Notifications"), nt, C_TEXT, 15, 1,
           (g_langAr ? DT_RIGHT : DT_LEFT) | DT_SINGLELINE);
    RECT tg = {nc.left + S(20), nc.top + S(50), nc.right - S(20), nc.top + S(90)};
    drawToggle(L->dc, tg, tr(L"تنبيهات البطارية", L"Battery notifications"),
               g_notify, HIT_NOTIFY_TOGGLE, 1);
    WCHAR wl[96], cl[96];
    _snwprintf(wl, 96, L"%s: %d%%  ‹ ›", tr(L"تحذير عند", L"Warning at"), g_warnThr);
    _snwprintf(cl, 96, L"%s: %d%%  ‹ ›", tr(L"حرج عند", L"Critical at"), g_critThr);
    RECT wr = {nc.left + S(20), nc.top + S(100), nc.right - S(20), nc.top + S(142)};
    drawButton(L->dc, wr, wl, HIT_WARN_THR, 0, g_notify, 0);
    RECT cr = {nc.left + S(20), nc.top + S(152), nc.right - S(20), nc.top + S(194)};
    drawButton(L->dc, cr, cl, HIT_CRIT_THR, 0, g_notify, 0);
    RECT note = {nc.left + S(20), nc.top + S(202), nc.right - S(20), nc.bottom - S(8)};
    textIn(L->dc, tr(L"تنبيه واحد لكل حد، بلا تكرار مزعج، ويهدأ وقت ملء الشاشة إذا فعّلته بالإعدادات.",
                     L"One alert per threshold, no spam, quiet during fullscreen if enabled in Settings."),
           note, C_MUTED, 11, 0, (g_langAr ? DT_RIGHT : DT_LEFT) | DT_SINGLELINE);
}
static void paintProfiles(Layout *L) {
    sectionTitle(L, sectionName(SEC_PROFILES),
                 tr(L"ملفات محلية: DPI ومعدل استجابة وأزرار.",
                    L"Local profiles: DPI, polling, and buttons."));
    if (g_profileCount == 0) {
        RECT r = rowRect(L, 120);
        drawUnsupported(L->dc, r, tr(L"لا ملفات بعد", L"No profiles yet"),
            tr(L"أنشئ ملفًا من إعداداتك الحالية: لعب، FPS، شغل، عام. ينحفظ محليًا ويتصدّر ويستورد كملف.",
               L"Create one from your current settings: Gaming, FPS, Work, General. Stored locally, exportable as a file."));
        gap(L, 12);
    }
    for (int i = 0; i < g_profileCount; i++) {
        RECT r = rowRect(L, 74);
        int sel = i == g_profileSel;
        roundRectC(L->dc, r, 11, sel ? C_ELEV : C_SURFACE, sel ? C_ACCENT_D : C_BORDER);
        RECT nm = {r.left + S(18), r.top + S(10), r.right - S(18), r.top + S(38)};
        textIn(L->dc, g_profiles[i].name, nm, C_TEXT, 15, 1,
               (g_langAr ? DT_RIGHT : DT_LEFT) | DT_SINGLELINE);
        WCHAR sub[128];
        _snwprintf(sub, 128, L"DPI %d • %d Hz", g_profiles[i].dpi, g_profiles[i].polling);
        RECT sr = {r.left + S(18), r.top + S(38), r.right - S(18), r.bottom - S(8)};
        textIn(L->dc, sub, sr, C_MUTED, 12, 0, (g_langAr ? DT_RIGHT : DT_LEFT) | DT_SINGLELINE);
        addHit(r, HIT_PROFILE_SEL, i, 1);
        gap(L, 10);
    }
    RECT row1 = rowRect(L, 46);
    int bw = (L->w - S(24)) / 3;
    drawButton(L->dc, (RECT){L->x, row1.top, L->x + bw, row1.bottom},
               tr(L"جديد من الحالي", L"New from current"), HIT_PROFILE_NEW, 0,
               g_profileCount < MAX_PROFILES, 1);
    drawButton(L->dc, (RECT){L->x + bw + S(12), row1.top, L->x + 2*bw + S(12), row1.bottom},
               tr(L"تطبيق", L"Apply"), HIT_PROFILE_APPLY, 0, g_profileCount > 0, 0);
    drawButton(L->dc, (RECT){L->x + 2*bw + S(24), row1.top, L->x + L->w, row1.bottom},
               tr(L"نسخ", L"Duplicate"), HIT_PROFILE_DUP, 0,
               g_profileCount > 0 && g_profileCount < MAX_PROFILES, 0);
    gap(L, 10);
    RECT row2 = rowRect(L, 46);
    drawButton(L->dc, (RECT){L->x, row2.top, L->x + bw, row2.bottom},
               tr(L"إعادة تسمية", L"Rename"), HIT_PROFILE_RENAME, 0, g_profileCount > 0, 0);
    drawButton(L->dc, (RECT){L->x + bw + S(12), row2.top, L->x + 2*bw + S(12), row2.bottom},
               tr(L"حذف", L"Delete"), HIT_PROFILE_DEL, 0, g_profileCount > 0, 0);
    drawButton(L->dc, (RECT){L->x + 2*bw + S(24), row2.top, L->x + L->w, row2.bottom},
               tr(L"تصدير", L"Export"), HIT_PROFILE_EXPORT, 0, g_profileCount > 0, 0);
    gap(L, 10);
    RECT row3 = rowRect(L, 46);
    drawButton(L->dc, row3, tr(L"استيراد ملف شخصي", L"Import profile"),
               HIT_PROFILE_IMPORT, 0, g_profileCount < MAX_PROFILES, 0);
}
static void paintInfo(Layout *L) {
    Device *d = selDev();
    sectionTitle(L, sectionName(SEC_INFO),
                 tr(L"وش نعرف عن ماوسك، ووش حدودنا معه.",
                    L"What we know about your mouse, and our limits with it."));
    if (!d) { RECT r = rowRect(L, 110);
        drawUnsupported(L->dc, r, tr(L"لا ماوس", L"No mouse"),
            tr(L"وصّل ماوسًا أولًا.", L"Connect a mouse first.")); return; }
    RECT card = rowRect(L, 380);
    drawCard(L->dc, card);
    WCHAR lines[10][220];
    _snwprintf(lines[0], 220, L"%s: %s", tr(L"الاسم", L"Name"), d->name);
    _snwprintf(lines[1], 220, L"%s: %s", tr(L"الشركة", L"Brand"),
               d->brand[0] ? d->brand : tr(L"غير معروفة", L"Unknown"));
    _snwprintf(lines[2], 220, L"VID:PID: %04X:%s", d->vid, d->pid[0] ? d->pid : L"----");
    _snwprintf(lines[3], 220, L"%s: %s", tr(L"الاتصال", L"Connection"), connText(d));
    _snwprintf(lines[4], 220, L"%s: %s", tr(L"البروتوكول", L"Protocol"), protoText(d));
    _snwprintf(lines[5], 220, L"%s: %s", tr(L"الدعم", L"Support"), supportText(d));
    _snwprintf(lines[6], 220, L"%s: %s", tr(L"البطارية", L"Battery"),
               d->percent >= 0 ? L"" : tr(L"غير معروضة", L"Not exposed"));
    if (d->percent >= 0) _snwprintf(lines[6], 220, L"%s: %d%%", tr(L"البطارية", L"Battery"), d->percent);
    _snwprintf(lines[7], 220, L"DPI: %s", d->dpi > 0 ? L"" : tr(L"غير مقروء", L"Not read"));
    if (d->dpi > 0) _snwprintf(lines[7], 220, L"DPI: %d", d->dpi);
    _snwprintf(lines[8], 220, L"%s: %s", tr(L"معدل الاستجابة", L"Polling"),
               d->polling > 0 ? L"" : tr(L"غير مقروء", L"Not read"));
    if (d->polling > 0) _snwprintf(lines[8], 220, L"%s: %d Hz",
                                  tr(L"معدل الاستجابة", L"Polling"), d->polling);
    _snwprintf(lines[9], 220, L"%s: %s", tr(L"الإضاءة", L"Lighting"),
               d->hasRgb ? tr(L"RGB موجود، التحكم غير مؤكد", L"RGB present, control unverified")
                         : tr(L"لا RGB معروف", L"No known RGB"));
    for (int i = 0; i < 10; i++) {
        RECT r = {card.left + S(20), card.top + S(14 + i * 34),
                   card.right - S(20), card.top + S(44 + i * 34)};
        textIn(L->dc, lines[i], r, i == 0 ? C_TEXT : C_TEXT2, 14, i == 0,
               (g_langAr ? DT_RIGHT : DT_LEFT) | DT_SINGLELINE | DT_END_ELLIPSIS);
    }
    gap(L, 12);
    RECT diag = rowRect(L, 96);
    drawCard(L->dc, diag);
    WCHAR db[256];
    _snwprintf(db, 256,
        tr(L"آخر فحص: %d ماوس، %d ببروتوكول شركة، %d HID عام، %d بلوتوث. المجهول يبقى قراءة فقط حتى يتوثق بروتوكوله.",
           L"Last scan: %d mice, %d vendor protocol, %d generic HID, %d Bluetooth. Unknown devices stay read-only until verified."),
        g_count, g_diagVendor, g_diagHid, g_diagBt);
    RECT dr = {diag.left + S(20), diag.top + S(14), diag.right - S(20), diag.bottom - S(12)};
    textIn(L->dc, db, dr, C_TEXT2, 13, 0, (g_langAr ? DT_RIGHT : DT_LEFT) | DT_WORDBREAK);
    gap(L, 12);
    RECT cb = rowRect(L, 46);
    drawButton(L->dc, cb, tr(L"نسخ تقرير الجهاز", L"Copy device report"),
               HIT_COPY_REPORT, 0, 1, 0);
}
static void paintSettings(Layout *L) {
    sectionTitle(L, sectionName(SEC_SETTINGS),
                 tr(L"خصوصية افتراضية: بلا حساب وبلا تتبع.",
                    L"Privacy by default: no account, no telemetry."));
    RECT card = rowRect(L, 482);
    drawCard(L->dc, card);
    int y = card.top + S(14);
    #define SETROW(h) (RECT){card.left + S(20), y, card.right - S(20), y + S(h)}; y += S(h) + S(8)
    RECT r1 = SETROW(44);
    WCHAR lang[96];
    _snwprintf(lang, 96, L"%s: %s  ‹ ›", tr(L"اللغة", L"Language"),
               g_langSetting == 0 ? tr(L"تلقائي (ويندوز)", L"Auto (Windows)")
               : g_langSetting == 1 ? L"العربية" : L"English");
    drawButton(L->dc, r1, lang, HIT_LANG, 0, 1, 0);
    RECT r2 = SETROW(44);
    drawToggle(L->dc, r2, tr(L"التشغيل مع ويندوز", L"Launch on Windows startup"),
               autostartEnabled(), HIT_AUTOSTART, 1);
    RECT r3 = SETROW(44);
    drawToggle(L->dc, r3, tr(L"تصغير إلى شريط المهام عند الإغلاق", L"Minimize to tray on close"),
               g_minTray, HIT_MIN_TRAY, 1);
    RECT r4 = SETROW(44);
    drawToggle(L->dc, r4, tr(L"البدء مصغرًا", L"Start minimized"),
               g_startMin, HIT_START_MIN, 1);
    RECT r5 = SETROW(44);
    drawToggle(L->dc, r5, tr(L"هدوء التنبيهات وقت ملء الشاشة", L"Quiet alerts during fullscreen"),
               g_quietFs, HIT_QUIET_FS, 1);
    RECT r6 = SETROW(44);
    WCHAR rs[96];
    _snwprintf(rs, 96, L"%s: %d %s  ‹ ›", tr(L"فحص الأجهزة كل", L"Scan devices every"),
               g_refreshSec, tr(L"ثانية", L"seconds"));
    drawButton(L->dc, r6, rs, HIT_REFRESH_SEC, 0, 1, 0);
    RECT r7 = SETROW(44);
    drawToggle(L->dc, r7, tr(L"فحص التحديث تلقائيًا عند التشغيل",
                             L"Check for updates automatically at startup"),
               g_autoUpdate, HIT_AUTO_UPDATE, 1);
    RECT r8 = SETROW(44);
    WCHAR up[260];
    if (g_updState == UPD_DOWNLOADING)
        _snwprintf(up, 260, tr(L"جارٍ تنزيل التحديث %s... %d%%",
                               L"Downloading update %s... %d%%"),
                   g_updTag, g_updProgress);
    else if (g_updState == UPD_AVAILABLE)
        _snwprintf(up, 260, tr(L"تنزيل تحديث %s والتحقق منه",
                               L"Download & verify update %s"), g_updTag);
    else if (g_updState == UPD_READY)
        _snwprintf(up, 260, tr(L"تثبيت تحديث %s وإعادة التشغيل",
                               L"Install update %s & restart"), g_updTag);
    else
        _snwprintf(up, 260, L"%s %s%s%s", tr(L"التحديث", L"Update"), NG_VERSION,
                   g_updateMsg[0] ? L" — " : L"", g_updateMsg);
    drawButton(L->dc, r8, up, HIT_UPDATE, 0,
               g_updState != UPD_CHECKING && g_updState != UPD_DOWNLOADING,
               g_updState == UPD_AVAILABLE || g_updState == UPD_READY);
    RECT r9 = SETROW(44);
    drawButton(L->dc, r9, tr(L"فتح صفحة الإصدارات", L"Open releases page"),
               HIT_OPEN_RELEASES, 0, 1, 0);
    #undef SETROW
    gap(L, 12);
    RECT row = rowRect(L, 46);
    int bw = (L->w - S(12)) / 2;
    drawButton(L->dc, (RECT){L->x, row.top, L->x + bw, row.bottom},
               tr(L"تصدير السجل", L"Export log"), HIT_EXPORT_LOG, 0, 1, 0);
    drawButton(L->dc, (RECT){L->x + bw + S(12), row.top, L->x + L->w, row.bottom},
               tr(L"إعادة ضبط الإعدادات", L"Reset settings"), HIT_RESET_SETTINGS, 0, 1, 0);
    gap(L, 12);
    RECT note = rowRect(L, 110);
    drawUnsupported(L->dc, note, tr(L"الخصوصية والأمان", L"Privacy & security"),
        tr(L"بياناتك محلية بالريجستري وAppData. بلا حساب وإعلانات وتتبع وخدمات خلفية. بلا حقن ألعاب أو تجاوز حماية أو تحديث firmware. بُني بالكامل بالذكاء الاصطناعي ويُقدَّم كما هو دون ضمان.",
           L"Your data is local (registry + AppData). No account, ads, telemetry, or background services. No game injection, anti-cheat bypass, or firmware flashing. Built entirely by AI, provided as-is without warranty."));
}

// ---------- shell painting ----------
static void paintAll(HDC dc, RECT client) {
    g_hitCount = 0;
    fillRectC(dc, client, C_BG);
    int sideW = S(235), topH = S(65);
    int sideX = g_langAr ? client.right - sideW : client.left;
    RECT side = {sideX, client.top, sideX + sideW, client.bottom};
    fillRectC(dc, side, C_SIDEBAR);
    RECT sideBorder = g_langAr ? (RECT){sideX, 0, sideX + 1, client.bottom}
                               : (RECT){sideX + sideW - 1, 0, sideX + sideW, client.bottom};
    fillRectC(dc, sideBorder, C_BORDER);
    // brand
    int bx = sideX + S(18);
    RECT logo = g_langAr ? (RECT){sideX + sideW - S(56), S(20), sideX + sideW - S(18), S(58)}
                         : (RECT){bx, S(20), bx + S(38), S(58)};
    roundRectC(dc, logo, 10, C_ACCENT, C_ACCENT);
    textIn(dc, L"N", logo, RGB(0x17,0x1B,0x17), 20, 1,
           DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    RECT brand = g_langAr ? (RECT){sideX + S(14), S(20), sideX + sideW - S(66), S(44)}
                          : (RECT){bx + S(50), S(20), sideX + sideW - S(10), S(44)};
    textIn(dc, L"NITE GEAR", brand, C_TEXT, 15, 1,
           (g_langAr ? DT_RIGHT : DT_LEFT) | DT_SINGLELINE);
    RECT brandSub = {brand.left, S(42), brand.right, S(60)};
    textIn(dc, tr(L"تحكم بالماوس", L"DEVICE CONTROL"), brandSub, C_MUTED, 10, 1,
           (g_langAr ? DT_RIGHT : DT_LEFT) | DT_SINGLELINE);
    RECT navLabel = {sideX + S(18), S(88), sideX + sideW - S(18), S(108)};
    textIn(dc, tr(L"الجهاز", L"DEVICE"), navLabel, C_MUTED, 10, 1,
           (g_langAr ? DT_RIGHT : DT_LEFT) | DT_SINGLELINE);
    for (int i = 0; i < SEC_COUNT; i++) {
        int y = S(114 + i * 46);
        RECT r = {sideX + S(12), y, sideX + sideW - S(12), y + S(40)};
        int active = g_section == i;
        int hover = g_hoverId == HIT_NAV && g_hoverArg == i;
        if (active || hover)
            roundRectC(dc, r, 8, active ? C_ELEV : C_SURFACE, active ? C_ELEV : C_SURFACE);
        if (active) {
            RECT bar = g_langAr ? (RECT){r.right - S(3), r.top + S(6), r.right, r.bottom - S(6)}
                                : (RECT){r.left, r.top + S(6), r.left + S(3), r.bottom - S(6)};
            fillRectC(dc, bar, C_ACCENT);
        }
        int ix = g_langAr ? r.right - S(36) : r.left + S(14);
        drawIcon(dc, i, ix, r.top + S(10), active ? C_ACCENT : C_TEXT2);
        RECT lr = g_langAr ? (RECT){r.left + S(10), r.top, r.right - S(46), r.bottom}
                           : (RECT){r.left + S(46), r.top, r.right - S(10), r.bottom};
        textIn(dc, sectionName(i), lr, active ? C_TEXT : C_TEXT2, 13, active,
               (g_langAr ? DT_RIGHT : DT_LEFT) | DT_VCENTER | DT_SINGLELINE);
        addHit(r, HIT_NAV, i, 1);
    }
    // sidebar bottom: connection
    Device *d = selDev();
    RECT sb = {sideX + S(18), client.bottom - S(76), sideX + sideW - S(18), client.bottom - S(14)};
    RECT line = {sb.left, sb.top - S(10), sb.right, sb.top - S(9)};
    fillRectC(dc, line, C_BORDER);
    int dotX = g_langAr ? sb.right - S(8) : sb.left;
    RECT dot = {dotX, sb.top + S(4), dotX + S(8), sb.top + S(12)};
    roundRectC(dc, dot, 4, d ? C_OK : C_MUTED, d ? C_OK : C_MUTED);
    RECT st = g_langAr ? (RECT){sb.left, sb.top, sb.right - S(16), sb.top + S(22)}
                       : (RECT){sb.left + S(16), sb.top, sb.right, sb.top + S(22)};
    textIn(dc, d ? tr(L"الماوس متصل", L"Device connected")
                 : tr(L"لا ماوس متصل", L"No device connected"),
           st, C_TEXT2, 12, 0, (g_langAr ? DT_RIGHT : DT_LEFT) | DT_SINGLELINE);
    RECT sn = {sb.left, sb.top + S(24), sb.right, sb.top + S(46)};
    textIn(dc, d ? d->name : tr(L"وصّل ماوسًا للبدء", L"Connect a mouse to start"),
           sn, C_MUTED, 11, 0,
           (g_langAr ? DT_RIGHT : DT_LEFT) | DT_SINGLELINE | DT_END_ELLIPSIS);
    // topbar
    int contentX = g_langAr ? client.left : sideW;
    int contentW = client.right - client.left - sideW;
    RECT top = {contentX, 0, contentX + contentW, topH};
    fillRectC(dc, top, C_BG);
    RECT topLine = {top.left, topH - 1, top.right, topH};
    fillRectC(dc, topLine, C_BORDER);
    WCHAR crumb[160];
    _snwprintf(crumb, 160, L"%s / %s", tr(L"الأجهزة", L"Devices"), sectionName(g_section));
    RECT cr = {top.left + S(28), 0, top.right - S(28), topH};
    textIn(dc, crumb, cr, C_TEXT2, 12, 0,
           (g_langAr ? DT_RIGHT : DT_LEFT) | DT_VCENTER | DT_SINGLELINE);
    // device switcher + refresh (opposite side)
    WCHAR devLbl[180];
    if (d) _snwprintf(devLbl, 180, L"%s  ‹ ›", d->name);
    else copyW(devLbl, 180, tr(L"لا ماوس", L"No mouse"));
    int devW = textW(dc, devLbl, 12, 0) + S(36);
    if (devW > S(320)) devW = S(320);
    RECT devBtn = g_langAr ? (RECT){top.left + S(18), S(14), top.left + S(18) + devW, topH - S(14)}
                           : (RECT){top.right - S(18) - devW - S(112), S(14),
                                    top.right - S(18) - S(112), topH - S(14)};
    drawButton(dc, devBtn, devLbl, HIT_DEVICE_CYCLE, 0, g_count > 1, 0);
    RECT refBtn = g_langAr ? (RECT){devBtn.right + S(10), S(14), devBtn.right + S(110), topH - S(14)}
                           : (RECT){top.right - S(118), S(14), top.right - S(18), topH - S(14)};
    drawButton(dc, refBtn, g_scanning ? tr(L"يبحث...", L"Scanning...")
                                      : tr(L"تحديث", L"Refresh"),
               HIT_REFRESH, 0, !g_scanning, 0);
    if (d && d->connected == 1) {
        WCHAR conn[64];
        _snwprintf(conn, 64, L"● %s", tr(L"متصل", L"Connected"));
        RECT cn = g_langAr ? (RECT){top.left + S(430), 0, top.left + S(560), topH}
                           : (RECT){top.right - S(560), 0, top.right - S(440), topH};
        if (contentW > S(760))
            textIn(dc, conn, cn, C_OK, 12, 0, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
    // content (scrollable)
    int pad = S(36);
    int innerW = contentW - pad * 2;
    if (innerW > S(1050)) innerW = S(1050);
    int innerX = contentX + (contentW - innerW) / 2;
    g_clientH = client.bottom - topH;
    Layout L = { dc, innerX, innerW, topH + S(30) - g_scroll };
    int startY = L.y;
    HRGN clip = CreateRectRgn(contentX, topH, contentX + contentW, client.bottom);
    SelectClipRgn(dc, clip);
    switch (g_section) {
    case SEC_OVERVIEW: paintOverview(&L); break;
    case SEC_SENS: paintSensitivity(&L); break;
    case SEC_BUTTONS: paintButtons(&L); break;
    case SEC_LIGHT: paintLighting(&L); break;
    case SEC_PERF: paintPerformance(&L); break;
    case SEC_BATTERY: paintBattery(&L); break;
    case SEC_PROFILES: paintProfiles(&L); break;
    case SEC_INFO: paintInfo(&L); break;
    default: paintSettings(&L); break;
    }
    // status line + footer
    if (g_status[0]) {
        RECT sr = {innerX, L.y + S(6), innerX + innerW, L.y + S(34)};
        roundRectC(dc, sr, 8, C_ACCENT_D, C_ACCENT_D);
        RECT st2 = {sr.left + S(14), sr.top, sr.right - S(14), sr.bottom};
        textIn(dc, g_status, st2, C_ACCENT_H, 12, 0,
               (g_langAr ? DT_RIGHT : DT_LEFT) | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        L.y += S(40);
    }
    RECT fr = {innerX, L.y + S(14), innerX + innerW, L.y + S(38)};
    WCHAR foot[128];
    _snwprintf(foot, 128, L"NITE GEAR • %s%s", NG_VERSION,
               g_preview ? tr(L" • وضع معاينة ببيانات تجريبية", L" • preview with sample data") : L"");
    textIn(dc, foot, fr, C_MUTED, 11, 0, (g_langAr ? DT_RIGHT : DT_LEFT) | DT_SINGLELINE);
    L.y += S(52);
    SelectClipRgn(dc, NULL);
    DeleteObject(clip);
    g_contentH = L.y - startY;
    int maxScroll = g_contentH - g_clientH + S(30);
    if (maxScroll < 0) maxScroll = 0;
    if (g_scroll > maxScroll) g_scroll = maxScroll;
    if (g_scroll < 0) g_scroll = 0;
    if (maxScroll > 0) {
        int trackH = g_clientH - S(20);
        int thumbH = trackH * g_clientH / (g_contentH + S(30));
        if (thumbH < S(36)) thumbH = S(36);
        int thumbY = topH + S(10) + (trackH - thumbH) * g_scroll / maxScroll;
        int sx = g_langAr ? contentX + S(6) : contentX + contentW - S(12);
        RECT thumb = {sx, thumbY, sx + S(6), thumbY + thumbH};
        roundRectC(dc, thumb, 3, C_BORDER, C_BORDER);
    }
}
// ---------- tray ----------
static int lowestPercent(void) {
    int low = -1;
    for (int i = 0; i < g_count; i++) {
        if (g_dev[i].percent < 0 || g_dev[i].connected == 0) continue;
        if (low < 0 || g_dev[i].percent < low) low = g_dev[i].percent;
    }
    return low;
}
static HICON makeTrayIcon(int percent) {
    const int W = 32, H = 32;
    HDC dc = CreateCompatibleDC(NULL);
    BITMAPINFO bi; memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = W; bi.bmiHeader.biHeight = -H;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
    void *bits = NULL;
    HBITMAP color = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    HBITMAP mask = CreateBitmap(W, H, 1, 1, NULL);
    HGDIOBJ old = SelectObject(dc, color);
    memset(bits, 0, W * H * 4);
    SetBkMode(dc, TRANSPARENT);
    COLORREF col = percent < 0 ? RGB(150,150,155)
                 : percent <= g_critThr ? C_ERR
                 : percent <= g_warnThr ? C_WARN : C_ACCENT;
    if (percent >= 0) {
        WCHAR txt[8]; _snwprintf(txt, 8, L"%d", percent);
        HFONT font = CreateFontW(percent >= 100 ? -15 : -20, 0, 0, 0, FW_BOLD,
                                 0, 0, 0, DEFAULT_CHARSET, 0, 0,
                                 ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        HGDIOBJ of = SelectObject(dc, font);
        SetTextColor(dc, col);
        RECT r = {0, 0, W, 24};
        DrawTextW(dc, txt, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        SelectObject(dc, of); DeleteObject(font);
        RECT bar = {2, 26, 30, 30};
        fillRectC(dc, bar, RGB(70,70,75));
        RECT fill = {2, 26, 2 + 28 * percent / 100, 30};
        if (fill.right > fill.left) fillRectC(dc, fill, col);
    } else {
        HFONT font = CreateFontW(-20, 0, 0, 0, FW_BOLD, 0, 0, 0,
                                 DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY,
                                 DEFAULT_PITCH, L"Segoe UI");
        HGDIOBJ of = SelectObject(dc, font);
        SetTextColor(dc, C_ACCENT);
        RECT r = {0, 0, W, H};
        DrawTextW(dc, L"N", -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        SelectObject(dc, of); DeleteObject(font);
    }
    DWORD *px = (DWORD *)bits;
    for (int i = 0; i < W * H; i++)
        if (px[i] & 0x00FFFFFF) px[i] |= 0xFF000000;
    SelectObject(dc, old);
    ICONINFO ii; memset(&ii, 0, sizeof(ii));
    ii.fIcon = TRUE; ii.hbmColor = color; ii.hbmMask = mask;
    HICON icon = CreateIconIndirect(&ii);
    DeleteObject(color); DeleteObject(mask); DeleteDC(dc);
    return icon;
}
static void updateTray(void) {
    HICON icon = makeTrayIcon(lowestPercent());
    if (icon) {
        if (g_trayIcon) DestroyIcon(g_trayIcon);
        g_trayIcon = icon; g_nid.hIcon = icon;
    }
    g_nid.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE;
    Device *d = selDev();
    if (!d) copyW(g_nid.szTip, 128, L"NITE GEAR");
    else if (d->percent >= 0)
        _snwprintf(g_nid.szTip, 128, L"%s: %d%%", d->name, d->percent);
    else copyW(g_nid.szTip, 128, d->name);
    Shell_NotifyIconW(NIM_MODIFY, &g_nid);
}
static void balloon(const WCHAR *title, const WCHAR *body, DWORD flags) {
    g_nid.uFlags = NIF_INFO;
    g_nid.dwInfoFlags = flags;
    copyW(g_nid.szInfoTitle, 64, title);
    copyW(g_nid.szInfo, 256, body);
    Shell_NotifyIconW(NIM_MODIFY, &g_nid);
    g_nid.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE;
}
static int foregroundFullscreen(void) {
    HWND fg = GetForegroundWindow();
    if (!fg || fg == g_hwnd) return 0;
    WCHAR cls[64] = L"";
    GetClassNameW(fg, cls, 64);
    if (_wcsicmp(cls, L"Progman") == 0 || _wcsicmp(cls, L"WorkerW") == 0) return 0;
    RECT wr;
    if (!GetWindowRect(fg, &wr)) return 0;
    HMONITOR mon = MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi; mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(mon, &mi)) return 0;
    return wr.left <= mi.rcMonitor.left && wr.top <= mi.rcMonitor.top &&
           wr.right >= mi.rcMonitor.right && wr.bottom >= mi.rcMonitor.bottom;
}
static void checkBatteryAlerts(void) {
    if (!g_notify) return;
    if (g_quietFs && foregroundFullscreen()) return;
    for (int i = 0; i < g_count; i++) {
        Device *d = &g_dev[i];
        if (d->percent < 0 || d->connected != 1) continue;
        WCHAR body[256];
        if (d->percent <= g_critThr && !d->notifiedCrit) {
            d->notifiedCrit = 1; d->notifiedWarn = 1;
            _snwprintf(body, 256, tr(L"%s وصل %d%%، اشحنه الحين",
                                     L"%s is at %d%%, charge it now"),
                       d->name, d->percent);
            balloon(tr(L"بطارية حرجة", L"Critical battery"), body, NIIF_WARNING);
            logEvent(body);
            return;
        }
        if (d->percent <= g_warnThr && !d->notifiedWarn) {
            d->notifiedWarn = 1;
            _snwprintf(body, 256, tr(L"%s وصل %d%%، اشحنه قريبًا",
                                     L"%s is at %d%%, charge it soon"),
                       d->name, d->percent);
            balloon(tr(L"بطارية منخفضة", L"Low battery"), body, NIIF_WARNING);
            logEvent(body);
            return;
        }
        if (d->percent > g_warnThr + 5) { d->notifiedWarn = 0; d->notifiedCrit = 0; }
    }
}

// ---------- actions ----------
static void doRefresh(void);
static void setStatus(const WCHAR *s) {
    copyW(g_status, 200, s);
    if (g_hwnd) InvalidateRect(g_hwnd, NULL, FALSE);
}
static void applyLanguage(void) {
    if (g_langSetting == 1) g_langAr = 1;
    else if (g_langSetting == 2) g_langAr = 0;
    else {
        LANGID lang = GetUserDefaultUILanguage();
        g_langAr = (PRIMARYLANGID(lang) == LANG_ARABIC) ? 1 : 0;
    }
}
static void exportTextFile(const WCHAR *defaultName, const WCHAR *content) {
    WCHAR path[MAX_PATH];
    copyW(path, MAX_PATH, defaultName);
    OPENFILENAMEW ofn; memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_hwnd;
    ofn.lpstrFilter = L"Text\0*.txt;*.csv;*.ngprofile\0All\0*.*\0";
    ofn.lpstrFile = path; ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    if (!GetSaveFileNameW(&ofn)) return;
    HANDLE f = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) {
        setStatus(tr(L"ما قدر يكتب الملف", L"Could not write file"));
        return;
    }
    BYTE bom[2] = {0xFF, 0xFE};
    DWORD w; WriteFile(f, bom, 2, &w, NULL);
    WriteFile(f, content, (DWORD)(wcslen(content) * sizeof(WCHAR)), &w, NULL);
    CloseHandle(f);
    setStatus(tr(L"انصدّر الملف", L"File exported"));
}
static void copyToClipboard(const WCHAR *text) {
    if (!OpenClipboard(g_hwnd)) return;
    EmptyClipboard();
    size_t bytes = (wcslen(text) + 1) * sizeof(WCHAR);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (mem) {
        void *p = GlobalLock(mem);
        memcpy(p, text, bytes);
        GlobalUnlock(mem);
        SetClipboardData(CF_UNICODETEXT, mem);
    }
    CloseClipboard();
    setStatus(tr(L"اننسخ التقرير", L"Report copied"));
}
static void profileFromCurrent(Profile *p, const WCHAR *name) {
    Device *d = selDev();
    memset(p, 0, sizeof(*p));
    copyW(p->name, 48, name);
    p->dpi = d && d->dpi > 0 ? d->dpi : 1600;
    p->polling = d && d->polling > 0 ? d->polling : 1000;
    for (int i = 0; i < 3; i++) p->btn[i] = g_btnAction[i];
}
static void applyProfile(Profile *p) {
    for (int i = 0; i < 3; i++) g_btnAction[i] = p->btn[i];
    saveButtons();
    if (!g_btnEnabled) { g_btnEnabled = 1; saveButtons(); }
    applyButtonHook();
    Device *d = selDev();
    if (d && canControlDpi(d)) writeDpi(p->dpi);
    if (d && canControlPolling(d)) writePolling(p->polling);
    WCHAR msg[160];
    _snwprintf(msg, 160, tr(L"انطبق ملف %s", L"Profile %s applied"), p->name);
    setStatus(msg);
    logEvent(msg);
}
static void handleHit(int id, int arg) {
    Device *d = selDev();
    switch (id) {
    case HIT_NAV: g_section = arg; g_scroll = 0; break;
    case HIT_QUICK: g_section = arg; g_scroll = 0; break;
    case HIT_DEVICE_CYCLE:
        if (g_count > 1) { g_sel = (g_sel + 1) % g_count; updateTray(); }
        break;
    case HIT_REFRESH: doRefresh(); break;
    case HIT_DPI_PRESET: writeDpi(arg); break;
    case HIT_STAGE:
        if (d) { d->activeStage = arg; writeDpi(d->stages[arg]); }
        break;
    case HIT_STAGE_DEC:
        if (d) { int v = d->stages[d->activeStage] - 100;
                 if (v < 100) v = 100; d->stages[d->activeStage] = v; }
        break;
    case HIT_STAGE_INC:
        if (d) { int v = d->stages[d->activeStage] + 100;
                 if (v > 35000) v = 35000; d->stages[d->activeStage] = v; }
        break;
    case HIT_APPLY_STAGES:
        if (d) mouseAsync(g_sel, 1, 0x04, 0x06, 37, NULL,
                          tr(L"مراحل DPI", L"DPI stages"), 4, d->stages[d->activeStage]);
        break;
    case HIT_POLLING: writePolling(arg); break;
    case HIT_IDLE:
        if (d) {
            static const int opts[5] = {60, 180, 300, 600, 900};
            int cur = d->idleSec > 0 ? d->idleSec : 300, next = opts[0];
            for (int i = 0; i < 5; i++) if (opts[i] > cur) { next = opts[i]; break; }
            BYTE args[2] = {(BYTE)(next >> 8), (BYTE)next};
            mouseAsync(g_sel, 1, 0x07, 0x03, 2, args,
                       tr(L"نوم الخمول", L"Idle sleep"), 2, next);
        }
        break;
    case HIT_LOWTHR:
        if (d) {
            static const int opts[5] = {5, 10, 15, 20, 30};
            int cur = d->lowThr >= 0 ? d->lowThr : 10, next = opts[0];
            for (int i = 0; i < 5; i++) if (opts[i] > cur) { next = opts[i]; break; }
            BYTE v = (BYTE)((next * 255 + 50) / 100);
            mouseAsync(g_sel, 1, 0x07, 0x01, 1, &v,
                       tr(L"حد توفير الطاقة", L"Low-power threshold"), 3, next);
        }
        break;
    case HIT_READ_MOUSE: mouseAsync(g_sel, 0, 0, 0, 0, NULL, L"", 0, 0); break;
    case HIT_BACKUP: mouseAsync(g_sel, 1, 0, 0, 0, NULL, L"", 6, 0); break;
    case HIT_RESTORE:
        if (d) mouseAsync(g_sel, 1, 0, 0, 0, NULL,
                          tr(L"الاسترجاع", L"Restore"), 5, d->bakDpi);
        break;
    case HIT_WIN_ACCEL:
        g_winAccel = !g_winAccel; applyWindowsPointer();
        setStatus(tr(L"انضبط تسارع ويندوز", L"Windows acceleration updated"));
        break;
    case HIT_BTN_ENABLE:
        g_btnEnabled = !g_btnEnabled; saveButtons(); applyButtonHook();
        break;
    case HIT_BTN_ACTION:
        g_btnAction[arg] = (g_btnAction[arg] + 1) % 10; saveButtons();
        break;
    case HIT_BTN_RESET:
        g_btnAction[0] = g_btnAction[1] = g_btnAction[2] = 0;
        g_macroDelayMs = 120; saveButtons();
        setStatus(tr(L"رجعت الأزرار للافتراضي", L"Buttons reset to default"));
        break;
    case HIT_MACRO_DELAY: {
        static const int opts[5] = {0, 60, 120, 250, 500};
        int next = opts[0];
        for (int i = 0; i < 5; i++) if (opts[i] > g_macroDelayMs) { next = opts[i]; break; }
        g_macroDelayMs = next; saveButtons();
        break; }
    case HIT_NOTIFY_TOGGLE: g_notify = !g_notify; saveSettings(); break;
    case HIT_WARN_THR: {
        static const int opts[5] = {10, 15, 20, 25, 30};
        int next = opts[0];
        for (int i = 0; i < 5; i++) if (opts[i] > g_warnThr) { next = opts[i]; break; }
        g_warnThr = next;
        if (g_critThr >= g_warnThr) g_critThr = g_warnThr - 5;
        saveSettings(); break; }
    case HIT_CRIT_THR: {
        static const int opts[4] = {5, 10, 15, 20};
        int next = opts[0];
        for (int i = 0; i < 4; i++) if (opts[i] > g_critThr) { next = opts[i]; break; }
        if (next < g_warnThr) g_critThr = next;
        saveSettings(); break; }
    case HIT_PROFILE_SEL: g_profileSel = arg; break;
    case HIT_PROFILE_NEW:
        if (g_profileCount < MAX_PROFILES) {
            WCHAR name[48];
            static const WCHAR *namesAr[4] = {L"لعب", L"FPS", L"شغل", L"عام"};
            static const WCHAR *namesEn[4] = {L"Gaming", L"FPS", L"Work", L"General"};
            _snwprintf(name, 48, L"%s %d",
                       g_langAr ? namesAr[g_profileCount % 4] : namesEn[g_profileCount % 4],
                       g_profileCount + 1);
            profileFromCurrent(&g_profiles[g_profileCount], name);
            g_profileSel = g_profileCount;
            g_profileCount++;
            saveProfiles();
            setStatus(tr(L"انشأ الملف الشخصي", L"Profile created"));
        }
        break;
    case HIT_PROFILE_DUP:
        if (g_profileCount > 0 && g_profileCount < MAX_PROFILES) {
            g_profiles[g_profileCount] = g_profiles[g_profileSel];
            WCHAR name[48];
            _snwprintf(name, 48, L"%s 2", g_profiles[g_profileSel].name);
            copyW(g_profiles[g_profileCount].name, 48, name);
            g_profileSel = g_profileCount;
            g_profileCount++;
            saveProfiles();
        }
        break;
    case HIT_PROFILE_DEL:
        if (g_profileCount > 0) {
            for (int i = g_profileSel; i < g_profileCount - 1; i++)
                g_profiles[i] = g_profiles[i + 1];
            g_profileCount--;
            if (g_profileSel >= g_profileCount) g_profileSel = g_profileCount - 1;
            if (g_profileSel < 0) g_profileSel = 0;
            saveProfiles();
            setStatus(tr(L"انحذف الملف الشخصي", L"Profile deleted"));
        }
        break;
    case HIT_PROFILE_RENAME:
        if (g_profileCount > 0) {
            static const WCHAR *namesAr[4] = {L"لعب", L"FPS", L"شغل", L"عام"};
            static const WCHAR *namesEn[4] = {L"Gaming", L"FPS", L"Work", L"General"};
            const WCHAR *cur = g_profiles[g_profileSel].name;
            int idx = 0;
            for (int i = 0; i < 4; i++)
                if (containsI(cur, namesAr[i]) || containsI(cur, namesEn[i])) idx = i + 1;
            _snwprintf(g_profiles[g_profileSel].name, 48, L"%s",
                       g_langAr ? namesAr[idx % 4] : namesEn[idx % 4]);
            saveProfiles();
        }
        break;
    case HIT_PROFILE_APPLY:
        if (g_profileCount > 0) applyProfile(&g_profiles[g_profileSel]);
        break;
    case HIT_PROFILE_EXPORT:
        if (g_profileCount > 0) {
            Profile *p = &g_profiles[g_profileSel];
            WCHAR content[512];
            _snwprintf(content, 512,
                L"NITEGEAR-PROFILE 1\r\nname=%s\r\ndpi=%d\r\npolling=%d\r\nbtn0=%d\r\nbtn1=%d\r\nbtn2=%d\r\n",
                p->name, p->dpi, p->polling, p->btn[0], p->btn[1], p->btn[2]);
            exportTextFile(L"profile.ngprofile", content);
        }
        break;
    case HIT_PROFILE_IMPORT: {
        WCHAR path[MAX_PATH] = L"";
        OPENFILENAMEW ofn; memset(&ofn, 0, sizeof(ofn));
        ofn.lStructSize = sizeof(ofn); ofn.hwndOwner = g_hwnd;
        ofn.lpstrFilter = L"NITE GEAR Profile\0*.ngprofile\0All\0*.*\0";
        ofn.lpstrFile = path; ofn.nMaxFile = MAX_PATH;
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
        if (GetOpenFileNameW(&ofn) && g_profileCount < MAX_PROFILES) {
            HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL,
                                   OPEN_EXISTING, 0, NULL);
            if (f != INVALID_HANDLE_VALUE) {
                WCHAR buf[1024] = L"";
                DWORD read = 0;
                BYTE raw[2048] = {0};
                ReadFile(f, raw, sizeof(raw) - 2, &read, NULL);
                CloseHandle(f);
                if (read >= 2 && raw[0] == 0xFF && raw[1] == 0xFE)
                    memcpy(buf, raw + 2, read - 2);
                else MultiByteToWideChar(CP_UTF8, 0, (char *)raw, read, buf, 1024);
                if (containsI(buf, L"NITEGEAR-PROFILE")) {
                    Profile *p = &g_profiles[g_profileCount];
                    profileFromCurrent(p, tr(L"مستورد", L"Imported"));
                    WCHAR *s;
                    if ((s = wcsstr(buf, L"name=")) != NULL) {
                        s += 5; int o = 0;
                        while (s[o] && s[o] != L'\r' && s[o] != L'\n' && o < 47) {
                            p->name[o] = s[o]; o++;
                        }
                        p->name[o] = 0;
                    }
                    if ((s = wcsstr(buf, L"dpi=")) != NULL) p->dpi = _wtoi(s + 4);
                    if ((s = wcsstr(buf, L"polling=")) != NULL) p->polling = _wtoi(s + 8);
                    for (int b = 0; b < 3; b++) {
                        WCHAR key[8]; _snwprintf(key, 8, L"btn%d=", b);
                        if ((s = wcsstr(buf, key)) != NULL) p->btn[b] = _wtoi(s + 5) % 10;
                    }
                    if (p->dpi < 100 || p->dpi > 35000) p->dpi = 1600;
                    g_profileSel = g_profileCount;
                    g_profileCount++;
                    saveProfiles();
                    setStatus(tr(L"انستورد الملف الشخصي", L"Profile imported"));
                } else setStatus(tr(L"الملف مو ملف NITE GEAR صالح",
                                    L"Not a valid NITE GEAR profile"));
            }
        }
        break; }
    case HIT_COPY_REPORT:
        if (d) {
            WCHAR report[1024];
            _snwprintf(report, 1024,
                L"NITE GEAR %s\r\n%s: %s\r\n%s: %s\r\nVID:PID: %04X:%s\r\n%s: %s\r\n%s: %s\r\n%s: %s\r\nBattery: %d%%\r\nDPI: %d\r\nPolling: %d Hz\r\n",
                NG_VERSION, tr(L"الاسم", L"Name"), d->name,
                tr(L"الشركة", L"Brand"), d->brand, d->vid, d->pid,
                tr(L"الاتصال", L"Connection"), connText(d),
                tr(L"البروتوكول", L"Protocol"), protoText(d),
                tr(L"الدعم", L"Support"), supportText(d),
                d->percent, d->dpi, d->polling);
            copyToClipboard(report);
        }
        break;
    case HIT_LANG:
        g_langSetting = (g_langSetting + 1) % 3;
        applyLanguage(); saveSettings();
        break;
    case HIT_AUTOSTART: setAutostart(!autostartEnabled()); break;
    case HIT_MIN_TRAY: g_minTray = !g_minTray; saveSettings(); break;
    case HIT_START_MIN: g_startMin = !g_startMin; saveSettings(); break;
    case HIT_QUIET_FS: g_quietFs = !g_quietFs; saveSettings(); break;
    case HIT_REFRESH_SEC: {
        static const int opts[4] = {30, 60, 120, 300};
        int next = opts[0];
        for (int i = 0; i < 4; i++) if (opts[i] > g_refreshSec) { next = opts[i]; break; }
        g_refreshSec = next; saveSettings();
        SetTimer(g_hwnd, ID_TIMER, g_refreshSec * 1000, NULL);
        break; }
    case HIT_AUTO_UPDATE: g_autoUpdate = !g_autoUpdate; saveSettings(); break;
    case HIT_UPDATE:
        if (g_updState == UPD_AVAILABLE) downloadUpdate();
        else if (g_updState == UPD_READY) installUpdate();
        else checkUpdate();
        break;
    case HIT_OPEN_RELEASES: {
        WCHAR url[200];
        _snwprintf(url, 200, L"https://github.com/%s/releases", NG_REPO);
        ShellExecuteW(NULL, L"open", url, NULL, NULL, SW_SHOWNORMAL);
        break; }
    case HIT_EXPORT_LOG: {
        WCHAR content[8192] = L"";
        for (int i = 0; i < g_logCount; i++) {
            wcsncat(content, g_log[i], 8000 - wcslen(content));
            wcsncat(content, L"\r\n", 8000 - wcslen(content));
        }
        if (!content[0]) copyW(content, 8192, tr(L"السجل فارغ", L"Log is empty"));
        exportTextFile(L"nite-gear-log.txt", content);
        break; }
    case HIT_EXPORT_HISTORY: {
        WCHAR dir[MAX_PATH], path[MAX_PATH];
        appDataDir(dir, MAX_PATH);
        _snwprintf(path, MAX_PATH, L"%s\\history.csv", dir);
        ShellExecuteW(NULL, L"open", path, NULL, NULL, SW_SHOWNORMAL);
        setStatus(tr(L"انفتح سجل البطارية", L"Battery history opened"));
        break; }
    case HIT_RESET_SETTINGS:
        g_notify = 1; g_warnThr = 20; g_critThr = 10; g_quietFs = 1;
        g_refreshSec = 60; g_minTray = 1; g_startMin = 0; g_autoUpdate = 1;
        saveSettings();
        setStatus(tr(L"رجعت الإعدادات للافتراضي", L"Settings reset to default"));
        break;
    }
    if (g_hwnd) InvalidateRect(g_hwnd, NULL, FALSE);
}
static void sliderToValue(int id, int x, RECT r) {
    float frac = r.right > r.left ? (float)(x - r.left) / (r.right - r.left) : 0;
    if (g_langAr) frac = 1.0f - frac;
    if (frac < 0) frac = 0; if (frac > 1) frac = 1;
    if (id == HIT_DPI_SLIDER) {
        Device *d = selDev();
        if (d) d->dpi = 400 + (int)(frac * 6000 / 100) * 100;
    } else if (id == HIT_WIN_SPEED) {
        g_winSpeed = 1 + (int)(frac * 19 + 0.5f);
        applyWindowsPointer();
    }
    if (g_hwnd) InvalidateRect(g_hwnd, NULL, FALSE);
}

// ---------- scan orchestration ----------
static void mergeFresh(Device *fresh, int n) {
    for (int i = 0; i < n; i++) {
        for (int j = 0; j < g_count; j++) {
            if (_wcsicmp(fresh[i].name, g_dev[j].name) == 0) {
                fresh[i].notifiedWarn = fresh[i].percent <= g_warnThr
                    ? g_dev[j].notifiedWarn : 0;
                fresh[i].notifiedCrit = fresh[i].percent <= g_critThr
                    ? g_dev[j].notifiedCrit : 0;
                fresh[i].prevCharging = g_dev[j].charging;
                fresh[i].prevConnected = g_dev[j].connected;
                fresh[i].dpi = g_dev[j].dpi;
                fresh[i].polling = g_dev[j].polling;
                fresh[i].idleSec = g_dev[j].idleSec;
                fresh[i].lowThr = g_dev[j].lowThr;
                for (int k = 0; k < 5; k++) {
                    fresh[i].stages[k] = g_dev[j].stages[k];
                    fresh[i].bakStages[k] = g_dev[j].bakStages[k];
                }
                fresh[i].activeStage = g_dev[j].activeStage;
                fresh[i].stageCount = g_dev[j].stageCount;
                fresh[i].stagesFromMouse = g_dev[j].stagesFromMouse;
                fresh[i].hasBackup = g_dev[j].hasBackup;
                fresh[i].bakDpi = g_dev[j].bakDpi;
                fresh[i].bakPolling = g_dev[j].bakPolling;
                fresh[i].bakIdle = g_dev[j].bakIdle;
                fresh[i].bakLowThr = g_dev[j].bakLowThr;
                fresh[i].bakActive = g_dev[j].bakActive;
                if (g_dev[j].controlState > fresh[i].controlState)
                    fresh[i].controlState = g_dev[j].controlState;
                break;
            }
        }
        loadDeviceState(&fresh[i]);
    }
    memcpy(g_dev, fresh, sizeof(Device) * n);
    g_count = n;
    if (g_sel >= g_count) g_sel = g_count > 0 ? g_count - 1 : 0;
    if (g_sel < 0) g_sel = 0;
}
static DWORD WINAPI scanThread(LPVOID arg) {
    (void)arg;
    scanAll(g_fresh, &g_freshN);
    InterlockedExchange(&g_scanBusy, 0);
    if (g_hwnd) PostMessageW(g_hwnd, WM_SCAN_DONE, 0, 0);
    return 0;
}
static void doRefresh(void) {
    if (g_preview) return;
    if (InterlockedCompareExchange(&g_scanBusy, 1, 0) != 0) return;
    g_scanning = 1;
    HANDLE t = CreateThread(NULL, 0, scanThread, NULL, 0, NULL);
    if (t) CloseHandle(t);
    else { InterlockedExchange(&g_scanBusy, 0); g_scanning = 0; }
    if (g_hwnd) InvalidateRect(g_hwnd, NULL, FALSE);
}
static void previewData(void) {
    g_preview = 1;
    g_count = 2; g_sel = 0;
    memset(g_dev, 0, sizeof(g_dev));
    Device *d = &g_dev[0];
    copyW(d->name, 128, L"Razer Viper V3 Pro SE");
    copyW(d->brand, 40, L"Razer");
    copyW(d->pid, 8, L"00df");
    d->vid = 0x1532; d->percent = 82; d->charging = 0; d->connected = 1;
    d->source = 6; d->protocol = PROTO_RAZER; d->controlState = 3;
    d->dpi = 1600; d->polling = 1000; d->idleSec = 300; d->lowThr = 10;
    static const int st[5] = {400, 800, 1600, 3200, 6400};
    for (int i = 0; i < 5; i++) d->stages[i] = st[i];
    d->stageCount = 5; d->activeStage = 2; d->stagesFromMouse = 1;
    Device *d2 = &g_dev[1];
    copyW(d2->name, 128, L"Attack Shark X11");
    copyW(d2->brand, 40, L"Attack Shark");
    copyW(d2->pid, 8, L"fa55");
    d2->vid = 0x1D57; d2->percent = -1; d2->charging = -1; d2->connected = 1;
    d2->source = 4; d2->protocol = PROTO_NONE; d2->hasRgb = 1;
    for (int i = 0; i < 5; i++) d2->stages[i] = st[i];
    d2->stageCount = 5; d2->activeStage = 2;
    g_diagVendor = 1; g_diagHid = 1;
    if (g_profileCount == 0) {
        profileFromCurrent(&g_profiles[0], g_langAr ? L"لعب" : L"Gaming");
        g_profileCount = 1;
    }
}
// ---------- window ----------
static LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE: {
        g_hwnd = hwnd;
        g_nid.cbSize = sizeof(g_nid);
        g_nid.hWnd = hwnd;
        g_nid.uID = 1;
        g_nid.uCallbackMessage = WM_TRAYICON;
        g_nid.hIcon = makeTrayIcon(-1);
        g_trayIcon = g_nid.hIcon;
        g_nid.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE;
        copyW(g_nid.szTip, 128, L"NITE GEAR");
        Shell_NotifyIconW(NIM_ADD, &g_nid);
        SetTimer(hwnd, ID_TIMER, g_refreshSec * 1000, NULL);
        return 0;
    }
    case WM_TIMER:
        if (wp == ID_TIMER) doRefresh();
        return 0;
    case WM_SCAN_DONE:
        g_scanning = 0;
        mergeFresh(g_fresh, g_freshN);
        recordHistory();
        checkBatteryAlerts();
        updateTray();
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case WM_MOUSE_DONE:
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case WM_UPDATE_DONE:
        InvalidateRect(hwnd, NULL, FALSE);
        if (g_updState == UPD_READY && !g_updPrompted && !g_preview) {
            g_updPrompted = 1;
            WCHAR q[300];
            _snwprintf(q, 300,
                tr(L"تحديث %s اننزل وتحققت بصمته SHA256. تثبّته الحين ويعيد التشغيل؟",
                   L"Update %s downloaded and SHA256-verified. Install now and restart?"),
                g_updTag);
            if (MessageBoxW(hwnd, q, L"NITE GEAR",
                            MB_YESNO | MB_ICONQUESTION) == IDYES)
                installUpdate();
        }
        return 0;
    case WM_TRAYICON:
        if (LOWORD(lp) == WM_LBUTTONDBLCLK || LOWORD(lp) == WM_LBUTTONUP) {
            ShowWindow(hwnd, SW_SHOW);
            SetForegroundWindow(hwnd);
        } else if (LOWORD(lp) == WM_RBUTTONUP) {
            HMENU menu = CreatePopupMenu();
            AppendMenuW(menu, MF_STRING, 1, tr(L"فتح NITE GEAR", L"Open NITE GEAR"));
            AppendMenuW(menu, MF_STRING, 2, tr(L"تحديث الأجهزة", L"Refresh devices"));
            AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
            AppendMenuW(menu, MF_STRING, 3, tr(L"خروج", L"Exit"));
            POINT pt; GetCursorPos(&pt);
            SetForegroundWindow(hwnd);
            int cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON,
                                     pt.x, pt.y, 0, hwnd, NULL);
            DestroyMenu(menu);
            if (cmd == 1) { ShowWindow(hwnd, SW_SHOW); SetForegroundWindow(hwnd); }
            else if (cmd == 2) doRefresh();
            else if (cmd == 3) DestroyWindow(hwnd);
        }
        return 0;
    case WM_MOUSEMOVE: {
        int x = (short)LOWORD(lp), y = (short)HIWORD(lp);
        if (g_dragSlider >= 0) {
            for (int i = 0; i < g_hitCount; i++)
                if (g_hits[i].id == g_dragSlider && g_hits[i].enabled) {
                    sliderToValue(g_dragSlider, x, g_hits[i].r);
                    break;
                }
            return 0;
        }
        int hid = -1, harg = -1;
        for (int i = g_hitCount - 1; i >= 0; i--) {
            RECT r = g_hits[i].r;
            if (x >= r.left && x < r.right && y >= r.top && y < r.bottom) {
                hid = g_hits[i].id; harg = g_hits[i].arg; break;
            }
        }
        if (hid != g_hoverId || harg != g_hoverArg) {
            g_hoverId = hid; g_hoverArg = harg;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    }
    case WM_LBUTTONDOWN: {
        int x = (short)LOWORD(lp), y = (short)HIWORD(lp);
        for (int i = g_hitCount - 1; i >= 0; i--) {
            RECT r = g_hits[i].r;
            if (x >= r.left && x < r.right && y >= r.top && y < r.bottom) {
                if (!g_hits[i].enabled) return 0;
                if (g_hits[i].id == HIT_DPI_SLIDER || g_hits[i].id == HIT_WIN_SPEED) {
                    g_dragSlider = g_hits[i].id;
                    SetCapture(hwnd);
                    sliderToValue(g_dragSlider, x, r);
                } else handleHit(g_hits[i].id, g_hits[i].arg);
                return 0;
            }
        }
        return 0;
    }
    case WM_LBUTTONUP:
        if (g_dragSlider == HIT_DPI_SLIDER) {
            Device *d = selDev();
            if (d && d->dpi > 0) writeDpi(d->dpi);
        }
        g_dragSlider = -1;
        ReleaseCapture();
        return 0;
    case WM_MOUSEWHEEL: {
        int delta = GET_WHEEL_DELTA_WPARAM(wp);
        g_scroll -= delta / 2;
        if (g_scroll < 0) g_scroll = 0;
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }
    case WM_KEYDOWN:
        if (wp == VK_TAB) {
            g_section = (g_section + 1) % SEC_COUNT;
            g_scroll = 0;
            InvalidateRect(hwnd, NULL, FALSE);
        } else if (wp == VK_F5) doRefresh();
        else if (wp >= '1' && wp <= '9') {
            g_section = (int)(wp - '1');
            g_scroll = 0;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    case WM_SIZE:
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT client; GetClientRect(hwnd, &client);
        HDC mem = CreateCompatibleDC(dc);
        HBITMAP bmp = CreateCompatibleBitmap(dc, client.right, client.bottom);
        HGDIOBJ ob = SelectObject(mem, bmp);
        paintAll(mem, client);
        BitBlt(dc, 0, 0, client.right, client.bottom, mem, 0, 0, SRCCOPY);
        SelectObject(mem, ob);
        DeleteObject(bmp); DeleteDC(mem);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_CLOSE:
        if (g_minTray && !g_preview) {
            ShowWindow(hwnd, SW_HIDE);
            return 0;
        }
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        Shell_NotifyIconW(NIM_DELETE, &g_nid);
        if (g_mouseHook) UnhookWindowsHookEx(g_mouseHook);
        PostQuitMessage(0);
        return 0;
    default:
        if (msg == g_taskbarCreated && g_taskbarCreated) {
            Shell_NotifyIconW(NIM_ADD, &g_nid);
            updateTray();
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
}
int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, LPWSTR cmd, int show) {
    (void)prev; (void)show;
    g_inst = inst;
    SetProcessDPIAware();
    HDC dc = GetDC(NULL);
    g_scale = GetDeviceCaps(dc, LOGPIXELSX) / 96.0f;
    ReleaseDC(NULL, dc);
    if (g_scale < 0.75f) g_scale = 0.75f;
    if (g_scale > 2.5f) g_scale = 2.5f;
    BOOL anim = TRUE;
    if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &anim, 0))
        g_reduceMotion = anim ? 0 : 1;
    loadSettings();
    applyLanguage();
    loadButtons();
    loadProfiles();
    readWindowsPointer();
    int startTray = cmd && containsI(cmd, L"/tray");
    if (cmd && containsI(cmd, L"--preview")) {
        if (containsI(cmd, L"--preview-en")) { g_langAr = 0; }
        if (containsI(cmd, L"--preview-ar")) { g_langAr = 1; }
        previewData();
        // optional section: --section=N
        const WCHAR *sp = wcsstr(cmd, L"--section=");
        if (sp) {
            int s = _wtoi(sp + 10);
            if (s >= 0 && s < SEC_COUNT) g_section = s;
        }
    }
    g_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    WNDCLASSW wc; memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = wndProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = CreateSolidBrush(C_BG);
    wc.lpszClassName = L"NiteGearWindow";
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    RegisterClassW(&wc);
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"NITE GEAR",
        WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
        S(1180), S(780), NULL, NULL, inst, NULL);
    if (!hwnd) return 1;
    g_hwnd = hwnd;
    applyButtonHook();
    if (startTray || g_startMin) ShowWindow(hwnd, SW_HIDE);
    else ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);
    if (!g_preview) {
        cleanupOldBuild();
        doRefresh();
        if (g_autoUpdate) checkUpdate();
    }
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}
