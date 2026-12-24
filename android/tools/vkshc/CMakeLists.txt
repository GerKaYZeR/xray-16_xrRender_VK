# vkshc -- проверка шейдеров движка на правилах Vulkan, на хосте.
#
# Собирает те же исходники glslang, что лежат в Android NDK и пойдут в
# Vulkan-рендер, но под хост, и прогоняет через них все .vs/.ps из
# res/gamedata/shaders/gl так, как их собирает движок на Android.
#
#   cmake -S android/tools/vkshc -B build-vkshc -G Ninja -DCMAKE_BUILD_TYPE=Release
#   ninja -C build-vkshc
#   build-vkshc/vkshc res/gamedata/shaders/gl vk skin
#
# Путь к NDK -- ANDROID_NDK_HOME или -DANDROID_NDK_HOME=...
cmake_minimum_required(VERSION 3.16)
project(vkshc CXX)

set(CMAKE_CXX_STANDARD 17)

if (NOT ANDROID_NDK_HOME)
    set(ANDROID_NDK_HOME "$ENV{ANDROID_NDK_HOME}")
endif()
set(G "${ANDROID_NDK_HOME}/sources/third_party/shaderc/third_party/glslang")
if (NOT EXISTS "${G}/glslang/Public/ShaderLang.h")
    message(FATAL_ERROR "glslang не найден в NDK: ${G}")
endif()

find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(GEN "${CMAKE_CURRENT_BINARY_DIR}/gen")
add_custom_command(
    OUTPUT "${GEN}/glslang/build_info.h"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${GEN}/glslang"
    COMMAND Python3::Interpreter "${G}/build_info.py" "${G}"
            -i "${G}/build_info.h.tmpl" -o "${GEN}/glslang/build_info.h"
    DEPENDS "${G}/build_info.py" "${G}/build_info.h.tmpl" "${G}/CHANGES.md"
)

file(GLOB GLSLANG_SRC
    "${G}/glslang/GenericCodeGen/*.cpp"
    "${G}/glslang/MachineIndependent/*.cpp"
    "${G}/glslang/MachineIndependent/preprocessor/*.cpp"
    "${G}/glslang/OSDependent/Unix/ossource.cpp"
    "${G}/OGLCompilersDLL/InitializeDll.cpp"
    "${G}/SPIRV/GlslangToSpv.cpp"
    "${G}/SPIRV/InReadableOrder.cpp"
    "${G}/SPIRV/Logger.cpp"
    "${G}/SPIRV/SpvBuilder.cpp"
    "${G}/SPIRV/SpvPostProcess.cpp"
    "${G}/SPIRV/SpvTools.cpp"
)

add_library(glslang_host STATIC ${GLSLANG_SRC} "${GEN}/glslang/build_info.h")
target_include_directories(glslang_host PUBLIC "${G}" "${GEN}")
target_compile_definitions(glslang_host PUBLIC GLSLANG_OSINCLUDE_UNIX)
target_compile_options(glslang_host PRIVATE -w)
# glslang 2022 года полагается на то, что <cstdint> подтянется сам; свежие
# GCC так больше не делают.
target_compile_options(glslang_host PUBLIC -include cstdint)

add_executable(vkshc vkshc.cpp)
target_link_libraries(vkshc PRIVATE glslang_host pthread)
