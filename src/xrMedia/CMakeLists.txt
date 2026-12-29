# Модуль видео и звука на ffmpeg -- отдельная библиотека, которую движок загружает при запуске, если она есть.
# С движком не связывается ни в одну сторону: см. xrMedia.h.

if (ANDROID)
    option(XRAY_MEDIA_FFMPEG "Собирать модуль видео и звука xrMedia (ffmpeg)" ON)
else()
    option(XRAY_MEDIA_FFMPEG "Собирать модуль видео и звука xrMedia (ffmpeg)" OFF)
endif()

if (NOT XRAY_MEDIA_FFMPEG)
    return()
endif()

set(FFMPEG_VERSION 7.1.1)
set(FFMPEG_SHA256 733984395e0dbbe5c046abda2dc49a5544e7e0e1e2366bba849222ae9e3a03b1)

if (ANDROID)
    set(_ff_root "${XRAY_ANDROID_DEPS_DIR}")
    set(_ff_target android)
else()
    set(_ff_root "${CMAKE_BINARY_DIR}/ffmpeg")
    set(_ff_target host)
endif()
set(_ff_tar "${_ff_root}/ffmpeg-${FFMPEG_VERSION}.tar.xz")
set(_ff_src "${_ff_root}/ffmpeg-${FFMPEG_VERSION}")
set(_ff_build "${_ff_root}/ffmpeg-build-${_ff_target}")
set(_ff_out "${_ff_root}/ffmpeg-out-${_ff_target}")

if (EXISTS "${_ff_tar}")
    file(SHA256 "${_ff_tar}" _ff_hash)
endif()
if (NOT "${_ff_hash}" STREQUAL "${FFMPEG_SHA256}")
    message(STATUS "Скачиваю ffmpeg ${FFMPEG_VERSION}")
    file(DOWNLOAD "https://ffmpeg.org/releases/ffmpeg-${FFMPEG_VERSION}.tar.xz" "${_ff_tar}" STATUS _ff_status)
    file(SHA256 "${_ff_tar}" _ff_hash)
    if (NOT "${_ff_hash}" STREQUAL "${FFMPEG_SHA256}")
        file(REMOVE "${_ff_tar}")
        message(WARNING "ffmpeg не скачался (${_ff_status}): собираю без модуля xrMedia")
        return()
    endif()
endif()
if (NOT EXISTS "${_ff_src}/configure")
    file(ARCHIVE_EXTRACT INPUT "${_ff_tar}" DESTINATION "${_ff_root}")
endif()

# Порядок важен: зависящая библиотека -- раньше той, от которой зависит.
set(_ff_libs)
foreach (lib avformat avcodec swresample swscale avutil)
    list(APPEND _ff_libs "${_ff_out}/lib/lib${lib}.a")
endforeach()

# Готовые libav* лежат вне папки сборки и пересобираются, только когда поменялся сам скрипт (набор форматов).
add_custom_command(
    OUTPUT ${_ff_libs}
    COMMAND ${CMAKE_COMMAND} -E env "ANDROID_NDK_HOME=${CMAKE_ANDROID_NDK}"
        bash "${CMAKE_CURRENT_SOURCE_DIR}/build-ffmpeg.sh" "${_ff_src}" "${_ff_build}" "${_ff_out}" ${_ff_target}
    COMMAND ${CMAKE_COMMAND} -E touch ${_ff_libs}
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/build-ffmpeg.sh"
    COMMENT "Сборка ffmpeg ${FFMPEG_VERSION} (${_ff_target})"
    VERBATIM
)

add_library(xrMedia SHARED xrMedia.c xrMedia.h ${_ff_libs})

target_include_directories(xrMedia PRIVATE "${_ff_out}/include")
target_link_libraries(xrMedia PRIVATE ${_ff_libs} m)

# Наружу -- одна функция: символы ffmpeg не должны встретиться с чужой копией.
target_link_options(xrMedia PRIVATE -Wl,-Bsymbolic -Wl,--exclude-libs,ALL -Wl,-z,max-page-size=16384)

set_target_properties(xrMedia PROPERTIES
    PREFIX "lib"
    C_VISIBILITY_PRESET hidden
    POSITION_INDEPENDENT_CODE ON
    INTERPROCEDURAL_OPTIMIZATION OFF
)
