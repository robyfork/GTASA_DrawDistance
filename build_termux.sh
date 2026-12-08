#!/data/data/com.termux/files/usr/bin/sh
# Build libdrawdistance64.so directly on the phone (Termux), no NDK needed.
#   pkg update && pkg install clang ndk-sysroot binutils libc++
#   sh build_termux.sh
set -e
OUT=libdrawdistance64.so
L="${PREFIX:-/data/data/com.termux/files/usr}/lib"

# Prefer a fully static C++ runtime so the game does not need libc++_shared.so
if [ -f "$L/libc++_static.a" ]; then
    STL="-nostdlib++ $L/libc++_static.a"
    [ -f "$L/libc++abi.a" ] && STL="$STL $L/libc++abi.a"
    echo "[i] linking static libc++ ($L/libc++_static.a)"
elif [ -f "$L/libc++_shared.so" ]; then
    STL="-nostdlib++ -L$L -lc++_shared"
    echo "[!] static libc++ not found, using libc++_shared.so (copy it next to the mod or into the game libs)"
else
    echo "[x] no libc++ found in $L. Run: pkg install libc++   then check: ls $L | grep 'c++'"
    exit 1
fi

clang++ -shared -fPIC -O2 -DNDEBUG -std=c++17 -I. \
    main.cpp mod/logger.cpp mod/config.cpp mod/flogger.cpp \
    -o "$OUT" $STL -llog -ldl
echo "--- NEEDED libraries:"
readelf -d "$OUT" | grep NEEDED || true
echo "Built $OUT -> copy it to /sdcard/Android/data/com.rockstargames.gtasa/mods/"
