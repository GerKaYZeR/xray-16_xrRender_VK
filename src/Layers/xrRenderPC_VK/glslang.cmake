# glslang: GLSL -> SPIR-V для Vulkan-рендера.
# На Android берётся из NDK, на ПК — из XR_GLSLANG_DIR (или заглушка для проверки сборки).

set(XR_GLSLANG_DIR "${XR_GLSLANG_DIR}" CACHE PATH "Path to glslang sources")
if (NOT XR_GLSLANG_DIR AND DEFINED ENV{XR_GLSLANG_DIR})
    set(XR_GLSLANG_DIR "$ENV{XR_GLSLANG_DIR}")
endif()

if (NOT XR_GLSLANG_DIR)
    set(XR_GLSLANG_NDK "${ANDROID_NDK}")
    if (NOT XR_GLSLANG_NDK)
        set(XR_GLSLANG_NDK "$ENV{ANDROID_NDK_HOME}")
    endif()
    if (XR_GLSLANG_NDK)
        set(XR_GLSLANG_DIR "${XR_GLSLANG_NDK}/sources/third_party/shaderc/third_party/glslang")
    endif()
endif()

if (NOT XR_GLSLANG_DIR OR NOT EXISTS "${XR_GLSLANG_DIR}/glslang/Public/ShaderLang.h")
    if (ANDROID)
        message(FATAL_ERROR "glslang не найден в NDK: ${XR_GLSLANG_DIR}")
    endif()
    message(WARNING "glslang sources not found; creating stub xrGlslang for desktop build")
    add_library(xrGlslang STATIC "${CMAKE_CURRENT_SOURCE_DIR}/glslang_stub.cpp")
    return()
endif()

set(XR_GLSLANG_GEN "${CMAKE_CURRENT_BINARY_DIR}/glslang-gen")
if (NOT EXISTS "${XR_GLSLANG_GEN}/glslang/build_info.h")
    find_program(XR_PYTHON3 python3 REQUIRED)
    file(MAKE_DIRECTORY "${XR_GLSLANG_GEN}/glslang")
    execute_process(
        COMMAND "${XR_PYTHON3}" "${XR_GLSLANG_DIR}/build_info.py" "${XR_GLSLANG_DIR}"
                -i "${XR_GLSLANG_DIR}/build_info.h.tmpl" -o "${XR_GLSLANG_GEN}/glslang/build_info.h"
        RESULT_VARIABLE XR_GLSLANG_INFO_RESULT
    )
    if (NOT XR_GLSLANG_INFO_RESULT EQUAL 0)
        message(FATAL_ERROR "glslang build_info.h: ${XR_GLSLANG_INFO_RESULT}")
    endif()
endif()

file(GLOB XR_GLSLANG_SOURCES
    "${XR_GLSLANG_DIR}/glslang/GenericCodeGen/*.cpp"
    "${XR_GLSLANG_DIR}/glslang/MachineIndependent/*.cpp"
    "${XR_GLSLANG_DIR}/glslang/MachineIndependent/preprocessor/*.cpp"
    "${XR_GLSLANG_DIR}/glslang/OSDependent/Unix/ossource.cpp"
    "${XR_GLSLANG_DIR}/OGLCompilersDLL/InitializeDll.cpp"
    "${XR_GLSLANG_DIR}/SPIRV/GlslangToSpv.cpp"
    "${XR_GLSLANG_DIR}/SPIRV/InReadableOrder.cpp"
    "${XR_GLSLANG_DIR}/SPIRV/Logger.cpp"
    "${XR_GLSLANG_DIR}/SPIRV/SpvBuilder.cpp"
    "${XR_GLSLANG_DIR}/SPIRV/SpvPostProcess.cpp"
    "${XR_GLSLANG_DIR}/SPIRV/SpvTools.cpp"
)

add_library(xrGlslang STATIC ${XR_GLSLANG_SOURCES})
set_target_properties(xrGlslang PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(xrGlslang PUBLIC "${XR_GLSLANG_DIR}" "${XR_GLSLANG_GEN}")
target_compile_definitions(xrGlslang PUBLIC GLSLANG_OSINCLUDE_UNIX)
target_compile_options(xrGlslang PRIVATE -w -include cstdint -fno-lto -ftls-model=global-dynamic)
