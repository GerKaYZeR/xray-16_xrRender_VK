#!/bin/bash
#
# Fills in the parts of the Android project that are not kept in git:
#
#   * SDL2's Java glue (SDLActivity and friends), taken from the SDL2 sources
#     that cmake/XRay.Android.cmake already downloads -- no reason to vendor a
#     second copy into this repository;
#   * the engine's native libraries, stripped, from the CMake build output.
#
# Run it after building the native side, before ./gradlew assemble.
#
#   ./android/prepare.sh
#
set -eu

HERE="$(cd "$(dirname "$0")" && pwd)"
REPO="$(cd "$HERE/.." && pwd)"

DEPS="${XRAY_ANDROID_DEPS_DIR:-$HOME/.cache/openxray-android-deps}"
SDL_SRC="$DEPS/sdl2-src"
BIN="$REPO/bin/aarch64/Release"

JAVA_DST="$HERE/app/src/main/java/org/libsdl/app"
LIBS_DST="$HERE/app/src/main/jniLibs/arm64-v8a"

# --- SDL2 Java glue -------------------------------------------------------
SDL_JAVA="$SDL_SRC/android-project/app/src/main/java/org/libsdl/app"
if [ ! -d "$SDL_JAVA" ]; then
    echo "ОШИБКА: нет Java-исходников SDL2: $SDL_JAVA" >&2
    echo "Сначала сконфигурируй нативную сборку -- она их скачивает." >&2
    exit 1
fi

mkdir -p "$JAVA_DST"
cp -f "$SDL_JAVA"/*.java "$JAVA_DST/"
echo "SDL2 Java: $(ls -1 "$JAVA_DST" | wc -l) файлов -> ${JAVA_DST#"$REPO"/}"

# --- native libraries -----------------------------------------------------
STRIP="${ANDROID_NDK_HOME:-}/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-strip"
if [ ! -x "$STRIP" ]; then
    echo "ОШИБКА: не найден llvm-strip (ANDROID_NDK_HOME=${ANDROID_NDK_HOME:-не задан})" >&2
    exit 1
fi

mkdir -p "$LIBS_DST"
total=0
for lib in libmain.so libSDL2.so libopenal.so; do
    src="$BIN/$lib"
    if [ ! -f "$src" ]; then
        echo "ОШИБКА: не собрана $lib -- запусти сборку цели xr_3da" >&2
        exit 1
    fi
    cp -f "$src" "$LIBS_DST/$lib"
    before=$(stat -c %s "$LIBS_DST/$lib")
    "$STRIP" "$LIBS_DST/$lib"
    after=$(stat -c %s "$LIBS_DST/$lib")
    total=$(( total + after ))
    printf '%-14s %6s МБ -> %4s МБ\n' "$lib" "$(( before / 1024 / 1024 ))" "$(( after / 1024 / 1024 ))"
done
echo "итого в APK: $(( total / 1024 / 1024 )) МБ нативного кода"

# libadrenotools: хуки для загрузки кастомного драйвера Vulkan (Turnip) из
# общей папки игры (DriverAutoLoader.kt). Нужны в nativeLibraryDir, поэтому
# упаковка APK -- с распаковкой .so (useLegacyPackaging/extractNativeLibs).
for lib in libmain_hook.so libhook_impl.so; do
    src="$BIN/$lib"
    if [ ! -f "$src" ]; then
        echo "ОШИБКА: не собрана $lib -- собери цель main_hook (ninja -C build-android main_hook)" >&2
        exit 1
    fi
    cp -f "$src" "$LIBS_DST/$lib"
done
echo "хуки драйвера: libmain_hook.so, libhook_impl.so"

# Модуль видео и звука на ffmpeg: движок грузит его сам, если он есть.
if [ -f "$BIN/libxrMedia.so" ]; then
    "$STRIP" -o "$LIBS_DST/libxrMedia.so" "$BIN/libxrMedia.so"
    echo "модуль ffmpeg: libxrMedia.so, $(( $(stat -c %s "$LIBS_DST/libxrMedia.so") / 1024 / 1024 )) МБ"
else
    rm -f "$LIBS_DST/libxrMedia.so"
    echo "модуля ffmpeg нет: останутся ogg, ogm и аппаратные ролики"
fi

# Переводчик текстур для вкладки «Конвертер» (src/utils/xrdb_astc). Это программа, а не библиотека: имя lib*.so нужно, чтобы
# Android распаковал её в nativeLibraryDir -- запускать файлы можно только оттуда.
TOOL="$REPO/build-android-tools/xrdb_astc/xrdb_astc"
if [ ! -f "$TOOL" ] || [ -n "$(find "$REPO/src/utils/xrdb_astc" -type f -newer "$TOOL" -print -quit)" ]; then
    ANDROID_API=28 bash "$REPO/src/utils/xrdb_astc/build_android.sh"
fi
cp -f "$TOOL" "$LIBS_DST/libxrconvert.so"
echo "конвертер: libxrconvert.so, $(( $(stat -c %s "$TOOL") / 1024 )) КБ"

# The whole engine is linked into libmain.so (BUILD_SHARED_LIBS=OFF, see
# configure.sh). A shared-libs build still produces a libmain.so, but only a
# stub, and the APK would ship without the engine. It is tens of MB stripped.
main_size=$(stat -c %s "$LIBS_DST/libmain.so")
if [ "$main_size" -lt $(( 20 * 1024 * 1024 )) ]; then
    echo "ОШИБКА: libmain.so всего $(( main_size / 1024 )) КБ -- сборка с BUILD_SHARED_LIBS=ON?" >&2
    echo "Перенастрой: bash android/configure.sh" >&2
    exit 1
fi
