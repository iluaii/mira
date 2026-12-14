#!/bin/sh
# Builds build/mira.apk without Gradle: NDK clang, aapt2, javac, d8, zipalign, apksigner.
#   SDK=/path/to/android-sdk ./build.sh
set -e
cd "$(dirname "$0")"
SDK=${SDK:-${ANDROID_HOME:-/opt/android-sdk}}
BT=$(ls -d "$SDK"/build-tools/* | sort -V | tail -1)
PLATFORM=$(ls -d "$SDK"/platforms/android-* | sort -V | tail -1)/android.jar
export NDK=${NDK:-$(ls -d "$SDK"/ndk/* | sort -V | tail -1)}
VERSION_CODE=${VERSION_CODE:-$(git rev-list --count HEAD 2>/dev/null || echo 1)}
VERSION_NAME=${VERSION_NAME:-0.$VERSION_CODE}

rm -rf build/res build/gen build/classes build/dex build/apk
mkdir -p build/res build/gen build/classes build/dex build/apk

./build-native.sh

"$BT/aapt2" compile --dir res -o build/res/res.zip
"$BT/aapt2" link -o build/apk/base.apk -I "$PLATFORM" --manifest AndroidManifest.xml \
    --min-sdk-version 24 --target-sdk-version 34 \
    --version-code "$VERSION_CODE" --version-name "$VERSION_NAME" \
    --java build/gen build/res/res.zip

javac -source 8 -target 8 -nowarn -Xlint:-options -encoding UTF-8 -bootclasspath "$PLATFORM" \
    -d build/classes $(find java build/gen -name '*.java')
"$BT/d8" --release --min-api 24 --lib "$PLATFORM" --output build/dex $(find build/classes -name '*.class')

cd build/apk
cp ../dex/classes.dex .
mkdir -p lib && cp -r ../lib/* lib/
zip -q -r base.apk classes.dex lib
cd ../..

"$BT/zipalign" -f -P 16 4 build/apk/base.apk build/apk/aligned.apk
if [ ! -f keystore.jks ]; then
    keytool -genkeypair -keystore keystore.jks -storepass android -keypass android -alias mira \
        -keyalg RSA -keysize 2048 -validity 10000 -dname "CN=mira" >/dev/null 2>&1
fi
"$BT/apksigner" sign --ks keystore.jks --ks-pass pass:android --key-pass pass:android \
    --out build/mira.apk build/apk/aligned.apk
"$BT/apksigner" verify build/mira.apk
ls -la build/mira.apk
