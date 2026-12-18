#include <stdio.h>
#include <assert.h>
#include <string.h>
#include "../src/decoders.h"
int main(void){
    int ch=-1;
    BYTE steel[]={0xD2,0x80|11}; assert(decodeSteelBattery(steel,2,&ch)==50 && ch==1);
    BYTE steel0[]={0xD2,0}; assert(decodeSteelBattery(steel0,2,&ch)==-1);
    BYTE compx[17]={0}; compx[0]=0x08; compx[1]=0x04; compx[2]=82; compx[3]=1;
    assert(decodeCompxBattery(compx,17,&ch)==82 && ch==1);
    BYTE out[17]={0}; out[0]=0x08; out[1]=0x04; out[16]=compxChecksum(out,17);
    int sum=0; for(int i=0;i<17;i++) sum+=out[i]; assert((sum&0xFF)==0x55);
    BYTE eg[64]={0}; eg[0]=0xA1; eg[1]=0x01; eg[16]=64;
    assert(decodeEndgameBattery(eg,64)==64);
    eg[1]=0x03; assert(decodeEndgameBattery(eg,64)==-1);
    BYTE lg[]={55,0,1}; assert(decodeLogiBattery(0x1004,lg,&ch)==55 && ch==1);
    BYTE lv[]={0x0F,0xA0,0}; int p=decodeLogiBattery(0x1001,lv,&ch);
    assert(p>=70 && p<=80);
    printf("all decoder tests passed\n");
    return 0;
}
