#include <stdio.h>
#include <string.h>
#include "../src/update_logic.h"
#include "../src/decoders.h"
static int fails = 0;
#define CHECK(cond, name) do { if (cond) printf("ok   %s\n", name); \
    else { printf("FAIL %s\n", name); fails++; } } while (0)
int main(void) {
    // version compare
    CHECK(ngVersionNewer("v0.0.4", "0.0.3"), "0.0.4 newer than 0.0.3");
    CHECK(!ngVersionNewer("v0.0.3", "0.0.3"), "same version not newer");
    CHECK(!ngVersionNewer("v0.0.2", "0.0.3"), "older not newer");
    CHECK(ngVersionNewer("v0.1.0", "0.0.9"), "minor beats patch");
    CHECK(ngVersionNewer("v1.0.0", "0.9.9"), "major beats minor");
    CHECK(!ngVersionNewer("garbage", "0.0.3"), "garbage tag rejected");
    CHECK(ngVersionNewer("v0.0.10", "0.0.9"), "numeric not lexical");
    // release JSON extraction
    const char *json =
        "{\"tag_name\":\"v0.0.4\",\"html_url\":\"https://github.com/vire67/WATTLY/releases/tag/v0.0.4\","
        "\"assets\":[{\"name\":\"SHA256SUMS.txt\",\"browser_download_url\":\"https://x/SHA256SUMS.txt\"},"
        "{\"name\":\"NITE-GEAR.exe\",\"browser_download_url\":\"https://x/NITE-GEAR.exe\"}]}";
    char out[1024];
    CHECK(ngJsonString(json, "tag_name", out, sizeof(out)) && strcmp(out, "v0.0.4") == 0, "tag extracted");
    CHECK(ngAssetUrl(json, "NITE-GEAR.exe", out, sizeof(out)) && strcmp(out, "https://x/NITE-GEAR.exe") == 0, "exe asset url");
    CHECK(ngAssetUrl(json, "SHA256SUMS.txt", out, sizeof(out)) && strcmp(out, "https://x/SHA256SUMS.txt") == 0, "sums asset url");
    CHECK(!ngAssetUrl(json, "missing.zip", out, sizeof(out)), "missing asset not found");
    // SHA256SUMS parsing
    const char *sums =
        "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa  OTHER.exe\n"
        "BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBB *NITE-GEAR.exe\r\n";
    char hex[65];
    CHECK(ngSumsLookup(sums, "NITE-GEAR.exe", hex) && hex[0] == 'b' && strlen(hex) == 64, "sums lookup case-insensitive");
    CHECK(!ngSumsLookup(sums, "NITE-GEAR.exe.bak", hex), "sums no partial match");
    // SHA-256 known vectors
    NgSha256 s; char digest[65];
    ngShaInit(&s); ngShaFinalHex(&s, digest);
    CHECK(strcmp(digest, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855") == 0, "sha256 empty");
    ngShaInit(&s); ngShaUpdate(&s, (const unsigned char *)"abc", 3); ngShaFinalHex(&s, digest);
    CHECK(strcmp(digest, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") == 0, "sha256 abc");
    ngShaInit(&s);
    for (int i = 0; i < 1000; i++) ngShaUpdate(&s, (const unsigned char *)"a", 1);
    ngShaFinalHex(&s, digest);
    CHECK(strcmp(digest, "41edece42d63e8d9bf515a9ba6932e1c20cbc9f5a5d134645adb5db1b9737ea3") == 0, "sha256 1000 a streaming");
    // wrong checksum must not match (update refusal path)
    char want[65]; memset(want, '0', 64); want[64] = 0;
    CHECK(strcmp(digest, want) != 0, "wrong checksum differs");
    // new protocol decoders
    int pct = -1, chg = -1;
    unsigned char compx[17] = {0x09,0x04,0,0,0,0,73,1,0,0,0,0,0,0,0,0,0};
    unsigned sum = 0; for (int i = 0; i < 16; i++) sum += compx[i];
    compx[16] = (unsigned char)((0x55 - sum) & 0xFF);
    CHECK(decodeCompxBatteryV2(compx, 17, &pct, &chg) && pct == 73 && chg == 1, "compx v2 battery");
    compx[16] ^= 0xFF;
    CHECK(!decodeCompxBatteryV2(compx, 17, &pct, &chg), "compx v2 bad checksum rejected");
    unsigned char hx[65] = {0}; hx[1] = 0x51; hx[5] = 64; hx[6] = 1;
    CHECK(decodeHyperXBattery(hx, 65, &pct, &chg) && pct == 64 && chg == 1, "hyperx battery");
    unsigned char sw[65] = {0}; sw[0] = 0xA1; sw[5] = 0x83; sw[6] = 0; sw[7] = 88;
    CHECK(decodeSinowealthBattery(sw, 65, &pct, &chg) && pct == 88 && chg == 0, "sinowealth battery");
    unsigned char sw2[65] = {0}; sw2[1] = 0xA2; sw2[6] = 0x83; sw2[7] = 1; sw2[8] = 41;
    CHECK(decodeSinowealthBattery(sw2, 65, &pct, &chg) && pct == 41 && chg == 1, "sinowealth offset variant");
    unsigned char kc[64] = {0}; kc[0] = 0xB4; kc[1] = 0x06; kc[20] = 57;
    CHECK(decodeKeychronBattery(kc, 64, &pct, &chg) && pct == 57 && chg == 0, "keychron battery");
    kc[20] = 228;
    CHECK(decodeKeychronBattery(kc, 64, &pct, &chg) && pct == 100 && chg == 1, "keychron charging");
    printf(fails ? "%d FAILURES\n" : "ALL PASS\n", fails);
    return fails ? 1 : 0;
}
