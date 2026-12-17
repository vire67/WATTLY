@echo off
windres src\app.rc -O coff -o src\app.res
gcc -O2 -s -mwindows -municode src\main.c src\app.res -o WirelessBatteryMonitor.exe -lsetupapi -lshell32 -lgdi32 -luser32 -ladvapi32 -static-libgcc
echo Done: WirelessBatteryMonitor.exe
pause
