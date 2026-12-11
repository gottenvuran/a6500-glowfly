#!/usr/bin/env bash
# Usage: build-apk.sh <project-dir> <libname> <out.apk>
# Builds an APK for API 16 / armeabi-v7a without Gradle.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")" && pwd)"
PROJ="$(cd "$1" && pwd)"; LIB="$2"; OUT="$3"
export JAVA_HOME="$ROOT/tools/jdk"; export PATH="$JAVA_HOME/bin:$PATH"
SDK="$ROOT/tools/android-sdk"; BT="$SDK/build-tools/34.0.0"
JAR="$SDK/platforms/android-16/android.jar"
CC="$SDK/ndk/23.2.8568313/toolchains/llvm/prebuilt/linux-x86_64/bin/armv7a-linux-androideabi16-clang"
B="$PROJ/build"; rm -rf "$B"; mkdir -p "$B/classes" "$B/dex" "$B/apk/lib/armeabi-v7a"

# 1) native code: every .c file under jni/ -> lib<LIB>.so
# The a6500 (Cortex-A5, CXD90014) has VFPv3-D16/VFPv4 but NO NEON: a NEON instruction
# makes the kernel oops, and panic_on_oops=1 reboots the camera. Never drop -mfpu here.
$CC -mfpu=vfpv3-d16 -O2 -shared -fPIC -Wall -Wno-unused-parameter ${CFLAGS_EXTRA:-} \
    -o "$B/apk/lib/armeabi-v7a/lib$LIB.so" $(find "$PROJ/jni" -name '*.c') ${SRC_EXTRA:-} -llog -ljnigraphics ${LDLIBS_EXTRA:-}

# 2) resources + manifest
"$BT/aapt2" compile --dir "$PROJ/res" -o "$B/res.zip"
"$BT/aapt2" link -I "$JAR" --manifest "$PROJ/AndroidManifest.xml" --java "$B/gen" \
    --min-sdk-version 16 --target-sdk-version 16 -o "$B/base.apk" "$B/res.zip"

# 3) java -> dex
javac -source 8 -target 8 -nowarn -bootclasspath "$JAR" -d "$B/classes" \
    -Xlint:-options $(find "$PROJ/src" "$B/gen" -name '*.java')
"$BT/d8" --min-api 16 --release --lib "$JAR" --output "$B/dex" $(find "$B/classes" -name '*.class')

# 4) package (python zipfile: no zip binary needed). Args: apk, base dir, paths...; assets stored uncompressed
addzip() { python3 -I -c '
import os, sys, zipfile
apk, base, paths = sys.argv[1], sys.argv[2], sys.argv[3:]
with zipfile.ZipFile(apk, "a") as z:
    for p in paths:
        full = os.path.join(base, p)
        files = [full] if os.path.isfile(full) else [os.path.join(d, f) for d, _, fs in os.walk(full) for f in fs]
        for f in sorted(files):
            arc = os.path.relpath(f, base)
            z.write(f, arc, zipfile.ZIP_STORED if arc.startswith("assets/") else zipfile.ZIP_DEFLATED)
' "$@"; }
cp "$B/base.apk" "$B/unsigned.apk"
addzip "$B/unsigned.apk" "$B/dex" classes.dex
addzip "$B/unsigned.apk" "$B/apk" lib
if [ -d "$PROJ/assets" ]; then addzip "$B/unsigned.apk" "$PROJ" assets; fi
"$BT/zipalign" -f -p 4 "$B/unsigned.apk" "$B/aligned.apk"

# 5) sign with a local debug key
KS="$ROOT/debug.keystore"
[ -f "$KS" ] || keytool -genkeypair -keystore "$KS" -storepass android -keypass android \
    -alias debug -keyalg RSA -keysize 2048 -validity 10000 -dname "CN=Debug" >/dev/null 2>&1
"$BT/apksigner" sign --ks "$KS" --ks-pass pass:android --v1-signing-enabled true --v2-signing-enabled true \
    --min-sdk-version 16 --out "$OUT" "$B/aligned.apk"
echo "Built $OUT ($(du -h "$OUT" | cut -f1))"
