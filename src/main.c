// WATTLY - Wireless Battery Monitor
// Native Win32, single EXE, no runtime, no installer.
// Shows battery % of wireless devices in the Windows tray + a small window.
// Sources: Windows PnP Bluetooth battery property (HFP headsets etc.),
// BLE GATT Battery Service (0x180F/0x2A19), XInput (Xbox controllers).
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
#include <math.h>
#include <time.h>
#include <stdlib.h>
#include <wininet.h>

#define MAX_DEVICES 32
#define WM_TRAYICON (WM_APP + 1)
#define ID_TRAY 1
#define ID_TIMER 2
#define ID_ANIM 3
#define WATTLY_VERSION L"0.0.2"
#define WATTLY_REPO L"vire67/WATTLY"  // GitHub owner/repo for releases
#define WM_UPDATE_DONE (WM_APP + 7)
#define IDM_OPEN 1001
#define IDM_REFRESH 1002
#define IDM_AUTOSTART 1003
#define IDM_NOTIFY 1004
#define IDM_DIAG 1005
#define IDM_QUIT 1006
#define IDM_LANG 1007
#define IDM_SETTINGS 1008
#define REFRESH_MS 60000
#define LOW_BATTERY 20

typedef struct {
    WCHAR name[128];
    int source; // 0 bluetooth, 1 BLE, 2 wireless, 4 USB, 5 USB wired, 6 2.4GHz receiver
    int percent;      // 0..100, -1 unknown
    int connected;    // 1 yes, 0 no, -1 unknown
    int approx;       // percent is approximate (XInput levels)
    int notifiedLow;  // already sent low-battery balloon
    int charging;     // 1 charging, 0 not, -1 unknown
    int type;         // 0 unknown, 1 mouse, 2 keyboard, 3 headset, 4 controller
    WCHAR displayName[128];
    int colorIdx;     // shape color palette index
    int shapeOverride;// -1 auto, else type value
    int threshold;    // -1 use global, else percent
    int alertOff, pinned, hidden, prevCharging, prevConnected;
    WCHAR pid[8];     // USB product id hex, empty if unknown
    int vid;          // USB vendor id, 0 if unknown
    WCHAR brand[40];  // recognized brand, empty if unknown
    int dpi, polling, idleSec, lowThr;
    int controlState; // 0 n/a, 1 detected, 2 read-ok, 3 write-verified
    int stages[5];    // editable DPI stages
    int stageCount, activeStage, stagesFromMouse, hasBackup;
    int bakDpi, bakPolling, bakIdle, bakLowThr, bakStages[5], bakActive;
    int protocol;     // 0 none, 1 Razer, 2 Logitech, 3 SteelSeries, 4 Compx
    int devIndex;     // Logitech HID++ device index
} Device;

static Device g_dev[MAX_DEVICES];
static int g_count = 0;
static HWND g_hwnd = NULL;
static HINSTANCE g_inst = NULL;
static NOTIFYICONDATAW g_nid;
static HICON g_trayIcon = NULL;
static float g_scale = 1.0f;
static int g_notifyEnabled = 1;
static int g_threshold = 20, g_quietFs = 1, g_fullNotify = 1, g_refreshSec = 60;
static int g_disconnectNotify = 1;
static int g_view = 0; // 0 list, 1 general settings, 2 device settings
static int g_sel = -1;
static HWND g_editName = NULL;
static void resizeWindow(void);
static void logEvent(const WCHAR *text);
static void saveDeviceSettings(Device *d);
static const WCHAR *capabilityText(Device *d);
static const WCHAR *connectionText(Device *d);
static int g_devTab = 0;
static int g_stageSel = 2;
static int g_mode = 1;      // 0 simple, 1 medium, 2 complex
static int g_theme = 0;     // 0 lime, 1 blue, 2 violet, 3 amber
static int g_overlayOn = 1;
static int g_overlayPos = 1; // 0 TL, 1 TR, 2 BL, 3 BR
static int g_overlayShape = 0; // 0 ring, 1 pill, 2 bar, 3 minimal
static DWORD g_overlayUntil = 0;
static int g_prevLowest = -2;
static int g_wizStep = 0;
static HWND g_overlay = NULL;
static DWORD g_startTick = 0;
static COLORREF accentColor(void) {
    static const COLORREF a[4] = {RGB(94, 234, 180), RGB(140,190,255),
                                  RGB(190,160,255), RGB(255,205,120)};
    return a[g_theme & 3];
}
// physics animation: spring-damper per value, 60fps timer
static float g_dispPct[64], g_velPct[64];
static float g_slide = 0, g_slideVel = 0;
static int g_dragDpi = 0, g_dragVal = 0;
static int g_hoverCard = -1;
static int g_reduceMotion = 0; // respects Windows animation setting
static float g_hoverLift = 0, g_hoverVel = 0;
static void startAnim(void) {
    if (g_hwnd) SetTimer(g_hwnd, ID_ANIM, 16, NULL);
}
static int animStep(void) {
    if (g_reduceMotion) {
        for (int i = 0; i < g_count && i < 64; i++) { g_dispPct[i] = (float)g_dev[i].percent; g_velPct[i] = 0; }
        g_slide = 0; g_slideVel = 0;
        g_hoverLift = g_hoverCard >= 0 ? 1.0f : 0.0f; g_hoverVel = 0;
        return 0;
    }
    int busy = 0;
    for (int i = 0; i < g_count && i < 64; i++) {
        float target = (float)g_dev[i].percent;
        float f = (target - g_dispPct[i]) * 0.14f;   // spring
        g_velPct[i] = (g_velPct[i] + f) * 0.76f;     // damping
        g_dispPct[i] += g_velPct[i];
        if (fabsf(target - g_dispPct[i]) > 0.05f ||
            fabsf(g_velPct[i]) > 0.05f) busy = 1;
        else { g_dispPct[i] = target; g_velPct[i] = 0; }
    }
    float ht = g_hoverCard >= 0 ? 1.0f : 0.0f;
    g_hoverVel = (g_hoverVel + (ht - g_hoverLift) * 0.22f) * 0.72f;
    g_hoverLift += g_hoverVel;
    if (fabsf(ht - g_hoverLift) > 0.01f) busy = 1;
    float f = (0 - g_slide) * 0.16f;
    g_slideVel = (g_slideVel + f) * 0.74f;
    g_slide += g_slideVel;
    if (fabsf(g_slide) > 0.002f || fabsf(g_slideVel) > 0.002f) busy = 1;
    else { g_slide = 0; g_slideVel = 0; }
    return busy;
}
static WCHAR g_lastUpdate[32] = L"";
static void doRefresh(void);
static int g_diagPnp = 0, g_diagBle = 0, g_diagXinput = 0, g_diagRazer = 0, g_diagHid = 0;
static int g_langAr = 1;      // UI language: 1 Arabic, 0 English
static int g_langSetting = 0; // 0 auto (Windows), 1 Arabic, 2 English
static const WCHAR *tr(const WCHAR *ar, const WCHAR *en) { return g_langAr ? ar : en; }
static const WCHAR *sourceText(int code) {
    if (code == 1) return tr(L"بلوتوث منخفض الطاقة", L"Bluetooth LE");
    if (code == 6) return tr(L"مستقبل لاسلكي 2.4GHz", L"2.4GHz wireless receiver");
    if (code == 5) return tr(L"USB سلكي", L"USB wired");
    if (code == 4) return tr(L"USB", L"USB");
    if (code == 2) return tr(L"لاسلكي", L"Wireless");
    return tr(L"بلوتوث", L"Bluetooth");
}
static RECT g_btnRefresh, g_btnBt, g_dpiSlider;
static UINT g_taskbarCreated = 0;
#define WM_SCAN_DONE (WM_APP + 11)
#define WM_MOUSE_DONE (WM_APP + 12)
static Device g_fresh[MAX_DEVICES];
static int g_freshN = 0;
static volatile LONG g_scanBusy = 0, g_mouseBusy = 0;

static int S(int v) { return (int)(v * g_scale + 0.5f); }

// ---------- small helpers ----------
static void copyW(WCHAR *dst, size_t cap, const WCHAR *src) {
    if (!src) src = L"";
    wcsncpy(dst, src, cap - 1);
    dst[cap - 1] = 0;
}
static int containsI(const WCHAR *hay, const WCHAR *needle) {
    size_t hn = wcslen(hay), nn = wcslen(needle);
    if (nn == 0 || nn > hn) return 0;
    for (size_t i = 0; i + nn <= hn; i++)
        if (_wcsnicmp(hay + i, needle, nn) == 0) return 1;
    return 0;
}
static void cleanName(WCHAR *name) {
    static const WCHAR *suffixes[] = {
        L" Hands-Free AG", L" Hands-Free", L" Avrcp Transport",
        L" Stereo", L" LE Audio", L" Bluetooth LE", NULL
    };
    for (int i = 0; suffixes[i]; i++) {
        size_t nl = wcslen(name), sl = wcslen(suffixes[i]);
        if (nl > sl && _wcsicmp(name + nl - sl, suffixes[i]) == 0) {
            name[nl - sl] = 0;
            break;
        }
    }
    // trim trailing spaces
    size_t n = wcslen(name);
    while (n > 0 && name[n - 1] == L' ') name[--n] = 0;
}


// ---------- Brand recognition database ----------
// VID facts from public USB ID lists and open-source battery projects
// (Cheddar, HaloBattery, BatteryHub compatibility tables; facts only).
// Shared receiver VIDs (3151/320F/3554/248A...) serve several Chinese
// brands, so their label names the family, not one brand.
typedef struct { int vid; const WCHAR *brand; int typeHint; } BrandVid;
static const BrandVid BRAND_VIDS[] = {
    {0x1532, L"Razer", 0}, {0x046D, L"Logitech", 0},
    {0x1038, L"SteelSeries", 0}, {0x1B1C, L"Corsair", 0},
    {0x03F0, L"HyperX", 0}, {0x0951, L"HyperX", 0},
    {0x0B05, L"ASUS ROG", 0}, {0x1462, L"MSI", 0},
    {0x258A, L"Glorious", 1}, {0x361D, L"Finalmouse", 1},
    {0x3710, L"Pulsar", 1}, {0x3367, L"Endgame Gear", 1},
    {0x04A5, L"Zowie / BenQ", 1}, {0x2516, L"Cooler Master", 0},
    {0x1E7D, L"Roccat", 0}, {0x3434, L"Keychron", 0},
    {0x19F5, L"NuPhy", 2}, {0x24AE, L"Rapoo", 0},
    {0x2DC8, L"8BitDo", 4}, {0x3537, L"GameSir", 4},
    {0x045E, L"Xbox / Microsoft", 4}, {0x054C, L"PlayStation / Sony", 0},
    {0x057E, L"Nintendo", 4}, {0x05AC, L"Apple", 0},
    {0x373B, L"ATK / VXE", 1}, {0x260D, L"Dareu", 1},
    {0x3151, L"MonsGeek / Akko / Ajazz", 0},
    {0x320F, L"AULA / MCHOSE / VGN", 2},
    {0x3554, L"VXE / Ajazz / MCHOSE", 0},
    {0x248A, L"Ajazz", 1}, {0x249A, L"Ajazz", 1},
    {0x363C, L"Ajazz", 1}, {0xA8A5, L"Ajazz", 1}, {0xA8A4, L"Ajazz", 1},
    {0x1A2C, L"Attack Shark / Ajazz", 2},
    {0x1D57, L"AULA / Attack Shark", 0},
    {0x04D9, L"Redragon / Holtek", 0},
    {0x373E, L"Attack Shark / LAMZU", 1}, {0x1915, L"Darmoshark / Ninjutso", 1},
    {0x36A7, L"WLmouse", 1}, {0x33E4, L"G-Wolves", 1},
    {0x3057, L"VAXEE", 1}, {0x5253, L"MCHOSE", 0},
    {0x391D, L"VGN", 1}, {0x379A, L"HATOR", 1},
    {0x3770, L"Hitscan", 1}, {0x093A, L"Ninjutso", 1}, {0x2972, L"FiiO", 5},
    {0, NULL, 0}
};
static const WCHAR *BRAND_NAMES[] = {
    L"razer", L"logitech", L"steelseries", L"corsair", L"hyperx",
    L"asus", L"rog", L"msi", L"glorious", L"finalmouse", L"pulsar",
    L"lamzu", L"ninjutso", L"endgame", L"zowie", L"benq",
    L"cooler master", L"roccat", L"turtle beach", L"keychron",
    L"attack shark", L"aula", L"ajazz", L"darmoshark", L"vxe",
    L"atk", L"vgn", L"zaopin", L"mchose", L"delux", L"fantech",
    L"redragon", L"havit", L"rapoo", L"dareu", L"machenike",
    L"gamesir", L"8bitdo", L"xbox", L"dualsense", L"dualshock",
    L"nintendo", L"akko", L"monsgeek", L"epomaker", L"nuphy",
    L"wlmouse", L"g-wolves", L"scyrox", L"incott", NULL
};
static const WCHAR *brandFromVid(int vid, int *typeHint) {
    for (int i = 0; BRAND_VIDS[i].brand; i++)
        if (BRAND_VIDS[i].vid == vid) {
            if (typeHint) *typeHint = BRAND_VIDS[i].typeHint;
            return BRAND_VIDS[i].brand;
        }
    return NULL;
}
static int nameHasAny(const WCHAR *name, const WCHAR *const *words) {
    for (int i = 0; words[i]; i++)
        if (containsI(name, words[i])) return 1;
    return 0;
}
static int inferType(const WCHAR *name) {
    static const WCHAR *const mice[] = {
        L"mouse", L"viper", L"basilisk", L"deathadder", L"cobra",
        L"naga", L"orochi", L"g pro", L"superlight", L"mx master",
        L"mx anywhere", L"g305", L"g502", L"g703", L"g903", L"aerox",
        L"rival", L"prime", L"harpe", L"keris", L"chakram", L"gladius",
        L"pulsefire", L"haste", L"model o", L"model d", L"ultralight",
        L"starlight", L"xlite", L"atlantis", L"maya", L"thorn",
        L"sora", L"op1", L"xm1", L"xm2", L"mm711", L"mm731", L"kone",
        L"burst", L"kain", L"aj159", L"aj179", L"aj139", L"aj199",
        L"attack shark x", L"r1", L"r3", L"x3", L"x6", L"x11",
        L"darmoshark", L"vxe r1", L"dragonfly", L"zaopin", L"mchose a",
        L"mchose l7", L"mchose m7", L"delux", L"fantech", L"havit",
        L"dareu a", L"machenike", L"lamzu", L"ninjutso", L"pulsar",
        L"finalmouse", L"glorious", L"endgame", L"zowie", NULL};
    static const WCHAR *const kbs[] = {
        L"keyboard", L"blackwidow", L"huntsman", L"deathstalker",
        L"apex", L"k70", L"k65", L"k100", L"alloy", L"azoth",
        L"strix", L"keychron", L"ak992", L"ak820", L"ak870", L"ak35",
        L"aula f", L"f75", L"f87", L"f99", L"redragon k", L"dareu ek",
        L"machenike k", L"mchose k", L"mchose g", L"mx keys",
        L"magic keyboard", L"nuphy", L"akko", L"monsgeek", L"epomaker",
        L"vgn v", L"vxe75", L"atk v", L"attack shark x98",
        L"attack shark k", NULL};
    static const WCHAR *const heads[] = {
        L"headset", L"headphone", L"arctis", L"blackshark", L"kraken",
        L"barracuda", L"kai ra", L"kaira", L"cloud", L"g733", L"g pro x",
        L"hs80", L"hs65", L"virtuoso", L"rog delta", L"rog cetra",
        L"pulse elite", L"inzone", L"wh-1000", L"wf-1000", L"airpods",
        L"buds", L"earbuds", L"turtle beach", L"stealth", NULL};
    static const WCHAR *const pads[] = {
        L"controller", L"xbox", L"dualsense", L"dualshock", L"8bitdo",
        L"gamesir", L"vader", L"cyclone", L"tarantula", L"pro controller",
        L"joy-con", L"gamepad", NULL};
    if (nameHasAny(name, pads)) return 4;
    if (nameHasAny(name, heads)) return 3;
    if (nameHasAny(name, kbs)) return 2;
    if (nameHasAny(name, mice)) return 1;
    return 0;
}
static const WCHAR *brandFromName(const WCHAR *name) {
    static const struct { const WCHAR *key; const WCHAR *brand; } map[] = {
        {L"attack shark", L"Attack Shark"}, {L"ajazz", L"Ajazz"},
        {L"aula", L"AULA"}, {L"darmoshark", L"Darmoshark"},
        {L"lamzu", L"Lamzu"}, {L"ninjutso", L"Ninjutso"},
        {L"zaopin", L"Zaopin"}, {L"mchose", L"MCHOSE"},
        {L"delux", L"Delux"}, {L"fantech", L"Fantech"},
        {L"redragon", L"Redragon"}, {L"havit", L"Havit"},
        {L"rapoo", L"Rapoo"}, {L"dareu", L"Dareu"},
        {L"machenike", L"Machenike"}, {L"gamesir", L"GameSir"},
        {L"8bitdo", L"8BitDo"}, {L"keychron", L"Keychron"},
        {L"steelseries", L"SteelSeries"}, {L"logitech", L"Logitech"},
        {L"razer", L"Razer"}, {L"corsair", L"Corsair"},
        {L"hyperx", L"HyperX"}, {L"glorious", L"Glorious"},
        {L"finalmouse", L"Finalmouse"}, {L"pulsar", L"Pulsar"},
        {L"endgame", L"Endgame Gear"}, {L"zowie", L"Zowie / BenQ"},
        {L"cooler master", L"Cooler Master"}, {L"roccat", L"Roccat"},
        {L"turtle beach", L"Turtle Beach"}, {L"vgn", L"VGN"},
        {L"vxe", L"VXE"}, {L"atk", L"ATK"}, {L"akko", L"Akko"},
        {L"monsgeek", L"MonsGeek"}, {L"epomaker", L"Epomaker"},
        {L"nuphy", L"NuPhy"}, {L"dualsense", L"PlayStation / Sony"},
        {L"xbox", L"Xbox / Microsoft"}, {NULL, NULL}};
    for (int i = 0; map[i].key; i++)
        if (containsI(name, map[i].key)) return map[i].brand;
    return NULL;
}

static void addDevice(Device *list, int *count, const WCHAR *rawName,
                      int percent, int connected, int approx, int source) {
    if (percent < -1) return;
    if (percent > 100) percent = 100;
    WCHAR name[128];
    copyW(name, 128, rawName);
    cleanName(name);
    if (name[0] == 0) copyW(name, 128, tr(L"جهاز لاسلكي", L"Wireless device"));
    for (int i = 0; i < *count; i++) {
        if (_wcsicmp(list[i].name, name) == 0) {
            // prefer connected reading, then exact over approx
            if ((list[i].percent < 0 && percent >= 0) ||
                (percent >= 0 && connected == 1 && list[i].connected != 1) ||
                (percent >= 0 && list[i].approx && !approx)) {
                list[i].percent = percent;
                list[i].connected = connected;
                list[i].approx = approx;
                list[i].source = source;
            }
            return;
        }
    }
    if (*count >= MAX_DEVICES) return;
    Device *d = &list[(*count)++];
    memset(d, 0, sizeof(*d));
    d->charging = -1;
    d->shapeOverride = -1; d->threshold = -1; d->prevCharging = -1;
    d->prevConnected = -1;
    d->lowThr = -1;
    { static const int def[5] = {400,800,1600,3200,6400};
      for (int i = 0; i < 5; i++) d->stages[i] = def[i]; }
    d->type = inferType(name);
    { const WCHAR *br = brandFromName(name);
      if (br) copyW(d->brand, 40, br); }
    copyW(d->name, 128, name);
    copyW(d->displayName, 128, d->name);
    d->source = source;
    d->percent = percent;
    d->connected = connected;
    d->approx = approx;
}

// ---------- PnP property helpers ----------
static const DEVPROPKEY KEY_BATTERY =
    {{0x104EA319,0x6EE2,0x4701,{0xBD,0x47,0x8D,0xDB,0xF4,0x25,0xBB,0xE5}}, 2};
static const DEVPROPKEY KEY_FRIENDLY =
    {{0xA45C254E,0xDF1C,0x4EFD,{0x80,0x20,0x67,0xD1,0x46,0xA8,0x50,0xE0}}, 14};
static const DEVPROPKEY KEY_CONNECTED =
    {{0x83DA6326,0x97A6,0x4088,{0x94,0x53,0xA1,0x92,0x3F,0x57,0x3B,0x29}}, 15};
static const DEVPROPKEY KEY_PARENT =
    {{0x4340A6C5,0x93FA,0x4706,{0x97,0x2C,0x7B,0x64,0x80,0x08,0xA5,0xA7}}, 8};

static int getPropString(HDEVINFO set, SP_DEVINFO_DATA *data,
                         const DEVPROPKEY *key, WCHAR *out, DWORD capChars) {
    DEVPROPTYPE type = 0; DWORD need = 0;
    if (!SetupDiGetDevicePropertyW(set, data, key, &type, (PBYTE)out,
                                   capChars * sizeof(WCHAR), &need, 0))
        return 0;
    if (type != DEVPROP_TYPE_STRING) return 0;
    out[capChars - 1] = 0;
    return out[0] != 0;
}

// Source 1: PnP Bluetooth battery property (what Windows Settings shows)
static void scanPnp(Device *list, int *count) {
    HDEVINFO set = SetupDiGetClassDevsW(NULL, L"BTHENUM", NULL,
                                        DIGCF_PRESENT | DIGCF_ALLCLASSES);
    if (set == INVALID_HANDLE_VALUE) return;
    SP_DEVINFO_DATA data; data.cbSize = sizeof(data);
    for (DWORD i = 0; SetupDiEnumDeviceInfo(set, i, &data); i++) {
        DEVPROPTYPE type = 0; DWORD need = 0; BYTE buf[8] = {0};
        int percent = -1;
        if (SetupDiGetDevicePropertyW(set, &data, &KEY_BATTERY, &type,
                                      buf, sizeof(buf), &need, 0)) {
            if (type == DEVPROP_TYPE_BYTE) percent = buf[0];
            else if (type == DEVPROP_TYPE_UINT32) percent = (int)*(DWORD *)buf;
            else if (type == DEVPROP_TYPE_INT32) percent = *(int *)buf;
            if (percent > 100) percent = -1;
        }
        WCHAR name[128] = L"";
        if (!getPropString(set, &data, &KEY_FRIENDLY, name, 128)) continue;
        int connected = -1;
        DEVPROPTYPE ct = 0; BYTE cb[4] = {0}; DWORD cn = 0;
        if (SetupDiGetDevicePropertyW(set, &data, &KEY_CONNECTED, &ct,
                                      cb, sizeof(cb), &cn, 0) &&
            ct == DEVPROP_TYPE_BOOLEAN)
            connected = cb[0] ? 1 : 0;
        if (percent < 0) {
            // no battery exposed: still list connected, named devices,
            // but skip generic Bluetooth service nodes
            if (connected != 1) continue;
            static const WCHAR *const svc[] = {
                L"Bluetooth", L"Generic", L"Service", L"RFCOMM",
                L"Enumerator", L"Transport", L"LE ", NULL};
            int generic = 0;
            for (int k = 0; svc[k]; k++)
                if (containsI(name, svc[k])) generic = 1;
            if (generic || inferType(name) == 0) continue;
        }
        int before = *count;
        addDevice(list, count, name, percent, connected, 0, 0);
        if (*count > before) g_diagPnp++;
    }
    SetupDiDestroyDeviceInfoList(set);
}

// ---------- Source 2: BLE GATT Battery Service ----------
typedef struct { GUID ServiceUuid; USHORT AttributeHandle; } BthGattService;
typedef struct {
    GUID CharacteristicUuid; USHORT AttributeHandle;
    USHORT CharacteristicValueHandle;
    BOOLEAN IsBroadcastable, IsReadable, IsWritable, IsWritableWithoutResponse;
    BOOLEAN IsSignedWritable, IsNotifiable, IsIndicatable, HasExtendedProperties;
} BthGattChar;
typedef struct { ULONG DataSize; UCHAR Data[1]; } BthGattValue;
typedef HRESULT (WINAPI *PFN_GattServices)(HANDLE, USHORT, BthGattService *, USHORT *, ULONG);
typedef HRESULT (WINAPI *PFN_GattChars)(HANDLE, BthGattService *, USHORT, BthGattChar *, USHORT *, ULONG);
typedef HRESULT (WINAPI *PFN_GattValue)(HANDLE, BthGattChar *, ULONG, BthGattValue *, USHORT *, ULONG);

static int guidEq(const GUID *a, const GUID *b) { return memcmp(a, b, sizeof(GUID)) == 0; }

// walk up parents to find a human device name
static void bleDeviceName(HDEVINFO set, SP_DEVINFO_DATA *data, WCHAR *out, DWORD cap) {
    copyW(out, cap, tr(L"جهاز بلوتوث", L"Bluetooth device"));
    WCHAR name[128] = L"";
    SP_DEVINFO_DATA cur = *data;
    HDEVINFO curSet = set;
    int ownSet = 0;
    for (int depth = 0; depth < 4; depth++) {
        if (getPropString(curSet, &cur, &KEY_FRIENDLY, name, 128) &&
            !containsI(name, L"Bluetooth LE") &&
            !containsI(name, L"Generic Attribute") &&
            !containsI(name, L"Battery Service") &&
            !containsI(name, L"Bluetooth Low Energy")) {
            copyW(out, cap, name);
            break;
        }
        WCHAR parentId[256] = L"";
        if (!getPropString(curSet, &cur, &KEY_PARENT, parentId, 256)) break;
        HDEVINFO ns = SetupDiCreateDeviceInfoList(NULL, NULL);
        if (ns == INVALID_HANDLE_VALUE) break;
        SP_DEVINFO_DATA nd; nd.cbSize = sizeof(nd);
        if (!SetupDiOpenDeviceInfoW(ns, parentId, NULL, 0, &nd)) {
            SetupDiDestroyDeviceInfoList(ns);
            break;
        }
        if (ownSet) SetupDiDestroyDeviceInfoList(curSet);
        curSet = ns; cur = nd; ownSet = 1;
    }
    if (ownSet) SetupDiDestroyDeviceInfoList(curSet);
}

static void scanBle(Device *list, int *count) {
    HMODULE dll = LoadLibraryW(L"BluetoothApis.dll");
    if (!dll) return;
    PFN_GattServices pServices = (PFN_GattServices)GetProcAddress(dll, "BluetoothGATTGetServices");
    PFN_GattChars pChars = (PFN_GattChars)GetProcAddress(dll, "BluetoothGATTGetCharacteristics");
    PFN_GattValue pValue = (PFN_GattValue)GetProcAddress(dll, "BluetoothGATTGetCharacteristicValue");
    if (!pServices || !pChars || !pValue) { FreeLibrary(dll); return; }

    static const GUID BAS = {0x0000180F,0x0000,0x1000,{0x80,0x00,0x00,0x80,0x5F,0x9B,0x34,0xFB}};
    static const GUID BATLVL = {0x00002A19,0x0000,0x1000,{0x80,0x00,0x00,0x80,0x5F,0x9B,0x34,0xFB}};
    HDEVINFO set = SetupDiGetClassDevsW(&BAS, NULL, NULL,
                                        DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE) { FreeLibrary(dll); return; }
    SP_DEVICE_INTERFACE_DATA iface; iface.cbSize = sizeof(iface);
    for (DWORD i = 0; SetupDiEnumDeviceInterfaces(set, NULL, &BAS, i, &iface); i++) {
        DWORD need = 0;
        SetupDiGetDeviceInterfaceDetailW(set, &iface, NULL, 0, &need, NULL);
        if (need == 0 || need > 8192) continue;
        SP_DEVICE_INTERFACE_DETAIL_DATA_W *detail =
            (SP_DEVICE_INTERFACE_DETAIL_DATA_W *)malloc(need);
        if (!detail) continue;
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        SP_DEVINFO_DATA dev; dev.cbSize = sizeof(dev);
        if (!SetupDiGetDeviceInterfaceDetailW(set, &iface, detail, need, NULL, &dev)) {
            free(detail); continue;
        }
        WCHAR name[128];
        bleDeviceName(set, &dev, name, 128);
        HANDLE h = CreateFileW(detail->DevicePath, GENERIC_READ,
                               FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                               OPEN_EXISTING, 0, NULL);
        free(detail);
        if (h == INVALID_HANDLE_VALUE) continue;
        USHORT svcCount = 0;
        pServices(h, 0, NULL, &svcCount, 0);
        if (svcCount > 0 && svcCount < 64) {
            BthGattService *svcs = (BthGattService *)calloc(svcCount, sizeof(BthGattService));
            USHORT got = 0;
            if (svcs && pServices(h, svcCount, svcs, &got, 0) == S_OK) {
                for (USHORT s = 0; s < got; s++) {
                    if (!guidEq(&svcs[s].ServiceUuid, &BAS)) continue;
                    USHORT chCount = 0;
                    pChars(h, &svcs[s], 0, NULL, &chCount, 0);
                    if (chCount == 0 || chCount > 32) continue;
                    BthGattChar *chs = (BthGattChar *)calloc(chCount, sizeof(BthGattChar));
                    USHORT chGot = 0;
                    if (chs && pChars(h, &svcs[s], chCount, chs, &chGot, 0) == S_OK) {
                        for (USHORT c = 0; c < chGot; c++) {
                            if (!guidEq(&chs[c].CharacteristicUuid, &BATLVL)) continue;
                            BYTE vbuf[64] = {0};
                            USHORT vNeed = 0;
                            if (pValue(h, &chs[c], sizeof(vbuf),
                                       (BthGattValue *)vbuf, &vNeed, 0) == S_OK) {
                                BthGattValue *v = (BthGattValue *)vbuf;
                                if (v->DataSize >= 1 && v->Data[0] <= 100) {
                                    int before = *count;
                                    addDevice(list, count, name, v->Data[0], 1, 0, 1);
                                    if (*count > before) g_diagBle++;
                                }
                            }
                        }
                    }
                    free(chs);
                }
            }
            free(svcs);
        }
        CloseHandle(h);
    }
    SetupDiDestroyDeviceInfoList(set);
    FreeLibrary(dll);
}

// ---------- Source 3: XInput (Xbox controllers) ----------
typedef struct { BYTE BatteryType; BYTE BatteryLevel; } XBattery;
typedef DWORD (WINAPI *PFN_XBattery)(DWORD, BYTE, XBattery *);
static void scanXinput(Device *list, int *count) {
    static const WCHAR *dlls[] = {L"xinput1_4.dll", L"xinput1_3.dll", L"xinput9_1_0.dll", NULL};
    HMODULE dll = NULL; PFN_XBattery fn = NULL;
    for (int i = 0; dlls[i] && !fn; i++) {
        dll = LoadLibraryW(dlls[i]);
        if (dll) fn = (PFN_XBattery)GetProcAddress(dll, "XInputGetBatteryInformation");
        if (dll && !fn) { FreeLibrary(dll); dll = NULL; }
    }
    if (!fn) return;
    static const int levels[] = {10, 30, 65, 100};
    for (DWORD i = 0; i < 4; i++) {
        XBattery b = {0, 0};
        if (fn(i, 0 /*gamepad*/, &b) != ERROR_SUCCESS) continue;
        if (b.BatteryType == 0 /*disconnected*/ || b.BatteryType == 1 /*wired*/)
            continue;
        if (b.BatteryLevel > 3) continue;
        WCHAR name[64];
        _snwprintf(name, 64, L"Xbox Controller %lu", (unsigned long)(i + 1));
        int before = *count;
        addDevice(list, count, name, levels[b.BatteryLevel], 1, 1, 2);
        if (*count > before) g_diagXinput++;
    }
    FreeLibrary(dll);
}

// ---------- Source 4: Razer wireless (90-byte HID feature report) ----------
// Protocol as documented by OpenRazer: class 0x07, id 0x80 battery (0-255),
// id 0x84 charging. Read-only queries; no settings are written.
typedef BOOLEAN (WINAPI *PFN_HidFeature)(HANDLE, PVOID, ULONG);
static int razerQuery(HANDLE h, PFN_HidFeature setF, PFN_HidFeature getF,
                      BYTE transId, BYTE cmdId, BYTE *arg1) {
    for (int attempt = 0; attempt < 2; attempt++) {
        BYTE buf[91]; memset(buf, 0, sizeof(buf));
        buf[0] = 0;          // report id
        buf[1] = 0;          // status
        buf[2] = transId;    // transaction id
        buf[6] = 2;          // data size
        buf[7] = 0x07;       // command class: power
        buf[8] = cmdId;      // command id
        BYTE crc = 0;
        for (int i = 3; i <= 88; i++) crc ^= buf[i];
        buf[89] = crc;
        if (!setF(h, buf, sizeof(buf))) return 0;
        Sleep(150);
        BYTE resp[91]; memset(resp, 0, sizeof(resp));
        resp[0] = 0;
        if (!getF(h, resp, sizeof(resp))) return 0;
        if (resp[1] == 0x01) { Sleep(150); continue; } // busy, retry once
        if (resp[1] != 0x02) return 0;                 // not OK
        if (resp[7] != 0x07 || resp[8] != cmdId) return 0;
        *arg1 = resp[10]; // arguments[1]
        return 1;
    }
    return 0;
}
static const WCHAR *razerName(const WCHAR *path, WCHAR *fallback) {
    // known PIDs (wired / receiver); name only, protocol is the same family
    static const struct { const WCHAR *pid; const WCHAR *name; } known[] = {
        {L"pid_00de", L"Razer Viper V3 Pro SE"}, {L"pid_00df", L"Razer Viper V3 Pro SE"},
        {L"pid_00c0", L"Razer Viper V3 Pro"},    {L"pid_00c1", L"Razer Viper V3 Pro"},
        {L"pid_00b8", L"Razer Viper V3 HyperSpeed"},
        {L"pid_00a5", L"Razer Viper V2 Pro"},    {L"pid_00a6", L"Razer Viper V2 Pro"},
        {L"pid_009c", L"Razer DeathAdder V3 Pro"}, {L"pid_009d", L"Razer DeathAdder V3 Pro"},
        {L"pid_00b6", L"Razer Basilisk V3 Pro"}, {L"pid_00b7", L"Razer Basilisk V3 Pro"},
        {L"pid_00b2", L"Razer Cobra Pro"},       {L"pid_00b3", L"Razer Cobra Pro"},
        {NULL, NULL}
    };
    for (int i = 0; known[i].pid; i++)
        if (containsI(path, known[i].pid)) return known[i].name;
    return fallback;
}
static void scanRazer(Device *list, int *count) {
    HMODULE hid = LoadLibraryW(L"hid.dll");
    if (!hid) return;
    PFN_HidFeature setF = (PFN_HidFeature)GetProcAddress(hid, "HidD_SetFeature");
    PFN_HidFeature getF = (PFN_HidFeature)GetProcAddress(hid, "HidD_GetFeature");
    if (!setF || !getF) { FreeLibrary(hid); return; }
    static const GUID HID_GUID =
        {0x4D1E55B2,0xF16F,0x11CF,{0x88,0xCB,0x00,0x11,0x11,0x00,0x00,0x30}};
    HDEVINFO set = SetupDiGetClassDevsW(&HID_GUID, NULL, NULL,
                                        DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE) { FreeLibrary(hid); return; }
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
        if (!SetupDiGetDeviceInterfaceDetailW(set, &iface, detail, need, NULL, &dev)) {
            free(detail); continue;
        }
        if (!containsI(detail->DevicePath, L"vid_1532")) { free(detail); continue; }
        WCHAR friendly[128] = L"Razer device";
        getPropString(set, &dev, &KEY_FRIENDLY, friendly, 128);
        const WCHAR *name = razerName(detail->DevicePath, friendly);
        WCHAR pid[8] = L"";
        {
            const WCHAR *pp = detail->DevicePath;
            for (; *pp; pp++) {
                if ((pp[0] == L'p' || pp[0] == L'P') &&
                    (pp[1] == L'i' || pp[1] == L'I') &&
                    (pp[2] == L'd' || pp[2] == L'D') && pp[3] == L'_') {
                    for (int k = 0; k < 4 && pp[4 + k]; k++) {
                        WCHAR c = pp[4 + k];
                        if (c >= L'A' && c <= L'F') c += 32;
                        pid[k] = c;
                    }
                    break;
                }
            }
        }
        HANDLE h = CreateFileW(detail->DevicePath, 0,
                               FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                               OPEN_EXISTING, 0, NULL);
        if (h == INVALID_HANDLE_VALUE)
            h = CreateFileW(detail->DevicePath, GENERIC_READ | GENERIC_WRITE,
                            FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                            OPEN_EXISTING, 0, NULL);
        free(detail);
        if (h == INVALID_HANDLE_VALUE) continue;
        BYTE level = 0;
        // modern mice answer transaction 0x1f; older ones 0xff / 0x3f
        static const BYTE transIds[] = {0x1f, 0xff, 0x3f};
        int ok = 0;
        for (int t = 0; t < 3 && !ok; t++)
            ok = razerQuery(h, setF, getF, transIds[t], 0x80, &level);
        if (ok) {
            int percent = (level * 100 + 127) / 255;
            int before = *count;
            addDevice(list, count, name, percent, 1, 0, 2);
            // find the entry (new or deduped) and attach charging + type
            for (int j = 0; j < *count; j++) {
                if (_wcsicmp(list[j].name, name) == 0) {
                    copyW(list[j].pid, 8, pid);
                    list[j].vid = 0x1532;
                    copyW(list[j].brand, 40, L"Razer");
                    list[j].protocol = 1;
                    list[j].source = (_wcsicmp(pid, L"00de") == 0 ||
                                      _wcsicmp(pid, L"00c0") == 0) ? 5 : 6;
                    if (list[j].controlState == 0) list[j].controlState = 1;
                    list[j].percent = percent;
                    list[j].connected = 1;
                    if (list[j].type == 0) list[j].type = 1;
                    BYTE charging = 0;
                    if (razerQuery(h, setF, getF, 0x1f, 0x84, &charging))
                        list[j].charging = charging ? 1 : 0;
                    break;
                }
            }
            if (*count > before) g_diagRazer++;
            CloseHandle(h);
            // one answering interface per physical mouse is enough per name;
            // other interfaces of the same mouse will dedupe by name anyway
            continue;
        }
        CloseHandle(h);
    }
    SetupDiDestroyDeviceInfoList(set);
    FreeLibrary(hid);
}

// ---------- Razer mouse control (DPI / polling / power) ----------
// Commands documented by OpenRazer & freenapse (MIT): class 0x04 DPI,
// class 0x00 polling, class 0x07 power. Writes only to known PIDs,
// always read back to verify.
static int razerCmd(HANDLE h, PFN_HidFeature setF, PFN_HidFeature getF,
                    BYTE cls, BYTE id, BYTE dataSize, const BYTE *args,
                    BYTE *respArgs) {
    for (int attempt = 0; attempt < 2; attempt++) {
        BYTE buf[91]; memset(buf, 0, sizeof(buf));
        buf[2] = 0x1f;
        buf[6] = dataSize;
        buf[7] = cls;
        buf[8] = id;
        if (args && dataSize) memcpy(buf + 9, args, dataSize);
        BYTE crc = 0;
        for (int i = 3; i <= 88; i++) crc ^= buf[i];
        buf[89] = crc;
        if (!setF(h, buf, sizeof(buf))) return 0;
        Sleep(150);
        BYTE resp[91]; memset(resp, 0, sizeof(resp));
        if (!getF(h, resp, sizeof(resp))) return 0;
        if (resp[1] == 0x01) { Sleep(150); continue; }
        if (resp[1] != 0x02) return 0;
        if (resp[7] != cls || resp[8] != id) return 0;
        if (respArgs) memcpy(respArgs, resp + 9, 80);
        return 1;
    }
    return 0;
}
typedef struct {
    HANDLE h;
    HMODULE hid;
    PFN_HidFeature setF, getF;
} RazerConn;
static int razerOpenPid(const WCHAR *pid, RazerConn *c) {
    memset(c, 0, sizeof(*c));
    c->hid = LoadLibraryW(L"hid.dll");
    if (!c->hid) return 0;
    c->setF = (PFN_HidFeature)GetProcAddress(c->hid, "HidD_SetFeature");
    c->getF = (PFN_HidFeature)GetProcAddress(c->hid, "HidD_GetFeature");
    if (!c->setF || !c->getF) { FreeLibrary(c->hid); return 0; }
    static const GUID HID_GUID =
        {0x4D1E55B2,0xF16F,0x11CF,{0x88,0xCB,0x00,0x11,0x11,0x00,0x00,0x30}};
    HDEVINFO set = SetupDiGetClassDevsW(&HID_GUID, NULL, NULL,
                                        DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE) { FreeLibrary(c->hid); return 0; }
    SP_DEVICE_INTERFACE_DATA iface; iface.cbSize = sizeof(iface);
    int found = 0;
    for (DWORD i = 0;
         SetupDiEnumDeviceInterfaces(set, NULL, &HID_GUID, i, &iface); i++) {
        DWORD need = 0;
        SetupDiGetDeviceInterfaceDetailW(set, &iface, NULL, 0, &need, NULL);
        if (need == 0 || need > 8192) continue;
        SP_DEVICE_INTERFACE_DETAIL_DATA_W *detail =
            (SP_DEVICE_INTERFACE_DETAIL_DATA_W *)malloc(need);
        if (!detail) continue;
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        if (!SetupDiGetDeviceInterfaceDetailW(set, &iface, detail, need,
                                              NULL, NULL)) {
            free(detail); continue;
        }
        WCHAR needle[32];
        _snwprintf(needle, 32, L"vid_1532&pid_%s", pid);
        if (!containsI(detail->DevicePath, needle)) { free(detail); continue; }
        HANDLE h = CreateFileW(detail->DevicePath, 0,
                               FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                               OPEN_EXISTING, 0, NULL);
        if (h == INVALID_HANDLE_VALUE)
            h = CreateFileW(detail->DevicePath, GENERIC_READ | GENERIC_WRITE,
                            FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                            OPEN_EXISTING, 0, NULL);
        free(detail);
        if (h == INVALID_HANDLE_VALUE) continue;
        BYTE args[80] = {0};
        if (razerCmd(h, c->setF, c->getF, 0x07, 0x80, 2, NULL, args)) {
            c->h = h; found = 1; break;
        }
        CloseHandle(h);
    }
    SetupDiDestroyDeviceInfoList(set);
    if (!found) FreeLibrary(c->hid);
    return found;
}
static void razerClose(RazerConn *c) {
    if (c->h) CloseHandle(c->h);
    if (c->hid) FreeLibrary(c->hid);
    memset(c, 0, sizeof(*c));
}
static WCHAR g_mouseStatus[160] = L"";
static void logiMouseRead(Device *d);
static void logiMouseWriteDpi(Device *d, int dpi);
static void mouseReadAll(Device *d) {
    if (d->protocol == 2) { logiMouseRead(d); return; }
    RazerConn c;
    if (!razerOpenPid(d->pid, &c)) {
        copyW(g_mouseStatus, 160,
              tr(L"ما رد الماوس، حرّكه وأغلق Synapse ثم جرّب",
                 L"Mouse did not answer; move it, close Synapse, retry"));
        return;
    }
    BYTE a[80];
    if (razerCmd(c.h, c.setF, c.getF, 0x04, 0x85, 7, NULL, a))
        d->dpi = (a[1] << 8) | a[2];
    if (razerCmd(c.h, c.setF, c.getF, 0x00, 0x85, 1, NULL, a))
        d->polling = a[0] == 0x01 ? 1000 : a[0] == 0x02 ? 500
                     : a[0] == 0x08 ? 125 : 0;
    if (razerCmd(c.h, c.setF, c.getF, 0x07, 0x83, 2, NULL, a))
        d->idleSec = (a[0] << 8) | a[1];
    if (razerCmd(c.h, c.setF, c.getF, 0x07, 0x81, 1, NULL, a))
        d->lowThr = (a[0] * 100 + 127) / 255;
    // DPI stages onboard (0x04/0x86): [varstore, active, then per stage
    // id + x + y in 7-byte slots]. Only trust a plausible parse.
    if (razerCmd(c.h, c.setF, c.getF, 0x04, 0x86, 0x50, NULL, a)) {
        int active = a[1], vals[5] = {0}, cnt = 0, plausible = 1;
        for (int i = 0; i < 5; i++) {
            const BYTE *st = a + 2 + i * 7;
            int x = (st[1] << 8) | st[2], y = (st[3] << 8) | st[4];
            if (st[0] != i + 1 || x < 100 || x > 35000 || y < 100 ||
                y > 35000) { plausible = 0; break; }
            vals[i] = x; cnt++;
        }
        if (plausible && cnt == 5 && active >= 1 && active <= 5) {
            for (int i = 0; i < 5; i++) d->stages[i] = vals[i];
            d->stageCount = cnt;
            d->activeStage = active - 1;
            d->stagesFromMouse = 1;
        }
    }
    razerClose(&c);
    if (d->dpi > 0 && d->controlState < 2) {
        d->controlState = 2;
        saveDeviceSettings(d);
    }
    copyW(g_mouseStatus, 160,
          tr(L"انقرأت القيم من الماوس نفسه",
             L"Values read from the mouse itself"));
}
static void saveBackup(Device *d); // defined with settings below
static void captureBackup(Device *d) {
    if (d->dpi <= 0) return;
    d->bakDpi = d->dpi; d->bakPolling = d->polling;
    d->bakIdle = d->idleSec; d->bakLowThr = d->lowThr;
    d->bakActive = d->activeStage;
    for (int i = 0; i < 5; i++) d->bakStages[i] = d->stages[i];
    d->hasBackup = 1;
    saveBackup(d);
}
static int razerWriteStages(Device *d, RazerConn *c) {
    BYTE args[37]; memset(args, 0, sizeof(args));
    args[0] = 1; // varstore: saved on the mouse
    args[1] = (BYTE)(d->activeStage + 1);
    for (int i = 0; i < 5; i++) {
        BYTE *st = args + 2 + i * 7;
        st[0] = (BYTE)(i + 1);
        st[1] = (BYTE)(d->stages[i] >> 8); st[2] = (BYTE)d->stages[i];
        st[3] = (BYTE)(d->stages[i] >> 8); st[4] = (BYTE)d->stages[i];
    }
    BYTE a[80];
    return razerCmd(c->h, c->setF, c->getF, 0x04, 0x06, 37, args, a);
}
static void mouseWrite(Device *d, BYTE cls, BYTE id, BYTE dataSize,
                       const BYTE *args, const WCHAR *what,
                       int verifyKind, int verifyValue) {
    if (d->protocol == 2) {
        if (verifyKind == 0) logiMouseWriteDpi(d, verifyValue);
        else copyW(g_mouseStatus, 160,
              tr(L"Logitech: التحكم الحالي DPI فقط، الباقي يحتاج اختبار",
                 L"Logitech: DPI control only for now"));
        return;
    }
    if (!d->hasBackup) { mouseReadAll(d); captureBackup(d); }
    if (verifyKind == 6) { // manual backup of current mouse values
        mouseReadAll(d); captureBackup(d);
        copyW(g_mouseStatus, 160,
              tr(L"انحفظت نسخة احتياطية من إعدادات ماوسك",
                 L"Backup of your mouse settings saved"));
        return;
    }
    RazerConn c;
    if (!razerOpenPid(d->pid, &c)) {
        copyW(g_mouseStatus, 160,
              tr(L"ما رد الماوس، حرّكه وأغلق Synapse ثم جرّب",
                 L"Mouse did not answer; move it, close Synapse, retry"));
        return;
    }
    BYTE a[80];
    int ok;
    if (verifyKind == 4) { // DPI stages onboard
        ok = razerWriteStages(d, &c);
    } else if (verifyKind == 5) { // restore backup
        if (!d->hasBackup) ok = 0;
        else {
            BYTE da[7] = {0, (BYTE)(d->bakDpi >> 8), (BYTE)d->bakDpi,
                          (BYTE)(d->bakDpi >> 8), (BYTE)d->bakDpi, 0, 0};
            ok = razerCmd(c.h, c.setF, c.getF, 0x04, 0x05, 7, da, a);
            if (d->bakPolling > 0) {
                BYTE pc = d->bakPolling == 1000 ? 0x01
                          : d->bakPolling == 500 ? 0x02 : 0x08;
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
    } else {
        ok = razerCmd(c.h, c.setF, c.getF, cls, id, dataSize, args, a);
    }
    razerClose(&c);
    if (ok) {
        mouseReadAll(d); // verify by reading back, send success is not proof
        int actual = verifyKind == 0 ? d->dpi : verifyKind == 1 ? d->polling
                     : verifyKind == 2 ? d->idleSec
                     : verifyKind == 4 ? d->stages[d->activeStage]
                     : verifyKind == 5 ? d->dpi : d->lowThr;
        if (actual == verifyValue) {
            if (d->controlState < 3) {
                d->controlState = 3;
                saveDeviceSettings(d);
            }
            _snwprintf(g_mouseStatus, 160,
                       tr(L"تأكد %s بإعادة القراءة من الماوس",
                          L"%s verified by reading back"),
                       what);
        } else {
            _snwprintf(g_mouseStatus, 160,
                       tr(L"أُرسل %s لكن إعادة القراءة أعطت %d، غير مؤكد",
                          L"%s sent but read-back gave %d, unverified"),
                       what, actual);
        }
        logEvent(g_mouseStatus);
    } else {
        _snwprintf(g_mouseStatus, 160, tr(L"رفض الماوس كتابة %s",
                                          L"Mouse rejected %s"), what);
    }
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
        else
            mouseReadAll(d);
    }
    free(op);
    InterlockedExchange(&g_mouseBusy, 0);
    if (g_hwnd) PostMessageW(g_hwnd, WM_MOUSE_DONE, 0, 0);
    return 0;
}
static void mouseAsync(int idx, int isWrite, BYTE cls, BYTE id,
                       BYTE dataSize, const BYTE *args, const WCHAR *what,
                       int verifyKind, int verifyValue) {
    if (InterlockedCompareExchange(&g_mouseBusy, 1, 0) != 0) return;
    MouseOp *op = (MouseOp *)calloc(1, sizeof(MouseOp));
    if (!op) { InterlockedExchange(&g_mouseBusy, 0); return; }
    op->idx = idx; op->isWrite = isWrite;
    op->cls = cls; op->id = id; op->dataSize = dataSize;
    if (args && dataSize) memcpy(op->args, args, dataSize);
    copyW(op->what, 64, what ? what : L"");
    op->verifyKind = verifyKind; op->verifyValue = verifyValue;
    copyW(g_mouseStatus, 160,
          tr(L"جارٍ التواصل مع الماوس...", L"Talking to the mouse..."));
    HANDLE t = CreateThread(NULL, 0, mouseThread, op, 0, NULL);
    if (t) CloseHandle(t);
    else { free(op); InterlockedExchange(&g_mouseBusy, 0); }
    if (g_hwnd) InvalidateRect(g_hwnd, NULL, FALSE);
}

// ---------- per-device settings (registry) ----------
static void deviceKey(const WCHAR *name, WCHAR *out, size_t cap) {
    _snwprintf(out, cap, L"Software\\WirelessBatteryMonitor\\Devices\\");
    size_t used = wcslen(out);
    for (size_t i = 0; name[i] && used + 1 < cap; i++) {
        WCHAR c = name[i];
        if (!((c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z') ||
              (c >= L'0' && c <= L'9') || c == L' ' || c == L'-' || c == L'_'))
            c = L'_';
        out[used++] = c;
    }
    out[used] = 0;
}
static DWORD regDword(HKEY k, const WCHAR *name, DWORD def) {
    DWORD v = def, sz = sizeof(v);
    if (RegQueryValueExW(k, name, NULL, NULL, (BYTE *)&v, &sz) != ERROR_SUCCESS)
        return def;
    return v;
}
static void loadDeviceSettings(Device *d) {
    WCHAR key[256]; deviceKey(d->name, key, 256);
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, key, 0, KEY_READ, &k) != ERROR_SUCCESS)
        return;
    WCHAR dn[128]; DWORD sz = sizeof(dn);
    if (RegQueryValueExW(k, L"DisplayName", NULL, NULL, (BYTE *)dn, &sz) ==
            ERROR_SUCCESS && dn[0])
        copyW(d->displayName, 128, dn);
    d->colorIdx = (int)regDword(k, L"Color", 0) % 6;
    d->shapeOverride = (int)regDword(k, L"Shape", (DWORD)-1);
    d->threshold = (int)regDword(k, L"Threshold", (DWORD)-1);
    d->alertOff = regDword(k, L"AlertOff", 0) ? 1 : 0;
    d->pinned = regDword(k, L"Pinned", 0) ? 1 : 0;
    d->hidden = regDword(k, L"Hidden", 0) ? 1 : 0;
    {
        int saved = (int)regDword(k, L"ControlState", 0);
        if (saved > d->controlState) d->controlState = saved;
    }
    for (int i = 0; i < 5; i++) {
        WCHAR kn[16]; _snwprintf(kn, 16, L"Stage%d", i);
        int v = (int)regDword(k, kn, (DWORD)d->stages[i]);
        if (v >= 100 && v <= 35000) d->stages[i] = v;
        _snwprintf(kn, 16, L"BakStage%d", i);
        d->bakStages[i] = (int)regDword(k, kn, 0);
    }
    d->hasBackup = regDword(k, L"HasBackup", 0) ? 1 : 0;
    d->bakDpi = (int)regDword(k, L"BakDpi", 0);
    d->bakPolling = (int)regDword(k, L"BakPolling", 0);
    d->bakIdle = (int)regDword(k, L"BakIdle", 0);
    d->bakLowThr = (int)regDword(k, L"BakLowThr", (DWORD)-1);
    d->bakActive = (int)regDword(k, L"BakActive", 0);
    RegCloseKey(k);
}
static void saveDeviceSettings(Device *d) {
    WCHAR key[256]; deviceKey(d->name, key, 256);
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, key, 0, NULL, 0, KEY_WRITE, NULL,
                        &k, NULL) != ERROR_SUCCESS)
        return;
    RegSetValueExW(k, L"DisplayName", 0, REG_SZ, (BYTE *)d->displayName,
                   (DWORD)((wcslen(d->displayName) + 1) * sizeof(WCHAR)));
    struct { const WCHAR *n; DWORD v; } vals[] = {
        {L"Color", (DWORD)d->colorIdx}, {L"Shape", (DWORD)d->shapeOverride},
        {L"Threshold", (DWORD)d->threshold},
        {L"AlertOff", (DWORD)d->alertOff}, {L"Pinned", (DWORD)d->pinned},
        {L"Hidden", (DWORD)d->hidden},
        {L"ControlState", (DWORD)d->controlState},
        {L"Stage0", (DWORD)d->stages[0]}, {L"Stage1", (DWORD)d->stages[1]},
        {L"Stage2", (DWORD)d->stages[2]}, {L"Stage3", (DWORD)d->stages[3]},
        {L"Stage4", (DWORD)d->stages[4]}};
    for (int i = 0; i < 12; i++)
        RegSetValueExW(k, vals[i].n, 0, REG_DWORD, (BYTE *)&vals[i].v,
                       sizeof(DWORD));
    RegCloseKey(k);
}

static void saveBackup(Device *d) {
    WCHAR key[256]; deviceKey(d->name, key, 256);
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, key, 0, NULL, 0, KEY_WRITE, NULL,
                        &k, NULL) != ERROR_SUCCESS)
        return;
    struct { const WCHAR *n; DWORD v; } vals[] = {
        {L"HasBackup", (DWORD)d->hasBackup}, {L"BakDpi", (DWORD)d->bakDpi},
        {L"BakPolling", (DWORD)d->bakPolling}, {L"BakIdle", (DWORD)d->bakIdle},
        {L"BakLowThr", (DWORD)d->bakLowThr}, {L"BakActive", (DWORD)d->bakActive},
        {L"BakStage0", (DWORD)d->bakStages[0]}, {L"BakStage1", (DWORD)d->bakStages[1]},
        {L"BakStage2", (DWORD)d->bakStages[2]}, {L"BakStage3", (DWORD)d->bakStages[3]},
        {L"BakStage4", (DWORD)d->bakStages[4]}};
    for (int i = 0; i < 11; i++)
        RegSetValueExW(k, vals[i].n, 0, REG_DWORD, (BYTE *)&vals[i].v,
                       sizeof(DWORD));
    RegCloseKey(k);
}
static int effType(Device *d) {
    return d->shapeOverride >= 0 ? d->shapeOverride : d->type;
}
static int effThreshold(Device *d) {
    return d->threshold >= 0 ? d->threshold : g_threshold;
}

// ---------- history, logs, export ----------
static WCHAR g_log[40][160];
static int g_logCount = 0;
static void logEvent(const WCHAR *text) {
    SYSTEMTIME st; GetLocalTime(&st);
    if (g_logCount == 40) {
        memmove(g_log, g_log[1], sizeof(g_log[0]) * 39);
        g_logCount = 39;
    }
    _snwprintf(g_log[g_logCount], 160, L"%02d:%02d  %s",
               st.wHour, st.wMinute, text);
    g_logCount++;
}
static void appDataDir(WCHAR *out, size_t cap) {
    DWORD n = GetEnvironmentVariableW(L"APPDATA", out, (DWORD)cap);
    if (n == 0 || n >= cap) copyW(out, cap, L".");
    wcsncat(out, L"\\WATTLY", cap - wcslen(out) - 1);
    CreateDirectoryW(out, NULL);
}
static void historyPath(WCHAR *out, size_t cap) {
    appDataDir(out, cap);
    wcsncat(out, L"\\history.csv", cap - wcslen(out) - 1);
}
static void recordHistory(void) {
    static WCHAR lastName[MAX_DEVICES][128];
    static int lastPct[MAX_DEVICES], lastCount = 0;
    static long long lastTime = 0;
    long long now = (long long)time(NULL);
    int changed = (now - lastTime > 600);
    for (int i = 0; i < g_count && !changed; i++) {
        int found = 0;
        for (int j = 0; j < lastCount; j++)
            if (_wcsicmp(lastName[j], g_dev[i].name) == 0) {
                found = 1;
                if (lastPct[j] != g_dev[i].percent) changed = 1;
            }
        if (!found) changed = 1;
    }
    if (!changed) return;
    lastTime = now;
    lastCount = g_count;
    for (int i = 0; i < g_count; i++) {
        copyW(lastName[i], 128, g_dev[i].name);
        lastPct[i] = g_dev[i].percent;
    }
    WCHAR path[MAX_PATH]; historyPath(path, MAX_PATH);
    HANDLE f = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ, NULL,
                           OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    DWORD wr;
    if (GetFileSize(f, NULL) == 0) {
        const char *hdr = "timestamp,device,percent,charging,connected\n";
        WriteFile(f, hdr, (DWORD)strlen(hdr), &wr, NULL);
    }
    for (int i = 0; i < g_count; i++) {
        if (g_dev[i].percent < 0) continue;
        char name[256] = "";
        WideCharToMultiByte(CP_UTF8, 0, g_dev[i].name, -1, name,
                            sizeof(name), NULL, NULL);
        for (char *c = name; *c; c++) if (*c == ',') *c = ' ';
        char line[400];
        _snprintf(line, sizeof(line), "%lld,%s,%d,%d,%d\n", now, name,
                  g_dev[i].percent, g_dev[i].charging == 1 ? 1 : 0,
                  g_dev[i].connected == 1 ? 1 : 0);
        WriteFile(f, line, (DWORD)strlen(line), &wr, NULL);
    }
    CloseHandle(f);
}
static void exportHistory(int asJson) {
    WCHAR src[MAX_PATH]; historyPath(src, MAX_PATH);
    WCHAR dst[MAX_PATH];
    GetModuleFileNameW(NULL, dst, MAX_PATH);
    WCHAR *slash = wcsrchr(dst, L'\\');
    if (slash)
        copyW(slash + 1, MAX_PATH - (slash + 1 - dst),
              asJson ? L"wattly-history.json" : L"wattly-history.csv");
    if (!asJson) {
        if (CopyFileW(src, dst, FALSE))
            logEvent(tr(L"تم تصدير السجل CSV", L"History exported as CSV"));
        return;
    }
    HANDLE in = CreateFileW(src, GENERIC_READ, FILE_SHARE_READ, NULL,
                            OPEN_EXISTING, 0, NULL);
    if (in == INVALID_HANDLE_VALUE) return;
    DWORD size = GetFileSize(in, NULL);
    if (size > 16 * 1024 * 1024) { CloseHandle(in); return; }
    char *buf = (char *)malloc(size + 1);
    DWORD rd = 0;
    ReadFile(in, buf, size, &rd, NULL);
    CloseHandle(in);
    buf[rd] = 0;
    HANDLE out = CreateFileW(dst, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                             FILE_ATTRIBUTE_NORMAL, NULL);
    if (out == INVALID_HANDLE_VALUE) { free(buf); return; }
    DWORD wr;
    WriteFile(out, "[\n", 2, &wr, NULL);
    int first = 1;
    char *save = NULL;
    for (char *line = strtok_s(buf, "\r\n", &save); line;
         line = strtok_s(NULL, "\r\n", &save)) {
        long long ts; char name[256]; int pct, chg, conn;
        if (sscanf(line, "%lld,%255[^,],%d,%d,%d", &ts, name, &pct, &chg,
                   &conn) != 5)
            continue;
        char json[512];
        _snprintf(json, sizeof(json),
                  "%s{\"timestamp\":%lld,\"device\":\"%s\",\"percent\":%d,"
                  "\"charging\":%s,\"connected\":%s}",
                  first ? "" : ",\n", ts, name, pct,
                  chg ? "true" : "false", conn ? "true" : "false");
        WriteFile(out, json, (DWORD)strlen(json), &wr, NULL);
        first = 0;
    }
    WriteFile(out, "\n]\n", 3, &wr, NULL);
    CloseHandle(out);
    free(buf);
    logEvent(tr(L"تم تصدير السجل JSON", L"History exported as JSON"));
}

// ---------- Source 5: HID brand recognition (all brands) ----------
// Enumerates HID interfaces, parses VID/PID, matches the brand database
// (VID or friendly-name keywords). Recognition only: percent stays -1
// unless a battery source above already read it. No vendor protocol is
// spoken here, so nothing can be written to a device by this scan.
static int parseVidPid(const WCHAR *path, int *vid, int *pid) {
    const WCHAR *v = NULL, *q = NULL;
    for (const WCHAR *t = path; *t; t++) {
        if ((t[0] == L'v' || t[0] == L'V') && _wcsnicmp(t, L"vid_", 4) == 0) v = t + 4;
        if ((t[0] == L'p' || t[0] == L'P') && _wcsnicmp(t, L"pid_", 4) == 0) q = t + 4;
    }
    if (!v || !q) return 0;
    *vid = (int)wcstoul(v, NULL, 16);
    *pid = (int)wcstoul(q, NULL, 16);
    return *vid != 0;
}
// ---------- Source 5: every connected HID device ----------
// Mice/keyboards/headsets/controllers are listed as connected even when
// they expose no battery. Classification uses the HID usage page/usage,
// the product string, then brand/name hints. Multiple interfaces of one
// physical device collapse via a normalized instance path.
typedef BOOLEAN (WINAPI *PFN_HidStr)(HANDLE, PVOID, ULONG);
typedef BOOLEAN (WINAPI *PFN_HidPreparsed)(HANDLE, void **);
typedef BOOLEAN (WINAPI *PFN_HidFreePreparsed)(void *);
typedef LONG (WINAPI *PFN_HidCaps)(void *, void *);
static int hidUsageType(HMODULE hid, HANDLE h) {
    PFN_HidPreparsed getP = (PFN_HidPreparsed)GetProcAddress(hid, "HidD_GetPreparsedData");
    PFN_HidFreePreparsed freeP = (PFN_HidFreePreparsed)GetProcAddress(hid, "HidD_FreePreparsedData");
    PFN_HidCaps getCaps = (PFN_HidCaps)GetProcAddress(hid, "HidP_GetCaps");
    if (!getP || !freeP || !getCaps) return 0;
    void *pre = NULL;
    if (!getP(h, &pre) || !pre) return 0;
    struct { USHORT usage, usagePage; BYTE rest[62]; } caps;
    memset(&caps, 0, sizeof(caps));
    LONG st = getCaps(pre, &caps);
    freeP(pre);
    if (st != 0x110000) return 0; // HIDP_STATUS_SUCCESS
    if (caps.usagePage == 0x01) {
        if (caps.usage == 0x02) return 1; // mouse
        if (caps.usage == 0x06) return 2; // keyboard
        if (caps.usage == 0x04 || caps.usage == 0x05) return 4; // joystick/gamepad
        if (caps.usage == 0x07) return 2; // keypad
    }
    if (caps.usagePage == 0x0B) return 3; // telephony: headset
    return 0;
}
static void normalizeHidPath(const WCHAR *path, WCHAR *out, int cap) {
    int o = 0;
    for (int i = 0; path[i] && o < cap - 1; i++) {
        if ((path[i] == L'&' || path[i] == L'#') &&
            (path[i+1] == L'm' || path[i+1] == L'M') &&
            (path[i+2] == L'i' || path[i+2] == L'I') && path[i+3] == L'_') {
            i += 5; continue; // skip &mi_XX interface marker
        }
        WCHAR c = path[i];
        if (c >= L'A' && c <= L'Z') c += 32;
        out[o++] = c;
    }
    out[o] = 0;
    // strip trailing &000n interface index before #{guid}
    WCHAR *brace = wcsstr(out, L"#{");
    if (brace && brace > out + 5 && brace[-5] == L'&') {
        memmove(brace - 5, brace, (wcslen(brace) + 1) * sizeof(WCHAR));
    }
}
static int meaningfulName(const WCHAR *n) {
    if (!n[0] || wcslen(n) < 3) return 0;
    static const WCHAR *const bad[] = {
        L"HID-compliant", L"USB Input Device", L"HID Keyboard Device",
        L"HID-compliant mouse", L"HID-compliant consumer",
        L"HID-compliant system", L"HID-compliant vendor",
        L"Bluetooth HID", L"Generic", NULL};
    for (int i = 0; bad[i]; i++) if (containsI(n, bad[i])) return 0;
    return 1;
}
// ---------- Source 6: vendor mouse protocols (battery first) ----------
// Protocol facts from public documentation only (no GPL code copied):
//  Logitech HID++ 2.0: vendor usage page 0xFF00/0xFF43, short report
//    0x10 / long 0x11, root feature lookup, battery 0x1004/0x1000/0x1001,
//    adjustable DPI 0x2201 (Solaar / Logitech cpg-docs feature lists).
//  SteelSeries Aerox/Prime: 64-byte vendor report, battery query 0xD2
//    (wireless) / 0x92, reply byte1 = charging bit + level in 5% steps
//    (rivalcfg documentation).
//  Compx receiver family (Pulsar/VXE/ATK/LAMZU/VGN/Redragon/Corsair
//    Sabre and other 3554/373B/3710/391D/379A mice): 17-byte report
//    id 0x08, command 0x03 online, 0x04 battery, checksum makes the
//    17 bytes sum to 0x55 (Linux hid-pulsar / corsair-sabre notes).
// Battery is read-only. The only write is Logitech DPI through the
// documented 0x2201 feature, always verified by reading back, and only
// on a device that itself reported that feature. Nothing is written
// to an unknown device. Support state stays "needs hardware test"
// until a real device answers and a write is read back equal.
static int g_diagVendor = 0;

// pure decoders (unit-tested in tests/test_protocols.c via copies)
static int decodeSteelBattery(const BYTE *r, int n, int *charging) {
    if (n < 2) return -1;
    int v = r[1] & 0x7F;
    if (charging) *charging = (r[1] & 0x80) ? 1 : 0;
    if (v == 0) return -1;
    int pct = (v - 1) * 5;
    return pct > 100 ? 100 : pct;
}
static BYTE compxChecksum(const BYTE *buf, int n) {
    int sum = 0;
    for (int i = 0; i < n - 1; i++) sum += buf[i];
    return (BYTE)((0x55 - (sum & 0xFF)) & 0xFF);
}
static int decodeCompxBattery(const BYTE *r, int n, int *charging) {
    if (n < 5 || r[0] != 0x08 || r[1] != 0x04) return -1;
    if (r[2] > 100) return -1;
    if (charging) *charging = r[3] ? 1 : 0;
    return r[2];
}
// Endgame Gear XM2w 4K: 64-byte feature report A1 B4 on usage FF01:02,
// reply status byte1 (01 ok, 03 busy), percent at byte16 (documented by
// the MIT XM2w companion project; facts only, own implementation).
static int decodeEndgameBattery(const BYTE *r, int n) {
    if (n < 17 || r[0] != 0xA1 || r[1] != 0x01) return -1;
    if (r[16] > 100) return -1;
    return r[16];
}
static int decodeLogiBattery(int feature, const BYTE *p, int *charging) {
    // p = reply parameters after report id/index/feature/function
    if (feature == 0x1004) { // unified: level, next, status
        if (p[0] > 100) return -1;
        if (charging) *charging = (p[2] == 1 || p[2] == 2) ? 1 : 0;
        return p[0];
    }
    if (feature == 0x1000) { // status: level, next, status
        if (p[0] > 100) return -1;
        if (charging) *charging = (p[2] >= 1 && p[2] <= 4) ? 1 : 0;
        return p[0];
    }
    if (feature == 0x1001) { // voltage mV big-endian -> rough percent
        int mv = (p[0] << 8) | p[1];
        if (mv < 3000 || mv > 4500) return -1;
        if (charging) *charging = p[2] ? 1 : 0;
        int pct = (mv - 3400) * 100 / 800;
        return pct < 0 ? 0 : pct > 100 ? 100 : pct;
    }
    return -1;
}

// known models: name/brand/protocol facts from public compatibility
// tables (Cheddar MIT table, rivalcfg, HaloBattery listings)
typedef struct { int vid, pid; const WCHAR *name; const WCHAR *brand;
                 int protocol; } ModelInfo;
enum { PROTO_NONE = 0, PROTO_RAZER = 1, PROTO_LOGITECH = 2,
       PROTO_STEELSERIES = 3, PROTO_COMPX = 4, PROTO_ENDGAME = 5 };
static const ModelInfo MODELS[] = {
    // SteelSeries Aerox / Prime / Rival wireless (battery query)
    {0x1038,0x1838,L"SteelSeries Aerox 3 Wireless",L"SteelSeries",3},
    {0x1038,0x183A,L"SteelSeries Aerox 3 Wireless",L"SteelSeries",3},
    {0x1038,0x1852,L"SteelSeries Aerox 5 Wireless",L"SteelSeries",3},
    {0x1038,0x1854,L"SteelSeries Aerox 5 Wireless",L"SteelSeries",3},
    {0x1038,0x1858,L"SteelSeries Aerox 9 Wireless",L"SteelSeries",3},
    {0x1038,0x185A,L"SteelSeries Aerox 9 Wireless",L"SteelSeries",3},
    {0x1038,0x185C,L"SteelSeries Aerox 5 Wireless",L"SteelSeries",3},
    {0x1038,0x185E,L"SteelSeries Aerox 5 Wireless",L"SteelSeries",3},
    {0x1038,0x1860,L"SteelSeries Prime Wireless",L"SteelSeries",3},
    {0x1038,0x1862,L"SteelSeries Prime Wireless",L"SteelSeries",3},
    {0x1038,0x1878,L"SteelSeries Aerox 3 Wireless",L"SteelSeries",3},
    {0x1038,0x187A,L"SteelSeries Aerox 3 Wireless",L"SteelSeries",3},
    {0x1038,0x1874,L"SteelSeries Prime Mini Wireless",L"SteelSeries",3},
    {0x1038,0x1876,L"SteelSeries Prime Mini Wireless",L"SteelSeries",3},
    {0x1038,0x1840,L"SteelSeries Aerox 3 Wireless",L"SteelSeries",3},
    {0x1038,0x1842,L"SteelSeries Aerox 3 Wireless",L"SteelSeries",3},
    {0x1038,0x1848,L"SteelSeries Aerox 3 Wireless",L"SteelSeries",3},
    {0x1038,0x184A,L"SteelSeries Aerox 3 Wireless",L"SteelSeries",3},
    {0x1038,0x1830,L"SteelSeries Rival 3 Wireless",L"SteelSeries",0},
    {0x1038,0x1872,L"SteelSeries Rival 3 Wireless",L"SteelSeries",0},
    // Corsair Sabre v2 Pro (Compx)
    {0x1B1C,0x2B2A,L"Corsair Sabre v2 Pro Ultralight",L"Corsair",4},
    {0x1B1C,0x2B34,L"Corsair Sabre v2 Pro MG",L"Corsair",4},
    {0x1B1C,0x1B7F,L"Corsair Dark Core RGB Pro SE",L"Corsair",0},
    {0x1B1C,0x1BA6,L"Corsair M65 RGB Ultra Wireless",L"Corsair",0},
    {0x1B1C,0x1BB5,L"Corsair M75 Wireless",L"Corsair",0},
    // HyperX Pulsefire (name; battery via PnP/BLE when exposed)
    {0x03F0,0x028E,L"HyperX Pulsefire Haste Wireless",L"HyperX",0},
    {0x03F0,0x048E,L"HyperX Pulsefire Haste Wireless",L"HyperX",0},
    {0x03F0,0x0D97,L"HyperX Pulsefire Haste 2 Wireless",L"HyperX",0},
    {0x03F0,0x0F98,L"HyperX Pulsefire Haste 2 Mini",L"HyperX",0},
    {0x03F0,0x0DA0,L"HyperX Pulsefire Haste 2 Core",L"HyperX",0},
    {0x03F0,0x0AB5,L"HyperX Pulsefire Saga Pro",L"HyperX",0},
    {0x0951,0x16E1,L"HyperX Pulsefire Dart",L"HyperX",0},
    // Glorious (name)
    {0x258A,0x2022,L"Glorious Model O Wireless",L"Glorious",0},
    {0x258A,0x2024,L"Glorious Model O- Wireless",L"Glorious",0},
    {0x258A,0x2023,L"Glorious Model D Wireless",L"Glorious",0},
    {0x258A,0x2025,L"Glorious Model D- Wireless",L"Glorious",0},
    {0x258A,0x2033,L"Glorious Model O 2 Wireless",L"Glorious",0},
    {0x258A,0x2027,L"Glorious Model O PRO Wireless",L"Glorious",0},
    {0x258A,0x2034,L"Glorious Model D 2 PRO",L"Glorious",0},
    // Compx family: Pulsar / VXE / ATK / LAMZU / VGN / Redragon / Zaopin
    {0x3554,0xF507,L"Pulsar X2 V2",L"Pulsar",4},
    {0x3554,0xF508,L"Pulsar X2H",L"Pulsar",4},
    {0x3554,0xF509,L"Pulsar Xlite V3",L"Pulsar",4},
    {0x3554,0xF58A,L"VXE Dragonfly R1 Pro",L"VXE",4},
    {0x3554,0xF58C,L"VXE Dragonfly R1 Pro",L"VXE",4},
    {0x3554,0xF58E,L"VXE R1 Pro Max",L"VXE",4},
    {0x3554,0xF58F,L"VXE R1 SE+",L"VXE",4},
    {0x373B,0x1085,L"VXE R1 SE+",L"VXE",4},
    {0x373B,0x104D,L"VXE MAD R",L"VXE",4},
    {0x373B,0x1040,L"VXE MAD R",L"VXE",4},
    {0x373B,0x103F,L"VXE MAD R",L"VXE",4},
    {0x373B,0x1272,L"ATK X1 Pro",L"ATK",4},
    {0x373B,0x1273,L"ATK X1 Ultimate",L"ATK",4},
    {0x373B,0x101A,L"ATK Fire X 8K",L"ATK",4},
    {0x3554,0xF50D,L"LAMZU Atlantis V2",L"LAMZU",4},
    {0x3554,0xF50F,L"LAMZU Atlantis / Thorn",L"LAMZU",4},
    {0x3554,0xF510,L"LAMZU Atlantis / Thorn 4K",L"LAMZU",4},
    {0x3554,0xF505,L"VGN Dragonfly 4K",L"VGN",4},
    {0x3554,0xF506,L"VGN Dragonfly 4K",L"VGN",4},
    {0x3554,0xF503,L"VGN Dragonfly F1",L"VGN",4},
    {0x3554,0xF5D5,L"Redragon M991 / K1NG Max",L"Redragon",4},
    {0x3554,0xF55D,L"Redragon M916 Pro",L"Redragon",4},
    {0x3554,0xF55E,L"Redragon M913",L"Redragon",4},
    {0x3554,0xF527,L"Zaopin Z2 4K",L"Zaopin",4},
    {0x3554,0xF526,L"Zaopin Z2",L"Zaopin",4},
    {0x3554,0xF567,L"AJAZZ AJ199 4K",L"Ajazz",4},
    {0x3554,0xF514,L"AJAZZ AJ179 V2",L"Ajazz",4},
    {0x3554,0xFB44,L"Attack Shark R11 Ultra",L"Attack Shark",4},
    {0x3554,0xFB43,L"Attack Shark R11 Ultra",L"Attack Shark",4},
    {0x260D,0x1074,L"DAREU A950",L"Dareu",4},
    {0x260D,0x1084,L"DAREU A950",L"Dareu",4},
    // Chinese name recognition (battery via PnP/BLE when exposed)
    {0x1D57,0xFA60,L"Attack Shark X11 / X3 / X6",L"Attack Shark",0},
    {0x1D57,0xFA62,L"Attack Shark X8",L"Attack Shark",0},
    {0x1D57,0xFA65,L"Attack Shark X8",L"Attack Shark",0},
    {0x1D57,0xFA55,L"Attack Shark X11",L"Attack Shark",0},
    {0x3151,0x402D,L"AJAZZ AJ159 Pro / AJ179 Pro",L"Ajazz",0},
    {0x3151,0x5007,L"AJAZZ AJ159 APEX",L"Ajazz",0},
    {0x248A,0x5B2F,L"AJAZZ AJ159",L"Ajazz",0},
    {0x249A,0x5C2F,L"AJAZZ AJ159P / AJ179 V2 MAX",L"Ajazz",0},
    {0xA8A5,0x2255,L"AJAZZ AJ139 V2 MC",L"Ajazz",0},
    {0x1915,0x0723,L"Darmoshark N5 / M3 PRO",L"Darmoshark",0},
    {0x1915,0x0725,L"Darmoshark N5 / M3 PRO",L"Darmoshark",0},
    {0x1915,0x0734,L"Darmoshark N5 / M3 PRO",L"Darmoshark",0},
    {0x093A,0xEB02,L"Ninjutso Sora V3",L"Ninjutso",0},
    {0x1915,0xAE1C,L"Ninjutso Sora V2",L"Ninjutso",0},
    {0x36A7,0xA887,L"WLmouse Beast X",L"WLmouse",0},
    {0x3367,0x1961,L"Endgame Gear XM2we",L"Endgame Gear",0},
    {0x3367,0x1970,L"Endgame Gear XM2w 4K",L"Endgame Gear",5},
    {0x3367,0x1982,L"Endgame Gear XM2w 4K",L"Endgame Gear",5},
    {0x3151,0x5030,L"MonsGeek M1 V5 HE",L"MonsGeek",0},
    {0x3151,0x503A,L"MonsGeek M1 V5 HE",L"MonsGeek",0},
    {0x3151,0x5038,L"MonsGeek / Akko Keyboard",L"MonsGeek",0},
    {0x361D,0x0100,L"Finalmouse UltralightX",L"Finalmouse",0},
    {0x3434,0xD048,L"Keychron M5",L"Keychron",0},
    {0x2516,0x01B7,L"Cooler Master MM712",L"Cooler Master",0},
    {0x2516,0x0169,L"Cooler Master MM731",L"Cooler Master",0},
    {0x0B05,0x1A72,L"ASUS ROG Gladius III Wireless",L"ASUS ROG",0},
    {0x0B05,0x197F,L"ASUS ROG Chakram X",L"ASUS ROG",0},
    {0x0B05,0x1A94,L"ASUS ROG Harpe Ace Aim Lab",L"ASUS ROG",0},
    {0x0416,0x7372,L"Ajazz Gaming Keyboard",L"Ajazz",0},
    {0x04D9,0xA09F,L"E-Signal LUOM G10 Mouse",L"E-Signal",0},
    {0x2972,0x0077,L"FiiO K11",L"FiiO",0},
    {0,0,NULL,NULL,0}
};
static const ModelInfo *modelInfo(int vid, int pid) {
    for (int i = 0; MODELS[i].name; i++)
        if (MODELS[i].vid == vid && MODELS[i].pid == pid) return &MODELS[i];
    return NULL;
}

typedef struct { USHORT usage, usagePage; USHORT inLen, outLen, featLen;
                 BYTE rest[56]; } HidCaps2;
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
// overlapped write+read exchange; returns bytes read or 0
static int hidExchange(HANDLE h, const BYTE *out, int outLen,
                       BYTE *in, int inCap, int timeoutMs,
                       BYTE want0, int want1) {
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
            DWORD wait = deadline - GetTickCount();
            if (WaitForSingleObject(ov.hEvent, wait) != WAIT_OBJECT_0) {
                CancelIo(h); break;
            }
            ok = GetOverlappedResult(h, &ov, &read, FALSE);
        }
        if (!ok || read == 0) break;
        if (in[0] == want0 && (want1 < 0 || (read > 1 && in[1] == (BYTE)want1))) {
            got = (int)read; break;
        }
        // unrelated input report (mouse movement etc.): keep waiting
    }
    CloseHandle(ov.hEvent);
    return got;
}

// ---- Logitech HID++ 2.0 ----
static int logiRequest(HANDLE h, BYTE devIdx, BYTE featIdx, BYTE func,
                       const BYTE *params, int nParams, BYTE *reply,
                       int replyCap) {
    BYTE out[20]; memset(out, 0, sizeof(out));
    out[0] = 0x11; out[1] = devIdx; out[2] = featIdx;
    out[3] = (BYTE)((func << 4) | 0x0A); // software id 0xA
    if (params && nParams) memcpy(out + 4, params, nParams > 16 ? 16 : nParams);
    BYTE in[20];
    // reply echoes report/index/feature/function; error reply uses 0xFF
    int n = hidExchange(h, out, 20, in, sizeof(in), 600, 0x11, devIdx);
    if (n < 4) return 0;
    if (in[2] == 0xFF) return 0; // HID++ error
    if (in[2] != featIdx || (in[3] & 0xF0) != (BYTE)(func << 4)) return 0;
    int copy = n - 4; if (copy > replyCap) copy = replyCap;
    if (reply && copy > 0) memcpy(reply, in + 4, copy);
    return 1;
}
static int logiFeatureIndex(HANDLE h, BYTE devIdx, int feature) {
    BYTE params[2] = {(BYTE)(feature >> 8), (BYTE)feature};
    BYTE reply[16] = {0};
    if (!logiRequest(h, devIdx, 0x00, 0, params, 2, reply, 16)) return -1;
    return reply[0]; // 0 = feature not present
}
static int logiBattery(HANDLE h, BYTE devIdx, int *charging) {
    static const int feats[3] = {0x1004, 0x1000, 0x1001};
    for (int i = 0; i < 3; i++) {
        int idx = logiFeatureIndex(h, devIdx, feats[i]);
        if (idx <= 0) continue;
        BYTE reply[16] = {0};
        if (!logiRequest(h, devIdx, (BYTE)idx, 0, NULL, 0, reply, 16))
            continue;
        int pct = decodeLogiBattery(feats[i], reply, charging);
        if (pct >= 0) return pct;
    }
    return -1;
}
static int logiName(HANDLE h, BYTE devIdx, WCHAR *out, int cap) {
    int idx = logiFeatureIndex(h, devIdx, 0x0005);
    if (idx <= 0) return 0;
    BYTE reply[16] = {0};
    if (!logiRequest(h, devIdx, (BYTE)idx, 0, NULL, 0, reply, 16)) return 0;
    int len = reply[0];
    if (len <= 0 || len > 60) return 0;
    int o = 0;
    for (int off = 0; off < len && o < cap - 1; off += 15) {
        BYTE p = (BYTE)off;
        if (!logiRequest(h, devIdx, (BYTE)idx, 1, &p, 1, reply, 16)) break;
        for (int k = 0; k < 15 && off + k < len && o < cap - 1; k++)
            out[o++] = reply[k] ? reply[k] : L' ';
    }
    out[o] = 0;
    return o > 2;
}
static int logiDpiIndex(HANDLE h, BYTE devIdx) {
    int idx = logiFeatureIndex(h, devIdx, 0x2201);
    return idx > 0 ? idx : -1;
}
static int logiReadDpi(HANDLE h, BYTE devIdx, int featIdx) {
    BYTE sensor = 0, reply[16] = {0};
    if (!logiRequest(h, devIdx, (BYTE)featIdx, 2, &sensor, 1, reply, 16))
        return 0;
    return (reply[1] << 8) | reply[2];
}
static int logiWriteDpi(HANDLE h, BYTE devIdx, int featIdx, int dpi) {
    BYTE params[3] = {0, (BYTE)(dpi >> 8), (BYTE)dpi};
    BYTE reply[16] = {0};
    if (!logiRequest(h, devIdx, (BYTE)featIdx, 3, params, 3, reply, 16))
        return 0;
    return logiReadDpi(h, devIdx, featIdx) == dpi; // verified by read-back
}

// open the vendor collection for a vid/pid with the wanted usage page
static HANDLE openVendor(int vid, int pid, int page1, int page2,
                         HMODULE *hidOut) {
    *hidOut = LoadLibraryW(L"hid.dll");
    if (!*hidOut) return INVALID_HANDLE_VALUE;
    static const GUID HID_GUID =
        {0x4D1E55B2,0xF16F,0x11CF,{0x88,0xCB,0x00,0x11,0x11,0x00,0x00,0x30}};
    HDEVINFO set = SetupDiGetClassDevsW(&HID_GUID, NULL, NULL,
                                        DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE) { FreeLibrary(*hidOut); return INVALID_HANDLE_VALUE; }
    SP_DEVICE_INTERFACE_DATA iface; iface.cbSize = sizeof(iface);
    HANDLE found = INVALID_HANDLE_VALUE;
    for (DWORD i = 0; SetupDiEnumDeviceInterfaces(set, NULL, &HID_GUID, i, &iface); i++) {
        DWORD need = 0;
        SetupDiGetDeviceInterfaceDetailW(set, &iface, NULL, 0, &need, NULL);
        if (need == 0 || need > 8192) continue;
        SP_DEVICE_INTERFACE_DETAIL_DATA_W *detail =
            (SP_DEVICE_INTERFACE_DETAIL_DATA_W *)malloc(need);
        if (!detail) continue;
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        if (!SetupDiGetDeviceInterfaceDetailW(set, &iface, detail, need, NULL, NULL)) {
            free(detail); continue;
        }
        int v = 0, p = 0;
        int okPath = parseVidPid(detail->DevicePath, &v, &p) && v == vid && p == pid;
        HANDLE h = INVALID_HANDLE_VALUE;
        if (okPath)
            h = CreateFileW(detail->DevicePath, GENERIC_READ | GENERIC_WRITE,
                            FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                            OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
        free(detail);
        if (h == INVALID_HANDLE_VALUE) continue;
        HidCaps2 caps;
        if (hidCaps2(*hidOut, h, &caps) &&
            (caps.usagePage == page1 || caps.usagePage == page2)) {
            found = h; break;
        }
        CloseHandle(h);
    }
    SetupDiDestroyDeviceInfoList(set);
    if (found == INVALID_HANDLE_VALUE) FreeLibrary(*hidOut);
    return found;
}
static void logiMouseRead(Device *d) {
    int pid = (int)wcstoul(d->pid, NULL, 16);
    HMODULE hid = NULL;
    HANDLE h = openVendor(0x046D, pid, 0xFF00, 0xFF43, &hid);
    if (h == INVALID_HANDLE_VALUE) {
        copyW(g_mouseStatus, 160,
              tr(L"ما رد الماوس، حرّكه وأغلق G HUB ثم جرّب",
                 L"Mouse did not answer; move it, close G HUB, retry"));
        return;
    }
    int idx = logiDpiIndex(h, (BYTE)d->devIndex);
    if (idx > 0) d->dpi = logiReadDpi(h, (BYTE)d->devIndex, idx);
    CloseHandle(h); FreeLibrary(hid);
    if (d->dpi > 0) {
        if (d->controlState < 2) { d->controlState = 2; saveDeviceSettings(d); }
        copyW(g_mouseStatus, 160,
              tr(L"انقرأ DPI من الماوس نفسه (Logitech HID++)",
                 L"DPI read from the mouse itself (Logitech HID++)"));
    } else {
        copyW(g_mouseStatus, 160,
              tr(L"الماوس ما عرض ميزة DPI، يحتاج اختبار عتاد",
                 L"Mouse did not expose DPI; needs hardware test"));
    }
}
static void logiMouseWriteDpi(Device *d, int dpi) {
    int pid = (int)wcstoul(d->pid, NULL, 16);
    HMODULE hid = NULL;
    HANDLE h = openVendor(0x046D, pid, 0xFF00, 0xFF43, &hid);
    if (h == INVALID_HANDLE_VALUE) {
        copyW(g_mouseStatus, 160,
              tr(L"ما رد الماوس، حرّكه وأغلق G HUB ثم جرّب",
                 L"Mouse did not answer; move it, close G HUB, retry"));
        return;
    }
    int idx = logiDpiIndex(h, (BYTE)d->devIndex);
    int ok = idx > 0 && logiWriteDpi(h, (BYTE)d->devIndex, idx, dpi);
    if (idx > 0) d->dpi = logiReadDpi(h, (BYTE)d->devIndex, idx);
    CloseHandle(h); FreeLibrary(hid);
    if (ok) {
        if (d->controlState < 3) { d->controlState = 3; saveDeviceSettings(d); }
        copyW(g_mouseStatus, 160,
              tr(L"تأكد DPI بإعادة القراءة من الماوس",
                 L"DPI verified by reading back from the mouse"));
    } else {
        _snwprintf(g_mouseStatus, 160,
                   tr(L"أُرسل DPI لكن إعادة القراءة أعطت %d، غير مؤكد",
                      L"DPI sent but read-back gave %d, unverified"), d->dpi);
    }
    logEvent(g_mouseStatus);
}

static void addVendorDevice(Device *list, int *count, const WCHAR *name,
                            const WCHAR *brand, int vid, int pid,
                            int percent, int charging, int protocol,
                            int devIndex, int controlState) {
    int before = *count;
    addDevice(list, count, name, percent, 1, 0, 2);
    for (int j = 0; j < *count; j++) {
        if (_wcsicmp(list[j].name, name) == 0) {
            list[j].vid = vid;
            _snwprintf(list[j].pid, 8, L"%04x", pid);
            if (brand) copyW(list[j].brand, 40, brand);
            list[j].type = 1;
            list[j].protocol = protocol;
            list[j].source = (protocol == PROTO_ENDGAME && pid == 0x1982) ||
                             (protocol == PROTO_LOGITECH && devIndex == 0xFF)
                                 ? 5 : 6;
            list[j].devIndex = devIndex;
            list[j].percent = percent;
            list[j].connected = 1;
            if (charging >= 0) list[j].charging = charging;
            if (controlState > list[j].controlState)
                list[j].controlState = controlState;
            break;
        }
    }
    if (*count > before) g_diagVendor++;
}

static void scanVendorMice(Device *list, int *count) {
    g_diagVendor = 0;
    HMODULE hid = LoadLibraryW(L"hid.dll");
    if (!hid) return;
    static const GUID HID_GUID =
        {0x4D1E55B2,0xF16F,0x11CF,{0x88,0xCB,0x00,0x11,0x11,0x00,0x00,0x30}};
    HDEVINFO set = SetupDiGetClassDevsW(&HID_GUID, NULL, NULL,
                                        DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE) { FreeLibrary(hid); return; }
    SP_DEVICE_INTERFACE_DATA iface; iface.cbSize = sizeof(iface);
    static int seenVid[64], seenPid[64], seenIdx[64];
    int nSeen = 0;
    for (DWORD i = 0; SetupDiEnumDeviceInterfaces(set, NULL, &HID_GUID, i, &iface); i++) {
        DWORD need = 0;
        SetupDiGetDeviceInterfaceDetailW(set, &iface, NULL, 0, &need, NULL);
        if (need == 0 || need > 8192) continue;
        SP_DEVICE_INTERFACE_DETAIL_DATA_W *detail =
            (SP_DEVICE_INTERFACE_DETAIL_DATA_W *)malloc(need);
        if (!detail) continue;
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        SP_DEVINFO_DATA dev; dev.cbSize = sizeof(dev);
        if (!SetupDiGetDeviceInterfaceDetailW(set, &iface, detail, need, NULL, &dev)) {
            free(detail); continue;
        }
        int vid = 0, pid = 0;
        if (!parseVidPid(detail->DevicePath, &vid, &pid)) { free(detail); continue; }
        const ModelInfo *mi = modelInfo(vid, pid);
        int isLogi = vid == 0x046D;
        int isSteel = vid == 0x1038 && mi && mi->protocol == PROTO_STEELSERIES;
        int isCompx = (mi && mi->protocol == PROTO_COMPX) ||
            ((vid == 0x3554 || vid == 0x373B || vid == 0x3710 ||
              vid == 0x391D || vid == 0x379A) && pid != 0xFA09);
        int isEndgame = vid == 0x3367 && mi && mi->protocol == PROTO_ENDGAME;
        if (!isLogi && !isSteel && !isCompx && !isEndgame) { free(detail); continue; }
        HANDLE h = CreateFileW(detail->DevicePath, GENERIC_READ | GENERIC_WRITE,
                               FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                               OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
        WCHAR friendly[128] = L"";
        getPropString(set, &dev, &KEY_FRIENDLY, friendly, 128);
        free(detail);
        if (h == INVALID_HANDLE_VALUE) continue;
        HidCaps2 caps;
        if (!hidCaps2(hid, h, &caps)) { CloseHandle(h); continue; }

        if (isLogi && (caps.usagePage == 0xFF00 || caps.usagePage == 0xFF43)) {
            static const int receivers[] = {0xC52B,0xC532,0xC52F,0xC534,
                0xC531,0xC539,0xC53A,0xC53D,0xC53F,0xC541,0xC545,0xC547,
                0xC54D,0xC548,0xC54F,0};
            int isReceiver = 0;
            for (int r = 0; receivers[r]; r++) if (receivers[r] == pid) isReceiver = 1;
            int slots[7], nSlots = 0;
            if (isReceiver) { for (int s = 1; s <= 6; s++) slots[nSlots++] = s; }
            else { slots[nSlots++] = 0xFF; for (int s = 1; s <= 6; s++) slots[nSlots++] = s; }
            for (int s = 0; s < nSlots; s++) {
                int devIdx = slots[s];
                int dup = 0;
                for (int j = 0; j < nSeen; j++)
                    if (seenVid[j] == vid && seenPid[j] == pid && seenIdx[j] == devIdx) dup = 1;
                if (dup) continue;
                int charging = -1;
                int pct = logiBattery(h, (BYTE)devIdx, &charging);
                int dpiIdx = logiDpiIndex(h, (BYTE)devIdx);
                if (pct < 0 && dpiIdx <= 0) continue;
                if (nSeen < 64) {
                    seenVid[nSeen] = vid; seenPid[nSeen] = pid;
                    seenIdx[nSeen] = devIdx; nSeen++;
                }
                WCHAR name[128] = L"";
                if (!logiName(h, (BYTE)devIdx, name, 128)) {
                    if (mi) copyW(name, 128, mi->name);
                    else if (meaningfulName(friendly)) copyW(name, 128, friendly);
                    else copyW(name, 128, L"Logitech Mouse");
                }
                addVendorDevice(list, count, name, L"Logitech", vid, pid,
                                pct, charging, PROTO_LOGITECH, devIdx,
                                dpiIdx > 0 ? 1 : 0);
            }
        } else if (isSteel && caps.usagePage == 0xFFC0) {
            int dup = 0;
            for (int j = 0; j < nSeen; j++)
                if (seenVid[j] == vid && seenPid[j] == pid) dup = 1;
            if (!dup) {
                static const BYTE cmds[2] = {0xD2, 0x92};
                for (int c = 0; c < 2; c++) {
                    BYTE out[65]; memset(out, 0, sizeof(out));
                    out[1] = cmds[c];
                    BYTE in[65];
                    int n = hidExchange(h, out, 65, in, sizeof(in), 500,
                                        cmds[c], -1);
                    int charging = -1;
                    int pct = n >= 2 ? decodeSteelBattery(in, n, &charging) : -1;
                    if (pct >= 0) {
                        if (nSeen < 64) {
                            seenVid[nSeen] = vid; seenPid[nSeen] = pid;
                            seenIdx[nSeen] = 0; nSeen++;
                        }
                        addVendorDevice(list, count, mi->name, mi->brand,
                                        vid, pid, pct, charging,
                                        PROTO_STEELSERIES, 0, 0);
                        break;
                    }
                }
            }
        } else if (isCompx && caps.usagePage == 0xFF02 && caps.usage == 0x0002) {
            int dup = 0;
            for (int j = 0; j < nSeen; j++)
                if (seenVid[j] == vid && seenPid[j] == pid) dup = 1;
            if (!dup) {
                BYTE out[17]; BYTE in[17];
                memset(out, 0, sizeof(out));
                out[0] = 0x08; out[1] = 0x03;
                out[16] = compxChecksum(out, 17);
                int n = hidExchange(h, out, 17, in, sizeof(in), 500, 0x08, 0x03);
                int online = n >= 3 && in[2] == 1;
                memset(out, 0, sizeof(out));
                out[0] = 0x08; out[1] = 0x04;
                out[16] = compxChecksum(out, 17);
                n = hidExchange(h, out, 17, in, sizeof(in), 500, 0x08, 0x04);
                int charging = -1;
                int pct = decodeCompxBattery(in, n, &charging);
                if (pct >= 0 && (online || pct > 0)) {
                    if (nSeen < 64) {
                        seenVid[nSeen] = vid; seenPid[nSeen] = pid;
                        seenIdx[nSeen] = 0; nSeen++;
                    }
                    WCHAR name[128];
                    if (mi) copyW(name, 128, mi->name);
                    else if (meaningfulName(friendly)) copyW(name, 128, friendly);
                    else {
                        int th = 0; const WCHAR *b = brandFromVid(vid, &th);
                        _snwprintf(name, 128, L"%s Mouse", b ? b : L"Compx");
                    }
                    addVendorDevice(list, count, name,
                                    mi ? mi->brand : brandFromVid(vid, NULL),
                                    vid, pid, pct, charging,
                                    PROTO_COMPX, 0, 0);
                }
            }
        } else if (isEndgame && caps.usagePage == 0xFF01 && caps.usage == 0x0002) {
            int dup = 0;
            for (int j = 0; j < nSeen; j++)
                if (seenVid[j] == vid && seenPid[j] == pid) dup = 1;
            if (!dup) {
                PFN_HidFeature setF = (PFN_HidFeature)GetProcAddress(hid, "HidD_SetFeature");
                PFN_HidFeature getF = (PFN_HidFeature)GetProcAddress(hid, "HidD_GetFeature");
                int pct = -1;
                if (setF && getF) {
                    for (int attempt = 0; attempt < 3 && pct < 0; attempt++) {
                        BYTE buf[64]; memset(buf, 0, sizeof(buf));
                        buf[0] = 0xA1; buf[1] = 0xB4;
                        if (!setF(h, buf, sizeof(buf))) break;
                        Sleep(350);
                        memset(buf, 0, sizeof(buf)); buf[0] = 0xA1;
                        if (!getF(h, buf, sizeof(buf))) break;
                        if (buf[1] == 0x03) continue; // busy: retry
                        pct = decodeEndgameBattery(buf, sizeof(buf));
                    }
                }
                if (nSeen < 64) {
                    seenVid[nSeen] = vid; seenPid[nSeen] = pid;
                    seenIdx[nSeen] = 0; nSeen++;
                }
                WCHAR name[128];
                if (meaningfulName(friendly) && containsI(friendly, L"XM2"))
                    copyW(name, 128, friendly);
                else copyW(name, 128, mi->name);
                // wired (1982) reports no usable percent while charging:
                // list connected/charging, never invent a number
                addVendorDevice(list, count, name, mi->brand, vid, pid,
                                pct, pid == 0x1982 ? 1 : -1,
                                PROTO_ENDGAME, 0, 0);
            }
        }
        CloseHandle(h);
    }
    SetupDiDestroyDeviceInfoList(set);
    FreeLibrary(hid);
}


static int isKnownWiredUsb(int vid, int pid) {
    // documented wired devices: never label these 2.4GHz
    if (vid == 0x2972) return 1;                    // FiiO DAC/amp
    if (vid == 0x0416 && pid == 0x7372) return 1;  // Ajazz wired keyboard
    if (vid == 0x04D9 && pid == 0xA09F) return 1;  // E-Signal wired mouse
    return 0;
}
static int isNonInputHid(int vid, const WCHAR *product,
                         const WCHAR *friendly) {
    if (vid == 0x048D) return 1; // ITE motherboard RGB/LED controller
    static const WCHAR *const bad[] = {
        L"USBDISPLAY", L"USB DISPLAY", L"Display", L"Monitor",
        L"LED Controller", L"RGB Controller", L"GIGABYTE Device",
        L"ITE Device", L"Billboard", NULL};
    for (int i = 0; bad[i]; i++)
        if (containsI(product, bad[i]) || containsI(friendly, bad[i]))
            return 1;
    return 0;
}
static void scanHidAll(Device *list, int *count) {
    static const GUID HID_GUID =
        {0x4D1E55B2,0xF16F,0x11CF,{0x88,0xCB,0x00,0x11,0x11,0x00,0x00,0x30}};
    HMODULE hid = LoadLibraryW(L"hid.dll");
    PFN_HidStr getProduct = hid ? (PFN_HidStr)GetProcAddress(hid, "HidD_GetProductString") : NULL;
    PFN_HidStr getMfr = hid ? (PFN_HidStr)GetProcAddress(hid, "HidD_GetManufacturerString") : NULL;
    PFN_HidStr getSerial = hid ? (PFN_HidStr)GetProcAddress(hid, "HidD_GetSerialNumberString") : NULL;
    HDEVINFO set = SetupDiGetClassDevsW(&HID_GUID, NULL, NULL,
                                        DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE) { if (hid) FreeLibrary(hid); return; }
    SP_DEVICE_INTERFACE_DATA iface; iface.cbSize = sizeof(iface);
    // dedup key: VID:PID:type, plus serial only when the device itself
    // reports a real one (two physical twins with distinct serials stay)
    static WCHAR seenKey[96][192];
    int nSeen = 0;
    for (DWORD i = 0; SetupDiEnumDeviceInterfaces(set, NULL, &HID_GUID, i, &iface); i++) {
        DWORD need = 0;
        SetupDiGetDeviceInterfaceDetailW(set, &iface, NULL, 0, &need, NULL);
        if (need == 0 || need > 8192) continue;
        SP_DEVICE_INTERFACE_DETAIL_DATA_W *detail =
            (SP_DEVICE_INTERFACE_DETAIL_DATA_W *)malloc(need);
        if (!detail) continue;
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        SP_DEVINFO_DATA dev; dev.cbSize = sizeof(dev);
        if (!SetupDiGetDeviceInterfaceDetailW(set, &iface, detail, need, NULL, &dev)) {
            free(detail); continue;
        }
        int vid = 0, pid = 0;
        int parsed = parseVidPid(detail->DevicePath, &vid, &pid);
        WCHAR friendly[128] = L"";
        getPropString(set, &dev, &KEY_FRIENDLY, friendly, 128);
        if (!friendly[0]) {
            DWORD rt = 0;
            SetupDiGetDeviceRegistryPropertyW(set, &dev, SPDRP_DEVICEDESC,
                &rt, (PBYTE)friendly, sizeof(friendly), NULL);
        }
        WCHAR product[128] = L"", mfr[128] = L"", serial[128] = L"";
        int type = 0;
        HANDLE h = CreateFileW(detail->DevicePath, 0,
                               FILE_SHARE_READ | FILE_SHARE_WRITE,
                               NULL, OPEN_EXISTING, 0, NULL);
        if (h != INVALID_HANDLE_VALUE) {
            if (getProduct) getProduct(h, product, sizeof(product));
            if (getMfr) getMfr(h, mfr, sizeof(mfr));
            if (getSerial) getSerial(h, serial, sizeof(serial));
            if (hid) type = hidUsageType(hid, h);
            CloseHandle(h);
        }
        free(detail);
        if (!parsed) continue;
        if (isNonInputHid(vid, product, friendly)) continue;
        int typeHint = 0;
        const WCHAR *brand = brandFromVid(vid, &typeHint);
        if (!brand) brand = brandFromName(product[0] ? product : friendly);
        if (!brand && mfr[0]) brand = brandFromName(mfr);
        const ModelInfo *mi2 = modelInfo(vid, pid);
        if (vid == 0x2972) type = 5; // FiiO wired audio setup
        if (type == 0) type = inferType(mi2 ? mi2->name :
                                        (product[0] ? product : friendly));
        if (type == 0) type = typeHint;
        // only real input/setup devices: a meaningful name alone (display,
        // LED controller, audio node) is not enough anymore
        if (type == 0 && !mi2) continue;
        if (type == 0) type = 1;
        if (vid == 0x1532 && type == 1) continue; // Razer scan owns Razer mice
        // already listed by any source with same VID/PID/type: one device
        int already = 0;
        for (int j = 0; j < *count; j++) {
            int ep = (int)wcstoul(list[j].pid, NULL, 16);
            if (list[j].vid == vid && ep == pid && list[j].type == type)
                already = 1;
        }
        if (already) continue;
        WCHAR key[192];
        if (meaningfulName(serial) && wcslen(serial) >= 4)
            _snwprintf(key, 192, L"%04x:%04x:%d:%s", vid, pid, type, serial);
        else
            _snwprintf(key, 192, L"%04x:%04x:%d", vid, pid, type);
        int dup = 0;
        for (int j = 0; j < nSeen; j++)
            if (_wcsicmp(seenKey[j], key) == 0) dup = 1;
        if (dup) continue;
        if (nSeen < 96) copyW(seenKey[nSeen++], 192, key);
        WCHAR disp[128];
        if (mi2) copyW(disp, 128, mi2->name);
        else if (meaningfulName(product)) copyW(disp, 128, product);
        else if (meaningfulName(friendly)) copyW(disp, 128, friendly);
        else {
            const WCHAR *kind = type == 1 ? tr(L"ماوس", L"Mouse")
                : type == 2 ? tr(L"كيبورد", L"Keyboard")
                : type == 3 ? tr(L"سماعة", L"Headset")
                : type == 4 ? tr(L"يد تحكم", L"Controller")
                : type == 5 ? tr(L"صوت سلكي", L"Wired audio")
                            : tr(L"جهاز", L"Device");
            if (brand) _snwprintf(disp, 128, L"%s %s", brand, kind);
            else _snwprintf(disp, 128, L"%s %04X:%04X", kind, vid, pid);
        }
        int source = isKnownWiredUsb(vid, pid) ? 5 : 4; // USB, never 2.4GHz guess
        int before = *count;
        addDevice(list, count, disp, -1, 1, 0, source);
        if (*count > before) {
            Device *d = &list[*count - 1];
            d->vid = vid;
            _snwprintf(d->pid, 8, L"%04x", pid);
            if (mi2) copyW(d->brand, 40, mi2->brand);
            else if (brand) copyW(d->brand, 40, brand);
            d->type = type;
            d->source = source;
            g_diagHid++;
        }
    }
    SetupDiDestroyDeviceInfoList(set);
    if (hid) FreeLibrary(hid);
}

// ---------- refresh ----------
static void scanAll(Device *fresh, int *n) {
    *n = 0;
    g_diagPnp = g_diagBle = g_diagXinput = g_diagRazer = g_diagHid = 0;
    scanPnp(fresh, n);
    scanBle(fresh, n);
    scanXinput(fresh, n);
    scanRazer(fresh, n);
    scanVendorMice(fresh, n);
    scanHidAll(fresh, n);
}
static void mergeFresh(Device *fresh, int n) {
    // keep low-battery notification state; reset when charged above threshold
    for (int i = 0; i < n; i++) {
        for (int j = 0; j < g_count; j++) {
            if (_wcsicmp(fresh[i].name, g_dev[j].name) == 0) {
                fresh[i].notifiedLow =
                    (fresh[i].percent <= effThreshold(&fresh[i]))
                        ? g_dev[j].notifiedLow : 0;
                fresh[i].prevCharging = g_dev[j].charging;
                fresh[i].prevConnected = g_dev[j].connected;
                fresh[i].dpi = g_dev[j].dpi;
                fresh[i].polling = g_dev[j].polling;
                fresh[i].idleSec = g_dev[j].idleSec;
                fresh[i].lowThr = g_dev[j].lowThr;
                for (int k2 = 0; k2 < 5; k2++) {
                    fresh[i].stages[k2] = g_dev[j].stages[k2];
                    fresh[i].bakStages[k2] = g_dev[j].bakStages[k2];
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
    }
    for (int i = 0; i < n; i++) loadDeviceSettings(&fresh[i]);
    memcpy(g_dev, fresh, sizeof(Device) * n);
    g_count = n;
    for (int i = 0; i < n && i < 64; i++)
        if (g_dispPct[i] == 0 && g_dev[i].percent > 0)
            g_dispPct[i] = (float)g_dev[i].percent;
}
static void refreshDevices(void) {
    Device fresh[MAX_DEVICES];
    int n = 0;
    scanAll(fresh, &n);
    mergeFresh(fresh, n);
}
static DWORD WINAPI scanThread(LPVOID arg) {
    (void)arg;
    scanAll(g_fresh, &g_freshN);
    InterlockedExchange(&g_scanBusy, 0);
    if (g_hwnd) PostMessageW(g_hwnd, WM_SCAN_DONE, 0, 0);
    return 0;
}

static int lowestPercent(void) {
    for (int i = 0; i < g_count; i++)
        if (g_dev[i].pinned && !g_dev[i].hidden && g_dev[i].percent >= 0)
            return g_dev[i].percent;
    int low = -1;
    for (int i = 0; i < g_count; i++) {
        if (g_dev[i].connected == 0 || g_dev[i].hidden ||
            g_dev[i].percent < 0) continue;
        if (low < 0 || g_dev[i].percent < low) low = g_dev[i].percent;
    }
    if (low < 0)
        for (int i = 0; i < g_count; i++)
            if (!g_dev[i].hidden) { low = g_dev[i].percent; break; }
    return low;
}
static COLORREF levelColor(int p) {
    if (p < 0) return RGB(150, 150, 155);
    if (p <= 20) return RGB(255, 59, 48);
    if (p <= 40) return RGB(255, 170, 0);
    return RGB(52, 199, 89);
}

// ---------- dynamic tray icon: big number + bar ----------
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
    // transparent background
    memset(bits, 0, W * H * 4);
    SetBkMode(dc, TRANSPARENT);
    COLORREF col = levelColor(percent);
    if (percent >= 0) {
        WCHAR txt[8];
        _snwprintf(txt, 8, L"%d", percent);
        int fontSize = (percent >= 100) ? 15 : 20;
        HFONT font = CreateFontW(-fontSize, 0, 0, 0, FW_BOLD, 0, 0, 0,
                                 DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY,
                                 DEFAULT_PITCH, L"Segoe UI");
        HGDIOBJ of = SelectObject(dc, font);
        SetTextColor(dc, col);
        RECT r = {0, 0, W, 24};
        DrawTextW(dc, txt, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        SelectObject(dc, of); DeleteObject(font);
        // bar
        HBRUSH bg = CreateSolidBrush(RGB(70, 70, 75));
        RECT bar = {2, 26, 30, 30};
        FillRect(dc, &bar, bg); DeleteObject(bg);
        HBRUSH fg = CreateSolidBrush(col);
        RECT fill = {2, 26, 2 + (28 * percent) / 100, 30};
        if (fill.right > fill.left) FillRect(dc, &fill, fg);
        DeleteObject(fg);
    } else {
        HPEN pen = CreatePen(PS_SOLID, 2, RGB(170, 170, 175));
        HGDIOBJ op = SelectObject(dc, pen);
        HGDIOBJ ob = SelectObject(dc, GetStockObject(NULL_BRUSH));
        RoundRect(dc, 3, 10, 26, 23, 4, 4);
        RECT cap = {26, 14, 29, 19};
        HBRUSH br = CreateSolidBrush(RGB(170, 170, 175));
        FillRect(dc, &cap, br); DeleteObject(br);
        SelectObject(dc, ob); SelectObject(dc, op); DeleteObject(pen);
    }
    // GDI text/fills write alpha=0; force alpha=255 where pixel is non-black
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
    int low = lowestPercent();
    HICON icon = makeTrayIcon(low);
    if (icon) {
        if (g_trayIcon) DestroyIcon(g_trayIcon);
        g_trayIcon = icon;
        g_nid.hIcon = icon;
    }
    g_nid.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE;
    if (g_count == 0) {
        copyW(g_nid.szTip, 128, tr(L"بطارية الأجهزة: لا أجهزة ظاهرة", L"Device battery: none found"));
    } else {
        WCHAR tip[128] = L""; size_t used = 0;
        for (int i = 0; i < g_count && used < 100; i++) {
            if (g_dev[i].hidden) continue;
            WCHAR line[80];
            _snwprintf(line, 80, L"%s%s: %s%d%%%s",
                       used ? L"\n" : L"", g_dev[i].displayName,
                       g_dev[i].approx ? L"~" : L"", g_dev[i].percent,
                       g_dev[i].connected == 0 ? tr(L" (غير متصل)", L" (disconnected)") : L"");
            wcsncat(tip, line, 127 - wcslen(tip));
            used = wcslen(tip);
        }
        copyW(g_nid.szTip, 128, tip);
    }
    Shell_NotifyIconW(NIM_MODIFY, &g_nid);
}

static int foregroundFullscreen(void) {
    HWND fg = GetForegroundWindow();
    if (!fg || fg == g_hwnd) return 0;
    WCHAR cls[64] = L"";
    GetClassNameW(fg, cls, 64);
    if (_wcsicmp(cls, L"Progman") == 0 || _wcsicmp(cls, L"WorkerW") == 0)
        return 0;
    RECT wr, mr;
    if (!GetWindowRect(fg, &wr)) return 0;
    HMONITOR mon = MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi; mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(mon, &mi)) return 0;
    mr = mi.rcMonitor;
    return wr.left <= mr.left && wr.top <= mr.top &&
           wr.right >= mr.right && wr.bottom >= mr.bottom;
}
static void balloon(const WCHAR *title, const WCHAR *body, DWORD flags) {
    g_nid.uFlags = NIF_INFO;
    g_nid.dwInfoFlags = flags;
    copyW(g_nid.szInfoTitle, 64, title);
    copyW(g_nid.szInfo, 256, body);
    Shell_NotifyIconW(NIM_MODIFY, &g_nid);
    g_nid.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE;
}
static void checkLowBattery(void) {
    if (!g_notifyEnabled) return;
    int quiet = g_quietFs && foregroundFullscreen();
    for (int i = 0; i < g_count; i++) {
        Device *d = &g_dev[i];
        if (d->hidden || d->alertOff) continue;
        WCHAR body[256];
        if (g_disconnectNotify && !quiet && d->prevConnected == 1 &&
            d->connected == 0) {
            _snwprintf(body, 256,
                       tr(L"%s انقطع اتصالها", L"%s disconnected"),
                       d->displayName);
            balloon(tr(L"انقطع الاتصال", L"Disconnected"), body, NIIF_WARNING);
            logEvent(body);
            d->prevConnected = d->connected;
            return;
        }
        if (g_fullNotify && d->prevCharging == 1 && d->charging == 0 &&
            d->percent >= 95) {
            _snwprintf(body, 256,
                       tr(L"%s اكتمل شحنها (%d%%)", L"%s is fully charged (%d%%)"),
                       d->displayName, d->percent);
            balloon(tr(L"اكتمل الشحن", L"Fully charged"), body, NIIF_INFO);
            d->prevCharging = d->charging;
            return;
        }
        if (!quiet && d->connected == 1 && d->percent >= 0 &&
            d->percent <= effThreshold(d) && !d->notifiedLow) {
            d->notifiedLow = 1;
            _snwprintf(body, 256,
                       tr(L"%s وصلت %d%% - اشحنها قريبًا",
                          L"%s is at %d%% - charge it soon"),
                       d->displayName, d->percent);
            balloon(tr(L"بطارية منخفضة", L"Low battery"), body, NIIF_WARNING);
            return; // one balloon per refresh
        }
    }
}

// ---------- settings / autostart ----------
static int autostartEnabled(void) {
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_READ, &k) != ERROR_SUCCESS)
        return 0;
    int ok = RegQueryValueExW(k, L"WATTLY", NULL, NULL, NULL, NULL) == ERROR_SUCCESS ||
             RegQueryValueExW(k, L"WirelessBatteryMonitor", NULL, NULL, NULL, NULL) == ERROR_SUCCESS;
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
        RegSetValueExW(k, L"WATTLY", 0, REG_SZ,
                       (BYTE *)cmd, (DWORD)((wcslen(cmd) + 1) * sizeof(WCHAR)));
    } else {
        RegDeleteValueW(k, L"WATTLY");
        RegDeleteValueW(k, L"WirelessBatteryMonitor");
    }
    RegCloseKey(k);
}
static void loadSettings(void) {
    HKEY k; DWORD v = 1, sz = sizeof(v);
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\WirelessBatteryMonitor",
                      0, KEY_READ, &k) == ERROR_SUCCESS) {
        if (RegQueryValueExW(k, L"NotifyLow", NULL, NULL, (BYTE *)&v, &sz) == ERROR_SUCCESS)
            g_notifyEnabled = v ? 1 : 0;
        v = 0; sz = sizeof(v);
        if (RegQueryValueExW(k, L"Language", NULL, NULL, (BYTE *)&v, &sz) == ERROR_SUCCESS)
            g_langSetting = (int)v;
        g_threshold = (int)regDword(k, L"Threshold", 20);
        if (g_threshold < 5 || g_threshold > 50) g_threshold = 20;
        g_quietFs = regDword(k, L"QuietFullscreen", 1) ? 1 : 0;
        g_fullNotify = regDword(k, L"FullNotify", 1) ? 1 : 0;
        g_disconnectNotify = regDword(k, L"DisconnectNotify", 1) ? 1 : 0;
        g_mode = (int)regDword(k, L"Mode", 1) % 3;
        g_theme = (int)regDword(k, L"Theme", 0) % 4;
        g_overlayOn = regDword(k, L"OverlayOn", 1) ? 1 : 0;
        g_overlayPos = (int)regDword(k, L"OverlayPos", 1) % 4;
        g_overlayShape = (int)regDword(k, L"OverlayShape", 0) % 4;
        g_refreshSec = (int)regDword(k, L"RefreshSec", 60);
        if (g_refreshSec != 30 && g_refreshSec != 60 &&
            g_refreshSec != 120 && g_refreshSec != 300)
            g_refreshSec = 60;
        RegCloseKey(k);
    }
}
static void saveSettings(void) {
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\WirelessBatteryMonitor",
                        0, NULL, 0, KEY_WRITE, NULL, &k, NULL) == ERROR_SUCCESS) {
        DWORD v = g_notifyEnabled ? 1 : 0;
        RegSetValueExW(k, L"NotifyLow", 0, REG_DWORD, (BYTE *)&v, sizeof(v));
        v = (DWORD)g_langSetting;
        RegSetValueExW(k, L"Language", 0, REG_DWORD, (BYTE *)&v, sizeof(v));
        struct { const WCHAR *n; DWORD v; } extra[] = {
            {L"Threshold", (DWORD)g_threshold},
            {L"QuietFullscreen", (DWORD)g_quietFs},
            {L"FullNotify", (DWORD)g_fullNotify},
            {L"DisconnectNotify", (DWORD)g_disconnectNotify},
            {L"RefreshSec", (DWORD)g_refreshSec},
            {L"Mode", (DWORD)g_mode}, {L"Theme", (DWORD)g_theme},
            {L"OverlayOn", (DWORD)g_overlayOn},
            {L"OverlayPos", (DWORD)g_overlayPos},
            {L"OverlayShape", (DWORD)g_overlayShape}};
        for (int i = 0; i < 10; i++)
            RegSetValueExW(k, extra[i].n, 0, REG_DWORD,
                           (BYTE *)&extra[i].v, sizeof(DWORD));
        RegCloseKey(k);
    }
}

static void writeDiagnostic(void) {
    WCHAR path[MAX_PATH];
    GetModuleFileNameW(NULL, path, MAX_PATH);
    WCHAR *slash = wcsrchr(path, L'\\');
    if (slash) copyW(slash + 1, MAX_PATH - (slash + 1 - path), L"battery-report.txt");
    HANDLE f = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    WORD bom = 0xFEFF; DWORD wr;
    WriteFile(f, &bom, 2, &wr, NULL);
    WCHAR buf[512];
    _snwprintf(buf, 512,
        L"WATTLY — تقرير تشخيص\r\n"
        L"أجهزة من بلوتوث (PnP): %d\r\nأجهزة BLE: %d\r\nيد تحكم Xbox: %d\r\n"
        L"أجهزة HID متصلة: %d\r\n\r\n",
        g_diagPnp, g_diagBle, g_diagXinput, g_diagHid);
    WriteFile(f, buf, (DWORD)(wcslen(buf) * 2), &wr, NULL);
    if (g_count == 0) {
        const WCHAR *m = L"لا أجهزة تعرض بطاريتها لويندوز حاليًا.\r\n"
            L"تأكد أن الجهاز متصل، وأن نسبة بطاريته تظهر في إعدادات ويندوز > بلوتوث والأجهزة.\r\n"
            L"بعض أجهزة الدونجل الخاص (Logitech/Razer) لا تعرض بطاريتها لويندوز أصلًا.\r\n";
        WriteFile(f, m, (DWORD)(wcslen(m) * 2), &wr, NULL);
    }
    for (int i = 0; i < g_count; i++) {
        _snwprintf(buf, 512,
                   L"- %s | نوع %d | VID %04X PID %s | بطارية %s%d%% | مصدر %s%s\r\n",
                   g_dev[i].name, g_dev[i].type, g_dev[i].vid,
                   g_dev[i].pid[0] ? g_dev[i].pid : L"-",
                   g_dev[i].approx ? L"~" : L"", g_dev[i].percent,
                   sourceText(g_dev[i].source),
                   g_dev[i].connected == 0 ? L" (غير متصل، آخر نسبة)" : L"");
        WriteFile(f, buf, (DWORD)(wcslen(buf) * 2), &wr, NULL);
    }
    CloseHandle(f);
    ShellExecuteW(NULL, L"open", path, NULL, NULL, SW_SHOWNORMAL);
}

// ---------- window painting (Windows 11 Fluent dark) ----------
static HFONT makeFont(int size, int bold) {
    return CreateFontW(-S(size), 0, 0, 0, bold ? FW_BOLD : FW_NORMAL, 0, 0, 0,
                       DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY,
                       DEFAULT_PITCH, L"Segoe UI");
}
static void fillRound(HDC dc, RECT r, int rad, COLORREF col) {
    HBRUSH br = CreateSolidBrush(col);
    HPEN pen = CreatePen(PS_SOLID, 1,
                         col == RGB(29, 31, 36) ? RGB(54, 61, 76) : col);
    HGDIOBJ ob = SelectObject(dc, br), op = SelectObject(dc, pen);
    RoundRect(dc, r.left, r.top, r.right, r.bottom, rad, rad);
    SelectObject(dc, ob); SelectObject(dc, op);
    DeleteObject(br); DeleteObject(pen);
}
static void drawText(HDC dc, const WCHAR *t, RECT r, COLORREF col,
                     int size, int bold, UINT flags) {
    HFONT f = makeFont(size, bold);
    HGDIOBJ of = SelectObject(dc, f);
    SetTextColor(dc, col);
    DrawTextW(dc, t, -1, &r, (flags & DT_WORDBREAK) ? flags : flags | DT_SINGLELINE | DT_END_ELLIPSIS);
    SelectObject(dc, of); DeleteObject(f);
}

static void drawRing(HDC dc, int cx, int cy, int r, int percent) {
    HPEN bgPen = CreatePen(PS_SOLID | PS_ENDCAP_ROUND, S(5), RGB(70, 70, 70));
    HGDIOBJ op = SelectObject(dc, bgPen);
    HGDIOBJ ob = SelectObject(dc, GetStockObject(NULL_BRUSH));
    Ellipse(dc, cx - r, cy - r, cx + r, cy + r);
    SelectObject(dc, ob);
    HPEN fgPen = CreatePen(PS_SOLID | PS_ENDCAP_ROUND, S(5), levelColor(percent));
    SelectObject(dc, fgPen);
    int sweep = percent < 0 ? 0 : percent * 36 / 10; // degrees
    for (int deg = 0; deg <= sweep; deg += 3) {
        double a = (-90.0 + deg) * 3.14159265 / 180.0;
        int x = cx + (int)(r * cos(a)), y = cy + (int)(r * sin(a));
        if (deg == 0) MoveToEx(dc, x, y, NULL);
        else LineTo(dc, x, y);
    }
    SelectObject(dc, op);
    DeleteObject(bgPen); DeleteObject(fgPen);
    WCHAR txt[8];
    if (percent < 0) copyW(txt, 8, L"-");
    else _snwprintf(txt, 8, L"%d", percent);
    RECT tr2 = {cx - r, cy - S(14), cx + r, cy + S(14)};
    drawText(dc, txt, tr2, RGB(255, 255, 255), 17, 1, DT_CENTER | DT_VCENTER);
}

static int g_shapeHalf = 27;
static void drawShapeBig(HDC dc, int cx, int cy, int type);
static void drawShape(HDC dc, int cx, int cy, int type, COLORREF c) {
    (void)c;
    static HBITMAP imgs[5];
    static int loaded = 0;
    if (!loaded) {
        loaded = 1;
        for (int i = 1; i <= 4; i++)
            imgs[i] = LoadBitmapW(g_inst, MAKEINTRESOURCEW(9 + i));
    }
    int half = g_shapeHalf == 27 ? S(27) : g_shapeHalf;
    RECT tile = {cx - half, cy - half, cx + half, cy + half};
    HBITMAP img = (type >= 1 && type <= 4) ? imgs[type] : NULL;
    if (!img) {
        fillRound(dc, tile, S(14), RGB(42, 47, 56));
        return;
    }
    HRGN clip = CreateRoundRectRgn(tile.left, tile.top, tile.right + 1,
                                   tile.bottom + 1, S(14), S(14));
    SelectClipRgn(dc, clip);
    HDC src = CreateCompatibleDC(dc);
    HGDIOBJ ob = SelectObject(src, img);
    SetStretchBltMode(dc, HALFTONE);
    StretchBlt(dc, tile.left, tile.top, tile.right - tile.left,
               tile.bottom - tile.top, src, 0, 0, 192, 192, SRCCOPY);
    SelectObject(src, ob);
    DeleteDC(src);
    SelectClipRgn(dc, NULL);
    DeleteObject(clip);
}

static void drawShapeBig(HDC dc, int cx, int cy, int type) {
    int old = g_shapeHalf;
    g_shapeHalf = S(60);
    drawShape(dc, cx, cy, type, 0);
    g_shapeHalf = old;
}

// ---------- auto-update via GitHub Releases ----------
static WCHAR g_updateStatus[128] = L"";
static WCHAR g_updateUrl[512] = L"";
static DWORD WINAPI updateThread(LPVOID unused) {
    (void)unused;
    WCHAR url[256];
    _snwprintf(url, 256,
               L"https://api.github.com/repos/%s/releases/latest",
               WATTLY_REPO);
    HINTERNET net = InternetOpenW(L"WATTLY", INTERNET_OPEN_TYPE_PRECONFIG,
                                  NULL, NULL, 0);
    char *buf = NULL;
    if (net) {
        HINTERNET req = InternetOpenUrlW(
            net, url, L"Accept: application/vnd.github+json\r\n", -1,
            INTERNET_FLAG_RELOAD | INTERNET_FLAG_SECURE, 0);
        if (req) {
            buf = malloc(65536);
            DWORD total = 0, got = 0;
            while (total < 65000 &&
                   InternetReadFile(req, buf + total, 4096, &got) && got)
                total += got;
            buf[total] = 0;
            InternetCloseHandle(req);
        }
        InternetCloseHandle(net);
    }
    int newer = 0;
    char tag[64] = "";
    if (buf) {
        char *u = strstr(buf, "\"browser_download_url\"");
        if (u) {
            u = strchr(u + 22, '"');
            if (u) {
                u++;
                char tmp[512]; int i = 0;
                while (u[i] && u[i] != '"' && i < 500) { tmp[i] = u[i]; i++; }
                tmp[i] = 0;
                MultiByteToWideChar(CP_UTF8, 0, tmp, -1, g_updateUrl, 512);
            }
        }
    }
    if (buf) {
        char *t = strstr(buf, "\"tag_name\"");
        if (t) {
            t = strchr(t + 10, '"');
            if (t) {
                t++;
                if (*t == 'v') t++;
                int i = 0;
                while (t[i] && t[i] != '"' && i < 60) { tag[i] = t[i]; i++; }
                tag[i] = 0;
                int a1=0,a2=0,a3=0,b1=0,b2=0,b3=0;
                sscanf(tag, "%d.%d.%d", &a1, &a2, &a3);
                char cur[32]; WideCharToMultiByte(CP_UTF8, 0, WATTLY_VERSION,
                                                  -1, cur, 32, NULL, NULL);
                sscanf(cur, "%d.%d.%d", &b1, &b2, &b3);
                newer = (a1 > b1) || (a1 == b1 && a2 > b2) ||
                        (a1 == b1 && a2 == b2 && a3 > b3);
            }
        }
        free(buf);
    }
    if (newer)
        _snwprintf(g_updateStatus, 128,
                   tr(L"فيه تحديث جديد %hs - اضغط للتحميل",
                      L"Update %hs available - tap to download"), tag);
    else if (tag[0])
        _snwprintf(g_updateStatus, 128,
                   tr(L"أنت على أحدث نسخة %s", L"You are up to date %s"),
                   WATTLY_VERSION);
    else
        copyW(g_updateStatus, 128,
              tr(L"ما قدرنا نتحقق - تأكد من النت والمستودع",
                 L"Could not check - verify network and repository"));
    if (g_hwnd) PostMessageW(g_hwnd, WM_UPDATE_DONE, newer, 0);
    return 0;
}
static DWORD WINAPI downloadThread(LPVOID unused) {
    (void)unused;
    WCHAR tmp[MAX_PATH], dest[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    _snwprintf(dest, MAX_PATH, L"%sWATTLY-new.exe", tmp);
    int ok = 0;
    HINTERNET net = InternetOpenW(L"WATTLY", INTERNET_OPEN_TYPE_PRECONFIG,
                                  NULL, NULL, 0);
    if (net) {
        HINTERNET req = InternetOpenUrlW(net, g_updateUrl, NULL, -1,
                                         INTERNET_FLAG_RELOAD, 0);
        if (req) {
            HANDLE f = CreateFileW(dest, GENERIC_WRITE, 0, NULL,
                                   CREATE_ALWAYS, 0, NULL);
            if (f != INVALID_HANDLE_VALUE) {
                char chunk[16384]; DWORD got = 0;
                ok = 1;
                while (InternetReadFile(req, chunk, sizeof(chunk), &got) &&
                       got) {
                    DWORD wr = 0;
                    if (!WriteFile(f, chunk, got, &wr, NULL)) { ok = 0; break; }
                }
                CloseHandle(f);
            }
            InternetCloseHandle(req);
        }
        InternetCloseHandle(net);
    }
    if (ok) {
        copyW(g_updateStatus, 128,
              tr(L"تحمّل التحديث - أعد تشغيل WATTLY",
                 L"Update downloaded - restart WATTLY"));
        ShellExecuteW(NULL, L"open", dest, NULL, NULL, SW_SHOWNORMAL);
    } else
        copyW(g_updateStatus, 128,
              tr(L"فشل التحميل - جرّب مرة ثانية",
                 L"Download failed - try again"));
    if (g_hwnd) PostMessageW(g_hwnd, WM_UPDATE_DONE, 0, 0);
    return 0;
}
static void placeOverlay(void);
static void checkUpdate(void) {
    copyW(g_updateStatus, 128,
          tr(L"جارٍ التحقق...", L"Checking..."));
    HANDLE th = CreateThread(NULL, 0, updateThread, NULL, 0, NULL);
    if (th) CloseHandle(th);
}
static void showAbout(HWND hwnd) {
    MessageBoxW(hwnd,
        tr(L"WATTLY - إدارة أجهزة لاسلكية\n"
           L"النسخة " WATTLY_VERSION L"\n\n"
           L"بُني هذا البرنامج بالكامل بواسطة الذكاء الاصطناعي.\n\n"
           L"إخلاء مسؤولية: يُقدَّم البرنامج كما هو دون أي ضمان من أي نوع. "
           L"استخدامك له على مسؤوليتك الخاصة، ولا يتحمل المطوّر أي مسؤولية "
           L"عن أي ضرر أو فقدان بيانات أو مشاكل في الأجهزة قد تنتج عن "
           L"استخدامه، بما في ذلك كتابة إعدادات على ذاكرة الأجهزة.\n\n"
           L"WATTLY غير تابع ولا معتمد من Razer أو Logitech أو Microsoft "
           L"أو أي شركة أخرى، وجميع الأسماء التجارية ملك لأصحابها.\n\n"
           L"الترخيص: MIT - بياناتك محلية، بدون حساب وبدون تتبع.",
           L"WATTLY - Wireless device management\n"
           L"Version " WATTLY_VERSION L"\n\n"
           L"This program was built entirely with artificial intelligence.\n\n"
           L"Disclaimer: provided as-is without warranty of any kind. "
           L"Use at your own risk; the developer accepts no liability for "
           L"any damage, data loss, or device issues arising from its use, "
           L"including writing settings to device memory.\n\n"
           L"WATTLY is not affiliated with or endorsed by Razer, Logitech, "
           L"Microsoft, or any other company. All trademarks belong to "
           L"their owners.\n\n"
           L"License: MIT - local data, no account, no tracking."),
        L"WATTLY", MB_OK | MB_ICONINFORMATION);
}

// ---------- settings UI ----------
enum {
    ZA_NONE, ZA_CARD, ZA_BACK, ZA_GENERAL, ZA_NAME_SAVE, ZA_SHAPE, ZA_COLOR,
    ZA_DEV_THRESH_MINUS, ZA_DEV_THRESH_PLUS, ZA_DEV_ALERTS, ZA_PIN, ZA_HIDE,
    ZA_AUTOSTART, ZA_NOTIFY, ZA_THRESH_MINUS, ZA_THRESH_PLUS, ZA_FULL,
    ZA_QUIET, ZA_LANG, ZA_REFRESH_RATE, ZA_DIAG, ZA_HISTORY, ZA_HIST_DEV,
    ZA_DISCONNECT, ZA_EXPORT_CSV, ZA_EXPORT_JSON, ZA_LOGS, ZA_MOUSE,
    ZA_DPI_MINUS, ZA_DPI_PLUS, ZA_DPI_PRESET, ZA_POLLING, ZA_IDLE,
    ZA_LOWTHR_MINUS, ZA_LOWTHR_PLUS, ZA_NAV, ZA_DEVTAB, ZA_STAGE,
    ZA_STAGE_MINUS, ZA_STAGE_PLUS, ZA_BACKUP, ZA_RESTORE, ZA_UPDATE,
    ZA_STAGE_MOVE,
    ZA_ABOUT, ZA_MODE, ZA_THEME, ZA_OVERLAY, ZA_OVERLAY_POS,
    ZA_MODE_SET, ZA_OVERLAY_SHAPE, ZA_WIZ_OPT, ZA_WIZ_NEXT,
    ZA_WIZ_BACK, ZA_WIZARD, ZA_REFRESH, ZA_MOUSE_CARD
};
typedef struct { RECT r; int action; int idx; } Zone;
static Zone g_zones[64];
static int g_zoneOffX = 0, g_zoneOffY = 0;
static int g_zoneCount = 0;
static void addZone(RECT r, int action, int idx) {
    if (g_zoneCount < 64) {
        r.left += g_zoneOffX; r.right += g_zoneOffX;
        r.top += g_zoneOffY; r.bottom += g_zoneOffY;
        g_zones[g_zoneCount].r = r;
        g_zones[g_zoneCount].action = action;
        g_zones[g_zoneCount].idx = idx;
        g_zoneCount++;
    }
}
static COLORREF palette(int i) {
    static const COLORREF cols[6] = {
        RGB(94, 234, 180), RGB(52, 199, 89), RGB(255, 170, 0),
        RGB(255, 59, 48), RGB(191, 90, 242), RGB(240, 240, 240)};
    if (((i % 6) + 6) % 6 == 0) return accentColor();
    return cols[((i % 6) + 6) % 6];
}
static const WCHAR *colorName(int i) {
    static const WCHAR *ar[6] = {L"ليموني", L"أخضر", L"برتقالي",
                                 L"أحمر", L"بنفسجي", L"أبيض"};
    static const WCHAR *en[6] = {L"Lime", L"Green", L"Orange",
                                 L"Red", L"Purple", L"White"};
    return g_langAr ? ar[((i % 6) + 6) % 6] : en[((i % 6) + 6) % 6];
}
static const WCHAR *shapeName(int t) {
    switch (t) {
    case 1: return tr(L"ماوس", L"Mouse");
    case 2: return tr(L"كيبورد", L"Keyboard");
    case 3: return tr(L"سماعة", L"Headset");
    case 4: return tr(L"يد تحكم", L"Controller");
    case 5: return tr(L"صوت سلكي", L"Wired audio");
    default: return tr(L"بدون شكل", L"No shape");
    }
}

static void drawGroup(HDC mem, RECT rc, int pad, int y, const WCHAR *label) {
    UINT al = g_langAr ? (DT_RIGHT | DT_RTLREADING) : DT_LEFT;
    RECT lr = {rc.left + pad + S(4), y, rc.right - pad - S(4), y + S(28)};
    drawText(mem, label, lr, accentColor(), 12, 1, al | DT_VCENTER);
    int ly = y + S(14);
    HPEN pen = CreatePen(PS_SOLID, 1, RGB(46, 51, 62));
    HGDIOBJ op = SelectObject(mem, pen);
    if (g_langAr) { MoveToEx(mem, rc.left + pad + S(4), ly, NULL); LineTo(mem, rc.right - pad - S(150), ly); }
    else { MoveToEx(mem, rc.left + pad + S(150), ly, NULL); LineTo(mem, rc.right - pad - S(4), ly); }
    SelectObject(mem, op); DeleteObject(pen);
}
static void drawRowDesc(HDC mem, RECT rc, int pad, int y, const WCHAR *label,
                        const WCHAR *desc, const WCHAR *value, int action, int idx) {
    RECT card = {rc.left + pad, y, rc.right - pad, y + S(48)};
    fillRound(mem, card, S(14), RGB(29, 31, 36));
    UINT la = g_langAr ? (DT_RIGHT | DT_RTLREADING) : DT_LEFT;
    int vw = value ? S(118) : S(16);
    RECT lr = g_langAr ? (RECT){rc.left + pad + vw, y + S(4), rc.right - pad - S(18), y + S(25)}
                       : (RECT){rc.left + pad + S(18), y + S(4), rc.right - pad - vw, y + S(25)};
    RECT dr = lr; dr.top = y + S(24); dr.bottom = y + S(44);
    drawText(mem, label, lr, RGB(240, 240, 240), 13, 1, la | DT_VCENTER);
    if (desc) drawText(mem, desc, dr, RGB(168, 175, 188), 11, 0, la | DT_VCENTER);
    if (value) {
        int isOn = wcscmp(value, tr(L"مفعّل", L"On")) == 0;
        int isOff = wcscmp(value, tr(L"مطفأ", L"Off")) == 0;
        if (isOn || isOff) {
            RECT sw = g_langAr ? (RECT){rc.left + pad + S(18), y + S(12), rc.left + pad + S(66), y + S(36)}
                               : (RECT){rc.right - pad - S(66), y + S(12), rc.right - pad - S(18), y + S(36)};
            fillRound(mem, sw, S(12), isOn ? RGB(34, 197, 140) : RGB(70, 76, 88));
            int kx = isOn ? sw.right - S(24) : sw.left + S(4);
            if (g_langAr) kx = isOn ? sw.left + S(4) : sw.right - S(24);
            RECT knob = {kx, y + S(16), kx + S(20), y + S(32)};
            fillRound(mem, knob, S(10), RGB(245, 246, 248));
        } else {
        RECT pill = g_langAr ? (RECT){rc.left + pad + S(12), y + S(9), rc.left + pad + S(106), y + S(39)}
                             : (RECT){rc.right - pad - S(106), y + S(9), rc.right - pad - S(12), y + S(39)};
        fillRound(mem, pill, S(15), RGB(42, 47, 58));
        drawText(mem, value, pill, accentColor(), 12, 1,
                 DT_CENTER | DT_VCENTER | (g_langAr ? DT_RTLREADING : 0));
        }
    }
    if (action != ZA_NONE) addZone(card, action, idx);
}
static void drawRow(HDC mem, RECT rc, int pad, int y, const WCHAR *label,
                    const WCHAR *value, int action, int idx) {
    RECT card = {rc.left + pad, y, rc.right - pad, y + S(48)};
    fillRound(mem, card, S(14), RGB(29, 31, 36));
    UINT la = g_langAr ? (DT_RIGHT | DT_RTLREADING) : DT_LEFT;
    RECT lr = g_langAr ? (RECT){rc.left + pad + S(150), y, rc.right - pad - S(18), y + S(48)}
                       : (RECT){rc.left + pad + S(18), y, rc.right - pad - S(150), y + S(48)};
    drawText(mem, label, lr, RGB(240, 240, 240), 13, 0, la | DT_VCENTER);
    if (value) {
        int pw = S(138);
        if ((int)wcslen(value) > 14) pw = S(300);
        RECT pill = g_langAr ? (RECT){rc.left + pad + S(12), y + S(9), rc.left + pad + S(12) + pw, y + S(39)}
                             : (RECT){rc.right - pad - S(12) - pw, y + S(9), rc.right - pad - S(12), y + S(39)};
        fillRound(mem, pill, S(15), RGB(42, 47, 58));
        drawText(mem, value, pill, accentColor(), 12, 1,
                 DT_CENTER | DT_VCENTER | (g_langAr ? DT_RTLREADING : 0));
    }
    if (action != ZA_NONE) addZone(card, action, idx);
}
static void drawStepRow(HDC mem, RECT rc, int pad, int y, const WCHAR *label,
                        const WCHAR *value, int minusA, int plusA) {
    RECT card = {rc.left + pad, y, rc.right - pad, y + S(48)};
    fillRound(mem, card, S(14), RGB(29, 31, 36));
    UINT la = g_langAr ? (DT_RIGHT | DT_RTLREADING) : DT_LEFT;
    RECT lr = {rc.left + pad + S(18), y, rc.right - pad - S(18), y + S(48)};
    drawText(mem, label, lr, RGB(240, 240, 240), 13, 0, la | DT_VCENTER);
    int bw = S(38);
    RECT minus, plus, vr;
    if (g_langAr) {
        minus = (RECT){rc.left + pad + S(10), y + S(6), rc.left + pad + S(10) + bw, y + S(42)};
        vr = (RECT){minus.right, y, minus.right + S(86), y + S(48)};
        plus = (RECT){vr.right, y + S(6), vr.right + bw, y + S(42)};
    } else {
        plus = (RECT){rc.right - pad - S(10) - bw, y + S(6),
                      rc.right - pad - S(10), y + S(42)};
        vr = (RECT){plus.left - S(86), y, plus.left, y + S(48)};
        minus = (RECT){vr.left - bw, y + S(6), vr.left, y + S(42)};
    }
    fillRound(mem, minus, S(8), RGB(46, 51, 62));
    fillRound(mem, plus, S(8), RGB(46, 51, 62));
    drawText(mem, L"-", minus, RGB(255, 255, 255), 16, 1,
             DT_CENTER | DT_VCENTER);
    drawText(mem, L"+", plus, RGB(255, 255, 255), 16, 1,
             DT_CENTER | DT_VCENTER);
    drawText(mem, value, vr, accentColor(), 13, 1,
             DT_CENTER | DT_VCENTER | (g_langAr ? DT_RTLREADING : 0));
    addZone(minus, minusA, 0);
    addZone(plus, plusA, 0);
}
static const WCHAR *onOff(int on) {
    return on ? tr(L"مفعّل", L"On") : tr(L"مطفأ", L"Off");
}
static void cardBg(HDC mem, RECT r);
static void drawBar(HDC mem, RECT bar, int percent);
#define COL_MUTED_FWD RGB(164, 171, 182)
static void paintSettings(HDC mem, RECT rc, int pad) {
    // header: back + title
    RECT back = g_langAr ? (RECT){rc.right - pad - S(86), S(14),
                                  rc.right - pad, S(50)}
                         : (RECT){pad, S(14), pad + S(86), S(50)};
    fillRound(mem, back, S(8), RGB(42, 47, 58));
    drawText(mem, tr(L"رجوع", L"Back"), back, RGB(240, 240, 240), 13, 1,
             DT_CENTER | DT_VCENTER | (g_langAr ? DT_RTLREADING : 0));
    addZone(back, ZA_BACK, 0);
    RECT title = {pad, S(14), rc.right - pad, S(50)};
    const WCHAR *t = tr(L"الإعدادات", L"Settings");
    if (g_view == 2 && g_sel >= 0 && g_sel < g_count)
        t = g_dev[g_sel].displayName;
    (void)t; (void)title;
    int y = S(60);
    WCHAR val[96];
    if (g_view == 2 && g_sel >= 0 && g_sel < g_count) {
        Device *d = &g_dev[g_sel];
        // hero: big product image, name, connection, battery ring
        RECT hero = {pad, y, rc.right - pad, y + S(132)};
        fillRound(mem, hero, S(16), RGB(29, 31, 36));
        drawShapeBig(mem, g_langAr ? hero.right - S(76) : hero.left + S(76),
                     y + S(66), effType(d));
        drawRing(mem, g_langAr ? hero.left + S(64) : hero.right - S(64),
                 y + S(66), S(44),
                 (int)(g_dispPct[g_sel] + 0.5f));
        UINT halign = g_langAr ? (DT_RIGHT | DT_RTLREADING) : DT_LEFT;
        RECT hnr = g_langAr
            ? (RECT){hero.left + S(130), y + S(24), hero.right - S(150),
                     y + S(62)}
            : (RECT){hero.left + S(150), y + S(24), hero.right - S(130),
                     y + S(62)};
        drawText(mem, d->displayName, hnr, RGB(234, 232, 224), 20, 1,
                 halign | DT_VCENTER);
        RECT hmr = hnr; hmr.top = y + S(64); hmr.bottom = y + S(96);
        WCHAR hmeta[192];
        _snwprintf(hmeta, 192, L"%s - %s", connectionText(d),
                   d->connected == 0 ? tr(L"غير متصل", L"Disconnected")
                   : d->charging == 1 ? tr(L"يشحن", L"Charging")
                                      : tr(L"متصل", L"Connected"));
        drawText(mem, hmeta, hmr, RGB(168, 175, 188), 13, 0,
                 halign | DT_VCENTER);
        y += S(148);
        // tabs: Control / Settings / Technical (official apps pattern)
        static const WCHAR *tabsAr[3] = {L"التحكم", L"الإعدادات", L"تقني"};
        static const WCHAR *tabsEn[3] = {L"Control", L"Settings",
                                         L"Technical"};
        RECT seg = {pad, y - S(6), rc.right - pad, y + S(50)};
        fillRound(mem, seg, S(16), RGB(22, 25, 32));
        int tabW = (rc.right - pad * 2 - 2 * S(10)) / 3;
        for (int i = 0; i < 3; i++) {
            int x = g_langAr
                ? rc.right - pad - tabW - i * (tabW + S(10))
                : pad + i * (tabW + S(10));
            RECT tab = {x, y, x + tabW, y + S(44)};
            int active = g_devTab == i;
            fillRound(mem, tab, S(10),
                      active ? accentColor() : RGB(29, 31, 36));
            drawText(mem, g_langAr ? tabsAr[i] : tabsEn[i], tab,
                     active ? RGB(0, 0, 0) : RGB(220, 220, 220), 14, active,
                     DT_CENTER | DT_VCENTER |
                         (g_langAr ? DT_RTLREADING : 0));
            addZone(tab, ZA_DEVTAB, i);
        }
        y += S(60);
        if (g_devTab == 0 && (d->protocol == 1 || d->protocol == 2)) {
            RECT ctl = {pad, y, rc.right - pad, y + S(60)};
            fillRound(mem, ctl, S(12), accentColor());
            drawText(mem,
                     tr(L"تحكم الماوس: السرعة DPI ومعدل الاستجابة والطاقة",
                        L"Mouse control: DPI speed, polling, power"),
                     ctl, RGB(0, 0, 0), 15, 1,
                     DT_CENTER | DT_VCENTER |
                         (g_langAr ? DT_RTLREADING : 0));
            addZone(ctl, ZA_MOUSE, 0);
            y += S(74);
            WCHAR sum[192];
            if (d->dpi > 0)
                _snwprintf(sum, 192,
                           tr(L"DPI الحالي %d - الاستجابة %dHz",
                              L"Current DPI %d - polling %dHz"),
                           d->dpi, d->polling);
            else
                copyW(sum, 192,
                      tr(L"افتح التحكم لقراءة قيم الماوس الحالية",
                         L"Open control to read current mouse values"));
            drawRow(mem, rc, pad, y, tr(L"الأداء", L"Performance"), sum,
                    ZA_MOUSE, 0);
            y += S(56);
            drawRow(mem, rc, pad, y, tr(L"حالة الدعم", L"Capability"),
                    capabilityText(d), ZA_NONE, 0);
            y += S(70);
            // summary bento: battery / connection / alerts
            {
                int bw = (rc.right - pad * 2 - S(24)) / 3;
                const WCHAR *titles[3] = {tr(L"البطارية", L"Battery"),
                    tr(L"الاتصال", L"Connection"),
                    tr(L"التنبيه", L"Alert level")};
                WCHAR vals[3][96];
                if (d->percent >= 0)
                    _snwprintf(vals[0], 96, L"%d%%", d->percent);
                else
                    copyW(vals[0], 96, tr(L"غير معروضة", L"Not reported"));
                _snwprintf(vals[1], 96, L"%s", connectionText(d));
                _snwprintf(vals[2], 96, tr(L"عند %d%%", L"At %d%%"),
                           effThreshold(d));
                for (int i = 0; i < 3; i++) {
                    int x = g_langAr ? rc.right - pad - bw - i * (bw + S(12))
                                     : pad + i * (bw + S(12));
                    RECT c = {x, y, x + bw, y + S(118)};
                    cardBg(mem, c);
                    RECT t = {c.left + S(16), c.top + S(12),
                              c.right - S(16), c.top + S(38)};
                    drawText(mem, titles[i], t, RGB(164,171,182), 12, 1,
                             (g_langAr ? (DT_RIGHT | DT_RTLREADING) : DT_LEFT) | DT_VCENTER);
                    RECT v = {c.left + S(16), c.top + S(42),
                               c.right - S(16), c.top + S(82)};
                    drawText(mem, vals[i], v, RGB(242,244,246), i == 0 ? 24 : 14, 1,
                             (g_langAr ? (DT_RIGHT | DT_RTLREADING) : DT_LEFT) | DT_VCENTER);
                    if (i == 0) {
                        RECT bar = {c.left + S(16), c.bottom - S(26),
                                    c.right - S(16), c.bottom - S(18)};
                        drawBar(mem, bar, d->percent);
                    }
                }
                y += S(132);
            }
        } else if (g_devTab == 0) {
            drawRow(mem, rc, pad, y,
                    tr(L"هذا الجهاز يعرض البطارية فقط",
                       L"This device reports battery only"),
                    NULL, ZA_NONE, 0);
            y += S(56);
        }
        if (g_devTab == 1) {
        // name row: edit control sits on top, save button beside it
        RECT card = {rc.left + pad, y, rc.right - pad, y + S(48)};
        fillRound(mem, card, S(10), RGB(29, 31, 36));
        RECT save = g_langAr ? (RECT){pad + S(10), y + S(6), pad + S(86),
                                      y + S(42)}
                             : (RECT){rc.right - pad - S(86), y + S(6),
                                      rc.right - pad - S(10), y + S(42)};
        fillRound(mem, save, S(8), accentColor());
        drawText(mem, tr(L"حفظ الاسم", L"Save name"), save, RGB(0, 0, 0), 12,
                 1, DT_CENTER | DT_VCENTER | (g_langAr ? DT_RTLREADING : 0));
        addZone(save, ZA_NAME_SAVE, 0);
        y += S(56);
        _snwprintf(val, 96, L"%s%s", shapeName(effType(d)),
                   d->shapeOverride < 0 ? tr(L" (تلقائي)", L" (auto)") : L"");
        drawRow(mem, rc, pad, y, tr(L"شكل الجهاز", L"Device shape"), val,
                ZA_SHAPE, 0);
        // shape preview in its color
        if (effType(d) != 0)
            drawShape(mem, g_langAr ? pad + S(118) : rc.right - pad - S(118),
                      y + S(24), effType(d), palette(d->colorIdx));
        y += S(56);
        drawRow(mem, rc, pad, y, tr(L"لون الشكل", L"Shape color"),
                colorName(d->colorIdx), ZA_COLOR, 0);
        RECT sw = g_langAr ? (RECT){pad + S(96), y + S(15), pad + S(120),
                                    y + S(33)}
                           : (RECT){rc.right - pad - S(120), y + S(15),
                                    rc.right - pad - S(96), y + S(33)};
        fillRound(mem, sw, S(5), palette(d->colorIdx));
        y += S(56);
        if (d->threshold < 0)
            _snwprintf(val, 96, tr(L"عام (%d%%)", L"Global (%d%%)"),
                       g_threshold);
        else
            _snwprintf(val, 96, L"%d%%", d->threshold);
        drawStepRow(mem, rc, pad, y,
                    tr(L"حد تنبيه هذا الجهاز", L"This device alert level"),
                    val, ZA_DEV_THRESH_MINUS, ZA_DEV_THRESH_PLUS);
        y += S(56);
        drawRow(mem, rc, pad, y, tr(L"تنبيهات هذا الجهاز", L"Device alerts"),
                onOff(!d->alertOff), ZA_DEV_ALERTS, 0);
        y += S(56);
        drawRow(mem, rc, pad, y,
                tr(L"تثبيت نسبته في الشريط", L"Pin its level in tray"),
                onOff(d->pinned), ZA_PIN, 0);
        y += S(56);
        drawRow(mem, rc, pad, y, tr(L"إخفاء الجهاز", L"Hide device"),
                onOff(d->hidden), ZA_HIDE, 0);
        y += S(56);
        }
        if (g_devTab == 2) {
            WCHAR idv[96];
            _snwprintf(idv, 96, L"%s", connectionText(d));
            drawRow(mem, rc, pad, y, tr(L"الاتصال", L"Connection"), idv,
                    ZA_NONE, 0);
            y += S(56);
            drawRow(mem, rc, pad, y, tr(L"مصدر القراءة", L"Read source"),
                    sourceText(d->source), ZA_NONE, 0);
            y += S(56);
        }
        if (g_devTab == 2 && d->pid[0]) {
            WCHAR idv[64];
            _snwprintf(idv, 64, L"VID %04X - PID %s", d->vid, d->pid);
            drawRow(mem, rc, pad, y, tr(L"معرّف USB", L"USB ID"), idv,
                    ZA_NONE, 0);
            y += S(56);
            drawRow(mem, rc, pad, y, tr(L"حالة الدعم", L"Capability"),
                    capabilityText(d), ZA_NONE, 0);
            y += S(56);
        }
        y += S(8);
        RECT hint = {pad, y, rc.right - pad, y + S(40)};
        drawText(mem,
                 tr(L"اضغط أي سطر لتغييره، وكل شيء ينحفظ تلقائيًا.",
                    L"Tap a row to change it; everything saves automatically."),
                 hint, RGB(168, 175, 188), 11, 0,
                 (g_langAr ? (DT_RIGHT | DT_RTLREADING) : DT_LEFT) |
                     DT_WORDBREAK);
    } else {
        // grouped two-column settings: every option visible, none clipped
        int colW = (rc.right - pad * 2 - S(16)) / 2;
        int colAx = g_langAr ? rc.right - pad - colW : pad;
        int colBx = g_langAr ? pad : pad + colW + S(16);
        RECT colA = {colAx, 0, colAx + colW, rc.bottom};
        RECT colB = {colBx, 0, colBx + colW, rc.bottom};
        int ya = y, yb = y;
        drawGroup(mem, colA, 0, ya, tr(L"الأساسيات والتنبيهات", L"Basics and alerts")); ya += S(30);
        drawRowDesc(mem, colA, 0, ya, tr(L"التشغيل مع ويندوز", L"Start with Windows"),
                    tr(L"يفتح وحده عند تشغيل الجهاز", L"Opens by itself at boot"),
                    onOff(autostartEnabled()), ZA_AUTOSTART, 0); ya += S(50);
        drawRowDesc(mem, colA, 0, ya, tr(L"التنبيهات", L"Alerts"),
                    tr(L"ينبهك قبل ما تخلص البطارية", L"Warns before a battery dies"),
                    onOff(g_notifyEnabled), ZA_NOTIFY, 0); ya += S(50);
        _snwprintf(val, 96, L"%d%%", g_threshold);
        drawStepRow(mem, colA, 0, ya, tr(L"حد التنبيه العام", L"Global alert level"), val,
                    ZA_THRESH_MINUS, ZA_THRESH_PLUS); ya += S(50);
        drawRowDesc(mem, colA, 0, ya, tr(L"تنبيه اكتمال الشحن", L"Fully-charged alert"),
                    tr(L"يعلمك إذا امتلأت البطارية", L"Tells you when charging is done"),
                    onOff(g_fullNotify), ZA_FULL, 0); ya += S(50);
        drawRowDesc(mem, colA, 0, ya, tr(L"تنبيه انقطاع الاتصال", L"Disconnect alert"),
                    tr(L"إذا فصل جهاز فجأة", L"If a device drops suddenly"),
                    onOff(g_disconnectNotify), ZA_DISCONNECT, 0); ya += S(50);
        drawRowDesc(mem, colA, 0, ya, tr(L"الهدوء أثناء اللعب", L"Quiet in fullscreen"),
                    tr(L"بدون إزعاج داخل اللعبة", L"No interruptions in game"),
                    onOff(g_quietFs), ZA_QUIET, 0); ya += S(58);
        drawGroup(mem, colA, 0, ya, tr(L"بياناتك", L"Your data")); ya += S(30);
        drawRowDesc(mem, colA, 0, ya, tr(L"تصدير السجل CSV", L"Export history CSV"),
                    tr(L"ملف يفتح في إكسل", L"Opens in Excel"),
                    tr(L"تصدير", L"Export"), ZA_EXPORT_CSV, 0); ya += S(50);
        drawRowDesc(mem, colA, 0, ya, tr(L"تصدير السجل JSON", L"Export history JSON"),
                    tr(L"للمطورين والنسخ الاحتياطي", L"For developers and backup"),
                    tr(L"تصدير", L"Export"), ZA_EXPORT_JSON, 0); ya += S(50);
        drawRowDesc(mem, colA, 0, ya, tr(L"سجل الأحداث", L"Event logs"),
                    tr(L"وش صار ومتى", L"What happened and when"),
                    tr(L"فتح", L"Open"), ZA_LOGS, 0); ya += S(50);
        drawRowDesc(mem, colA, 0, ya, tr(L"تقرير تشخيص", L"Diagnostic report"),
                    tr(L"يساعدنا نصلح أي مشكلة", L"Helps us fix any problem"),
                    tr(L"حفظ", L"Save"), ZA_DIAG, 0); ya += S(50);
        drawGroup(mem, colB, 0, yb, tr(L"المظهر والتجربة", L"Look and feel")); yb += S(30);
        drawRowDesc(mem, colB, 0, yb, tr(L"وضع الاستخدام", L"Mode"),
                    tr(L"بسيط أو متوسط أو معقد", L"Simple, medium or advanced"),
                    g_mode == 0 ? tr(L"بسيط", L"Simple") : g_mode == 1 ? tr(L"متوسط", L"Medium") : tr(L"معقد", L"Advanced"),
                    ZA_MODE, 0); yb += S(50);
        drawRowDesc(mem, colB, 0, yb, tr(L"لون الواجهة", L"Accent color"),
                    tr(L"لون التمييز في البرنامج", L"The highlight color"),
                    g_theme == 0 ? tr(L"ليموني", L"Lime") : g_theme == 1 ? tr(L"أزرق", L"Blue") : g_theme == 2 ? tr(L"بنفسجي", L"Violet") : tr(L"كهرماني", L"Amber"),
                    ZA_THEME, 0); yb += S(50);
        drawRowDesc(mem, colB, 0, yb, tr(L"نسبة البطارية على الشاشة", L"On-screen battery"),
                    tr(L"تظهر وتختفي وحدها", L"Shows briefly, then hides"),
                    onOff(g_overlayOn), ZA_OVERLAY, 0); yb += S(50);
        drawRowDesc(mem, colB, 0, yb, tr(L"مكان النسبة", L"On-screen position"),
                    tr(L"أي زاوية تفضلها", L"Pick your corner"),
                    g_overlayPos == 0 ? tr(L"فوق يسار", L"Top left") : g_overlayPos == 1 ? tr(L"فوق يمين", L"Top right") : g_overlayPos == 2 ? tr(L"تحت يسار", L"Bottom left") : tr(L"تحت يمين", L"Bottom right"),
                    ZA_OVERLAY_POS, 0); yb += S(50);
        drawRowDesc(mem, colB, 0, yb, tr(L"شكل النسبة", L"On-screen shape"),
                    tr(L"حلقة أو حبة أو شريط أو رقم", L"Ring, pill, bar or number"),
                    g_overlayShape == 0 ? tr(L"حلقة", L"Ring") : g_overlayShape == 1 ? tr(L"حبة", L"Pill") : g_overlayShape == 2 ? tr(L"شريط", L"Bar") : tr(L"رقم فقط", L"Number only"),
                    ZA_OVERLAY_SHAPE, 0); yb += S(58);
        drawGroup(mem, colB, 0, yb, tr(L"اللغة والفحص", L"Language and checks")); yb += S(30);
        drawRowDesc(mem, colB, 0, yb, tr(L"اللغة", L"Language"),
                    tr(L"عربي أو إنجليزي أو تلقائي", L"Arabic, English or auto"),
                    g_langSetting == 0 ? tr(L"تلقائي", L"Auto") : g_langSetting == 1 ? L"العربية" : L"English",
                    ZA_LANG, 0); yb += S(50);
        _snwprintf(val, 96, L"%s", g_refreshSec == 30 ? tr(L"30 ثانية", L"30 sec") : g_refreshSec == 60 ? tr(L"دقيقة", L"1 min") : g_refreshSec == 120 ? tr(L"دقيقتين", L"2 min") : tr(L"5 دقائق", L"5 min"));
        drawRowDesc(mem, colB, 0, yb, tr(L"سرعة الفحص", L"Check interval"),
                    tr(L"كم مرة يقرأ البطاريات", L"How often batteries are read"),
                    val, ZA_REFRESH_RATE, 0); yb += S(58);
        drawGroup(mem, colB, 0, yb, tr(L"التحديث", L"Updates")); yb += S(30);
        drawRowDesc(mem, colB, 0, yb, tr(L"التحديث التلقائي", L"Auto-update"),
                    tr(L"من GitHub بضغطة وحدة", L"From GitHub, one tap"),
                    g_updateStatus[0] ? g_updateStatus : tr(L"تحقق الآن", L"Check now"),
                    ZA_UPDATE, 0); yb += S(50);
        drawRowDesc(mem, colB, 0, yb, tr(L"إعادة تخصيص التجربة", L"Redo personalization"),
                    tr(L"نفس أسئلة أول تشغيل", L"The first-run questions again"),
                    tr(L"ابدأ", L"Start"), ZA_WIZARD, 0); yb += S(50);
        drawRowDesc(mem, colB, 0, yb, tr(L"عن WATTLY", L"About WATTLY"),
                    tr(L"الإصدار وإخلاء المسؤولية", L"Version and disclaimer"),
                    WATTLY_VERSION, ZA_ABOUT, 0); yb += S(50);
        y = ya > yb ? ya : yb;
        int anyHidden = 0;
        for (int i = 0; i < g_count; i++) if (g_dev[i].hidden) anyHidden = 1;
        if (anyHidden) {
            RECT h = {pad, y, rc.right - pad, y + S(26)};
            drawText(mem, tr(L"أجهزة مخفية (اضغط لإعداداتها)",
                             L"Hidden devices (tap for settings)"),
                     h, RGB(168, 175, 188), 12, 1,
                     (g_langAr ? (DT_RIGHT | DT_RTLREADING) : DT_LEFT) |
                         DT_VCENTER);
            y += S(30);
            for (int i = 0; i < g_count; i++) {
                if (!g_dev[i].hidden) continue;
                drawRow(mem, rc, pad, y, g_dev[i].displayName,
                        tr(L"مخفي", L"Hidden"), ZA_CARD, i);
                y += S(56);
            }
        }
    }
}
static void setView(int view, int sel) {
    if (view != g_view) { g_slide = 1.0f; g_slideVel = 0; }
    g_view = view;
    startAnim();
    g_sel = sel;
    if (g_editName) { DestroyWindow(g_editName); g_editName = NULL; }
    resizeWindow();
    if (view == 2 && g_devTab == 1 && sel >= 0 && sel < g_count && g_hwnd) {
        RECT rc; GetClientRect(g_hwnd, &rc);
        int pad = S(18);
        int sideW = S(202), stripH = S(54);
        int bodyLeft = g_langAr ? 0 : sideW;
        int bodyW = rc.right - sideW;
        int innerW = bodyW > S(980) ? S(980) : bodyW;
        int innerLeft = bodyLeft + (bodyW - innerW) / 2;
        int y = stripH + S(60) + S(148) + S(60);
        int x = innerLeft + (g_langAr ? pad + S(96) : pad + S(16));
        int w = innerW - pad * 2 - S(112);
        if (w < S(80)) w = S(80);
        g_editName = CreateWindowExW(
            0, L"EDIT", g_dev[sel].displayName,
            WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL |
                (g_langAr ? ES_RIGHT : ES_LEFT),
            x, y + S(9), w, S(30), g_hwnd, NULL, g_inst, NULL);
        HFONT f = makeFont(13, 0);
        SendMessageW(g_editName, WM_SETFONT, (WPARAM)f, TRUE);
    }
    InvalidateRect(g_hwnd, NULL, FALSE);
}

static int g_histSel = 0;
static void paintHeader(HDC mem, RECT rc, int pad, const WCHAR *title) {
    RECT back = g_langAr ? (RECT){rc.right - pad - S(86), S(14),
                                  rc.right - pad, S(50)}
                         : (RECT){pad, S(14), pad + S(86), S(50)};
    fillRound(mem, back, S(8), RGB(42, 47, 58));
    drawText(mem, tr(L"رجوع", L"Back"), back, RGB(240, 240, 240), 13, 1,
             DT_CENTER | DT_VCENTER | (g_langAr ? DT_RTLREADING : 0));
    addZone(back, ZA_BACK, 0);
    (void)title;
}
static void paintHistory(HDC mem, RECT rc, int pad) {
    paintHeader(mem, rc, pad, tr(L"سجل البطارية", L"Battery history"));
    int vis[MAX_DEVICES], nv = 0;
    for (int i = 0; i < g_count; i++)
        if (!g_dev[i].hidden) vis[nv++] = i;
    int y = S(66);
    if (nv == 0) {
        drawRow(mem, rc, pad, y, tr(L"لا أجهزة ظاهرة", L"No visible devices"),
                NULL, ZA_NONE, 0);
        return;
    }
    if (g_histSel >= nv) g_histSel = 0;
    Device *d = &g_dev[vis[g_histSel]];
    drawRow(mem, rc, pad, y, d->displayName,
            tr(L"اضغط للتبديل", L"Tap to switch"), ZA_HIST_DEV, 0);
    y += S(64);
    // load last 24h points for this device
    static long long ptsT[1024];
    static int ptsP[1024];
    int np = 0;
    WCHAR path[MAX_PATH]; historyPath(path, MAX_PATH);
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL,
                           OPEN_EXISTING, 0, NULL);
    if (f != INVALID_HANDLE_VALUE) {
        DWORD size = GetFileSize(f, NULL);
        if (size > 0 && size <= 16 * 1024 * 1024) {
            char *buf = (char *)malloc(size + 1);
            DWORD rd = 0;
            ReadFile(f, buf, size, &rd, NULL);
            buf[rd] = 0;
            char want[256] = "";
            WideCharToMultiByte(CP_UTF8, 0, d->name, -1, want, sizeof(want),
                                NULL, NULL);
            long long since = (long long)time(NULL) - 24 * 3600;
            char *save = NULL;
            for (char *line = strtok_s(buf, "\r\n", &save); line;
                 line = strtok_s(NULL, "\r\n", &save)) {
                long long ts; char name[256]; int pct, chg, conn;
                if (sscanf(line, "%lld,%255[^,],%d,%d,%d", &ts, name, &pct,
                           &chg, &conn) != 5)
                    continue;
                if (ts < since || strcmp(name, want) != 0) continue;
                if (np == 1024) {
                    memmove(ptsT, ptsT + 1, sizeof(ptsT[0]) * 1023);
                    memmove(ptsP, ptsP + 1, sizeof(ptsP[0]) * 1023);
                    np = 1023;
                }
                ptsT[np] = ts; ptsP[np] = pct; np++;
            }
            free(buf);
        }
        CloseHandle(f);
    }
    RECT chart = {pad, y, rc.right - pad, y + S(220)};
    fillRound(mem, chart, S(12), RGB(29, 31, 36));
    int gx0 = chart.left + S(34), gx1 = chart.right - S(16);
    int gy0 = chart.top + S(16), gy1 = chart.bottom - S(30);
    HPEN grid = CreatePen(PS_SOLID, 1, RGB(70, 70, 70));
    HGDIOBJ op = SelectObject(mem, grid);
    const int levels[3] = {100, 50, 0};
    for (int i = 0; i < 3; i++) {
        int gy = gy1 - (gy1 - gy0) * levels[i] / 100;
        MoveToEx(mem, gx0, gy, NULL); LineTo(mem, gx1, gy);
        WCHAR lab[8]; _snwprintf(lab, 8, L"%d", levels[i]);
        RECT lr = {chart.left + S(4), gy - S(9), gx0 - S(4), gy + S(9)};
        drawText(mem, lab, lr, RGB(150, 150, 150), 10, 0,
                 DT_RIGHT | DT_VCENTER);
    }
    SelectObject(mem, op); DeleteObject(grid);
    RECT xl = {gx0, gy1 + S(4), gx1, chart.bottom - S(4)};
    drawText(mem, tr(L"قبل 24 ساعة", L"24h ago"), xl, RGB(150, 150, 150),
             10, 0, (g_langAr ? DT_RIGHT : DT_LEFT) | DT_VCENTER);
    drawText(mem, tr(L"الآن", L"Now"), xl, RGB(150, 150, 150), 10, 0,
             (g_langAr ? DT_LEFT : DT_RIGHT) | DT_VCENTER);
    if (np >= 2) {
        long long t0 = (long long)time(NULL) - 24 * 3600;
        HPEN linePen = CreatePen(PS_SOLID, S(2), accentColor());
        op = SelectObject(mem, linePen);
        for (int i = 0; i < np; i++) {
            int x = gx0 + (int)((ptsT[i] - t0) * (gx1 - gx0) / (24 * 3600));
            if (x < gx0) x = gx0;
            if (x > gx1) x = gx1;
            int yy = gy1 - (gy1 - gy0) * ptsP[i] / 100;
            if (i == 0) MoveToEx(mem, x, yy, NULL);
            else LineTo(mem, x, yy);
        }
        SelectObject(mem, op); DeleteObject(linePen);
    } else {
        RECT er = {gx0, gy0, gx1, gy1};
        drawText(mem,
                 tr(L"السجل يتبنى مع الوقت، ارجع بعد شوي",
                    L"History builds over time, check back soon"),
                 er, RGB(168, 175, 188), 12, 0,
                 DT_CENTER | DT_VCENTER | (g_langAr ? DT_RTLREADING : 0));
    }
    y += S(236);
    int mn = 100, mx = 0;
    for (int i = 0; i < np; i++) {
        if (ptsP[i] < mn) mn = ptsP[i];
        if (ptsP[i] > mx) mx = ptsP[i];
    }
    WCHAR stats[160];
    if (np > 0)
        _snwprintf(stats, 160,
                   tr(L"الآن %d%% - الأدنى %d%% - الأعلى %d%% - %d عينة",
                      L"Now %d%% - Low %d%% - High %d%% - %d samples"),
                   d->percent, mn, mx, np);
    else
        _snwprintf(stats, 160, tr(L"الآن %d%%", L"Now %d%%"), d->percent);
    drawRow(mem, rc, pad, y, tr(L"آخر 24 ساعة", L"Last 24 hours"), stats,
            ZA_NONE, 0);
}
static void paintLogs(HDC mem, RECT rc, int pad) {
    paintHeader(mem, rc, pad, tr(L"السجل", L"Logs"));
    int y = S(66);
    if (g_logCount == 0) {
        drawRow(mem, rc, pad, y, tr(L"لا أحداث بعد", L"No events yet"),
                NULL, ZA_NONE, 0);
        return;
    }
    int start = g_logCount > 12 ? g_logCount - 12 : 0;
    for (int i = g_logCount - 1; i >= start; i--) {
        drawRow(mem, rc, pad, y, g_log[i], NULL, ZA_NONE, 0);
        y += S(56);
    }
}

static void drawChip(HDC mem, RECT r, const WCHAR *label, int active,
                     int action, int idx) {
    fillRound(mem, r, S(9), active ? accentColor() : RGB(42, 47, 58));
    drawText(mem, label, r, active ? RGB(0, 0, 0) : RGB(230, 230, 230), 13,
             active, DT_CENTER | DT_VCENTER);
    addZone(r, action, idx);
}
static void paintMouse(HDC mem, RECT rc, int pad) {
    Device *d = (g_sel >= 0 && g_sel < g_count) ? &g_dev[g_sel] : NULL;
    paintHeader(mem, rc, pad,
                d ? d->displayName : tr(L"تحكم الماوس", L"Mouse control"));
    if (!d) {
        drawRow(mem, rc, pad, S(78),
                tr(L"وصّل ماوس Razer أو Logitech مدعوم عشان يظهر هنا",
                   L"Connect a supported Razer or Logitech mouse"),
                NULL, ZA_NONE, 0);
        return;
    }
    int y = S(72);
    // DPI hero card with slider
    RECT card = {pad, y, rc.right - pad, y + S(226)};
    fillRound(mem, card, S(16), RGB(29, 31, 36));
    RECT lab = {card.left + S(24), y + S(18), card.right - S(24),
                y + S(48)};
    drawText(mem, L"DPI", lab, RGB(168, 175, 188), 14, 1,
             (g_langAr ? DT_RIGHT : DT_LEFT) | DT_VCENTER);
    WCHAR big[32];
    if (d->dpi > 0) _snwprintf(big, 32, L"%d", d->dpi);
    else copyW(big, 32, L"-");
    RECT bigR = {card.left + S(24), y + S(44), card.right - S(24),
                 y + S(104)};
    drawText(mem, big, bigR, RGB(255, 255, 255), 40, 1,
             (g_langAr ? DT_RIGHT : DT_LEFT) | DT_VCENTER);
    // slider 100..6400
    RECT track = {card.left + S(28), y + S(128), card.right - S(28),
                  y + S(140)};
    fillRound(mem, track, S(6), RGB(46, 51, 62));
    int dpi = d->dpi > 0 ? d->dpi : 800;
    if (dpi > 6400) dpi = 6400;
    int knobX = track.left + (track.right - track.left) * (dpi - 100) / 6300;
    RECT filled = track;
    filled.right = knobX; // numeric scale is LTR in both languages
    fillRound(mem, filled, S(6), accentColor());
    int kx = knobX;
    HBRUSH kb = CreateSolidBrush(RGB(255, 255, 255));
    HGDIOBJ ob2 = SelectObject(mem, kb);
    Ellipse(mem, kx - S(13), y + S(121), kx + S(13), y + S(147));
    SelectObject(mem, ob2); DeleteObject(kb);
    g_dpiSlider = track;
    g_dpiSlider.left += g_zoneOffX; g_dpiSlider.right += g_zoneOffX;
    g_dpiSlider.top += g_zoneOffY; g_dpiSlider.bottom += g_zoneOffY;
    g_dpiSlider.top -= S(10); g_dpiSlider.bottom += S(10);
    // editable DPI stages (official-apps pattern)
    RECT slab = {card.left + S(24), y + S(162), card.right - S(24),
                 y + S(184)};
    drawText(mem, tr(L"مراحل DPI - زر التبديل تحت الماوس يتنقل بينها",
                     L"DPI stages - the underside button cycles them"),
             slab, RGB(168, 175, 188), 12, 0,
             (g_langAr ? (DT_RIGHT | DT_RTLREADING) : DT_LEFT) | DT_VCENTER);
    int chipW = (card.right - card.left - S(48) - 4 * S(10)) / 5;
    for (int i = 0; i < 5; i++) {
        int x = g_langAr
            ? card.right - S(24) - chipW - i * (chipW + S(10))
            : card.left + S(24) + i * (chipW + S(10));
        RECT chip = {x, y + S(186), x + chipW, y + S(216)};
        WCHAR t[16]; _snwprintf(t, 16, L"%d", d->stages[i]);
        drawChip(mem, chip, t, d->dpi == d->stages[i], ZA_STAGE, i);
    }
    y += S(242);
    // edit selected stage value (saved locally, applied on tap)
    WCHAR sv[64], slab2[96];
    _snwprintf(sv, 64, L"%d", d->stages[g_stageSel]);
    _snwprintf(slab2, 96, tr(L"تعديل المرحلة %d", L"Edit stage %d"),
               g_stageSel + 1);
    drawStepRow(mem, rc, pad, y, slab2, sv,
                ZA_STAGE_MINUS, ZA_STAGE_PLUS);
    {   // reorder selected stage earlier/later in the cycle
        RECT mv1 = g_langAr ? (RECT){rc.right - pad - S(300), y + S(8),
                                     rc.right - pad - S(238), y + S(40)}
                            : (RECT){pad + S(238), y + S(8),
                                     pad + S(300), y + S(40)};
        RECT mv2 = g_langAr ? (RECT){rc.right - pad - S(232), y + S(8),
                                     rc.right - pad - S(170), y + S(40)}
                            : (RECT){pad + S(170), y + S(8),
                                     pad + S(232), y + S(40)};
        drawChip(mem, mv1, tr(L"قبل", L"Earlier"), 0, ZA_STAGE_MOVE, -1);
        drawChip(mem, mv2, tr(L"بعد", L"Later"), 0, ZA_STAGE_MOVE, 1);
    }
    y += S(56);
    if (d->protocol == 2) {
        drawRow(mem, rc, pad, y,
                tr(L"Logitech HID++: تحكم DPI فقط حاليًا",
                   L"Logitech HID++: DPI control only for now"),
                tr(L"أغلق G HUB قبل التعديل، وكل تغيير يُؤكد بإعادة القراءة",
                   L"Close G HUB first; writes are verified by read-back"),
                ZA_NONE, 0);
        y += S(70);
        RECT st2 = {pad, y, rc.right - pad, y + S(34)};
        drawText(mem, g_mouseStatus, st2, accentColor(), 13, 0,
                 (g_langAr ? (DT_RIGHT | DT_RTLREADING) : DT_LEFT) | DT_VCENTER);
        return;
    }
    // polling segmented
    RECT card2 = {pad, y, rc.right - pad, y + S(84)};
    fillRound(mem, card2, S(16), RGB(29, 31, 36));
    RECT lab2 = {card2.left + S(24), y + S(14), card2.right - S(24),
                 y + S(42)};
    drawText(mem, tr(L"معدل الاستجابة", L"Polling rate"), lab2,
             RGB(168, 175, 188), 14, 1,
             (g_langAr ? (DT_RIGHT | DT_RTLREADING) : DT_LEFT) | DT_VCENTER);
    static const int rates[3] = {125, 500, 1000};
    int segW = (card2.right - card2.left - S(48) - 2 * S(10)) / 3;
    for (int i = 0; i < 3; i++) {
        int x = g_langAr
            ? card2.right - S(24) - segW - i * (segW + S(10))
            : card2.left + S(24) + i * (segW + S(10));
        RECT seg = {x, y + S(46), x + segW, y + S(80)};
        WCHAR t[24]; _snwprintf(t, 24, L"%d Hz", rates[i]);
        drawChip(mem, seg, t, d->polling == rates[i], ZA_POLLING, rates[i]);
    }
    y += S(108);
    // idle + low power side by side
    int halfW = (rc.right - pad * 2 - S(16)) / 2;
    RECT idleCard = g_langAr
        ? (RECT){rc.right - pad - halfW, y, rc.right - pad, y + S(104)}
        : (RECT){pad, y, pad + halfW, y + S(104)};
    RECT lowCard = g_langAr
        ? (RECT){pad, y, pad + halfW, y + S(104)}
        : (RECT){rc.right - pad - halfW, y, rc.right - pad, y + S(84)};
    fillRound(mem, idleCard, S(16), RGB(29, 31, 36));
    fillRound(mem, lowCard, S(16), RGB(29, 31, 36));
    RECT il = {idleCard.left + S(20), y + S(14), idleCard.right - S(20),
               y + S(42)};
    drawText(mem, tr(L"النوم عند الخمول", L"Idle sleep"), il,
             RGB(168, 175, 188), 13, 1,
             (g_langAr ? (DT_RIGHT | DT_RTLREADING) : DT_LEFT) | DT_VCENTER);
    static const int mins[5] = {1, 3, 5, 10, 15};
    int curMin = (d->idleSec + 30) / 60;
    int mW = (idleCard.right - idleCard.left - S(40) - 4 * S(8)) / 5;
    for (int i = 0; i < 5; i++) {
        int x = g_langAr
            ? idleCard.right - S(20) - mW - i * (mW + S(8))
            : idleCard.left + S(20) + i * (mW + S(8));
        RECT chip = {x, y + S(46), x + mW, y + S(80)};
        WCHAR t[16]; _snwprintf(t, 16, L"%d", mins[i]);
        drawChip(mem, chip, t, curMin == mins[i], ZA_IDLE, mins[i]);
    }
    RECT ll = {lowCard.left + S(20), y + S(14), lowCard.right - S(20),
               y + S(42)};
    drawText(mem, tr(L"وضع توفير الطاقة عند", L"Low-power mode at"), ll,
             RGB(168, 175, 188), 13, 1,
             (g_langAr ? (DT_RIGHT | DT_RTLREADING) : DT_LEFT) | DT_VCENTER);
    WCHAR lv[24];
    if (d->lowThr >= 0) _snwprintf(lv, 24, L"%d%%", d->lowThr);
    else copyW(lv, 24, L"-");
    RECT minus = {lowCard.left + S(20), y + S(46), lowCard.left + S(64),
                  y + S(80)};
    RECT plus = {lowCard.right - S(64), y + S(46), lowCard.right - S(20),
                 y + S(80)};
    RECT mid = {minus.right, y + S(46), plus.left, y + S(80)};
    drawChip(mem, minus, L"-", 0, ZA_LOWTHR_MINUS, 0);
    drawChip(mem, plus, L"+", 0, ZA_LOWTHR_PLUS, 0);
    drawText(mem, lv, mid, accentColor(), 16, 1,
             DT_CENTER | DT_VCENTER);
    y += S(108);
    RECT st = {pad, y, rc.right - pad, y + S(30)};
    drawText(mem, g_mouseStatus, st, accentColor(), 13, 0,
             (g_langAr ? (DT_RIGHT | DT_RTLREADING) : DT_LEFT) | DT_VCENTER);
    y += S(34);
    // honest support card + backup/restore (no fake buttons)
    RECT sup = {pad, y, rc.right - pad, y + S(104)};
    fillRound(mem, sup, S(16), RGB(29, 31, 36));
    int viper = _wcsicmp(d->pid, L"00df") == 0 ||
                _wcsicmp(d->pid, L"00de") == 0 ||
                _wcsicmp(d->pid, L"00c0") == 0 ||
                _wcsicmp(d->pid, L"00c1") == 0;
    WCHAR line1[200], line2[200];
    _snwprintf(line1, 200, L"%s",
        viper ? tr(L"الألوان RGB: غير مدعومة - ماوسك بلا إضاءة أصلًا، فيه لمبة مؤشر فقط",
                   L"RGB: unsupported - this mouse has no lighting, indicator LED only")
              : tr(L"الألوان RGB: لم تُختبر على موديلك بعد، ما نكتب شيئًا غير مؤكد",
                   L"RGB: not hardware-tested on your model yet"));
    _snwprintf(line2, 200, L"%s",
        tr(L"الأزرار والرفع LOD: إعادة التعيين غير موثقة بأمان لموديلك، فما نعرض أزرارًا شكلية",
           L"Buttons/LOD: remapping is not safely documented for your model"));
    UINT al = (g_langAr ? (DT_RIGHT | DT_RTLREADING) : DT_LEFT) | DT_VCENTER;
    RECT l1 = {sup.left + S(20), y + S(8), sup.right - S(20), y + S(36)};
    RECT l2 = {sup.left + S(20), y + S(36), sup.right - S(20), y + S(64)};
    drawText(mem, line1, l1, RGB(168, 175, 188), 12, 0, al);
    drawText(mem, line2, l2, RGB(168, 175, 188), 12, 0, al);
    int bw = (sup.right - sup.left - S(52)) / 2;
    RECT bk = g_langAr ? (RECT){sup.right - S(20) - bw, y + S(66),
                                sup.right - S(20), y + S(98)}
                       : (RECT){sup.left + S(20), y + S(66),
                                sup.left + S(20) + bw, y + S(98)};
    RECT rs = g_langAr ? (RECT){sup.left + S(20), y + S(66),
                                sup.left + S(20) + bw, y + S(98)}
                       : (RECT){sup.right - S(20) - bw, y + S(66),
                                sup.right - S(20), y + S(98)};
    drawChip(mem, bk, tr(L"احفظ نسخة احتياطية", L"Save backup"), 0,
             ZA_BACKUP, 0);
    drawChip(mem, rs,
             d->hasBackup ? tr(L"استرجع النسخة", L"Restore backup")
                          : tr(L"لا نسخة بعد", L"No backup yet"),
             0, ZA_RESTORE, 0);
}


// ---------- design system: soft black, calm green, bento ----------
#define COL_BG RGB(16, 17, 20)
#define COL_CARD RGB(31, 34, 41)
#define COL_CARD2 RGB(34, 37, 43)
#define COL_LINE RGB(58, 64, 76)
#define COL_TEXT RGB(242, 244, 246)
#define COL_MUTED RGB(164, 171, 182)
#define COL_GREEN RGB(62, 224, 164)
static void cardBg(HDC mem, RECT r) {
    fillRound(mem, r, S(16), COL_CARD);
    HPEN pen = CreatePen(PS_SOLID, 1, COL_LINE);
    HGDIOBJ op = SelectObject(mem, pen);
    HGDIOBJ ob = SelectObject(mem, GetStockObject(NULL_BRUSH));
    RoundRect(mem, r.left, r.top, r.right, r.bottom, S(16), S(16));
    SelectObject(mem, ob); SelectObject(mem, op); DeleteObject(pen);
}
static void drawDot(HDC mem, int cx, int cy, COLORREF c) {
    RECT d = {cx - S(4), cy - S(4), cx + S(4), cy + S(4)};
    fillRound(mem, d, S(4), c);
}
static void drawSwitch(HDC mem, RECT sw, int on) {
    fillRound(mem, sw, (sw.bottom - sw.top) / 2,
              on ? RGB(34, 197, 140) : RGB(66, 72, 84));
    int kh = sw.bottom - sw.top - S(6);
    int kx = on ? sw.right - kh - S(3) : sw.left + S(3);
    if (g_langAr) kx = on ? sw.left + S(3) : sw.right - kh - S(3);
    RECT knob = {kx, sw.top + S(3), kx + kh, sw.bottom - S(3)};
    fillRound(mem, knob, kh / 2, RGB(245, 246, 248));
}
static void drawBar(HDC mem, RECT bar, int percent) {
    fillRound(mem, bar, (bar.bottom - bar.top) / 2, RGB(52, 57, 66));
    if (percent > 0) {
        RECT fg = bar;
        int w = (bar.right - bar.left) * percent / 100;
        if (w < S(10)) w = S(10);
        if (g_langAr) fg.left = bar.right - w; else fg.right = bar.left + w;
        fillRound(mem, fg, (bar.bottom - bar.top) / 2, levelColor(percent));
    }
}
static const WCHAR *viewTitle(void) {
    switch (g_view) {
    case 6: return tr(L"الأجهزة", L"Devices");
    case 7: return tr(L"الاتصالات", L"Connections");
    case 3: return tr(L"الطاقة", L"Power");
    case 4: return tr(L"سجل النشاط", L"Activity log");
    case 5: return tr(L"تحكم الماوس", L"Mouse control");
    case 8: return tr(L"الإشعارات", L"Notifications");
    case 9: return tr(L"مساعدة", L"Help");
    case 10: return tr(L"تخصيص التجربة", L"Personalize");
    case 2: return (g_sel >= 0 && g_sel < g_count)
                       ? g_dev[g_sel].displayName
                       : tr(L"جهاز", L"Device");
    case 1: return tr(L"الإعدادات", L"Settings");
    default: return tr(L"الرئيسية", L"Home");
    }
}
static void paintTopBar(HDC mem, RECT rc, RECT *content) {
    int sw = S(202);
    RECT side = g_langAr ? (RECT){rc.right - sw, 0, rc.right, rc.bottom}
                         : (RECT){0, 0, sw, rc.bottom};
    RECT body = g_langAr ? (RECT){0, 0, rc.right - sw, rc.bottom}
                         : (RECT){sw, 0, rc.right, rc.bottom};
    int stripH = S(54);
    *content = (RECT){body.left, stripH, body.right, body.bottom};
    HBRUSH b = CreateSolidBrush(RGB(20, 21, 25));
    FillRect(mem, &side, b); DeleteObject(b);
    RECT sep = g_langAr ? (RECT){side.left, 0, side.left + 1, rc.bottom}
                        : (RECT){side.right - 1, 0, side.right, rc.bottom};
    b = CreateSolidBrush(COL_LINE); FillRect(mem, &sep, b); DeleteObject(b);
    UINT align = g_langAr ? (DT_RIGHT | DT_RTLREADING) : DT_LEFT;
    // brand
    RECT logo = g_langAr ? (RECT){side.right - S(52), S(16), side.right - S(18), S(50)}
                         : (RECT){side.left + S(18), S(16), side.left + S(52), S(50)};
    fillRound(mem, logo, S(10), RGB(24, 52, 42));
    RECT bolt = {logo.left + S(11), logo.top + S(7), logo.right - S(11),
                 logo.bottom - S(7)};
    fillRound(mem, bolt, S(4), COL_GREEN);
    RECT brand = g_langAr ? (RECT){side.left + S(16), S(14), side.right - S(62), S(40)}
                          : (RECT){side.left + S(62), S(14), side.right - S(16), S(40)};
    drawText(mem, L"WATTLY", brand, COL_TEXT, 17, 1, align | DT_VCENTER);
    RECT sub = brand; sub.top = S(38); sub.bottom = S(56);
    drawText(mem, tr(L"بديل تطبيقات الشركات", L"Vendor-app alternative"),
             sub, COL_MUTED, 9, 0, align | DT_VCENTER);
    // grouped navigation
    static const struct { int view; const WCHAR *ar; const WCHAR *en;
                          const WCHAR *key; } nav[] = {
        {0, L"الرئيسية", L"Home", L"1"},
        {6, L"الأجهزة", L"Devices", L"2"},
        {7, L"الاتصالات", L"Connections", L"3"},
        {3, L"الطاقة", L"Power", L"4"},
        {4, L"سجل النشاط", L"Activity", L"5"},
        {1, L"الإعدادات", L"Settings", L"6"},
        {9, L"مساعدة", L"Help", L"7"},
    };
    int y = S(76);
    for (int grp = 0; grp < 2; grp++) {
        RECT gh = {side.left + S(18), y, side.right - S(18), y + S(24)};
        drawText(mem, grp == 0 ? tr(L"أجهزتك", L"YOUR DEVICES")
                               : tr(L"التحكم", L"CONTROL"),
                 gh, RGB(120, 128, 140), 10, 1, align | DT_VCENTER);
        y += S(28);
        int from = grp == 0 ? 0 : 4, to = grp == 0 ? 4 : 7;
        for (int i = from; i < to; i++) {
            int v = nav[i].view;
            if (g_mode == 0 && !(v == 0 || v == 6 || v == 1 || v == 9)) continue;
            if (g_mode == 1 && v == 4) continue;
            RECT item = {side.left + S(12), y, side.right - S(12), y + S(42)};
            int active = g_view == v ||
                         (v == 6 && (g_view == 2 || g_view == 5)) ||
                         (v == 1 && g_view == 8);
            if (active) {
                fillRound(mem, item, S(11), RGB(30, 44, 39));
                RECT bar = g_langAr
                    ? (RECT){item.right - S(4), y + S(9), item.right - S(1), y + S(33)}
                    : (RECT){item.left + S(1), y + S(9), item.left + S(4), y + S(33)};
                fillRound(mem, bar, S(2), COL_GREEN);
            }
            int dotX = g_langAr ? item.right - S(24) : item.left + S(24);
            drawDot(mem, dotX, y + S(21),
                    active ? COL_GREEN : RGB(96, 104, 116));
            RECT lr = g_langAr
                ? (RECT){item.left + S(38), y, item.right - S(40), y + S(42)}
                : (RECT){item.left + S(40), y, item.right - S(38), y + S(42)};
            drawText(mem, tr(nav[i].ar, nav[i].en), lr,
                     active ? COL_TEXT : RGB(198, 204, 214), 13, active,
                     align | DT_VCENTER);
            RECT kr = g_langAr
                ? (RECT){item.left + S(8), y, item.left + S(34), y + S(42)}
                : (RECT){item.right - S(34), y, item.right - S(8), y + S(42)};
            drawText(mem, nav[i].key, kr, RGB(110, 118, 130), 10, 0,
                     DT_CENTER | DT_VCENTER);
            addZone(item, ZA_NAV, v);
            y += S(47);
        }
        y += S(12);
    }
    // bottom: help card + update button (always visible)
    RECT help = {side.left + S(12), rc.bottom - S(158),
                 side.right - S(12), rc.bottom - S(84)};
    cardBg(mem, help);
    RECT ht = {help.left + S(14), help.top + S(10), help.right - S(14),
               help.top + S(34)};
    drawText(mem, tr(L"تحتاج مساعدة؟", L"Need help?"), ht, COL_TEXT, 12, 1,
             align | DT_VCENTER);
    RECT hs = {help.left + S(14), help.top + S(34), help.right - S(14),
               help.top + S(56)};
    WCHAR st[80];
    if (lowestPercent() >= 0)
        _snwprintf(st, 80, tr(L"أقل بطارية %d%% - %d جهاز",
                              L"Lowest %d%% - %d devices"),
                   lowestPercent(), g_count);
    else
        _snwprintf(st, 80, tr(L"%d جهاز متصل", L"%d devices"), g_count);
    drawText(mem, st, hs, COL_MUTED, 11, 0, align | DT_VCENTER);
    addZone(help, ZA_NAV, 9);
    int hasUpdate = wcsstr(g_updateStatus, L"تحديث جديد") ||
                    wcsstr(g_updateStatus, L"available");
    WCHAR upd[80];
    _snwprintf(upd, 80, tr(L"تحديث GitHub - %s", L"GitHub update - %s"),
               WATTLY_VERSION);
    RECT ubtn = {side.left + S(12), rc.bottom - S(72),
                 side.right - S(12), rc.bottom - S(22)};
    fillRound(mem, ubtn, S(12), hasUpdate ? COL_GREEN : RGB(38, 42, 50));
    drawText(mem, hasUpdate ? tr(L"يوجد تحديث جديد", L"Update available")
                            : upd,
             ubtn, hasUpdate ? RGB(10, 26, 20) : COL_TEXT, 12, 1,
             DT_CENTER | DT_VCENTER | (g_langAr ? DT_RTLREADING : 0));
    addZone(ubtn, ZA_UPDATE, 0);
    // thin top strip over content: section title + status + refresh
    RECT strip = {body.left, 0, body.right, stripH};
    b = CreateSolidBrush(RGB(19, 20, 24)); FillRect(mem, &strip, b);
    DeleteObject(b);
    RECT ssep = {body.left, stripH - 1, body.right, stripH};
    b = CreateSolidBrush(COL_LINE); FillRect(mem, &ssep, b); DeleteObject(b);
    RECT tt = g_langAr ? (RECT){body.left + S(210), 0, body.right - S(22), stripH}
                       : (RECT){body.left + S(22), 0, body.right - S(210), stripH};
    drawText(mem, viewTitle(), tt, COL_TEXT, 16, 1, align | DT_VCENTER);
    RECT refresh = g_langAr
        ? (RECT){body.left + S(18), S(11), body.left + S(118), S(43)}
        : (RECT){body.right - S(118), S(11), body.right - S(18), S(43)};
    fillRound(mem, refresh, S(10), RGB(38, 42, 50));
    drawText(mem, tr(L"تحديث", L"Refresh"), refresh, COL_TEXT, 12, 1,
             DT_CENTER | DT_VCENTER | (g_langAr ? DT_RTLREADING : 0));
    addZone(refresh, ZA_REFRESH, 0);
    g_btnRefresh = refresh;
    WCHAR pill[80];
    if (g_lastUpdate[0])
        _snwprintf(pill, 80, tr(L"آخر فحص %s", L"Checked %s"), g_lastUpdate);
    else
        copyW(pill, 80, tr(L"جارٍ الفحص", L"Scanning"));
    RECT pr = g_langAr
        ? (RECT){body.left + S(128), S(11), body.left + S(252), S(43)}
        : (RECT){body.right - S(252), S(11), body.right - S(128), S(43)};
    fillRound(mem, pr, S(10), RGB(26, 28, 33));
    drawDot(mem, g_langAr ? pr.right - S(16) : pr.left + S(16), S(27),
            COL_GREEN);
    RECT pt = g_langAr ? (RECT){pr.left + S(8), S(11), pr.right - S(28), S(43)}
                       : (RECT){pr.left + S(28), S(11), pr.right - S(8), S(43)};
    drawText(mem, pill, pt, COL_MUTED, 11, 0,
             DT_CENTER | DT_VCENTER | (g_langAr ? DT_RTLREADING : 0));
}
static const WCHAR *connectionText(Device *d);
static void paintDeviceCard(HDC mem, RECT card, Device *d, int idx) {
    cardBg(mem, card);
    addZone(card, ZA_CARD, idx);
    UINT align = g_langAr ? (DT_RIGHT | DT_RTLREADING) : DT_LEFT;
    int h = card.bottom - card.top;
    int imgHalf = h > S(220) ? S(40) : S(30);
    int imgCx = g_langAr ? card.right - S(18) - imgHalf
                         : card.left + S(18) + imgHalf;
    if (effType(d) != 0) {
        int oldHalf = g_shapeHalf; g_shapeHalf = imgHalf;
        drawShape(mem, imgCx, card.top + S(18) + imgHalf,
                  effType(d) == 5 ? 3 : effType(d), palette(d->colorIdx));
        g_shapeHalf = oldHalf;
    }
    int textL = g_langAr ? card.left + S(18) : card.left + S(36) + imgHalf * 2;
    int textR = g_langAr ? card.right - S(36) - imgHalf * 2 : card.right - S(18);
    RECT nr = {textL, card.top + S(14), textR, card.top + S(44)};
    drawText(mem, d->displayName, nr, COL_TEXT, 14, 1, align | DT_VCENTER);
    WCHAR sub[160];
    _snwprintf(sub, 160, L"%s%s%s", shapeName(effType(d)),
               d->brand[0] ? L" - " : L"", d->brand);
    RECT sr = {textL, card.top + S(44), textR, card.top + S(68)};
    drawText(mem, sub, sr, COL_MUTED, 11, 0, align | DT_VCENTER);
    // connection pill + status dot
    WCHAR meta[160];
    _snwprintf(meta, 160, L"%s%s", connectionText(d),
               d->connected == 0 ? tr(L" - غير متصل", L" - offline")
               : d->charging == 1 ? tr(L" - يشحن", L" - charging")
                                  : tr(L" - متصل", L" - connected"));
    int pillW = S(215);
    if (pillW > textR - textL) pillW = textR - textL;
    RECT pill = g_langAr ? (RECT){textR - pillW, card.top + S(72), textR, card.top + S(100)}
                         : (RECT){textL, card.top + S(72), textL + pillW, card.top + S(100)};
    fillRound(mem, pill, S(14), RGB(24, 46, 38));
    drawDot(mem, g_langAr ? pill.right - S(16) : pill.left + S(16),
            card.top + S(86),
            d->connected == 0 ? RGB(255, 170, 0) : COL_GREEN);
    RECT pr = {pill.left + S(8), pill.top, pill.right - S(8), pill.bottom};
    if (g_langAr) pr.right -= S(18); else pr.left += S(18);
    drawText(mem, meta, pr, COL_GREEN, 11, 1,
             DT_CENTER | DT_VCENTER | (g_langAr ? DT_RTLREADING : 0));
    // percent or wired-connected, big and clear
    int midY = card.top + h - S(96);
    if (midY < card.top + S(108)) midY = card.top + S(108);
    if (d->percent >= 0) {
        WCHAR pct[24];
        _snwprintf(pct, 24, L"%d%%", (int)(g_dispPct[idx] + 0.5f));
        RECT br = {card.left + S(18), midY, card.right - S(18), midY + S(44)};
        drawText(mem, pct, br, levelColor(d->percent), 30, 1,
                 align | DT_VCENTER);
    } else {
        RECT br = {card.left + S(18), midY, card.right - S(18), midY + S(44)};
        drawText(mem, d->type == 5 ? tr(L"متصل سلكيًا", L"Wired, connected")
                                   : tr(L"متصل", L"Connected"),
                 br, COL_GREEN, 20, 1, align | DT_VCENTER);
    }
    RECT bar = {card.left + S(18), card.bottom - S(44),
                card.right - S(18), card.bottom - S(34)};
    drawBar(mem, bar, d->percent);
    // control button only where a real control path exists
    if (d->protocol == 1 || d->protocol == 2) {
        RECT btn = g_langAr
            ? (RECT){card.left + S(18), card.bottom - S(30),
                     card.left + S(148), card.bottom - S(6)}
            : (RECT){card.right - S(148), card.bottom - S(30),
                     card.right - S(18), card.bottom - S(6)};
        fillRound(mem, btn, S(12), COL_GREEN);
        drawText(mem, tr(L"تحكم الماوس", L"Mouse control"), btn,
                 RGB(8, 24, 18), 12, 1,
                 DT_CENTER | DT_VCENTER | (g_langAr ? DT_RTLREADING : 0));
        addZone(btn, ZA_MOUSE_CARD, idx);
    } else {
        RECT cr = {card.left + S(18), card.bottom - S(30),
                   card.right - S(18), card.bottom - S(6)};
        drawText(mem, capabilityText(d), cr, COL_MUTED, 11, 0,
                 align | DT_VCENTER);
    }
}
static void paintDashboard(HDC mem, RECT rc, int devicesOnly) {
    int pad = S(18);
    int vis[MAX_DEVICES], nv = 0, connected = 0;
    for (int i = 0; i < g_count; i++)
        if (!g_dev[i].hidden) {
            vis[nv++] = i;
            if (g_dev[i].connected == 1) connected++;
        }
    int y = S(18);
    if (!devicesOnly && nv > 0) {
        // hero: pinned or lowest device
        int hero = vis[0];
        for (int i = 0; i < nv; i++) {
            if (g_dev[vis[i]].pinned) { hero = vis[i]; break; }
            if (g_dev[vis[i]].percent >= 0 &&
                (g_dev[hero].percent < 0 ||
                 g_dev[vis[i]].percent < g_dev[hero].percent)) hero = vis[i];
        }
        Device *d = &g_dev[hero];
        RECT heroCard = {rc.left + pad, y, rc.right - pad, y + S(190)};
        fillRound(mem, heroCard, S(18), RGB(29, 31, 36));
        addZone(heroCard, ZA_CARD, hero);
        int cx = g_langAr ? heroCard.left + S(110) : heroCard.right - S(110);
        drawRing(mem, cx, y + S(95), S(68), d->percent);
        if (effType(d) != 0)
            drawShape(mem, g_langAr ? heroCard.right - S(64)
                                    : heroCard.left + S(64),
                      y + S(64), effType(d), palette(d->colorIdx));
        UINT align = g_langAr ? (DT_RIGHT | DT_RTLREADING) : DT_LEFT;
        RECT nr = g_langAr
            ? (RECT){heroCard.left + S(210), y + S(30),
                     heroCard.right - S(120), y + S(72)}
            : (RECT){heroCard.left + S(120), y + S(30),
                     heroCard.right - S(210), y + S(72)};
        drawText(mem, d->displayName, nr, RGB(255, 255, 255), 22, 1,
                 align | DT_VCENTER);
        RECT mr = nr; mr.top = y + S(74); mr.bottom = y + S(104);
        WCHAR meta[160];
        _snwprintf(meta, 160, L"%s - %s%s", sourceText(d->source),
                   d->connected == 0 ? tr(L"غير متصل", L"Disconnected")
                                     : tr(L"متصل", L"Connected"),
                   d->charging == 1 ? tr(L" - يشحن", L" - charging") : L"");
        drawText(mem, meta, mr, RGB(168, 175, 188), 14, 0,
                 align | DT_VCENTER);
        RECT sr = nr; sr.top = y + S(112); sr.bottom = y + S(156);
        WCHAR stats[192];
        _snwprintf(stats, 192,
                   tr(L"%d جهاز ظاهر - %d متصل - أقل بطارية %d%%",
                      L"%d devices - %d connected - lowest %d%%"),
                   nv, connected, lowestPercent());
        drawText(mem, stats, sr, accentColor(), 14, 1,
                 align | DT_VCENTER);
        y += S(210);
    }
    if (nv == 0) {
        RECT card = {rc.left + pad, y, rc.right - pad, y + S(170)};
        fillRound(mem, card, S(16), RGB(29, 31, 36));
        RECT t1 = {card.left + S(28), y + S(24), card.right - S(28),
                   y + S(62)};
        drawText(mem,
                 tr(L"ما لقيت أجهزة تعرض بطاريتها لويندوز",
                    L"No devices report their battery to Windows"),
                 t1, RGB(255, 255, 255), 17, 1,
                 (g_langAr ? (DT_RIGHT | DT_RTLREADING) : DT_LEFT) |
                     DT_VCENTER);
        RECT t2 = {card.left + S(28), y + S(66), card.right - S(28),
                   y + S(116)};
        drawText(mem,
                 tr(L"وصّل ماوسك أو سماعتك أو يد التحكم وبيظهر هنا تلقائيًا.",
                    L"Connect your mouse, headset or controller and it "
                    "appears here automatically."),
                 t2, RGB(168, 175, 188), 13, 0,
                 (g_langAr ? (DT_RIGHT | DT_RTLREADING) : DT_LEFT) |
                     DT_WORDBREAK);
        g_btnBt = g_langAr
            ? (RECT){card.right - S(248), y + S(118), card.right - S(28),
                     y + S(154)}
            : (RECT){card.left + S(28), y + S(118), card.left + S(248),
                     y + S(154)};
        fillRound(mem, g_btnBt, S(9), accentColor());
        g_btnBt.left += g_zoneOffX; g_btnBt.right += g_zoneOffX;
        g_btnBt.top += g_zoneOffY; g_btnBt.bottom += g_zoneOffY;
        drawText(mem, tr(L"فتح إعدادات البلوتوث", L"Open Bluetooth settings"),
                 (RECT){g_btnBt.left - g_zoneOffX, g_btnBt.top,
                        g_btnBt.right - g_zoneOffX, g_btnBt.bottom},
                 RGB(0, 0, 0), 13, 1,
                 DT_CENTER | DT_VCENTER | (g_langAr ? DT_RTLREADING : 0));
        return;
    }
    SetRectEmpty(&g_btnBt);
    int cols = 2;
    int gap = S(12);
    int rows = (nv + cols - 1) / cols;
    if (rows < 1) rows = 1;
    int cardW = (rc.right - rc.left - pad * 2 - gap) / cols;
    int cardH = (rc.bottom - y - pad - gap * (rows - 1)) / rows;
    for (int i = 0; i < nv && i < 8; i++) {
        int col = i % cols, row = i / cols;
        int x = g_langAr
            ? rc.right - pad - cardW - col * (cardW + gap)
            : rc.left + pad + col * (cardW + gap);
        RECT card = {x, y + row * (cardH + gap), x + cardW,
                     y + row * (cardH + gap) + cardH};
        if (card.bottom > rc.bottom - S(8)) break;
        paintDeviceCard(mem, card, &g_dev[vis[i]], vis[i]);
    }
}
static const WCHAR *connectionText(Device *d) {
    if (d->vid == 0x1532 && d->pid[0]) {
        if (_wcsicmp(d->pid, L"00de") == 0 || _wcsicmp(d->pid, L"00c0") == 0)
            return tr(L"USB سلكي (HID)", L"USB wired (HID)");
        return tr(L"مستقبل لاسلكي 2.4GHz", L"2.4GHz wireless receiver");
    }
    if (d->source == 5) return tr(L"USB سلكي", L"USB wired");
    if (d->source == 6 || d->protocol >= 2)
        return tr(L"مستقبل لاسلكي 2.4GHz", L"2.4GHz wireless receiver");
    if (d->source == 1) return tr(L"بلوتوث منخفض الطاقة BLE", L"Bluetooth LE");
    if (d->source == 2) return tr(L"لاسلكي Xbox", L"Xbox wireless");
    if (d->source == 4) return tr(L"USB", L"USB");
    return tr(L"بلوتوث", L"Bluetooth");
}
static const WCHAR *capabilityText(Device *d) {
    if (d->protocol == 1 || d->protocol == 2) {
        if (d->controlState >= 3)
            return tr(L"التحكم: مؤكد بالكتابة وإعادة القراءة",
                      L"Control: write-verified");
        if (d->controlState == 2)
            return tr(L"التحكم: مقروء، الكتابة قيد التحقق",
                      L"Control: read OK, write unverified");
        return tr(L"التحكم: مكتشف، لم يُختبر بعد",
                  L"Control: detected, untested");
    }
    if (d->protocol == 3 || d->protocol == 4)
        return tr(L"بطارية مقروءة ببروتوكول الشركة، يحتاج تأكيد عتاد، لا تحكم",
                  L"Battery via vendor protocol, needs hardware confirm, no control");
    if (d->type == 5)
        return tr(L"تجهيزة سلكية - بلا بطارية", L"Wired setup - no battery");
    if (d->percent >= 0)
        return tr(L"بطارية مقروءة، لا تحكم", L"Battery read, no control");
    return tr(L"متصل فقط - لا بطارية معروضة",
              L"Connected only - no battery reported");
}
static void paintConnections(HDC mem, RECT rc, int pad) {
    paintHeader(mem, rc, pad, tr(L"الاتصالات", L"Connections"));
    int y = S(72);
    if (g_count == 0) {
        drawRow(mem, rc, pad, y, tr(L"لا اتصالات ظاهرة", L"No connections"),
                NULL, ZA_NONE, 0);
        return;
    }
    for (int i = 0; i < g_count && y < rc.bottom - S(70); i++) {
        Device *d = &g_dev[i];
        WCHAR label[256], val[192];
        _snwprintf(label, 256, L"%s", d->displayName);
        if (d->pid[0])
            _snwprintf(val, 192, L"%s - VID %04X PID %s",
                       connectionText(d), d->vid, d->pid);
        else
            _snwprintf(val, 192, L"%s", connectionText(d));
        drawRow(mem, rc, pad, y, label, val, ZA_CARD, i);
        y += S(56);
        RECT sub = {pad + S(16), y - S(14), rc.right - pad - S(16), y + S(8)};
        WCHAR st[256];
        _snwprintf(st, 256, L"%s - %s",
                   d->connected == 0 ? tr(L"غير متصل", L"Disconnected")
                                     : tr(L"متصل", L"Connected"),
                   capabilityText(d));
        drawText(mem, st, sub, RGB(168, 175, 188), 11, 0,
                 (g_langAr ? (DT_RIGHT | DT_RTLREADING) : DT_LEFT) |
                     DT_VCENTER);
        y += S(14);
    }
}
static void paintNotifications(HDC mem, RECT rc, int pad) {
    paintHeader(mem, rc, pad, tr(L"التنبيهات", L"Notifications"));
    int y = S(72);
    WCHAR val[64];
    drawRow(mem, rc, pad, y, tr(L"التنبيهات", L"Alerts"),
            onOff(g_notifyEnabled), ZA_NOTIFY, 0);
    y += S(56);
    _snwprintf(val, 64, L"%d%%", g_threshold);
    drawStepRow(mem, rc, pad, y, tr(L"حد التنبيه العام", L"Alert level"),
                val, ZA_THRESH_MINUS, ZA_THRESH_PLUS);
    y += S(56);
    drawRow(mem, rc, pad, y, tr(L"تنبيه اكتمال الشحن", L"Fully-charged"),
            onOff(g_fullNotify), ZA_FULL, 0);
    y += S(56);
    drawRow(mem, rc, pad, y, tr(L"تنبيه انقطاع الاتصال", L"Disconnect"),
            onOff(g_disconnectNotify), ZA_DISCONNECT, 0);
    y += S(56);
    drawRow(mem, rc, pad, y,
            tr(L"الهدوء أثناء اللعب بملء الشاشة", L"Quiet in fullscreen"),
            onOff(g_quietFs), ZA_QUIET, 0);
}

static void paintInfoCard(HDC mem, RECT card, const WCHAR *title,
                          const WCHAR *desc, const WCHAR *btn, int action,
                          int idx) {
    cardBg(mem, card);
    UINT align = g_langAr ? (DT_RIGHT | DT_RTLREADING) : DT_LEFT;
    RECT tr2 = {card.left + S(18), card.top + S(16), card.right - S(18),
                card.top + S(46)};
    drawText(mem, title, tr2, COL_TEXT, 15, 1, align | DT_VCENTER);
    RECT dr = {card.left + S(18), card.top + S(48), card.right - S(18),
               card.bottom - S(64)};
    drawText(mem, desc, dr, COL_MUTED, 12, 0, align | DT_WORDBREAK);
    RECT b = g_langAr
        ? (RECT){card.right - S(138), card.bottom - S(52), card.right - S(18), card.bottom - S(16)}
        : (RECT){card.left + S(18), card.bottom - S(52), card.left + S(138), card.bottom - S(16)};
    fillRound(mem, b, S(10), RGB(38, 42, 50));
    drawText(mem, btn, b, COL_TEXT, 12, 1,
             DT_CENTER | DT_VCENTER | (g_langAr ? DT_RTLREADING : 0));
    addZone(card, action, idx);
}
static void paintHome(HDC mem, RECT rc) {
    int pad = S(18), gap = S(12);
    UINT align = g_langAr ? (DT_RIGHT | DT_RTLREADING) : DT_LEFT;
    int connected = 0, alerts = 0, vis[MAX_DEVICES], nv = 0;
    for (int i = 0; i < g_count; i++) {
        if (g_dev[i].hidden) continue;
        vis[nv++] = i;
        if (g_dev[i].connected == 1) connected++;
        if (g_dev[i].connected == 0 ||
            (g_dev[i].percent >= 0 &&
             g_dev[i].percent <= effThreshold(&g_dev[i]))) alerts++;
    }
    int W = rc.right - rc.left - pad * 2;
    int H = rc.bottom - pad * 2;
    int x0 = rc.left + pad, y0 = pad;
    if (nv == 0) {
        RECT card = {x0, y0, x0 + W, y0 + H};
        paintInfoCard(mem, card,
            tr(L"ما فيه أجهزة ظاهرة بعد", L"No devices yet"),
            tr(L"وصّل ماوسك أو كيبوردك أو سماعتك أو يد التحكم، وبيظهر هنا تلقائيًا مع بطاريته. WATTLY بديل خفيف عن تطبيقات الشركات: بدون حساب وبياناتك محلية.",
               L"Connect your mouse, keyboard, headset or controller and it appears here with its battery. A light vendor-app alternative: no account, local data."),
            tr(L"الاتصالات", L"Connections"), ZA_NAV, 7);
        return;
    }
    SetRectEmpty(&g_btnBt);
    int hero = vis[0];
    for (int i = 0; i < nv; i++) {
        if (g_dev[vis[i]].pinned) { hero = vis[i]; break; }
        if (g_dev[vis[i]].percent >= 0 &&
            (g_dev[hero].percent < 0 ||
             g_dev[vis[i]].percent < g_dev[hero].percent)) hero = vis[i];
    }
    Device *d = &g_dev[hero];
    int heroW = W * 34 / 100;
    int restW = W - heroW - gap;
    int rowH = (H - gap * 2) / 3;
    int heroX = g_langAr ? x0 + W - heroW : x0;
    int restX = g_langAr ? x0 : x0 + heroW + gap;
    RECT heroCard = {heroX, y0, heroX + heroW, y0 + rowH * 2 + gap};
    cardBg(mem, heroCard);
    addZone(heroCard, ZA_CARD, hero);
    SYSTEMTIME st; GetLocalTime(&st);
    RECT gr = {heroCard.left + S(20), heroCard.top + S(16),
               heroCard.right - S(20), heroCard.top + S(42)};
    drawText(mem, st.wHour < 12 ? tr(L"صباح الخير", L"Good morning")
                                : tr(L"مساء الخير", L"Good evening"),
             gr, COL_MUTED, 12, 0, align | DT_VCENTER);
    RECT nr = {heroCard.left + S(20), heroCard.top + S(40),
               heroCard.right - S(20), heroCard.top + S(82)};
    drawText(mem, d->displayName, nr, COL_TEXT, 24, 1, align | DT_VCENTER);
    RECT pr = {heroCard.left + S(20), heroCard.top + S(82),
               heroCard.right - S(20), heroCard.top + S(112)};
    drawText(mem, tr(L"أقل بطارية عندك الآن", L"Your lowest battery now"),
             pr, COL_MUTED, 12, 0, align | DT_VCENTER);
    if (effType(d) != 0) {
        int oldHalf = g_shapeHalf; g_shapeHalf = S(56);
        drawShape(mem, (heroCard.left + heroCard.right) / 2,
                  heroCard.top + S(172), effType(d), 0);
        g_shapeHalf = oldHalf;
    }
    int ringCy = heroCard.bottom - S(136);
    if (d->percent >= 0)
        drawRing(mem, (heroCard.left + heroCard.right) / 2, ringCy, S(50),
                 (int)(g_dispPct[hero] + 0.5f));
    else {
        RECT wr = {heroCard.left + S(16), ringCy - S(22),
                   heroCard.right - S(16), ringCy + S(22)};
        drawText(mem, tr(L"متصل", L"Connected"), wr, COL_GREEN, 20, 1,
                 DT_CENTER | DT_VCENTER | (g_langAr ? DT_RTLREADING : 0));
    }
    WCHAR stats[224];
    _snwprintf(stats, 224,
               tr(L"%d جهاز - %d متصل\n%s\n%s - %s",
                  L"%d devices - %d connected\n%s\n%s - %s"),
               nv, connected,
               alerts ? tr(L"فيه تنبيه يحتاج انتباهك", L"An alert needs attention")
                      : tr(L"كل شيء تمام، لا تنبيهات", L"All good, no alerts"),
               connectionText(d),
               d->charging == 1 ? tr(L"يشحن الآن", L"Charging")
                                : tr(L"متصل", L"Connected"));
    RECT sr = {heroCard.left + S(20), heroCard.bottom - S(82),
               heroCard.right - S(20), heroCard.bottom - S(10)};
    drawText(mem, stats, sr, COL_MUTED, 12, 0, align | DT_WORDBREAK);
    int others[MAX_DEVICES], no = 0;
    for (int i = 0; i < nv; i++) if (vis[i] != hero) others[no++] = vis[i];
    int slotW = (restW - gap) / 2;
    for (int s2 = 0; s2 < 2; s2++) {
        int sx = g_langAr ? restX + restW - slotW - s2 * (slotW + gap)
                          : restX + s2 * (slotW + gap);
        RECT card = {sx, y0, sx + slotW, y0 + rowH};
        if (s2 < no)
            paintDeviceCard(mem, card, &g_dev[others[s2]], others[s2]);
        else
            paintInfoCard(mem, card,
                tr(L"أجهزتك في مكان واحد", L"All devices, one place"),
                tr(L"ماوس وكيبورد وسماعة ويد تحكم، بدون برامج شركات ثقيلة.",
                   L"Mouse, keyboard, headset and controller, no heavy vendor apps."),
                tr(L"الأجهزة", L"Devices"), ZA_NAV, 6);
    }
    RECT wave = {restX, y0 + rowH + gap, restX + restW,
                 y0 + rowH * 2 + gap};
    cardBg(mem, wave);
    addZone(wave, ZA_NAV, 3);
    RECT wt = {wave.left + S(18), wave.top + S(12), wave.right - S(18),
               wave.top + S(40)};
    drawText(mem, tr(L"طاقة أجهزتك", L"Device energy"), wt, COL_TEXT, 15, 1,
             align | DT_VCENTER);
    int sum = 0, cnt = 0;
    for (int i = 0; i < nv; i++)
        if (g_dev[vis[i]].percent >= 0) { sum += g_dev[vis[i]].percent; cnt++; }
    WCHAR avg[64];
    if (cnt) _snwprintf(avg, 64, tr(L"متوسط البطاريات %d%%", L"Battery average %d%%"), sum / cnt);
    else copyW(avg, 64, tr(L"لا نسب معروضة", L"No levels reported"));
    RECT wa = {wave.left + S(18), wave.top + S(40), wave.right - S(18),
               wave.top + S(64)};
    drawText(mem, avg, wa, COL_GREEN, 12, 1, align | DT_VCENTER);
    int gx0 = wave.left + S(20), gx1 = wave.right - S(20);
    int gy0 = wave.top + S(78), gy1 = wave.bottom - S(36);
    HPEN grid = CreatePen(PS_SOLID, 1, RGB(44, 49, 58));
    HGDIOBJ op = SelectObject(mem, grid);
    for (int i = 0; i <= 2; i++) {
        int gy = gy0 + (gy1 - gy0) * i / 2;
        MoveToEx(mem, gx0, gy, NULL); LineTo(mem, gx1, gy);
    }
    SelectObject(mem, op); DeleteObject(grid);
    if (cnt >= 1) {
        POINT pts[64]; int np = 0;
        for (int i = 0; i < nv && np < 64; i++) {
            if (g_dev[vis[i]].percent < 0) continue;
            int x = cnt == 1 ? (gx0 + gx1) / 2
                             : gx0 + (gx1 - gx0) * np / (cnt - 1);
            if (g_langAr) x = gx1 - (x - gx0);
            int y = gy1 - (gy1 - gy0) * g_dev[vis[i]].percent / 100;
            pts[np].x = x; pts[np].y = y; np++;
        }
        HPEN lp = CreatePen(PS_SOLID, S(2), COL_GREEN);
        op = SelectObject(mem, lp);
        for (int i = 0; i < np; i++) {
            if (i == 0) MoveToEx(mem, pts[i].x, pts[i].y, NULL);
            else LineTo(mem, pts[i].x, pts[i].y);
        }
        SelectObject(mem, op); DeleteObject(lp);
        for (int i = 0; i < np; i++)
            drawDot(mem, pts[i].x, pts[i].y, COL_GREEN);
    }
    RECT wl = {wave.left + S(18), wave.bottom - S(30), wave.right - S(18),
               wave.bottom - S(8)};
    drawText(mem, tr(L"اضغط لفتح سجل الطاقة", L"Tap for power history"),
             wl, COL_MUTED, 11, 0, align | DT_VCENTER);
    int by = y0 + rowH * 2 + gap * 2;
    int bw = (W - gap * 2) / 3;
    for (int s2 = 0; s2 < 2; s2++) {
        int sx = g_langAr ? x0 + W - bw - s2 * (bw + gap)
                          : x0 + s2 * (bw + gap);
        RECT card = {sx, by, sx + bw, by + rowH};
        int oi = 2 + s2;
        if (oi < no)
            paintDeviceCard(mem, card, &g_dev[others[oi]], others[oi]);
        else if (s2 == 0)
            paintInfoCard(mem, card,
                tr(L"الاتصالات", L"Connections"),
                tr(L"كل مكتشف مع نوع اتصاله وحالة دعمه بصدق.",
                   L"Everything detected, with honest support status."),
                tr(L"افتح", L"Open"), ZA_NAV, 7);
        else
            paintInfoCard(mem, card,
                tr(L"مساعدة بسيطة", L"Simple help"),
                tr(L"شرح بخطوات قصيرة للمبتدئ، بدون تعقيد.",
                   L"Short steps for beginners, no complexity."),
                tr(L"افتح", L"Open"), ZA_NAV, 9);
    }
    int qx = g_langAr ? x0 : x0 + (bw + gap) * 2;
    RECT qc = {qx, by, qx + bw, by + rowH};
    cardBg(mem, qc);
    RECT qt = {qc.left + S(18), qc.top + S(12), qc.right - S(18),
               qc.top + S(40)};
    drawText(mem, tr(L"إعدادات سريعة", L"Quick settings"), qt, COL_TEXT, 15,
             1, align | DT_VCENTER);
    struct { const WCHAR *ar; const WCHAR *en; int on; int action; } qs[3] = {
        {L"التنبيهات", L"Alerts", g_notifyEnabled, ZA_NOTIFY},
        {L"الهدوء أثناء اللعب", L"Quiet in game", g_quietFs, ZA_QUIET},
        {L"التشغيل مع ويندوز", L"Start with Windows", autostartEnabled(),
         ZA_AUTOSTART},
    };
    for (int i = 0; i < 3; i++) {
        int ry = qc.top + S(50) + i * S(46);
        RECT row = {qc.left + S(12), ry, qc.right - S(12), ry + S(42)};
        RECT lr = g_langAr
            ? (RECT){row.left + S(64), ry, row.right - S(6), ry + S(42)}
            : (RECT){row.left + S(6), ry, row.right - S(64), ry + S(42)};
        drawText(mem, tr(qs[i].ar, qs[i].en), lr, RGB(220, 225, 232), 12, 0,
                 align | DT_VCENTER);
        RECT sw = g_langAr
            ? (RECT){row.left + S(6), ry + S(9), row.left + S(54), ry + S(33)}
            : (RECT){row.right - S(54), ry + S(9), row.right - S(6), ry + S(33)};
        drawSwitch(mem, sw, qs[i].on);
        addZone(row, qs[i].action, 0);
    }
    RECT qa = {qc.left + S(18), qc.bottom - S(34), qc.right - S(18),
               qc.bottom - S(10)};
    drawText(mem, tr(L"كل الإعدادات ‹", L"All settings >"), qa, COL_GREEN,
             12, 1, align | DT_VCENTER);
    addZone(qa, ZA_NAV, 1);
}

static void paintHelp(HDC mem, RECT rc, int pad) {
    paintHeader(mem, rc, pad, tr(L"مساعدة بسيطة", L"Simple help"));
    UINT al = g_langAr ? (DT_RIGHT | DT_RTLREADING) : DT_LEFT;
    static const WCHAR *stepsAr[6] = {
        L"وصّل ماوسك أو سماعتك بالكمبيوتر مثل ما تسوي دائمًا.",
        L"افتح WATTLY وبتشوف أجهزتك وبطاريتها في الرئيسية.",
        L"اضغط أي جهاز عشان تشوف تفاصيله وتتحكم فيه.",
        L"إذا قربت البطارية تخلص بيجيك تنبيه قبل ما يطفي الجهاز.",
        L"التحديث يوصلك داخل البرنامج، اضغطه وبيتحمل بنفسه.",
        L"اختصارات: أرقام 1 إلى 7 للتنقل، F5 للتحديث، Esc للرجوع."};
    static const WCHAR *stepsEn[6] = {
        L"Connect your mouse or headset as you always do.",
        L"Open WATTLY and see your devices and batteries at home.",
        L"Tap any device to see details and control it.",
        L"You get an alert before a battery runs out.",
        L"Updates arrive in-app; tap once and it downloads itself.",
        L"Shortcuts: keys 1-7 to navigate, F5 refresh, Esc back."};
    int y = S(84);
    {
        static const WCHAR *mAr[3] = {L"بسيط", L"متوسط", L"معقد"};
        static const WCHAR *mEn[3] = {L"Simple", L"Medium", L"Advanced"};
        int mw = (rc.right - pad * 2 - 2 * S(10)) / 3;
        for (int i = 0; i < 3; i++) {
            int x = g_langAr ? rc.right - pad - mw - i * (mw + S(10))
                             : pad + i * (mw + S(10));
            RECT chip = {x, y, x + mw, y + S(48)};
            drawChip(mem, chip, g_langAr ? mAr[i] : mEn[i],
                     g_mode == i, ZA_MODE_SET, i);
        }
        y += S(64);
    }
    for (int i = 0; i < 6; i++) {
        RECT card = {pad, y, rc.right - pad, y + S(72)};
        fillRound(mem, card, S(16), RGB(29, 31, 36));
        int nx = g_langAr ? card.right - S(44) : card.left + S(44);
        RECT num = {nx - S(22), y + S(14), nx + S(22), y + S(58)};
        fillRound(mem, num, S(22), accentColor());
        WCHAR n[4]; _snwprintf(n, 4, L"%d", i + 1);
        drawText(mem, n, num, RGB(17, 19, 24), 18, 1,
                 DT_CENTER | DT_VCENTER);
        RECT trr = g_langAr
            ? (RECT){card.left + S(24), y + S(10), card.right - S(84),
                     y + S(62)}
            : (RECT){card.left + S(84), y + S(10), card.right - S(24),
                     y + S(62)};
        drawText(mem, g_langAr ? stepsAr[i] : stepsEn[i], trr,
                 RGB(234, 232, 224), 15, 0, al | DT_VCENTER | DT_WORDBREAK);
        y += S(88);
    }
    drawRow(mem, rc, pad, y,
            tr(L"يشتغل تلقائيًا مع ويندوز", L"Start with Windows"),
            onOff(autostartEnabled()), ZA_AUTOSTART, 0);
    y += S(68);
    RECT note = {pad, y, rc.right - pad, y + S(64)};
    drawText(mem,
             tr(L"إذا طلع لك تحذير ويندوز عند أول تشغيل: اضغط More info ثم "
                L"Run anyway. هذا طبيعي للبرامج الجديدة.",
                L"If Windows warns on first run: tap More info, then "
                L"Run anyway. Normal for new apps."),
             note, RGB(168, 175, 188), 13, 0, al | DT_WORDBREAK);
}
static void paintWizard(HDC mem, RECT rc, int pad) {
    UINT al = g_langAr ? (DT_RIGHT | DT_RTLREADING) : DT_LEFT;
    static const WCHAR *titlesAr[6] = {
        L"أهلًا بك في WATTLY", L"كيف تبي تجربتك؟", L"اختر لونك",
        L"نسبة البطارية على الشاشة", L"شكل النسبة ومكانها",
        L"آخر خطوة"};
    static const WCHAR *titlesEn[6] = {
        L"Welcome to WATTLY", L"How do you want it?", L"Pick your color",
        L"On-screen battery", L"Shape and position", L"Last step"};
    static const WCHAR *subsAr[6] = {
        L"بنخصص البرنامج على ذوقك في ثواني، وتقدر تغيّر كل شيء بعدين من الإعدادات.",
        L"بسيط للمبتدئ، متوسط للاستخدام اليومي، معقد للي يبي كل التفاصيل.",
        L"اللون بينطبق على كل الواجهة.",
        L"مربع صغير يوريك أقل بطارية، ويختفي تلقائيًا حماية لشاشات OLED.",
        L"اختر الشكل، والمكان من الإعدادات أي وقت.",
        L"يشتغل مع ويندوز تلقائيًا؟"};
    static const WCHAR *subsEn[6] = {
        L"Personalize in seconds; change anything later in settings.",
        L"Simple for beginners, medium daily, advanced for details.",
        L"Applies across the whole interface.",
        L"A small badge for your lowest battery; auto-hides for OLED.",
        L"Pick a shape; position anytime in settings.",
        L"Start automatically with Windows?"};
    int step = g_wizStep;
    RECT trr = {pad, S(64), rc.right - pad, S(116)};
    drawText(mem, g_langAr ? titlesAr[step] : titlesEn[step], trr,
             RGB(234,232,224), 30, 1, al | DT_VCENTER);
    RECT sr = {pad, S(116), rc.right - pad, S(160)};
    drawText(mem, g_langAr ? subsAr[step] : subsEn[step], sr,
             RGB(146,153,165), 15, 0, al | DT_WORDBREAK);
    // progress dots
    for (int i = 0; i < 6; i++) {
        int cx = g_langAr ? rc.right - pad - S(14) - i * S(30)
                          : pad + S(14) + i * S(30);
        RECT dot = {cx - S(7), S(178), cx + S(7), S(192)};
        fillRound(mem, dot, S(7),
                  i <= step ? accentColor() : RGB(58,58,58));
    }
    static const WCHAR *optsAr[6][4] = {
        {L"ابدأ التخصيص", NULL, NULL, NULL},
        {L"بسيط", L"متوسط", L"معقد", NULL},
        {L"ليموني", L"أزرق", L"بنفسجي", L"كهرماني"},
        {L"مفعّلة", L"مطفأة", NULL, NULL},
        {L"حلقة", L"حبة", L"شريط", L"رقم فقط"},
        {L"نعم، شغّله مع ويندوز", L"لا، أشغّله بنفسي", NULL, NULL}};
    static const WCHAR *optsEn[6][4] = {
        {L"Start personalizing", NULL, NULL, NULL},
        {L"Simple", L"Medium", L"Advanced", NULL},
        {L"Lime", L"Blue", L"Violet", L"Amber"},
        {L"On", L"Off", NULL, NULL},
        {L"Ring", L"Pill", L"Bar", L"Number only"},
        {L"Yes, start with Windows", L"No, I will open it", NULL, NULL}};
    int sel = step == 1 ? g_mode : step == 2 ? g_theme
              : step == 3 ? (g_overlayOn ? 0 : 1)
              : step == 4 ? g_overlayShape
              : step == 5 ? (autostartEnabled() ? 0 : 1) : -1;
    int y = S(224);
    for (int i = 0; i < 4; i++) {
        const WCHAR *label = g_langAr ? optsAr[step][i] : optsEn[step][i];
        if (!label) continue;
        RECT card = {pad, y, rc.right - pad, y + S(68)};
        fillRound(mem, card, S(16),
                  sel == i ? accentColor() : RGB(29,33,42));
        drawText(mem, label, card,
                 sel == i ? RGB(17,19,24) : RGB(234,232,224), 17,
                 sel == i, DT_CENTER | DT_VCENTER |
                               (g_langAr ? DT_RTLREADING : 0));
        addZone(card, ZA_WIZ_OPT, i);
        y += S(84);
    }
    // next / back
    RECT next = g_langAr
        ? (RECT){pad, rc.bottom - S(96), pad + S(180), rc.bottom - S(44)}
        : (RECT){rc.right - pad - S(180), rc.bottom - S(96),
                 rc.right - pad, rc.bottom - S(44)};
    fillRound(mem, next, S(14), accentColor());
    drawText(mem,
             step == 5 ? tr(L"ابدأ الاستخدام", L"Start using")
                       : tr(L"التالي", L"Next"),
             next, RGB(17,19,24), 16, 1,
             DT_CENTER | DT_VCENTER | (g_langAr ? DT_RTLREADING : 0));
    addZone(next, ZA_WIZ_NEXT, 0);
    if (step > 0) {
        RECT back = g_langAr
            ? (RECT){rc.right - pad - S(140), rc.bottom - S(96),
                     rc.right - pad, rc.bottom - S(44)}
            : (RECT){pad, rc.bottom - S(96), pad + S(140),
                     rc.bottom - S(44)};
        fillRound(mem, back, S(14), RGB(29,33,42));
        drawText(mem, tr(L"رجوع", L"Back"), back, RGB(234,232,224), 15, 0,
                 DT_CENTER | DT_VCENTER |
                     (g_langAr ? DT_RTLREADING : 0));
        addZone(back, ZA_WIZ_BACK, 0);
    }
}
static void paint(HWND hwnd) {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(hwnd, &ps);
    RECT rc; GetClientRect(hwnd, &rc);
    HDC mem = CreateCompatibleDC(dc);
    HBITMAP bmp = CreateCompatibleBitmap(dc, rc.right, rc.bottom);
    HGDIOBJ ob = SelectObject(mem, bmp);
    SetBkMode(mem, TRANSPARENT);
    HBRUSH bg = CreateSolidBrush(RGB(16, 17, 20));
    FillRect(mem, &rc, bg); DeleteObject(bg);
    g_zoneCount = 0;
    RECT content;
    paintTopBar(mem, rc, &content);
    int pad = S(18);
    int contentW = content.right - content.left;
    int innerW = contentW > S(980) ? S(980) : contentW;
    int centerOff = (contentW - innerW) / 2;
    RECT inner = {0, 0, innerW, content.bottom - content.top};
    int slidePx = (int)(g_slide * g_slide * S(42)) * (g_langAr ? -1 : 1);
    g_zoneOffX = content.left + centerOff + slidePx;
    g_zoneOffY = content.top;
    SetViewportOrgEx(mem, content.left + centerOff + slidePx, content.top, NULL);
    if (g_view == 0) paintHome(mem, inner);
    else if (g_view == 6) paintDashboard(mem, inner, 1);
    else if (g_view == 3) paintHistory(mem, inner, pad);
    else if (g_view == 4) paintLogs(mem, inner, pad);
    else if (g_view == 5) paintMouse(mem, inner, pad);
    else if (g_view == 7) paintConnections(mem, inner, pad);
    else if (g_view == 8) paintNotifications(mem, inner, pad);
    else if (g_view == 9) paintHelp(mem, inner, pad);
    else if (g_view == 10) paintWizard(mem, inner, pad);
    else paintSettings(mem, inner, pad);
    SetViewportOrgEx(mem, 0, 0, NULL);
    g_zoneOffX = 0; g_zoneOffY = 0;
    {
        DWORD el = GetTickCount() - g_startTick;
        if (g_startTick && el < 1900) {
            float t = el / 1900.0f;
            float ease = 1 - (1 - t) * (1 - t) * (1 - t);
            int alpha = (int)(255 * (1 - ease));
            HDC tmp = CreateCompatibleDC(dc);
            HBITMAP tb = CreateCompatibleBitmap(dc, rc.right, rc.bottom);
            HGDIOBJ tob = SelectObject(tmp, tb);
            HBRUSH bb = CreateSolidBrush(RGB(18, 19, 22));
            FillRect(tmp, &rc, bb); DeleteObject(bb);
            int cx = rc.right / 2, cy = rc.bottom / 2;
            int r = (int)(S(54) * (0.7f + 0.3f * ease));
            RECT logo = {cx - r, cy - r, cx + r, cy + r};
            fillRound(tmp, logo, S(24), RGB(29, 31, 36));
            RECT bt = {cx - S(120), cy + r + S(16), cx + S(120),
                       cy + r + S(52)};
            drawText(tmp, L"WATTLY", bt, RGB(255,255,255), 22, 1,
                     DT_CENTER | DT_VCENTER);
            BLENDFUNCTION bf = {AC_SRC_OVER, 0, (BYTE)alpha, 0};
            AlphaBlend(mem, 0, 0, rc.right, rc.bottom, tmp, 0, 0,
                       rc.right, rc.bottom, bf);
            SelectObject(tmp, tob); DeleteObject(tb); DeleteDC(tmp);
            startAnim();
        }
    }
    BitBlt(dc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
    SelectObject(mem, ob); DeleteObject(bmp); DeleteDC(mem);
    EndPaint(hwnd, &ps);
}


static void resizeWindow(void) {
    static int sized = 0;
    if (sized) { InvalidateRect(g_hwnd, NULL, FALSE); return; }
    sized = 1;
    RECT wr = {0, 0, S(1020), S(760)};
    AdjustWindowRect(&wr, GetWindowLongW(g_hwnd, GWL_STYLE), FALSE);
    SetWindowPos(g_hwnd, NULL, 0, 0, wr.right - wr.left, wr.bottom - wr.top,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

static void doRefresh(void) {
    if (!g_hwnd) { refreshDevices(); return; }
    if (InterlockedCompareExchange(&g_scanBusy, 1, 0) != 0) return;
    HANDLE t = CreateThread(NULL, 0, scanThread, NULL, 0, NULL);
    if (t) CloseHandle(t);
    else { InterlockedExchange(&g_scanBusy, 0); refreshDevices(); }
    InvalidateRect(g_hwnd, NULL, FALSE);
}
static void applyScan(void) {
    mergeFresh(g_fresh, g_freshN);
    SYSTEMTIME st; GetLocalTime(&st);
    startAnim();
    if (g_overlay) {
        int low = lowestPercent();
        if (low != g_prevLowest) { g_prevLowest = low; placeOverlay(); }
        InvalidateRect(g_overlay, NULL, FALSE);
    }
    _snwprintf(g_lastUpdate, 32, L"%02d:%02d:%02d",
               st.wHour, st.wMinute, st.wSecond);
    recordHistory();
    updateTray();
    checkLowBattery();
    resizeWindow();
    InvalidateRect(g_hwnd, NULL, FALSE);
}

static void showWindow(void) {
    ShowWindow(g_hwnd, SW_SHOW);
    SetForegroundWindow(g_hwnd);
}

static void trayMenu(HWND hwnd) {
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, IDM_OPEN, tr(L"فتح", L"Open"));
    AppendMenuW(menu, MF_STRING, IDM_REFRESH, tr(L"تحديث الآن", L"Refresh now"));
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING | (autostartEnabled() ? MF_CHECKED : 0),
                IDM_AUTOSTART, tr(L"التشغيل مع ويندوز", L"Start with Windows"));
    AppendMenuW(menu, MF_STRING | (g_notifyEnabled ? MF_CHECKED : 0),
                IDM_NOTIFY, tr(L"تنبيه عند انخفاض البطارية", L"Low battery alerts"));
    AppendMenuW(menu, MF_STRING, IDM_SETTINGS, tr(L"الإعدادات", L"Settings"));
    AppendMenuW(menu, MF_STRING, IDM_LANG, g_langAr ? L"English" : L"العربية");
    AppendMenuW(menu, MF_STRING, IDM_DIAG, tr(L"حفظ تقرير تشخيص", L"Save diagnostic report"));
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING, IDM_QUIT, tr(L"خروج", L"Exit"));
    POINT pt; GetCursorPos(&pt);
    SetForegroundWindow(hwnd);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, NULL);
    DestroyMenu(menu);
}

static void handleZone(HWND hwnd, int action, int idx) {
    Device *d = (g_sel >= 0 && g_sel < g_count) ? &g_dev[g_sel] : NULL;
    switch (action) {
    case ZA_REFRESH: doRefresh(); return;
    case ZA_CARD: g_devTab = 0; setView(2, idx); return;
    case ZA_DEVTAB: g_devTab = idx; setView(2, g_sel); return;
    case ZA_GENERAL: setView(1, -1); return;
    case ZA_BACK:
        if (g_view == 5 && g_sel >= 0) { setView(2, g_sel); return; }
        if (g_view == 2) { setView(6, -1); return; }
        setView(0, -1); doRefresh(); return;
    case ZA_NAV:
        if (idx == 5) {
            int found = -1;
            for (int i = 0; i < g_count; i++)
                if (g_dev[i].pid[0] && !g_dev[i].hidden) { found = i; break; }
            if (found >= 0) {
                setView(5, found);
                mouseAsync(found, 0, 0, 0, 0, NULL, NULL, 0, 0);
                InvalidateRect(hwnd, NULL, FALSE);
            } else {
                setView(5, -1);
            }
            return;
        }
        setView(idx, idx == 2 ? g_sel : -1);
        if (idx == 0 || idx == 6) doRefresh();
        return;
    case ZA_NAME_SAVE:
        if (d && g_editName) {
            WCHAR buf[128] = L"";
            GetWindowTextW(g_editName, buf, 128);
            // trim spaces
            WCHAR *start = buf;
            while (*start == L' ') start++;
            size_t len = wcslen(start);
            while (len && start[len - 1] == L' ') start[--len] = 0;
            copyW(d->displayName, 128, len ? start : d->name);
            saveDeviceSettings(d);
            updateTray();
        }
        break;
    case ZA_SHAPE:
        if (d) {
            int cur = d->shapeOverride; // -1 auto, 0..4
            d->shapeOverride = cur >= 5 ? -1 : cur + 1;
            saveDeviceSettings(d);
        }
        break;
    case ZA_COLOR:
        if (d) { d->colorIdx = (d->colorIdx + 1) % 6; saveDeviceSettings(d); }
        break;
    case ZA_DEV_THRESH_MINUS:
        if (d) {
            int cur = d->threshold < 0 ? g_threshold : d->threshold;
            cur -= 5;
            d->threshold = cur < 5 ? -1 : cur;
            saveDeviceSettings(d);
        }
        break;
    case ZA_DEV_THRESH_PLUS:
        if (d) {
            int cur = d->threshold < 0 ? g_threshold : d->threshold;
            cur += 5; if (cur > 50) cur = 50;
            d->threshold = cur;
            saveDeviceSettings(d);
        }
        break;
    case ZA_DEV_ALERTS:
        if (d) { d->alertOff = !d->alertOff; saveDeviceSettings(d); }
        break;
    case ZA_PIN:
        if (d) {
            int on = !d->pinned;
            for (int i = 0; i < g_count; i++)
                if (g_dev[i].pinned) {
                    g_dev[i].pinned = 0;
                    saveDeviceSettings(&g_dev[i]);
                }
            d->pinned = on;
            saveDeviceSettings(d);
            updateTray();
        }
        break;
    case ZA_HIDE:
        if (d) { d->hidden = !d->hidden; saveDeviceSettings(d); updateTray(); }
        break;
    case ZA_AUTOSTART: setAutostart(!autostartEnabled()); break;
    case ZA_NOTIFY: g_notifyEnabled = !g_notifyEnabled; saveSettings(); break;
    case ZA_THRESH_MINUS:
        g_threshold -= 5; if (g_threshold < 5) g_threshold = 5;
        saveSettings(); break;
    case ZA_THRESH_PLUS:
        g_threshold += 5; if (g_threshold > 50) g_threshold = 50;
        saveSettings(); break;
    case ZA_FULL: g_fullNotify = !g_fullNotify; saveSettings(); break;
    case ZA_QUIET: g_quietFs = !g_quietFs; saveSettings(); break;
    case ZA_LANG:
        g_langSetting = (g_langSetting + 1) % 3;
        g_langAr = g_langSetting == 1 ||
                   (g_langSetting == 0 &&
                    PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_ARABIC);
        saveSettings();
        setView(g_view, g_sel); // rebuild edit alignment
        break;
    case ZA_REFRESH_RATE: {
        static const int rates[4] = {30, 60, 120, 300};
        int i = 0;
        while (i < 4 && rates[i] != g_refreshSec) i++;
        g_refreshSec = rates[(i + 1) % 4];
        saveSettings();
        SetTimer(hwnd, ID_TIMER, g_refreshSec * 1000, NULL);
        break;
    }
    case ZA_DIAG: writeDiagnostic(); break;
    case ZA_HISTORY: setView(3, -1); return;
    case ZA_HIST_DEV: {
        int nv = 0;
        for (int i = 0; i < g_count; i++) if (!g_dev[i].hidden) nv++;
        if (nv > 0) g_histSel = (g_histSel + 1) % nv;
        break;
    }
    case ZA_DISCONNECT:
        g_disconnectNotify = !g_disconnectNotify; saveSettings(); break;
    case ZA_EXPORT_CSV: exportHistory(0); break;
    case ZA_UPDATE: {
        if ((wcsstr(g_updateStatus, L"تحديث جديد") ||
             wcsstr(g_updateStatus, L"available")) && g_updateUrl[0]) {
            copyW(g_updateStatus, 128,
                  tr(L"جارٍ تحميل التحديث...", L"Downloading update..."));
            HANDLE th = CreateThread(NULL, 0, downloadThread, NULL, 0, NULL);
            if (th) CloseHandle(th);
        } else checkUpdate();
        break;
    }
    case ZA_ABOUT: showAbout(hwnd); break;
    case ZA_MODE: g_mode = (g_mode + 1) % 3; saveSettings(); break;
    case ZA_MODE_SET: g_mode = idx; saveSettings(); break;
    case ZA_WIZARD: g_wizStep = 0; setView(10, -1); return;
    case ZA_WIZ_OPT:
        if (g_wizStep == 1) g_mode = idx;
        else if (g_wizStep == 2) g_theme = idx;
        else if (g_wizStep == 3) { g_overlayOn = idx == 0; placeOverlay(); }
        else if (g_wizStep == 4) { g_overlayShape = idx; placeOverlay(); }
        else if (g_wizStep == 5) setAutostart(idx == 0);
        saveSettings();
        if (g_wizStep == 0) g_wizStep = 1;
        break;
    case ZA_WIZ_NEXT:
        if (g_wizStep >= 5) { g_wizStep = 0; setView(0, -1); return; }
        g_wizStep++;
        break;
    case ZA_WIZ_BACK:
        if (g_wizStep > 0) g_wizStep--;
        break;
    case ZA_OVERLAY_SHAPE:
        g_overlayShape = (g_overlayShape + 1) % 4; saveSettings();
        placeOverlay(); break;
    case ZA_THEME: g_theme = (g_theme + 1) % 4; saveSettings(); break;
    case ZA_OVERLAY:
        g_overlayOn = !g_overlayOn; saveSettings(); placeOverlay(); break;
    case ZA_OVERLAY_POS:
        g_overlayPos = (g_overlayPos + 1) % 4; saveSettings();
        placeOverlay(); break;
    case ZA_EXPORT_JSON: exportHistory(1); break;
    case ZA_LOGS: setView(4, -1); return;
    case ZA_MOUSE:
        if (d) { setView(5, g_sel); mouseAsync(g_sel, 0, 0, 0, 0, NULL, NULL, 0, 0); }
        break;
    case ZA_MOUSE_CARD:
        if (idx >= 0 && idx < g_count) {
            setView(5, idx);
            mouseAsync(idx, 0, 0, 0, 0, NULL, NULL, 0, 0);
        }
        return;
    case ZA_DPI_MINUS: case ZA_DPI_PLUS: case ZA_DPI_PRESET:
        if (d) {
            int dpi = d->dpi > 0 ? d->dpi : 800;
            if (action == ZA_DPI_MINUS) dpi -= 100;
            else if (action == ZA_DPI_PLUS) dpi += 100;
            else if (idx > 0) dpi = idx;
            else {
                static const int presets[5] = {400, 800, 1600, 3200, 6400};
                int i = 0;
                while (i < 5 && presets[i] <= dpi) i++;
                dpi = presets[i % 5];
            }
            if (dpi < 100) dpi = 100;
            if (dpi > 35000) dpi = 35000;
            BYTE args[7] = {0, (BYTE)(dpi >> 8), (BYTE)dpi,
                            (BYTE)(dpi >> 8), (BYTE)dpi, 0, 0};
            mouseAsync(g_sel, 1, 0x04, 0x05, 7, args, L"DPI", 0, dpi);
        }
        break;
    case ZA_STAGE:
        if (d && idx >= 0 && idx < 5) {
            g_stageSel = idx;
            d->activeStage = idx;
            if (d->protocol == 1 && d->stagesFromMouse)
                mouseAsync(g_sel, 1, 0x04, 0x06, 0, NULL,
                           tr(L"مراحل DPI", L"DPI stages"), 4,
                           d->stages[idx]);
            else
                handleZone(hwnd, ZA_DPI_PRESET, d->stages[idx]);
            return;
        }
        break;
    case ZA_STAGE_MOVE:
        if (d && idx != 0) {
            int j = g_stageSel + (idx > 0 ? 1 : -1);
            if (j >= 0 && j < 5) {
                int t = d->stages[g_stageSel];
                d->stages[g_stageSel] = d->stages[j];
                d->stages[j] = t;
                if (d->activeStage == g_stageSel) d->activeStage = j;
                else if (d->activeStage == j) d->activeStage = g_stageSel;
                g_stageSel = j;
                saveDeviceSettings(d);
                if (d->protocol == 1 && d->stagesFromMouse)
                    mouseAsync(g_sel, 1, 0x04, 0x06, 0, NULL,
                               tr(L"ترتيب المراحل", L"Stage order"), 4,
                               d->stages[d->activeStage]);
            }
        }
        break;
    case ZA_BACKUP:
        if (d) mouseAsync(g_sel, 1, 0, 0, 0, NULL,
                          tr(L"نسخة احتياطية", L"Backup"), 6, 0);
        break;
    case ZA_RESTORE:
        if (d && d->hasBackup)
            mouseAsync(g_sel, 1, 0, 0, 0, NULL,
                       tr(L"استرجاع النسخة", L"Restore backup"), 5, d->bakDpi);
        break;
    case ZA_STAGE_MINUS: case ZA_STAGE_PLUS:
        if (d) {
            int v = d->stages[g_stageSel] +
                    (action == ZA_STAGE_PLUS ? 100 : -100);
            if (v < 100) v = 100;
            if (v > 35000) v = 35000;
            d->stages[g_stageSel] = v;
            saveDeviceSettings(d);
            if (d->protocol == 1 && d->stagesFromMouse)
                mouseAsync(g_sel, 1, 0x04, 0x06, 0, NULL,
                           tr(L"مراحل DPI", L"DPI stages"), 4,
                           d->stages[d->activeStage]);
        }
        break;
    case ZA_POLLING:
        if (d) {
            int next = idx > 0 ? idx : d->polling == 125 ? 500
                       : d->polling == 500 ? 1000 : 125;
            BYTE code = next == 1000 ? 0x01 : next == 500 ? 0x02 : 0x08;
            mouseAsync(g_sel, 1, 0x00, 0x05, 1, &code,
                       tr(L"معدل الاستجابة", L"Polling rate"), 1, next);
        }
        break;
    case ZA_IDLE:
        if (d) {
            static const int mins[5] = {1, 3, 5, 10, 15};
            int cur = (d->idleSec + 30) / 60, i = 0;
            while (i < 5 && mins[i] <= cur) i++;
            int sec = (idx > 0 ? idx : mins[i % 5]) * 60;
            BYTE args[2] = {(BYTE)(sec >> 8), (BYTE)sec};
            mouseAsync(g_sel, 1, 0x07, 0x03, 2, args,
                       tr(L"النوم عند الخمول", L"Idle sleep"), 2, sec);
        }
        break;
    case ZA_LOWTHR_MINUS: case ZA_LOWTHR_PLUS:
        if (d) {
            int v = (d->lowThr >= 0 ? d->lowThr : 20) +
                    (action == ZA_LOWTHR_PLUS ? 5 : -5);
            if (v < 5) v = 5;
            if (v > 50) v = 50;
            BYTE code = (BYTE)((v * 255 + 50) / 100);
            mouseAsync(g_sel, 1, 0x07, 0x01, 1, &code,
                       tr(L"وضع توفير الطاقة في الماوس",
                          L"Mouse low-power mode"), 3, v);
        }
        break;
    default: break;
    }
    resizeWindow();
    InvalidateRect(hwnd, NULL, FALSE);
}

static LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == g_taskbarCreated && g_taskbarCreated != 0) {
        Shell_NotifyIconW(NIM_ADD, &g_nid);
        updateTray();
        return 0;
    }
    switch (msg) {
    case WM_SCAN_DONE:
        applyScan();
        return 0;
    case WM_MOUSE_DONE:
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case WM_CREATE: {
        BOOL animOn = TRUE;
        if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animOn, 0))
            g_reduceMotion = !animOn;
        g_hwnd = hwnd;
        memset(&g_nid, 0, sizeof(g_nid));
        g_nid.cbSize = sizeof(g_nid);
        g_nid.hWnd = hwnd;
        g_nid.uID = ID_TRAY;
        g_nid.uCallbackMessage = WM_TRAYICON;
        g_nid.uVersion = NOTIFYICON_VERSION_4;
        refreshDevices();
        g_trayIcon = makeTrayIcon(lowestPercent());
        g_nid.hIcon = g_trayIcon;
        g_nid.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE;
        copyW(g_nid.szTip, 128, tr(L"بطارية الأجهزة اللاسلكية", L"Wireless device battery"));
        Shell_NotifyIconW(NIM_ADD, &g_nid);
        Shell_NotifyIconW(NIM_SETVERSION, &g_nid);
        updateTray();
        SetTimer(hwnd, ID_TIMER, g_refreshSec * 1000, NULL);
        checkUpdate();
        resizeWindow();
        return 0;
    }
    case WM_TRAYICON:
        if (LOWORD(lp) == WM_LBUTTONUP || LOWORD(lp) == NIN_SELECT ||
            LOWORD(lp) == NIN_KEYSELECT) {
            if (IsWindowVisible(hwnd)) ShowWindow(hwnd, SW_HIDE);
            else { doRefresh(); showWindow(); }
        } else if (LOWORD(lp) == WM_RBUTTONUP ||
                   LOWORD(lp) == WM_CONTEXTMENU) {
            trayMenu(hwnd);
        }
        return 0;
    case WM_UPDATE_DONE:
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case WM_TIMER:
        if (wp == ID_ANIM) {
            if (g_overlay && g_overlayOn &&
                ((g_overlayUntil && GetTickCount() > g_overlayUntil) ||
                 (g_hwnd && IsWindowVisible(g_hwnd))))
                ShowWindow(g_overlay, SW_HIDE);
            int busy = animStep();
            if (g_startTick && GetTickCount() - g_startTick < 2000)
                busy = 1;
            if (!busy) KillTimer(hwnd, ID_ANIM);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        if (wp == ID_TIMER) {
            SetTimer(hwnd, ID_TIMER, g_refreshSec * 1000, NULL); // back to slow cadence
            doRefresh();
        }
        return 0;
    case WM_DEVICECHANGE:
        SetTimer(hwnd, ID_TIMER, 1500, NULL); // quick re-scan, then restore below
        return 0;
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDM_OPEN: doRefresh(); showWindow(); break;
        case IDM_REFRESH: doRefresh(); break;
        case IDM_AUTOSTART:
            setAutostart(!autostartEnabled());
            InvalidateRect(hwnd, NULL, FALSE);
            break;
        case IDM_NOTIFY:
            g_notifyEnabled = !g_notifyEnabled;
            saveSettings();
            break;
        case IDM_LANG:
            g_langAr = !g_langAr;
            g_langSetting = g_langAr ? 1 : 2;
            saveSettings();
            doRefresh();
            break;
        case IDM_SETTINGS: showWindow(); setView(1, -1); break;
        case IDM_DIAG: doRefresh(); writeDiagnostic(); break;
        case IDM_QUIT: DestroyWindow(hwnd); break;
        }
        return 0;
    case WM_KEYDOWN: {
        static const int navViews[7] = {0, 6, 7, 3, 4, 1, 9};
        if (wp >= '1' && wp <= '7') { setView(navViews[wp - '1'], -1); return 0; }
        if (wp == VK_F5 || (wp == 'R' && (GetKeyState(VK_CONTROL) & 0x8000))) { doRefresh(); return 0; }
        if (wp == VK_ESCAPE) { handleZone(hwnd, ZA_BACK, -1); return 0; }
        return 0;
    }
    case WM_LBUTTONDOWN: {
        POINT pt = {LOWORD(lp), HIWORD(lp)};
        if (g_view == 5 && g_sel >= 0 && g_sel < g_count &&
            PtInRect(&g_dpiSlider, pt)) {
            g_dragDpi = 1;
            SetCapture(hwnd);
            int w = g_dpiSlider.right - g_dpiSlider.left;
            int rel = pt.x - g_dpiSlider.left; // LTR numeric scale
            int dpi = 100 + rel * 6300 / (w > 0 ? w : 1);
            dpi = (dpi + 50) / 100 * 100;
            if (dpi < 100) dpi = 100;
            if (dpi > 6400) dpi = 6400;
            g_dragVal = dpi;
            g_dev[g_sel].dpi = dpi; // live preview while dragging
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }
        for (int i = g_zoneCount - 1; i >= 0; i--) {
            if (PtInRect(&g_zones[i].r, pt)) {
                handleZone(hwnd, g_zones[i].action, g_zones[i].idx);
                return 0;
            }
        }
        if (g_view != 0 && g_view != 6) return 0;
        if (PtInRect(&g_btnRefresh, pt)) doRefresh();
        else if (!IsRectEmpty(&g_btnBt) && PtInRect(&g_btnBt, pt)) {
            ShellExecuteW(NULL, L"open", L"ms-settings:bluetooth", NULL, NULL,
                          SW_SHOWNORMAL);
        }
        return 0;
    }
    case WM_MOUSEMOVE: {
        if (!g_dragDpi) {
            POINT pt = {LOWORD(lp), HIWORD(lp)};
            int hov = -1;
            for (int i = g_zoneCount - 1; i >= 0; i--)
                if (g_zones[i].action == ZA_CARD &&
                    PtInRect(&g_zones[i].r, pt)) { hov = g_zones[i].idx; break; }
            if (hov != g_hoverCard) {
                g_hoverCard = hov;
                SetCursor(LoadCursor(NULL, hov >= 0 ? IDC_HAND : IDC_ARROW));
                startAnim();
            }
        }
        if (g_dragDpi && g_sel >= 0 && g_sel < g_count) {
            POINT pt = {LOWORD(lp), HIWORD(lp)};
            int w = g_dpiSlider.right - g_dpiSlider.left;
            int rel = g_langAr ? g_dpiSlider.right - pt.x
                               : pt.x - g_dpiSlider.left;
            if (rel < 0) rel = 0;
            if (rel > w) rel = w;
            int dpi = 100 + rel * 6300 / (w > 0 ? w : 1);
            dpi = (dpi + 25) / 50 * 50;
            if (dpi < 100) dpi = 100;
            if (dpi > 6400) dpi = 6400;
            g_dragVal = dpi;
            g_dev[g_sel].dpi = dpi;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    }
    case WM_LBUTTONUP:
        if (g_dragDpi) {
            g_dragDpi = 0;
            ReleaseCapture();
            handleZone(hwnd, ZA_DPI_PRESET, g_dragVal); // write on release
        }
        return 0;
    case WM_CTLCOLOREDIT: {
        static HBRUSH editBg = NULL;
        if (!editBg) editBg = CreateSolidBrush(RGB(42, 47, 58));
        SetBkColor((HDC)wp, RGB(42, 47, 58));
        SetTextColor((HDC)wp, RGB(255, 255, 255));
        return (LRESULT)editBg;
    }
    case WM_SIZE:
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case WM_GETMINMAXINFO: {
        MINMAXINFO *mmi = (MINMAXINFO *)lp;
        mmi->ptMinTrackSize.x = S(900);
        mmi->ptMinTrackSize.y = S(620);
        return 0;
    }
    case WM_PAINT:
        paint(hwnd);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_DPICHANGED: {
        g_scale = HIWORD(wp) / 96.0f;
        RECT *r = (RECT *)lp;
        SetWindowPos(hwnd, NULL, r->left, r->top, r->right - r->left,
                     r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        resizeWindow();
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }
    case WM_CLOSE:
        ShowWindow(hwnd, SW_HIDE); // stay in tray
        return 0;
    case WM_DESTROY:
        KillTimer(hwnd, ID_TIMER);
        Shell_NotifyIconW(NIM_DELETE, &g_nid);
        if (g_trayIcon) DestroyIcon(g_trayIcon);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void showWindow(void);
static LRESULT CALLBACK overlayProc(HWND hwnd, UINT msg, WPARAM wp,
                                    LPARAM lp) {
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps; HDC dc = BeginPaint(hwnd, &ps);
        RECT rc; GetClientRect(hwnd, &rc);
        HBRUSH bg = CreateSolidBrush(RGB(18, 19, 22));
        FillRect(dc, &rc, bg); DeleteObject(bg);
        SetBkMode(dc, TRANSPARENT);
        int pct = lowestPercent();
        WCHAR t[16];
        if (pct >= 0) _snwprintf(t, 16, L"%d%%", pct);
        else copyW(t, 16, L"-");
        if (g_overlayShape == 0) {
            if (pct >= 0)
                drawRing(dc, rc.right / 2, rc.bottom / 2 - S(6), S(30), pct);
            RECT trr = {0, rc.bottom - S(30), rc.right, rc.bottom - S(4)};
            drawText(dc, t, trr, RGB(255,255,255), 14, 1,
                     DT_CENTER | DT_VCENTER);
        } else if (g_overlayShape == 1) {
            RECT pill = {S(4), S(4), rc.right - S(4), rc.bottom - S(4)};
            fillRound(dc, pill, S(22), RGB(29, 31, 36));
            drawText(dc, t, pill, accentColor(), 18, 1,
                     DT_CENTER | DT_VCENTER);
        } else if (g_overlayShape == 2) {
            RECT bar = {S(10), rc.bottom / 2 - S(7), rc.right - S(10),
                        rc.bottom / 2 + S(7)};
            fillRound(dc, bar, S(7), RGB(46, 51, 62));
            if (pct > 0) {
                RECT fill = bar;
                fill.right = bar.left + (bar.right - bar.left) * pct / 100;
                fillRound(dc, fill, S(7), levelColor(pct));
            }
            RECT trr = {0, S(6), rc.right, S(34)};
            drawText(dc, t, trr, RGB(255,255,255), 15, 1,
                     DT_CENTER | DT_VCENTER);
        } else {
            drawText(dc, t, rc, levelColor(pct < 0 ? 100 : pct), 16, 1,
                     DT_CENTER | DT_VCENTER);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == WM_LBUTTONDOWN) { showWindow(); return 0; }
    return DefWindowProcW(hwnd, msg, wp, lp);
}
static void placeOverlay(void) {
    if (!g_overlay) return;
    if (!g_overlayOn) { ShowWindow(g_overlay, SW_HIDE); return; }
    if (g_hwnd && IsWindowVisible(g_hwnd)) {
        ShowWindow(g_overlay, SW_HIDE); // not over WATTLY itself
        return;
    }
    g_overlayUntil = GetTickCount() + 7000; // auto-hide: OLED safe
    RECT wa;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    int w = g_overlayShape == 1 ? S(132) : g_overlayShape == 3 ? S(76)
                                                                : S(96);
    int h = g_overlayShape == 1 ? S(48) : g_overlayShape == 3 ? S(40)
                                                               : S(104);
    int m = S(16) + (int)((GetTickCount() / 60000) % 3) * S(2); // pixel shift
    int x = (g_overlayPos == 1 || g_overlayPos == 3)
                ? wa.right - w - m : wa.left + m;
    int y = g_overlayPos >= 2 ? wa.bottom - h - m : wa.top + m;
    SetWindowPos(g_overlay, HWND_TOPMOST, x, y, w, h,
                 SWP_SHOWWINDOW | SWP_NOACTIVATE);
    InvalidateRect(g_overlay, NULL, FALSE);
}
int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, LPWSTR cmd, int show) {
    (void)prev; (void)show;
    g_inst = inst;
    // single instance: second launch just shows the window
    HANDLE mutex = CreateMutexW(NULL, TRUE, L"WirelessBatteryMonitor.Single");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND existing = FindWindowW(L"WirelessBatteryMonitorWnd", NULL);
        if (existing) {
            ShowWindow(existing, SW_SHOW);
            SetForegroundWindow(existing);
        }
        return 0;
    }
    // DPI awareness (Win10 1703+), harmless elsewhere
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    typedef BOOL (WINAPI *PFN_DpiCtx)(HANDLE);
    PFN_DpiCtx pDpi = (PFN_DpiCtx)GetProcAddress(user32, "SetProcessDpiAwarenessContext");
    if (pDpi) pDpi((HANDLE)-4 /*PER_MONITOR_AWARE_V2*/);

    loadSettings();
    if (g_langSetting == 1) g_langAr = 1;
    else if (g_langSetting == 2) g_langAr = 0;
    else g_langAr = (PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_ARABIC);
    g_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");

    WNDCLASSW wc; memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = wndProc;
    wc.hInstance = inst;
    wc.lpszClassName = L"WirelessBatteryMonitorWnd";
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    RegisterClassW(&wc);

    // initial scale from primary monitor DPI
    HDC dc = GetDC(NULL);
    int dpi = GetDeviceCaps(dc, LOGPIXELSX);
    ReleaseDC(NULL, dc);
    if (dpi >= 72) g_scale = dpi / 96.0f;

    HWND hwnd = CreateWindowExW(0, wc.lpszClassName,
        L"WATTLY",
        WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT, S(440), S(420),
        NULL, NULL, inst, NULL);
    if (!hwnd) return 1;
    g_startTick = GetTickCount();
    {
        WNDCLASSW oc; memset(&oc, 0, sizeof(oc));
        oc.lpfnWndProc = overlayProc;
        oc.hInstance = inst;
        oc.lpszClassName = L"WattlyOverlay";
        oc.hCursor = LoadCursorW(NULL, IDC_HAND);
        RegisterClassW(&oc);
        g_overlay = CreateWindowExW(
            WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED |
                WS_EX_NOACTIVATE,
            oc.lpszClassName, L"WATTLY", WS_POPUP, 0, 0, S(96), S(104),
            NULL, NULL, inst, NULL);
        if (g_overlay) {
            SetLayeredWindowAttributes(g_overlay, 0, 238, LWA_ALPHA);
            ShowWindow(g_overlay, SW_HIDE); // shown later, never over WATTLY
        }
    }

    // dark title bar + rounded corners where supported
    HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
    if (dwm) {
        typedef HRESULT (WINAPI *PFN_DwmAttr)(HWND, DWORD, LPCVOID, DWORD);
        PFN_DwmAttr fn = (PFN_DwmAttr)GetProcAddress(dwm, "DwmSetWindowAttribute");
        if (fn) {
            BOOL dark = TRUE; fn(hwnd, 20, &dark, sizeof(dark));
            int round = 2; fn(hwnd, 33, &round, sizeof(round));
        }
        FreeLibrary(dwm);
    }

    int startInTray = cmd && containsI(cmd, L"/tray");
    {
        HKEY k; DWORD done = 0, sz = sizeof(done);
        int chosen = 0;
        if (RegOpenKeyExW(HKEY_CURRENT_USER,
                          L"Software\\WirelessBatteryMonitor", 0, KEY_READ,
                          &k) == ERROR_SUCCESS) {
            chosen = RegQueryValueExW(k, L"WizardVersion", NULL, NULL,
                                      (BYTE *)&done, &sz) == ERROR_SUCCESS &&
                     done >= 46;
            RegCloseKey(k);
        }
        if (!chosen && !startInTray) {
            // mark after showing; user picks on help page
            if (RegCreateKeyExW(HKEY_CURRENT_USER,
                                L"Software\\WirelessBatteryMonitor", 0, NULL,
                                0, KEY_WRITE, NULL, &k, NULL) ==
                ERROR_SUCCESS) {
                DWORD one = 46;
                RegSetValueExW(k, L"WizardVersion", 0, REG_DWORD,
                               (BYTE *)&one, sizeof(one));
                RegCloseKey(k);
            }
            g_view = 10;
        }
    }
    if (!startInTray) {
        showWindow();
        HKEY k; DWORD done = 0, sz = sizeof(done);
        int asked = 0;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\WirelessBatteryMonitor",
                          0, KEY_READ, &k) == ERROR_SUCCESS) {
            asked = RegQueryValueExW(k, L"FirstRunDone", NULL, NULL,
                                     (BYTE *)&done, &sz) == ERROR_SUCCESS && done;
            RegCloseKey(k);
        }
        if (!asked) {
            setView(9, -1);
            int ans = MessageBoxW(hwnd,
                tr(L"تبغى التطبيق يشتغل تلقائيًا مع ويندوز؟\nتقدر تغيّرها أي وقت من الإعدادات.",
                   L"Start automatically with Windows?\nYou can change this anytime in settings."),
                L"WATTLY",
                MB_YESNO | MB_ICONQUESTION | (g_langAr ? MB_RTLREADING : 0));
            setAutostart(ans == IDYES);
            if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\WirelessBatteryMonitor",
                                0, NULL, 0, KEY_WRITE, NULL, &k, NULL) == ERROR_SUCCESS) {
                DWORD one = 1;
                RegSetValueExW(k, L"FirstRunDone", 0, REG_DWORD,
                               (BYTE *)&one, sizeof(one));
                RegCloseKey(k);
            }
            InvalidateRect(hwnd, NULL, FALSE);
        }
    }

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (mutex) CloseHandle(mutex);
    return (int)msg.wParam;
}
