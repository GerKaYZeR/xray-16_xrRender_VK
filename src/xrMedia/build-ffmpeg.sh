#!/bin/bash
#
# Собирает статические libav* для модуля xrMedia: только разбор и декодирование, без кодеров, фильтров и сети.
# Лицензия такой сборки -- LGPL 2.1+: ни --enable-gpl, ни --enable-nonfree сюда не добавлять.
#
#   build-ffmpeg.sh <исходники ffmpeg> <папка сборки> <папка установки> android|host [потоков]
#
# Для android нужен ANDROID_NDK_HOME.
set -eu

SRC="$(cd "$1" && pwd)"; BUILD="$2"; PREFIX="$3"; TARGET="$4"; JOBS="${5:-$(nproc)}"
mkdir -p "$BUILD" "$PREFIX"
PREFIX="$(cd "$PREFIX" && pwd)"

DEMUXERS=mov,matroska,avi,ogg,mpegps,mpegts,mpegvideo,m4v,flv,asf,bink,binka,smacker,mp3,aac,flac,wav,w64,aiff,ape,wv
VIDEO=h264,hevc,vp8,vp9,mpeg4,msmpeg4v1,msmpeg4v2,msmpeg4v3,mpeg1video,mpeg2video,theora,vp6,vp6a,vp6f,flv,h263,wmv1,wmv2,wmv3,vc1,mjpeg,bink,smacker
AUDIO=mp3float,mp3,mp2float,aac,flac,vorbis,opus,alac,ape,wavpack,ac3,wmav1,wmav2,binkaudio_dct,binkaudio_rdft,smackaud
PCM=pcm_u8,pcm_s16le,pcm_s16be,pcm_s24le,pcm_s24be,pcm_s32le,pcm_f32le,pcm_f64le,pcm_alaw,pcm_mulaw,adpcm_ms,adpcm_ima_wav
PARSERS=h264,hevc,vp8,vp9,mpeg4video,mpegvideo,mpegaudio,aac,flac,vorbis,opus,ac3,h263,vc1,mjpeg
BSFS=vp9_superframe_split,extract_extradata,aac_adtstoasc

args=(
    --prefix="$PREFIX" --enable-static --disable-shared --enable-pic
    --disable-programs --disable-doc --disable-debug --disable-autodetect
    --disable-network --disable-avdevice --disable-avfilter --disable-postproc
    --disable-everything --enable-protocol=file
    --enable-demuxer="$DEMUXERS" --enable-parser="$PARSERS" --enable-bsf="$BSFS"
    --enable-decoder="$VIDEO,$AUDIO,$PCM"
)

case "$TARGET" in
android)
    BIN="${ANDROID_NDK_HOME:?}/toolchains/llvm/prebuilt/linux-x86_64/bin"
    args+=(
        --enable-cross-compile --target-os=android --arch=aarch64 --cpu=armv8-a
        --cc="$BIN/aarch64-linux-android29-clang" --cxx="$BIN/aarch64-linux-android29-clang++"
        --ar="$BIN/llvm-ar" --nm="$BIN/llvm-nm" --ranlib="$BIN/llvm-ranlib" --strip="$BIN/llvm-strip"
    )
    ;;
host)
    command -v nasm > /dev/null || args+=(--disable-x86asm)
    ;;
*) echo "неизвестная цель: $TARGET" >&2; exit 1 ;;
esac

cd "$BUILD"
"$SRC/configure" "${args[@]}"
make -j"$JOBS"
make install
