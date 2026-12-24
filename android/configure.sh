#!/bin/bash
#
# Configures the native Android build (build-android/), with the options the
# port actually relies on. Run once per working tree, then `ninja -C build-android`.
#
#   bash android/configure.sh
#
# Options that matter, and why they are pinned here rather than remembered:
#   * BUILD_SHARED_LIBS=OFF -- the whole engine links into one libmain.so,
#     which is what prepare.sh packages together with libSDL2/libopenal. With
#     the CMake default (ON) the build succeeds but libmain.so is a stub and
#     the APK ships without the engine.
#   * CMAKE_POLICY_VERSION_MINIMUM=3.5 -- lzo's CMakeLists asks for a CMake
#     older than 3.5, which CMake 4.x refuses outright.
#   * XRAY_ANDROID_DEPS_DIR -- where FetchContent keeps SDL2/OpenAL/Ogg/...
#     sources *and their build directories*. Two working trees building at the
#     same time must not share it.
#
set -eu

HERE="$(cd "$(dirname "$0")" && pwd)"
REPO="$(cd "$HERE/.." && pwd)"

: "${ANDROID_NDK_HOME:?set ANDROID_NDK_HOME (e.g. ~/toolchains/android-ndk-r27d)}"
DEPS="${XRAY_ANDROID_DEPS_DIR:-$HOME/.cache/openxray-android-deps}"

# CMake 3.31.x, if installed next to the NDK, goes first (see ~/.xray-env.sh).
if [ -x "$HOME/toolchains/cmake-3.31.8/bin/cmake" ]; then
    CMAKE="$HOME/toolchains/cmake-3.31.8/bin/cmake"
else
    CMAKE=cmake
fi

extra=()
# Sources already downloaded: do not go to the network again.
[ -d "$DEPS/sdl2-src" ] && extra+=(-DFETCHCONTENT_FULLY_DISCONNECTED=ON)

# Эмулированный TLS (-femulated-tls): загрузчик Android 9/10 не понимает ELF TLS (TLSDESC) в dlopen-библиотеках --
# «unsupported ELF TLS symbol» при запуске (тестер, Android 9/10); касается и OpenAL, и всего движка.
"$CMAKE" -G Ninja -S "$REPO" -B "$REPO/build-android" \
    -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake" \
    -DANDROID_ABI=arm64-v8a \
    -DANDROID_PLATFORM=android-29 \
    -DCMAKE_C_FLAGS=-femulated-tls \
    -DCMAKE_CXX_FLAGS=-femulated-tls \
    -DCMAKE_BUILD_TYPE=Release \
    -DBUILD_SHARED_LIBS=OFF \
    -DCMAKE_POLICY_VERSION_MINIMUM=3.5 \
    -DXRAY_USE_LUAJIT=ON \
    -DXRAY_ANDROID_DEPS_DIR="$DEPS" \
    "${extra[@]}"
