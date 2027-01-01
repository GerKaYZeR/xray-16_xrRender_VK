#!/usr/bin/env bash
# Cross-compile xrdb_astc for Android arm64 (API 29+) without building the
# whole engine. Requires ANDROID_NDK_HOME (or ANDROID_NDK_ROOT):
#
#   export ANDROID_NDK_HOME="$HOME/android-sdk/ndk/r27c"
#   bash src/utils/xrdb_astc/build_android.sh
#
# Output: build-android-tools/xrdb_astc/xrdb_astc (override with
# XRDB_ASTC_BUILD_DIR). astcenc comes from Externals/astcenc; LZO's minilzo is
# taken from the Android dependency cache, or downloaded if the cache is empty.
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
REPO="$(cd "$HERE/../../.." && pwd)"
BUILD_DIR="${XRDB_ASTC_BUILD_DIR:-$REPO/build-android-tools/xrdb_astc}"
OUT="$BUILD_DIR/xrdb_astc"
API="${ANDROID_API:-29}"
NDK="${ANDROID_NDK_HOME:-${ANDROID_NDK_ROOT:-}}"

if [ -z "$NDK" ]; then
    echo "error: set ANDROID_NDK_HOME (e.g. $HOME/android-sdk/ndk/r27c)" >&2
    exit 1
fi

case "$(uname -s)" in
    Linux)  HOST_TAG=linux-x86_64 ;;
    Darwin) HOST_TAG=darwin-x86_64 ;;
    *)      echo "error: unsupported host $(uname -s)" >&2; exit 1 ;;
esac

BIN="$NDK/toolchains/llvm/prebuilt/$HOST_TAG/bin"
CC="$BIN/aarch64-linux-android${API}-clang"
CXX="$BIN/aarch64-linux-android${API}-clang++"
ASTCENC_DIR="${ASTCENC_DIR:-$REPO/Externals/astcenc}"

[ -x "$CC" ] && [ -x "$CXX" ] || {
    echo "error: NDK compiler not found under $BIN (check ANDROID_NDK_HOME)" >&2
    exit 1
}
[ -f "$ASTCENC_DIR/astcenc.h" ] || {
    echo "error: astcenc source not found in $ASTCENC_DIR (set ASTCENC_DIR)" >&2
    exit 1
}
[ -f "$REPO/Externals/gli/gli/gli.hpp" ] || {
    echo "error: Externals/gli submodule is not checked out" >&2
    exit 1
}

# --- LZO (minilzo) ---------------------------------------------------------
DEPS_DIR="${XRAY_ANDROID_DEPS_DIR:-$HOME/.cache/openxray-android-deps}"
LZO_DIR="$DEPS_DIR/lzo-src"
if [ ! -f "$LZO_DIR/minilzo/minilzo.c" ]; then
    LZO_DIR="$BUILD_DIR/lzo-src"
fi
if [ ! -f "$LZO_DIR/minilzo/minilzo.c" ]; then
    mkdir -p "$BUILD_DIR"
    ARCHIVE="$BUILD_DIR/lzo-2.10.tar.gz"
    if [ ! -f "$ARCHIVE" ]; then
        echo "LZO source not found; downloading lzo-2.10..."
        if command -v curl >/dev/null 2>&1; then
            curl -fL --retry 3 -o "$ARCHIVE.part" \
                "https://www.oberhumer.com/opensource/lzo/download/lzo-2.10.tar.gz"
        elif command -v wget >/dev/null 2>&1; then
            wget -O "$ARCHIVE.part" \
                "https://www.oberhumer.com/opensource/lzo/download/lzo-2.10.tar.gz"
        else
            echo "error: LZO source missing at $DEPS_DIR/lzo-src and neither curl nor wget is available" >&2
            exit 1
        fi
        mv "$ARCHIVE.part" "$ARCHIVE"
    fi
    echo "c0f892943208266f9b6543b3ae308fab6284c5c90e627931446fb49b4221a072  $ARCHIVE" | sha256sum -c -
    rm -rf "$BUILD_DIR/lzo-unpack"
    mkdir -p "$BUILD_DIR/lzo-unpack"
    tar -xzf "$ARCHIVE" -C "$BUILD_DIR/lzo-unpack"
    LZO_DIR="$BUILD_DIR/lzo-unpack/lzo-2.10"
fi

mkdir -p "$BUILD_DIR/astcenc_obj" "$BUILD_DIR/src"

# --- astcenc (NEON, no SSE/AVX/SVE) ----------------------------------------
AOBJ=()
for f in "$ASTCENC_DIR"/astcenc_*.cpp; do
    o="$BUILD_DIR/astcenc_obj/$(basename "$f" .cpp).o"
    AOBJ+=("$o")
    need=0
    [ -f "$o" ] || need=1
    [ "$need" -eq 0 ] && [ "$f" -nt "$o" ] && need=1
    if [ "$need" -eq 0 ] && [ -n "$(find "$ASTCENC_DIR" -maxdepth 1 -name '*.h' -newer "$o" -print -quit)" ]; then
        need=1
    fi
    if [ "$need" -eq 1 ]; then
        echo "  CXX $(basename "$f")"
        "$CXX" -O2 -std=c++14 -fPIC -w \
            -DASTCENC_NEON=1 -DASTCENC_SVE=0 -DASTCENC_SSE=0 -DASTCENC_AVX=0 \
            -DASTCENC_POPCNT=0 -DASTCENC_F16C=0 \
            -c "$f" -o "$o"
    fi
done

# --- minilzo ---------------------------------------------------------------
if [ ! -f "$BUILD_DIR/minilzo.o" ] || [ "$LZO_DIR/minilzo/minilzo.c" -nt "$BUILD_DIR/minilzo.o" ]; then
    echo "  CC  minilzo.c"
    "$CC" -O2 -w -I"$LZO_DIR/include" -I"$LZO_DIR/include/lzo" \
        -c "$LZO_DIR/minilzo/minilzo.c" -o "$BUILD_DIR/minilzo.o"
fi

# --- engine helpers with the minimal shim ----------------------------------
cp "$REPO/src/xrCore/LzHuf.cpp" \
   "$REPO/src/xrCore/Crypto/trivial_encryptor.cpp" \
   "$REPO/src/xrCore/Crypto/trivial_encryptor.h" \
   "$REPO/src/xrCore/Compression/rt_compressor.cpp" \
   "$BUILD_DIR/src/"

echo "  LD  xrdb_astc"
"$CXX" -O2 -DNDEBUG -DXR_PLATFORM_ANDROID -std=c++17 -fPIE -pie -w -pthread -static-libstdc++ \
    -I"$HERE/android_shim" -I"$REPO/src" -I"$REPO/src/xrCore" -I"$LZO_DIR/include" \
    -I"$REPO/Externals/gli" -I"$REPO/Externals/gli/external" -I"$ASTCENC_DIR" \
    "$HERE/mainCS_CoP.cpp" \
    "$BUILD_DIR/src/LzHuf.cpp" \
    "$BUILD_DIR/src/trivial_encryptor.cpp" \
    "$BUILD_DIR/src/rt_compressor.cpp" \
    "${AOBJ[@]}" "$BUILD_DIR/minilzo.o" \
    -llog -lm -lz -o "$OUT"

if [ -x "$BIN/llvm-strip" ]; then
    "$BIN/llvm-strip" "$OUT"
fi

echo "Built: $OUT"
