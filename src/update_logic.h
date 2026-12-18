// Pure update logic: version compare, GitHub release JSON extraction,
// SHA256SUMS parsing and SHA-256. Unit-tested in tests/test_update.c.
// No network, no execution: the app verifies the checksum before it
// ever offers to install a downloaded build.
#pragma once
#include <string.h>
#include <stdlib.h>
#include <ctype.h>

static int ngParseVersion(const char *s, int v[3]) {
    v[0] = v[1] = v[2] = 0;
    if (!s) return 0;
    while (*s && !isdigit((unsigned char)*s)) s++;
    if (!*s) return 0;
    for (int i = 0; i < 3; i++) {
        if (!isdigit((unsigned char)*s)) return i > 0;
        v[i] = 0;
        while (isdigit((unsigned char)*s)) v[i] = v[i] * 10 + (*s++ - '0');
        if (*s == '.') s++;
    }
    return 1;
}
static int ngVersionNewer(const char *tag, const char *current) {
    int a[3], b[3];
    if (!ngParseVersion(tag, a) || !ngParseVersion(current, b)) return 0;
    for (int i = 0; i < 3; i++)
        if (a[i] != b[i]) return a[i] > b[i];
    return 0;
}
// Extract a JSON string value for "key" after position `from`.
static int ngJsonString(const char *from, const char *key, char *out, int cap) {
    if (!from || !key || cap < 2) return 0;
    char pat[64];
    int kl = (int)strlen(key);
    if (kl > 58) return 0;
    pat[0] = '"'; memcpy(pat + 1, key, kl); pat[kl + 1] = '"'; pat[kl + 2] = 0;
    const char *p = strstr(from, pat);
    if (!p) return 0;
    p = strchr(p + kl + 2, ':');
    if (!p) return 0;
    p++;
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    if (*p != '"') return 0;
    p++;
    int o = 0;
    while (*p && *p != '"' && o < cap - 1) {
        if (*p == '\\' && p[1]) p++;
        out[o++] = *p++;
    }
    out[o] = 0;
    return o > 0;
}
// Find browser_download_url of the asset whose "name" equals assetName.
static int ngAssetUrl(const char *json, const char *assetName, char *out, int cap) {
    if (!json || !assetName) return 0;
    const char *p = json;
    char name[160];
    while ((p = strstr(p, "\"name\"")) != NULL) {
        if (ngJsonString(p, "name", name, sizeof(name)) &&
            strcmp(name, assetName) == 0) {
            // url may appear before or after name within the asset object;
            // search a bounded window around this occurrence.
            const char *start = p - 4096 > json ? p - 4096 : json;
            const char *u = start;
            char url[1024];
            const char *best = NULL;
            while ((u = strstr(u, "\"browser_download_url\"")) != NULL && u < p + 4096) {
                if (ngJsonString(u, "browser_download_url", url, sizeof(url)) &&
                    strstr(url, assetName))
                    best = u;
                u += 10;
            }
            if (best) return ngJsonString(best, "browser_download_url", out, cap);
            return ngJsonString(p, "browser_download_url", out, cap);
        }
        p += 6;
    }
    return 0;
}
// Parse a SHA256SUMS line for fileName: "<hex>  <name>" or "<hex> *<name>".
static int ngSumsLookup(const char *sums, const char *fileName, char outHex[65]) {
    if (!sums || !fileName) return 0;
    const char *p = sums;
    while (*p) {
        const char *eol = strchr(p, '\n');
        int len = eol ? (int)(eol - p) : (int)strlen(p);
        if (len >= 66) {
            int hexOk = 1;
            for (int i = 0; i < 64; i++)
                if (!isxdigit((unsigned char)p[i])) hexOk = 0;
            if (hexOk) {
                const char *nm = p + 64;
                while (nm < p + len && (*nm == ' ' || *nm == '\t' || *nm == '*')) nm++;
                int nl = (int)strlen(fileName);
                if (p + len - nm >= nl && strncmp(nm, fileName, nl) == 0 &&
                    (nm[nl] == 0 || nm[nl] == '\r' || nm[nl] == '\n' ||
                     nm[nl] == ' ' || nm[nl] == '\t')) {
                    for (int i = 0; i < 64; i++)
                        outHex[i] = (char)tolower((unsigned char)p[i]);
                    outHex[64] = 0;
                    return 1;
                }
            }
        }
        if (!eol) break;
        p = eol + 1;
    }
    return 0;
}
// ---- SHA-256 (FIPS 180-4), streaming ----
typedef struct {
    unsigned int h[8];
    unsigned long long total;
    unsigned char buf[64];
    int bufLen;
} NgSha256;
static const unsigned int NG_K[64] = {
    0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
    0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
    0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
    0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
    0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
    0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
    0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
    0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
#define NG_ROR(x,n) (((x) >> (n)) | ((x) << (32 - (n))))
static void ngShaBlock(NgSha256 *s, const unsigned char *p) {
    unsigned int w[64];
    for (int i = 0; i < 16; i++)
        w[i] = ((unsigned int)p[i*4] << 24) | ((unsigned int)p[i*4+1] << 16) |
               ((unsigned int)p[i*4+2] << 8) | p[i*4+3];
    for (int i = 16; i < 64; i++) {
        unsigned int s0 = NG_ROR(w[i-15],7) ^ NG_ROR(w[i-15],18) ^ (w[i-15] >> 3);
        unsigned int s1 = NG_ROR(w[i-2],17) ^ NG_ROR(w[i-2],19) ^ (w[i-2] >> 10);
        w[i] = w[i-16] + s0 + w[i-7] + s1;
    }
    unsigned int a=s->h[0],b=s->h[1],c=s->h[2],d=s->h[3],
                 e=s->h[4],f=s->h[5],g=s->h[6],h=s->h[7];
    for (int i = 0; i < 64; i++) {
        unsigned int S1 = NG_ROR(e,6) ^ NG_ROR(e,11) ^ NG_ROR(e,25);
        unsigned int ch = (e & f) ^ (~e & g);
        unsigned int t1 = h + S1 + ch + NG_K[i] + w[i];
        unsigned int S0 = NG_ROR(a,2) ^ NG_ROR(a,13) ^ NG_ROR(a,22);
        unsigned int mj = (a & b) ^ (a & c) ^ (b & c);
        unsigned int t2 = S0 + mj;
        h=g; g=f; f=e; e=d+t1; d=c; c=b; b=a; a=t1+t2;
    }
    s->h[0]+=a; s->h[1]+=b; s->h[2]+=c; s->h[3]+=d;
    s->h[4]+=e; s->h[5]+=f; s->h[6]+=g; s->h[7]+=h;
}
static void ngShaInit(NgSha256 *s) {
    static const unsigned int h0[8] = {0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,
                                       0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    memcpy(s->h, h0, sizeof(h0));
    s->total = 0; s->bufLen = 0;
}
static void ngShaUpdate(NgSha256 *s, const unsigned char *data, unsigned long len) {
    s->total += len;
    while (len) {
        int take = 64 - s->bufLen;
        if ((unsigned long)take > len) take = (int)len;
        memcpy(s->buf + s->bufLen, data, take);
        s->bufLen += take; data += take; len -= take;
        if (s->bufLen == 64) { ngShaBlock(s, s->buf); s->bufLen = 0; }
    }
}
static void ngShaFinalHex(NgSha256 *s, char outHex[65]) {
    unsigned long long bits = s->total * 8;
    unsigned char pad = 0x80;
    ngShaUpdate(s, &pad, 1);
    unsigned char zero = 0;
    while (s->bufLen != 56) ngShaUpdate(s, &zero, 1);
    unsigned char lenb[8];
    for (int i = 0; i < 8; i++) lenb[i] = (unsigned char)(bits >> (56 - i * 8));
    // feed length without touching total accounting further
    for (int i = 0; i < 8; i++) {
        s->buf[s->bufLen++] = lenb[i];
        if (s->bufLen == 64) { ngShaBlock(s, s->buf); s->bufLen = 0; }
    }
    static const char *hexd = "0123456789abcdef";
    for (int i = 0; i < 8; i++)
        for (int j = 0; j < 8; j++)
            outHex[i * 8 + j] = hexd[(s->h[i] >> (28 - j * 4)) & 0xF];
    outHex[64] = 0;
}
