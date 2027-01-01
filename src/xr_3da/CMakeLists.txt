if (ANDROID)
    # Android has no application executable: SDLActivity loads the native code
    # with System.loadLibrary and calls SDL_main inside it. The last entry of
    # SDLActivity.getLibraries() is loaded by name, and "main" is what our
    # Activity asks for -- hence libmain.so.
    add_library(xr_3da SHARED)
else()
    add_executable(xr_3da)
endif()

target_sources(xr_3da PRIVATE
    entry_point.cpp
    scene_module.cpp
    scene_module.h
    $<$<PLATFORM_ID:Android>:android_fs_names.cpp>
    stdafx.h

    resource.h
    resource.rc

    splash_oxr.bmp
    stalker_cop.ico
    stalker_cs.ico
    stalker_soc.ico
)

set_property(
    DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    PROPERTY
    VS_STARTUP_PROJECT xr_3da
)

target_include_directories(xr_3da
    PRIVATE
    "${CMAKE_SOURCE_DIR}/src"
    "${CMAKE_SOURCE_DIR}/Externals/imgui"
)

target_link_libraries(xr_3da
    PRIVATE
    xrCore
    xrAPI
    xrCDB
    xrMaterialSystem
    xrSound
    xrScriptEngine
    xrEngine
    xrRender_GL
    xrRender_VK
    xrRender_VK_R1
    xrGame
)

if (ANDROID)
    target_link_options(xr_3da PRIVATE -Wl,--wrap=fopen -Wl,--wrap=open -Wl,--wrap=__open_2 -Wl,--wrap=openat -Wl,--wrap=stat -Wl,--wrap=access -Wl,--wrap=rename -Wl,--wrap=unlink -Wl,--wrap=mkdir -Wl,--wrap=rmdir -Wl,--wrap=utimensat -Wl,--wrap=opendir -Wl,--wrap=readdir -Wl,--wrap=__cxa_throw)
    # The "lib" prefix is required here: the loader looks for libmain.so.
    set_target_properties(xr_3da PROPERTIES OUTPUT_NAME main)
else()
    set_target_properties(xr_3da PROPERTIES PREFIX "")

    install(TARGETS xr_3da RUNTIME
        DESTINATION "${CMAKE_INSTALL_BINDIR}"
    )
endif()
