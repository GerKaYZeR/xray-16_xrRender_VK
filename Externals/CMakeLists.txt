if (XRAY_USE_LUAJIT)
    add_subdirectory(LuaJIT-proj)
else()
    find_package(Lua51 REQUIRED)
endif()

add_subdirectory(luabind)
add_subdirectory(xrLuaFix)
add_subdirectory(OPCODE)
add_subdirectory(ode)

# Silence all warnings for external libraries
add_compile_options(${XRAY_DISABLE_WARNINGS})

add_subdirectory(GameSpy)

if (ANDROID AND TARGET GameSpy-oxr)
    # 66 of GameSpy's 68 translation units cross-compile for Android as they
    # are; the only blocker is pthread_cancel(), which bionic does not provide.
    # Rather than stubbing out the whole xrGameSpy wrapper, the SDK gets a
    # documented compatibility shim -- see Externals/android-compat/.
    target_sources(GameSpy-oxr PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/android-compat/pthread_cancel_compat.c"
    )
    target_compile_options(GameSpy-oxr PRIVATE
        "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/android-compat/pthread_cancel_compat.h"
    )
endif()

if (ANDROID)
    set(VOLK_STATIC_DEFINES VK_USE_PLATFORM_ANDROID_KHR)
endif()
add_subdirectory(volk)

if (ANDROID AND CMAKE_ANDROID_ARCH_ABI STREQUAL "arm64-v8a")
    add_subdirectory(libadrenotools)
endif()

add_subdirectory(imgui-proj)

if (NOT TARGET xrLuabind)
    message(FATAL_ERROR
        "You probably have downloaded OpenXRay sources as ZIP archive, you can't do that. Use git to clone the repository.\n"
        "Read the build instructions: https://github.com/OpenXRay/xray-16/wiki"
    )
endif()
