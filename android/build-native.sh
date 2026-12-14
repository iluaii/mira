#!/bin/sh
# Builds libmira.so for arm64-v8a and armeabi-v7a with the NDK's clang.
set -e
NDK=${NDK:-$(ls -d /opt/android-sdk/ndk/* | tail -1)}
TC=$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin
API=24
SRC="jni/android.c ../src/gen.c ../src/gfx.c ../src/sim.c ../src/sim2.c ../src/weather.c ../src/visitor.c ../src/config.c"
for abi in arm64-v8a armeabi-v7a; do
  case $abi in
    arm64-v8a) cc=$TC/aarch64-linux-android$API-clang ;;
    armeabi-v7a) cc=$TC/armv7a-linux-androideabi$API-clang ;;
  esac
  mkdir -p build/lib/$abi
  $cc -std=gnu11 -O2 -fPIC -shared -Wall -Wextra -Wno-unused-parameter -Wno-unused-function \
      -I../src $SRC -o build/lib/$abi/libmira.so \
      -landroid -llog -lEGL -lGLESv3 -lm \
      -Wl,-z,max-page-size=16384 -Wl,--no-undefined -Wl,--gc-sections -s
done
