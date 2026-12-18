#!/bin/bash
set -e
cd "$(dirname "$0")"
x86_64-w64-mingw32-windres src/app.rc -O coff -o src/app.res
x86_64-w64-mingw32-gcc -O2 -s -mwindows -municode -Wall -Wextra \
  src/main.c src/app.res -o NITE-GEAR.exe \
  -lsetupapi -lshell32 -lgdi32 -luser32 -ladvapi32 -lwininet -lpsapi -lcomdlg32 -static-libgcc
ls -lh NITE-GEAR.exe
