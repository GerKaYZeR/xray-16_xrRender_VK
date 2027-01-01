cmake_minimum_required(VERSION 3.23)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(PreProjectInit)

calculate_xray_build_id(XRAY_BUILD_ID)
project(OpenXRay
    DESCRIPTION "OpenXRay is an improved version of the X-Ray Engine, \
                the game engine used in the world-famous S.T.A.L.K.E.R. game series by GSC Game World."
    VERSION 1.6.02.${XRAY_BUILD_ID}
    HOMEPAGE_URL "https://github.com/OpenXRay/xray-16"
    LANGUAGES CXX C
)

option(BUILD_SHARED_LIBS "Build shared libraries"     ${BUILD_SHARED_LIBS_DEFAULT_VALUE})

option(XRAY_USE_LUAJIT   "Use LuaJIT"                 ON)
option(XRAY_USE_ASAN     "Use AddressSanitizer"       OFF)
option(XRAY_ENABLE_TRACY "Enable tracy profiler"      OFF)
option(XRAY_GPU_DEBUG    "Vulkan: check every draw and name the one that hangs the GPU" OFF)
option(XRAY_BUILD_SDK    "Build the modding SDK for PC (xrStudio, xrsdk), see src/utils/xrSdk" OFF)

include(XRay.Build)
include(XRay.Packaging)

if (ANDROID)
    # res/ and misc/ are desktop packaging only: install rules for .desktop
    # entries, icons and bash completion. Nothing there applies to an APK.
    add_subdirectory(Externals)
    add_subdirectory(src)
else()
    add_subdirectory(Externals)
    add_subdirectory(src)
    add_subdirectory(res)
    add_subdirectory(misc)
endif()
