include_guard()

# Third-party dependencies for the Android build.
#
# The NDK ships none of the libraries the engine expects to find on a desktop
# Linux system, so they are fetched and built from source here. The goal is to
# end up with exactly the same imported targets the find_package() calls in
# XRay.Compiler.GNULike.cmake would have produced, so that the rest of the
# build system needs no Android-specific knowledge.
#
# Sources are cached outside the build tree (see XRAY_ANDROID_DEPS_DIR) so that
# wiping a build directory does not trigger a re-download.

# Everything on Android must be position-independent, without exception: the
# engine ends up inside libmain.so, which SDLActivity loads at run time, and a
# static library compiled without -fPIC cannot be linked into a shared object
# (aarch64 rejects it outright with R_AARCH64_ADR_PREL_PG_HI21 relocation
# errors).
#
# Several targets set POSITION_INDEPENDENT_CODE from BUILD_SHARED_LIBS, which
# is OFF here, so setting the CMake default alone would not be enough --
# an explicit property beats it. Forcing the flag covers every target at once
# and matches the platform's actual requirement.
add_compile_options(-fPIC)

# 25.10: трупы и НПС дёргались и растягивались. Код движка (физика, столкновения, математика) писался под MSVC/x86:
# приведения float<->u32 через указатели и ссылки, на которых clang -O3 -flto с правилами псевдонимов на ARM даёт другой
# результат, и слияние a*b+c в FMA, меняющее округление. Для всего движка -- как на ПК.
add_compile_options(-fno-strict-aliasing -ffp-contract=off)

include(FetchContent)

# NOTE: must live outside the source tree. FETCHCONTENT_BASE_DIR holds the
# dependencies' *build* directories as well as their sources, and CMake refuses
# to create build directories underneath a source directory.
set(XRAY_ANDROID_DEPS_DIR "$ENV{HOME}/.cache/openxray-android-deps"
    CACHE PATH "Where Android third-party sources are downloaded and cached")
set(FETCHCONTENT_BASE_DIR "${XRAY_ANDROID_DEPS_DIR}")

# Keeps lzo from pulling in CTest (and building its test/example executables,
# which are cross-compiled and unrunnable here anyway).
set(BUILD_TESTING OFF CACHE BOOL "" FORCE)

message(STATUS "Android dependencies cache: ${XRAY_ANDROID_DEPS_DIR}")

# --- SDL2 -----------------------------------------------------------------
# Built shared on purpose: the Android activity loads libSDL2.so by name via
# System.loadLibrary(), and SDL's Java glue assumes the shared build.
set(SDL_SHARED       ON  CACHE BOOL "" FORCE)
set(SDL_STATIC       OFF CACHE BOOL "" FORCE)
set(SDL_TEST         OFF CACHE BOOL "" FORCE)
set(SDL2_DISABLE_INSTALL ON CACHE BOOL "" FORCE)

# Одна правка в самом SDL: восстановление протухшей поверхности рисования.
#
# Coming back from the background, SDL can be left holding a handle to a
# surface Android has already destroyed. It is not EGL_NO_SURFACE, so SDL never
# rebuilds it, and every frame afterwards fails to reach the screen with
# EGL_BAD_SURFACE while the game runs on -- a black picture with live sound.
# The fix belongs in SDL, so it is kept as a whole replacement file rather than
# worked around here. See Externals/android-patches/SDL_androidgl.c.
FetchContent_Declare(SDL2
    URL      https://github.com/libsdl-org/SDL/releases/download/release-2.32.10/SDL2-2.32.10.tar.gz
    URL_HASH SHA256=5f5993c530f084535c65a6879e9b26ad441169b3e25d789d83287040a9ca5165
    PATCH_COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_SOURCE_DIR}/Externals/android-patches/SDL_androidgl.c"
        "<SOURCE_DIR>/src/video/android/SDL_androidgl.c"
    EXCLUDE_FROM_ALL
)

# --- LZO ------------------------------------------------------------------
# NOTE: lzo-2.10 declares cmake_minimum_required(VERSION 3.0), which CMake 4.x
# rejects outright. This is one of the reasons the project pins CMake 3.31.x
# (see PROGRESS.md).
set(ENABLE_STATIC ON  CACHE BOOL "" FORCE)
set(ENABLE_SHARED OFF CACHE BOOL "" FORCE)

FetchContent_Declare(lzo
    URL      https://www.oberhumer.com/opensource/lzo/download/lzo-2.10.tar.gz
    URL_HASH SHA256=c0f892943208266f9b6543b3ae308fab6284c5c90e627931446fb49b4221a072
    EXCLUDE_FROM_ALL
)

# --- OpenAL ------------------------------------------------------------
# openal-soft's Android build uses the OpenSL ES backend, which the NDK
# provides. Shared, as on every other platform.
set(ALSOFT_UTILS            OFF CACHE BOOL "" FORCE)
set(ALSOFT_EXAMPLES         OFF CACHE BOOL "" FORCE)
set(ALSOFT_TESTS            OFF CACHE BOOL "" FORCE)
set(ALSOFT_INSTALL          OFF CACHE BOOL "" FORCE)
set(ALSOFT_INSTALL_CONFIG   OFF CACHE BOOL "" FORCE)
set(ALSOFT_INSTALL_EXAMPLES OFF CACHE BOOL "" FORCE)

FetchContent_Declare(OpenAL
    URL      https://openal-soft.org/openal-releases/openal-soft-1.24.3.tar.bz2
    URL_HASH SHA256=cb5e6197a1c0da0edcf2a81024953cc8fa8545c3b9474e48c852af709d587892
    EXCLUDE_FROM_ALL
)

# --- Ogg / Vorbis ---------------------------------------------------------
# Declared under the exact names their dependents look for: libvorbis calls
# find_package(Ogg REQUIRED), which FetchContent satisfies through its
# find_package redirection (CMake >= 3.24) as long as Ogg is made available
# first -- hence the order in FetchContent_MakeAvailable below.
FetchContent_Declare(Ogg
    URL      https://downloads.xiph.org/releases/ogg/libogg-1.3.5.tar.gz
    URL_HASH SHA256=0eb4b4b9420a0f51db142ba3f9c64b333f826532dc0f48c6410ae51f4799b664
    EXCLUDE_FROM_ALL
)

FetchContent_Declare(Vorbis
    URL      https://downloads.xiph.org/releases/vorbis/libvorbis-1.3.7.tar.gz
    URL_HASH SHA256=0e982409a9c3fc82ee06e08205b1355e5c6aa4c36bca58146ef399621b0ce5ab
    EXCLUDE_FROM_ALL
)

# --- Theora ---------------------------------------------------------------
# The last libtheora release is from 2009 and predates CMake, so it is fetched
# as plain sources and built by the target defined further down. Only the
# decoder is needed: the engine plays .ogm/.ogv streams and never encodes.
FetchContent_Declare(Theora
    URL      https://downloads.xiph.org/releases/theora/libtheora-1.1.1.tar.bz2
    URL_HASH SHA256=b6ae1ee2fa3d42ac489287d3ec34c5885730b1296f0801ae577a35193d3affbc
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    EXCLUDE_FROM_ALL
)

# The project's own cmake/ directory sits at the front of CMAKE_MODULE_PATH,
# so its FindOgg.cmake -- written to locate a system libogg on desktop --
# would answer find_package(Ogg) calls made from inside the fetched
# dependencies. Hide it for the duration of the fetch.
set(_xray_saved_module_path "${CMAKE_MODULE_PATH}")
set(CMAKE_MODULE_PATH "")

FetchContent_MakeAvailable(SDL2 lzo OpenAL Ogg)

# libvorbis ships its own FindOgg.cmake and calls find_package(Ogg REQUIRED),
# which would go looking for an installed libogg and fail. Its find_path() and
# find_library() calls are no-ops when their cache entries already hold a
# value, so seeding those makes the module report success; it then reuses the
# Ogg::ogg target libogg already defined, thanks to its own "if(NOT TARGET
# Ogg::ogg)" guard. OGG_LIBRARY holds the target name rather than a file path:
# the real archive does not exist at configure time, and the only place the
# value would be consumed is a branch this configuration never takes.
set(OGG_INCLUDE_DIR "${ogg_SOURCE_DIR}/include" CACHE PATH   "" FORCE)
set(OGG_LIBRARY     "ogg"                       CACHE STRING "" FORCE)

FetchContent_MakeAvailable(Vorbis)

# libtheora has no build system CMake can drive, so only unpack it here.
FetchContent_Populate(Theora)

set(CMAKE_MODULE_PATH "${_xray_saved_module_path}")
unset(_xray_saved_module_path)

# --- Adapt the fetched targets to what the engine expects -----------------

# lzo builds "lzo_static_lib" (output name lzo2) and does not export its
# include directory, so wire both up under the LZO::LZO name find_package
# would have provided.
if (TARGET lzo_static_lib AND NOT TARGET LZO::LZO)
    target_include_directories(lzo_static_lib PUBLIC "${lzo_SOURCE_DIR}/include")
    set_target_properties(lzo_static_lib PROPERTIES POSITION_INDEPENDENT_CODE ON)
    add_library(LZO::LZO ALIAS lzo_static_lib)
    set(LZO_FOUND TRUE)
endif()

# libogg and libvorbis name their targets in lower case; the engine's Find
# modules produce capitalised ones. Bridge the two, since CMake target names
# are case-sensitive.
if (TARGET ogg AND NOT TARGET Ogg::Ogg)
    add_library(Ogg::Ogg ALIAS ogg)
    set(OGG_FOUND TRUE)
endif()

if (TARGET vorbis AND NOT TARGET Vorbis::Vorbis)
    add_library(Vorbis::Vorbis     ALIAS vorbis)
    add_library(Vorbis::VorbisFile ALIAS vorbisfile)
    add_library(Vorbis::VorbisEnc  ALIAS vorbisenc)
    set(VORBIS_FOUND TRUE)
endif()

# openal-soft already exports OpenAL::OpenAL itself, no bridging needed.

# Libraries the engine treats as optional and that are not ported yet.
# Listed explicitly so the state is visible rather than implied by absence.
set(JPEG_FOUND     FALSE)  # optional in xrCore
set(mimalloc_FOUND FALSE)  # MEMORY_ALLOCATOR falls back to "standard"

# --- libtheora, built here ------------------------------------------------
# The tarball ships autotools and scons and no CMake, so the decoder is
# compiled from an explicit source list. That list is the autotools one for
# --disable-encode: the engine uses the legacy theora_* API, which lives in
# apiwrapper.c and dispatches to either codec, so encoder_disabled.c has to
# come along to satisfy the encoder half of that dispatch. Its functions are
# never called -- nothing in the engine encodes video.
#
# No assembly: the tree carries x86 and ARMv4/v5/v6 asm, none of which applies
# to aarch64, and the C paths are what every other 64-bit ARM build uses.
set(_theora_dir "${theora_SOURCE_DIR}")

add_library(theora_static STATIC
    "${_theora_dir}/lib/apiwrapper.c"
    "${_theora_dir}/lib/bitpack.c"
    "${_theora_dir}/lib/decapiwrapper.c"
    "${_theora_dir}/lib/decinfo.c"
    "${_theora_dir}/lib/decode.c"
    "${_theora_dir}/lib/dequant.c"
    "${_theora_dir}/lib/encoder_disabled.c"
    "${_theora_dir}/lib/fragment.c"
    "${_theora_dir}/lib/huffdec.c"
    "${_theora_dir}/lib/idct.c"
    "${_theora_dir}/lib/info.c"
    "${_theora_dir}/lib/internal.c"
    "${_theora_dir}/lib/quant.c"
    "${_theora_dir}/lib/state.c"
)

target_include_directories(theora_static
    PUBLIC  "${_theora_dir}/include"
    PRIVATE "${_theora_dir}/lib"
)

# libtheora needs libogg for its bitstream packing.
target_link_libraries(theora_static PUBLIC ogg)

set_target_properties(theora_static PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    OUTPUT_NAME theora
)

# Written in 2009 against a laxer C: signed/unsigned comparisons and unused
# results all over. Warnings from a vendored dependency are noise here.
target_compile_options(theora_static PRIVATE -w)

add_library(Theora::Theora    ALIAS theora_static)
add_library(Theora::TheoraDec ALIAS theora_static)
set(THEORA_FOUND TRUE)
unset(_theora_dir)
