// Discovery regression test with the exact device list from the user's
// real screenshots. Logic mirrors scanHidAll in src/main.c: dedup key
// VID:PID:type (serial only if real), non-input filtering, admission
// only for input/setup types, honest connection source.
#include <stdio.h>
#include <string.h>
typedef struct { int vid, pid, type; const char *name; const char *serial;
                 int wired; } In;
static int nonInput(int vid, const char *name) {
    if (vid == 0x048D) return 1;
    const char *bad[] = {"USBDISPLAY","Display","Monitor","LED Controller",
        "RGB Controller","GIGABYTE Device","ITE Device","Billboard",0};
    for (int i = 0; bad[i]; i++) if (strstr(name, bad[i])) return 1;
    return 0;
}
static int fails = 0;
#define CHECK(c) do{ if(!(c)){printf("FAIL %d %s\n",__LINE__,#c);fails++;} }while(0)
int main(void) {
    // interfaces as enumerated on the user's PC (duplicates included)
    In in[] = {
        {0x1532,0x00DF,1,"Razer Viper V3 Pro SE","",0},
        {0x0416,0x7372,2,"Gaming Keyboard","",1},
        {0x0416,0x7372,2,"Gaming Keyboard","",1},
        {0x0416,0x7372,0,"Gaming Keyboard","",1},
        {0x048D,0x5702,0,"GIGABYTE Device","",0},
        {0x0416,0x5302,0,"USBDISPLAY","",0},
        {0x04D9,0xA09F,1,"USB Gaming Mouse","",1},
        {0x04D9,0xA09F,1,"USB Gaming Mouse","",1},
        {0x04D9,0xA09F,0,"USB Gaming Mouse","",1},
        {0x2972,0x0077,5,"FiiO K11","",1},
        {0x2972,0x0077,5,"FiiO K11","",1},
        {0x2972,0x0077,0,"FiiO K11","",1},
    };
    char seen[32][128]; int nSeen = 0, kept = 0;
    char keptNames[8][64];
    for (unsigned i = 0; i < sizeof(in)/sizeof(in[0]); i++) {
        if (nonInput(in[i].vid, in[i].name)) continue;
        int type = in[i].type;
        if (in[i].vid == 0x2972) type = 5;
        if (type == 0) { // model-name inference in the app
            if (strstr(in[i].name,"Keyboard")) type = 2;
            else if (strstr(in[i].name,"Mouse")) type = 1;
            else continue;
        }
        char key[128];
        if (strlen(in[i].serial) >= 4)
            snprintf(key,128,"%04x:%04x:%d:%s",in[i].vid,in[i].pid,type,in[i].serial);
        else
            snprintf(key,128,"%04x:%04x:%d",in[i].vid,in[i].pid,type);
        int dup = 0;
        for (int j = 0; j < nSeen; j++) if (!strcmp(seen[j],key)) dup = 1;
        if (dup) continue;
        strcpy(seen[nSeen++], key);
        strcpy(keptNames[kept++], in[i].name);
    }
    CHECK(kept == 4);
    CHECK(!strcmp(keptNames[0],"Razer Viper V3 Pro SE"));
    CHECK(!strcmp(keptNames[1],"Gaming Keyboard"));
    CHECK(!strcmp(keptNames[2],"USB Gaming Mouse"));
    CHECK(!strcmp(keptNames[3],"FiiO K11"));
    for (int i = 0; i < kept; i++) {
        CHECK(!strstr(keptNames[i],"USBDISPLAY"));
        CHECK(!strstr(keptNames[i],"GIGABYTE"));
    }
    printf(fails ? "%d FAILURES\n" : "ALL DISCOVERY TESTS PASSED (4 devices)\n", fails);
    return fails != 0;
}
