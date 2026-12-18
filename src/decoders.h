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
