#!/usr/bin/env bash
# Builds glowfly.apk (all C under jni/, Java under src/).
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"; ROOT="$(dirname "$HERE")"
export CFLAGS_EXTRA="-std=gnu99 -O2"
export LDLIBS_EXTRA="-lm -landroid"
"$ROOT/build-apk.sh" "$HERE" glowfly "$HERE/glowfly.apk"
