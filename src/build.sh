#!/bin/sh
# Builds xinput9_1_0.dll with MinGW-w64 (32-bit, because the game is 32-bit).
i686-w64-mingw32-gcc -O2 -w -msse2 -mstackrealign -shared -static -static-libgcc -D_WIN32_WINNT=0x0601 -s \
  -o xinput9_1_0.dll FFController.c FFController.def -luser32
