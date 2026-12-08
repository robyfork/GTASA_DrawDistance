#!/data/data/com.termux/files/usr/bin/sh
# Build libdrawdistance64.so directly on the phone (Termux), no NDK needed.
#   pkg update && pkg install clang ndk-sysroot binutils
#   sh build_termux.sh
set -e
OUT=libdrawdistance64.so
clang++ -shared -fPIC -O2 -DNDEBUG -std=c++17 -I. \
    main.cpp mod/logger.cpp mod/config.cpp mod/flogger.cpp \
    -o "$OUT" -static-libstdc++ -llog -ldl
echo "--- NEEDED libraries (must NOT list libc++_shared.so):"
readelf -d "$OUT" | grep NEEDED || true
file "$OUT" 2>/dev/null || true
echo "Built $OUT -> copy it to /sdcard/Android/data/com.rockstargames.gtasa/mods/"
