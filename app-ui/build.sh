#!/usr/bin/env bash
set -euo pipefail
: "${VITASDK:?set VITASDK, e.g. export VITASDK=/workspace/toolchain/vitasdk}"
export PATH="$VITASDK/bin:$PATH"

cmake -B build -DCMAKE_TOOLCHAIN_FILE="$VITASDK/share/vita.toolchain.cmake" -DCMAKE_BUILD_TYPE=Release
cmake --build build
echo "built: $(ls build/*.vpk 2>/dev/null || echo 'no vpk')"
