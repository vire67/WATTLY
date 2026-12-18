// Unit tests for vendor protocol decoders. The decoder bodies are copied
// verbatim from src/main.c (pure functions, no Win32) so packet parsing
// is verified against documented frame layouts.
#include <stdio.h>
#include <string.h>
typedef unsigned char BYTE;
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
static int decodeLogiBattery(int feature, const BYTE *p, int *charging) {
    if (feature == 0x1004) {
        if (p[0] > 100) return -1;
        if (charging) *charging = (p[2] == 1 || p[2] == 2) ? 1 : 0;
        return p[0];
    }
    if (feature == 0x1000) {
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
static int fails = 0;
#define CHECK(cond) do { if (!(cond)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); fails++; } } while (0)
int main(void) {
    int ch = -1;
    BYTE steelFull[2] = {0xD2, 0x95};      // charging, level 21 -> 100
    CHECK(decodeSteelBattery(steelFull, 2, &ch) == 100 && ch == 1);
    BYTE steelHalf[2] = {0x92, 11};        // (11-1)*5 = 50
    CHECK(decodeSteelBattery(steelHalf, 2, &ch) == 50 && ch == 0);
    BYTE steelZero[2] = {0xD2, 0};
    CHECK(decodeSteelBattery(steelZero, 2, &ch) == -1);
    BYTE out[17]; memset(out, 0, sizeof(out));
    out[0] = 0x08; out[1] = 0x04; out[16] = compxChecksum(out, 17);
    int sum = 0; for (int i = 0; i < 17; i++) sum += out[i];
    CHECK((sum & 0xFF) == 0x55);
    BYTE compx[17] = {0x08, 0x04, 73, 1, 0x10, 0x68};
    CHECK(decodeCompxBattery(compx, 17, &ch) == 73 && ch == 1);
    BYTE compxBad[17] = {0x08, 0x04, 200, 0};
    CHECK(decodeCompxBattery(compxBad, 17, &ch) == -1);
    BYTE uni[3] = {62, 0, 0};
    CHECK(decodeLogiBattery(0x1004, uni, &ch) == 62 && ch == 0);
    BYTE uniCh[3] = {62, 0, 1};
    CHECK(decodeLogiBattery(0x1004, uniCh, &ch) == 62 && ch == 1);
    BYTE stat[3] = {45, 0, 1};
    CHECK(decodeLogiBattery(0x1000, stat, &ch) == 45 && ch == 1);
    BYTE volt[3] = {0x0F, 0xA0, 0};       // 4000 mV -> 75%
    CHECK(decodeLogiBattery(0x1001, volt, &ch) == 75);
    BYTE voltBad[3] = {0x07, 0xD0, 0};    // 2000 mV invalid
    CHECK(decodeLogiBattery(0x1001, voltBad, &ch) == -1);
    printf(fails ? "%d FAILURES\n" : "ALL PROTOCOL TESTS PASSED\n", fails);
    return fails != 0;
}
