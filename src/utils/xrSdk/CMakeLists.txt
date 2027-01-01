# SDK для моддинга. В обычную сборку движка и в APK не входит: собирается, только если это явно попросить,
#   cmake -S . -B build -DXRAY_BUILD_SDK=ON        -- вместе с движком;
#   cmake -S src/utils/xrSdk -B build-sdk -DXRAY_BUILD_SDK=ON   -- отдельно, без движка.
cmake_minimum_required(VERSION 3.23)

option(XRAY_BUILD_SDK "Build the modding SDK (xrStudio, xrsdk)" OFF)
if (NOT XRAY_BUILD_SDK)
    message(FATAL_ERROR "SDK собирается только с -DXRAY_BUILD_SDK=ON")
endif()
if (ANDROID)
    message(FATAL_ERROR "SDK работает на ПК; Android -- это платформа, под которую он собирает моды")
endif()

if (CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(xrSdk LANGUAGES C CXX)
    if (NOT CMAKE_BUILD_TYPE)
        set(CMAKE_BUILD_TYPE Release)
    endif()
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
endif()

set(XRSDK_ENGINE "${CMAKE_CURRENT_SOURCE_DIR}/../../..")
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Threads REQUIRED)
find_package(ZLIB REQUIRED)
find_package(astcenc CONFIG REQUIRED)

file(GLOB XRSDK_CORE CONFIGURE_DEPENDS core/*.cpp core/*.h)
file(GLOB XRSDK_DATA CONFIGURE_DEPENDS data/*)
set(XRSDK_BUILTIN "${CMAKE_CURRENT_BINARY_DIR}/builtin.cpp")
add_custom_command(OUTPUT "${XRSDK_BUILTIN}"
    COMMAND ${CMAKE_COMMAND} "-DOUT=${XRSDK_BUILTIN}" "-DFILES=${XRSDK_DATA}" -P "${CMAKE_CURRENT_SOURCE_DIR}/core/embed.cmake"
    DEPENDS ${XRSDK_DATA} core/embed.cmake VERBATIM)
add_library(xrSdkCore STATIC ${XRSDK_CORE} "${XRSDK_BUILTIN}")
target_include_directories(xrSdkCore PUBLIC core PRIVATE ../xrdb_astc SYSTEM PRIVATE "${XRSDK_ENGINE}/Externals/gli")
target_link_libraries(xrSdkCore PUBLIC Threads::Threads PRIVATE ZLIB::ZLIB astcenc::astcenc)
find_package(JPEG QUIET) # не обязателен: без него свои картинки -- только PNG и TGA
if (JPEG_FOUND)
    target_compile_definitions(xrSdkCore PRIVATE XRSDK_JPEG)
    target_link_libraries(xrSdkCore PRIVATE JPEG::JPEG)
endif()
if (NOT MSVC)
    target_compile_options(xrSdkCore PRIVATE -Wall -Wextra)
endif()

# Lua -- та же, что в движке: проверка скриптов и проба их в просмотре. Собирается своим Makefile в копии, исходники не трогаем.
set(XRSDK_LUAJIT "${XRSDK_ENGINE}/Externals/LuaJIT")
find_program(XRSDK_MAKE NAMES make gmake)
if (EXISTS "${XRSDK_LUAJIT}/src/lua.h" AND XRSDK_MAKE AND NOT MSVC)
    set(LUA_OUT "${CMAKE_CURRENT_BINARY_DIR}/luajit")
    add_custom_command(OUTPUT "${LUA_OUT}/src/libluajit.a"
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${XRSDK_LUAJIT}/src" "${LUA_OUT}/src"
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${XRSDK_LUAJIT}/dynasm" "${LUA_OUT}/dynasm"
        COMMAND ${CMAKE_COMMAND} -E env --unset=MAKEFLAGS --unset=MAKELEVEL ${XRSDK_MAKE} -C "${LUA_OUT}/src" -j4 libluajit.a BUILDMODE=static
        COMMENT "LuaJIT для SDK" VERBATIM)
    add_custom_target(xrSdkLuaBuild DEPENDS "${LUA_OUT}/src/libluajit.a")
    add_dependencies(xrSdkCore xrSdkLuaBuild)
    target_compile_definitions(xrSdkCore PUBLIC XRSDK_LUA)
    target_include_directories(xrSdkCore SYSTEM PUBLIC "${XRSDK_LUAJIT}/src")
    target_link_libraries(xrSdkCore PUBLIC "${LUA_OUT}/src/libluajit.a" ${CMAKE_DL_LIBS} m)
else()
    message(STATUS "xrSdk: без LuaJIT, скрипты не проверяются")
endif()

add_executable(xrsdk cli/main.cpp)
target_link_libraries(xrsdk PRIVATE xrSdkCore)

# Окно: SDL2 + OpenGL 3.3 + ImGui из Externals. Без SDL2 собирается только консольная часть.
find_package(SDL2 CONFIG QUIET)
find_package(OpenGL QUIET)
if (SDL2_FOUND AND OPENGL_FOUND)
    set(IMGUI "${XRSDK_ENGINE}/Externals/imgui")
    file(GLOB XRSDK_STUDIO CONFIGURE_DEPENDS studio/*.cpp studio/*.h)
    add_executable(xrStudio ${XRSDK_STUDIO})
    # Отдельно от движка: там ImGui собран со своими настройками и без OpenGL.
    add_library(xrStudioImGui STATIC
        "${IMGUI}/imgui.cpp" "${IMGUI}/imgui_draw.cpp" "${IMGUI}/imgui_tables.cpp" "${IMGUI}/imgui_widgets.cpp"
        "${IMGUI}/backends/imgui_impl_sdl2.cpp" "${IMGUI}/backends/imgui_impl_opengl3.cpp")
    target_include_directories(xrStudioImGui SYSTEM PUBLIC "${IMGUI}" "${IMGUI}/backends")
    target_link_libraries(xrStudioImGui PUBLIC SDL2::SDL2 OpenGL::GL ${CMAKE_DL_LIBS})
    target_link_libraries(xrStudio PRIVATE xrSdkCore xrStudioImGui)
    # Звуки для пробы скриптов; без vorbisfile студия работает молча.
    find_path(XRSDK_VORBIS_INCLUDE vorbis/vorbisfile.h)
    find_library(XRSDK_VORBISFILE vorbisfile)
    if (XRSDK_VORBIS_INCLUDE AND XRSDK_VORBISFILE)
        target_compile_definitions(xrStudio PRIVATE XRSDK_OGG)
        target_include_directories(xrStudio SYSTEM PRIVATE "${XRSDK_VORBIS_INCLUDE}")
        target_link_libraries(xrStudio PRIVATE "${XRSDK_VORBISFILE}")
    endif()
    if (NOT MSVC)
        target_compile_options(xrStudio PRIVATE -Wall -Wextra)
    endif()
else()
    message(STATUS "xrStudio: нет SDL2 или OpenGL, собирается только xrsdk")
endif()
