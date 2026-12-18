// Pure protocol decoders (unit-tested in tests/test_decoders.c)
#pragma once
#ifdef _WIN32
#include <windows.h>
#else
typedef unsigned char BYTE;
#endif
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
    if (n < 5 || r[0] != 0x08 || r[1] != 0x04 || r[2] > 100) return -1;
    if (charging) *charging = r[3] ? 1 : 0;
    return r[2];
}
static int decodeEndgameBattery(const BYTE *r, int n) {
    if (n < 17 || r[0] != 0xA1 || r[1] != 0x01 || r[16] > 100) return -1;
    return r[16];
}
static int decodeLogiBattery(int feature, const BYTE *p, int *charging) {
    if (feature == 0x1004 || feature == 0x1000) {
        if (p[0] > 100) return -1;
        if (charging) *charging = (p[2] >= 1 && p[2] <= 4) ? 1 : 0;
        return p[0];
    }
    if (feature == 0x1001) {
        int mv = (p[0] << 8) | p[1];
        if (mv < 3000 || mv > 4500) return -1;
        if (charging) *charging = p[2] ? 1 : 0;
        int pct = (mv - 3400) * 100 / 800;
        return pct < 0 ? 0 : pct > 100 ? 100 : pct;
    }
    return -1;
}

// ---- Compx family v2 (VID 25A7 receivers: Redragon/Ajazz/AULA OEM) ----
// Feature request 0x08 cmd, input reply 0x09 cmd, percent byte 6,
// charging byte 7 (report-id counted). Checksum byte 16 = 0x55 - sum(0..15).
static int decodeCompxBatteryV2(const unsigned char *r, int len,
                                int *percent, int *charging) {
    if (!r || len < 8 || r[0] != 0x09 || r[1] != 0x04) return 0;
    if (len >= 17) {
        unsigned int sum = 0;
        for (int i = 0; i < 16; i++) sum += r[i];
        if (((0x55 - sum) & 0xFF) != r[16]) return 0;
    }
    if (r[6] > 100) return 0;
    *percent = r[6];
    *charging = r[7] ? 1 : 0;
    return 1;
}
static int decodeCompxOnlineV2(const unsigned char *r, int len, int *online) {
    if (!r || len < 8 || r[0] != 0x09 || r[1] != 0x03) return 0;
    *online = r[6] ? 1 : 0;
    return 1;
}
// ---- HyperX Pulsefire Haste Wireless (03F0:028E / 048E) ----
// Output 0x51 on FF00:0001, reply echoes 0x51, percent next-but-3,
// charging byte after percent (0 drain, 1 charging, 2 full-wired).
static int decodeHyperXBattery(const unsigned char *r, int len,
                               int *percent, int *charging) {
    if (!r || len < 6) return 0;
    int base = -1;
    if (r[0] == 0x51) base = 0;
    else if (len >= 7 && r[1] == 0x51) base = 1;
    if (base < 0 || r[base + 4] > 100) return 0;
    *percent = r[base + 4];
    *charging = r[base + 5] ? 1 : 0;
    return 1;
}
// ---- Sinowealth family (Lamzu/Glorious/WLmouse/ATK/VXE/VGN OEM) ----
// Feature report, request .. 02 02 00 83, reply status A1/A2 done,
// echo 0x83, then charging, then percent. Two documented offsets.
static int decodeSinowealthBattery(const unsigned char *r, int len,
                                   int *percent, int *charging) {
    if (!r || len < 9) return 0;
    int echo = -1;
    if (r[5] == 0x83 && (r[0] == 0xA1 || r[0] == 0xA2)) echo = 5;
    else if (r[6] == 0x83 && (r[1] == 0xA1 || r[1] == 0xA2)) echo = 6;
    else if (r[5] == 0x83 && r[1] == 0x83) echo = 5;
    if (echo < 0 || echo + 2 >= len || r[echo + 2] > 100) return 0;
    *charging = r[echo + 1] ? 1 : 0;
    *percent = r[echo + 2];
    return 1;
}
// ---- Keychron / Lemokey mice (3434 / 362D, FFC1:0001) ----
// Output B3 06, reply B4 06, percent byte 20; >100 means charging.
static int decodeKeychronBattery(const unsigned char *r, int len,
                                 int *percent, int *charging) {
    if (!r || len < 21 || r[0] != 0xB4 || r[1] != 0x06) return 0;
    int v = r[20];
    if (v > 100) { *percent = 100; *charging = 1; return 1; }
    *percent = v;
    *charging = 0;
    return 1;
}
