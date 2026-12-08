#!/data/data/com.termux/files/usr/bin/sh
# Build libdrawdistance64.so directly on the phone (Termux), no NDK needed.
#   pkg update && pkg install clang ndk-sysroot binutils
#   sh build_termux.sh
# The game uses the system libstdc++.so (NOT libc++_shared.so), so this build links NO libc++
# and uses its own malloc based operator new/delete (-DDD_OWN_NEW).
set -e
OUT=libdrawdistance64.so
SRC="main.cpp mod/logger.cpp mod/config.cpp mod/flogger.cpp"
FLAGS="-shared -fPIC -O2 -DNDEBUG -DDD_OWN_NEW -std=c++17 -fno-exceptions -fno-rtti -I. -nostdlib++"

if clang++ $FLAGS $SRC -o "$OUT" -llog -ldl -lstdc++ 2>/dev/null; then
    echo "[i] linked with -lstdc++ (system)"
elif clang++ $FLAGS $SRC -o "$OUT" -llog -ldl; then
    echo "[i] linked without any C++ runtime"
else
    echo "[x] build failed"; exit 1
fi

echo "--- NEEDED libraries (must NOT list libc++_shared.so):"
readelf -d "$OUT" | grep NEEDED || true
echo "--- undefined C++ runtime symbols (should be empty or only __cxa_*/__gxx_* from libstdc++):"
readelf --dyn-syms -W "$OUT" | grep ' UND ' | grep -E '_Z|__cxa|__gxx|__cxx' || echo "(none)"
echo "Built $OUT -> copy it to /sdcard/Android/data/com.rockstargames.gtasa/mods/"
